/**
 * @file       XCalendarWidget.h
 * @brief      XCalendarWidget 日历控件（对标 Qt 6.8 QCalendarWidget
 *             核心公共 API）。
 * @details    功能范围：
 *             - selectedDate/setSelectedDate（选中日期）；
 *             - yearShown/monthShown（当前显示年月）；
 *             - setCurrentPage(year, month)；
 *             - setMinimumDate/setMaximumDate/clearMinimumDate/
 *               clearMaximumDate（日期范围钳位）；
 *             - setFirstDayOfWeek/firstDayOfWeek（缺省取区域设置的每周首日，
 *               QLocale().firstDayOfWeek() 口径：多数地区 Monday=1、
 *               美式 en_US=Sunday=7；见 XLocale.h）；

 *             - setGridVisible/isGridVisible（默认 false）；
 *             - setNavigationBarVisible/isNavigationBarVisible（默认 true）；
 *             - setSelectionMode/selectionMode（NoSelection/
 *               SingleSelection，数值对齐）；
 *             - horizontalHeaderFormat/verticalHeaderFormat（枚举数值对齐
 *               Qt：垂直表头 0=NoVerticalHeader、1=ISOWeekNumbers，默认 1）、
 *               isDateEditEnabled（默认 true，对齐 Qt 6.8 探针）；
 *             - 月份下拉菜单（对标 Qt monthButton+monthMenu）：点导航条
 *               月份文本弹出 12 个月份条目，范围外月份置灰，选中即翻页
 *               （菜单为懒创建子对象 m_monthMenu，Qt 同款以 QMenu 挂在
 *               monthButton 下）；条目文本与导航条月份文本取**内置月名表**
 *               （Qt `QCalendar::standaloneMonthName(locale, month, year,
 *               QLocale::LongFormat)` 口径，qcalendarwidget.cpp:877-880）：
 *               罗马历族按区域取中文「一月..」/德文「Januar..」/日文
 *               「1月..」/英文「January..」，Jalali/IslamicCivil 各取
 *               历法自身表（Farvardin../Muharram..）（内置最小集，见下）；
 *             - ISO 周数列（verticalHeaderFormat=ISOWeekNumbers 时网格
 *               增列绘制 ISO 8601 周号，行取该行周一的周号——对齐
 *               QCalendarModel::data 的 `date.weekNumber()`）；
 *             - 日期范围默认 [儒略日 1, 9999-12-31]（对齐 Qt 6.8
 *               QCalendarWidgetPrivate 的 m_minimumDate/m_maximumDate）；
 *             - sizeHint/minimumSizeHint 由字体度量推导且两者相等
 *               （对齐 Qt `sizeHint() == minimumSizeHint()`）；
 *             - 信号：clicked(XDate)/activated(XDate)/selectionChanged/
 *               currentPageChanged(year, month)；clicked 在**鼠标释放**
 *               时发射（对齐 QCalendarView::mouseReleaseEvent）；
 *             - 绘制：导航栏 + 星期头 + 日期网格（7 列日期 + 可选周号列，
 *               6 行，点击选择，鼠标点击非当前月日期切换页面）；
 *             - updateCell（对标 Qt QCalendarWidget::updateCell）：只把指定
 *               日期所在格的矩形标脏（局部刷新；无效日期/不在可见 6×7
 *               网格内的日期零操作）。paintEvent 消费 PAINT 矩形（脏区
 *               裁剪 + 导航条/表头/周号/行/列/文本层按元素相交跳过），
 *               整幅重绘的像素结果与逐帧全画**逐像素一致**。
 * @note       模块总开关 XCALENDARWIDGET_ON 定义于 XGuiConfig.h。
 *             [已接线] ① dateEditEnabled/dateEditAcceptDelay 对应 Qt 的
 *             QCalendarTextNavigator（qcalendarwidget.cpp:607-780）：日历
 *             持焦时键入数字就地弹出日期文本层，停手 dateEditAcceptDelay
 *             毫秒（默认 1500）后提交选中日期并收起；Enter 立即提交并
 *             激活、Esc 取消、焦点离开立即提交、dateEditEnabled=false
 *             抑制在途编辑的提交并让其在原确认定时器到期时自然收层
 *             （承载为 .c 内的日期文本导航器对象，
 *             持 XObject + 单次确认定时器）。**本库差异**（Qt 6.8.0
 *             offscreen 探针取证，详见 .c 导航器段 ①~⑦）：文本按固定 ISO
 *             yyyy-MM-dd 顺序（本库无 XLocale/区域短格式）；开层只认数字键
 *             （Qt 对任意可打印键开层）；编辑缓冲取当前选中日期并在提交时
 *             逐字段钳位（Qt 程序化 setSelectedDate 不同步导航器，且 0 月
 *             会得到无效 QDate）；「焦点离开提交」仍保留为本库强化——Qt
 *             探针实测导航器不处理 FocusOut（仍按原延迟提交）；运行期改
 *             延迟只存值、在途定时器不重启（2026-12-11 第五波 WIDGET 已
 *             对齐 Qt qcalendarwidget.cpp:777-780）；禁能
 *             不停表、不收层（与 Qt 同款：到期不提交，文本层到期才收）。② calendar()/
 *             setCalendar(QCalendar) 已接通（承载为 XCalendar 值对象，
 *             Src/XCore/XCode/XDateTime/XCalendar.h）：存取与默认值对齐
 *             Qt，**[B4 批补齐] 网格按该历法改排**——月首日（referenceDate
 *             口径）、月天数（daysInMonth）、格内日号（`date.day(cal)`）
 *             一律走 XCalendar，显示页（年,月）也按该历法推导；公历路径
 *             与原实现逐位等价。**[月名本地化] 已落地内置月名表**：导航条
 *             月份文本与 12 个月份条目改取内置表（罗马历族中文/德文/日文/
 *             英文四表随区域切换，Jalali/IslamicCivil 各一张历法自身的
 *             拉丁转写表，见 XCalendarWidget_monthName），旧「%d月」格式化
 *             拼接已删；LocaleChange 时原地重刷条目文本并重绘标题（对齐 Qt
 *             `updateMonthMenuNames`/`updateNavigationBar`，
 *             qcalendarwidget.cpp:3101-3105）。**残留差异**：(a) 月名表是
 *             内置最小集——除 zh/de/ja 外的语言回退英文，Jalali/IslamicCivil
 *             在 zh 等区域的本地化译名需 CLDR（本库取 root/英语口径，
 *             Farvardin../Muharram..）；(b) 「月初恰落在首列时整月上移一行」
 *             （MinimumDayOffset，qcalendarwidget.cpp:1013-1014）会改动本库
 *             既有的公历网格落位（既有回归锁定的「2024-01 首格=
 *             2024-01-01」），本轮不改，记入 openNotes；③ weekdayTextFormat/
 *             dateTextFormat/
 *             paintCell 需要 QTextCharFormat 与 QMap<QDate,…> 承载，本库无
 *             对应类型（updateCell 已独立补齐：它只需要「日期 → 格矩形」
 *             的几何，不依赖 QTextCharFormat，见下）。
 * @author     XinYueC 团队
 */
#ifndef XCALENDARWIDGET_H
#define XCALENDARWIDGET_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "XGuiConfig.h"
#include "XWidget.h"
#include "XDate.h"
#include "XCore/XCode/XDateTime/XCalendar.h" /* XCalendar 值对象（calendar()/setCalendar()） */

#if XWIDGET_ON && XCALENDARWIDGET_ON

/** @brief 水平头格式（对标 QCalendarWidget::HorizontalHeaderFormat，数值一致）。 */
typedef enum XCalendarHorizontalHeaderFormat
{
    XCalendarHorizontalHeaderFormat_NoHorizontalHeader = 0,
    XCalendarHorizontalHeaderFormat_SingleLetterDayNames = 1,
    XCalendarHorizontalHeaderFormat_ShortDayNames = 2,
    XCalendarHorizontalHeaderFormat_LongDayNames = 3
} XCalendarHorizontalHeaderFormat;

typedef XCalendarHorizontalHeaderFormat XCalendarHorizontalHeaderFormat;
#define XCalendarHorizontalHeaderFormat_NoHorizontalHeader \
    XCalendarHorizontalHeaderFormat_NoHorizontalHeader
#define XCalendarHorizontalHeaderFormat_SingleLetterDayNames \
    XCalendarHorizontalHeaderFormat_SingleLetterDayNames
#define XCalendarHorizontalHeaderFormat_ShortDayNames \
    XCalendarHorizontalHeaderFormat_ShortDayNames
#define XCalendarHorizontalHeaderFormat_LongDayNames \
    XCalendarHorizontalHeaderFormat_LongDayNames

/** @brief 选择模式（对标 SelectionMode，数值一致）。 */
typedef enum XCalendarSelectionMode
{
    XCalendarSelectionMode_NoSelection = 0,
    XCalendarSelectionMode_SingleSelection = 1
} XCalendarSelectionMode;

/** @brief 垂直表头格式（对标 QCalendarWidget::VerticalHeaderFormat，数值一致：
 *         0=NoVerticalHeader、1=ISOWeekNumbers）。
 * @note  此前本库把两值语义写反（0 当 ISO 周数、1 当无表头），与 Qt 数值
 *        不一致；现按 Qt 枚举顺序定义。Qt 6.8 缺省为 ISOWeekNumbers
 *        （本机 Qt 6.8.0 探针 `verticalHeaderFormat()==1`）。
 *        ISOWeekNumbers 时网格左侧绘制 ISO 8601 周号列（行取该行周一的
 *        周号，对齐 QCalendarModel::data 的 `date.weekNumber()`）。 */
typedef enum XCalendarVerticalHeaderFormat
{
    XCalendarVerticalHeaderFormat_NoVerticalHeader = 0,
    XCalendarVerticalHeaderFormat_ISOWeekNumbers = 1
} XCalendarVerticalHeaderFormat;

XCLASS_DEFINE_BEGING(XCalendarWidget)
XCLASS_DEFINE_EXTEND_END(XCalendarWidget, XWidget)

typedef struct XCalendarWidget
{
    XWidget m_base;        /**< 基类成员；必须是第一个。 */
    XDate m_selected;      /**< 选中日期。 */
    XDate m_min;           /**< 最小日期（构造默认=儒略日 1，对齐 Qt）。 */
    XDate m_max;           /**< 最大日期（构造默认=9999-12-31，对齐 Qt）。 */
    XDate m_pressDate;     /**< 按下命中的候选日期（释放时才落选中）。 */
    struct XLineEdit* m_yearEdit; /**< 年份就地编辑器（对标 Qt yearEdit 的
                                       真实编辑控件：WA14+焦点接入输入法/
                                       屏幕键盘链路；懒创建、归属本控件，
                                       deinit 释放；可见即编辑态）。 */
    struct XMenu* m_monthMenu; /**< 月份下拉菜单（懒创建、父控件=本控件，
                                   对标 Qt `monthMenu = new QMenu(monthButton)`；
                                   子对象随本控件析构）。 */
    struct XAction* m_monthActions[12]; /**< 12 个月份条目（借用；菜单拥有）。 */
    int m_shownYear;       /**< 显示年。 */
    int m_firstDayOfWeek;  /**< 每周首日（1=Monday..7=Sunday）。 */
    int m_selectionMode;   /**< 选择模式。 */
    int m_verticalHeaderFormat; /**< 垂直表头格式（XCalendarVerticalHeaderFormat：
                                    0=NoVerticalHeader、1=ISOWeekNumbers；默认 1，
                                    对标 Qt 6.8 缺省）。 */
    int m_headerTextFormat; /**< 表头文本格式位（0=默认；预留 QTextCharFormat 简化）。 */
    int m_weekdayTextFormat; /**< 周几文本格式位（预留）。 */
    int m_horizontalHeaderFormat; /**< 水平表头格式（XCalendarHorizontalHeaderFormat；默认 2=ShortDayNames）。 */
    int m_dateEditAcceptDelay;  /**< 日期编辑确认延迟 ms（对标
                                    dateEditAcceptDelay；默认 1500；由日期文本
                                    导航器消费：每次键入重启计时；运行期改值
                                    只存新值，在途定时器不重启——Qt
                                    qcalendarwidget.cpp:777-780）。 */
    int m_shownMonth;      /**< 显示月（**原样存储**：setCurrentPage 不钳位，
                                    越界月由网格换算自然得到空页——对齐 Qt
                                    showMonth，qcalendarwidget.cpp:1937-1949）。
                                    注意 XVar 宏按地址取值，保持 int 供信号
                                    参数直接借用。 */
    uint8_t m_minSet : 1;  /**< 最小日期已设置（构造即 true；clearMinimumDate
                                复位为儒略日 1 后仍为 true）。 */
    uint8_t m_maxSet : 1;  /**< 最大日期已设置（构造即 true）。 */
    uint8_t m_gridVisible : 1; /**< 网格线（默认 false，对标 Qt 6.8 探针）。 */
    uint8_t m_navBarVisible : 1; /**< 导航栏（默认 true）。 */
    uint8_t m_dateEditEnabled : 1; /**< 日期编辑框（默认 true，对标 Qt 6.8 探针
                                        `isDateEditEnabled()==1`；驱动日期文本
                                        导航器，见文件头 @note [已接线]①）。 */
    uint8_t m_pressValid : 1; /**< 本次按下命中了范围内日期（释放时据此发
                                   clicked/改选中，对标 QCalendarView
                                   validDateClicked）。 */
    /* ---- 尾部追加（避免插位打乱既有初值/字段偏移） ---- */
    int m_calendarSystem;   /**< 历法系统码（XCalendarSystem，默认
                                 Gregorian=0）；calendar()/setCalendar() 承载。
                                 **网格排布按此历法**（月首日/月天数/格内
                                 日号/显示页均走 XCalendar，见文件头 @note ②）。 */
    struct XCalendarTextNavigator* m_dateNavigator; /**< 日期文本导航器
                                 （对标 QCalendarWidgetPrivate::m_navigator；
                                 构造即创建、由本控件拥有、deinit 释放；
                                 dateEditEnabled/dateEditAcceptDelay 的行为承载）。 */
} XCalendarWidget;

/** @brief X日历控件classinit（对标 Qt 同名接口）。
 * @return 返回对象指针；无效时返回 NULL。
 */
XVtable* XCalendarWidget_class_init(void);
void XCalendarWidget_init(XCalendarWidget* self, XWidget* parent,
                          XWidgetFlags flags);
#define XCalendarWidget_create(parent, flags) XCalendarWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
XCalendarWidget* XCalendarWidget_create_ex(XMemoryType memory,
                                           XWidget* parent, XWidgetFlags flags);

/**
 * @brief      获取选中日期。
 */
XDate XCalendarWidget_selectedDate(const XCalendarWidget* self);
/**
 * @brief      设置选中日期。
 */
void XCalendarWidget_setSelectedDate(XCalendarWidget* self, const XDate* date);
/**
 * @brief      只更新指定日期所在的日期格（对标 Qt 6.8
 *             QCalendarWidget::updateCell，qcalendarwidget.cpp:2985-3006）。
 * @details    语义与 Qt 逐条对齐：
 *             ① `date` 无效（`XDate_isValid()==false`）⇒ 零操作（Qt 打印
 *                qWarning 后 return；本库静默忽略，与其余 setter 的无效
 *                入参口径一致）；
 *             ② **不在当前可见 6×7 网格内**的日期 ⇒ 零操作（Qt 经
 *                QCalendarModel::cellForDate 求行列，-1 即 return）。注意
 *                Qt 的实现判据是「网格隶属」而非「当月」：邻月日期只要
 *                占着某格（如 2024-01 网格末行的 2024-02-01）就是合法格，
 *                同样会被更新——Qt 文档措辞 "not in the currently shown
 *                month" 与其实现不符，本库以实现为准；
 *             ③ 命中 ⇒ 只把该格矩形（`XWidget_updateRect`，与绘制同源：
 *                导航条高 + 表头高 + 行高 × 行号；周号列宽 + 列宽 × 列号）
 *                标脏，不整板重绘；
 *             ④ 隐藏控件 / updatesEnabled=false 时零操作——由
 *                `XWidget_updateRect` 自带的生效可见性闸承担（对标 Qt
 *                QWidgetPrivate::update 的 `if (!q->isVisible() || ...)
 *                return;`，qwidget.cpp:11303，与 Qt updateCell 的
 *                `if (!isVisible()) return;` 同一判据）。
 *             本库内的消费点：setSelectedDate 与范围钳位在**显示页未变**
 *             时只标「旧选中格 + 新选中格」；翻页/换历法/改网格开关仍
 *             整板标脏。
 * @param      self 目标控件；NULL 零操作。
 * @param      date 目标日期（借用）；NULL/无效零操作。
 * @return     无返回值。
 */
void XCalendarWidget_updateCell(XCalendarWidget* self, const XDate* date);
/**
 * @brief      获取显示年份。
 */
int XCalendarWidget_yearShown(const XCalendarWidget* self);
/**
 * @brief      获取显示月份。
 */
int XCalendarWidget_monthShown(const XCalendarWidget* self);
/**
 * @brief      查询第 month 个月的本地化月名（导航条月份文本/月份
 *             条目同一数据源）。
 * @details    对标 Qt `QCalendarWidget` 的
 *             `QCalendarModel::monthName(locale, month)` →
 *             `QCalendar::standaloneMonthName(locale, month, m_shownYear,
 *             QLocale::LongFormat)`（qcalendarwidget.cpp:877-880，导航条
 *             :1955-1957、条目 :1761-1766 同源）。本机 Qt 6.8.0 探针：
 *             zh_CN =「一月..十二月」、en_US/C =「January..December」、
 *             de_DE =「Januar..Dezember」、ja_JP =「1月..12月」，
 *             Jalali =「Farvardin..Esfand」、IslamicCivil =
 *             「Muharram..Dhuʻl-Hijjah」。
 *             本库不引入 CLDR：罗马历族内置中文/德文/日文/英文四张月名表，
 *             区域解析链与 firstDayOfWeek 一致（控件/父链显式 locale →
 *             平台区域 → 产品缺省中文；未命中语言回退英文）；Jalali/
 *             IslamicCivil 各有历法自身的一张拉丁转写表（区域无关）。
 * @note       函数挂在控件而非 XCalendar 上：Qt 的对等入口
 *             `QCalendar::monthName/standaloneMonthName` 依赖 QLocale 与
 *             历法后端，本仓 XCalendar.h 已登记 monthName 为范围外；此处
 *             是渲染/下拉的**只读数据源观察点**，不构成新历法体系。
 * @param      self  目标日历；可为 NULL。
 * @param      month 月份 1..12（越界返回 NULL，对应 Qt monthName 的
 *             1..12 前置断言）。
 * @return     借用静态月名（UTF-8，不得修改/释放）；无效参数返回 NULL。
 */
const char* XCalendarWidget_monthName(const XCalendarWidget* self, int month);
/**
 * @brief      设置当前页（年/月）。
 */
void XCalendarWidget_setCurrentPage(XCalendarWidget* self, int year, int month);
/**
 * @brief      结束年份就地编辑会话（不提交；幂等，无会话时零操作）。
 * @details    终结 beginYearEdit 开启的会话：收起年份编辑器、解除屏幕
 *             键盘确认接线并收起键盘（对标 yearEdit 的 Escape 语义），
 *             不翻页、不改选中值。供日历弹层宿主（XDateTimeEdit）在弹
 *             层收起/重开时调用——年份编辑器以 explicitShow 显形，弹层
 *             隐藏/重现的可见性传播不收回它，残留会话会把旧缓冲文本
 *             （如 "2000"）覆在标题年份上并吞掉后续物理键入（r2 项4
 *             「2000年1月」残留态根因）。
 * @param      self 日历控件；NULL 零操作。
 * @return     无返回值。
 */
void XCalendarWidget_endYearEdit(XCalendarWidget* self);
/**
 * @brief      获取最小日期。
 */
XDate XCalendarWidget_minimumDate(const XCalendarWidget* self);
/**
 * @brief      设置最小日期（对标 QCalendarWidget::setMinimumDate）。
 * @details    Qt 6.8 语义（qcalendarwidget.cpp:2512-2531 +
 *             QCalendarModel::setMinimumDate:1200-1211）：
 *             ① 无效日期（isValid()==false）直接忽略；
 *             ② 最小值越过最大值时把最大值抬到最小值（范围保持合法）；
 *             ③ 选中日期低于新下界时钳到新下界，并按钳位结果翻页 +
 *                发 selectionChanged。
 * @param      self 目标控件；NULL 零操作。
 * @param      date 最小日期借用指针；NULL/无效忽略。
 * @return     无返回值。
 */
void XCalendarWidget_setMinimumDate(XCalendarWidget* self, const XDate* date);
/**
 * @brief      清除最小日期限制（对标 QCalendarWidget::clearMinimumDate）。
 * @details    Qt 6.6+ 把最小值复位为儒略日 1（qcalendarwidget.cpp:2531-2534），
 *             本库同样存 `XDate_fromJulianDay(1)`——与 Qt 的
 *             `minimumDate().toJulianDay()==1` 同值（XDate 只承诺公历
 *             1..9999 的字段读写，年份字段为负值但比较/钳位仍按儒略日）。
 */
void XCalendarWidget_clearMinimumDate(XCalendarWidget* self);
/**
 * @brief      获取最大日期。
 */
XDate XCalendarWidget_maximumDate(const XCalendarWidget* self);
/**
 * @brief      设置最大日期（对标 QCalendarWidget::setMaximumDate）。
 * @details    Qt 6.8 语义（qcalendarwidget.cpp:2568-2587 +
 *             QCalendarModel::setMaximumDate:1213-1224）：
 *             ① 无效日期直接忽略；
 *             ② 最大值低于最小值时把最小值降到最大值；
 *             ③ 选中日期高于新上界时钳到新上界，并按钳位结果翻页 +
 *                发 selectionChanged。
 * @param      self 目标控件；NULL 零操作。
 * @param      date 最大日期借用指针；NULL/无效忽略。
 * @return     无返回值。
 */
void XCalendarWidget_setMaximumDate(XCalendarWidget* self, const XDate* date);
/**
 * @brief      清除最大日期限制（对标 QCalendarWidget::clearMaximumDate）。
 * @details    Qt 复位为 9999-12-31；本库同样存 9999-12-31
 *             （clear后 `maximumDate()` 与 Qt 等值）。
 */
void XCalendarWidget_clearMaximumDate(XCalendarWidget* self);
/**
 * @brief      获取每周首日（1=Monday..7=Sunday；对标 firstDayOfWeek）。
 * @details    构造缺省不再硬编码 Monday=1，而是取当前区域设置的
 *             firstDayOfWeek（XLocale / XGuiApplication 平台区域名；
 *             QLocale().firstDayOfWeek 口径，`qcalendarwidget.cpp:945`）。
 *             区域名不可知时回 CLDR 默认 Monday(1)。
 * @param      self 目标控件；NULL 返回 1（Monday）。
 * @return     1..7。
 */
int XCalendarWidget_firstDayOfWeek(const XCalendarWidget* self);
/**
 * @brief      设置每周首日（对标 QCalendarWidget::setFirstDayOfWeek）。
 * @details    同值早退（Qt `setFirstColumnDay` 亦早退）；写入后整板重绘以
 *             旋转星期表头列序（网格首列随首日平移，既有旋转算法不变）。
 *             显式设置**不粘滞**：Qt 的 LocaleChange 分支无条件
 *             `setFirstColumnDay(locale().firstDayOfWeek())`
 *             （qcalendarwidget.cpp:3101-3102），没有「显式设置」标志 ⇒
 *             本库随后任何 LocaleChange 同样按新区域覆盖该值（2026-12-10
 *             订正；此前「显式设置优先」系本库自造差异）。
 *             值按 [1,7] 钳位：越界值钳到最近端点（Qt 传非法 Qt::DayOfWeek
 *             时直接存原值；本库不允许 0/8 进入旋转公式）。
 * @param      self 目标控件；NULL 零操作。
 * @param      dayOfWeek 每周首日（1=Monday..7=Sunday）。
 * @return     无。
 */
void XCalendarWidget_setFirstDayOfWeek(XCalendarWidget* self, int dayOfWeek);
/**
 * @brief      获取历法（对标 QCalendarWidget::calendar）。
 * @details    值语义返回 XCalendar（不拥有堆资源，调用方无需释放）。
 *             未设置过时返回缺省 Gregorian（对齐 QCalendarWidget 默认
 *             QCalendar()==Gregorian）。
 * @param      self 目标控件；NULL 时返回有效 Gregorian 值。
 * @return     XCalendar 值（值对象，禁止 XClassDelete）。
 */
XCalendar XCalendarWidget_calendar(const XCalendarWidget* self);
/**
 * @brief      设置历法（对标 QCalendarWidget::setCalendar）。
 * @details    XCalendar 是值对象（无堆资源），直接按值存储；无效历法
 *             （isValid()==false）忽略、保持原值（对齐 Qt 仅接受有效
 *             QCalendar 的口径）。**[B4 批补齐]** 换历法后**显示页按新
 *             历法重算**（对标 Qt QCalendarModel::setCalendar 的
 *             `m_date.year(c)/month(c)`，qcalendarwidget.cpp:1180-1189），
 *             且**网格按该历法改排**：月首日、月天数、格内日号一律走
 *             XCalendar（对标 Qt 的 referenceDate / daysInMonth /
 *             `date.day(m_calendar)`）。公历路径与原实现逐位等价。
 *             当前支持的历法系统 = XCalendar 的有效集：Gregorian /
 *             Julian / Milankovic / Jalali / IslamicCivil（Jalali 的
 *             网格/月份菜单/日号/文本导航解析与步进同口径生效）。
 * @param      self 目标控件；NULL 时不执行任何操作。
 * @param      calendar 历法值；无效时忽略。
 * @return     无。
 */
void XCalendarWidget_setCalendar(XCalendarWidget* self, const XCalendar* calendar);
/**
 * @brief      网格某格对应的日期（对标 Qt **私有** QCalendarModel::
 *             dateForCell，qcalendarwidget.cpp:1005-1020）。
 * @details    网格按**当前历法**排布（setCalendar 生效后即按该历法的
 *             月首日/天数/日号改排）：格 (row,column) 的日期 = 该历法下
 *             显示月首日 + 偏移天（首行对齐月首日的星期列）。
 *             本控件是自绘网格、Qt 未公开该查询，故本库开放此观察点
 *             （供对齐测试与自绘一致性检查使用）。
 * @param      self 目标控件；NULL 返回无效日期。
 * @param      row 行号（0..5，网格共 6 行，对标 Qt RowCount=6）。
 * @param      column 列号（0..6，日期列共 7 列；左侧 ISO 周号列不计入）。
 * @return     该格日期（值对象）；越界返回无效 XDate（m_jd=-1）。
 */
XDate XCalendarWidget_dateAt(const XCalendarWidget* self, int row, int column);
/**
 * @brief      网格某格的显示文本（日号；对标 Qt **私有** QCalendarModel::
 *             cellText —— `date.day(m_calendar)`，qcalendarwidget.cpp:1121-1141）。
 * @details    文本是**该历法下的日号**（公历下即公历日号；儒略历/伊斯兰
 *             历下为对应历法的日号）。
 * @param      self 目标控件；NULL 返回空文本。
 * @param      row 行号（0..5）。
 * @param      column 列号（0..6）。
 * @return     新建 XString*（调用方 XClassDelete 释放）；越界/无效返回空串。
 */
XString* XCalendarWidget_cellText(const XCalendarWidget* self, int row,
                                  int column);
/**
 * @brief      获取网格可见。
 */
bool XCalendarWidget_isGridVisible(const XCalendarWidget* self);
/**
 * @brief      设置网格可见。
 */
void XCalendarWidget_setGridVisible(XCalendarWidget* self, bool visible);
/**
 * @brief      获取导航栏可见。
 */
bool XCalendarWidget_isNavigationBarVisible(const XCalendarWidget* self);
/**
 * @brief      设置导航栏可见。
 */
void XCalendarWidget_setNavigationBarVisible(XCalendarWidget* self, bool visible);
/** @brief 设置日期编辑框（对标 setDateEditEnabled；已接线）。
 * @details Qt 的 dateEditEnabled 控制的是 **QCalendarTextNavigator**——
 *          日历持焦时键入数字会弹出日期文本层，停手 dateEditAcceptDelay
 *          毫秒后确认（qcalendarwidget.cpp:1713-1735 setNavigatorEnabled +
 *          :607-780 导航器实现）。它**不是**导航栏年份就地编辑的开关
 *          （yearButton 的 yearEdit 在 Qt 里没有开关，本库恒可点，与 Qt
 *          一致）。本库已实现该文本层（见文件头 @note [已接线]①）：
 *          同值早退（qcalendarwidget.cpp:2945-2950 `if (...) return;`）；
 *          `enable=false` 语义按 Qt `setNavigatorEnabled(false)`：只断开
 *          dateChanged/editingFinished 并移除事件过滤器，**不停**确认
 *          定时器、不收文本层 ⇒ 在途编辑留到原定时器到期：到期因已断开
 *          不提交，随即自然收层（qcalendarwidget.cpp:1713-1733 / 652-693 /
 *          765-771）；此期间重新使能即重新接上，到期照常提交。
 *          使能还要求 selectionMode != NoSelection（Qt setNavigatorEnabled
 *          的使能式）。实际键入按固定 ISO yyyy-MM-dd 顺序。
 * @param self 目标控件。
 * @param enable true 启用。
 * @return 无返回值。
 */
void XCalendarWidget_setDateEditEnabled(XCalendarWidget* self, bool enable);
/** @brief 查询日期编辑框。 @param self 目标控件。 @return 启用返回 true。 */
bool XCalendarWidget_isDateEditEnabled(const XCalendarWidget* self);
/** @brief 设置表头文本格式位（QTextCharFormat 简化为位集）。
 * @param self 目标控件。
 * @param fmt 格式位。
 * @return 无返回值。
 */
void XCalendarWidget_setHeaderTextFormat(XCalendarWidget* self, int fmt);
/** @brief 设置周几文本格式位。
 * @param self 目标控件。
 * @param fmt 格式位。
 * @return 无返回值。
 */
void XCalendarWidget_setWeekdayTextFormat(XCalendarWidget* self, int fmt);
/** @brief 设置垂直表头格式（对标 setVerticalHeaderFormat）。
 * @details 枚举值按 Qt 6.8 数值顺序（0=NoVerticalHeader、
 *          1=ISOWeekNumbers）。ISOWeekNumbers 时网格左侧绘制 ISO 8601
 *          周号列（行取该行周一的周号）；NoVerticalHeader 时日期网格从 0 起。
 * @param self 目标控件。
 * @param format 格式码（XCalendarVerticalHeaderFormat）。
 * @return 无返回值。
 */
void XCalendarWidget_setVerticalHeaderFormat(XCalendarWidget* self,
                                             int format);
/** @brief 查询垂直表头格式（默认 1=ISOWeekNumbers，对标 Qt 6.8 探针）。
 * @param self 目标控件；传入 NULL 时返回 1（ISOWeekNumbers，与构造默认一致）。
 * @return 格式码（XCalendarVerticalHeaderFormat）。
 */
int XCalendarWidget_verticalHeaderFormat(const XCalendarWidget* self);
/** @brief 查询表头文本格式位（对标 QCalendarWidget::headerTextFormat）。
 * @param self 目标控件；传入 NULL 时返回 0。
 * @return 格式位（QTextCharFormat 简化为位集；0=默认）。
 */
int XCalendarWidget_headerTextFormat(const XCalendarWidget* self);
/** @brief 查询周几文本格式位（对标 QCalendarWidget::weekdayTextFormat）。
 * @param self 目标控件；传入 NULL 时返回 0。
 * @return 格式位（0=默认）。
 */
int XCalendarWidget_weekdayTextFormat(const XCalendarWidget* self);
/** @brief 设置水平表头格式（对标 QCalendarWidget::setHorizontalHeaderFormat）。
 * @details 渲染层按格式切换表头文案（0=不显示，1=单字，2=短名
 *          「周一」，3=长名「星期一」）。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param format 格式码（XCalendarHorizontalHeaderFormat：0=不显示，
 *        1=单字母，2=短名，3=长名）。
 * @return 无返回值。
 */
void XCalendarWidget_setHorizontalHeaderFormat(XCalendarWidget* self,
                                               int format);
/** @brief 查询水平表头格式（对标 QCalendarWidget::horizontalHeaderFormat）。
 * @param self 目标控件；传入 NULL 时返回 2（ShortDayNames 默认值）。
 * @return 格式码。
 */
int XCalendarWidget_horizontalHeaderFormat(const XCalendarWidget* self);
/** @brief 设置日期编辑确认延迟（对标 QCalendarWidget::setDateEditAcceptDelay）。
 * @details 已接线：值由日期文本导航器消费——键入后每拍重启计时，到期提交
 *          选中日期并收起文本层（见文件头 @note [已接线]①）。按 Qt 语义
 *          只存值（qcalendarwidget.cpp:777-780 单次赋值、无信号、无同值
 *          早退）：在途会话的确认定时器**不重启**，仍按旧延迟到期；新值
 *          只影响下一次会话。delay<=0 按「尽快」处理。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param delay 延迟毫秒数（默认 1500）。
 * @return 无返回值。
 */
void XCalendarWidget_setDateEditAcceptDelay(XCalendarWidget* self, int delay);
/** @brief 查询日期编辑确认延迟（对标 QCalendarWidget::dateEditAcceptDelay）。
 * @param self 目标控件；传入 NULL 时返回 0。
 * @return 延迟毫秒数（默认 1500）。
 */
int XCalendarWidget_dateEditAcceptDelay(const XCalendarWidget* self);
/** @brief 同时设置日期上下界（对标 QCalendarWidget::setDateRange）。
 * @details 等价于依次调用 setMinimumDate/setMaximumDate；NULL 参数
 *          的处理与对应单值函数一致。
 * @param self 目标控件。
 * @param min 最小日期借用指针；NULL 忽略。
 * @param max 最大日期借用指针；NULL 忽略。
 * @return 无返回值。
 */
void XCalendarWidget_setDateRange(XCalendarWidget* self, const XDate* min,
                                  const XDate* max);
/** @brief 显示下一个月（对标 QCalendarWidget::showNextMonth；不改选中）。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @return 无返回值。
 */
void XCalendarWidget_showNextMonth(XCalendarWidget* self);
/** @brief 显示上一个月（对标 QCalendarWidget::showPreviousMonth；不改选中）。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @return 无返回值。
 */
void XCalendarWidget_showPreviousMonth(XCalendarWidget* self);
/** @brief 显示下一年（对标 QCalendarWidget::showNextYear；不改选中）。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @return 无返回值。
 */
void XCalendarWidget_showNextYear(XCalendarWidget* self);
/** @brief 显示上一年（对标 QCalendarWidget::showPreviousYear；不改选中）。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @return 无返回值。
 */
void XCalendarWidget_showPreviousYear(XCalendarWidget* self);
/** @brief 显示选中日期所在月（对标 QCalendarWidget::showSelectedDate）。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @return 无返回值。
 */
void XCalendarWidget_showSelectedDate(XCalendarWidget* self);
/** @brief 显示今日所在月（对标 QCalendarWidget::showToday；不改选中）。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @return 无返回值。
 */
void XCalendarWidget_showToday(XCalendarWidget* self);
/**
 * @brief      获取选择模式。
 */
int XCalendarWidget_selectionMode(const XCalendarWidget* self);
/**
 * @brief      设置选择模式。
 * @details    对标 QCalendarWidget::setSelectionMode（走
 *             setNavigatorEnabled 的使能式 `dateEditEnabled && mode !=
 *             NoSelection`）：切到 NoSelection 只断开日期文本导航器
 *             （抑制提交），**不**立即取消在途会话——文本层留到确认定时器
 *             到期才自然收层、到期不落日期；切回 SingleSelection 且
 *             dateEditEnabled 时恢复（重连，到期照常提交）。与
 *             setDateEditEnabled 共用同一抑制语义。
 */
void XCalendarWidget_setSelectionMode(XCalendarWidget* self, int mode);

/* ==================== 信号 ==================== */

/**
 * @brief      点击信号（真发射）。
 * @note       载荷为 `XDate*`（借用，指向发射期有效存储，槽内只读），
 *             与 XDateTimeEdit_dateChanged_signal / XDateEdit 的日期载荷
 *             同口径（Qt 形参是 `const QDate&`）。队列连接跨线程时槽应
 *             自行复制日期。
 */
void* XCalendarWidget_clicked_signal(XCalendarWidget* self, const XDate* date);
/**
 * @brief      激活信号（真发射）。
 * @note       载荷口径同 clicked（`XDate*` 借用指针）。
 */
void* XCalendarWidget_activated_signal(XCalendarWidget* self, const XDate* date);
/**
 * @brief      选区变化信号（真发射）。
 */
void* XCalendarWidget_selectionChanged_signal(XCalendarWidget* self);
/**
 * @brief      当前页变化信号（真发射）。
 */
void* XCalendarWidget_currentPageChanged_signal(XCalendarWidget* self, int year, int month);

#endif /* XWIDGET_ON && XCALENDARWIDGET_ON */

#endif /* XGUI_ON */

#endif /* XCALENDARWIDGET_H */
