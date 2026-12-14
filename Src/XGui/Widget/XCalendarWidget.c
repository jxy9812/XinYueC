/**
 * @file       XCalendarWidget.c
 * @brief      日历控件实现（对标 Qt 6.8 QCalendarWidget 公共 API）。
 * @details    与同名头文件的公共 API 一一对应；内部实现细节见
 *             头文件 @note 与函数级 Doxygen 注释。
 *             日期文本编辑（dateEditEnabled/dateEditAcceptDelay）由文件内的
 *             日期文本导航器承载，对标 Qt QCalendarTextNavigator
 *             （qcalendarwidget.cpp:607-780），差异与本机 Qt 6.8.0
 *             offscreen 探针取证见该段注释开头。
 *             [B4 批补齐] calendar()/setCalendar(QCalendar) 已接通（承载为
 *             XCalendar 值对象），且**网格按该历法改排**：月首日、月天数、
 *             格内日号与显示页一律走 XCalendar（对标 Qt QCalendarModel 的
 *             referenceDate / daysInMonth / `date.day(m_calendar)` /
 *             `m_date.year(c)`），公历路径与原实现逐位等价。
 *             [月名本地化] 导航条月份文本与月份下拉条目改取**内置月名表**
 *             （Qt `QCalendar::standaloneMonthName(locale, month, year,
 *             QLocale::LongFormat)` 口径，qcalendarwidget.cpp:877-880；
 *             罗马历族 zh/de/ja/en 四表随区域切换，Jalali/IslamicCivil
 *             各一张历法自身的拉丁转写表；区域解析链与 firstDayOfWeek
 *             同源）。残留差异（Jalali/IslamicCivil 在 zh 等区域的本地化
 *             译名需 CLDR，本库取 root/英语口径）见 XCalendarWidget.h
 *             文件头 @note。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XCalendarWidget.h"
#include "XCalendarWidget_Protected.h" /* 内部观察点（会话开层/定时器真注册态） */
#include "XStringUtils.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XWindowEvent.h" /* [局部刷新 2026-11-22] XPaintEvent_rect（PAINT
                             区域裁剪；与 XTableWidget.c/XTreeWidget.c 同范式）。 */
#include "XVarList.h"
#include "XPainter.h"
#include "XGuiConfig.h"

#include "XAlgorithm.h"
#include "XLineEdit.h" /* 年份就地编辑器：真实编辑控件接入输入法/屏幕键盘链路 */
#include "XMenu.h"     /* 月份下拉菜单（对标 Qt monthBeaner+monthMenu） */
#include "XAction.h"   /* 月份条目 */
#include "XWindow.h" /* 弹层窗口句柄平台抓取（年份编辑期解/复抓，XDateTimeEdit.c 同款） */
#include "XLocale.h" /* GAP-02：firstDayOfWeek 的真实区域来源（QLocale 口径） */
#include "XGuiApplication.h" /* platformLocaleUtf8()：平台区域注入态；
                                  virtualKeyboard()：年份编辑数字键盘单例 */
#if XVIRTUALKEYBOARD_ON
#include "XVirtualKeyboard.h"
#endif
#include "XWidget_Protected.h"
#include "XAbstractEventDispatcher.h" /* 定时器真注册态查询（内部观察点） */

#if XWIDGET_ON && XCALENDARWIDGET_ON

/* ==================== 内部工具 ==================== */

static void xcal_endYearEdit(XCalendarWidget* cal, bool commit);
static bool VXCalendarWidget_eventFilter(XObject* self, XObject* watched,
                                         XEvent* event);
static void VXCalendarWidget_deinit(XCalendarWidget* self);

/** @brief 解析控件当前区域的「每周首日」（GAP-02，对标 QLocale().firstDayOfWeek）。
 * @details 取数优先级（与 Qt `QWidget::locale()` 的解析链同口径）：
 *          ① 控件自身/父链显式设置的区域（`XWidget_locale`，UTF-8）——
 *             对标 QCalendarWidget 收到 LocaleChange 后读 `locale()`；
 *          ② 未设置时回平台区域注入态（`XGuiApplication_platformLocaleUtf8`，
 *             由 WSI handleLocaleChange / XGuiApplication_setPlatformLocaleUtf8
 *             落位）——对标 Qt 应用缺省 QLocale；
 *          ③ 两者都没有 ⇒ XLocale 回 CLDR 默认 Monday(1)。
 *          XString 是内码缓冲，跨取数一律 `XString_toUtf8`（AGENTS 铁律）。
 * @return   1..7（1=Monday..7=Sunday），恒在合法区间。
 */
static int xcal_localeFirstDay(const XCalendarWidget* cal)
{
    const XString* locale;
    const char* utf8;
    if (cal) {
        locale = XWidget_locale((const XWidget*)cal);
        if (locale) {
            utf8 = XString_toUtf8(locale);
            if (utf8 && utf8[0])
                return XLocale_firstDayOfWeekClamped(utf8);
        }
    }
    utf8 = XGuiApplication_platformLocaleUtf8();
    if (utf8 && utf8[0])
        return XLocale_firstDayOfWeekClamped(utf8);
    return 1; /* CLDR 默认 Monday，与 QLocale() C locale 一致。 */
}

/** @brief 星期文案表（列下标 0=周一..6=周日，对应 XDate_dayOfWeek()-1）：
 *         单字/短名/长名三档，渲染表头按 HorizontalHeaderFormat 取用。 */
static const char* const xcal_daySingleNames[7] = {
    "\xE4\xB8\x80", "\xE4\xBA\x8C", "\xE4\xB8\x89", "\xE5\x9B\x9B",
    "\xE4\xBA\x94", "\xE5\x85\xAD", "\xE6\x97\xA5" };
static const char* const xcal_dayShortNames[7] = {
    "\xE5\x91\xA8\xE4\xB8\x80", "\xE5\x91\xA8\xE4\xBA\x8C",
    "\xE5\x91\xA8\xE4\xB8\x89", "\xE5\x91\xA8\xE5\x9B\x9B",
    "\xE5\x91\xA8\xE4\xBA\x94", "\xE5\x91\xA8\xE5\x85\xAD",
    "\xE5\x91\xA8\xE6\x97\xA5" };
static const char* const xcal_dayLongNames[7] = {
    "\xE6\x98\x9F\xE6\x9C\x9F\xE4\xB8\x80", "\xE6\x98\x9F\xE6\x9C\x9F\xE4\xBA\x8C",
    "\xE6\x98\x9F\xE6\x9C\x9F\xE4\xB8\x89", "\xE6\x98\x9F\xE6\x9C\x9F\xE5\x9B\x9B",
    "\xE6\x98\x9F\xE6\x9C\x9F\xE4\xBA\x94", "\xE6\x98\x9F\xE6\x9C\x9F\xE5\x85\xAD",
    "\xE6\x98\x9F\xE6\x9C\x9F\xE6\x97\xA5" };

/* ==================== 月名本地化（对标 Qt QCalendarWidget 的
 *                     QCalendar::standaloneMonthName(locale, ...) ）========
 *
 * Qt 6.8 的导航条月份文本与 12 个月份条目都取自历法后端：
 *   `QString monthName(const QLocale &locale, int month) {
 *        return m_calendar.standaloneMonthName(locale, month, m_shownYear,
 *                                              QLocale::LongFormat); }`
 * （qcalendarwidget.cpp:877-880；条目创建 :1761-1766、区域变化重刷
 *   :1847-1855/3101-3105、导航条赋值 :1955-1957）。
 * 本机 Qt 6.8.0 探针（QLocale::LongFormat）：
 *   - zh_CN       → 一月..十二月（standalone；短格式才是 1月..12月）；
 *   - en_US / C   → January..December；
 *   - de_DE       → Januar..Dezember；
 *   - ja_JP       → 1月..12月；
 *   - Julian/Milankovic 与 Gregorian 同名（Qt 的 QRomanCalendar 共用 CLDR
 *     罗马历月名数据），亦随区域走（de_DE=Januar、ja_JP=1月）；
 *   - IslamicCivil → Muharram..Dhuʻl-Hijjah（C/en_US；Qt 的
 *     qislamiccivilcalendar 数据表）；
 *   - Jalali      → Farvardin..Esfand（C/en_US；qjalalicalendar_data_p.h
 *     的 root 数据，纯拉丁转写）。
 * 本库不引入 CLDR：内置「罗马历」zh/de/ja/en 四张月名表，中文区域取中文
 * 表、德语区取德语表、日语区取日语表、其余语言回退英文；IslamicCivil 与
 * Jalali 各一张**历法自身**的拉丁转写表（区域无关——Qt 的 zh_CN 会给出
 * 中文译名，本库无该 CLDR 数据，取 root/英语口径；不拿公历名冒充）。
 */

/** @brief 公历月名表（中文，Qt zh_CN standalone LongFormat 探针值）。 */
static const char* const xcal_monthLongNamesZh[12] = {
    "\xE4\xB8\x80\xE6\x9C\x88",             /* 一月 */
    "\xE4\xBA\x8C\xE6\x9C\x88",             /* 二月 */
    "\xE4\xB8\x89\xE6\x9C\x88",             /* 三月 */
    "\xE5\x9B\x9B\xE6\x9C\x88",             /* 四月 */
    "\xE4\xBA\x94\xE6\x9C\x88",             /* 五月 */
    "\xE5\x85\xAD\xE6\x9C\x88",             /* 六月 */
    "\xE4\xB8\x83\xE6\x9C\x88",             /* 七月 */
    "\xE5\x85\xAB\xE6\x9C\x88",             /* 八月 */
    "\xE4\xB9\x9D\xE6\x9C\x88",             /* 九月 */
    "\xE5\x8D\x81\xE6\x9C\x88",             /* 十月 */
    "\xE5\x8D\x81\xE4\xB8\x80\xE6\x9C\x88", /* 十一月 */
    "\xE5\x8D\x81\xE4\xBA\x8C\xE6\x9C\x88"  /* 十二月 */
};

/** @brief 公历月名表（英文/CLDR root，Qt en_US/C LongFormat 探针值）。 */
static const char* const xcal_monthLongNamesEn[12] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};

/** @brief 公历月名表（德语，Qt de_DE LongFormat 探针值：
 *         Januar/Februar/März/…/Dezember）。 */
static const char* const xcal_monthLongNamesDe[12] = {
    "Januar", "Februar", "M\xC3\xA4rz", "April", "Mai", "Juni",
    "Juli", "August", "September", "Oktober", "November", "Dezember"
};

/** @brief 公历月名表（日语，Qt ja_JP LongFormat 探针值：1月..12月）。 */
static const char* const xcal_monthLongNamesJa[12] = {
    "1\xE6\x9C\x88",  "2\xE6\x9C\x88",  "3\xE6\x9C\x88",
    "4\xE6\x9C\x88",  "5\xE6\x9C\x88",  "6\xE6\x9C\x88",
    "7\xE6\x9C\x88",  "8\xE6\x9C\x88",  "9\xE6\x9C\x88",
    "10\xE6\x9C\x88", "11\xE6\x9C\x88", "12\xE6\x9C\x88"
};

/** @brief Jalali（波斯历）月名表（Qt C/en_US root 数据，拉丁转写）。 */
static const char* const xcal_monthLongNamesJalali[12] = {
    "Farvardin", "Ordibehesht", "Khordad", "Tir", "Mordad", "Shahrivar",
    "Mehr", "Aban", "Azar", "Dey", "Bahman", "Esfand"
};

/** @brief IslamicCivil 月名表（Qt C/en_US root 数据；ʻ = U+02BB）。 */
static const char* const xcal_monthLongNamesIslamic[12] = {
    "Muharram", "Safar",
    "Rabi\xCA\xBB I", "Rabi\xCA\xBB II",
    "Jumada I", "Jumada II", "Rajab", "Sha\xCA\xBB" "ban", "Ramadan",
    "Shawwal", "Dhu\xCA\xBBl-Qi\xCA\xBB" "dah", "Dhu\xCA\xBBl-Hijjah"
};

/** @brief 取控件生效区域名（显式 locale → 平台注入态；都未设置返回 NULL）。
 * @details 与 xcal_localeFirstDay 共用同一条解析链（对标 `QWidget::locale()`
 *          的「控件/父链显式设置 → 应用缺省区域」）。
 * @return 借用 UTF-8 串（下一次 locale 变更前有效）；未设置返回 NULL。 */
static const char* xcal_effectiveLocaleUtf8(const XCalendarWidget* cal)
{
    const XString* locale;
    const char* utf8;
    if (cal) {
        locale = XWidget_locale((const XWidget*)cal);
        if (locale) {
            utf8 = XString_toUtf8(locale);
            if (utf8 && utf8[0]) return utf8;
        }
    }
    utf8 = XGuiApplication_platformLocaleUtf8();
    if (utf8 && utf8[0]) return utf8;
    return NULL;
}

/** @brief 区域名的语言子标签是否为中文（`zh`，大小写不敏感）。
 * @details 未设置区域（NULL/空串）返回 true——产品缺省界面为中文（与既有
 *          星期表头中文文案同口径）；显式区域按语言前缀判定，非中文由
 *          xcal_calendarMonthName 继续按 de/ja/英文表分派。
 * @return 中文区域返回 true。 */
static bool xcal_localeIsChinese(const char* localeUtf8)
{
    char c0;
    char c1;
    if (!localeUtf8 || !localeUtf8[0]) return true;
    c0 = localeUtf8[0];
    c1 = localeUtf8[1];
    if (c0 >= 'A' && c0 <= 'Z') c0 = (char)(c0 - ('A' - 'a'));
    if (c1 >= 'A' && c1 <= 'Z') c1 = (char)(c1 - ('A' - 'a'));
    if (c0 != 'z' || c1 != 'h') return false;
    /* "zh" 之后必须结束或是子标签分隔符（zh_CN / zh-TW / zh.UTF-8）。 */
    switch (localeUtf8[2]) {
    case '\0': case '_': case '-': case '.': case '@': return true;
    default: return false;
    }
}

/** @brief 区域名的语言子标签是否为 lang（两个小写字母，大小写不敏感）。
 * @details 只看前两字母 + 紧随其后的子标签分隔符（de_DE / de-AT /
 *          ja_JP / ja.UTF-8）。未设置区域（NULL/空串）返回 false——
 *          「缺省中文」由 xcal_localeIsChinese 单独处理。
 * @return 匹配返回 true。 */
static bool xcal_localeLangIs(const char* localeUtf8, const char* lang)
{
    char c0;
    char c1;
    if (!localeUtf8 || !localeUtf8[0] || !lang || !lang[0] || !lang[1])
        return false;
    c0 = localeUtf8[0];
    c1 = localeUtf8[1];
    if (c0 >= 'A' && c0 <= 'Z') c0 = (char)(c0 - ('A' - 'a'));
    if (c1 >= 'A' && c1 <= 'Z') c1 = (char)(c1 - ('A' - 'a'));
    if (c0 != lang[0] || c1 != lang[1]) return false;
    switch (localeUtf8[2]) {
    case '\0': case '_': case '-': case '.': case '@': return true;
    default: return false;
    }
}

/** @brief 第 month 个月名（1..12）→ Qt QCalendar::standaloneMonthName
 *         的 LongFormat 口径（本库内置表，见上方月名段说明）。
 * @details 分派：
 *          - Jalali → Farvardin..Esfand（历法自身 root 数据，区域无关）；
 *          - IslamicCivil → Muharram..Dhuʻl-Hijjah（同上）；
 *          - 罗马历族（Gregorian/Julian/Milankovic）→ 区域表：
 *            zh → 一月..、de → Januar..、ja → 1月..、其余 → January..。
 * @return 借用静态串；NULL 控件/越界月份返回 NULL。 */
static const char* xcal_calendarMonthName(const XCalendarWidget* cal,
                                          int month)
{
    if (!cal || month < 1 || month > 12) return NULL;
    if (cal->m_calendarSystem == XCalendarSystem_Jalali)
        return xcal_monthLongNamesJalali[month - 1];
    if (cal->m_calendarSystem == XCalendarSystem_IslamicCivil)
        return xcal_monthLongNamesIslamic[month - 1];
    {
        const char* localeUtf8 = xcal_effectiveLocaleUtf8(cal);
        if (xcal_localeIsChinese(localeUtf8))
            return xcal_monthLongNamesZh[month - 1];
        if (xcal_localeLangIs(localeUtf8, "de"))
            return xcal_monthLongNamesDe[month - 1];
        if (xcal_localeLangIs(localeUtf8, "ja"))
            return xcal_monthLongNamesJa[month - 1];
        return xcal_monthLongNamesEn[month - 1];
    }
}

/** @brief 该历法/区域下的月名是否取**中文表**（决定导航条标题的
 *         年月段顺序：中文「yyyy年<月名>」；拉丁「<月名> yyyy」）。
 * @details Jalali/IslamicCivil 的月名表是拉丁转写（区域无关）⇒ 按 LTR
 *          英文式排（Qt 在 C/en_US 区域同形：qcalendarwidget.cpp:1786-1793
 *          的 monthButton 在 yearButton 之前的 LTR 顺序）。 */
static bool xcal_monthNameIsChinese(const XCalendarWidget* cal)
{
    if (!cal) return false;
    if (cal->m_calendarSystem == XCalendarSystem_Jalali ||
        cal->m_calendarSystem == XCalendarSystem_IslamicCivil)
        return false;
    return xcal_localeIsChinese(xcal_effectiveLocaleUtf8(cal));
}

/** @brief 月名文本（月名表命中时用表项；越界月回退「M月」）。
 * @param buf/cap 数字回退缓冲（可为 NULL/0）；返回值可能是 buf。 */
static const char* xcal_monthText(const XCalendarWidget* cal, int month,
                                  char* buf, size_t cap)
{
    const char* name = xcal_calendarMonthName(cal, month);
    if (name) return name;
    if (buf && cap) XSnprintf(buf, cap, "%d\xE6\x9C\x88", month);
    return buf;
}

/* ==================== 历法感知（B4 批：对标 Qt QCalendarModel 按
 *                     QCalendar 计算网格） ====================
 *
 * Qt 6.8 的 QCalendarModel（qcalendarwidget.cpp:821-1080）把「显示页的
 * 年月」与「格子里的日期」全部交给 QCalendar：
 *   - referenceDate()（:993-1004）= 该月的**首个有效日**；
 *   - dateForCell(row,col)（:1005-1020）= referenceDate 加偏移天；
 *   - data(DisplayRole)（:1121-1141）= `date.day(m_calendar)`——**该历法
 *     下的日号**（不是公历日号）；
 *   - 天数上限来自 `cal.daysInMonth(month, year)`。
 * 本库此前网格按公历排（setCalendar 只落存储值），本批按 XCalendar 改排：
 * 月首日/月天数/格内日号一律走 XCalendar，**Gregorian 路径与原实现逐位
 * 等价**（XCalendar 的 Gregorian 换算复用 XDate，见 XCalendar.c:79-85）。
 */

/** @brief 控件当前历法（值对象；无效历法回落 Gregorian）。 */
static XCalendar xcal_calendarOf(const XCalendarWidget* cal)
{
    XCalendar c;
    if (!cal) return XCalendar_create();
    c.m_system = cal->m_calendarSystem;
    if (!XCalendar_isValid(&c)) c = XCalendar_create();
    return c;
}

/** @brief 显示页（年,月）在当前历法下的**首个有效日**（对标 Qt
 *         QCalendarModel::referenceDate）。
 * @note  公历下与原实现 `XDate_setDate(shownYear, shownMonth, 1)` 等价；
 *         非公历下按该历法的年月日换算（XCalendar_dateFromParts）。
 */
static XDate xcal_shownMonthFirst(const XCalendarWidget* cal)
{
    XCalendar c = xcal_calendarOf(cal);
    XDate d;
    int day;
    if (!cal) return XDate_create();
    for (day = 1; day <= 31; ++day) {
        d = XCalendar_dateFromParts(&c, cal->m_shownYear, cal->m_shownMonth,
                                    day);
        if (XDate_isValid(&d)) return d;
    }
    return XDate_create();
}

/** @brief 显示页（年,月）在当前历法下的天数（对标 Qt 的
 *         `cal.daysInMonth(m_month, m_shownYear)`）。 */
static int xcal_shownMonthDays(const XCalendarWidget* cal)
{
    XCalendar c = xcal_calendarOf(cal);
    if (!cal) return 0;
    return XCalendar_daysInMonth(&c, cal->m_shownMonth, cal->m_shownYear);
}

/** @brief 网格 (row,col) 命中的日期（对标 Qt QCalendarModel::dateForCell
 *         的「连续日 + 月首日落位」口径）。
 * @details 本库网格首行对齐「月首日的星期列」（既有公历口径，见
 *          paintEvent 的 firstCol 计算）；非公历下只换「月首日」与
 *          「日号」，日序排布规则不变。
 */
static XDate xcal_cellDate(const XCalendarWidget* cal, int row, int col)
{
    XDate first = xcal_shownMonthFirst(cal);
    int dow, firstCol;
    if (!XDate_isValid(&first)) return XDate_create();
    dow = XDate_dayOfWeek(&first);
    firstCol = (dow - 1 + 7) % 7;
    if (cal && cal->m_firstDayOfWeek >= 1 && cal->m_firstDayOfWeek <= 7)
        firstCol = (dow - cal->m_firstDayOfWeek + 7) % 7;
    return XDate_addDays(&first, (int64_t)row * 7 + col - firstCol);
}

/** @brief 格内显示的日号（**该历法下的日号**，对标 Qt
 *         `date.day(m_calendar)`；公历下与 XDate_day 逐值相同）。 */
static int xcal_cellDayNumber(const XCalendarWidget* cal, const XDate* d)
{
    XCalendar c = xcal_calendarOf(cal);
    XCalendarYearMonthDay p = XCalendar_partsFromDate(&c, d);
    if (p.m_isValid) return p.day;
    return XDate_day(d);
}

/** @brief 取日期在当前历法下的（年,月）——显示页推导口径（对标 Qt
 *         QCalendarModel::setCalendar 的 `m_date.year(c)` /
 *         `m_date.month(c)`，qcalendarwidget.cpp:1180-1189）。 */
static void xcal_pageOfDate(const XCalendarWidget* cal, const XDate* d,
                            int* outYear, int* outMonth)
{
    XCalendar c = xcal_calendarOf(cal);
    XCalendarYearMonthDay p = XCalendar_partsFromDate(&c, d);
    if (p.m_isValid) {
        *outYear = p.year;
        *outMonth = p.month;
    } else {
        *outYear = XDate_year(d);
        *outMonth = XDate_month(d);
    }
}

/** @brief 取日期在当前历法下的（年,月,日）——文本导航器编辑缓冲口径
 *         （对标 Qt 各验证器的 `date.day(cal)` / `date.month(cal)` /
 *         `date.year(cal)`，qcalendarwidget.cpp:583-586/:257-262/:174-179
 *         的 setDate；Jalali 等非公历下缓冲值必须是**该历法**的年月日，
 *         否则键入提交会把公历年月日当历法值折回）。 */
static void xcal_ymdOfDate(const XCalendarWidget* cal, const XDate* d,
                           int* outYear, int* outMonth, int* outDay)
{
    XCalendar c = xcal_calendarOf(cal);
    XCalendarYearMonthDay p = XCalendar_partsFromDate(&c, d);
    if (p.m_isValid) {
        if (outYear) *outYear = p.year;
        if (outMonth) *outMonth = p.month;
        if (outDay) *outDay = p.day;
    } else {
        if (outYear) *outYear = XDate_year(d);
        if (outMonth) *outMonth = XDate_month(d);
        if (outDay) *outDay = XDate_day(d);
    }
}

/** @brief 导航条几何常量（对标 QCalendarWidgetPrivate::createNavigationBar
 *         的 [< 月份 年份 >] 结构：左右各一枚月份箭头，中央年份/月份文本；
 *         Qt 6.8 无年箭头，年份导航经年份文本就地编辑承担）。 */
#define XCAL_NAV_H 22          /**< 导航条高度。 */
#define XCAL_HEADER_H 18       /**< 星期表头高度。 */
#define XCAL_ROW_H 24          /**< 日期行高。 */
#define XCAL_ROWS 6            /**< 网格行数（对标 Qt 6 行网格）。 */
#define XCAL_ARROW_W 18        /**< 箭头按钮宽（缺陷4：14→18，命中与
                                    绘制经 xcal_arrowRect 同源放大）。 */

/** @brief 导航箭头矩形（side<0=左侧上一月箭头，side>0=右侧下一月箭头）。 */
static XRect xcal_arrowRect(const XCalendarWidget* cal, int side)
{
    XRect r;
    int w = XWidget_width((XWidget*)cal);
    XRect_init(&r, (side < 0) ? 4 : w - XCAL_ARROW_W - 4, 2,
               XCAL_ARROW_W, XCAL_NAV_H - 4);
    return r;
}

/** @brief 合成导航标题文本（布局/绘制**同源**，月名本地化后单一事实源）。
 * @details 分段规则：
 *          - 中文表月名（或越界月的数字回退）：`yyyy年<月份>`，年份段在前
 *            ——本库既有合成标题结构；
 *          - 其余（含 Jalali/IslamicCivil 的拉丁转写月名）：`<月份名> yyyy`，
 *            对齐 Qt 导航条 monthButton 排在 yearButton 之前的 LTR 顺序
 *            （qcalendarwidget.cpp:1786-1793）。
 * @param title/titleCap 出：整条标题（可为 NULL/0）。
 * @param yearPart/yearCap 出：年份子串（中文「yyyy年」/英文「yyyy」；
 *        可为 NULL/0）。
 * @param yearFirst 出：年份子串是否位于标题前部（可为 NULL）。 */
static void xcal_titleParts(const XCalendarWidget* cal,
                            char* title, size_t titleCap,
                            char* yearPart, size_t yearCap,
                            bool* yearFirst)
{
    char fallback[16];
    const char* monthName;
    bool zh;
    if (title && titleCap) title[0] = '\0';
    if (yearPart && yearCap) yearPart[0] = '\0';
    if (yearFirst) *yearFirst = true;
    if (!cal) return;
    zh = xcal_monthNameIsChinese(cal);
    monthName = xcal_calendarMonthName(cal, cal->m_shownMonth);
    if (!monthName) {
        /* 非公历族/越界月：保持旧「yyyy年M月」（空页也可安全绘制；不伪造
         * 其它历法月名）。 */
        XSnprintf(fallback, sizeof(fallback), "%d\xE6\x9C\x88",
                  cal->m_shownMonth);
        monthName = fallback;
        zh = true;
    }
    if (zh) {
        if (yearPart && yearCap)
            XSnprintf(yearPart, yearCap, "%04d\xE5\xB9\xB4", cal->m_shownYear);
        if (yearFirst) *yearFirst = true;
        if (title && titleCap)
            XSnprintf(title, titleCap, "%s%s",
                      (yearPart && yearCap) ? yearPart : "", monthName);
    } else {
        if (yearPart && yearCap)
            XSnprintf(yearPart, yearCap, "%04d", cal->m_shownYear);
        if (yearFirst) *yearFirst = false;
        if (title && titleCap)
            XSnprintf(title, titleCap, "%s %s", monthName,
                      (yearPart && yearCap) ? yearPart : "");
    }
}

/** @brief 导航标题布局（缺陷3：绘制与命中同源；月名本地化后按
 *         xcal_titleParts 的合成串量宽居中）。
 * @details 整串以控件字体经 XPainter_textWidth 精确量宽后水平居中；
 *          年份/月份子矩形按 yearFirst 取前后段（中文年份在前、英文
 *          年份在后）。对标 Qt 导航条的 monthButton+yearButton 两段
 *          （qcalendarwidget.cpp:1786-1793）——本库合成单标签以保持既有
 *          绘制/命中几何，旧实现两段文本按估算点位独立摆放曾重叠。
 * @param cal       目标日历。
 * @param yearOut   出：年份命中/覆盖子矩形（可为 NULL）。
 * @param monthOut  出：月份命中子矩形（可为 NULL）。
 * @return 标题左缘 x；布局失效（量宽为 0）返回 -1（出矩形为零矩形）。 */
static int xcal_titleLayout(const XCalendarWidget* cal,
                            XRect* yearOut, XRect* monthOut)
{
    char title[64];
    char yearPart[24];
    XFont font;
    int w;
    int tw;
    int yw;
    int tx;
    bool yearFirst = true;
    if (yearOut) XRect_init(yearOut, 0, 0, 0, 0);
    if (monthOut) XRect_init(monthOut, 0, 0, 0, 0);
    if (!cal) return -1;
    w = XWidget_width((XWidget*)cal);
    xcal_titleParts(cal, title, sizeof(title),
                    yearPart, sizeof(yearPart), &yearFirst);
    font = XWidget_font((XWidget*)cal);
    tw = XPainter_textWidth(&font, title);
    yw = XPainter_textWidth(&font, yearPart);
    /* 显式 XClass 转换：XClassDeinit 为 XClass_deinit_base 裸别名
     * 宏，直呼指针类型不符（XChartView.c 同款注释）。 */
    XClassDeinit((XClass*)&font);
    if (tw <= 0) return -1;
    tx = (w - tw) / 2;
    if (tx < 0) tx = 0;
    if (yw < 0) yw = 0;
    if (yw > tw) yw = tw;
    if (yearFirst) {
        if (yearOut)
            XRect_init(yearOut, tx, 2, yw > 0 ? yw : 1, XCAL_NAV_H - 4);
        if (monthOut)
            XRect_init(monthOut, tx + yw, 2, tw - yw > 0 ? tw - yw : 1,
                       XCAL_NAV_H - 4);
    } else {
        /* 英文标题「<月份名> yyyy」：年份段在标题尾部。 */
        if (yearOut)
            XRect_init(yearOut, tx + tw - yw, 2, yw > 0 ? yw : 1,
                       XCAL_NAV_H - 4);
        if (monthOut)
            XRect_init(monthOut, tx, 2, tw - yw > 0 ? tw - yw : 1,
                       XCAL_NAV_H - 4);
    }
    return tx;
}

/** @brief 绘制导航月箭头的实心三角（缺陷4：宽 12px、高 10px，远超旧
 *         样式链 ToolButton 箭头的 ~5px——其箭头固定 8x8 rect 内取
 *         1/3 半径）。填充行近似（逐列半高递增，与 XCommonStyle
 *         xcs_drawArrow 无 POLYGON 回退同一手法）。
 * @param painter 目标画笔。
 * @param r       箭头按钮矩形（三角形取中心）。
 * @param left    true=左三角（上一月），false=右三角（下一月）。
 * @param color   三角颜色（ARGB32）。 */
static void xcal_drawNavArrow(XPainter* painter, const XRect* r,
                              bool left, uint32_t color)
{
    int cx = r->x + r->width / 2;
    int cy = r->y + r->height / 2;
    int hw = 6; /* 半宽 6 → 全宽 12px。 */
    int hh = 5; /* 半高 5 → 全高 10px。 */
    int k;
    for (k = 0; k < hw * 2; ++k) {
        int halfH = (k + 1) * hh / (hw * 2);
        int x = left ? (cx - hw + k) : (cx + hw - k - 1);
        XRect row;
        if (halfH <= 0) continue;
        XRect_init(&row, x, cy - halfH, 1, halfH * 2);
        XPainter_fillRect(painter, &row, color);
    }
}

/** @brief 绘制导航箭头按钮底（凸起 1px 斜面：左/上 Light、右/下
 *         Dark；无样式回退路径用，样式路径由 CC_ToolButton 供给）。 */
static void xcal_drawNavBevel(XPainter* painter, const XRect* r,
                              uint32_t base, uint32_t light, uint32_t dark)
{
    XRect f;
    XPainter_fillRect(painter, r, base);
    XRect_init(&f, r->x, r->y, r->width, 1);
    XPainter_fillRect(painter, &f, light);
    XRect_init(&f, r->x, r->y, 1, r->height);
    XPainter_fillRect(painter, &f, light);
    XRect_init(&f, r->x, r->y + r->height - 1, r->width, 1);
    XPainter_fillRect(painter, &f, dark);
    XRect_init(&f, r->x + r->width - 1, r->y, 1, r->height);
    XPainter_fillRect(painter, &f, dark);
}

/** @brief 查询页 (year,month) 是否落在允许范围内（对标 Qt updateMonthMenu
 *         的 prev/next 使能判据：翻页目标月份起点越界即禁止）。 */
static bool xcal_pageInRange(const XCalendarWidget* cal, int year, int month)
{
    int y, m;
    if (!cal) return true;
    /* 范围边界按**当前历法**推导（对标 Qt 的页边界判据用同一历法下的
     * 年月；公历下与原实现逐值相同）。 */
    if (cal->m_minSet) {
        xcal_pageOfDate(cal, &cal->m_min, &y, &m);
        if (year < y) return false;
        if (year == y && month < m) return false;
    }
    if (cal->m_maxSet) {
        xcal_pageOfDate(cal, &cal->m_max, &y, &m);
        if (year > y) return false;
        if (year == y && month > m) return false;
    }
    return true;
}

/** @brief 按儒略日造日期（XDate 的 m_jd 直存语义，XDate.c 的
 *         XDate_fromJulianDay 未在头文件导出——本文件自带同义构造，
 *         仅用于「儒略日 1」这一不可由年月日表达的默认下界）。 */
static XDate xcal_dateFromJulianDay(int64_t jd)
{
    XDate d;
    d.m_jd = jd;
    return d;
}

/** @brief 某公历年是否有 ISO 第 53 周（该年 1 月 1 日是周四，或闰年且
 *         1 月 1 日是周三）。 */
static int xcal_isoWeeksInYear(int year)
{
    XDate jan1 = XDate_create_date(year, 1, 1);
    int dow;
    if (!XDate_isValid(&jan1)) return 52;
    dow = XDate_dayOfWeek(&jan1); /* 1=Mon..7=Sun */
    if (dow == 4) return 53;
    if (dow == 3 && XDate_isLeapYear_static(year)) return 53;
    return 52;
}

/** @brief ISO 8601 周号（对标 QDate::weekNumber）。
 *  @details 周 1 = 含 1 月 4 日的那一周（周一为首日）：
 *           第 o 天（1 起）、星期 d（周一=1）⇒ week=(o-d+10)/7；
 *           week<1 ⇒ 上一年最后一周；week>本年周数 ⇒ 第 1 周。
 *           与 QDate::weekNumber() 逐值对齐（测试用 2021-01-01=53、
 *           2023-01-01=52、2024-01-01=1、2024-12-30=1 校验）。 */
static int xcal_isoWeekNumber(const XDate* date)
{
    int doy;
    int dow;
    int week;
    int year;
    if (!date || !XDate_isValid(date)) return 0;
    doy = XDate_dayOfYear(date);
    dow = XDate_dayOfWeek(date);
    year = XDate_year(date);
    week = (doy - dow + 10) / 7;
    if (week < 1) {
        week = xcal_isoWeeksInYear(year - 1);
    } else if (week > 52) {
        int maxWeek = xcal_isoWeeksInYear(year);
        if (week > maxWeek) week = 1;
    }
    return week;
}

/** @brief ISO 周数列宽（0=不显示；按字体实测「53」宽 + 左右留白，不低于
 *         18px——与绘制/命中同源，字号变化自动跟随）。 */
static int xcal_weekColumnWidth(const XCalendarWidget* cal)
{
    XFont font;
    int tw;
    if (!cal || cal->m_verticalHeaderFormat !=
                (int)XCalendarVerticalHeaderFormat_ISOWeekNumbers)
        return 0;
    font = XWidget_font((XWidget*)cal);
    tw = XPainter_textWidth(&font, "53") + 10;
    XClassDeinit((XClass*)&font);
    if (tw < 18) tw = 18;
    return tw;
}

/** @brief 日期网格左缘（周号列宽；无周号列时为 0）。 */
static int xcal_gridLeft(const XCalendarWidget* cal)
{
    return xcal_weekColumnWidth(cal);
}

/** @brief 单列日宽（剩余宽度 7 等分；容器过窄时退化为 1px 防除零）。 */
static int xcal_dayColWidth(const XCalendarWidget* cal)
{
    int w = XWidget_width((XWidget*)cal) - xcal_gridLeft(cal);
    return w > 7 ? w / 7 : (w > 0 ? w : 1);
}

/** @brief 网格首列（cell 列号 0 的本地 x）。 */
static int xcal_dayColX(const XCalendarWidget* cal, int col)
{
    return xcal_gridLeft(cal) + col * xcal_dayColWidth(cal);
}

/* ==================== 格几何（绘制 / 命中 / 局部刷新三路同源） ====================
 * [局部刷新 2026-11-22] 对齐 Qt 6.8 QCalendarWidget::updateCell
 * （qcalendarwidget.cpp:2985-3006：invalid 日期 qWarning 后 return →
 * isVisible() 闸 → QCalendarModel::cellForDate 求行列，行列 -1 即「不在
 * 当前 6×7 网格」⇒ return → `viewport()->update(visualRect(index))`）。
 * 本控件的「visualRect」= 下面 xcal_cellRect 的闭式矩形，与 paintEvent 的
 * 落墨公式逐项同源（导航条高 + 表头高 + 行高 × 行号；周号列宽 + 列宽 ×
 * 列号），杜绝「标脏矩形」与「实际绘制矩形」两套几何。 */

/** @brief 日期网格顶部 y（导航条 + 星期表头；与 paintEvent 的 y 行走同源）。 */
static int xcal_gridTop(const XCalendarWidget* cal)
{
    return (cal && cal->m_navBarVisible ? XCAL_NAV_H : 0) + XCAL_HEADER_H;
}

/** @brief 日期格 (row,col) 的矩形（本地坐标；col=0..6 不计周号列）。
 * @details 行高固定 XCAL_ROW_H、列宽固定 xcal_dayColWidth（与绘制一致）：
 *          格子矩形是闭式的，无需逐行累加。
 * @param cal 目标日历；NULL 返回零矩形。
 * @param row 行号（0..5）。
 * @param col 列号（0..6）。
 * @return 该格矩形（值对象）。
 */
static XRect xcal_cellRect(const XCalendarWidget* cal, int row, int col)
{
    XRect r;
    XRect_init(&r, xcal_dayColX(cal, col),
               xcal_gridTop(cal) + row * XCAL_ROW_H,
               xcal_dayColWidth(cal), XCAL_ROW_H);
    return r;
}

/** @brief 日期 → 网格格位（对标 Qt QCalendarModel::cellForDate，
 *         qcalendarwidget.cpp:1022-1058）。
 * @details 本控件网格是「月首日 + 偏移天」的连续日排布（首行按
 *          firstDayOfWeek 对齐月首日所在列）⇒ 格号 =
 *          firstCol + daysTo(月首日, date)；落在 [0, 42) 即在可见网格内。
 *          **邻月日期只要占着某格就合法**（Qt 的 cellForDate 同样按网格
 *          隶属而非「当前月」判定——其文档措辞 "not in the currently
 *          shown month" 与实现不符，以实现为准）。
 * @param cal  目标日历；NULL 返回 false。
 * @param date 待查日期（借用）；NULL/无效返回 false。
 * @param outRow 出：行号（0..5；可为 NULL）。
 * @param outCol 出：列号（0..6；可为 NULL）。
 * @return 该日期在可见 6×7 网格内返回 true。
 */
static bool xcal_cellForDate(const XCalendarWidget* cal, const XDate* date,
                             int* outRow, int* outCol)
{
    XDate first;
    int64_t off;
    int64_t cell;
    int dow;
    int firstCol;
    if (!cal || !date || !XDate_isValid(date)) return false;
    first = xcal_shownMonthFirst(cal);
    if (!XDate_isValid(&first)) return false;
    dow = XDate_dayOfWeek(&first);
    firstCol = (dow - 1 + 7) % 7;
    if (cal->m_firstDayOfWeek >= 1 && cal->m_firstDayOfWeek <= 7)
        firstCol = (dow - cal->m_firstDayOfWeek + 7) % 7;
    off = XDate_daysTo(&first, date); /* 儒略日差（月首日之前为负）。 */
    /* 先按 64 位判界再落 int：极端年份的 daysTo 差值可到百万级，
     * 直接截 int 再判会产生回绕假命中。 */
    if (off < -(int64_t)firstCol || off >= (int64_t)(XCAL_ROWS * 7 - firstCol))
        return false;
    cell = (int64_t)firstCol + off;
    if (cell < 0 || cell >= XCAL_ROWS * 7) return false;
    if (outRow) *outRow = (int)(cell / 7);
    if (outCol) *outCol = (int)(cell % 7);
    return true;
}

/** @brief 格内日号文本的宽度上界（1~2 位数字；两位串宽 ≤ 2×单字宽 + 1）。
 * @details 用于「列墨迹余量」：文字按 `(colW-tw)/2` 居中，tw>colW 时左
 *          右各溢出一部分，局部刷新的列跳过判据必须把这部分纳入包络。
 *          逐位量 0..9 取最大再乘 2（数字串无字距），多 1px 兜字距/
 *          取整。字体度量与绘制同一 font 对象。
 */
static int xcal_cellTextMaxWidth(const XFont* font)
{
    int dw = 0;
    int i;
    char s[2];
    if (!font) return 0;
    s[1] = '\0';
    for (i = 0; i <= 9; ++i) {
        int tw;
        s[0] = (char)('0' + i);
        tw = XPainter_textWidth(font, s);
        if (tw > dw) dw = tw;
    }
    return dw * 2 + 1;
}

/** @brief 列墨迹两侧余量（像素）：文本中心对称溢出上界 + 2px 字形侧承。
 * @details 宽格（colW ≥ 两位数字宽）时文本恒在格内，余量取 2px 防字侧
 *          承/取整；窄格时按 (最大溢出+1)/2 向上取整再加 2px。这样
 *          `[colX-margin, colX+colW+margin]` 是**全部格内墨迹**的真包含
 *          上界（文字、今日下划线同 x 范围），局部刷新跳过不相交列不会
 *          漏掉任何落墨。
 */
static int xcal_cellInkMargin(const XFont* font, int colW)
{
    int maxTw = xcal_cellTextMaxWidth(font);
    int over = maxTw - colW;
    if (over > 0) return (over + 1) / 2 + 2;
    return 2;
}

/** @brief 只标某日期所在格的脏区（updateCell/选中变化的内部核）。
 * @details 语义同 XCalendarWidget_updateCell（见头文件）：
 *          无效日期 / 不在可见 6×7 网格内 ⇒ 零操作；否则
 *          `XWidget_updateRect(格矩形)` 单格局部刷新。隐藏控件与
 *          updatesEnabled=false 的空操作由 XWidget_updateRect 自带
 *          （对标 Qt QWidgetPrivate::update，qwidget.cpp:11303）。
 */
static void xcal_updateCell(XCalendarWidget* cal, const XDate* date)
{
    int row;
    int col;
    if (!cal || !date || !XDate_isValid(date)) return;
    if (!xcal_cellForDate(cal, date, &row, &col)) return;
    {
        XRect cellRect = xcal_cellRect(cal, row, col);
        XWidget_updateRect((XWidget*)cal, &cellRect);
    }
}

/** @brief 计算 sizeHint/minimumSizeHint（对标 Qt QCalendarWidget::
 *         minimumSizeHint，qcalendarwidget.cpp:2186-2264，`sizeHint()`
 *         直接返回它）：按字体实测表头/日期/周号文本宽定列宽，行高按
 *         表头与日期文本高 + 行距，再乘行/列数并加导航条高。
 *         本控件绘制几何用固定行高 XCAL_ROW_H/表头 XCAL_HEADER_H/导航
 *         XCAL_NAV_H ⇒ 提示值与该几何同源（不小于常量），字号变大时
 *         自动增高，不再固定 280x200。 */
static void xcal_updateSizeHint(XCalendarWidget* cal)
{
    XSize hint;
    XFont font;
    int colW = 0;
    int rowH = 0;
    int textH;
    int weekW;
    int i;
    int rows;
    if (!cal) return;
    font = XWidget_font((XWidget*)cal);
    textH = XPainter_textHeight(&font);
    weekW = xcal_weekColumnWidth(cal);
    if (cal->m_horizontalHeaderFormat != (int)XCalendarHorizontalHeaderFormat_NoHorizontalHeader) {
        const char* const* names = xcal_dayShortNames;
        if (cal->m_horizontalHeaderFormat ==
            (int)XCalendarHorizontalHeaderFormat_SingleLetterDayNames)
            names = xcal_daySingleNames;
        else if (cal->m_horizontalHeaderFormat ==
                 (int)XCalendarHorizontalHeaderFormat_LongDayNames)
            names = xcal_dayLongNames;
        for (i = 0; i < 7; ++i) {
            int tw = XPainter_textWidth(&font, names[i]) + 10;
            if (tw > colW) colW = tw;
        }
    }
    for (i = 1; i <= 31; ++i) {
        char buf[8];
        int tw;
        XSnprintf(buf, sizeof(buf), "%d", i);
        tw = XPainter_textWidth(&font, buf) + 10;
        if (tw > colW) colW = tw;
    }
    XClassDeinit((XClass*)&font);
    if (colW < 20) colW = 20;
    if (textH < XCAL_ROW_H) textH = XCAL_ROW_H;
    rowH = textH;
    rows = (cal->m_horizontalHeaderFormat !=
            (int)XCalendarHorizontalHeaderFormat_NoHorizontalHeader) ? 7 : 6;
    hint.width = weekW + colW * 7;
    hint.height = (cal->m_navBarVisible ? XCAL_NAV_H : 0) + rowH * rows;
    if (cal->m_gridVisible) {
        /* Qt 在网格显示时给 cell 宽高各 +1（qcalendarwidget.cpp:2225-2228
         * `// hardcoded in tableview`）。 */
        hint.width += 1;
        hint.height += 1;
    }
    XWidget_setSizeHint((XWidget*)cal, &hint);
    /* Qt 6.8：sizeHint() 直接返回 minimumSizeHint()（两者恒等）。 */
    XWidget_setMinimumSizeHint((XWidget*)cal, &hint);
}

/* ==================== 月份下拉菜单（对标 monthButton+monthMenu） ==================== */

static void xcal_updateMonthMenu(XCalendarWidget* cal);
static void xcal_monthTriggeredSlot(XObject* receiver, XVarList* args);

/** @brief 懒创建 12 个月份条目的下拉菜单（对标 Qt 的
 *         `monthMenu = new QMenu(monthButton)` + 12 个 addAction）。
 *         条目文本取 xcal_calendarMonthName（历法/区域月名表，
 *         qcalendarwidget.cpp:1761-1766 的
 *         `m_model->monthName(q->locale(), i)`，非「%d月」拼接）。 */
static void xcal_ensureMonthMenu(XCalendarWidget* cal)
{
    int i;
    if (!cal || cal->m_monthMenu) return;
    cal->m_monthMenu = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                       (XWidget*)cal, "qt_calendar_monthmenu");
    if (!cal->m_monthMenu) return;
    for (i = 0; i < 12; ++i) {
        char fallback[16];
        const char* name = xcal_monthText(cal, i + 1, fallback,
                                          sizeof(fallback));
        cal->m_monthActions[i] = XMenu_addAction_2(cal->m_monthMenu, name);
    }
    XObject_connect((XObject*)cal->m_monthMenu,
                      XSignal(XMenu_triggered_signal),
                      (XObject*)cal, xcal_monthTriggeredSlot,
                      XConnectionType_Direct);
}

/** @brief 区域/历法变化后原地重刷 12 个条目文本（对标 Qt
 *         updateMonthMenuNames，qcalendarwidget.cpp:1847-1855；由
 *         LocaleChange 分支 :3101-3105 与 setCalendar 路径调用）。
 * @note   Qt 的条目文本随 `q->locale()` 变化（区域与控件区域同源）；
 *         本库把区域解析收在 xcal_monthText 内，两者一致。 */
static void xcal_updateMonthMenuNames(XCalendarWidget* cal)
{
    int i;
    if (!cal || !cal->m_monthMenu) return;
    for (i = 0; i < 12; ++i) {
        char fallback[16];
        const char* name;
        if (!cal->m_monthActions[i]) continue;
        name = xcal_monthText(cal, i + 1, fallback, sizeof(fallback));
        XAction_setText_2(cal->m_monthActions[i], name);
    }
}

/** @brief 按当前页/范围刷新月份条目使能态（对标 Qt updateMonthMenu：
 *         仅当显示年恰为范围最小/最大年时按月份收窄，界外月份置灰）。 */
static void xcal_updateMonthMenu(XCalendarWidget* cal)
{
    int beg = 1;
    int end = 12;
    int i;
    int y, m;
    if (!cal || !cal->m_monthMenu) return;
    /* 边界月按**当前历法**推导（公历下与原实现逐值相同）。 */
    if (cal->m_minSet) {
        xcal_pageOfDate(cal, &cal->m_min, &y, &m);
        if (cal->m_shownYear == y) beg = m;
    }
    if (cal->m_maxSet) {
        xcal_pageOfDate(cal, &cal->m_max, &y, &m);
        if (cal->m_shownYear == y) end = m;
    }
    for (i = 0; i < 12; ++i) {
        if (!cal->m_monthActions[i]) continue;
        XAction_setEnabled(cal->m_monthActions[i],
                           (i + 1) >= beg && (i + 1) <= end);
    }
}

/** @brief 月份条目被触发：翻到该月（对标 Qt _q_monthChanged →
 *         updateCurrentPage；条目已按范围置灰，直接 setCurrentPage）。 */
static void xcal_monthTriggeredSlot(XObject* receiver, XVarList* args)
{
    XCalendarWidget* cal = (XCalendarWidget*)receiver;
    int i;
    if (!cal || !args) return;
    XVarList_args_1(args, XAction*, act);
    if (!act) return;
    for (i = 0; i < 12; ++i) {
        if (cal->m_monthActions[i] == act) {
            XCalendarWidget_setCurrentPage(cal, cal->m_shownYear, i + 1);
            return;
        }
    }
}

/** @brief 在月份文本下方弹出月份菜单（对标 Qt monthButton 的菜单弹出）。 */
static void xcal_showMonthMenu(XCalendarWidget* cal)
{
    XRect monthR;
    XPoint local;
    XPoint global;
    if (!cal) return;
    xcal_ensureMonthMenu(cal);
    xcal_updateMonthMenu(cal);
    if (!cal->m_monthMenu) return;
    if (xcal_titleLayout(cal, NULL, &monthR) < 0) return;
    local.x = monthR.x;
    local.y = monthR.y + monthR.height;
    global = XWidget_mapToGlobal((XWidget*)cal, &local);
    XMenu_popup(cal->m_monthMenu, &global);
}

static void xcal_emitDate(XCalendarWidget* self, size_t signal, const XDate* d)
{
    /* 载荷按**借用指针**承载：Qt 的 clicked/activated 形参是
     * `const QDate&`，本项目日期/时间信号同口径（XDateTimeEdit
     * dateChanged、XDateEdit userDateChanged、XTimeEdit timeChanged
     * 均为 `XVar(XDate*, ptr)`）。指针指向调用方的日期存储，仅保证
     * 同步发射期间有效；队列连接需要跨线程时序时调用方自行复制。 */
    XDate copy = *d;
    XDate* ptr = &copy;
    XVarList* args = XVarList_Create(XVar(XDate*, ptr));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xcal_emitPageChanged(XCalendarWidget* self)
{
    XVarList* args = XVarList_Create(XVar(int, self->m_shownYear),
                                     XVar(int, self->m_shownMonth));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
            (size_t)XCalendarWidget_currentPageChanged_signal, args,
            NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xcal_emitSelectionChanged(XCalendarWidget* self)
{
    XVarList* args = XVarList_create(0);
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
            (size_t)XCalendarWidget_selectionChanged_signal, args,
            NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static bool xcal_inRange(const XCalendarWidget* self, const XDate* d)
{
    if (self->m_minSet && XDate_compare(d, &self->m_min) < 0) return false;
    if (self->m_maxSet && XDate_compare(d, &self->m_max) > 0) return false;
    return true;
}

static void xcal_clampToRange(XCalendarWidget* self)
{
    if (self->m_minSet && XDate_compare(&self->m_selected, &self->m_min) < 0)
        self->m_selected = self->m_min;
    if (self->m_maxSet && XDate_compare(&self->m_selected, &self->m_max) > 0)
        self->m_selected = self->m_max;
}

/** @brief 范围写入后的统一尾段（P0-21：setMinimumDate/setMaximumDate/
 *         setDateRange 三个写入口共用；对标 Qt 三个函数共同的收口
 *         qcalendarwidget.cpp:2512-2531/:2568-2587/:2611-2641——钳位
 *         选中值，选中值被改写（oldDate != newDate）时翻到新选中月 +
 *         只发一次 selectionChanged + 重绘，随后刷月份菜单）。 */
static void xcal_applyRange(XCalendarWidget* self, const XDate* oldSelected)
{
    XDate oldDate;
    int oldYear;
    int oldMonth;
    if (!self || !oldSelected) return;
    oldDate = *oldSelected;
    oldYear = self->m_shownYear;
    oldMonth = self->m_shownMonth;
    xcal_clampToRange(self);
    if (XDate_compare(&oldDate, &self->m_selected) != 0) {
        /* 显示页按**当前历法**推导（对标 Qt QCalendarModel::setCalendar
         * 的 `m_date.year(c)/month(c)`，qcalendarwidget.cpp:1180-1189）。 */
        xcal_pageOfDate(self, &self->m_selected,
                        &self->m_shownYear, &self->m_shownMonth);
        xcal_emitSelectionChanged(self);
        /* [局部刷新 2026-11-22] 选中值被钳位但显示页未变 ⇒ 只有「旧格
         * 去高亮 + 新格加高亮」两处变化：按 updateCell 收窄标脏，不再
         * 整板重绘。翻页时整张网格都变 ⇒ 仍整板。 */
        if (oldYear != self->m_shownYear || oldMonth != self->m_shownMonth) {
            XWidget_update((XWidget*)self);
        } else {
            xcal_updateCell(self, &oldDate);
            xcal_updateCell(self, &self->m_selected);
        }
    }
    xcal_updateMonthMenu(self);
}

/* ==================== 日期文本导航器 ====================
 * 对标 Qt 的 QCalendarTextNavigator（qcalendarwidget.cpp:607-780）：日历
 * 持焦时键入数字就地弹出日期文本层；每次键入重置确认定时器，停手
 * dateEditAcceptDelay 毫秒后 applyDate（→ setSelectedDate：翻页 + 发
 * selectionChanged）并收起；Enter 立即 applyDate + editingFinished
 * （→ activated）并收起；Esc 取消（不提交）；会话期吞掉全部按键
 * （Qt eventFilter 的 `ke->accept(); return true;`）。
 *
 * 承载：导航器是日历内部私有对象（XObject 派生、持确认定时器；指针挂在
 * XCalendarWidget.m_dateNavigator，构造创建 / deinit 释放）。文本层不是
 * 独立编辑控件——与 Qt 的「QFrame + QLabel 非焦点覆盖层」同构：焦点留在
 * 日历上，键事件经 VX_calendar_keyPressEvent 先交给导航器，因此不需要
 * 额外的输入法/屏幕键盘链路。
 *
 * 与 Qt 的实现差异（下列 ③~⑤、⑦ 均有本机 Qt 6.8.0 offscreen 探针取证；
 * ⑥ 已于 2026-12-10 按 Qt 语义订正，不再是差异）：
 *  ① 日期顺序固定 ISO yyyy-MM-dd（Qt 用 locale 短格式；本库无 XLocale，
 *     无法按区域取格式。本机 Qt 探针 QLocale 短格式为 yyyy/M/d）。
 *  ② 数字键入按字段计算：年=QCalendarYearValidator 的右移公式
 *     （qcalendarwidget.cpp:353-356），月/日=两段公式（:133-147 /
 *     :238-251，首键覆盖本字段）。但**提交时逐字段钳位**（年 1..9999、
 *     月 1..12、日 ≤ 当月天数）——Qt 月验证器用未钳位的 m_month 调
 *     daysInMonth（:261）⇒ 键入 0 月会让 QDate 变无效、文本层塌成
 *     0/0/0（探针实测键入 "20250" + Enter 后 selectedDate 为无效日期，
 *     toString 输出 -4714-11-25），本库不复制该缺陷。
 *  ③ 起始值取**当前选中日期**。Qt 导航器只在经视图改选（_
 *     q_slotChangeDate）时 setDate，程序化 setSelectedDate 不同步；
 *     探针实测程序化设 2024-01-15 后键入，解析基数是今天的月/日。
 *  ④ 焦点离开立即提交（任务契约）。Qt 导航器不处理 FocusOut：探针实测
 *     键入后把焦点移走，170ms 时仍未提交，原 1000ms 定时器到期才提交。
 *  ⑤ setDateEditAcceptDelay 运行期改值只存新值、在途定时器不重启
 *     （对齐 Qt qcalendarwidget.cpp:777-780 单次赋值；2026-12-11 第五波
 *     WIDGET 已撤掉原先「重启在途定时器」的任务契约强化）：键入后把延迟
 *     5000 改 200，200ms 时仍未提交，原 5000ms 定时器到期才提交。
 *  ⑥ dateEditEnabled=false：**不停表、不收层**，在途会话留到原确认定时器
 *     到期才收层，到期不提交（对齐 Qt `setNavigatorEnabled(false)`：置
 *     m_widget=NULL + 断开 dateChanged/editingFinished ⇒ 到期 applyDate
 *     的 emit 无接收者；removeDateLabel 照常收层，qcalendarwidget.cpp:
 *     1713-1733 / 652-693 / 765-771）。禁能期内不吞键（Qt 已移除事件
 *     过滤器）；此期间重新使能即重新接上，到期照常提交。
 *  ⑦ 开层只认数字键（'0'..'9'）。Qt eventFilter 对任意可打印键开层
 *     （qcalendarwidget.cpp:733-748 的 `text().at(0).isPrint()`）；本库
 *     文本格式只接受数字，非数字键保持日历原有方向键/翻页/回车语义。
 *     会话在途时仍与 Qt 一致：吞掉全部按键。
 *  Backspace/方向键已按 Qt 对齐：Backspace 在「上一键刚填满并自动前进」
 *  时先回上一段再删其末位（qcalendarwidget.cpp:581-600 + :118-127/
 *  :223-232/:338-350），Left/Right 换段、Up/Down 段内增减。
 */
XCLASS_DEFINE_BEGING(XCalendarTextNavigator)
XCLASS_DEFINE_EXTEND_END(XCalendarTextNavigator, XObject)

typedef struct XCalendarTextNavigator
{
    XObject m_base;             /**< 基类；必须是第一个。承载确认定时器。 */
    XCalendarWidget* m_widget;  /**< 宿主日历（借用；不拥有；deinit 置 NULL）。 */
    XTimerId m_timer;           /**< 确认定时器 id（单次语义：触发即注销）。 */
    int m_delayMs;              /**< 确认延迟 ms（取自 m_dateEditAcceptDelay）。 */
    int m_year;                 /**< 编辑缓冲：年。 */
    int m_month;                /**< 编辑缓冲：月（允许 0，提交时钳位）。 */
    int m_day;                  /**< 编辑缓冲：日（允许 0，提交时钳位）。 */
    int m_section;              /**< 活动段：0=年、1=月、2=日（ISO 顺序）。 */
    int m_sectionPos;           /**< 活动段内已键入位数（0..段宽）。 */
    uint8_t m_open : 1;         /**< 文本层是否可见（对标 Qt m_dateFrame != null）。 */
    uint8_t m_advanced : 1;     /**< 上一键刚把段填满并自动前进（对标 Qt
                                     m_lastSectionMove==NextSection；Backspace
                                     先回上一段再删其末位）。 */
    uint8_t m_suppressCommit : 1; /**< 禁能期抑制提交（对标 Qt
                                     setNavigatorEnabled(false) 断开
                                     dateChanged/editingFinished）：在途会话
                                     留到确认定时器到期才收层，到期不落日期；
                                     重新使能即清除。 */
    uint8_t m_unused : 5;       /**< 保留位。 */
} XCalendarTextNavigator;

/** @brief 停止确认定时器（幂等；id 无效时零操作）。 */
static void xcal_navStopTimer(XCalendarTextNavigator* nav)
{
    if (!nav || nav->m_timer == XTIMER_INVALID_ID) return;
    XObject_killTimer((XObject*)nav, nav->m_timer);
    nav->m_timer = XTIMER_INVALID_ID;
}

/** @brief 重置确认定时器（每次键入/导航键都调用；delay<=0 按「尽快」）。
 * @details XObject_startTimer 注册的是**重复型**定时器，故先 kill 再 start，
 *          到期槽里「触发即注销」（VXCalNav_timerEvent）。 */
static void xcal_navStartTimer(XCalendarTextNavigator* nav)
{
    int delay;
    if (!nav) return;
    xcal_navStopTimer(nav);
    delay = nav->m_delayMs;
    nav->m_timer = XObject_startTimer((XObject*)nav,
                                      (delay > 0) ? (uint64_t)delay : 0ULL,
                                      XTimerType_CoarseTimer);
}

/** @brief 活动段宽度（年 4 位、月/日各 2 位；对标 Qt 各验证器 m_pos 上限）。 */
static int xcal_navSectionWidth(int section)
{
    return (section == 0) ? 4 : 2;
}

static int xcal_navSectionValue(const XCalendarTextNavigator* nav, int section)
{
    return (section == 0) ? nav->m_year
         : (section == 1) ? nav->m_month : nav->m_day;
}

static void xcal_navStoreSection(XCalendarTextNavigator* nav, int section,
                                 int value)
{
    if (section == 0) nav->m_year = value;
    else if (section == 1) nav->m_month = value;
    else nav->m_day = value;
}

/** @brief 把一位数字并入活动段（Qt 逐字段公式）。
 * @details 年：`value/(10^(pos+1))*(10^(pos+1)) + (value%10^pos)*10 + d`
 *          （qcalendarwidget.cpp:353-356：键入序列占低位、高位旧数字随
 *          位数增长被挤出——键入 "2025" 逐位得 2022/2020/2202/2025，与
 *          Qt 探针的中间文本一致）。
 *          月/日：`pos==0 ? d : (value%10)*10 + d`（:133-147 / :238-251，
 *          首键覆盖本段：11 月键入 '3' 得 3 月）。 */
static int xcal_navApplyDigit(int section, int value, int pos, int digit)
{
    int pow = 1;
    int i;
    if (section != 0)
        return (pos == 0) ? digit : (value % 10) * 10 + digit;
    for (i = 0; i < pos; ++i) pow *= 10;
    return value / (pow * 10) * (pow * 10) + (value % pow) * 10 + digit;
}

static void xcal_navFeedDigit(XCalendarTextNavigator* nav, int digit)
{
    int value;
    if (!nav || digit < 0 || digit > 9) return;
    value = xcal_navApplyDigit(nav->m_section,
                               xcal_navSectionValue(nav, nav->m_section),
                               nav->m_sectionPos, digit);
    xcal_navStoreSection(nav, nav->m_section, value);
    ++nav->m_sectionPos;
    nav->m_advanced = 0;
    if (nav->m_sectionPos >= xcal_navSectionWidth(nav->m_section)) {
        nav->m_sectionPos = 0;
        nav->m_section = (nav->m_section + 1) % 3;
        nav->m_advanced = 1; /* 对标 Qt handleKeyEvent 的 NextSection 记录 */
    }
}

/** @brief 打开文本层：编辑缓冲取当前选中日期（差异 ③）。
 * @details 文本层不抢焦点（Qt 同）：日历保持焦点，键事件继续经
 *          VX_calendar_keyPressEvent 进来。 */
static void xcal_navOpen(XCalendarTextNavigator* nav)
{
    XCalendarWidget* cal;
    XDate d;
    if (!nav || nav->m_open) return;
    cal = nav->m_widget;
    if (!cal) return;
    d = cal->m_selected;
    /* 缓冲取**当前历法**的年/月/日（Qt 各验证器 setDate 走
     * `date.year(cal)/month(cal)/day(cal)`）——公历下与原实现逐值相同。 */
    xcal_ymdOfDate(cal, &d, &nav->m_year, &nav->m_month, &nav->m_day);
    nav->m_section = 0;      /* ISO yyyy-MM-dd：年 → 月 → 日 */
    nav->m_sectionPos = 0;
    nav->m_advanced = 0;
    nav->m_suppressCommit = 0; /* 新会话必然处于使能态（禁能时不开层）。 */
    nav->m_open = 1;
    XWidget_update((XWidget*)cal);
}

/** @brief 取消会话：停表 + 收起 + 复位（不提交；Esc/析构/禁能抑制到期路径）。 */
static void xcal_navCancel(XCalendarTextNavigator* nav)
{
    XCalendarWidget* cal;
    if (!nav) return;
    xcal_navStopTimer(nav);
    if (!nav->m_open) return;
    nav->m_open = 0;
    nav->m_section = 0;
    nav->m_sectionPos = 0;
    nav->m_advanced = 0;
    nav->m_suppressCommit = 0;
    cal = nav->m_widget;
    if (cal) XWidget_update((XWidget*)cal);
}

/** @brief 提交编辑缓冲：收起文本层 + setSelectedDate（+ 可选 activated）。
 * @details 顺序对齐 Qt applyDate → dateChanged → editingFinished：
 *          先落日期（内含范围钳位/翻页/selectionChanged），再发 activated。
 *          选择器载荷用**钳位后的实际选中日期**（Qt 的 activated 载荷是
 *          m_model->m_date）。
 * @param activate true=Enter 路径，提交后补发 activated（Qt
 *                 _q_editingFinished）。 */
static void xcal_navCommit(XCalendarTextNavigator* nav, bool activate)
{
    XCalendarWidget* cal;
    XDate d;
    int year;
    int month;
    int day;
    int dim;
    if (!nav) return;
    cal = nav->m_widget;
    xcal_navStopTimer(nav);
    if (!nav->m_open) return;
    if (nav->m_suppressCommit) {
        /* 禁能期（Qt 已断开 dateChanged/editingFinished）：任何提交请求
         * 都只收层、不落日期——确认定时器到期槽同走此分支（Qt
         * timerEvent → applyDate 的 emit 因断连不产生控件变更，
         * removeDateLabel 照常关闭文本层，qcalendarwidget.cpp:765-771）。 */
        xcal_navCancel(nav);
        return;
    }
    nav->m_open = 0;
    nav->m_section = 0;
    nav->m_sectionPos = 0;
    nav->m_advanced = 0;
    nav->m_suppressCommit = 0;
    if (!cal) return;
    /* 提交时逐字段钳位（差异 ② 的收口）：保证任何键入序列都落成有效日期。
     * 钳位/折回按**当前历法**（对标 Qt 各验证器 applyToDate：
     * `cal.daysInMonth(parts.month, parts.year)` + `cal.dateFromParts`，
     * qcalendarwidget.cpp:151-158/:266-271/:384-392）——公历下与原实现
     * （XDate_create_date + XDate_daysInMonth）逐值等价。 */
    year = nav->m_year;
    if (year < 1) year = 1;
    if (year > 9999) year = 9999;
    month = nav->m_month;
    if (month < 1) month = 1;
    if (month > 12) month = 12;
    day = nav->m_day;
    if (day < 1) day = 1;
    {
        XCalendar c = xcal_calendarOf(cal);
        dim = XCalendar_daysInMonth(&c, month, year);
        if (dim > 0 && day > dim) day = dim;
        d = XCalendar_dateFromParts(&c, year, month, day);
    }
    XWidget_update((XWidget*)cal);
    if (XDate_isValid(&d))
        XCalendarWidget_setSelectedDate(cal, &d); /* 内含范围钳位 + 翻页 + 信号 */
    if (activate) {
        XDate got = cal->m_selected; /* 提交并按范围钳位后的实际选中 */
        xcal_emitDate(cal, (size_t)XCalendarWidget_activated_signal, &got);
    }
}

/** @brief 失焦：在途会话立即提交（任务契约，差异 ④）。
 * @details 禁能抑制期（见 dateEditEnabled=false 语义）**不提交**：Qt 的
 *          导航器在 setNavigatorEnabled(false) 时已从视图移除事件过滤器，
 *          FocusOut 到不了它，会话留到确认定时器到期才收层。 */
static void xcal_navFocusOut(XCalendarTextNavigator* nav)
{
    if (!nav || !nav->m_open || !nav->m_widget || nav->m_suppressCommit)
        return;
    xcal_navCommit(nav, false);
}

/** @brief 确认定时器到期槽（对标 QCalendarTextNavigator::timerEvent：
 *         applyDate + removeDateLabel）。 */
static void VXCalNav_timerEvent(XObject* self, XTimerEvent* event)
{
    XCalendarTextNavigator* nav = (XCalendarTextNavigator*)self;
    if (!nav || !event) return;
    if (nav->m_timer != XTIMER_INVALID_ID &&
        XTimerEvent_timerId(event) == nav->m_timer) {
        XEvent_accept((XEvent*)event);
        /* 触发即注销：startTimer 注册的是重复型定时器，不 kill 则 fd 槽
         * 与调度节点常驻（XVfdDevice.c:1598 同款教训）。 */
        XObject_killTimer(self, nav->m_timer);
        nav->m_timer = XTIMER_INVALID_ID;
        xcal_navCommit(nav, false);
        return;
    }
    XClass_Parent(XObject, EXObject_TimerEvent,
                  void (*)(XObject*, XTimerEvent*))(self, event);
}

static void VXCalNav_deinit(XCalendarTextNavigator* self)
{
    if (!self) return;
    xcal_navStopTimer(self);
    self->m_open = 0;
    self->m_widget = NULL;
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

static XVtable* XCalendarTextNavigator_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XCalendarTextNavigator)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXCalNav_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXCalNav_deinit);
    return XVTABLE_DEFAULT;
}

/** @brief 创建导航器（对标 QCalendarWidget 构造里的
 *         `m_navigator = new QCalendarTextNavigator(this)`）。 */
static XCalendarTextNavigator* xcal_navCreate(XCalendarWidget* cal)
{
    XCalendarTextNavigator* nav = (XCalendarTextNavigator*)XMemory_malloc(
        sizeof(XCalendarTextNavigator), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!nav) return NULL;
    XMemset(nav, 0, sizeof(*nav));
    XObject_init((XObject*)nav);
    XClassSetVtable(nav, XCalendarTextNavigator);
    Set_Class_Memory(nav, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(nav, true);
    nav->m_widget = cal;
    nav->m_timer = XTIMER_INVALID_ID;
    nav->m_delayMs = cal ? cal->m_dateEditAcceptDelay : 1500;
    return nav;
}

static void xcal_navDestroy(XCalendarTextNavigator* nav)
{
    if (!nav) return;
    XClassDelete((XClass*)nav);
}

bool XCalendarWidget_isDateEditActive(const XCalendarWidget* self)
{
    return self && self->m_dateNavigator && self->m_dateNavigator->m_open;
}

bool XCalendarWidget_isDateEditTimerActive(const XCalendarWidget* self)
{
    XCalendarTextNavigator* nav;
    XAbstractEventDispatcher* disp;
    XVector* timers;
    bool registered;
    if (!self || !self->m_dateNavigator) return false;
    nav = self->m_dateNavigator;
    /* 无调度器时只能退回缓存 id（构造早于事件循环的极端场景）；正常
     * 应用/测试路径都有调度器，走下面的真注册表查询。 */
    disp = XObject_eventDispatcher((const XObject*)nav);
    if (!disp) return nav->m_timer != XTIMER_INVALID_ID;
    /* 真状态：不信任 nav->m_timer（kill 漏了但缓存已置 INVALID 的漏网
     * 只有注册表能抓住）。 */
    timers = XAbstractEventDispatcher_timersForObject_base(
        disp, (const XObject*)nav);
    if (!timers) return nav->m_timer != XTIMER_INVALID_ID;
    registered = XContainerSize(timers) > 0;
    XClassDelete((XClass*)timers);
    return registered;
}

/** @brief 段间移动（Left/Right；对齐 Qt toNextToken/toPreviousToken）。 */
static void xcal_navMoveSection(XCalendarTextNavigator* nav, int step)
{
    if (!nav) return;
    nav->m_section = (nav->m_section + step + 3) % 3;
    nav->m_sectionPos = 0;
    nav->m_advanced = 0;
}

/** @brief 活动段增减（Up/Down；月/日越界回绕，年钳 1..9999）。 */
static void xcal_navStepValue(XCalendarTextNavigator* nav, int step)
{
    int value;
    if (!nav) return;
    value = xcal_navSectionValue(nav, nav->m_section);
    if (nav->m_section == 0) {
        value += step;
        if (value < 1) value = 1;
        if (value > 9999) value = 9999;
    } else if (nav->m_section == 1) {
        value += step;
        if (value < 1) value = 12;
        if (value > 12) value = 1;
    } else {
        value += step;
        if (value < 1) value = 31;
        if (value > 31) value = 1;
    }
    xcal_navStoreSection(nav, nav->m_section, value);
    nav->m_sectionPos = 0;
    nav->m_advanced = 0;
    if (nav->m_widget) XWidget_update((XWidget*)nav->m_widget);
}

/** @brief 退格（对标 Qt QCalendarDateValidator::handleKeyEvent 的
 *         m_lastSectionMove==NextSection 特例，qcalendarwidget.cpp:581-600）：
 *         若上一键刚把段填满并自动前进，先回上一段；再删该段末位。
 * @details Qt 各验证器 Backspace 的落点：段内已键入位数 >0 时
 *          `value /= 10` 且位数减一；位数为 0 时（--pos<0→1）同样
 *          `value /= 10` 并视作已键入 1 位（:118-127/:223-232/:338-350）。
 *          组合效果：键入 2025 后（年已自动前进到月）按 Backspace
 *          → 回到年并把 2025 删成 202。 */
static void xcal_navBackspace(XCalendarTextNavigator* nav)
{
    int value;
    if (!nav) return;
    if (nav->m_advanced) {
        xcal_navMoveSection(nav, -1);
        nav->m_advanced = 0;
    }
    value = xcal_navSectionValue(nav, nav->m_section) / 10;
    xcal_navStoreSection(nav, nav->m_section, value);
    if (nav->m_sectionPos > 0)
        --nav->m_sectionPos;
    else
        nav->m_sectionPos = 1;
    if (nav->m_widget) XWidget_update((XWidget*)nav->m_widget);
}

/** @brief 导航器消费键盘（对标 Qt 导航器在 QCalendarView 上装的事件过滤器）。
 * @return true=事件已由导航器处理（调用方 accept 并停止后续日历键盘语义）。
 * @details 开层条件 = `dateEditEnabled && selectionMode != NoSelection`
 *          （Qt setNavigatorEnabled 的使能式）+ 数字键（差异 ⑦；Qt 对任意
 *          可打印键开层，本库只用数字开层——非数字键照旧走日历的方向键/
 *          翻页/回车语义）。会话在途时吞掉全部按键（Qt 同；禁能期除外——
 *          Qt 已移除事件过滤器，键事件交回日历自身）。年份就地编辑
 *          可见时不开层（键入归编辑控件）。 */
static bool xcal_navHandleKey(XCalendarWidget* cal, XKeyEvent* ke)
{
    XCalendarTextNavigator* nav;
    int key;
    if (!cal || !ke) return false;
    nav = cal->m_dateNavigator;
    if (!nav) return false;
    key = XKeyEvent_key(ke);
    /* 禁能期（Qt setNavigatorEnabled(false) 已移除导航器事件过滤器）：
     * 键事件不归导航器——在途会话不吞键、不续时；会话本身留到确认定时器
     * 到期才收层（届时因已断连不提交）。NoSelection 与 dateEditEnabled
     * 同为 setNavigatorEnabled 的使能式（qcalendarwidget.cpp:2802），在途
     * 会话同样不再受理键入。 */
    if (!cal->m_dateEditEnabled ||
        cal->m_selectionMode == (int)XCalendarSelectionMode_NoSelection)
        return false;
    if (!nav->m_open) {
        /* 年份就地编辑期键入归编辑控件（弹层键盘抓取路径会把数字转投到
         * 本控件；此时不得另起日期文本层与其叠显/抢键）。 */
        if (cal->m_yearEdit &&
            XWidget_isVisible((XWidget*)cal->m_yearEdit))
            return false;
        if (key < (int)'0' || key > (int)'9') return false;
        xcal_navOpen(nav);
        xcal_navFeedDigit(nav, key - (int)'0');
        xcal_navStartTimer(nav);
        XWidget_update((XWidget*)cal);
        return true;
    }
    if (key == XKey_Return || key == XKey_Enter) {
        xcal_navCommit(nav, true);
        return true;
    }
    if (key == XKey_Escape) {
        xcal_navCancel(nav);
        return true;
    }
    if (key >= (int)'0' && key <= (int)'9') {
        xcal_navFeedDigit(nav, key - (int)'0');
        xcal_navStartTimer(nav);
        XWidget_update((XWidget*)cal);
        return true;
    }
    switch (key) {
    case XKey_Left:      xcal_navMoveSection(nav, -1); break;
    case XKey_Right:     xcal_navMoveSection(nav, 1); break;
    case XKey_Up:        xcal_navStepValue(nav, 1); break;
    case XKey_Down:      xcal_navStepValue(nav, -1); break;
    case XKey_Backspace: xcal_navBackspace(nav); break;
    default: break;
    }
    xcal_navStartTimer(nav);
    XWidget_update((XWidget*)cal);
    return true;
}

/** @brief 日期文本层外框矩形（绘制与局部刷新跳过判据同源）。
 * @details 公式与 xcal_navPaint 的历史实现逐项同值：文本层是控件居中的
 *          「文本宽 + 16 / 文本高 + 10」框，超出控件时按控件宽/高收敛。
 *          局部刷新按此矩形与脏区相交决定是否重绘文本层（不相交即整段
 *          跳过）。
 * @param nav   导航器（借用）；未开层返回 false。
 * @param font  测量字体（绘制同一对象）。
 * @param out   出：外框矩形（本地坐标；无会话时为零矩形）。
 * @return 会话在途且可算出外框返回 true。
 */
static bool xcal_navFrameRect(const XCalendarTextNavigator* nav,
                              const XFont* font, XRect* out)
{
    XCalendarWidget* cal;
    char text[16];
    int w;
    int h;
    int tw;
    int th;
    int boxW;
    int boxH;
    int x;
    int y;
    if (out) XRect_init(out, 0, 0, 0, 0);
    if (!nav || !nav->m_open || !out || !font) return false;
    cal = nav->m_widget;
    if (!cal) return false;
    w = XWidget_width((XWidget*)cal);
    h = XWidget_height((XWidget*)cal);
    XSnprintf(text, sizeof(text), "%04d-%02d-%02d",
              nav->m_year, nav->m_month, nav->m_day);
    th = XPainter_textHeight(font);
    tw = XPainter_textWidth(font, text);
    boxW = tw + 16;
    boxH = th + 10;
    if (w > 0 && boxW > w) boxW = w;
    x = (w - boxW) / 2;
    y = (h - boxH) / 2;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    XRect_init(out, x, y, boxW, boxH);
    return true;
}

/** @brief 绘制日期文本层（对标 Qt 的 QFrame(Box)+QLabel 居中覆盖层）。
 * @details 网格之上居中画一个带 1px 边框的浅底框，文本 ISO
 *          yyyy-MM-dd；活动段按下划线标示（Qt 用 <b> 加粗活动段，
 *          点阵字无粗体变体，下划线同义）。边框/文本用 windowText，
 *          底色用 Base，下划线用 Highlight——两套主题下都可读。
 *          外框几何走 xcal_navFrameRect（与局部刷新判据同源）。 */
static void xcal_navPaint(const XCalendarTextNavigator* nav, XPainter* painter,
                          const XFont* font, uint32_t base, uint32_t textColor,
                          uint32_t accent)
{
    XCalendarWidget* cal;
    char text[16];
    int textX;
    int baseline;
    int start;
    int len;
    int sx;
    int sw;
    XRect frame;
    XRect edge;
    if (!nav || !nav->m_open || !painter || !font) return;
    cal = nav->m_widget;
    if (!cal) return;
    if (!xcal_navFrameRect(nav, font, &frame)) return;
    XSnprintf(text, sizeof(text), "%04d-%02d-%02d",
              nav->m_year, nav->m_month, nav->m_day);
    XPainter_fillRect(painter, &frame, base);
    XRect_init(&edge, frame.x, frame.y, frame.width, 1);
    XPainter_fillRect(painter, &edge, textColor);
    XRect_init(&edge, frame.x, frame.y + frame.height - 1, frame.width, 1);
    XPainter_fillRect(painter, &edge, textColor);
    XRect_init(&edge, frame.x, frame.y, 1, frame.height);
    XPainter_fillRect(painter, &edge, textColor);
    XRect_init(&edge, frame.x + frame.width - 1, frame.y, 1, frame.height);
    XPainter_fillRect(painter, &edge, textColor);
    textX = frame.x + 8;
    baseline = frame.y + 5 + XPainter_textAscent(font);
    XPainter_drawText(painter, textX, baseline, text, textColor);
    start = (nav->m_section == 0) ? 0 : (nav->m_section == 1) ? 5 : 8;
    len = (nav->m_section == 0) ? 4 : 2;
    sx = textX + XPainter_textWidthRange(font, text, 0, start);
    sw = XPainter_textWidthRange(font, text, start, start + len);
    XRect_init(&edge, sx, baseline + 2, sw > 0 ? sw : 1, 1);
    XPainter_fillRect(painter, &edge, accent);
}

/* ==================== 事件处理 ==================== */

/** @brief 字体/样式/区域变化：sizeHint 失效、locale 首日与月名同步
 *         （对标 Qt QCalendarWidget::event 的 LocaleChange 分支，
 *         qcalendarwidget.cpp:3101-3105：`setFirstColumnDay(locale()
 *         .firstDayOfWeek())` + `cachedSizeHint=QSize()` +
 *         `updateMonthMenuNames()` + `updateNavigationBar()`）。
 *         [GAP-02] LocaleChange 时按新区域重设首日并重绘列序。Qt 的
 *         LocaleChange 分支无条件 `setFirstColumnDay(locale()
 *         .firstDayOfWeek())`（qcalendarwidget.cpp:3101-3102），没有
 *         「显式设置」标志 ⇒ 先前的 setFirstDayOfWeek 同样被区域覆盖
 *         （2026-12-10 订正，此前「显式设置优先」系本库自造差异）。
 *         [月名本地化] 无论首日是否显式设置，月份条目文本与导航条月份
 *         文本都随区域重刷并整板重绘。 */
static void VX_calendar_changeEvent(XWidget* self, XEvent* event)
{
    XCalendarWidget* cal = (XCalendarWidget*)self;
    if (!cal || !event) return;
    switch (XEvent_type(event)) {
    case XEVENT_TYPE_FONT_CHANGE:
    case XEVENT_TYPE_STYLE_CHANGE:
        xcal_updateSizeHint(cal);
        break;
    case XEVENT_TYPE_LOCALE_CHANGE: {
        int fd;
        /* 对标 Qt LocaleChange 的 cachedSizeHint=QSize()+updateGeometry：
         * 区域变化不改变字体，但这里顺带重算以对齐 Qt 的失效动作。 */
        xcal_updateSizeHint(cal);
        /* Qt :3104 `updateMonthMenuNames()`：已建菜单原地重刷 12 条文本
         * （懒创建路径则在 xcal_ensureMonthMenu 里已按当前区域取名）。 */
        xcal_updateMonthMenuNames(cal);
        /* 标题月份名可能随区域改变（中文表 ↔ 德/日/英文表）⇒ 恒整板重绘；
         * 此前只在首日变化分支重绘，显式首日时标题会停在旧区域文本。 */
        XWidget_update((XWidget*)cal);
        /* Qt :3102 无条件 `m_model->setFirstColumnDay(locale()
         * .firstDayOfWeek())`：先前的 setFirstDayOfWeek 不保留，区域变化
         * 一律覆盖列序（qcalendarwidget.cpp:3101-3102）。 */
        fd = xcal_localeFirstDay(cal);
        if (fd >= XLOCALE_FIRST_DAY_MIN && fd <= XLOCALE_FIRST_DAY_MAX &&
            fd != cal->m_firstDayOfWeek) {
            cal->m_firstDayOfWeek = fd;
            /* 整板重绘：星期表头列序随 firstDayOfWeek 旋转（既有旋转
             * 算法见 paintEvent 的 xcal_daySingleNames + firstCol 计算）。 */
            XWidget_update((XWidget*)cal);
        }
        break;
    }
    default:
        break;
    }
    XClass_Parent(XWidget, EXWidget_ChangeEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

static void VX_calendar_paintEvent(XWidget* self, XEvent* event)
{
    XCalendarWidget* cal = (XCalendarWidget*)self;
    XPainter painter;
    XImage* image;
    XPoint offset;
    XRect r;
    XRect full;
    XRect dirty;
    uint32_t highlight;
    uint32_t windowText;
    uint32_t mid;
    uint32_t base;
    int w;
    int h;
    int y;
    int gridTop;
    int dayOfWeek;
    int firstCol;
    int cell;
    char buf[16];
    XDate first;
    XFont font;
    const char* const* headerNames;
    int ascent;
    int descent;
    int weekW;
    int colW;
    int colMargin;
    int colFirst;
    int colLast;
    int rowFirst;
    int rowLast;
    bool drawNav;
    bool drawHeader;
    if (!cal || !event) return;
    w = XWidget_width(self);
    h = XWidget_height(self);
    /* [局部刷新 2026-11-22] paintEvent 消费 PAINT 矩形（对齐 Qt
     * drawWidget 的 systemClip；与 XTableWidget.c:5398-5428 /
     * XTreeWidget.c:3296-3333 同范式）：PAINT 入口取事件矩形，非 PAINT
     * 入口（repaint/grab；事件类型不符）按整控件兜底；矩形先与控件矩形
     * 求交（脏区可能带负原点/越界）。稳态的单格标脏（updateCell/选中
     * 变化）不再整板 42 格重绘。 */
    XRect_init(&full, 0, 0, w, h);
    if (XEvent_type(event) == XEVENT_TYPE_PAINT)
        dirty = XPaintEvent_rect((const XPaintEvent*)event);
    else
        dirty = full;
    if (dirty.x < 0) { dirty.width += dirty.x; dirty.x = 0; }
    if (dirty.y < 0) { dirty.height += dirty.y; dirty.y = 0; }
    if (dirty.x + dirty.width > full.width)
        dirty.width = full.width - dirty.x;
    if (dirty.y + dirty.height > full.height)
        dirty.height = full.height - dirty.y;
    if (dirty.width <= 0 || dirty.height <= 0) return;
    image = XWidget_paintImage(self);
    if (!image) return;
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return;
    }
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
    /* 后续所有绘制（导航条/表头/周号/日期格/网格线/日期文本层）统一限制
     * 在脏区内：局部跳过负责省掉不相交元素，本裁剪负责把**相交元素内**
     * 落在脏区外的像素裁掉（XPAINTER_CLIP_ON=0 的裁剪构建里本段退化，
     * 届时元素级跳过仍成立，与 XTreeWidget 同口径）。 */
#if XPAINTER_CLIP_ON
    XPainter_setClipRect(&painter, &dirty,
                         XPainterClipOperation_ReplaceClip);
#endif /* XPAINTER_CLIP_ON */
#if XPALETTE_ON
    {
        XPalette palette = XWidget_palette(self);
        XColor c;
        c = XPalette_color(&palette, XPaletteColorGroup_Current, XPaletteColorRole_Highlight);
        highlight = XColor_rgba(&c);
        c = XPalette_color(&palette, XPaletteColorGroup_Current, XPaletteColorRole_WindowText);
        windowText = XColor_rgba(&c);
        c = XPalette_color(&palette, XPaletteColorGroup_Current, XPaletteColorRole_Mid);
        mid = XColor_rgba(&c);
        c = XPalette_color(&palette, XPaletteColorGroup_Current, XPaletteColorRole_Base);
        base = XColor_rgba(&c);
    }
#else
    highlight = 0xFF3080C0u; windowText = 0xFF000000u;
    mid = 0xFF808080u; base = 0xFFFFFFFFu;
#endif /* XPALETTE_ON */
    /* 控件字体先于导航条生效（缺陷3 配套）：标题宽度经
     * XPainter_textWidth 以同一字体精确量取并居中（量/画同源；旧实现
     * 标题画在 setFont 之前，与表头/日期格字体不一致）。字体对象在整帧
     * 绘制期复用（逐格新建/释放字体代价随格数线性堆，AGENTS.md 重绘
     * 红线口径）。 */
    {
        font = XWidget_font(self);
        XPainter_setFont(&painter, &font);
    }
    /* 行/列墨迹包络与跳过判据共用的字体度量（与绘制同一 font 对象）。 */
    ascent = XPainter_textAscent(&font);
    descent = XPainter_textDescent(&font);
    if (ascent < 1) ascent = 1;
    if (descent < 0) descent = 0;
    y = 0;
    gridTop = xcal_gridTop(cal);
    drawNav = false;
    if (cal->m_navBarVisible) {
        /* 导航条墨迹包络 = 条带 [0,XCAL_NAV_H) 并上标题文本（基线 15）的
         * ascent/descent：大字号字形能越出 22px 条带，脏区只与越界部分
         * 相交时本带也必须重绘。 */
        int inkTop = 15 - ascent - 1;
        int inkBot = 15 + descent + 1;
        int navTop = inkTop < 0 ? inkTop : 0;
        int navBot = inkBot > XCAL_NAV_H ? inkBot : XCAL_NAV_H;
        drawNav = (dirty.y < navBot && dirty.y + dirty.height > navTop);
        if (drawNav) {
            XRect titleMonth;
            int titleX = xcal_titleLayout(cal, NULL, &titleMonth);
            /* 月份子矩形仅随布局同出：绘制不需要它，命中测试在
             * xcal_titleLayout 的鼠标路径上另行取用（月份下拉已实现）。 */
            (void)titleMonth;
#if XSTYLE_ON
            if (XWidget_style((const XWidget*)self) != NULL) {
                /* 对标 QCalendarWidget 导航条（qcalendarwidget.cpp:1784-1794
                 * headerLayout）：左侧 prevMonth 箭头（CC_ToolButton，走
                 * SP_ArrowLeft 口径）+ 中央「yyyy年<月名>」标题 + 右侧
                 * nextMonth 箭头。Qt 6.8 无年箭头，年份导航由年份文本就地
                 * 编辑承担。缺陷4：按钮选项不再带 AutoRaise（样式恒画按钮
                 * 底），大三角由本控件直绘（样式链箭头仅 ~5px）。 */
                XStyle* style = XWidget_style((const XWidget*)self);
                XStyleOption bar;
                XStyleOption_init(&bar, XStyleCC_ToolButton);
                {
                    XRect nr;
                    XRect_init(&nr, 0, 0, w, XCAL_NAV_H);
                    bar.m_rect = nr;
                }
                bar.m_state = XWidget_isEnabled((XWidget*)cal)
                    ? XStyleState_Enabled | XStyleState_AutoRaise : 0;
#if XPALETTE_ON
                bar.m_palette = XWidget_palette((XWidget*)cal);
#endif
                XStyle_drawComplexControl_base(style, XStyleCC_ToolButton, &bar,
                                               &painter, (XWidget*)cal);
                {
                    int side;
                    for (side = 0; side < 2; ++side) {
                        XStyleOption tb;
                        XStyleOption_init(&tb, XStyleCC_ToolButton);
                        tb.m_rect = xcal_arrowRect(cal, (side == 0) ? -1 : 1);
                        tb.m_state = XWidget_isEnabled((XWidget*)cal)
                            ? XStyleState_Enabled : 0;
#if XPALETTE_ON
                        tb.m_palette = XWidget_palette((XWidget*)cal);
#endif
                        XStyle_drawComplexControl_base(style, XStyleCC_ToolButton,
                                                       &tb, &painter,
                                                       (XWidget*)cal);
                        xcal_drawNavArrow(&painter, &tb.m_rect, (side == 0),
                                          windowText);
                    }
                }
                y = XCAL_NAV_H;
            } else
#endif /* XSTYLE_ON */
            {
                uint32_t light = 0xFFE0E0E0u;
                uint32_t dark = 0xFF606060u;
#if XPALETTE_ON
                {
                    XPalette palette = XWidget_palette(self);
                    XColor c;
                    c = XPalette_color(&palette, XPaletteColorGroup_Current,
                                       XPaletteColorRole_Light);
                    light = XColor_rgba(&c);
                    c = XPalette_color(&palette, XPaletteColorGroup_Current,
                                       XPaletteColorRole_Dark);
                    dark = XColor_rgba(&c);
                }
#endif
                XRect_init(&r, 0, 0, w, XCAL_NAV_H);
                XPainter_fillRect(&painter, &r, mid);
                /* 导航箭头：<（上一月）在左、>（下一月）在右，与命中测试
                 * xcal_arrowRect 同源。缺陷4：按钮底（凸起斜面）+ 大三角。 */
                {
                    int side;
                    for (side = 0; side < 2; ++side) {
                        XRect ar = xcal_arrowRect(cal, (side == 0) ? -1 : 1);
                        xcal_drawNavBevel(&painter, &ar, base, light, dark);
                        xcal_drawNavArrow(&painter, &ar, (side == 0),
                                          windowText);
                    }
                }
                y = XCAL_NAV_H;
            }
            /* 中央合成标题（缺陷3/月名本地化）：标题文本由 xcal_titleParts
             * 生成（与 xcal_titleLayout 量宽/命中**同源**；中文「yyyy年
             * 一月」、英文「January yyyy」）——旧实现两处各拼一次，月名
             * 本地化后不同源就会出现「量宽与绘制不同串」的裁切/错位。 */
            {
                char title[64];
                char titleYear[24];
                /* 必须带 yearPart 缓冲：xcal_titleParts 的 zh/拉丁两分支
                 * 都把年份段拼进整串（传 NULL 会只剩月名，年份丢失）。 */
                xcal_titleParts(cal, title, sizeof(title),
                                titleYear, sizeof(titleYear), NULL);
                XPainter_drawText(&painter, titleX >= 0 ? titleX : 0, 15,
                                  title, windowText);
            }
            /* 年份就地编辑态由真实编辑控件（m_yearEdit 子件）覆盖渲染，
             * 无需手绘缓冲/光标。 */
        }
        /* 导航带被跳过时上面的 y 赋值不执行：网格几何恒从导航条下缘起。 */
        y = XCAL_NAV_H;
    }
    /* 星期表头：列序随 firstDayOfWeek 旋转、文案按
     * horizontalHeaderFormat 三档取用（0=不显示；对标 Qt 表头语义，
     * 修复此前格式仅存储、表头恒为单字且不随周首日旋转）。 */
    headerNames = NULL;
    if (cal->m_horizontalHeaderFormat ==
        (int)XCalendarHorizontalHeaderFormat_SingleLetterDayNames)
        headerNames = xcal_daySingleNames;
    else if (cal->m_horizontalHeaderFormat ==
             (int)XCalendarHorizontalHeaderFormat_ShortDayNames)
        headerNames = xcal_dayShortNames;
    else if (cal->m_horizontalHeaderFormat ==
             (int)XCalendarHorizontalHeaderFormat_LongDayNames)
        headerNames = xcal_dayLongNames;
    /* 表头带墨迹包络 = 条带 [y,y+XCAL_HEADER_H) 并上文本（基线 y+14）
     * 的 ascent/descent（大字号可越出 18px 条带）。 */
    drawHeader = false;
    if (headerNames != NULL) {
        int inkTop = y + 14 - ascent - 1;
        int inkBot = y + 14 + descent + 1;
        int bandTop = inkTop < y ? inkTop : y;
        int bandBot = inkBot > y + XCAL_HEADER_H ? inkBot : y + XCAL_HEADER_H;
        drawHeader = (dirty.y < bandBot && dirty.y + dirty.height > bandTop);
    }
    if (headerNames != NULL && drawHeader) {
        for (cell = 0; cell < 7; ++cell) {
            /* 列 cell 的星期号：周首日 + 列序（1=周一..7=周日 基）。 */
            int dow1 = ((cal->m_firstDayOfWeek >= 1 &&
                         cal->m_firstDayOfWeek <= 7)
                            ? cal->m_firstDayOfWeek : 1) + cell;
            int idx = (dow1 - 1) % 7;
            int colW = xcal_dayColWidth(cal);
            int tw;
            int dx;
            tw = XPainter_textWidth(&font, headerNames[idx]);
            dx = xcal_dayColX(cal, cell) + (colW - tw) / 2;
            XPainter_drawText(&painter, dx >= 0 ? dx : 0, y + 14,
                              headerNames[idx], mid);
        }
    }
    y += XCAL_HEADER_H;
    first = xcal_shownMonthFirst(cal);
    dayOfWeek = XDate_dayOfWeek(&first);
    firstCol = (dayOfWeek - 1 + 7) % 7;
    if (cal->m_firstDayOfWeek >= 1 && cal->m_firstDayOfWeek <= 7)
        firstCol = (dayOfWeek - cal->m_firstDayOfWeek + 7) % 7;
    {
        /* 月天数按当前历法（对标 Qt `cal.daysInMonth(month, year)`）。 */
        int dim = xcal_shownMonthDays(cal);
        int mondayCol = 0;
        int padTop;
        int padBottom;
        bool drawWeekCol;
        bool drawCells;
        colW = xcal_dayColWidth(cal);
        weekW = xcal_gridLeft(cal);
        if (weekW > 0 && cal->m_firstDayOfWeek >= 1 &&
            cal->m_firstDayOfWeek <= 7)
            mondayCol = (1 - cal->m_firstDayOfWeek + 7) % 7;
        /* [局部刷新] 行/列范围闭式反算（固定 6×7 网格，无行高累加）：
         *   行带 = [gridTop+r*XCAL_ROW_H, +XCAL_ROW_H) 并上该行文本墨迹
         *          （基线 gridTop+r*XCAL_ROW_H+14）：
         *          inkUp   = max(0, ascent-12)  ⇒ 字形上缘（含 1px 余量）越到
         *                    **上一行**带内，dirty 底边要上扩 inkUp 才能
         *                    收进该行；
         *          inkDown = max(0, descent-8)  ⇒ 字形下缘（含 1px 余量）越到
         *                    **下一行**带内，dirty 顶边要上扩 inkDown 才能
         *                    收进该行。
         *          （包络测试与「扩脏区再按带求交」等价：上溢影响
         *           rowLast、下溢影响 rowFirst，写反会在大字号下漏画
         *           越界字形。）
         *   列带 = [colX-margin, colX+colW+margin)，margin 由
         *          xcal_cellInkMargin 按「两位日号最大宽度 vs 列宽」算出
         *          的文本居中溢出上界（宽格恒 2px；左右对称，两向同值）。
         * 行/列都按脏区反算首末（负值截断在钳位处收口），脏区外的行/列
         * 整段跳过；相交元素由上面的 ReplaceClip 裁剪收口。 */
        padTop = ascent - 12;
        if (padTop < 0) padTop = 0;
        padBottom = descent - 8;
        if (padBottom < 0) padBottom = 0;
        rowFirst = (dirty.y - padBottom - gridTop) / XCAL_ROW_H;
        rowLast = (dirty.y + dirty.height - 1 + padTop - gridTop) /
                  XCAL_ROW_H;
        if (rowFirst < 0) rowFirst = 0;
        if (rowLast > XCAL_ROWS - 1) rowLast = XCAL_ROWS - 1;
        colMargin = xcal_cellInkMargin(&font, colW);
        colFirst = (dirty.x - colMargin - weekW) / colW;
        colLast = (dirty.x + dirty.width - 1 + colMargin - weekW) / colW;
        if (colFirst < 0) colFirst = 0;
        if (colLast > 6) colLast = 6;
        /* 周号列文本居中于 [0,weekW) 内（列宽按「53」实测 +10，正常字体下
         * 两位周号必然不溢出）；横向仍按与日期格同式的「两位数字居中
         * 溢出上界」取余量，比例字体下也不漏包络。纵向与日期行同基线，
         * 已由 rowFirst/rowLast 覆盖。 */
        drawWeekCol = (weekW > 0 &&
                       dirty.x < weekW + xcal_cellInkMargin(&font, weekW) &&
                       rowLast >= rowFirst);
        drawCells = (rowLast >= rowFirst && colLast >= colFirst);
        if (drawWeekCol) {
            /* ISO 周号列（对齐 QCalendarModel::data 的
             * `dateForCell(row, columnForDayOfWeek(Monday)).weekNumber()`）。 */
            int row;
            for (row = rowFirst; row <= rowLast; ++row) {
                int dayOffset = row * 7 + mondayCol - firstCol;
                XDate monday = XDate_addDays(&first, dayOffset);
                int wk = xcal_isoWeekNumber(&monday);
                char wbuf[8];
                int tw;
                int dx;
                if (wk <= 0) continue;
                XSnprintf(wbuf, sizeof(wbuf), "%d", wk);
                tw = XPainter_textWidth(&font, wbuf);
                dx = (weekW - tw) / 2;
                if (dx < 0) dx = 0;
                XPainter_drawText(&painter, dx,
                                  y + row * XCAL_ROW_H + 14, wbuf, mid);
            }
        }
        if (drawCells) {
            int row;
            for (row = rowFirst; row <= rowLast; ++row) {
                int col7;
                for (col7 = colFirst; col7 <= colLast; ++col7) {
                    /* 42 格全网格：越出本月的邻月日期以 Mid 弱化色渲染
                     * （对标 QCalendarModel 邻月格子），点击可选中邻月日期
                     * （见鼠标按下）。局部刷新按行/列范围跳过不相交格。 */
                    int dayNum = row * 7 + col7 - firstCol + 1;
                    int tw;
                    int cx;
                    int cy = y + row * XCAL_ROW_H + 14;
                    XDate d;
                    bool inMonth = (dayNum >= 1 && dayNum <= dim);
                    /* 格子日期 = 月首日 + 偏移（历法无关的连续日）；
                     * 格内日号按**当前历法**取（对标 Qt `date.day(m_calendar)`）——
                     * 公历下与原实现逐值相同。 */
                    d = XDate_addDays(&first, dayNum - 1);
                    XSnprintf(buf, sizeof(buf), "%d",
                              xcal_cellDayNumber(cal, &d));
                    if (cal->m_selectionMode ==
                            (int)XCalendarSelectionMode_SingleSelection &&
                        XDate_compare(&d, &cal->m_selected) == 0) {
                        XRect bg;
                        XRect_init(&bg, xcal_dayColX(cal, col7),
                                   y + row * XCAL_ROW_H, colW, XCAL_ROW_H);
                        XPainter_fillRect(&painter, &bg, highlight);
                    }
                    {
                        tw = XPainter_textWidth(&font, buf);
                    }
                    cx = xcal_dayColX(cal, col7) + (colW - tw) / 2;
                    if (cx < 0) cx = 0;
                    XPainter_drawText(&painter, cx, cy, buf,
                                      inMonth ? windowText : mid);
                    /* 今日标记：日期数字下加下划线（对标 Qt QCalendarModel
                     * 数据里 Today 角色的 Underline 文本格式，paintCell
                     * 呈现；恒开——原 setShowTodayDate 开关属自造 API 已
                     * 删除）。 */
                    {
                        XDate today = XDate_currentDate();
                        if (XDate_compare(&d, &today) == 0) {
                            XRect ul;
                            XRect_init(&ul, cx, cy + 3, tw > 0 ? tw : 1, 1);
                            XPainter_fillRect(&painter, &ul, windowText);
                        }
                    }
                }
            }
        }
        if (cal->m_gridVisible) {
            int row;
            for (row = 0; row <= XCAL_ROWS; ++row) {
                XRect hr;
                int ly = y + row * XCAL_ROW_H;
                /* 1px 横线只在与脏区纵向相交时落墨（线横贯全宽，
                 * 横向判据恒真——脏区已在控件矩形内）。 */
                if (dirty.y >= ly + 1 || dirty.y + dirty.height <= ly)
                    continue;
                XRect_init(&hr, 0, ly, w, 1);
                XPainter_fillRect(&painter, &hr, mid);
            }
            if (weekW > 0) {
                XRect vr;
                XRect_init(&vr, weekW - 1, y, 1, XCAL_ROWS * XCAL_ROW_H);
                if (XRect_intersects(&vr, &dirty))
                    XPainter_fillRect(&painter, &vr, mid);
            }
        }
    }
    /* 日期文本编辑层（对标 QCalendarTextNavigator 的 QFrame+QLabel 覆盖层）：
     * 会话期绘在网格之上、控件居中——与 Qt 的 newRect 居中口径一致。
     * 局部刷新：外框与脏区不相交时整段跳过（框几何与绘制同源）。 */
    if (cal->m_dateNavigator && cal->m_dateNavigator->m_open) {
        XRect navFrame;
        if (xcal_navFrameRect(cal->m_dateNavigator, &font, &navFrame) &&
            XRect_intersects(&navFrame, &dirty)) {
            xcal_navPaint(cal->m_dateNavigator, &painter, &font, base,
                          windowText, highlight);
        }
    }
    XClassDeinit((XClass*)&font);
    XPainter_deinit(&painter);
}

/** @brief 年份编辑提交槽（Return/editingFinished → 提交并收起）。 */
static void xcal_yearEditCommitSlot(XObject* receiver, XVarList* args)
{
    XCalendarWidget* cal = (XCalendarWidget*)receiver;
    (void)args;
    if (cal) xcal_endYearEdit(cal, true);
}

#if XVIRTUALKEYBOARD_ON
/** @brief 年份编辑期键盘确认键接线句柄（begin 连接 / end 断开配对记账；
 *         文件级静态：键盘为应用单例，同一时刻至多一份年份编辑会话有
 *         效，句柄不随控件实例携带）。 */
/* 确认键接线断开按「信号+接收者+槽」身份检索（XObject_disconnect_1），
 * 不缓存 XConnection 裸指针：缓存指针在连接对象被其他通路销毁/重建后
 * 成为悬垂，disconnect_2 首解引 conn->signal 即 AV（实机 4 次同偏移
 * 0x36c26c 崩溃实证，皆发生在年份编辑会话序列）；检索式断开按值匹配、
 * 幂等，连接已不存在时安全返回 false。 */
static void xcal_disconnectKbReady(XCalendarWidget* cal)
{
    XVirtualKeyboard* kb = XGuiApplication_virtualKeyboard();
    if (!cal || !kb) return;
    XObject_disconnect((XObject*)kb,
                         XSignal(XVirtualKeyboard_ready_signal),
                         (XObject*)cal, xcal_yearEditCommitSlot);
}

/** @brief 落焦前布锚：把日历当前顶层设为键盘悬浮锚。
 *  @details 弹层内编辑时日历当前顶层=日历弹层容器（Popup 型独立顶层，
 *           widget 父链与桥接窗 transient parent 均无主窗口反向引用），
 *           键盘侧 popup 时自动从应用顶层表解析主窗口为实际锚——键盘
 *           保持独立顶层窗口、悬浮锚定主窗口底部全宽并 raise 压过日历
 *           弹层（对标 QVirtualKeyboardInputPanel 独立顶层形态）。须在
 *           setFocus 之前调用：焦点驱动的自动弹出路径（守护边沿/面板
 *           show）都发生在锚生效期，弹出必为悬浮形态。 */
static void xcal_yearEditAnchorKeyboard(XCalendarWidget* cal)
{
    XVirtualKeyboard* kb;
    if (!cal) return;
    kb = XGuiApplication_virtualKeyboard();
    if (!kb) return;
    XVirtualKeyboard_setHostWindow(kb,
                                   XWidget_topLevelWidget((XWidget*)cal));
}

/** @brief 屏幕键盘（数字布局）随编辑器弹出（顶层悬浮形态）。
 *  @details 锚已在布锚步就位（xcal_yearEditAnchorKeyboard）：popup 后
 *           键盘=独立顶层窗口、锚定主窗口底部全宽（外观/尺寸/位置与
 *           普通编辑框弹出的内嵌形态完全一致），raise 压过日历弹层。
 *           popup 前显式 setMode(Digits)：年份编辑器 construction 期已
 *           带 DigitsOnly 硬提示，常规路径经 hints→布局映射切 12 键数
 *           字布局——实测 hints 依赖输入上下文焦点传播（context 生效
 *           hints 为查询缓存），布锚→落焦→popup 同步序列下映射读到
 *           的仍是前一编辑器的缓存（round-4 实证 mode=TextLower），年
 *           份编辑布局由本处按编辑器已知语义定版（12 键数字保持）；
 *           定版先于 popup 使首帧即按 Digits 渲染（setMode 只写读数+
 *           重建键表+标脏，无 show 态依赖，不依赖 hints 传播时序）。
 *           旧内嵌形态两难已免：挂弹层底部要弹层增高容纳、挂主窗口子
 *           控件又被弹层遮挡+弹层抓取劫持（实测三连败）——悬浮形态弹
 *           层几何不动，弹层模态抓取由键盘 popup 悬浮分支自行夺取
 *           （键面点击直达、物理键入经抓取 topLevel 失配回退焦点链照
 *           常到编辑框）。确认键（ready）接年份提交：键盘确认键只发
 *           信号不收层，无此接线键入年份无法经键盘落定（先断旧后连
 *           新，防前会话残留叠加双发）。 */
static void xcal_yearEditPopupKeyboard(XCalendarWidget* cal)
{
    XVirtualKeyboard* kb;
    if (!cal) return;
    kb = XGuiApplication_virtualKeyboard();
    if (!kb) return;
    XObject_connect(
        (XObject*)kb, XSignal(XVirtualKeyboard_ready_signal),
        (XObject*)cal, xcal_yearEditCommitSlot, XConnectionType_Direct);
    XVirtualKeyboard_setMode(kb, XKeyboardMode_Digits);
    XVirtualKeyboard_popup(kb, (XWidget*)cal->m_yearEdit);
}

/** @brief 收起屏幕键盘并解除确认键接线（endYearEdit 专用配对）。
 *  @details 悬浮面板 closePopup 幂等：隐藏+释放抓取+原生捕获+保持顶
 *           层归属+清悬浮锚，日历弹层几何不受影响（悬浮模式从不改弹
 *           层尺寸，收层无残影）。收起无条件执行（键盘可能已被关闭
 *           键/守护提前收层），接线解除先行，保证无悬空 ready 消费
 *           者。 */
static void xcal_yearEditDismissKeyboard(XCalendarWidget* cal)
{
    XVirtualKeyboard* kb;
    if (!cal) return;
    xcal_disconnectKbReady(cal);
    kb = XGuiApplication_virtualKeyboard();
    if (kb) XVirtualKeyboard_closePopup(kb);
}
#endif /* XVIRTUALKEYBOARD_ON */

/** @brief 进入年份就地编辑（对标 Qt 点击 yearButton 弹出 yearEdit——
 *         真实编辑控件而非手绘缓冲：XLineEdit 子件自带 WA14+焦点，落焦
 *         即接入输入法/屏幕键盘链路（XVirtualKeyboardPlatformInputContext
 *         按焦点对象 WA14+编辑控件识别弹面板），实体与屏显键盘同一入口）。 */
static void xcal_beginYearEdit(XCalendarWidget* cal)
{
    XRect yearR;
    char buf[16];
    if (!cal) return;
    /* 已在编辑态：仅重新全选，防重复增高弹层（幂等）。 */
    if (cal->m_yearEdit &&
        XWidget_isVisible((XWidget*)cal->m_yearEdit)) {
        XLineEdit_selectAll(cal->m_yearEdit);
        return;
    }
    /* 年份就地编辑与日期文本层互斥：进入前把在途日期文本会话**提交**收口
     * （与 Qt 导航器定时器最终会 applyDate 的落点一致；两个编辑层不叠显）。
     * 例外：禁能抑制期（dateEditEnabled=false 且会话在途）Qt 已断开导航器
     * ⇒ 不在此提前收层，留给确认定时器到期自然收（不提交）。 */
    if (!cal->m_dateNavigator || !cal->m_dateNavigator->m_suppressCommit)
        xcal_navCommit(cal->m_dateNavigator, false);
    if (!cal->m_yearEdit) {
        cal->m_yearEdit = XLineEdit_create((XWidget*)cal, 0);
        if (!cal->m_yearEdit) return;
        /* 数字键盘：DigitsOnly 硬提示 → 虚拟键盘弹 12 键数字布局
         * （XVirtualKeyboard hints→mode 映射；年份只接受数字，软提示
         * PreferNumbers 亦映射 Number，但 DigitsOnly 语义最准）。 */
        XWidget_setInputMethodHints((XWidget*)cal->m_yearEdit,
                                    XInputMethodHint_DigitsOnly);
        XObject_connect((XObject*)cal->m_yearEdit,
                          (size_t)XLineEdit_returnPressed_signal,
                          (XObject*)cal, xcal_yearEditCommitSlot,
                          XConnectionType_Direct);
        XObject_connect((XObject*)cal->m_yearEdit,
                          (size_t)XLineEdit_editingFinished_signal,
                          (XObject*)cal, xcal_yearEditCommitSlot,
                          XConnectionType_Direct);
        /* Esc 取消经事件过滤器截获（XLineEdit 不消费 Esc 时才会传播到
           本控件，过滤器保证取消语义必然生效）。 */
        XObject_installEventFilter((XObject*)cal->m_yearEdit,
                                   (XObject*)cal);
    }
    if (xcal_titleLayout(cal, &yearR, NULL) < 0) return;
    XWidget_setGeometry((XWidget*)cal->m_yearEdit,
                        yearR.x, yearR.y, yearR.width, yearR.height);
    XSnprintf(buf, sizeof(buf), "%04d", cal->m_shownYear);
    XLineEdit_setText(cal->m_yearEdit, buf);
    XLineEdit_selectAll(cal->m_yearEdit);
    XWidget_show((XWidget*)cal->m_yearEdit);
    XWidget_raise((XWidget*)cal->m_yearEdit);
#if XVIRTUALKEYBOARD_ON
    /* 布锚先行（焦点驱动的自动弹出/守护边沿均在锚生效期发生），落焦
       后显式弹出（悬浮形态+确认键接线+hints 数字布局在焦点就位后生
       效）。 */
    xcal_yearEditAnchorKeyboard(cal);
    XWidget_setFocus((XWidget*)cal->m_yearEdit);
    xcal_yearEditPopupKeyboard(cal);
#else
    XWidget_setFocus((XWidget*)cal->m_yearEdit);
#endif
    /* 解除弹层模态抓取——仅键盘缺席的兜底路径（键盘 popup 悬浮分支已
     * 自行夺取双抓取+原生捕获：此处的释放是空操作，而尾部补激活
     * activateWindow=SetForegroundWindow 带置顶，会把弹层抬回悬浮键
     * 盘之上遮挡键垫，故键盘弹出时整体跳过）。键盘缺席（类型拒绝/无
     * 宿主）时沿用原语义：抓取持有期间物理键入是死的——dispatchKeyEvent
     * 键盘抓取者优先（XWidget.c:1715-1716），数字键全进弹层容器
     * keyPress→非 Esc 转投日历（XDateTimeEdit.c:1854-1862）
     * →VX_calendar_keyPressEvent 数字键 XEvent_ignore，永远到不了已
     * 持焦点的 yearEdit；鼠标同抓使屏幕键盘面板按键也被直投弹层容器。
     * 解除=框架标志（releaseMouse/releaseKeyboard 仅当前抓取者匹配时
     * 清位）+平台双通道（win32 ReleaseCapture/SetFocus(NULL)）成对执
     * 行；副作用补救：平台解键盘抓取=OS 焦点悬空（win32 SetFocus(NULL)），
     * 解除后显式补激活弹层窗口恢复 OS 焦点链；框架焦点仍在 yearEdit，
     * 物理键入自此经 dispatchKeyEvent 焦点回退直达 yearEdit。仅弹层形
     * 态（容器 windowType=Popup，即 popupShow 抓过）才解除——嵌入式日
     * 历（宿主页常规子件）无模态抓取，盲解只会造成焦点空抖。 */
#if !XVIRTUALKEYBOARD_ON
    {
        XWidget* popupHost = XWidget_parentWidget((XWidget*)cal);
        if (popupHost &&
            XWidget_windowType(popupHost) == XWindowType_Popup) {
            XWindow* hostHandle = XWidget_windowHandle(popupHost);
            XWidget_releaseMouse(popupHost);
            XWidget_releaseKeyboard(popupHost);
            if (hostHandle) {
                XWindow_setMouseGrabEnabled(hostHandle, false);
                XWindow_setKeyboardGrabEnabled(hostHandle, false);
            }
            XWidget_activateWindow(popupHost);
        }
    }
#else
    {
        XVirtualKeyboard* kb = XGuiApplication_virtualKeyboard();
        if (!kb || !XVirtualKeyboard_popupVisible(kb)) {
            XWidget* popupHost = XWidget_parentWidget((XWidget*)cal);
            if (popupHost &&
                XWidget_windowType(popupHost) == XWindowType_Popup) {
                XWindow* hostHandle = XWidget_windowHandle(popupHost);
                XWidget_releaseMouse(popupHost);
                XWidget_releaseKeyboard(popupHost);
                if (hostHandle) {
                    XWindow_setMouseGrabEnabled(hostHandle, false);
                    XWindow_setKeyboardGrabEnabled(hostHandle, false);
                }
                XWidget_activateWindow(popupHost);
            }
        }
    }
#endif
    XWidget_update((XWidget*)cal);
}

/** @brief 结束年份就地编辑（对标 yearEdit editingFinished/Escape）。
 * @param commit true=提交编辑器年份（合法且在范围内则翻页）；false=取消。
 * @note 幂等：编辑器已隐藏时早退（editingFinished 与 hide 引发的
 *       focusOut 二次进入安全）。 */
static void xcal_endYearEdit(XCalendarWidget* cal, bool commit)
{
    int year;
    if (!cal || !cal->m_yearEdit) return;
    if (!XWidget_isVisible((XWidget*)cal->m_yearEdit)) return;
    year = 0;
    if (commit) {
        const char* text = XLineEdit_text(cal->m_yearEdit);
        if (text) {
            int i;
            int len = (int)XStrlen(text);
            bool allDigits = len > 0;
            for (i = 0; i < len && allDigits; ++i) {
                if (text[i] < '0' || text[i] > '9') allDigits = false;
                else year = year * 10 + (text[i] - '0');
            }
            if (allDigits && year >= 1 && year <= 9999 &&
                xcal_pageInRange(cal, year, cal->m_shownMonth))
                XCalendarWidget_setCurrentPage(cal, year, cal->m_shownMonth);
        }
    }
#if XVIRTUALKEYBOARD_ON
    xcal_yearEditDismissKeyboard(cal);
#endif
    XWidget_hide((XWidget*)cal->m_yearEdit);
    XWidget_setFocus((XWidget*)cal);
    /* 恢复弹层模态抓取（beginYearEdit 尾部解除的对称逆操作，popupShow
     * 同款双抓取对：框架 grabMouse/grabKeyboard 标志位+平台 SetCapture/
     * SetFocus(hwnd)；XMenu 子菜单关闭后父菜单原样重抓先例 XMenu.c:
     * 638-644）。越界收层/Esc 拦截重新回到抓取重路由承载。双门限：仅
     * 弹层形态（容器 windowType=Popup，与解除侧同判据——嵌入式日历无
     * 抓取可复）且日历弹层仍可见时恢复：随弹层收起进入本函数时
     * popupHide 已成对解抓（XDateTimeEdit.c:2100-2108），再抓无主；
     * yearEdit 已隐藏则本函数早退，此段不可达。注意：popupShow 的 1ms
     * 延迟平台抓取定时器此刻必然已触发清账（能进入年份编辑即弹层映射
     * 完成，远超 1ms），无残留定时器重新启用平台抓取的竞态（popupHide
     * 纪律 XDateTimeEdit.c:2095-2098 对应面）。 */
    {
        XWidget* popupHost = XWidget_parentWidget((XWidget*)cal);
        if (popupHost &&
            XWidget_windowType(popupHost) == XWindowType_Popup &&
            XWidget_isVisible(popupHost) &&
            XWidget_isVisible((XWidget*)cal)) {
            XWindow* hostHandle = XWidget_windowHandle(popupHost);
            XWidget_grabMouse(popupHost);
            XWidget_grabKeyboard(popupHost);
            if (hostHandle) {
                XWindow_setMouseGrabEnabled(hostHandle, true);
                XWindow_setKeyboardGrabEnabled(hostHandle, true);
            }
        }
    }
    XWidget_update((XWidget*)cal);
}

void XCalendarWidget_endYearEdit(XCalendarWidget* self)
{
    /* 公共收口（r2 项4）：不提交、幂等——编辑器未进入编辑态时
     * xcal_endYearEdit 早退。随日历弹层收起/重开调用，终结残留年编
     * 会话：m_yearEdit 以 explicitShow 显形，弹层隐藏/重现的可见性传
     * 播不收回它，残留会把旧缓冲文本（如 "2000"）覆在标题年份上并吞
     * 掉后续物理键入。 */
    if (!self) return;
    xcal_endYearEdit(self, false);
}

/** @brief 命中测试：本地坐标 → 网格日期（越出日网格/周号列/42 格返回
 *         false）。与绘制同源（xcal_gridLeft/xcal_dayColWidth）。 */
static bool xcal_dateAt(const XCalendarWidget* cal, const XPoint* pos,
                        XDate* out)
{
    int navY;
    int weekW;
    int dayAreaW;
    int col;
    int cell;
    if (!cal || !pos || !out) return false;
    navY = cal->m_navBarVisible ? XCAL_NAV_H : 0;
    if (pos->y < navY + XCAL_HEADER_H) return false;
    weekW = xcal_gridLeft(cal);
    dayAreaW = XWidget_width((XWidget*)cal) - weekW;
    if (dayAreaW <= 0 || pos->x < weekW || pos->x >= weekW + dayAreaW)
        return false;
    col = (pos->x - weekW) * 7 / dayAreaW;
    if (col < 0) col = 0;
    if (col > 6) col = 6;
    cell = ((pos->y - navY - XCAL_HEADER_H) / XCAL_ROW_H) * 7 + col;
    /* 42 格网格之外（控件高于 6 行网格时的下方空白）不命中。 */
    if (cell < 0 || cell >= XCAL_ROWS * 7) return false;
    /* 命中日期按当前历法排布的网格取（对标 Qt QCalendarModel::dateForCell；
     * 邻月格子同样可点选）。 */
    *out = xcal_cellDate(cal, cell / 7, cell % 7);
    if (!XDate_isValid(out)) return false;
    return true;
}

/** @brief 鼠标按下（对标 QCalendarView::mousePressEvent）：
 *         - 导航条：左/右箭头翻月、年份文本进就地编辑、**月份文本弹月份
 *           菜单**（Qt monthButton→monthMenu）；
 *         - 日期格：本库只在按下时记候选（m_pressValid/m_pressDate），
 *           选中与 clicked 都留到**释放**时（Qt 在 mouseReleaseEvent 发
 *           changeDate+clicked，gap 108）——NoSelection 模式不发 clicked。 */
static void VX_calendar_mousePressEvent(XWidget* self, XEvent* event)
{
    XCalendarWidget* cal = (XCalendarWidget*)self;
    XMouseEvent* me = (XMouseEvent*)event;
    XPoint pos;
    int navY;
    XDate d;
    if (!cal || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS) return;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) {
        XEvent_ignore(event);
        return;
    }
    pos = XMouseEvent_position(me);
    navY = cal->m_navBarVisible ? XCAL_NAV_H : 0;
    /* 导航条命中（与绘制 xcal_arrowRect/xcal_titleLayout 同源；对标 Qt
     * prevMonth/nextMonth 点击翻月、yearButton 点击进入 yearEdit、
     * monthButton 点击弹 monthMenu）。 */
    if (cal->m_navBarVisible && pos.y <= navY) {
        XRect arrowPrev;
        XRect arrowNext;
        arrowPrev = xcal_arrowRect(cal, -1);
        arrowNext = xcal_arrowRect(cal, 1);
        if (XRect_contains(&arrowPrev, pos.x, pos.y)) {
            /* 上一月（越下界不再翻页，对标 Qt updateMonthMenu 的
             * prevEnabled 判据）。 */
            int m = cal->m_shownMonth - 1;
            int y2 = cal->m_shownYear;
            if (m < 1) { m = 12; --y2; }
            if (xcal_pageInRange(cal, y2, m))
                XCalendarWidget_setCurrentPage(cal, y2, m);
        } else if (XRect_contains(&arrowNext, pos.x, pos.y)) {
            /* 下一月（越上界不再翻页）。 */
            int m = cal->m_shownMonth + 1;
            int y2 = cal->m_shownYear;
            if (m > 12) { m = 1; ++y2; }
            if (xcal_pageInRange(cal, y2, m))
                XCalendarWidget_setCurrentPage(cal, y2, m);
        } else {
            XRect yearR;
            XRect monthR;
            /* 年份文本点击：进入就地编辑（对标 yearEdit 覆盖
             * yearButton，数字键入 + Enter 提交 / Esc 取消，见
             * keyPressEvent）。命中矩形=标题布局的年份子矩形（与绘制
             * 同源，xcal_titleLayout）。 */
            if (xcal_titleLayout(cal, &yearR, &monthR) >= 0 &&
                XRect_contains(&yearR, pos.x, pos.y)) {
                xcal_beginYearEdit(cal);
            } else if (XRect_contains(&monthR, pos.x, pos.y)) {
                /* 月份文本点击：弹 12 个月份条目（gap 104）。 */
                xcal_showMonthMenu(cal);
            }
        }
        XEvent_accept(event);
        return;
    }
    if (!xcal_dateAt(cal, &pos, &d)) { XEvent_ignore(event); return; }
    if (!xcal_inRange(cal, &d)) { XEvent_ignore(event); return; }
    if (cal->m_selectionMode == (int)XCalendarSelectionMode_NoSelection) {
        /* NoSelection 模式不选不发（对标 Qt readOnly 分支）。 */
        cal->m_pressValid = false;
        XEvent_accept(event);
        return;
    }
    /* 只记候选，选中/clicked 留到释放（Qt validDateClicked）。 */
    cal->m_pressDate = d;
    cal->m_pressValid = true;
    XEvent_accept(event);
}

/** @brief 鼠标释放（对标 QCalendarView::mouseReleaseEvent）：按下命中过
 *         有效日期且释放点仍是有效日期时，先改选中再发 clicked。
 *         此前本库在按下即选中并发 clicked——点击了却「松手前就触发」，
 *         按住拖出也无法取消（gap 108）。 */
static void VX_calendar_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XCalendarWidget* cal = (XCalendarWidget*)self;
    XMouseEvent* me;
    XPoint pos;
    XDate d;
    if (!cal || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE) {
        XClass_Parent(XWidget, EXWidget_MouseReleaseEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) {
        XEvent_ignore(event);
        return;
    }
    if (cal->m_pressValid) {
        pos = XMouseEvent_position(me);
        if (xcal_dateAt(cal, &pos, &d) && xcal_inRange(cal, &d)) {
            if (cal->m_selectionMode !=
                (int)XCalendarSelectionMode_NoSelection) {
                XCalendarWidget_setSelectedDate(cal, &d);
                xcal_emitDate(cal, (size_t)XCalendarWidget_clicked_signal,
                              &d);
            }
        }
        cal->m_pressValid = false;
    }
    XEvent_accept(event);
}

/** @brief 鼠标双击（对标 QCalendarView::mouseDoubleClickEvent）：双击
 *         **当前选中日期**时发 activated（qcalendarwidget.cpp:1452-1466
 *         `if (date == calendarModel->m_date && !styleHint(...))
 *         emit editingFinished();`，由 _q_editingFinished 转 activated，
 *         qcalendarwidget.cpp:2007-2010）。此前 X 侧只认键盘/导航器，
 *         双击当前日期零 activated。单击的选中/clicked 仍走 mouseRelease
 *         路径，此处只补 activated，不重复发 clicked。 */
static void VX_calendar_mouseDoubleClickEvent(XWidget* self, XEvent* event)
{
    XCalendarWidget* cal = (XCalendarWidget*)self;
    XMouseEvent* me;
    XPoint pos;
    XDate d;
    if (!cal || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK) {
        XClass_Parent(XWidget, EXWidget_MouseDoubleClickEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) != XMouseButton_LeftButton) {
        XEvent_ignore(event);
        return;
    }
    pos = XMouseEvent_position(me);
    if (cal->m_selectionMode != (int)XCalendarSelectionMode_NoSelection &&
        xcal_dateAt(cal, &pos, &d) &&
        xcal_inRange(cal, &d) &&
        XDate_compare(&d, &cal->m_selected) == 0) {
        xcal_emitDate(cal, (size_t)XCalendarWidget_activated_signal, &d);
    }
    XEvent_accept(event);
}

/** @brief 键盘按下（对标 QCalendarView::keyPressEvent 与 QTableView 光标
 *         语义）：方向键移选中（左/右 ±1 天、上/下 ∓/±7 天）、Home/End
 *         周首/周末、PageUp/PageDown 翻月（不改选中，对标 showPreviousMonth
 *         /showNextMonth）、Return/Enter 发 activated（QCalendarView 发
 *         editingFinished → QCalendarWidget 转 activated）；NoSelection
 *         模式下移动选区不生效。年份就地编辑态优先吸收数字/退格/回车/
 *         Esc。其余按键忽略。 */
static void VX_calendar_keyPressEvent(XWidget* self, XEvent* event)
{
    XCalendarWidget* cal = (XCalendarWidget*)self;
    XKeyEvent* ke;
    int key;
    if (!cal || !event ||
        XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) {
        XClass_Parent(XWidget, EXWidget_KeyPressEvent,
                      void (*)(XWidget*, XEvent*)) (self, event);
        return;
    }
    ke = (XKeyEvent*)event;
    key = XKeyEvent_key(ke);
    /* 日期文本导航器优先（对标 Qt 在 QCalendarView 上装的
     * QCalendarTextNavigator 事件过滤器：数字键开层，会话期吞掉全部按键、
     * Enter 提交、Esc 取消）。 */
    if (xcal_navHandleKey(cal, ke)) {
        XEvent_accept(event);
        return;
    }
    /* 年份就地编辑键入由编辑控件自身处理（数字/退格/光标），Return/
     * editingFinished 经信号提交、Esc 经事件过滤器取消——本控件不再
     * 手绘捕获（真实编辑控件接入了输入法/屏幕键盘链路）。 */
    if (key == XKey_Left || key == XKey_Right || key == XKey_Up ||
        key == XKey_Down) {
        /* 方向键移动选中（NoSelection 不移动）；越界由日期算法与范围
         * 钳位共同承担。 */
        if (cal->m_selectionMode == (int)XCalendarSelectionMode_NoSelection) {
            XEvent_accept(event);
            return;
        }
        {
            int days = (key == XKey_Left) ? -1
                     : (key == XKey_Right) ? 1
                     : (key == XKey_Up) ? -7 : 7;
            XDate d = XDate_addDays(&cal->m_selected, days);
            if (xcal_inRange(cal, &d))
                XCalendarWidget_setSelectedDate(cal, &d);
        }
        XEvent_accept(event);
        return;
    }
    if (key == XKey_Home || key == XKey_End) {
        if (cal->m_selectionMode != (int)XCalendarSelectionMode_NoSelection) {
            /* 周首/周末（按每周首日折算，对标 QTableView 行内首末列）。 */
            int dow = XDate_dayOfWeek(&cal->m_selected);
            int anchor = (cal->m_firstDayOfWeek >= 1 &&
                          cal->m_firstDayOfWeek <= 7)
                             ? cal->m_firstDayOfWeek : 1;
            int off = (dow - anchor + 7) % 7;
            XDate d = XDate_addDays(&cal->m_selected,
                                    (key == XKey_Home) ? -off : (6 - off));
            if (xcal_inRange(cal, &d))
                XCalendarWidget_setSelectedDate(cal, &d);
        }
        XEvent_accept(event);
        return;
    }
    if (key == XKey_PageUp || key == XKey_PageDown) {
        /* 翻月不改选中（对标 Qt PageUp/Down 翻页；API 路径同
         * showPreviousMonth/showNextMonth，含范围判据）。 */
        if (key == XKey_PageUp) XCalendarWidget_showPreviousMonth(cal);
        else XCalendarWidget_showNextMonth(cal);
        XEvent_accept(event);
        return;
    }
    if (key == XKey_Return || key == XKey_Enter) {
        /* 激活当前选中（对标 QCalendarView Return → editingFinished →
         * QCalendarWidget 发 activated(currentDate)）。 */
        if (cal->m_selectionMode != (int)XCalendarSelectionMode_NoSelection) {
            XDate d = cal->m_selected;
            xcal_emitDate(cal, (size_t)XCalendarWidget_activated_signal, &d);
        }
        XEvent_accept(event);
        return;
    }
    XEvent_ignore(event);
}

/** @brief 失焦（对标 QWidget::focusOutEvent 默认 update）：在途日期文本
 *         会话立即提交（任务契约，差异 ④；Qt 导航器不处理 FocusOut），
 *         随后交父类默认实现。 */
static void VX_calendar_focusOutEvent(XWidget* self, XEvent* event)
{
    XCalendarWidget* cal = (XCalendarWidget*)self;
    if (cal) xcal_navFocusOut(cal->m_dateNavigator);
    XClass_Parent(XWidget, EXWidget_FocusOutEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/** @brief 年份编辑器事件过滤（Esc=取消就地编辑；其余键交编辑控件——
 *         数字/退格/光标由其自身处理，虚拟键盘输入经输入法管线进同一路径）。 */
static bool VXCalendarWidget_eventFilter(XObject* self, XObject* watched,
                                         XEvent* event)
{
    XCalendarWidget* cal = (XCalendarWidget*)self;
    if (!cal || !watched || watched != (XObject*)cal->m_yearEdit) return false;
    if (event && XEvent_type(event) == XEVENT_TYPE_KEY_PRESS &&
        XKeyEvent_key((XKeyEvent*)event) == XKey_Escape) {
        xcal_endYearEdit(cal, false);
        return true;
    }
    return false;
}

/** @brief 反初始化：释放年份编辑器后调父类（日历经 delete_base 释放，
 *         弹层关闭/控件销毁路径均可达）。 */
static void VXCalendarWidget_deinit(XCalendarWidget* self)
{
    if (!self) return;
    /* 日期文本导航器（自有对象；不挂子对象树——显式释放）。在途会话按
     * 「不提交」收口（析构路径不产生选中变更/信号，deinit 只停表收起）。 */
    if (self->m_dateNavigator) {
        xcal_navDestroy(self->m_dateNavigator);
        self->m_dateNavigator = NULL;
    }
    if (self->m_yearEdit) {
        XClassDelete(self->m_yearEdit);
        self->m_yearEdit = NULL;
    }
    XClass_Deinit_Parent(XWidget, (XWidget*)self);
}
/** @brief 滚轮翻页（对标 QCalendarView::wheelEvent：angleDelta.y 每 15°
 *         一步、正角度翻上一月（addMonths(-numSteps) 负向）、不改选中）。 */
static void VX_calendar_wheelEvent(XWidget* self, XEvent* event)
{
    XCalendarWidget* cal = (XCalendarWidget*)self;
    XWheelEvent* we;
    XPoint delta;
    int steps;
    if (!cal || !event || XEvent_type(event) != XEVENT_TYPE_WHEEL) {
        XClass_Parent(XWidget, EXWidget_WheelEvent,
                      void (*)(XWidget*, XEvent*)) (self, event);
        return;
    }
    we = (XWheelEvent*)event;
    delta = XWheelEvent_angleDelta(we);
    steps = (delta.y / 8) / 15;
    if (steps == 0) steps = (delta.y > 0) ? 1 : ((delta.y < 0) ? -1 : 0);
    while (steps > 0) {
        XCalendarWidget_showPreviousMonth(cal);
        --steps;
    }
    while (steps < 0) {
        XCalendarWidget_showNextMonth(cal);
        ++steps;
    }
    XEvent_accept(event);
}

/* ==================== 生命周期与虚表 ==================== */

XVtable* XCalendarWidget_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XCalendarWidget)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VX_calendar_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VX_calendar_mousePressEvent);
    /* 释放才是「选定 + clicked」的时点（对标 QCalendarView::mouseReleaseEvent）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VX_calendar_mouseReleaseEvent);
    /* [2026-12-11 第五波 WIDGET] 双击当前日期发 activated（对标
     * QCalendarView::mouseDoubleClickEvent → editingFinished → activated）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseDoubleClickEvent,
                             VX_calendar_mouseDoubleClickEvent);
    /* 键盘导航/激活与滚轮翻页（对标 QCalendarView keyPressEvent/
     * wheelEvent：方向键移选中、PageUp/Down 翻月、Return 发 activated、
     * 滚轮翻页不改选中；年份就地编辑键入亦在此分派）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent,
                             VX_calendar_keyPressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ChangeEvent,
                             VX_calendar_changeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_WheelEvent,
                             VX_calendar_wheelEvent);
    /* 失焦提交在途日期文本会话（任务契约；见 xcal_navFocusOut）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_FocusOutEvent,
                             VX_calendar_focusOutEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_EventFilter,
                             VXCalendarWidget_eventFilter);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXCalendarWidget_deinit);
    return XVTABLE_DEFAULT;
}

void XCalendarWidget_init(XCalendarWidget* self, XWidget* parent,
                          XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XWidget_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XCalendarWidget);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    XMemset(&self->m_selected, 0, sizeof(XDate));
    /* 对标 QCalendarWidgetPrivate::init 的 setSelectedDate(QDate::
     * currentDate())：初始选中与展示页为今天——修复 night #67：此前
     * 硬编码 2026-09-09，既非今日也无从体现"今日/选中"语义。 */
    self->m_selected = XDate_currentDate();
    /* 显示页按当前历法推导（构造时历法缺省 Gregorian ⇒ 与公历一致；
     * 后续 setCalendar 会按新历法重算，见 XCalendarWidget_setCalendar）。 */
    xcal_pageOfDate(self, &self->m_selected,
                    &self->m_shownYear, &self->m_shownMonth);
    /* [GAP-02] 每周首日缺省取区域设置（对标 Qt 6.8 QCalendarModel 构造
     * `m_firstDay(QLocale().firstDayOfWeek())`，qcalendarwidget.cpp:945）：
     * 多数地区 Monday(1)、美式 en_US=Sunday(7)；区域名未知时回 CLDR 默认
     * Monday。此前硬编码 1，与美式 locale 不符。显式 setFirstDayOfWeek
     * 的后续 LocaleChange 同样按新区域重设（Qt 无「显式设置」标志）。 */
    self->m_firstDayOfWeek = xcal_localeFirstDay(self);
    self->m_gridVisible = false;
    self->m_navBarVisible = true;
    self->m_selectionMode = (int)XCalendarSelectionMode_SingleSelection;
    /* [范围默认对齐 Qt 6.8 2026-11-11，gap 106] QCalendarWidgetPrivate
     * 的 m_minimumDate/m_maximumDate = QDate::fromJulianDay(1) /
     * 9999-12-31（qcalendarwidget.cpp:2531-2534/2587-2590；本机探针
     * minimumDate() 的 julianDay()==1）。此前本库用「未设置」表达无界，
     * 与 Qt 的可查询默认值不同。 */
    self->m_min = xcal_dateFromJulianDay(1);
    self->m_max = XDate_create_date(9999, 12, 31);
    self->m_minSet = true;
    self->m_maxSet = true;
    self->m_pressValid = false;
    self->m_monthMenu = NULL;
    /* 尺寸由字体度量推导（sizeHint==minimumSizeHint，gap 107）；初始
     * 尺寸取提示值（此前固定 280x200）。 */
    xcal_updateSizeHint(self);
    {
        XSize hint = XWidget_sizeHint_base((XWidget*)self);
        XWidget_resize((XWidget*)self, hint.width, hint.height);
    }

    /* 对标 Qt 6.8 探针：isDateEditEnabled() 缺省 true。 */
    self->m_dateEditEnabled = true;
    /* 对标 Qt 6.8 探针：verticalHeaderFormat() 缺省 1=ISOWeekNumbers
     * （枚举数值按 Qt：0=NoVerticalHeader、1=ISOWeekNumbers）。 */
    self->m_verticalHeaderFormat =
        (int)XCalendarVerticalHeaderFormat_ISOWeekNumbers;
    self->m_headerTextFormat = 0;
    self->m_weekdayTextFormat = 0;
    /* 对标 QCalendarWidget::horizontalHeaderFormat 默认 ShortDayNames。 */
    self->m_horizontalHeaderFormat =
        (int)XCalendarHorizontalHeaderFormat_ShortDayNames;
    self->m_dateEditAcceptDelay = 1500; /* Qt 默认 1500ms */
    /* 日期文本导航器：构造即建（对标 QCalendarWidget 构造里的
     * `m_navigator = new QCalendarTextNavigator(this)` +
     * `setDateEditEnabled(true)`，qcalendarwidget.cpp:2164-2165）。
     * 创建失败时退化为无导航器（键路径/绘制路径均判 NULL）。 */
    self->m_dateNavigator = xcal_navCreate(self);
    /* 年份就地编辑器懒创建（beginYearEdit 首次进入时构造）。 */
    self->m_yearEdit = NULL;
    /* 对标 QCalendarWidget 焦点策略 StrongFocus（键盘导航需要可达焦点；
     * 弹层内经键盘抓取直投本控件，不依赖焦点链）。 */
    XWidget_setFocusPolicy((XWidget*)self, XWidgetFocusPolicy_StrongFocus);
}

XCalendarWidget* XCalendarWidget_create_ex(XMemoryType memory,
                                           XWidget* parent, XWidgetFlags flags)
{
    XCalendarWidget* self =
        (XCalendarWidget*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XCalendarWidget_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 公共 API ==================== */

XDate XCalendarWidget_selectedDate(const XCalendarWidget* self)
{
    XDate d;
    XMemset(&d, 0, sizeof(d));
    if (self) d = self->m_selected;
    return d;
}

void XCalendarWidget_setSelectedDate(XCalendarWidget* self, const XDate* date)
{
    XDate oldSelected;
    int oldYear;
    int oldMonth;
    if (!self || !date) return;
    /* 对标 QCalendarWidget::setSelectedDate（qcalendarwidget.cpp:2303-
     * 2320）：无效日期直接忽略（`if (!date.isValid()) return;`）。 */
    if (!XDate_isValid(date)) return;
    /* 同值早退（对标 Qt QCalendarWidget::setSelectedDate 的同日期直接
     * return：重复设置同值不重发 selectionChanged、不重置显示页）——
     * 亦是日历弹层每次开启前同步选中态时保持零信号副作用的依赖点。 */
    if (XDate_compare(&self->m_selected, date) == 0) return;
    oldSelected = self->m_selected;
    oldYear = self->m_shownYear;
    oldMonth = self->m_shownMonth;
    self->m_selected = *date;
    xcal_clampToRange(self);
    /* 显示页按**当前历法**推导（公历下与原实现逐值相同）。 */
    xcal_pageOfDate(self, &self->m_selected,
                    &self->m_shownYear, &self->m_shownMonth);
    xcal_updateMonthMenu(self);
    /* Qt 顺序：setDate → showMonth（跨月时先发 currentPageChanged，
     * qcalendarwidget.cpp:1937-1944）→ emit selectionChanged（:2319）。
     * 此前本函数只发 selectionChanged 不翻页信号，导航器提交跨月时
     * 听不到 currentPageChanged；现按 Qt 补齐（同月仍是零页信号）。 */
    if (oldYear != self->m_shownYear || oldMonth != self->m_shownMonth)
        xcal_emitPageChanged(self);
    xcal_emitSelectionChanged(self);
    /* [局部刷新 2026-11-22] 显示页未变 ⇒ 画面只变「旧格去高亮 + 新格
     * 加高亮」两处：按 updateCell 收窄标脏（非当前网格内的旧选中日期
     * 被忽略，天然不需要擦除）。翻页则整张网格/标题都变 ⇒ 仍整板。 */
    if (oldYear != self->m_shownYear || oldMonth != self->m_shownMonth) {
        XWidget_update((XWidget*)self);
    } else {
        xcal_updateCell(self, &oldSelected);
        xcal_updateCell(self, &self->m_selected);
    }
}

void XCalendarWidget_updateCell(XCalendarWidget* self, const XDate* date)
{
    xcal_updateCell(self, date);
}

int XCalendarWidget_yearShown(const XCalendarWidget* self)
{
    return self ? self->m_shownYear : 0;
}

int XCalendarWidget_monthShown(const XCalendarWidget* self)
{
    return self ? self->m_shownMonth : 0;
}

const char* XCalendarWidget_monthName(const XCalendarWidget* self, int month)
{
    return xcal_calendarMonthName(self, month);
}

void XCalendarWidget_setCurrentPage(XCalendarWidget* self, int year, int month)
{
    if (!self) return;
    /* 同页早退：currentPageChanged 仅随实际翻页发射、不重复重绘
     * （对标 Qt showMonth 的变化判据）。 */
    if (self->m_shownYear == year && self->m_shownMonth == month) return;
    /* 翻页前收起年份编辑器（不提交——页已按新值/箭头翻动，编辑缓冲
     * 作废；XDateEdit/XTimeEdit 弹层点选日期路径经此收起编辑器）。 */
    if (self->m_yearEdit &&
        XWidget_isVisible((XWidget*)self->m_yearEdit)) {
        XWidget_hide((XWidget*)self->m_yearEdit);
        XWidget_setFocus((XWidget*)self);
    }
    self->m_shownYear = year;
    /* [2026-11-23 C3] 对齐 Qt 6.8：**原样存储** year/month——Qt
     * `QCalendarWidgetPrivate::showMonth`（qcalendarwidget.cpp:1937-1949）
     * 直接 `m_model->showMonth(year, month)` 并 `emit currentPageChanged(
     * year, month)`，不钳位；本机 Qt 6.8.3 探针：setCurrentPage(2024,13)
     * ⇒ monthShown()==13、信号载荷 (2024,13)，页面渲染为空网格（仅年份
     * 标题）。原实现在此钳到 1..12 属登记偏差，现撤销：越界月由下游
     * `xcal_shownMonthFirst`/`xcal_shownMonthDays` 自然给出无效日期与 0
     * 天数 ⇒ 空网格，与 Qt 的可观察结果一致。 */
    self->m_shownMonth = month;
    /* 翻页后月份菜单的可用条目随显示年/范围变化（Qt updateMonthMenu）。 */
    xcal_updateMonthMenu(self);
    xcal_emitPageChanged(self);
    XWidget_update((XWidget*)self);
}

XDate XCalendarWidget_minimumDate(const XCalendarWidget* self)
{
    /* 构造即已设置（儒略日 1，对齐 Qt）；未设置分支保留给防御性调用。 */
    if (self && self->m_minSet) return self->m_min;
    return XDate_create();
}

void XCalendarWidget_setMinimumDate(XCalendarWidget* self, const XDate* date)
{
    XDate oldDate;
    if (!self || !date) return;
    /* 对标 QCalendarWidget::setMinimumDate（qcalendarwidget.cpp:2512-
     * 2531）：无效日期直接忽略（Qt `if (!date.isValid() || ...) return;`）。 */
    if (!XDate_isValid(date)) return;
    oldDate = self->m_selected;
    self->m_min = *date;
    self->m_minSet = true;
    /* 对标 QCalendarModel::setMinimumDate（qcalendarwidget.cpp:1200-1211）：
     * 最小值越过最大值时把最大值抬到最小值，范围保持合法。 */
    if (self->m_maxSet && XDate_compare(&self->m_max, &self->m_min) < 0)
        self->m_max = self->m_min;
    /* 尾段（钳位/翻页/单次 selectionChanged/月份菜单）抽公共口
     * xcal_applyRange（P0-21，行为与原内联段一致）。 */
    xcal_applyRange(self, &oldDate);
}

void XCalendarWidget_clearMinimumDate(XCalendarWidget* self)
{
    XDate d;
    if (!self) return;
    /* 对标 QCalendarWidget::clearMinimumDate（qcalendarwidget.cpp:
     * 2531-2534）：复位为儒略日 1 并走 setMinimumDate 的钳位/通知路径。 */
    d = xcal_dateFromJulianDay(1);
    XCalendarWidget_setMinimumDate(self, &d);
}

XDate XCalendarWidget_maximumDate(const XCalendarWidget* self)
{
    /* 同 minimumDate：构造即已设置为 9999-12-31（对齐 Qt）。 */
    if (self && self->m_maxSet) return self->m_max;
    return XDate_create();
}

void XCalendarWidget_setMaximumDate(XCalendarWidget* self, const XDate* date)
{
    XDate oldDate;
    if (!self || !date) return;
    /* 对标 QCalendarWidget::setMaximumDate（qcalendarwidget.cpp:2568-
     * 2587）：无效日期直接忽略。 */
    if (!XDate_isValid(date)) return;
    oldDate = self->m_selected;
    self->m_max = *date;
    self->m_maxSet = true;
    /* 对标 QCalendarModel::setMaximumDate（qcalendarwidget.cpp:1213-1224）：
     * 最大值低于最小值时把最小值降到最大值，范围保持合法。 */
    if (self->m_minSet && XDate_compare(&self->m_min, &self->m_max) > 0)
        self->m_min = self->m_max;
    /* 尾段抽公共口 xcal_applyRange（P0-21，行为与原内联段一致）。 */
    xcal_applyRange(self, &oldDate);
}

void XCalendarWidget_clearMaximumDate(XCalendarWidget* self)
{
    XDate d;
    if (!self) return;
    /* 对标 QCalendarWidget::clearMaximumDate（qcalendarwidget.cpp:
     * 2587-2590）：复位为 9999-12-31。 */
    d = XDate_create_date(9999, 12, 31);
    XCalendarWidget_setMaximumDate(self, &d);
}

int XCalendarWidget_firstDayOfWeek(const XCalendarWidget* self)
{
    return self ? self->m_firstDayOfWeek : 1;
}

void XCalendarWidget_setFirstDayOfWeek(XCalendarWidget* self, int dayOfWeek)
{
    if (!self) return;
    /* 钳到 [1,7]：非法值不进旋转公式（0/8 会让 firstCol 计算错位）；
     * 与 getter 的合法域自洽（对标 QCalendarModel::setFirstColumnDay 的
     * 同值早退，qcalendarwidget.cpp:1267-1273）。 */
    if (dayOfWeek < XLOCALE_FIRST_DAY_MIN) dayOfWeek = XLOCALE_FIRST_DAY_MIN;
    if (dayOfWeek > XLOCALE_FIRST_DAY_MAX) dayOfWeek = XLOCALE_FIRST_DAY_MAX;
    if (dayOfWeek == self->m_firstDayOfWeek) return;
    self->m_firstDayOfWeek = dayOfWeek;
    /* 显式设置**不粘滞**：Qt 的 LocaleChange 无条件按新区域覆盖
     * （qcalendarwidget.cpp:3101-3102，无 m_firstDaySet 类标志）。 */
    XWidget_update((XWidget*)self);
}

/* ==================== calendar()/setCalendar()（对标 QCalendarWidget） ==================== */

XCalendar XCalendarWidget_calendar(const XCalendarWidget* self)
{
    /* 缺省 Gregorian（QCalendarWidget 构造即 QCalendar()）：
     * m_calendarSystem 在 init 的 XMemset 里清零，正好等于
     * XCalendarSystem_Gregorian=0；此处仍做有效性兜底，防止外部写坏字段。 */
    int sys = self ? self->m_calendarSystem : (int)XCalendarSystem_Gregorian;
    XCalendar cal = XCalendar_create_system(sys);
    if (!XCalendar_isValid(&cal))
        cal = XCalendar_create();  /* 回落默认 Gregorian */
    return cal;
}

void XCalendarWidget_setCalendar(XCalendarWidget* self, const XCalendar* calendar)
{
    int sys;
    if (!self || !calendar) return;
    /* 无效历法忽略（对齐 Qt 只接受有效 QCalendar 的口径）。 */
    if (!XCalendar_isValid(calendar)) return;
    sys = XCalendar_system(calendar);
    if (self->m_calendarSystem == sys) return; /* 同值早退（避免无谓重绘） */
    self->m_calendarSystem = sys;
    /* 换历法后显示页按**新历法**重算（对标 Qt QCalendarModel::setCalendar：
     * `m_shownYear = m_date.year(c); m_shownMonth = m_date.month(c);`
     * qcalendarwidget.cpp:1180-1189）——网格随之改排为该历法下的
     * 首日/周长/天数。 */
    xcal_pageOfDate(self, &self->m_selected,
                    &self->m_shownYear, &self->m_shownMonth);
    /* 月名数据源随历法切换（罗马历族区域表 ↔ Jalali/IslamicCivil 各自的
     * 月名表）⇒ 已建菜单条目文本重刷（对标 Qt updateMonthMenuNames 的
     * 「数据源变化即重刷」语义，qcalendarwidget.cpp:1847-1855）。 */
    xcal_updateMonthMenuNames(self);
    xcal_updateMonthMenu(self);
    XWidget_update((XWidget*)self);
}

XDate XCalendarWidget_dateAt(const XCalendarWidget* self, int row, int column)
{
    if (!self || row < 0 || row >= XCAL_ROWS || column < 0 || column >= 7)
        return XDate_create();
    return xcal_cellDate(self, row, column);
}

XString* XCalendarWidget_cellText(const XCalendarWidget* self, int row,
                                  int column)
{
    XString* out = XString_create();
    XDate d;
    char buf[16];
    if (!out) return NULL;
    if (!self || row < 0 || row >= XCAL_ROWS || column < 0 || column >= 7) {
        XString_assign_utf8(out, "");
        return out;
    }
    d = xcal_cellDate(self, row, column);
    if (!XDate_isValid(&d)) {
        XString_assign_utf8(out, "");
        return out;
    }
    XSnprintf(buf, sizeof(buf), "%d", xcal_cellDayNumber(self, &d));
    XString_assign_utf8(out, buf);
    return out;
}

bool XCalendarWidget_isGridVisible(const XCalendarWidget* self)
{
    return self ? self->m_gridVisible : false;
}
void XCalendarWidget_setGridVisible(XCalendarWidget* self, bool visible)
{
    if (!self) return;
    self->m_gridVisible = visible;
    /* Qt 在网格显示时给 cell 宽高各 +1（qcalendarwidget.cpp:2225-2228）。 */
    xcal_updateSizeHint(self);
    XWidget_update((XWidget*)self);
}

bool XCalendarWidget_isNavigationBarVisible(const XCalendarWidget* self)
{
    /* NULL 回退与 init 默认一致（导航栏默认 true），避免 getter 空值
     * 与构造默认互相矛盾。 */
    return self ? self->m_navBarVisible : true;
}

void XCalendarWidget_setNavigationBarVisible(XCalendarWidget* self, bool visible)
{
    if (!self) return;
    self->m_navBarVisible = visible;
    /* 导航条高计入 sizeHint（对齐 Qt minimumSizeHint 的 headerSize.height）。 */
    xcal_updateSizeHint(self);
    XWidget_update((XWidget*)self);
}

int XCalendarWidget_selectionMode(const XCalendarWidget* self)
{
    return self ? self->m_selectionMode : 0;
}

void XCalendarWidget_setSelectionMode(XCalendarWidget* self, int mode)
{
    if (!self) return;
    self->m_selectionMode = mode;
    /* 对标 QCalendarWidget::setSelectionMode（qcalendarwidget.cpp:2798-
     * 2804）：navigator 使能 = dateEditEnabled && mode != NoSelection，
     * 切换走 setNavigatorEnabled（:1713-1733）。与 F2 的 setDateEditEnabled
     * 共用同一抑制位 m_suppressCommit：切到 NoSelection 只「断开」导航器
     * （抑制提交），**不**立即停表收层——在途文本层留到确认定时器到期才
     * 自然收层，到期不落日期（Qt 已断开 dateChanged/editingFinished ⇒
     * applyDate 的 emit 无接收者；removeDateLabel 照常收层，:652-693/
     * :765-771）。切回 SingleSelection 且 dateEditEnabled 时清抑制（Qt
     * 重连）；dateEditEnabled=false 时仍保持断开。 */
    if (self->m_dateNavigator) {
        if (mode == (int)XCalendarSelectionMode_NoSelection) {
            if (self->m_dateNavigator->m_open)
                self->m_dateNavigator->m_suppressCommit = 1;
        } else if (self->m_dateEditEnabled) {
            self->m_dateNavigator->m_suppressCommit = 0;
        }
    }
}

/* ==================== 信号 ==================== */

void* XCalendarWidget_clicked_signal(XCalendarWidget* self, const XDate* date)
{
    (void)self; (void)date;
    return (void*)(size_t)XCalendarWidget_clicked_signal;
}

void* XCalendarWidget_activated_signal(XCalendarWidget* self, const XDate* date)
{
    (void)self; (void)date;
    return (void*)(size_t)XCalendarWidget_activated_signal;
}

void* XCalendarWidget_selectionChanged_signal(XCalendarWidget* self)
{
    (void)self;
    return (void*)(size_t)XCalendarWidget_selectionChanged_signal;
}

void* XCalendarWidget_currentPageChanged_signal(XCalendarWidget* self, int year, int month)
{
    (void)self; (void)year; (void)month;
    return (void*)(size_t)XCalendarWidget_currentPageChanged_signal;
}
































/* ==================== Task 2.5：日历补充 API ====================
 * 注：weekNumber/isDateSelected/setShowTodayDate/isShowTodayDate/
 * todayDate/showTodayPage 六个自造 API 已删除（冗余清理）：QCalendarWidget
 * 无对应公开符号，且全仓（Src/Test/App）无消费者；今日标记行为恒开
 * （对标 Qt 日历恒下划线标今日）。 */

void XCalendarWidget_setDateEditEnabled(XCalendarWidget* self, bool enable)
{
    if (!self) return;
    /* 同值早退（对标 qcalendarwidget.cpp:2945-2950 的 `if (...) return;`）。 */
    if (self->m_dateEditEnabled == enable) return;
    self->m_dateEditEnabled = enable;
    /* 禁能语义对齐 Qt setNavigatorEnabled(false)（qcalendarwidget.cpp:
     * 1713-1733）：只断开 dateChanged/editingFinished 并移除事件过滤器，
     * **不停**确认定时器、不 removeDateLabel ⇒ 在途文本层留到原定时器
     * 到期：到期 applyDate 因已断连不提交，随即自然收层（:652-693/:765-771）。
     * 本库用 m_suppressCommit 承载「已断连」：到期槽/其它提交路径只收层
     * 不落日期；此期间重新使能即清除抑制（对应 Qt 重连），到期照常提交。 */
    if (self->m_dateNavigator) {
        if (!enable && self->m_dateNavigator->m_open)
            self->m_dateNavigator->m_suppressCommit = 1;
        else if (enable &&
                 self->m_selectionMode !=
                     (int)XCalendarSelectionMode_NoSelection)
            /* Qt 的 setNavigatorEnabled 是 `enable && selectionMode !=
             * NoSelection` 才重连（qcalendarwidget.cpp:2948-2949 +
             * :1713-1733）——NoSelection 下不重连，到期仍不提交。 */
            self->m_dateNavigator->m_suppressCommit = 0;
    }
    XWidget_update((XWidget*)self);
}
bool XCalendarWidget_isDateEditEnabled(const XCalendarWidget* self)
{ return self ? self->m_dateEditEnabled : true; }

void XCalendarWidget_setHeaderTextFormat(XCalendarWidget* self, int fmt)
{ if (self) self->m_headerTextFormat = fmt; }
void XCalendarWidget_setWeekdayTextFormat(XCalendarWidget* self, int fmt)
{ if (self) self->m_weekdayTextFormat = fmt; }

void XCalendarWidget_setVerticalHeaderFormat(XCalendarWidget* self,
                                             int format)
{
    if (self) {
        self->m_verticalHeaderFormat = format;
        /* 周号列宽计入 sizeHint（Qt cols=8 分支）。 */
        xcal_updateSizeHint(self);
        XWidget_update((XWidget*)self);
    }
}
int XCalendarWidget_verticalHeaderFormat(const XCalendarWidget* self)
{
    /* NULL 回退与 init 默认一致（ISOWeekNumbers=1）。 */
    return self ? self->m_verticalHeaderFormat
                : (int)XCalendarVerticalHeaderFormat_ISOWeekNumbers;
}

int XCalendarWidget_headerTextFormat(const XCalendarWidget* self)
{
    return self ? self->m_headerTextFormat : 0;
}

int XCalendarWidget_weekdayTextFormat(const XCalendarWidget* self)
{
    return self ? self->m_weekdayTextFormat : 0;
}

void XCalendarWidget_setHorizontalHeaderFormat(XCalendarWidget* self,
                                               int format)
{
    if (self) {
        self->m_horizontalHeaderFormat = format;
        /* 表头行/列宽计入 sizeHint（Qt rows=6/7 与字体宽分支）。 */
        xcal_updateSizeHint(self);
        XWidget_update((XWidget*)self);
    }
}

int XCalendarWidget_horizontalHeaderFormat(const XCalendarWidget* self)
{
    /* NULL 回退与 init 默认一致（ShortDayNames=2），避免 getter 空值
     * 与构造默认互相矛盾（此前误返回 1=SingleLetterDayNames）。 */
    return self ? self->m_horizontalHeaderFormat
                : (int)XCalendarHorizontalHeaderFormat_ShortDayNames;
}

void XCalendarWidget_setDateEditAcceptDelay(XCalendarWidget* self, int delay)
{
    if (!self) return;
    /* [2026-12-11 第五波 WIDGET] Qt QCalendarTextNavigator::
     * setDateEditAcceptDelay 只写 m_editDelay（qcalendarwidget.cpp:
     * 777-780 `m_editDelay = delay;`），在途定时器的截止时刻不动——
     * 旧延迟到点即提交。此前本库在会话在途时重启定时器 ⇒ 反复改延迟
     * 可以把提交无限推后（每次改值都重新计时），与 Qt 不符。现只存新值
     * 供**下一次**会话使用；同值调用也无副作用（Qt 无同值早退）。 */
    self->m_dateEditAcceptDelay = delay;
    if (self->m_dateNavigator)
        self->m_dateNavigator->m_delayMs = delay;
}

int XCalendarWidget_dateEditAcceptDelay(const XCalendarWidget* self)
{
    return self ? self->m_dateEditAcceptDelay : 0;
}

void XCalendarWidget_setDateRange(XCalendarWidget* self, const XDate* min,
                                  const XDate* max)
{
    XDate lo;
    XDate hi;
    XDate tmp;
    XDate oldSelected;
    if (!self || !min || !max) return;
    /* 对标 QCalendarWidget::setDateRange（qcalendarwidget.cpp:2611-2618）：
     * 同值早退 + 两端任一无效直接 return——不是"有谁调谁"的两次独立
     * 写入（缺一侧/无效时 Qt 不动，旧实现会应用另一侧）。 */
    if (self->m_minSet && self->m_maxSet &&
        XDate_compare(&self->m_min, min) == 0 &&
        XDate_compare(&self->m_max, max) == 0)
        return;
    if (!XDate_isValid(min) || !XDate_isValid(max)) return;
    lo = *min;
    hi = *max;
    /* 对标 QCalendarModel::setRange（qcalendarwidget.cpp:1229-1231）：
     * min > max 时 **qSwap**——倒置输入的终态是正序 [max,min]，区间仍
     * 合法（旧实现先抬 max 到 min 再降 min 到 max，收敛成 [max,max]，
     * 与 Qt 相反）。注意与 QDateTimeEdit 的 setDateTimeRange（min 胜，
     * 终态 [min,min]）是 Qt 内两套不同口径，不得互相"统一"。 */
    if (XDate_compare(&lo, &hi) > 0) {
        tmp = lo;
        lo = hi;
        hi = tmp;
    }
    oldSelected = self->m_selected;
    /* 一次写入两端 + 单次钳位/通知：旧实现两次独立 setter 可能在两次
     * 钳位各发一次 selectionChanged（Qt 一次）。 */
    self->m_min = lo;
    self->m_minSet = true;
    self->m_max = hi;
    self->m_maxSet = true;
    xcal_applyRange(self, &oldSelected);
    /* 范围变化即使选中值未被钳动（可点选格子的可用态已变）也重绘
     * （Qt 经模型 dataChanged → 视口重绘等效覆盖）。 */
    XWidget_update((XWidget*)self);
}

void XCalendarWidget_showNextMonth(XCalendarWidget* self)
{
    int year, month;
    if (!self) return;
    year = XCalendarWidget_yearShown(self);
    month = XCalendarWidget_monthShown(self);
    if (month == 12) XCalendarWidget_setCurrentPage(self, year + 1, 1);
    else XCalendarWidget_setCurrentPage(self, year, month + 1);
}

void XCalendarWidget_showPreviousMonth(XCalendarWidget* self)
{
    int year, month;
    if (!self) return;
    year = XCalendarWidget_yearShown(self);
    month = XCalendarWidget_monthShown(self);
    if (month == 1) XCalendarWidget_setCurrentPage(self, year - 1, 12);
    else XCalendarWidget_setCurrentPage(self, year, month - 1);
}

void XCalendarWidget_showNextYear(XCalendarWidget* self)
{
    if (!self) return;
    XCalendarWidget_setCurrentPage(self,
                                   XCalendarWidget_yearShown(self) + 1,
                                   XCalendarWidget_monthShown(self));
}

void XCalendarWidget_showPreviousYear(XCalendarWidget* self)
{
    if (!self) return;
    XCalendarWidget_setCurrentPage(self,
                                   XCalendarWidget_yearShown(self) - 1,
                                   XCalendarWidget_monthShown(self));
}

void XCalendarWidget_showSelectedDate(XCalendarWidget* self)
{
    XDate d;
    int y, m;
    if (!self) return;
    d = XCalendarWidget_selectedDate(self);
    /* 页号按当前历法推导（公历下与原实现逐值相同）。 */
    xcal_pageOfDate(self, &d, &y, &m);
    XCalendarWidget_setCurrentPage(self, y, m);
}

void XCalendarWidget_showToday(XCalendarWidget* self)
{
    XDate today;
    int y, m;
    if (!self) return;
    today = XDate_currentDate();
    xcal_pageOfDate(self, &today, &y, &m);
    XCalendarWidget_setCurrentPage(self, y, m);
}

#endif /* XWIDGET_ON && XCALENDARWIDGET_ON */

#endif /* XGUI_ON */
