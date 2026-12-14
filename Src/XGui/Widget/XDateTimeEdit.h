/**
 * @file       XDateTimeEdit.h
 * @brief      XDateTimeEdit 日期时间编辑控件（对标 Qt 6.8
 *             QDateTimeEdit 核心公共 API）。
 * @details    功能范围：
 *             - 继承 XAbstractSpinBox（对标 QDateTimeEdit 继承
 *               QAbstractSpinBox），复用上下步进/键盘编辑框架；
 *             - 值：dateTime/setDateTime、date/setDate、time/setTime、
 *               minimumDateTime/maximumDateTime 与范围钳位；
 *             - 分段：Section 枚举（NoSection/AmPm/MSec/Second/Minute/
 *               Hour/Day/Month/Year，数值对齐 QDateTimeEdit::Section）、
 *               currentSection/setCurrentSection、sections() 掩码；
 *             - displayFormat/setDisplayFormat（默认取缺省区域的短日期+
 *               短时间口径 "yyyy/M/d HH:mm"，对齐 Qt 6.8 构造实测；绘制/
 *               文本按格式串的 yyyy/MM/dd/dddd/ddd/HH/h/hh/mm/ss/zzz/zz/z/
 *               AP(A) 占位符展开，字面字符原样输出；ddd/dddd 星期文案
 *               周一..周日/星期一..星期日，AP/A 固定中文「上午/下午」，
 *               详见实现注释）；
 *               setDisplayFormat 同时对齐 Qt 的两类派生行为：格式不
 *               含本类（parserType）允许的分段时保持原格式不变（对标
 *               parseFormat 失败守卫），纯时间段/纯日期段格式按
 *               qdatetimeedit.cpp:954-964 收窄范围与值（详见实现）；
 *             - 默认值/范围（对齐 Qt 6.8）：值 2000-01-01 00:00:00.000、
 *               范围 [1752-09-14 00:00:00.000, 9999-12-31 23:59:59.999]；
 *             - stepBy：**分段数字级**步进（对标 QDateTimeEditPrivate::
 *               stepBy）——只改当前段数字并在该段绝对范围内钳/绕，不跨段
 *               进位（23:30 时 +1 仍 23:30、59 分 +1 仍 59 分、2024-12
 *               月 +1 仍 2024-12、2024-01-31 月 +1 → 2024-02-29、wrapping
 *               下 23 时 +1 → 00 时同日）；键盘 Left/Right 跨段导航并
 *               整段选中（对标 QDateTimeEdit 方向键分段导航）；
 *             - 信号：dateTimeChanged(QDateTime*)/dateChanged/
 *               timeChanged（携带内部 XDateTime 指针，借用）；用户
 *               变体信号按 Qt 归属放在子类（userDateChanged 属
 *               XDateEdit、userTimeChanged 属 XTimeEdit，见
 *               XDateEdit.h/XTimeEdit.h），基类不声明；
 *             - calendarWidget 族：calendarWidget/setCalendarWidget
 *               （内置日历懒创建、外部日历接管与 selectionChanged →
 *               setDate 信号联动）；setCalendarPopup(true) 开启下拉
 *               箭头与日历弹层（对标 QDateTimeEdit::calendarPopup：
 *               弹层容器、贴边翻转、外部点击/Esc 关闭、选中回写）。
 *             - calendar/setCalendar/timeZone/setTimeZone（对标
 *               qdatetimeedit.cpp:313/329/1055/1061）：calendar 返回
 *               XCalendar 值对象、setCalendar 落值 + 下发到内置日历 +
 *               **按新历法重解释重绘**（渲染/解析/步进三条管线同步换轨）；
 *               timeZone 借用返回内部 XTimeZone*、setTimeZone 取**内容
 *               拷贝**（调用方所有权不转移）并联动 m_timeSpec。
 *               **[2026-11-29 Qt 6.8 对齐] setTimeZone = 瞬时重表达**：
 *               Qt 的 QDateTimeEditPrivate::updateTimeZone 按
 *               minimum → maximum → value 逐个
 *               `toTimeZone(timeZone)`（qdatetimeedit.cpp:1775-1789）⇒
 *               同一瞬时的另一种墙上钟。本库 XDateTime 只承载墙上钟 ⇒
 *               赋值前先用**旧** m_timeZone 把墙上钟折成 UTC 毫秒、赋值后
 *               用**新** tz 拉回墙上钟（minimum/maximum 同法先后换算）；
 *               纯时间段格式（无日期段）下换算后
 *               minimum.toTime() >= maximum.toTime() 时范围重置为当前值
 *               当日 00:00:00.000/23:59:59.999（同 Qt 护栏）。
 *               [有界偏差 2026-11-29] XDate 承载上界 9999-12-31（JD
 *               5373484），而 Qt 在正偏移下会产出公元 10000 年
 *               （9999-12-31 23:59:59.999Z → UTC+08:00）⇒ 本库把换算
 *               结果**饱和**到 9999-12-31 23:59:59.999，偏差等于目标时区
 *               偏移（现实时区 ≤14h）；该边界附近反复换区会按偏移量累积
 *               漂移，正常年份区间不受影响。〔2026-12-04 Batch7 订正〕
 *               **LocalTime 系统时区后端已接线**：POSIX 从 TZ 环境变量 /
 *               `/etc/localtime` 解析 TZif（`XTimeZone_createSystemLocal`），
 *               LocalTime 的偏移/缩写与首次换区的旧时区均按系统本地时区
 *               （Qt 同语义）；解析失败 fail-closed 零偏移。**Windows
 *               动态 DST 后端已接（2026-12-12 草案）**：
 *               GetTimeZoneInformation / GetDynamicTimeZoneInformation +
 *               GetTimeZoneInformationForYear 逐年规则合成 transition 表，
 *               2037 后 POSIX 外推；失败 fail-closed 零偏移。该分支只在
 *               Windows 编译，待真机 DST 边界验证（见 XTimeZone.h openNotes）；
 *               POSIX 裸 TZ 规则串已由 B10a 接线。
 *               [B4 批补齐] displayFormat 的 **'t' 时区记号**已落地
 *               （对标 Qt 6.8：QDateTimeParser::parseFormat 的 't' 分支
 *               qdatetimeparser.cpp:554-563 + QLocale::toString 的 't'
 *               显示分支 qlocale.cpp:3736-3790）：连续 't' 计档、最多
 *               4 档（1=短名/缩写、2=偏移无冒号 "+0800"、3=偏移带冒号
 *               "+08:00"、4=长名）；4 档长名在框架无 XLocale/CLDR ⇒
 *               取近似（IANA 给时区 ID），1~3 档与 Qt C locale 逐值
 *               一致。时区段**不进公开 Section 枚举**（Qt 的
 *               QDateTimeEdit::Section 也没有时区段：convertToPublic
 *               对 TimeZoneSection 返回 NoSection）⇒ sectionCount
 *               计入它、sectionAt/currentSection/displayedSections
 *               一律回落 NoSection/不含该位。**键入解析口径**：时区段的
 *               文本在解释文本时**跳过**（Qt 的时区段解析出的是「时区
 *               偏移」并可改写时区；本库的时区由 timeZone/setTimeZone
 *               属性单独承载，不从文本反解），故该段不接受数字键入、
 *               步进亦被拒（xdt_applySectionValue 的 default 分支）。
 *             [局部刷新 2026-11-22] 弹层态 paintEvent 与日历弹层容器
 *             paintEvent 消费 PAINT 矩形：边框/箭头/时间行各元素按矩形
 *             相交跳过（时间行含分段标签、▲▼ 按钮、段值框与选中段
 *             Highlight 描边），脏区外由 PAINT 裁剪收口；分段文本与
 *             分段选中高亮由内嵌 XLineEdit 子件自绘（各自的 PAINT 区域），
 *             像素与整幅绘制逐位一致。
 * @note       模块总开关 XDATETIMEEDIT_ON 定义于 XGuiConfig.h。
 * @author     XinYueC 团队
 */
#ifndef XDATETIMEEDIT_H
#define XDATETIMEEDIT_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "XGuiConfig.h"
#include "XAbstractSpinBox.h"
#include "XDateTime.h"
#include "XCore/XCode/XDateTime/XCalendar.h"  /* XCalendar（calendar()/setCalendar()） */
#include "XCore/XCode/XDateTime/XTimeZone.h"  /* XTimeZone（timeZone()/setTimeZone()） */

/* 【B1 域控件联动就绪标记】本头的 calendar/setCalendar/timeZone/
 * setTimeZone 与 XCalendarWidget.{c,h} 的 calendar/setCalendar 已随
 * sharedEdits 批次落码（声明 XDateTimeEdit.h:266/277/283 起、实现
 * XDateTimeEdit.c:4528 起、XCalendarWidget.c:1589 起）——落码即置 1，
 * Test/QtAlign/XTimeZoneCalendarAlignTest.c 的三组联动用例据此自动启用。
 * #ifndef 包裹：允许外部以 -DXB1_WIDGET_LINKAGE_READY=0 做剔除对照。
 * 注意：该宏必须在 XTimeZoneCalendarAlignTest.c 的 #if 判定**之前**可见，
 * 故测试文件已把本头提前到判定前 include（2026-11-15 返工·B1R）。 */
#ifndef XB1_WIDGET_LINKAGE_READY
#define XB1_WIDGET_LINKAGE_READY 1
#endif

#if XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON

/** @brief 编辑分段（对标 QDateTimeEdit::Section，数值一致）。
 * @note  ddd/dddd 星期记号与 dd 同挂 DaySection，h/hh 与 HH 同挂
 *        HourSection（对标 Qt：星期/12 小时制为内部记号档位，公共
 *        Section 枚举不单列；stepBy/导航按枚举码分派）。 */
typedef enum XDateTimeEditSection
{
    XDateTimeEditSection_NoSection = 0x0000,
    XDateTimeEditSection_AmPmSection = 0x0001,   /**< 上下午段。 */
    XDateTimeEditSection_MSecSection = 0x0002,   /**< 毫秒段。 */
    XDateTimeEditSection_SecondSection = 0x0004,
    XDateTimeEditSection_MinuteSection = 0x0008,
    XDateTimeEditSection_HourSection = 0x0010,
    XDateTimeEditSection_DaySection = 0x0100,
    XDateTimeEditSection_MonthSection = 0x0200,
    XDateTimeEditSection_YearSection = 0x0400
} XDateTimeEditSection;

/** @brief 解析类型（对标 QDateTimeParser::parserType，即
 *         QMetaType::QDateTime/QDate/QTime 三值的 C 化；决定
 *         setDisplayFormat 允许的分段集合与范围收窄行为）。
 * @note  QDateTimeEdit 本类恒为 DateTime；XDateEdit 置 Date（时间/
 *        时段记号被拒：混入时按字面字符处理，纯时间格式整体拒绝），
 *        XTimeEdit 置 Time（日期记号同理），对齐 Qt 两子类的编辑
 *        语义（qdatetimeparser.cpp:457-555 的 parserType 滤段）。 */
typedef enum XDateTimeEditParserType
{
    XDateTimeEditParserType_DateTime = 0, /**< 日期+时间段（基类默认）。 */
    XDateTimeEditParserType_Date = 1,     /**< 仅日期段（XDateEdit 口径）。 */
    XDateTimeEditParserType_Time = 2      /**< 仅时间段（XTimeEdit 口径）。 */
} XDateTimeEditParserType;

XCLASS_DEFINE_BEGING(XDateTimeEdit)
XCLASS_DEFINE_EXTEND_END(XDateTimeEdit, XAbstractSpinBox)

/** @brief XCalendarWidget 前向声明（内置日历弹出控件；完整定义见
 *         XCalendarWidget.h）。 */
typedef struct XCalendarWidget XCalendarWidget;
/** @brief 日历弹层容器前向声明（顶层 Popup 窗口承载日历；完整定义仅
 *         实现文件可见，对标 QDateTimeEditPrivate::QDateTimePopup）。 */
typedef struct XDateTimePopup XDateTimePopup;

typedef struct XDateTimeEdit
{
    XAbstractSpinBox m_base;   /**< 基类成员；必须是第一个。 */
    /* ---- 指针/句柄组（8 字节对齐，置顶） ---- */
    XString* m_displayFormat;  /**< 显示格式串（对象拥有）。 */
    XTimerId m_grabTimer;      /**< 弹层平台双抓取延迟定时器（1ms 精确；
                                    平台 XGrabPointer/XGrabKeyboard 需
                                    窗口完成映射，XComboBox 同款时序）。 */
#if XCALENDARWIDGET_ON
    XCalendarWidget* m_calendar; /**< 内置日历（懒创建；对象由本控件持有，
                                     setCalendarWidget 可整体接管）。 */
#endif
    XDateTimePopup* m_popup;   /**< 日历弹层容器（懒创建；对象拥有；
                                    对标 QDateTimeEditPrivate::popup；
                                    仅 XCALENDARWIDGET_ON 下会创建）。 */
    XLineEdit* m_timeEdits[3]; /**< 弹层时间行 时/分/秒 三段真实编辑器
                                    （缺陷 G；懒创建于弹层容器、对象由
                                    deinit 级联释放；手绘值框的手绘点击
                                    无真实编辑控件 → 虚拟键盘链路不通，
                                    换真实 XLineEdit 后焦点即接入屏幕
                                    键盘/输入法，与年份编辑器定版方案
                                    同款）。 */
    /* ---- 8 字节对齐嵌套值组（XDateTime=int64 儒略日+int 毫秒） ---- */
    XDateTime m_dateTime;      /**< 当前值。 */
    XDateTime m_minimum;       /**< 最小值。 */
    XDateTime m_maximum;       /**< 最大值。 */
    /* ---- 4 字节组 ---- */
    int m_timeSpec;            /**< 时区规格（Qt::TimeSpec；默认 0=LocalTime；
                                    setter 原样存取的契约字段，保持 int）。 */
    /* ---- 2 字节组 ---- */
    uint16_t m_currentSection; /**< 当前编辑分段（XDateTimeEditSection 位
                                    码，最大 YearSection=0x0400）。 */
    uint16_t m_undoSection;    /**< 键入撤销段（G3 退格回归 2026-10-02）：
                                    最近一次满位键入提交的段枚举码；
                                    NoSection=无撤销态，退格据此回退。 */
    int16_t m_typingSection;   /**< 数字键入累积段序号（分段在格式中的
                                    0 基位置；-1=无键入态）。 */
    int16_t m_typingValue;     /**< 当前段已键入的累积数值（段位宽≤4，
                                    最大 9999）。 */
    int16_t m_undoValue;       /**< 撤销段键入落账前的段值（退格恢复
                                    目标；z 段存实际毫秒，回退时按
                                    记号位宽逆折回键入域；-1=无）。 */
    int16_t m_timeEditGroup;   /**< 当前编辑的时间行组序号（0=时/1=分/
                                    2=秒；-1=无编辑会话；Return/失焦
                                    提交时按此定位写回段）。 */
    /* ---- 1 字节组 ---- */
    uint8_t m_typingDigits;    /**< 当前段已键入位数（满段位宽即提交并
                                    跳下一段，对标 QDateTimeEdit 分段
                                    键入模型；最大 4）。 */
    uint8_t m_parserType;      /**< 解析类型（XDateTimeEditParserType；
                                    默认 0=DateTime；基类与两子类共用同
                                    一承载，对标 QDateTimeEditPrivate::
                                    parserType——Qt 亦无 QDateEditPrivate/
                                    QTimeEditPrivate）。 */
    uint8_t m_calendarPopup : 1; /**< 日历弹出（默认 false，对标
                                    QDateTimeEdit::calendarPopup）。 */
    uint8_t m_popupVisible : 1;  /**< 弹层可见态（收起/点击外部/Esc 复位）。 */
    /* ---- 尾部追加（避免插位打乱既有初值/字段偏移） ---- */
    int m_calendarSystem;      /**< 历法系统码（XCalendarSystem，默认
                                    Gregorian=0）；calendar()/setCalendar() 承载
                                    （对标 QDateTimeEditPrivate::calendar）。 */
    XTimeZone m_timeZone;      /**< 时区值（对标 QDateTimeEditPrivate::timeZone）；
                                    timeZone()/setTimeZone() 承载。仅 TimeZone
                                    规格持堆资源，deinit 必须 XTimeZone_release。 */
} XDateTimeEdit;

XVtable* XDateTimeEdit_class_init(void);
void XDateTimeEdit_init(XDateTimeEdit* self, XWidget* parent,
                        XWidgetFlags flags);
#define XDateTimeEdit_create(parent, flags) XDateTimeEdit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
XDateTimeEdit* XDateTimeEdit_create_ex(XMemoryType memory, XWidget* parent,
                                       XWidgetFlags flags);
/* ==================== 父类公共槽转发（对齐库内 XRadioButton 惯例） ==================== */
/** @brief 清空当前分段（对标 QDateTimeEdit::clear 重载：只把当前分段的
 *         显示文本替换为等宽空格，值不变）。经 EXAbstractSpinBox_Clear
 *         虚槽分派到 VXDateTimeEdit_clear。 */
#define XDateTimeEdit_clear(self) XAbstractSpinBox_clear((XAbstractSpinBox*)(self))
/** @brief 上步进一次（转发基类；按当前分段步进）。 */
#define XDateTimeEdit_stepUp(self) XAbstractSpinBox_stepUp((XAbstractSpinBox*)(self))
/** @brief 下步进一次（转发基类；按当前分段步进）。 */
#define XDateTimeEdit_stepDown(self) XAbstractSpinBox_stepDown((XAbstractSpinBox*)(self))
/** @brief 全选编辑框文本（转发基类）。 */
#define XDateTimeEdit_selectAll(self) XAbstractSpinBox_selectAll((XAbstractSpinBox*)(self))
/** @brief 提交解释当前文本（转发基类）。 */
#define XDateTimeEdit_interpretText(self) XAbstractSpinBox_interpretText((XAbstractSpinBox*)(self))
/** @brief 设置日历弹出（对标 setCalendarPopup）。
 * @details true 时控件呈可编辑下拉形态（右侧日历箭头，对标 Qt 以
 *          CC_ComboBox 呈现），点箭头在下缘弹出日历弹层（贴边超屏
 *          翻转、点外部/Esc 关闭、选中日期写回编辑框并收起）；false
 *          恢复普通上下步进形态（绘制/命中/几何与开启前完全一致）。
 * @param self 目标控件。
 * @param popup true 弹出日历。
 * @return 无返回值。
 */
void XDateTimeEdit_setCalendarPopup(XDateTimeEdit* self, bool popup);
/** @brief 查询日历弹出。 @param self 目标控件。 @return 弹出返回 true。 */
bool XDateTimeEdit_calendarPopup(const XDateTimeEdit* self);
#if XCALENDARWIDGET_ON
/**
 * @brief      获取内置日历控件（对标 QDateTimeEdit::calendarWidget）。
 * @details    首次访问懒创建内置 XCalendarWidget（保持 NULL 父控件，
 *             对象由本控件持有），并以当前日期初始化其选中态；随后把
 *             日历的 selectionChanged 信号连接到本控件 setDate 联动槽
 *             （对标 QComboBox::setView 的聚合思路）。注意：本函数为
 *             const 接口但含懒创建副作用，与 Qt 的 const 语义对齐。
 * @param      self 目标控件；传入 NULL 时返回 NULL。
 * @return     内置日历控件指针（借用；所有权仍在 XDateTimeEdit，
 *             调用方不得释放）。
 */
XCalendarWidget* XDateTimeEdit_calendarWidget(const XDateTimeEdit* self);
/**
 * @brief      挂接外部日历控件（对标 QDateTimeEdit::setCalendarWidget）。
 * @details    取得所有权：先释放旧的内置/接管日历，再接管 calendar；
 *             若 XCalendarWidget 提供选中信号（selectionChanged），则
 *             将其连接到本控件的 setDate 联动槽，实现日历选区 → 编辑框
 *             值的单向同步；传入 NULL 仅释放并清空当前日历（与 Qt 中
 *             setCalendarWidget(NULL) 语义一致）。@note calendar 传入
 *             后所有权归 XDateTimeEdit，调用方此后不得再释放该对象；
 *             同一对象重复传入为幂等操作（不释放也不重连）。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param      calendar 日历控件；取得所有权，可为 NULL。
 * @return     无。
 */
void XDateTimeEdit_setCalendarWidget(XDateTimeEdit* self,
                                     XCalendarWidget* calendar);
#endif /* XCALENDARWIDGET_ON */
/** @brief 设置时区规格（对标 setTimeSpec）。
 * @param self 目标控件。
 * @param spec 时区规格码（Qt::TimeSpec：0=LocalTime，1=UTC，2=OffsetFromUTC，3=TimeZone）。
 * @return 无返回值。
 */
void XDateTimeEdit_setTimeSpec(XDateTimeEdit* self, int spec);
/** @brief 查询时区规格。 @param self 目标控件。 @return 规格码。 */
int XDateTimeEdit_timeSpec(const XDateTimeEdit* self);
/**
 * @brief      获取历法（对标 QDateTimeEdit::calendar，qdatetimeedit.cpp:313）。
 * @details    值语义返回 XCalendar（无堆资源，调用方无需释放）。未设置过时
 *             返回缺省 Gregorian（对齐 Qt 构造即 QCalendar()）。
 * @param      self 目标控件；NULL 时返回有效 Gregorian 值。
 * @return     XCalendar 值（值对象，禁止 XClassDelete）。
 */
XCalendar XDateTimeEdit_calendar(const XDateTimeEdit* self);
/**
 * @brief      设置历法（对标 QDateTimeEdit::setCalendar，qdatetimeedit.cpp:329）。
 * @details    Qt 的实现是「存旧值 → setDateTime(无效) → 换历法 → 恢复旧值」
 *             （防止换历法时旧值在新历法下非法导致崩溃）。本库 XDateTime 只
 *             承载儒略日，换历法不改变值的内部表示，故等价实现为
 *             「校验有效性 + 落存储值 + 按新历法重新解释并重绘」：
 *             渲染（textFromDateTime 的 calendar 口径，qdatetimeedit.cpp:1452-1456）、
 *             键入解析、分段步进（QDateTimeParser 的 getDigit/setDigit/
 *             absoluteMax 全部走 calendar，qdatetimeparser.cpp:60-69/127-210/
 *             227-263）三条管线同步换轨，显示与值不再自相矛盾。
 *             无效历法忽略（保持原值）。
 * @param      self 目标控件；NULL 时不执行任何操作。
 * @param      calendar 历法值；无效时忽略。
 * @return     无。
 */
void XDateTimeEdit_setCalendar(XDateTimeEdit* self, const XCalendar* calendar);
/**
 * @brief      获取时区（对标 QDateTimeEdit::timeZone，qdatetimeedit.cpp:1055）。
 * @details    **借用**返回控件内部 m_timeZone 的指针（禁止释放、禁止跨控件
 *             长期持有；控件析构或后续 setTimeZone 后失效）。需要独立生命
 *             周期时，调用方对 TimeZone 规格自行 XTimeZone_createIana 复制。
 *             未设置时返回 spec=LocalTime 的无效值（对齐 Qt 默认
 *             QTimeZone() 即 invalid）。
 * @param      self 目标控件；NULL 时返回指向静态无效值的借用指针。
 * @return     const XTimeZone* 借用指针。
 */
const XTimeZone* XDateTimeEdit_timeZone(const XDateTimeEdit* self);
/**
 * @brief      设置时区（对标 QDateTimeEdit::setTimeZone，qdatetimeedit.cpp:1061）。
 * @details    取**内容拷贝**：堆资源（IANA 解析数据）由本控件内部复制持有，
 *             调用方传入的 zone 仍归调用方，需自行 XTimeZone_release
 *             （Qt 的值语义同款）。同值早退（spec 与偏移/id 一致时不重设）。
 *             **[2026-11-29] 瞬时重表达**：对齐 Qt
 *             QDateTimeEditPrivate::updateTimeZone（qdatetimeedit.cpp:1775-1789）
 *             ——minimum/maximum/value 逐个换算到新时区，**瞬时不变、墙上钟
 *             变**（如 UTC 12:00 换 UTC+08:00 得 20:00）；纯时间段格式下
 *             换算后时间范围倒置时重置为当前值当日全天。9999 年界饱和
 *             （有界偏差，见文件头 @details）。设置后同步把 m_timeSpec 置为
 *             zone 的 spec（对齐 Qt updateTimeZone 的 timeSpec 联动）。
 * @param      self 目标控件；NULL 时不执行任何操作。
 * @param      zone 时区值；NULL 视为 LocalTime。
 * @return     无。
 * @warning    传入 zone 的所有权**不转移**；控件内部持有一份独立副本。
 */
void XDateTimeEdit_setTimeZone(XDateTimeEdit* self, const XTimeZone* zone);
/** @brief 设置当前编辑分段（对标 setCurrentSectionIndex）。
 * @param self 目标控件。
 * @param index 分段序号。
 * @return 无返回值。
 */
void XDateTimeEdit_setCurrentSectionIndex(XDateTimeEdit* self, int index);
/** @brief 查询当前分段序号（对标 Q_PROPERTY currentSectionIndex READ；
 *         序号为分段在显示格式中的 0 基位置，与分段枚举码分离）。 */
int XDateTimeEdit_currentSectionIndex(const XDateTimeEdit* self);

/**
 * @brief      设置日期时间。
 */
void XDateTimeEdit_setDateTime(XDateTimeEdit* self,
                               const XDateTime* dateTime);
/**
 * @brief      获取日期时间。
 */
const XDateTime* XDateTimeEdit_dateTime(const XDateTimeEdit* self);
/**
 * @brief      设置日期。
 */
void XDateTimeEdit_setDate(XDateTimeEdit* self, const XDate* date);
/**
 * @brief      获取日期。
 */
XDate XDateTimeEdit_date(const XDateTimeEdit* self);
/**
 * @brief      设置时间。
 */
void XDateTimeEdit_setTime(XDateTimeEdit* self, const XTime* time);
/**
 * @brief      获取时间。
 */
XTime XDateTimeEdit_time(const XDateTimeEdit* self);
/**
 * @brief      获取最小日期时间。
 */
const XDateTime* XDateTimeEdit_minimumDateTime(const XDateTimeEdit* self);
/**
 * @brief      设置最小日期时间。
 */
void XDateTimeEdit_setMinimumDateTime(XDateTimeEdit* self,
                                      const XDateTime* dateTime);
/**
 * @brief      获取最大日期时间。
 */
const XDateTime* XDateTimeEdit_maximumDateTime(const XDateTimeEdit* self);
/**
 * @brief      设置最大日期时间。
 */
void XDateTimeEdit_setMaximumDateTime(XDateTimeEdit* self,
                                      const XDateTime* dateTime);
/**
 * @brief      获取最小日期（对标 QDateTimeEdit::minimumDate）。
 * @details    返回最小值 m_minimum 的日期部分；时间部分由
 *             minimumTime 查询。
 * @param      self 目标控件；传入 NULL 时返回零值日期。
 * @return     按值返回 XDate；self 为 NULL 时返回全零（无效）日期。
 */
XDate XDateTimeEdit_minimumDate(const XDateTimeEdit* self);
/**
 * @brief      设置最小日期（对标 QDateTimeEdit::setMinimumDate）。
 * @details    保留当前最小时间部分，仅替换日期部分后经
 *             setMinimumDateTime 应用并钳位当前值。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param      date 最小日期；NULL 时保持原范围不变。
 * @return     无。
 */
void XDateTimeEdit_setMinimumDate(XDateTimeEdit* self, const XDate* date);
/**
 * @brief      获取最大日期（对标 QDateTimeEdit::maximumDate）。
 * @param      self 目标控件；传入 NULL 时返回零值日期。
 * @return     按值返回 XDate；self 为 NULL 时返回全零（无效）日期。
 */
XDate XDateTimeEdit_maximumDate(const XDateTimeEdit* self);
/**
 * @brief      设置最大日期（对标 QDateTimeEdit::setMaximumDate）。
 * @details    保留当前最大时间部分，仅替换日期部分后经
 *             setMaximumDateTime 应用并钳位当前值。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param      date 最大日期；NULL 时保持原范围不变。
 * @return     无。
 */
void XDateTimeEdit_setMaximumDate(XDateTimeEdit* self, const XDate* date);
/**
 * @brief      获取最小时间（对标 QDateTimeEdit::minimumTime）。
 * @param      self 目标控件；传入 NULL 时返回零值时间。
 * @return     按值返回 XTime；self 为 NULL 时返回全零（无效）时间。
 */
XTime XDateTimeEdit_minimumTime(const XDateTimeEdit* self);
/**
 * @brief      设置最小时间（对标 QDateTimeEdit::setMinimumTime）。
 * @details    保留当前最小日期部分，仅替换时间部分后经
 *             setMinimumDateTime 应用并钳位当前值。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param      time 最小时间；NULL 时保持原范围不变。
 * @return     无。
 */
void XDateTimeEdit_setMinimumTime(XDateTimeEdit* self, const XTime* time);
/**
 * @brief      获取最大时间（对标 QDateTimeEdit::maximumTime）。
 * @param      self 目标控件；传入 NULL 时返回零值时间。
 * @return     按值返回 XTime；self 为 NULL 时返回全零（无效）时间。
 */
XTime XDateTimeEdit_maximumTime(const XDateTimeEdit* self);
/**
 * @brief      设置最大时间（对标 QDateTimeEdit::setMaximumTime）。
 * @details    保留当前最大日期部分，仅替换时间部分后经
 *             setMaximumDateTime 应用并钳位当前值。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param      time 最大时间；NULL 时保持原范围不变。
 * @return     无。
 */
void XDateTimeEdit_setMaximumTime(XDateTimeEdit* self, const XTime* time);
/**
 * @brief      复位最小日期为默认下界（对标 QDateTimeEdit::clearMinimumDate）。
 * @details    恢复为本类 init 的默认最小日期 1752-09-14（时间部分不变，
 *             对齐 Qt QDATETIMEEDIT_COMPAT_DATE_MIN）。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @return     无。
 */
void XDateTimeEdit_clearMinimumDate(XDateTimeEdit* self);
/**
 * @brief      复位最大日期为默认上界（对标 QDateTimeEdit::clearMaximumDate）。
 * @details    恢复为本类 init 的默认最大日期 9999-12-31（时间部分不变，
 *             对齐 Qt QDATETIMEEDIT_DATE_MAX）。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @return     无。
 */
void XDateTimeEdit_clearMaximumDate(XDateTimeEdit* self);
/**
 * @brief      复位最小时间为 00:00:00.000（对标 QDateTimeEdit::clearMinimumTime）。
 * @details    日期部分保持不变。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @return     无。
 */
void XDateTimeEdit_clearMinimumTime(XDateTimeEdit* self);
/**
 * @brief      复位最大时间为 23:59:59.999（对标 QDateTimeEdit::clearMaximumTime）。
 * @details    日期部分保持不变。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @return     无。
 */
void XDateTimeEdit_clearMaximumTime(XDateTimeEdit* self);
/**
 * @brief      复位最小值为 init 默认（对标 QDateTimeEdit::clearMinimumDateTime）。
 * @details    恢复为 1752-09-14 00:00:00.000 并钳位当前值。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @return     无。
 */
void XDateTimeEdit_clearMinimumDateTime(XDateTimeEdit* self);
/**
 * @brief      复位最大值为 init 默认（对标 QDateTimeEdit::clearMaximumDateTime）。
 * @details    恢复为 9999-12-31 23:59:59.999 并钳位当前值。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @return     无。
 */
void XDateTimeEdit_clearMaximumDateTime(XDateTimeEdit* self);
/**
 * @brief      同时设置日期上下界（对标 QDateTimeEdit::setDateRange）。
 * @details    等价于依次调用 setMinimumDate/setMaximumDate；NULL 参数的
 *             处理与对应单值函数一致。
 * @param      self 目标控件。
 * @param      min 最小日期；借用，不取得所有权。
 * @param      max 最大日期；借用，不取得所有权。
 * @return     无。
 */
void XDateTimeEdit_setDateRange(XDateTimeEdit* self, const XDate* min,
                                const XDate* max);
/**
 * @brief      同时设置时间上下界（对标 QDateTimeEdit::setTimeRange）。
 * @param      self 目标控件。
 * @param      min 最小时间；借用，不取得所有权。
 * @param      max 最大时间；借用，不取得所有权。
 * @return     无。
 */
void XDateTimeEdit_setTimeRange(XDateTimeEdit* self, const XTime* min,
                                const XTime* max);
/**
 * @brief      同时设置日期时间上下界（对标 QDateTimeEdit::setDateTimeRange）。
 * @param      self 目标控件。
 * @param      min 最小日期时间；借用，不取得所有权。
 * @param      max 最大日期时间；借用，不取得所有权。
 * @return     无。
 */
void XDateTimeEdit_setDateTimeRange(XDateTimeEdit* self,
                                    const XDateTime* min,
                                    const XDateTime* max);
/**
 * @brief      设置显示格式（缺省 "yyyy/M/d HH:mm"，对齐 Qt 缺省区域短格式）。
 */
void XDateTimeEdit_setDisplayFormat(XDateTimeEdit* self,
                                    const char* utf8);
/**
 * @brief      获取显示格式。
 */
const char* XDateTimeEdit_displayFormat(const XDateTimeEdit* self);
/**
 * @brief      获取当前编辑分段。
 */
int XDateTimeEdit_currentSection(const XDateTimeEdit* self);
/**
 * @brief      设置当前编辑分段（对标 setCurrentSection：NoSection 或
 *             分段不在显示格式中时不动作）。
 */
void XDateTimeEdit_setCurrentSection(XDateTimeEdit* self, int section);
/**
 * @brief      获取显示分段掩码（对标 QDateTimeEdit::displayedSections）。
 * @details    掩码位按 XDateTimeEditSection 取值组合（日期段 | 时间段）；
 *             本口径下「显示分段」与内部 sections 是同一承载。
 * @param      self 目标控件；可为 NULL。
 * @return     分段掩码；self 为 NULL 时返回 0。
 */
int XDateTimeEdit_displayedSections(const XDateTimeEdit* self);

/* ==================== 分段查询族（对标 sectionCount、sectionAt、
 *                     sectionText、displayedSections、setSelectedSection） ==================== */

/**
 * @brief      查询显示分段数（对标 QDateTimeEdit::sectionCount）。
 * @details    按 displayFormat 中可识别分段记号（yyyy/MM/dd/dddd/ddd/
 *             HH/h/hh/mm/ss/zzz/zz/z/AP(A)）出现次数计数；格式为 NULL
 *             时按默认格式 "yyyy/M/d HH:mm"。
 * @param      self 目标控件；NULL 返回 0。
 * @return     分段个数（0~16）。
 */
int XDateTimeEdit_sectionCount(const XDateTimeEdit* self);
/**
 * @brief      查询指定位置的分段（对标 QDateTimeEdit::sectionAt）。
 * @details    index 为分段在格式串中的出现序号（0 起，与 sectionCount
 *             配套）；越界返回 NoSection。
 * @param      self 目标控件；NULL 返回 NoSection。
 * @param      index 分段位置序号（0 起）。
 * @return     分段枚举值（XDateTimeEditSection）；越界为 NoSection(0)。
 */
int XDateTimeEdit_sectionAt(const XDateTimeEdit* self, int index);
/**
 * @brief      查询指定分段的显示文本（对标 QDateTimeEdit::sectionText）。
 * @details    按分段记号位宽渲染当前值（年份 4 位、其余数字段 2 位、
 *             h/z 按 1~3 位档位）；ddd/dddd 返回星期文案（周一..周日/
 *             星期一..星期日）、AmPmSection 返回「上午/下午」；分段未
 *             在格式中出现时返回空文本。同码多档（如 "dd ddd"）取格式
 *             中先出现者。
 * @param      self 目标控件；NULL 返回空文本对象。
 * @param      section 分段枚举值（XDateTimeEditSection）。
 * @return     新建 XString*；调用方负责 XClassDelete 释放。
 */
XString* XDateTimeEdit_sectionText(const XDateTimeEdit* self, int section);
/**
 * @brief      设置选中分段（对标 QDateTimeEdit::setSelectedSection）。
 * @details    section 为 NoSection 时反选全部文本；其余仅当该分段确实
 *             出现在显示格式中才生效，否则保持原分段不变（对齐 Qt 的
 *             有效性检查）。
 * @param      self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param      section 分段枚举值（XDateTimeEditSection）。
 * @return     无返回值。
 */
void XDateTimeEdit_setSelectedSection(XDateTimeEdit* self, int section);

/* ==================== 信号 ==================== */

/**
 * @brief      日期时间变化信号（真发射）。
 */
void* XDateTimeEdit_dateTimeChanged_signal(XDateTimeEdit* self,
                                           const XDateTime* dateTime);
/**
 * @brief      日期变化信号（真发射）。
 */
void* XDateTimeEdit_dateChanged_signal(XDateTimeEdit* self,
                                       const XDate* date);
/**
 * @brief      时间变化信号（真发射）。
 */
void* XDateTimeEdit_timeChanged_signal(XDateTimeEdit* self,
                                       const XTime* time);
/* 用户变体信号按 Qt 6.8 归属放在子类（QDateTimeEdit 基类亦无
 * userDateChanged/userTimeChanged）：XDateEdit.h 声明
 * XDateEdit_userDateChanged_signal、XTimeEdit.h 声明
 * XTimeEdit_userTimeChanged_signal，由子类构造连接基类
 * dateChanged/timeChanged 转发发射（程序性 setDate/setTime 同样
 * 触发，对齐 Qt connect(this, &QDateEdit::dateChanged,
 * this, &QDateEdit::userDateChanged) 语义）。 */

#endif /* XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON */

#endif /* XGUI_ON */

#endif /* XDATETIMEEDIT_H */
