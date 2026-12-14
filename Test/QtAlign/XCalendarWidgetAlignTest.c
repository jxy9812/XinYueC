/**
 * @file       XCalendarWidgetAlignTest.c
 * @brief      XCalendarWidget × Qt 6.8 QCalendarWidget 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/
 *             qcalendarwidget.h 与 Qt 6.8 源码
 *             src/widgets/widgets/qcalendarwidget.cpp；关键行为用本机
 *             Qt 6.8.0（系统 Qt，offscreen）探针实测：
 *             - 构造默认：selectedDate=当前日期、firstDayOfWeek=1（周一）、
 *               gridVisible=false、navigationBarVisible=true、
 *               selectionMode=SingleSelection、horizontalHeaderFormat=2
 *               （ShortDayNames）、verticalHeaderFormat=1
 *               （ISOWeekNumbers）、dateEditEnabled=true、
 *               dateEditAcceptDelay=1500；
 *             - 日期范围默认 [儒略日 1, 9999-12-31]
 *               （qcalendarwidget.cpp:2531-2534/2587-2590，实测
 *               minimumDate().toJulianDay()==1）；
 *             - setSelectedDate：无效日期忽略；同值零信号；改值即翻到该
 *               月并发 selectionChanged（qcalendarwidget.cpp:2303-2320）；
 *             - setMinimumDate/setMaximumDate：无效日期忽略；最小值越过
 *               最大值时反向抬/降（QCalendarModel::setMinimumDate/
 *               setMaximumDate，qcalendarwidget.cpp:1200-1224；实测
 *               setMinimumDate(2021) 后 setMaximumDate(2020) 两者都变
 *               2020-05-05），选中越界即钳位并发 selectionChanged；
 *             - 翻页：setCurrentPage 同页零信号；showNextMonth/PrevMonth
 *               跨年进位（实测 2024-12 → 2025-1、2024-1 → 2023-12）；
 *               showSelectedDate/showToday 回对应月；
 *             - 点击网格：**按下不选、释放才选中并 clicked**
 *               （QCalendarView::mouseReleaseEvent 的 validDateClicked
 *               分支，qcalendarwidget.cpp:1523-1545）；NoSelection 下不
 *               选中、不发 clicked；
 *             - ISO 周号列：verticalHeaderFormat=ISOWeekNumbers 时左侧留出
 *               周号列（该列不可点选）；NoVerticalHeader 时日期网格从 0 起；
 *             - 月份下拉菜单：点导航条月份文本弹出 12 个月份条目，
 *               范围外月份置灰（Qt updateMonthMenu），选中条目翻页；
 *               条目文本与导航条月份文本取内置月名表（Qt
 *               `QCalendar::standaloneMonthName(locale, ..., LongFormat)`
 *               口径：zh = 一月..十二月、en = January..December、
 *               de = Januar..、ja = 1月..；Jalali = Farvardin..、
 *               IslamicCivil = Muharram..；见 monthNameLocalized）；
 *             - sizeHint 由字体度量推导且 sizeHint()==minimumSizeHint()
 *               （qcalendarwidget.cpp:2178-2184 实测 320x172）。
 * @note        dateEditEnabled/dateEditAcceptDelay 的 QCalendarTextNavigator
 *             行为已接线（数字键入开层、停手 dateEditAcceptDelay 提交、
 *             Enter 立即提交、禁能抑制提交且在到期自然收层），本文件用真事件调度器
 *             （XCoreApplication_processEvents）锁 199/210ms 边界、Enter
 *             立即提交、运行期改延迟与禁能不提交；并用
 *             XCalendarWidget_Protected.h 的「会话开层 / 定时器真注册态」
 *             观察点锁 Enter/失焦/禁能/Esc/到期提交后的 timer 注销（不靠
 *             短延迟时间窗猜 kill 是否漏掉），另覆盖 Backspace 跨段删除、
 *             方向键换段/增减、字母键不开层与提交跨月 currentPageChanged。
 *             Qt 侧语义与差异见 Src/XGui/Widget/XCalendarWidget.c 导航器段。
 *             [deferred] calendar()/setCalendar(QCalendar) 已接通（XCalendar
 *             值对象），网格排布也已按该历法改排（B4 批：月首日/月天数/
 *             格内日号走 XCalendar）；月名本地化已按内置月名表落地
 *             （monthNameLocalized），支持罗马历族 zh/de/ja/en 与
 *             Jalali/IslamicCivil 的历法自身表。残留差异只剩 Jalali/
 *             IslamicCivil 在非 root 区域的本地化译名（需 CLDR）与 Qt 的
 *             MinimumDayOffset 整月上移（见 XCalendarWidget.h 文件头
 *             @note ②）。[calendarJalali] 新增 Jalali 后端与控件生效锁
 *             （JDN/年月日对拍 Qt 探针、setCalendar 回读、网格/月菜单/
 *             导航标题）。
 *             [局部刷新 2026-11-22] 本文件末尾新增三组锁：updateCell 只标
 *             单格（m_dirty 观测）、同页选中变化只标旧格+新格（跨月仍整
 *             板）、部分 PAINT 与整幅绘制逐像素一致（脏区外不落墨；覆盖
 *             导航条/表头/单格/跨带/周号列/网格线/选中变化/日期文本层）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XCALENDARWIDGET_ON

#include "XCalendarWidget.h"
#include "XCalendarWidget_Protected.h" /* 会话开层/定时器真注册态观察点 */
#include "XMenu.h"
#include "XAction.h"
#include "XWidget.h"
#include "XObject.h"
#include "XObject_Protected.h"
#include "XEvent.h"
#include "XFont.h"
#include "XCoreApplication.h" /* processEvents：驱动日期文本导航器真定时器 */
#include "XEventLoop.h"
#include "XDateTime.h"        /* XDateTime_currentMSecsSinceEpoch：边界计时 */
#include "XWindowEvent.h"     /* XFocusEvent（失焦立即提交）/ XPaintEvent（局部刷新锁） */
#include "XImage.h"           /* XWidget_grab：文本层绘制冒烟 */
#include "XPainter.h"         /* XPainter_textWidth：标题合成串量宽对照
                                  （月名本地化后与实现同源量宽） */
#include "XWidget_Protected.h" /* XWidget_paintEvent_base：部分 PAINT 直接派发
                                  （XRegion/XGeometry 经 XWidget.h 引入） */
#include "XLocale.h"           /* GAP-02：XLocale_firstDayOfWeek 直接对照 */
#include "XGuiApplication.h"   /* platformLocaleUtf8 注入态（有 app 时） */
#include "XString.h"           /* XString_create_utf8：控件显式 locale */
#include "XStringUtils.h"      /* XSnprintf：按实现同款公式复算标题串 */

/** @brief selectionChanged / clicked / currentPageChanged 计数。 */
static int xq_cal_selection = 0;
static int xq_cal_clicked = 0;
static int xq_cal_page = 0;
static int xq_cal_activated = 0;
/** @brief 最近一次 clicked 的载荷日期（校验释放点日期）。 */
static int xq_cal_clickedDay = 0;

static void xq_cal_onSelection(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++xq_cal_selection;
}

static void xq_cal_onClicked(XObject* receiver, XVarList* args)
{
    XDate date;
    (void)receiver;
    if (args) {
        XVarList_args_1(args, XDate*, date);
        if (date) xq_cal_clickedDay = XDate_day(date);
    }
    ++xq_cal_clicked;
}

static void xq_cal_onPage(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++xq_cal_page;
}

/** @brief activated 计数（日期文本 Enter 提交路径的编辑完成信号）。 */
static void xq_cal_onActivated(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++xq_cal_activated;
}

/** @brief 向日历投递一次按键（数字键用 ASCII 码位，导航器按此口径识别）。 */
static void xq_cal_key(XCalendarWidget* cal, int key)
{
    XKeyEvent ke;
    if (!cal) return;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, key,
                   XKeyboardModifier_NoModifier);
    XObject_event_base((XObject*)cal, (XEvent*)&ke);
}

/** @brief 连投一串数字键（如 "20250308"）。 */
static void xq_cal_digits(XCalendarWidget* cal, const char* digits)
{
    for (; digits && *digits; ++digits)
        xq_cal_key(cal, (int)(unsigned char)*digits);
}

/** @brief 投递一次失焦（XFocusEvent → 导航器立即提交）。 */
static void xq_cal_focusOut(XCalendarWidget* cal)
{
    XFocusEvent* ev;
    if (!cal) return;
    ev = XFocusEvent_create(XEVENT_TYPE_FOCUS_OUT, XFocusReason_Other);
    if (!ev) return;
    (void)XCoreApplication_sendEvent((XObject*)cal, (XEvent*)ev);
    XClassDelete((XClass*)ev);
}

/** @brief processEvents 自旋等待 ms 毫秒（以真事件调度器驱动 XObject
 *         定时器；对齐 XScrollBarHoverAlignTest 的 shv_spinProcessEvents
 *         口径——不是手工派发 XTimerEvent 的假路径）。 */
static void xq_cal_spin(int ms)
{
    int64_t deadline = XDateTime_currentMSecsSinceEpoch() + (int64_t)ms;
    for (;;) {
        (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
        if (XDateTime_currentMSecsSinceEpoch() >= deadline) break;
    }
}

/** @brief 自旋到「最后一次键入后 elapsedMs 毫秒」（同期检查边界）。 */
static void xq_cal_spinUntil(int64_t t0, int elapsedMs)
{
    for (;;) {
        (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
        if (XDateTime_currentMSecsSinceEpoch() - t0 >= (int64_t)elapsedMs)
            break;
    }
}

/** @brief 在控件本地坐标 (x,y) 注入一次左键按下。 */
static void xq_cal_press(XCalendarWidget* cal, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!cal) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                     XMouseButton_LeftButton,
                     XKeyboardModifier_NoModifier, pos);
    XObject_event_base((XObject*)cal, (XEvent*)&me);
}

/** @brief 注入一次左键释放。 */
static void xq_cal_release(XCalendarWidget* cal, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!cal) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                     XMouseButton_LeftButton,
                     XKeyboardModifier_NoModifier, pos);
    XObject_event_base((XObject*)cal, (XEvent*)&me);
}

/** @brief 完整点击（按下 + 释放）。 */
static void xq_cal_click(XCalendarWidget* cal, int x, int y)
{
    xq_cal_press(cal, x, y);
    xq_cal_release(cal, x, y);
}

/** @brief 注入一次左键双击（Qt QCalendarView::mouseDoubleClickEvent 路径）。 */
static void xq_cal_doubleClick(XCalendarWidget* cal, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!cal) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK,
                     XMouseButton_LeftButton,
                     XKeyboardModifier_NoModifier, pos);
    XObject_event_base((XObject*)cal, (XEvent*)&me);
}

/** @brief 构造默认值（Qt 6.8 探针逐项实测）。 */
XQ_TEST(XCalendarWidget, constructorDefaults)
{
    XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
    XDate today;
    XDate sel;
    XDate dmin;
    XDate dmax;
    XSize hint;
    XSize minHint;
    XQ_REQUIRE(cal != NULL);

    /* 选中日期与显示页=当前日期（qcalendarwidget.cpp init
     * setSelectedDate(QDate::currentDate())）。 */
    today = XDate_currentDate();
    sel = XCalendarWidget_selectedDate(cal);
    XQ_EQ_I64(XDate_compare(&sel, &today), 0);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), XDate_year(&today));
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), XDate_month(&today));

    /* 探针实测：firstDow=1、grid=0、nav=1、mode=1、hdr=2、vhdr=1、
     * dateEditEnabled=1、delay=1500。[GAP-02] firstDow 缺省改为取区域设置；
     * qt-align 宿主无 XGuiApplication（平台区域为空）⇒ CLDR 默认 Monday=1，
     * 与探针值一致（区域相关的完整用例见 firstDayOfWeekLocale*）。 */
    XQ_EQ_I64(XCalendarWidget_firstDayOfWeek(cal), 1);
    XQ_CHECK(!XCalendarWidget_isGridVisible(cal));
    XQ_CHECK(XCalendarWidget_isNavigationBarVisible(cal));
    XQ_EQ_I64(XCalendarWidget_selectionMode(cal),
              XCalendarSelectionMode_SingleSelection);
    XQ_EQ_I64(XCalendarWidget_horizontalHeaderFormat(cal),
              XCalendarHorizontalHeaderFormat_ShortDayNames);
    /* 枚举数值对齐 Qt：0=NoVerticalHeader、1=ISOWeekNumbers。 */
    XQ_EQ_I64(XCalendarWidget_verticalHeaderFormat(cal),
              XCalendarVerticalHeaderFormat_ISOWeekNumbers);
    XQ_CHECK(XCalendarWidget_isDateEditEnabled(cal));
    XQ_EQ_I64(XCalendarWidget_dateEditAcceptDelay(cal), 1500);

    /* 日期范围默认 [儒略日 1, 9999-12-31]（Qt 6.8 探针
     * minimumDate().toJulianDay()==1）。 */
    dmin = XCalendarWidget_minimumDate(cal);
    dmax = XCalendarWidget_maximumDate(cal);
    /* XDate 的儒略日字段即 m_jd（XDate_toJulianDay 未在头文件导出）。 */
    XQ_EQ_I64(dmin.m_jd, 1);
    XQ_EQ_I64(XDate_year(&dmax), 9999);
    XQ_EQ_I64(XDate_month(&dmax), 12);
    XQ_EQ_I64(XDate_day(&dmax), 31);

    /* sizeHint == minimumSizeHint 且由字体度量推导（Qt 6.8
     * `QSize QCalendarWidget::sizeHint() const { return minimumSizeHint(); }`）。 */
    hint = XWidget_sizeHint_base((XWidget*)cal);
    minHint = XWidget_minimumSizeHint_base((XWidget*)cal);
    XQ_EQ_I64(hint.width, minHint.width);
    XQ_EQ_I64(hint.height, minHint.height);
    XQ_CHECK(hint.width > 7 * 10);
    XQ_CHECK(hint.height > 6 * 10);

    /* NULL getter 与默认自洽（避免 getter 空值/默认互相矛盾）。 */
    XQ_EQ_I64(XCalendarWidget_horizontalHeaderFormat(NULL),
              XCalendarHorizontalHeaderFormat_ShortDayNames);
    XQ_EQ_I64(XCalendarWidget_verticalHeaderFormat(NULL),
              XCalendarVerticalHeaderFormat_ISOWeekNumbers);
    XQ_CHECK(XCalendarWidget_isDateEditEnabled(NULL));

    /* 简单存取对：每周首日/网格/导航条。 */
    XCalendarWidget_setFirstDayOfWeek(cal, 7);
    XQ_EQ_I64(XCalendarWidget_firstDayOfWeek(cal), 7);
    XCalendarWidget_setGridVisible(cal, true);
    XQ_CHECK(XCalendarWidget_isGridVisible(cal));
    XCalendarWidget_setNavigationBarVisible(cal, false);
    XQ_CHECK(!XCalendarWidget_isNavigationBarVisible(cal));
    XCalendarWidget_setVerticalHeaderFormat(cal,
        XCalendarVerticalHeaderFormat_NoVerticalHeader);
    XQ_EQ_I64(XCalendarWidget_verticalHeaderFormat(cal),
              XCalendarVerticalHeaderFormat_NoVerticalHeader);

    XClassDelete((XClass*)cal);
}

/** @brief [GAP-02] XLocale 周首日映射（CLDR weekData，经 Qt 6.8.3
 *         qlocale_data_p.h 的 dow1st 列核对）：地区码解析与取值域。
 *         XLocale 是纯函数，不依赖 XGuiApplication 实例。 */
XQ_TEST(XCalendarWidget, firstDayOfWeekLocaleMapping)
{
    /* 美式 = Sunday(7)；连字符写法等价；带 charset 后缀等价。 */
    XQ_EQ_I64(XLocale_firstDayOfWeek("en_US"), 7);
    XQ_EQ_I64(XLocale_firstDayOfWeek("en-US"), 7);
    XQ_EQ_I64(XLocale_firstDayOfWeek("en_US.UTF-8"), 7);
    /* 简体中文 / 德 / 英 / 法 = Monday(1)（CLDR root）。 */
    XQ_EQ_I64(XLocale_firstDayOfWeek("zh_CN"), 1);
    XQ_EQ_I64(XLocale_firstDayOfWeek("de_DE"), 1);
    XQ_EQ_I64(XLocale_firstDayOfWeek("en_GB"), 1);
    XQ_EQ_I64(XLocale_firstDayOfWeek("fr_FR"), 1);
    /* 日本 / 韩 / 台 = Sunday(7)。 */
    XQ_EQ_I64(XLocale_firstDayOfWeek("ja_JP"), 7);
    XQ_EQ_I64(XLocale_firstDayOfWeek("ko_KR"), 7);
    XQ_EQ_I64(XLocale_firstDayOfWeek("zh_TW"), 7);
    /* 阿拉伯 LOTR 地区 = Saturday(6)；马尔代夫 = Friday(5)。 */
    XQ_EQ_I64(XLocale_firstDayOfWeek("ar_EG"), 6);
    XQ_EQ_I64(XLocale_firstDayOfWeek("ar_SA"), 7);
    XQ_EQ_I64(XLocale_firstDayOfWeek("dv_MV"), 5);
    /* C / POSIX / NULL / 只有语言码 ⇒ CLDR 默认 Monday(1)。 */
    XQ_EQ_I64(XLocale_firstDayOfWeek("C"), 1);
    XQ_EQ_I64(XLocale_firstDayOfWeek("POSIX"), 1);
    XQ_EQ_I64(XLocale_firstDayOfWeek(NULL), 1);
    XQ_EQ_I64(XLocale_firstDayOfWeek("zh"), 1);
    /* 钳位包装恒在 [1,7]。 */
    XQ_EQ_I64(XLocale_firstDayOfWeekClamped("en_US"), 7);
    XQ_EQ_I64(XLocale_firstDayOfWeekClamped("zh_CN"), 1);
}

/** @brief [GAP-02] 构造缺省等于当前区域期望 + 显式设置不粘滞（LocaleChange
 *         无条件覆盖）+ LocaleChange 重设并旋转列序（对标
 *         qcalendarwidget.cpp:945/3101-3102）。
 * @details qt-align 宿主只有 XCoreApplication（无 XGuiApplication）⇒
 *          平台区域为空时构造期望 = CLDR 默认 Monday(1)，与 XLocale 直接解析
 *          同口径；LocaleChange 走 XWidget_setLocale 注入控件 locale，经
 *          changeEvent → xcal_localeFirstDay 重设首日（该来源与平台 locale
 *          共用同一解析逻辑）。 */
XQ_TEST(XCalendarWidget, firstDayOfWeekLocaleAndExplicit)
{
    XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
    const char* plat;
    int expected;
    XString* loc;
    XDate cell;
    XQ_REQUIRE(cal != NULL);

    /* ① 构造后落在 [1,7] 且等于「当前区域」期望值。 */
    plat = XGuiApplication_platformLocaleUtf8();
    expected = (plat && plat[0]) ? XLocale_firstDayOfWeekClamped(plat) : 1;
    XQ_CHECK(XCalendarWidget_firstDayOfWeek(cal) >= 1);
    XQ_CHECK(XCalendarWidget_firstDayOfWeek(cal) <= 7);
    XQ_EQ_I64(XCalendarWidget_firstDayOfWeek(cal), expected);

    /* ② LocaleChange：注入 en_US ⇒ Sunday(7)，列序首列星期 = 7。 */
    loc = XString_create_utf8("en_US");
    XQ_REQUIRE(loc != NULL);
    XWidget_setLocale((XWidget*)cal, loc);
    XQ_EQ_I64(XCalendarWidget_firstDayOfWeek(cal), 7);
    cell = XCalendarWidget_dateAt(cal, 0, 0);
    XQ_EQ_I64(XDate_dayOfWeek(&cell), 7);

    /* ③ LocaleChange：换 zh_CN ⇒ Monday(1)，列序首列星期 = 1。 */
    XString_assign_utf8(loc, "zh_CN");
    XWidget_setLocale((XWidget*)cal, loc);
    XQ_EQ_I64(XCalendarWidget_firstDayOfWeek(cal), 1);
    cell = XCalendarWidget_dateAt(cal, 0, 0);
    XQ_EQ_I64(XDate_dayOfWeek(&cell), 1);

    /* ④ LocaleChange：换 ar_EG ⇒ Saturday(6)（CLDR 阿拉伯地区）。 */
    XString_assign_utf8(loc, "ar_EG");
    XWidget_setLocale((XWidget*)cal, loc);
    XQ_EQ_I64(XCalendarWidget_firstDayOfWeek(cal), 6);
    cell = XCalendarWidget_dateAt(cal, 0, 0);
    XQ_EQ_I64(XDate_dayOfWeek(&cell), 6);
    XClassDelete((XClass*)loc);

    /* ⑤ 显式设置不粘滞：setFirstDayOfWeek 后再 LocaleChange，Qt 无条件按
     *    新区域重设（qcalendarwidget.cpp:3101-3102 直接
     *    `setFirstColumnDay(locale().firstDayOfWeek())`，没有任何「显式
     *    设置」标志）。旧行为（显式值保留 3）在此必红。 */
    XCalendarWidget_setFirstDayOfWeek(cal, 3);
    XQ_EQ_I64(XCalendarWidget_firstDayOfWeek(cal), 3);
    loc = XString_create_utf8("en_US");
    XQ_REQUIRE(loc != NULL);
    XWidget_setLocale((XWidget*)cal, loc);
    XQ_EQ_I64(XCalendarWidget_firstDayOfWeek(cal), 7);
    cell = XCalendarWidget_dateAt(cal, 0, 0);
    XQ_EQ_I64(XDate_dayOfWeek(&cell), 7);
    /* 再次显式设 3，换 zh_CN 仍被区域覆盖回 1（列序同步）。 */
    XCalendarWidget_setFirstDayOfWeek(cal, 3);
    XString_assign_utf8(loc, "zh_CN");
    XWidget_setLocale((XWidget*)cal, loc);
    XQ_EQ_I64(XCalendarWidget_firstDayOfWeek(cal), 1);
    cell = XCalendarWidget_dateAt(cal, 0, 0);
    XQ_EQ_I64(XDate_dayOfWeek(&cell), 1);
    XClassDelete((XClass*)loc);

    /* ⑥ 显式设置读回 + 越界钳位。 */
    XCalendarWidget_setFirstDayOfWeek(cal, 7);
    XQ_EQ_I64(XCalendarWidget_firstDayOfWeek(cal), 7);
    XCalendarWidget_setFirstDayOfWeek(cal, 0);
    XQ_EQ_I64(XCalendarWidget_firstDayOfWeek(cal), 1);
    XCalendarWidget_setFirstDayOfWeek(cal, 8);
    XQ_EQ_I64(XCalendarWidget_firstDayOfWeek(cal), 7);
    /* NULL 控件读写零操作。 */
    XQ_EQ_I64(XCalendarWidget_firstDayOfWeek(NULL), 1);
    XCalendarWidget_setFirstDayOfWeek(NULL, 5);

    XClassDelete((XClass*)cal);
}

/** @brief 选中/范围钳位联动 + 范围互钳（QCalendarModel 语义）+ 无效日期守卫。 */
XQ_TEST(XCalendarWidget, selectionAndRangeCoercion)
{
    XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
    XDate d;
    XDate got;
    XDate before;
    XConnection* conn;
    XQ_REQUIRE(cal != NULL);
    conn = XObject_connect(
        (XObject*)cal, (size_t)XCalendarWidget_selectionChanged_signal(cal),
        (XObject*)cal, xq_cal_onSelection, XConnectionType_Direct);
    XQ_CHECK_PTR(conn);

    /* 改选中日期 ⇒ 翻到该月 + 发 selectionChanged（实测 1 次）。 */
    xq_cal_selection = 0;
    d = XDate_create_date(2020, 6, 15);
    XCalendarWidget_setSelectedDate(cal, &d);
    XQ_EQ_I64(xq_cal_selection, 1);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), 2020);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 6);
    /* 同值重设：零信号、不动页（qcalendarwidget.cpp:2303-2310 早退）。 */
    XCalendarWidget_setSelectedDate(cal, &d);
    XQ_EQ_I64(xq_cal_selection, 1);

    /* 无效日期忽略（qcalendarwidget.cpp `if (!date.isValid()) return;`）。 */
    before = XCalendarWidget_selectedDate(cal);
    {
        XDate bad = XDate_create();          /* m_jd == -1：无效 */
        XDate minBefore = XCalendarWidget_minimumDate(cal);
        XCalendarWidget_setSelectedDate(cal, &bad);
        got = XCalendarWidget_selectedDate(cal);
        XQ_EQ_I64(XDate_compare(&got, &before), 0);
        XCalendarWidget_setMinimumDate(cal, &bad);
        got = XCalendarWidget_minimumDate(cal);
        /* 无效下界被忽略：默认儒略日 1 保持不变。 */
        XQ_EQ_I64(XDate_compare(&got, &minBefore), 0);
        XQ_EQ_I64(got.m_jd, 1);
    }

    /* 下界钳位吃掉选中值：翻到新选中月 + 发一次 selectionChanged。 */
    xq_cal_selection = 0;
    d = XDate_create_date(2021, 1, 1);
    XCalendarWidget_setMinimumDate(cal, &d);
    got = XCalendarWidget_selectedDate(cal);
    XQ_EQ_I64(XDate_compare(&got, &d), 0);
    XQ_EQ_I64(xq_cal_selection, 1);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), 2021);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 1);
    /* 同值重设下界：零信号。 */
    XCalendarWidget_setMinimumDate(cal, &d);
    XQ_EQ_I64(xq_cal_selection, 1);

    /* 上界在选中值之上：零信号。 */
    d = XDate_create_date(2021, 3, 1);
    XCalendarWidget_setMaximumDate(cal, &d);
    XQ_EQ_I64(xq_cal_selection, 1);

    /* 上界降到下界之下 ⇒ 下界跟着降（QCalendarModel::setMaximumDate），
     * 选中钳到新上界 + 一次 selectionChanged。 */
    d = XDate_create_date(2020, 1, 1);
    XCalendarWidget_setMaximumDate(cal, &d);
    got = XCalendarWidget_selectedDate(cal);
    XQ_EQ_I64(XDate_compare(&got, &d), 0);
    XQ_EQ_I64(xq_cal_selection, 2);
    got = XCalendarWidget_minimumDate(cal);
    XQ_EQ_I64(XDate_compare(&got, &d), 0);
    XClassDelete((XClass*)cal);

    /* 反向：先给下界 2021-05-05，再给更早的上界 2020-05-05 ⇒ 两者都变
     * 2020-05-05（Qt 探针实测）。 */
    {
        XCalendarWidget* cal2 = XCalendarWidget_create(NULL, 0);
        XDate lo = XDate_create_date(2021, 5, 5);
        XDate hi = XDate_create_date(2020, 5, 5);
        XQ_REQUIRE(cal2 != NULL);
        XCalendarWidget_setMinimumDate(cal2, &lo);
        XCalendarWidget_setMaximumDate(cal2, &hi);
        got = XCalendarWidget_minimumDate(cal2);
        XQ_EQ_I64(XDate_year(&got), 2020);
        XQ_EQ_I64(XDate_month(&got), 5);
        XQ_EQ_I64(XDate_day(&got), 5);
        got = XCalendarWidget_maximumDate(cal2);
        XQ_EQ_I64(XDate_compare(&got, &hi), 0);
        got = XCalendarWidget_selectedDate(cal2);
        XQ_EQ_I64(XDate_compare(&got, &hi), 0);
        XClassDelete((XClass*)cal2);
    }

    /* clear 后回到 Qt 的默认边界（JD 1 / 9999-12-31）。 */
    {
        XCalendarWidget* cal3 = XCalendarWidget_create(NULL, 0);
        XDate lo = XDate_create_date(2021, 5, 5);
        XQ_REQUIRE(cal3 != NULL);
        XCalendarWidget_setMinimumDate(cal3, &lo);
        XCalendarWidget_clearMinimumDate(cal3);
        got = XCalendarWidget_minimumDate(cal3);
        XQ_EQ_I64(got.m_jd, 1);
        XCalendarWidget_clearMaximumDate(cal3);
        got = XCalendarWidget_maximumDate(cal3);
        XQ_EQ_I64(XDate_year(&got), 9999);
        XQ_EQ_I64(XDate_month(&got), 12);
        XQ_EQ_I64(XDate_day(&got), 31);
        XClassDelete((XClass*)cal3);
    }
}

/** @brief P0-21：setDateRange 的 Qt 口径——倒置输入 qSwap 成正序
 *         [max,min]（QCalendarModel::setRange，qcalendarwidget.cpp
 *         :1229-1231；旧实现"先抬 max 再降 min"收敛成 [max,max]，与
 *         Qt 相反）；同值早退 + 两端任一缺失/无效整调用不做
 *         （qcalendarwidget.cpp:2611-2618）；钳位吃掉选中值时
 *         selectionChanged **只发一次**（旧实现两次独立 setter 可各发
 *         一次）。 */
XQ_TEST(XCalendarWidget, setDateRangeSwapAndGuards)
{
    XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
    XDate d;
    XDate dmin;
    XDate dmax;
    XDate got;
    XConnection* conn;
    XQ_REQUIRE(cal != NULL);
    conn = XObject_connect(
        (XObject*)cal, (size_t)XCalendarWidget_selectionChanged_signal(cal),
        (XObject*)cal, xq_cal_onSelection, XConnectionType_Direct);
    XQ_CHECK_PTR(conn);

    /* 选中 2020-06-15，再倒置设范围 min=2022-03-01 / max=2022-02-01：
     * 交换后范围 [2022-02-01, 2022-03-01]，选中钳到新下界 ⇒ 一次信号
     * 并翻到新选中月。 */
    d = XDate_create_date(2020, 6, 15);
    XCalendarWidget_setSelectedDate(cal, &d);
    xq_cal_selection = 0;
    dmin = XDate_create_date(2022, 3, 1);
    dmax = XDate_create_date(2022, 2, 1);
    XCalendarWidget_setDateRange(cal, &dmin, &dmax);
    got = XCalendarWidget_minimumDate(cal);
    XQ_EQ_I64(XDate_year(&got), 2022);
    XQ_EQ_I64(XDate_month(&got), 2); /* 交换后下界 = 原上界。 */
    XQ_EQ_I64(XDate_day(&got), 1);
    got = XCalendarWidget_maximumDate(cal);
    XQ_EQ_I64(XDate_year(&got), 2022);
    XQ_EQ_I64(XDate_month(&got), 3); /* 交换后上界 = 原下界。 */
    XQ_EQ_I64(xq_cal_selection, 1);
    d = XDate_create_date(2022, 2, 1);
    got = XCalendarWidget_selectedDate(cal);
    XQ_EQ_I64(XDate_compare(&got, &d), 0);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), 2022);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 2);

    /* 同值重设（正序对 == 当前存储）：零信号（早退口径）。 */
    dmin = XDate_create_date(2022, 2, 1);
    dmax = XDate_create_date(2022, 3, 1);
    XCalendarWidget_setDateRange(cal, &dmin, &dmax);
    XQ_EQ_I64(xq_cal_selection, 1);

    /* 单侧缺失（NULL）⇒ 整调用不做：范围保持不动、零信号。 */
    {
        XDate newLo = XDate_create_date(2023, 1, 1);
        XDate newHi = XDate_create_date(2023, 12, 31);
        XDate bad = XDate_create(); /* m_jd==-1：无效。 */
        XCalendarWidget_setDateRange(cal, &newLo, NULL);
        got = XCalendarWidget_minimumDate(cal);
        XQ_EQ_I64(XDate_year(&got), 2022);
        XQ_EQ_I64(XDate_month(&got), 2);
        XCalendarWidget_setDateRange(cal, NULL, &newHi);
        got = XCalendarWidget_maximumDate(cal);
        XQ_EQ_I64(XDate_year(&got), 2022);
        XQ_EQ_I64(XDate_month(&got), 3);
        /* 单端无效 ⇒ 整调用不做。 */
        XCalendarWidget_setDateRange(cal, &newLo, &bad);
        got = XCalendarWidget_minimumDate(cal);
        XQ_EQ_I64(XDate_year(&got), 2022);
        XCalendarWidget_setDateRange(cal, &bad, &newHi);
        got = XCalendarWidget_maximumDate(cal);
        XQ_EQ_I64(XDate_year(&got), 2022);
        XQ_EQ_I64(xq_cal_selection, 1);
    }

    XClassDelete((XClass*)cal);
}

/** @brief 翻页 API：同页零信号、跨年进位、showSelectedDate/showToday。 */
XQ_TEST(XCalendarWidget, pageNavigation)
{
    XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
    XDate d;
    XDate today;
    XConnection* conn;
    XQ_REQUIRE(cal != NULL);
    conn = XObject_connect(
        (XObject*)cal,
        (size_t)XCalendarWidget_currentPageChanged_signal(cal, 0, 0),
        (XObject*)cal, xq_cal_onPage, XConnectionType_Direct);
    XQ_CHECK_PTR(conn);

    xq_cal_page = 0;
    XCalendarWidget_setCurrentPage(cal, 2024, 1);
    XQ_EQ_I64(xq_cal_page, 1);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), 2024);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 1);
    /* 同页重设：零信号（Qt showMonth 的变化判据）。 */
    XCalendarWidget_setCurrentPage(cal, 2024, 1);
    XQ_EQ_I64(xq_cal_page, 1);

    /* [2026-11-23 C3] 越界月**原样存储**（Qt showMonth 不钳位，
     * qcalendarwidget.cpp:1937-1949；本机 Qt 6.8.3 探针：monthShown
     * 返回 13/0、信号载荷同值、页面渲染为空网格）。 */
    xq_cal_page = 0;
    XCalendarWidget_setCurrentPage(cal, 2024, 13);
    XQ_EQ_I64(xq_cal_page, 1);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), 2024);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 13);
    /* 越界页可安全绘制（空网格：月首日/天数换算自然无效）。 */
    XWidget_resize((XWidget*)cal, 320, 260);
    {
        XImage* img = XWidget_grab((XWidget*)cal);
        XQ_CHECK(img != NULL);
        if (img) XClassDelete((XClass*)img);
    }
    /* 翻页从越界值继续按 Qt 同款算术（13 ⇒ 14；0 ⇒ -1）。 */
    XCalendarWidget_showNextMonth(cal);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 14);
    XCalendarWidget_setCurrentPage(cal, 2024, 0);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 0);
    XCalendarWidget_showPreviousMonth(cal);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), -1);
    XCalendarWidget_setCurrentPage(cal, 2024, 1); /* 回到常规页继续后续断言 */

    /* 跨年进位（Qt 实测 2024-12 → showNextMonth → 2025-1）。 */
    XCalendarWidget_setCurrentPage(cal, 2024, 12);
    XCalendarWidget_showNextMonth(cal);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), 2025);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 1);
    /* 反向跨年（2024-1 → showPreviousMonth → 2023-12）。 */
    XCalendarWidget_setCurrentPage(cal, 2024, 1);
    XCalendarWidget_showPreviousMonth(cal);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), 2023);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 12);

    /* 年翻页保持月份。 */
    XCalendarWidget_setCurrentPage(cal, 2024, 3);
    XCalendarWidget_showNextYear(cal);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), 2025);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 3);
    XCalendarWidget_showPreviousYear(cal);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), 2024);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 3);

    /* showSelectedDate：从别处回到选中日期所在月。 */
    d = XDate_create_date(2023, 8, 9);
    XCalendarWidget_setSelectedDate(cal, &d);
    XCalendarWidget_setCurrentPage(cal, 2020, 2);
    XCalendarWidget_showSelectedDate(cal);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), 2023);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 8);

    /* showToday：回到今日所在月（不改选中）。 */
    today = XDate_currentDate();
    XCalendarWidget_setCurrentPage(cal, 2019, 5);
    XCalendarWidget_showToday(cal);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), XDate_year(&today));
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), XDate_month(&today));

    XClassDelete((XClass*)cal);
}

/** @brief 网格点击联动（2024-01 首格=2024-01-01）+ 释放才发 clicked
 *         + NoSelection 语义 + ISO 周号列不可点。
 * @details 列几何按黑盒扫描定位（先点第 1 行找「选中日==1」与「==2」的
 *          像素区间）——2024-01-01 是周一，第一行七格恰是 1..7 号，
 *          扫描不会触发邻月翻页。 */
XQ_TEST(XCalendarWidget, gridClickSelectionOnRelease)
{
    XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
    XDate sel;
    int rowY = 52;   /* 导航 22 + 表头 18 ⇒ 第一行中心。 */
    int day1Start = -1;
    int day2Start = -1;
    int x;
    XQ_REQUIRE(cal != NULL);
    {
        XConnection* c1 = XObject_connect(
            (XObject*)cal,
            (size_t)XCalendarWidget_selectionChanged_signal(cal),
            (XObject*)cal, xq_cal_onSelection, XConnectionType_Direct);
        XConnection* c2 = XObject_connect(
            (XObject*)cal,
            (size_t)XCalendarWidget_clicked_signal(cal, NULL),
            (XObject*)cal, xq_cal_onClicked, XConnectionType_Direct);
        XQ_CHECK_PTR(c1);
        XQ_CHECK_PTR(c2);
    }
    XCalendarWidget_setCurrentPage(cal, 2024, 1);

    /* ISO 周号列（默认开启）：最左侧条带不可点（QCalendarModel 的竖向
     * 表头不接收点击）。 */
    xq_cal_selection = 0;
    xq_cal_clicked = 0;
    xq_cal_click(cal, 2, rowY);
    XQ_EQ_I64(xq_cal_clicked, 0);
    XQ_EQ_I64(xq_cal_selection, 0);

    /* 黑盒扫描第一行：找「选中日==1」「==2」的起始像素列。 */
    for (x = 0; x < 200; ++x) {
        xq_cal_click(cal, x, rowY);
        sel = XCalendarWidget_selectedDate(cal);
        if (day1Start < 0 && XDate_day(&sel) == 1) day1Start = x;
        else if (day1Start >= 0 && day2Start < 0 && XDate_day(&sel) == 2)
            day2Start = x;
        if (day2Start >= 0) break;
    }
    XQ_CHECK(day1Start > 0);   /* 0..weekW-1 是周号列 ⇒ 首列必然不从 0 起 */
    XQ_CHECK(day2Start > day1Start);
    {
        int day1Center = (day1Start + day2Start) / 2;
        int day2Center = day2Start + (day2Start - day1Start) / 2;

        /* 按下不改选中、不发 clicked（Qt 在释放时才 changeDate+clicked）。 */
        xq_cal_selection = 0;
        xq_cal_clicked = 0;
        xq_cal_press(cal, day1Center, rowY);
        XQ_EQ_I64(xq_cal_selection, 0);
        XQ_EQ_I64(xq_cal_clicked, 0);
        sel = XCalendarWidget_selectedDate(cal);
        /* 扫描在「选中日==2」的首个像素列 break，故扫描结束时选中是
         * 2 号；按下不改变选中（Qt 只在释放时 changeDate+clicked）。 */
        XQ_EQ_I64(XDate_day(&sel), 2);

        /* 释放：选中生效 + clicked 一次（载荷=释放点日期）。 */
        xq_cal_release(cal, day1Center, rowY);
        XQ_EQ_I64(xq_cal_selection, 1);
        XQ_EQ_I64(xq_cal_clicked, 1);
        XQ_EQ_I64(xq_cal_clickedDay, 1);
        sel = XCalendarWidget_selectedDate(cal);
        XQ_EQ_I64(XDate_year(&sel), 2024);
        XQ_EQ_I64(XDate_month(&sel), 1);
        XQ_EQ_I64(XDate_day(&sel), 1);

        /* 第二列 ⇒ 2 号。 */
        xq_cal_click(cal, day2Center, rowY);
        sel = XCalendarWidget_selectedDate(cal);
        XQ_EQ_I64(XDate_day(&sel), 2);
        XQ_EQ_I64(xq_cal_clickedDay, 2);

        /* NoSelection：不选中、不发 clicked（Qt readOnly 分支）。 */
        XCalendarWidget_setSelectionMode(cal,
                                         XCalendarSelectionMode_NoSelection);
        xq_cal_clicked = 0;
        xq_cal_click(cal, day1Center, rowY);
        sel = XCalendarWidget_selectedDate(cal);
        XQ_EQ_I64(XDate_day(&sel), 2);
        XQ_EQ_I64(xq_cal_clicked, 0);

        /* 恢复单选后同格点击生效。 */
        XCalendarWidget_setSelectionMode(cal,
                                         XCalendarSelectionMode_SingleSelection);
        xq_cal_click(cal, day1Center, rowY);
        sel = XCalendarWidget_selectedDate(cal);
        XQ_EQ_I64(XDate_day(&sel), 1);
    }

    XClassDelete((XClass*)cal);
}

/** @brief 月份下拉菜单（对标 Qt monthButton+monthMenu）：点月份文本弹出
 *         12 个条目、范围外置灰、选中条目翻页（gap 104）。 */
XQ_TEST(XCalendarWidget, monthMenu)
{
    XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
    XDate lo;
    int i;
    int enabledCount;
    XQ_REQUIRE(cal != NULL);
    XQ_CHECK(cal->m_monthMenu == NULL);   /* 懒创建 */

    XCalendarWidget_setCurrentPage(cal, 2024, 6);
    /* 月份文本命中区：标题「yyyy年<月名>」整串居中，月份段在年份段右侧。
     * 逐像素扫导航条（年份段点击只会进年份就地编辑，无副作用），
     * 直到月份菜单被懒创建。 */
    {
        int w = XWidget_width((XWidget*)cal);
        int x;
        for (x = w / 2; x < w && !cal->m_monthMenu; ++x)
            xq_cal_press(cal, x, 10);
    }
    /* 点击后菜单已建（12 个条目）。 */
    XQ_CHECK_PTR(cal->m_monthMenu);
    if (!cal->m_monthMenu) {
        XClassDelete((XClass*)cal);
        return;
    }
    for (i = 0; i < 12; ++i) XQ_CHECK_PTR(cal->m_monthActions[i]);
    /* 无范围收窄：12 个条目全可用（Qt updateMonthMenu 的 beg=1/end=12）。 */
    enabledCount = 0;
    for (i = 0; i < 12; ++i)
        if (XAction_isEnabled(cal->m_monthActions[i])) ++enabledCount;
    XQ_EQ_I64(enabledCount, 12);
    /* 条目文本取公历月名表（Qt standaloneMonthName LongFormat 中文探针
     * 值「一月」，不是旧「1月」格式化拼接）。 */
    {
        const XString* ts = XAction_text_const(cal->m_monthActions[0]);
        const char* text = ts ? XString_toUtf8(ts) : NULL;
        XQ_CHECK(text != NULL);
        if (text) XQ_EQ_STR(text, "一月");
    }

    /* 范围收窄到 2024-03 起：显示 2024 年时 1、2 月置灰、3 月可用
     * （Qt updateMonthMenu 的 beg/end 分支）。 */
    lo = XDate_create_date(2024, 3, 1);
    XCalendarWidget_setMinimumDate(cal, &lo);
    XCalendarWidget_setCurrentPage(cal, 2024, 6);
    enabledCount = 0;
    for (i = 0; i < 12; ++i)
        if (XAction_isEnabled(cal->m_monthActions[i])) ++enabledCount;
    XQ_EQ_I64(enabledCount, 10);
    XQ_CHECK(!XAction_isEnabled(cal->m_monthActions[0]));
    XQ_CHECK(!XAction_isEnabled(cal->m_monthActions[1]));
    XQ_CHECK(XAction_isEnabled(cal->m_monthActions[2]));

    /* 触发 5 月条目 ⇒ 翻到 2024-05（Qt _q_monthChanged）。 */
    XAction_trigger(cal->m_monthActions[4]);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), 2024);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 5);

    XClassDelete((XClass*)cal);
}

/** @brief ISO 周号列存在性/不可点 + sizeHint 随字体/网格/导航条变化
 *         （gap 105/107）。 */
XQ_TEST(XCalendarWidget, weekColumnAndSizeHint)
{
    XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
    XDate sel;
    XSize withWeek;
    XSize noWeek;
    XSize bigger;
    XSize withGrid;
    XSize noNav;
    XQ_REQUIRE(cal != NULL);
    XCalendarWidget_setCurrentPage(cal, 2024, 1);

    /* 默认 ISO 周号列：第一行最左像素点击无效果（该列不可选）。 */
    xq_cal_selection = 0;
    xq_cal_click(cal, 1, 52);
    XQ_EQ_I64(xq_cal_selection, 0);

    /* 关掉周号列后同一像素就是 1 号（2024-01-01 是周一、首格即 1 号）。 */
    XCalendarWidget_setVerticalHeaderFormat(cal,
        XCalendarVerticalHeaderFormat_NoVerticalHeader);
    xq_cal_click(cal, 1, 52);
    sel = XCalendarWidget_selectedDate(cal);
    XQ_EQ_I64(XDate_year(&sel), 2024);
    XQ_EQ_I64(XDate_month(&sel), 1);
    XQ_EQ_I64(XDate_day(&sel), 1);
    noWeek = XWidget_sizeHint_base((XWidget*)cal);
    withWeek = noWeek;
    XCalendarWidget_setVerticalHeaderFormat(cal,
        XCalendarVerticalHeaderFormat_ISOWeekNumbers);
    withWeek = XWidget_sizeHint_base((XWidget*)cal);
    /* 周号列计入宽度（Qt minimumSizeHint 的 cols=8 分支）。 */
    XQ_CHECK(withWeek.width > noWeek.width);

    /* 网格显示 ⇒ 宽高各 +1（Qt qcalendarwidget.cpp:2225-2228）。 */
    withGrid = withWeek;
    XCalendarWidget_setGridVisible(cal, true);
    withGrid = XWidget_sizeHint_base((XWidget*)cal);
    XQ_EQ_I64(withGrid.width, withWeek.width + 1);
    XQ_EQ_I64(withGrid.height, withWeek.height + 1);
    XCalendarWidget_setGridVisible(cal, false);

    /* 导航条隐藏 ⇒ 高度少一条导航条。 */
    noNav = withGrid;
    XCalendarWidget_setNavigationBarVisible(cal, false);
    noNav = XWidget_sizeHint_base((XWidget*)cal);
    XQ_CHECK(noNav.height < withGrid.height);
    XCalendarWidget_setNavigationBarVisible(cal, true);

    /* 字体变大 ⇒ 提示尺寸变大（由字体度量推导，非固定 280x200）。 */
    {
        XSize baseHint = XWidget_sizeHint_base((XWidget*)cal);
        XFont* font = XFont_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 22,
                                      -1, false);
        XQ_REQUIRE(font != NULL);
        XWidget_setFont((XWidget*)cal, font);
        bigger = XWidget_sizeHint_base((XWidget*)cal);
        XQ_CHECK(bigger.height > baseHint.height);
        XClassDelete((XClass*)font);
    }

    XClassDelete((XClass*)cal);
}

/** @brief 日期文本导航器（对标 QCalendarTextNavigator）：数字键入开层，
 *         停手 dateEditAcceptDelay 提交；Enter/焦点离开立即提交；运行期
 *         改延迟只存值、在途定时器不重启（2026-12-11 第五波 WIDGET 订正）；
 *         禁能抑制在途提交（不停表/不收层，到期只收层不落日期，重新使能
 *         则到期照常提交）且不再开层。
 * @details 定时器由**真事件调度器**驱动（XCoreApplication_processEvents），
 *          与 XScrollBarHoverAlignTest 的 H 段同口径，不手工派发
 *          XTimerEvent。键入序列口径：ISO yyyy-MM-dd，年/月/日字段按 Qt
 *          验证器公式（年右移、月/日首键覆盖），提交时逐字段钳位。
 *          Qt 侧语义与差异见 Src/XGui/Widget/XCalendarWidget.c 导航器段。 */
XQ_TEST(XCalendarWidget, dateEditNavigatorCommit)
{
    XCalendarWidget* cal;
    XConnection* cSel;
    XConnection* cAct;
    int64_t t0;

    /* ① delay=200：键入后 199ms 未提交、210ms 已提交（真定时器）。 */
    cal = XCalendarWidget_create(NULL, 0);
    XQ_REQUIRE(cal != NULL);
    {
        XDate d = XDate_create_date(2024, 1, 15);
        XCalendarWidget_setSelectedDate(cal, &d);
    }
    cSel = XObject_connect((XObject*)cal,
        (size_t)XCalendarWidget_currentPageChanged_signal(cal, 0, 0),
        (XObject*)cal, xq_cal_onPage, XConnectionType_Direct);
    XQ_CHECK_PTR(cSel);
    xq_cal_page = 0;
    XCalendarWidget_setDateEditAcceptDelay(cal, 200);
    XQ_EQ_I64(XCalendarWidget_dateEditAcceptDelay(cal), 200);
    t0 = XDateTime_currentMSecsSinceEpoch();
    xq_cal_digits(cal, "20250308");
    /* 负向对照：会话在途时开层/定时器都必须可观测为 true（防观察点恒
     * 为 false 的假通过）。 */
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(XCalendarWidget_isDateEditTimerActive(cal));
    /* 自旋到 195ms 后**停止泵事件**、纯忙等到 199ms 再查：定时器事件只在
     * processEvents 里交付，故 199ms 的「未提交」判定不受事件泵节拍/宿主
     * 负载抖动影响（到点前绝不泵事件）。 */
    xq_cal_spinUntil(t0, 195);
    while (XDateTime_currentMSecsSinceEpoch() - t0 < 199) {
        /* 忙等：不泵事件，在途确认定时器不会提前交付。 */
    }
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2024 && XDate_month(&s) == 1 &&
                     XDate_day(&s) == 15,
                     "delay=200 下键入后 199ms 不应提交（实得 %d-%d-%d）",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
        XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
        XQ_CHECK(XCalendarWidget_isDateEditTimerActive(cal));
    }
    xq_cal_spinUntil(t0, 210);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2025 && XDate_month(&s) == 3 &&
                     XDate_day(&s) == 8,
                     "delay=200 到期应提交键入的 2025-03-08（实得 %d-%d-%d）",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    /* 到期提交后：会话已收起、定时器必须**真注销**（查调度器注册表，
     * 不信缓存 id——kill 漏了但缓存已置 INVALID 也能被抓）。提交跨月
     * 还要发一次 currentPageChanged（Qt showMonth 口径）。 */
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK_MSG(!XCalendarWidget_isDateEditTimerActive(cal),
                 "到期提交后确认定时器必须已从调度器注销");
    XQ_EQ_I64(xq_cal_page, 1);
    /* 到期提交后会话已收起：再等也不会二次提交（定时器已真注销）。 */
    {
        XDate d = XDate_create_date(2024, 1, 15);
        xq_cal_page = 0;
        XCalendarWidget_setSelectedDate(cal, &d);
        XQ_EQ_I64(xq_cal_page, 1); /* 回翻月：setSelectedDate 的页信号 */
        xq_cal_spin(250);
        {
            XDate s = XCalendarWidget_selectedDate(cal);
            XQ_CHECK(XDate_year(&s) == 2024 && XDate_month(&s) == 1 &&
                     XDate_day(&s) == 15);
        }
        XQ_CHECK(!XCalendarWidget_isDateEditTimerActive(cal));
    }
    XClassDelete((XClass*)cal);

    /* ② Enter 立即提交并发 activated；定时器被取消（不再二次提交）。 */
    cal = XCalendarWidget_create(NULL, 0);
    XQ_REQUIRE(cal != NULL);
    {
        XDate d = XDate_create_date(2024, 6, 10);
        XCalendarWidget_setSelectedDate(cal, &d);
    }
    XCalendarWidget_setDateEditAcceptDelay(cal, 5000); /* 保证窗口内不会到期 */
    cSel = XObject_connect((XObject*)cal,
        (size_t)XCalendarWidget_selectionChanged_signal(cal),
        (XObject*)cal, xq_cal_onSelection, XConnectionType_Direct);
    cAct = XObject_connect((XObject*)cal,
        (size_t)XCalendarWidget_activated_signal(cal, NULL),
        (XObject*)cal, xq_cal_onActivated, XConnectionType_Direct);
    XQ_CHECK_PTR(cSel);
    XQ_CHECK_PTR(cAct);
    xq_cal_selection = 0;
    xq_cal_activated = 0;
    xq_cal_digits(cal, "20250309");
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(XCalendarWidget_isDateEditTimerActive(cal));
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2024 && XDate_month(&s) == 6,
                     "Enter 之前不应提交（实得 %d-%d-%d）",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    xq_cal_key(cal, XKey_Return);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2025 && XDate_month(&s) == 3 &&
                     XDate_day(&s) == 9,
                     "Enter 应立即提交 2025-03-09（实得 %d-%d-%d）",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    XQ_EQ_I64(xq_cal_selection, 1);
    XQ_EQ_I64(xq_cal_activated, 1);
    /* 锁「Enter 提交时 kill 了定时器」：查调度器真注册表，而不是 spin
     * 300ms 猜（5000ms 延迟下旧断言的窗口根本盖不住一个漏掉的重复定时器）。 */
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK_MSG(!XCalendarWidget_isDateEditTimerActive(cal),
                 "Enter 提交后确认定时器必须已从调度器注销");
    xq_cal_spin(300);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK(XDate_year(&s) == 2025 && XDate_month(&s) == 3 &&
                 XDate_day(&s) == 9);
    }
    XQ_EQ_I64(xq_cal_selection, 1);
    XQ_EQ_I64(xq_cal_activated, 1);
    XQ_CHECK(!XCalendarWidget_isDateEditTimerActive(cal));
    XClassDelete((XClass*)cal);

    /* ③ [2026-12-11 第五波 WIDGET 订正] 运行期改 delay 只存值，在途
     * 定时器仍按旧延迟到期（Qt qcalendarwidget.cpp:777-780）。旧用例
     * 锁的是「重启在途定时器」的错误行为，现按 Qt 口径改写：5000ms
     * 会话在途改成 200ms 后，340ms 时仍不提交；新值只影响下一次会话。 */
    cal = XCalendarWidget_create(NULL, 0);
    XQ_REQUIRE(cal != NULL);
    {
        XDate d = XDate_create_date(2024, 1, 15);
        XCalendarWidget_setSelectedDate(cal, &d);
    }
    XCalendarWidget_setDateEditAcceptDelay(cal, 5000);
    xq_cal_digits(cal, "2026"); /* 年=2026，月/日沿用选中 1/15 */
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(XCalendarWidget_isDateEditTimerActive(cal));
    t0 = XDateTime_currentMSecsSinceEpoch();
    xq_cal_spinUntil(t0, 100);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2024,
                     "5000ms 延迟未到期不应提交");
    }
    /* 改 200ms：只写值，在途定时器仍按 5000ms 截止。 */
    XCalendarWidget_setDateEditAcceptDelay(cal, 200);
    XQ_EQ_I64(XCalendarWidget_dateEditAcceptDelay(cal), 200);
    xq_cal_spinUntil(t0, 260);
    XCalendarWidget_setDateEditAcceptDelay(cal, 200); /* 同值亦不改在途截止 */
    xq_cal_spinUntil(t0, 340);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2024,
                     "在途改延迟不重启定时器：340ms 仍应停在旧选中日期");
    }
    XQ_CHECK(XCalendarWidget_isDateEditTimerActive(cal));
    /* Esc 收掉在途会话（不提交），改用新的 200ms 延迟开下一拍。 */
    xq_cal_key(cal, XKey_Escape);
    XQ_CHECK(!XCalendarWidget_isDateEditTimerActive(cal));
    t0 = XDateTime_currentMSecsSinceEpoch();
    xq_cal_digits(cal, "2026");
    xq_cal_spinUntil(t0, 260);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2026 && XDate_month(&s) == 1 &&
                     XDate_day(&s) == 15,
                     "新会话按新延迟 200ms 提交 2026-01-15（实得 %d-%d-%d）",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(!XCalendarWidget_isDateEditTimerActive(cal));
    XClassDelete((XClass*)cal);

    /* ④ dateEditEnabled=false：禁能时不接受新会话；**在途会话不被打断**
     *    （Qt setNavigatorEnabled(false) 只断开 dateChanged/editingFinished
     *    并移除事件过滤器，不停 m_acceptTimer、不 removeDateLabel）——
     *    文本层与确认定时器留到原到期点：到期不提交、自然收层
     *    （qcalendarwidget.cpp:1713-1733 / 652-693 / 765-771）。 */
    cal = XCalendarWidget_create(NULL, 0);
    XQ_REQUIRE(cal != NULL);
    {
        XDate d = XDate_create_date(2024, 1, 15);
        XCalendarWidget_setSelectedDate(cal, &d);
    }
    XCalendarWidget_setDateEditAcceptDelay(cal, 200);
    XCalendarWidget_setDateEditEnabled(cal, false);
    XQ_CHECK(!XCalendarWidget_isDateEditEnabled(cal));
    xq_cal_digits(cal, "20250308");
    /* 禁能状态下键入既不开层也不布防定时器。 */
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(!XCalendarWidget_isDateEditTimerActive(cal));
    xq_cal_spin(300);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2024 && XDate_month(&s) == 1 &&
                     XDate_day(&s) == 15,
                     "禁能后键入不得提交（实得 %d-%d-%d）",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    /* 会话在途时禁能：不立即收层、不停表——文本层与定时器留到原到期点，
     * 到期只收层不提交（旧行为「立即停表收层」在此必红）。 */
    XCalendarWidget_setDateEditEnabled(cal, true);
    XQ_CHECK(XCalendarWidget_isDateEditEnabled(cal));
    XCalendarWidget_setDateEditAcceptDelay(cal, 300);
    xq_cal_digits(cal, "2026");
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(XCalendarWidget_isDateEditTimerActive(cal));
    xq_cal_spin(50);
    XCalendarWidget_setDateEditEnabled(cal, false);
    XQ_CHECK_MSG(XCalendarWidget_isDateEditActive(cal),
                 "禁能不得立即收起在途文本层（Qt 留到确认定时器到期）");
    XQ_CHECK_MSG(XCalendarWidget_isDateEditTimerActive(cal),
                 "禁能不得停掉在途确认定时器（Qt 到期才 removeDateLabel）");
    xq_cal_spin(400); /* 越过原约 300ms 到期点 */
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2024 && XDate_month(&s) == 1 &&
                     XDate_day(&s) == 15,
                     "禁能抑制的在途会话到期不得提交（实得 %d-%d-%d）",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK_MSG(!XCalendarWidget_isDateEditTimerActive(cal),
                 "禁能抑制的会话到期自然收层后确认定时器必须已从调度器注销");
    /* 到期点前重新使能（Qt setNavigatorEnabled(true) 重连 dateChanged）
     * ⇒ 原定时器到期照常提交。 */
    XCalendarWidget_setDateEditEnabled(cal, true);
    XCalendarWidget_setDateEditAcceptDelay(cal, 300);
    xq_cal_digits(cal, "2026");
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    xq_cal_spin(50);
    XCalendarWidget_setDateEditEnabled(cal, false);
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    /* 禁能期键入不得被导航器吞掉/续命（Qt 已移除事件过滤器）：此时缓冲的
     * 活动段是月（"2026" 后自动前进），若仍喂入 '9' 会把月改成 9，到期
     * 提交就不是 2026-01-15。 */
    xq_cal_digits(cal, "9");
    xq_cal_spin(50);
    XCalendarWidget_setDateEditEnabled(cal, true);
    XQ_CHECK(XCalendarWidget_isDateEditEnabled(cal));
    xq_cal_spin(400); /* 越过原约 300ms 到期点 */
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2026 && XDate_month(&s) == 1 &&
                     XDate_day(&s) == 15,
                     "重新使能后到期应提交 2026-01-15（实得 %d-%d-%d）",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(!XCalendarWidget_isDateEditTimerActive(cal));
    /* 复位选中日期，后续 NoSelection/Esc 断言按 2024-01-15 基线。 */
    {
        XDate d = XDate_create_date(2024, 1, 15);
        XCalendarWidget_setSelectedDate(cal, &d);
    }
    /* NoSelection 同样禁用导航器（Qt setNavigatorEnabled 使能式）。 */
    XCalendarWidget_setDateEditEnabled(cal, true);
    XCalendarWidget_setSelectionMode(cal,
                                     XCalendarSelectionMode_NoSelection);
    XCalendarWidget_setDateEditAcceptDelay(cal, 200);
    xq_cal_digits(cal, "2026");
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(!XCalendarWidget_isDateEditTimerActive(cal));
    xq_cal_spin(300);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2024,
                     "NoSelection 下键入不得开层提交（实得 %d-%d-%d）",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    XCalendarWidget_setSelectionMode(cal,
                                     XCalendarSelectionMode_SingleSelection);

    /* CALENDAR2：setSelectionMode(NoSelection) 在途会话只抑制提交、不立即
     * 收层停表（对齐 Qt setNavigatorEnabled(false)，复用 F2 m_suppressCommit）。
     * 旧行为「切 NoSelection 即 xcal_navCancel」在前两条断言必红。 */
    XCalendarWidget_setDateEditAcceptDelay(cal, 300);
    xq_cal_digits(cal, "2026"); /* 年=2026，月/日沿用选中 1/15；段前进到月 */
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(XCalendarWidget_isDateEditTimerActive(cal));
    xq_cal_spin(50);
    XCalendarWidget_setSelectionMode(cal, XCalendarSelectionMode_NoSelection);
    XQ_CHECK_MSG(XCalendarWidget_isDateEditActive(cal),
                 "切 NoSelection 不得立即收起在途文本层（Qt 留到定时器到期）");
    XQ_CHECK_MSG(XCalendarWidget_isDateEditTimerActive(cal),
                 "切 NoSelection 不得停掉在途确认定时器（Qt 到期才 removeDateLabel）");
    /* 抑制期键入不归导航器（Qt 已移除事件过滤器）：此时活动段是月，若仍
     * 喂 '9' 会改缓冲，重新使能后到期提交就不是 2026-01-15。 */
    xq_cal_digits(cal, "9");
    xq_cal_spin(400); /* 越过原约 300ms 到期点 */
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2024 && XDate_month(&s) == 1 &&
                     XDate_day(&s) == 15,
                     "NoSelection 抑制的在途会话到期不得提交（实得 %d-%d-%d）",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK_MSG(!XCalendarWidget_isDateEditTimerActive(cal),
                 "NoSelection 抑制会话到期收层后定时器必须已注销");
    /* 到期点前切回 SingleSelection（Qt setNavigatorEnabled(true) 重连）：
     * 原定时器到期照常提交，且抑制期键入未改缓冲（月仍为 1）。
     * 注意：上一子段的 NoSelection 抑制会话到期后并未改回模式，此处必须先
     * 显式切回 SingleSelection（等价于 setNavigatorEnabled(true) 重连），
     * 否则键入不归导航器、根本不会开层，后续断言全失去前提。 */
    XCalendarWidget_setSelectionMode(cal, XCalendarSelectionMode_SingleSelection);
    XCalendarWidget_setDateEditAcceptDelay(cal, 300);
    xq_cal_digits(cal, "2026");
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(XCalendarWidget_isDateEditTimerActive(cal));
    xq_cal_spin(50);
    XCalendarWidget_setSelectionMode(cal, XCalendarSelectionMode_NoSelection);
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    xq_cal_digits(cal, "9"); /* 抑制期不得续命/改缓冲 */
    xq_cal_spin(50);
    XCalendarWidget_setSelectionMode(cal, XCalendarSelectionMode_SingleSelection);
    xq_cal_spin(400); /* 越过原约 300ms 到期点 */
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2026 && XDate_month(&s) == 1 &&
                     XDate_day(&s) == 15,
                     "切回 SingleSelection 后到期应提交 2026-01-15（实得 %d-%d-%d）",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(!XCalendarWidget_isDateEditTimerActive(cal));
    /* 复位选中日期供后续 Esc 断言用 2024-01-15 基线。 */
    {
        XDate d = XDate_create_date(2024, 1, 15);
        XCalendarWidget_setSelectedDate(cal, &d);
    }

    /* Esc 取消：不提交，且定时器必须真注销。 */
    xq_cal_digits(cal, "2026");
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(XCalendarWidget_isDateEditTimerActive(cal));
    xq_cal_spin(50);
    xq_cal_key(cal, XKey_Escape);
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(!XCalendarWidget_isDateEditTimerActive(cal));
    xq_cal_spin(300);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2024,
                     "Esc 取消后不得提交（实得 %d-%d-%d）",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    XClassDelete((XClass*)cal);

    /* ⑤ 焦点离开立即提交（任务契约；不额外发 activated）。 */
    cal = XCalendarWidget_create(NULL, 0);
    XQ_REQUIRE(cal != NULL);
    {
        XDate d = XDate_create_date(2024, 1, 15);
        XCalendarWidget_setSelectedDate(cal, &d);
    }
    XCalendarWidget_setDateEditAcceptDelay(cal, 5000);
    cAct = XObject_connect((XObject*)cal,
        (size_t)XCalendarWidget_activated_signal(cal, NULL),
        (XObject*)cal, xq_cal_onActivated, XConnectionType_Direct);
    XQ_CHECK_PTR(cAct);
    xq_cal_activated = 0;
    xq_cal_digits(cal, "2026");
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(XCalendarWidget_isDateEditTimerActive(cal));
    xq_cal_spin(30);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK(XDate_year(&s) == 2024);
    }
    xq_cal_focusOut(cal);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2026 && XDate_month(&s) == 1 &&
                     XDate_day(&s) == 15,
                     "失焦应立即提交 2026-01-15（实得 %d-%d-%d）",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    /* 失焦提交同样必须真注销定时器（5000ms 延迟下只 spin 300ms 的旧断言
     * 盖不住漏掉的重复定时器）。 */
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK_MSG(!XCalendarWidget_isDateEditTimerActive(cal),
                 "失焦提交后确认定时器必须已从调度器注销");
    XQ_EQ_I64(xq_cal_activated, 0);
    xq_cal_spin(300);
    XQ_EQ_I64(xq_cal_activated, 0);
    XQ_CHECK(!XCalendarWidget_isDateEditTimerActive(cal));
    /* 文本层绘制冒烟：会话期整控件重绘要走 xcal_navPaint（居中框 + 活动段
     * 下划线），不得崩、不得返回空图。 */
    xq_cal_digits(cal, "2027");
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    {
        XImage* shot = XWidget_grab((XWidget*)cal);
        XQ_CHECK_PTR(shot);
        if (shot) XClassDelete((XClass*)shot);
    }
    xq_cal_key(cal, XKey_Escape); /* 收会话，避免析构期残留 */
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(!XCalendarWidget_isDateEditTimerActive(cal));
    XClassDelete((XClass*)cal);

    /* ⑥ Backspace/方向键口径（Qt QCalendarDateValidator：
     *   上一键把段填满并自动前进后，Backspace 先回上一段再删其末位；
     *   Left/Right 换段、Up/Down 段内增减）。 */
    cal = XCalendarWidget_create(NULL, 0);
    XQ_REQUIRE(cal != NULL);
    XCalendarWidget_setDateEditAcceptDelay(cal, 5000);
    {
        XDate d = XDate_create_date(2024, 1, 15);
        XCalendarWidget_setSelectedDate(cal, &d);
    }
    xq_cal_digits(cal, "2025"); /* 年=2025，已自动前进到月段 */
    xq_cal_key(cal, XKey_Backspace);
    xq_cal_key(cal, XKey_Return);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 202 && XDate_month(&s) == 1 &&
                     XDate_day(&s) == 15,
                     "Backspace 应回年段删末位（2025→202），实得 %d-%d-%d",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    /* Right 到日段、Up 日 +1。 */
    {
        XDate d = XDate_create_date(2024, 1, 15);
        XCalendarWidget_setSelectedDate(cal, &d);
    }
    xq_cal_digits(cal, "2025");   /* 年=2025，前进到月段 */
    xq_cal_key(cal, XKey_Right);  /* 月段 → 日段 */
    xq_cal_key(cal, XKey_Up);     /* 日 15 → 16 */
    xq_cal_key(cal, XKey_Return);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2025 && XDate_month(&s) == 1 &&
                     XDate_day(&s) == 16,
                     "Right/Up 应到日段并 +1（2025-01-16），实得 %d-%d-%d",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    /* 月段 Up +1。 */
    {
        XDate d = XDate_create_date(2024, 1, 15);
        XCalendarWidget_setSelectedDate(cal, &d);
    }
    xq_cal_digits(cal, "2025");   /* 前进到月段 */
    xq_cal_key(cal, XKey_Up);     /* 月 1 → 2 */
    xq_cal_key(cal, XKey_Return);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2025 && XDate_month(&s) == 2 &&
                     XDate_day(&s) == 15,
                     "月段 Up 应 +1（2025-02-15），实得 %d-%d-%d",
                     XDate_year(&s), XDate_month(&s), XDate_day(&s));
    }
    XClassDelete((XClass*)cal);

    /* ⑦ 开层只认数字键（本库差异 ⑦）：字母既不开层也不布防定时器，日历
     *    原有的 Return→activated 语义原样保留（证明没有覆盖层抢键）。 */
    cal = XCalendarWidget_create(NULL, 0);
    XQ_REQUIRE(cal != NULL);
    {
        XDate d = XDate_create_date(2024, 1, 15);
        XCalendarWidget_setSelectedDate(cal, &d);
    }
    XCalendarWidget_setDateEditAcceptDelay(cal, 5000);
    cAct = XObject_connect((XObject*)cal,
        (size_t)XCalendarWidget_activated_signal(cal, NULL),
        (XObject*)cal, xq_cal_onActivated, XConnectionType_Direct);
    XQ_CHECK_PTR(cAct);
    xq_cal_activated = 0;
    xq_cal_key(cal, XKey_A);
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(!XCalendarWidget_isDateEditTimerActive(cal));
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK(XDate_year(&s) == 2024 && XDate_month(&s) == 1 &&
                 XDate_day(&s) == 15);
    }
    xq_cal_key(cal, XKey_Return);
    XQ_EQ_I64(xq_cal_activated, 1);
    XClassDelete((XClass*)cal);
}

/* ==================== 局部刷新（updateCell / PAINT 矩形消费，2026-11-22） ====================
 * 背景：paintEvent 此前 0 处 XPaintEvent_rect —— 每次标脏都整板重绘 42 格
 * + 导航条 + 表头（AGENTS.md 重绘铁律第 6 条）。本段锁两件事：
 *   ① updateCell / 同页选中变化只标**该格矩形**（m_dirty 观测）；
 *   ② 部分 PAINT 与整幅 grab 逐像素一致（脏区外不落墨）——部分重绘的
 *      像素结果必须与全画完全相同（qt-align 日历像素/尺寸断言的守护）。
 * 参考 XTreeWidgetAlignTest.c:1561-1674 的 xtw_test* 辅助与
 * partialPaintConsumesPaintRect 写法（同一框架口径）。
 */

/** @brief 与控件绘制/updateCell 同源的格矩形（测试内独立复算）。
 * @details 公式锁定为**外部约定**：导航条 22 + 表头 18 + 行高 24；
 *          列宽 = (控件宽 - 周号列宽) / 7。周号列宽由字体实测（"53"
 *          宽 + 10，不低于 18）⇒ 本函数只用于 gridLeft=0
 *          （NoVerticalHeader）的闭式断言。
 */
#define XQ_CAL_NAV_H 22
#define XQ_CAL_HEADER_H 18
#define XQ_CAL_ROW_H 24

static XRect xq_cal_cellRect(int widgetWidth, int row, int col)
{
    int colW = widgetWidth / 7;
    XRect r;
    XRect_init(&r, col * colW, XQ_CAL_NAV_H + XQ_CAL_HEADER_H +
               row * XQ_CAL_ROW_H, colW, XQ_CAL_ROW_H);
    return r;
}

/** @brief 把控件的一帧画到调用方画布（dirty=NULL 表示整控件）。
 * @details 与 xq_align 同目录 XTreeWidgetAlignTest 的 xtw_testPaintInto
 *          同式：离屏重定向（绘制目标=m_offscreenTarget、偏移归零）后直接
 *          派发 PAINT 事件——生产 flush 路径的 PAINT 事件携带的矩形正是
 *          「入队脏区快照 ∪ 当前脏区」的包围盒，与本辅助口径一致。
 */
static void xq_cal_paintInto(XCalendarWidget* cal, XImage* image,
                             const XRect* dirty)
{
    XWidget* w = (XWidget*)cal;
    XImage* savedTarget;
    XPoint savedOrigin;
    XRect full;
    XRegion region;
    XPaintEvent pe;
    if (!cal || !image) return;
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
static XImage* xq_cal_canvas(int w, int h, uint32_t fill)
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
static int xq_cal_diffInRect(const XImage* a, const XImage* b,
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

/** @brief 两画布同尺寸时，rect 外逐像素差异数（改前/改后对照）。 */
static int xq_cal_diffOutside(const XImage* a, const XImage* b,
                              const XRect* rect)
{
    int x;
    int y;
    int diff = 0;
    if (!a || !b || !rect) return -1;
    if (XImage_width(a) != XImage_width(b) ||
        XImage_height(a) != XImage_height(b))
        return -1;
    for (y = 0; y < XImage_height(a); ++y) {
        for (x = 0; x < XImage_width(a); ++x) {
            if (rect->x <= x && x < rect->x + rect->width &&
                rect->y <= y && y < rect->y + rect->height)
                continue;
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++diff;
        }
    }
    return diff;
}

/** @brief rect 外与底色 fill 不同的像素数（脏区外不落墨的判据）。 */
static int xq_cal_pixelsOutside(const XImage* img, const XRect* rect,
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

/** @brief 判「m_dirty 恰好是这一张矩形」（含 count==1 与四边精确相等）。 */
static bool xq_cal_dirtyIsRect(const XWidget* w, const XRect* expect)
{
    XRect got;
    if (!w || !expect) return false;
    if (w->m_dirty.count != 1) return false;
    XRegion_boundingRect(&w->m_dirty, &got);
    return got.x == expect->x && got.y == expect->y &&
           got.width == expect->width && got.height == expect->height;
}

/** @brief 造一个「固定几何 + 可观测脏区」的日历：280×220、关周号列
 *         （gridLeft=0、列宽 40，格矩形可闭式复算）、显示 2024-01。
 * @note  update() 的生效可见性闸（对标 Qt QWidgetPrivate::update 的
 *        isVisible 判据）要求控件真实显示才能观测 m_dirty。
 */
static XCalendarWidget* xq_cal_buildShown(void)
{
    XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
    XDate d;
    if (!cal) return NULL;
    XCalendarWidget_setVerticalHeaderFormat(cal,
        XCalendarVerticalHeaderFormat_NoVerticalHeader);
    XCalendarWidget_setCurrentPage(cal, 2024, 1);
    d = XDate_create_date(2024, 1, 5); /* row0 col4：与 2024-01-11 不同格 */
    XCalendarWidget_setSelectedDate(cal, &d);
    XWidget_show((XWidget*)cal);
    XWidget_resize((XWidget*)cal, 280, 220);
    return cal;
}

/** @brief updateCell 语义（对标 Qt 6.8 qcalendarwidget.cpp:2985-3006）：
 *         网格内日期/邻月占格日期只标该格；网格外/无效日期零操作；
 *         隐藏控件零操作（继承 XWidget_updateRect 的生效可见性闸）。 */
XQ_TEST(XCalendarWidget, updateCellMarksOnlyThatGridCell)
{
    XCalendarWidget* cal;
    XWidget* w;
    XDate d;
    XRect expect;

    cal = xq_cal_buildShown();
    XQ_REQUIRE(cal != NULL);
    w = (XWidget*)cal;
    /* 生效可见性闸要求控件真实显示（见 xq_cal_buildShown 注）；失败时
     * 先释放再落断言，避免泄漏门为环境问题再记一笔。 */
    if (!XWidget_isVisible(w)) {
        XQ_CHECK_MSG(false, "日历未能显示（测试宿主平台异常），无法观测 m_dirty");
        XClassDelete((XClass*)cal);
        return;
    }
    XQ_EQ_I64(XWidget_width(w), 280);
    XQ_EQ_I64(XWidget_height(w), 220);

    /* ① 网格内日期 2024-01-11 = 网格第 11 格（row1 col3；2024-01-01 是
     * 周一 ⇒ 1 号占 row0 col0）⇒ 只标该格矩形。 */
    XRegion_clear(&w->m_dirty);
    d = XDate_create_date(2024, 1, 11);
    XCalendarWidget_updateCell(cal, &d);
    expect = xq_cal_cellRect(280, 1, 3);
    XQ_CHECK_MSG(xq_cal_dirtyIsRect(w, &expect),
                 "updateCell(2024-01-11) 应只标格 (row1,col3) "
                 "= (%d,%d,%dx%d)（脏区 count=%d）",
                 expect.x, expect.y, expect.width, expect.height,
                 (int)w->m_dirty.count);
    /* 相邻格像素不在区域内（不是「整行/整列」标脏）。 */
    XQ_CHECK(!XRegion_contains(&w->m_dirty, expect.x, expect.y + expect.height));
    XQ_CHECK(!XRegion_contains(&w->m_dirty, expect.x + expect.width, expect.y));

    /* ② 邻月日期只要占着格子就更新（Qt cellForDate 按**网格隶属**判定，
     * 不是「当前月」）：2024-02-01 = 2024-01 网格第 32 格（row4 col3）。 */
    XRegion_clear(&w->m_dirty);
    d = XDate_create_date(2024, 2, 1);
    XCalendarWidget_updateCell(cal, &d);
    expect = xq_cal_cellRect(280, 4, 3);
    XQ_CHECK_MSG(xq_cal_dirtyIsRect(w, &expect),
                 "updateCell(2024-02-01) 应只标邻月占格 (row4,col3)");

    /* ③ 网格外日期（1 月网格只覆盖 2024-01-01..2024-02-11）⇒ 零操作。 */
    XRegion_clear(&w->m_dirty);
    d = XDate_create_date(2024, 2, 15);
    XCalendarWidget_updateCell(cal, &d);
    XQ_CHECK_MSG(XRegion_isEmpty(&w->m_dirty),
                 "网格外日期（2024-02-15）必须零操作");
    d = XDate_create_date(2023, 12, 25); /* 网格首格 2024-01-01 之前 */
    XCalendarWidget_updateCell(cal, &d);
    XQ_CHECK_MSG(XRegion_isEmpty(&w->m_dirty),
                 "网格前日期（2023-12-25）必须零操作");
    /* ④ 无效日期 / NULL 日期 / NULL 控件 ⇒ 零操作。 */
    d = XDate_create(); /* m_jd==-1：无效 */
    XCalendarWidget_updateCell(cal, &d);
    XCalendarWidget_updateCell(cal, NULL);
    XCalendarWidget_updateCell(NULL, &d);
    XQ_CHECK(XRegion_isEmpty(&w->m_dirty));

    /* ⑤ 隐藏控件零操作（XWidget_updateRect 的生效可见性闸，与 Qt
     * updateCell 的 `if (!isVisible()) return;` 同一判据）。 */
    XWidget_hide(w);
    XQ_CHECK(!XWidget_isVisible(w));
    XRegion_clear(&w->m_dirty);
    d = XDate_create_date(2024, 1, 11);
    XCalendarWidget_updateCell(cal, &d);
    XQ_CHECK_MSG(XRegion_isEmpty(&w->m_dirty),
                 "隐藏控件的 updateCell 必须零操作（isVisible 闸）");

    XClassDelete((XClass*)cal);
}

/** @brief 同页选中变化只标「旧格 + 新格」，跨月仍整板（局部刷新收窄锁）。 */
XQ_TEST(XCalendarWidget, selectionChangeMarksOldAndNewCell)
{
    XCalendarWidget* cal;
    XWidget* w;
    XDate d;
    XRect oldCell;
    XRect newCell;
    XRect bbox;

    cal = xq_cal_buildShown();
    XQ_REQUIRE(cal != NULL);
    w = (XWidget*)cal;
    if (!XWidget_isVisible(w)) {
        XQ_CHECK_MSG(false, "日历未能显示（测试宿主平台异常），无法观测 m_dirty");
        XClassDelete((XClass*)cal);
        return;
    }
    XQ_EQ_I64(XWidget_width(w), 280);

    /* ① 同页改选（2024-01-05 row0col4 → 2024-01-11 row1col3）：
     * 恰好两格（旧格去高亮 + 新格加高亮），不多标整板。 */
    XRegion_clear(&w->m_dirty);
    d = XDate_create_date(2024, 1, 11);
    XCalendarWidget_setSelectedDate(cal, &d);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 1); /* 未翻页 */
    oldCell = xq_cal_cellRect(280, 0, 4);
    newCell = xq_cal_cellRect(280, 1, 3);
    XQ_CHECK_MSG(w->m_dirty.count == 2,
                 "同页选中变化应恰好标两格（实得 %d 个矩形）",
                 (int)w->m_dirty.count);
    XQ_CHECK(XRegion_contains(&w->m_dirty, oldCell.x + oldCell.width / 2,
                              oldCell.y + oldCell.height / 2));
    XQ_CHECK(XRegion_contains(&w->m_dirty, newCell.x + newCell.width / 2,
                              newCell.y + newCell.height / 2));
    /* 包围盒 = 两格并集（120,40 80×48）：越界即说明多标了别处。 */
    XRegion_boundingRect(&w->m_dirty, &bbox);
    XQ_EQ_I64(bbox.x, 120);
    XQ_EQ_I64(bbox.y, 40);
    XQ_EQ_I64(bbox.width, 80);
    XQ_EQ_I64(bbox.height, 48);
    /* 第三格（如 row2 col0 中心）不在脏区：不是整板/整行收口。 */
    XQ_CHECK(!XRegion_contains(&w->m_dirty, 20,
                               XQ_CAL_NAV_H + XQ_CAL_HEADER_H + 2 * XQ_CAL_ROW_H + 12));

    /* ② 跨月改选（2024-02-10）⇒ 标题与整张网格都变，仍整板标脏。 */
    XRegion_clear(&w->m_dirty);
    d = XDate_create_date(2024, 2, 10);
    XCalendarWidget_setSelectedDate(cal, &d);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 2);
    XRegion_boundingRect(&w->m_dirty, &bbox);
    XQ_CHECK_MSG(bbox.x == 0 && bbox.y == 0 && bbox.width == 280 &&
                 bbox.height == 220,
                 "跨月选中变化必须整板标脏（实得 %d,%d %dx%d）",
                 bbox.x, bbox.y, bbox.width, bbox.height);

    XClassDelete((XClass*)cal);
}

/** @brief 部分 PAINT == 整幅绘制（脏区内逐像素、脏区外不落墨）。
 * @details 锁点：导航条带 / 星期表头带 / 单格 / 跨带小块 / 周号列带 /
 *          同页选中变化后的两格包围区 / 日期文本层（会话期覆盖层）。
 *          任何一处「元素跳过判据」写错（漏画或多画）都会在这里红。
 */
XQ_TEST(XCalendarWidget, partialPaintConsumesPaintRect)
{
    const uint32_t kSentinel = 0xFF123456u;
    const int w = 280;
    const int h = 220;
    XCalendarWidget* cal;
    XImage* full;
    XImage* part;
    XImage* fullAfter;
    XImage* partAfter;
    XRect dirty;
    XRect sub;
    XDate d;

    cal = XCalendarWidget_create(NULL, 0);
    XQ_REQUIRE(cal != NULL);
    XWidget_resize((XWidget*)cal, w, h);
    XCalendarWidget_setVerticalHeaderFormat(cal,
        XCalendarVerticalHeaderFormat_NoVerticalHeader);
    XCalendarWidget_setCurrentPage(cal, 2024, 1);
    d = XDate_create_date(2024, 1, 5); /* row0 col4：选中高亮在整幅里有墨 */
    XCalendarWidget_setSelectedDate(cal, &d);
    XQ_EQ_I64(XWidget_width((XWidget*)cal), w);
    XQ_EQ_I64(XWidget_height((XWidget*)cal), h);

    /* ① 基线：整幅绘制。 */
    full = xq_cal_canvas(w, h, kSentinel);
    XQ_REQUIRE(full != NULL);
    xq_cal_paintInto(cal, full, NULL);

    /* ② 单格（row1 col3）脏区：脏区内与整幅同像素，格外保持底色。 */
    dirty = xq_cal_cellRect(w, 1, 3);
    part = xq_cal_canvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xq_cal_paintInto(cal, part, &dirty);
    XQ_EQ_I64(xq_cal_diffInRect(full, part, &dirty), 0);
    XQ_EQ_I64(xq_cal_pixelsOutside(part, &dirty, kSentinel), 0);
    XClassDelete((XClass*)part);

    /* ③ 跨带小块（表头下缘 + 第 1 行上缘）：边界处不重不漏。 */
    XRect_init(&sub, 15, XQ_CAL_NAV_H + XQ_CAL_HEADER_H - 4, 70, 14);
    part = xq_cal_canvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xq_cal_paintInto(cal, part, &sub);
    XQ_EQ_I64(xq_cal_diffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xq_cal_pixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);

    /* ④ 导航条整条 / 星期表头整条：各自与整幅同像素、带外不落墨。 */
    XRect_init(&sub, 0, 0, w, XQ_CAL_NAV_H);
    part = xq_cal_canvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xq_cal_paintInto(cal, part, &sub);
    XQ_EQ_I64(xq_cal_diffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xq_cal_pixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);

    XRect_init(&sub, 0, XQ_CAL_NAV_H, w, XQ_CAL_HEADER_H);
    part = xq_cal_canvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xq_cal_paintInto(cal, part, &sub);
    XQ_EQ_I64(xq_cal_diffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xq_cal_pixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);
    XClassDelete((XClass*)full);

    /* ⑤ 周号列 + 网格线开启：周号列带（左 18px、整列高）与一条 1px
     * 横线所在带分别与整幅同像素；带外不落墨。 */
    XCalendarWidget_setVerticalHeaderFormat(cal,
        XCalendarVerticalHeaderFormat_ISOWeekNumbers);
    XCalendarWidget_setGridVisible(cal, true);
    full = xq_cal_canvas(w, h, kSentinel);
    XQ_REQUIRE(full != NULL);
    xq_cal_paintInto(cal, full, NULL);
    XRect_init(&sub, 0, XQ_CAL_NAV_H + XQ_CAL_HEADER_H, 18,
               XQ_CAL_ROW_H * 6);
    part = xq_cal_canvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xq_cal_paintInto(cal, part, &sub);
    XQ_EQ_I64(xq_cal_diffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xq_cal_pixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);
    /* 第 3 条行边界线（y = gridTop + 3*24）上下各 1px。 */
    XRect_init(&sub, 0,
               XQ_CAL_NAV_H + XQ_CAL_HEADER_H + 3 * XQ_CAL_ROW_H - 1, w, 3);
    part = xq_cal_canvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xq_cal_paintInto(cal, part, &sub);
    XQ_EQ_I64(xq_cal_diffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xq_cal_pixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);
    XClassDelete((XClass*)full);

    /* 恢复默认观感（关周号列/网格），继续做选中变化锁。 */
    XCalendarWidget_setGridVisible(cal, false);
    XCalendarWidget_setVerticalHeaderFormat(cal,
        XCalendarVerticalHeaderFormat_NoVerticalHeader);
    full = xq_cal_canvas(w, h, kSentinel);
    XQ_REQUIRE(full != NULL);
    xq_cal_paintInto(cal, full, NULL);

    /* ⑥ 同页改选（2024-01-05 → 2024-01-11）：只重绘「旧格 ∪ 新格」的
     * 包围区，结果 == 改后整幅绘制；两格之外与改前整幅逐像素相同
     * （局部刷新既没漏画需要重画的相交格，也没多画别的格）。 */
    {
        XRect unionRect;
        XRect oldCell = xq_cal_cellRect(w, 0, 4);
        XRect newCell = xq_cal_cellRect(w, 1, 3);
        d = XDate_create_date(2024, 1, 11);
        XCalendarWidget_setSelectedDate(cal, &d);
        unionRect.x = oldCell.x < newCell.x ? oldCell.x : newCell.x;
        unionRect.y = oldCell.y < newCell.y ? oldCell.y : newCell.y;
        {
            int r1 = oldCell.x + oldCell.width;
            int r2 = newCell.x + newCell.width;
            int b1 = oldCell.y + oldCell.height;
            int b2 = newCell.y + newCell.height;
            unionRect.width = (r1 > r2 ? r1 : r2) - unionRect.x;
            unionRect.height = (b1 > b2 ? b1 : b2) - unionRect.y;
        }
        fullAfter = xq_cal_canvas(w, h, kSentinel);
        XQ_REQUIRE(fullAfter != NULL);
        xq_cal_paintInto(cal, fullAfter, NULL);
        partAfter = xq_cal_canvas(w, h, kSentinel);
        XQ_REQUIRE(partAfter != NULL);
        xq_cal_paintInto(cal, partAfter, &unionRect);
        XQ_EQ_I64(xq_cal_diffInRect(fullAfter, partAfter, &unionRect), 0);
        XQ_EQ_I64(xq_cal_pixelsOutside(partAfter, &unionRect, kSentinel), 0);
        /* 改前/改后整幅只在「两格并集」内变化（高亮搬家，别处不动）。 */
        XQ_EQ_I64(xq_cal_diffOutside(full, fullAfter, &unionRect), 0);
        XClassDelete((XClass*)partAfter);
        XClassDelete((XClass*)fullAfter);
    }
    XClassDelete((XClass*)full);

    /* ⑦ 日期文本层（会话期覆盖层）：整幅与部分一致；脏区不含居中层时
     * 整段跳过（层外不落墨），穿过层时层内像素也一致。 */
    XCalendarWidget_setDateEditAcceptDelay(cal, 5000);
    xq_cal_digits(cal, "2025");
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    full = xq_cal_canvas(w, h, kSentinel);
    XQ_REQUIRE(full != NULL);
    xq_cal_paintInto(cal, full, NULL);
    XRect_init(&sub, 0, 0, w, 4); /* 顶部 4px：不含居中文本层 */
    part = xq_cal_canvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xq_cal_paintInto(cal, part, &sub);
    XQ_EQ_I64(xq_cal_diffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xq_cal_pixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);
    XRect_init(&sub, 0, h / 2 - 2, w, 4); /* 穿过居中文本层 */
    part = xq_cal_canvas(w, h, kSentinel);
    XQ_REQUIRE(part != NULL);
    xq_cal_paintInto(cal, part, &sub);
    XQ_EQ_I64(xq_cal_diffInRect(full, part, &sub), 0);
    XQ_EQ_I64(xq_cal_pixelsOutside(part, &sub, kSentinel), 0);
    XClassDelete((XClass*)part);
    XClassDelete((XClass*)full);
    xq_cal_key(cal, XKey_Escape); /* 收会话，避免析构期残留 */
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));

    XClassDelete((XClass*)cal);
}

/** @brief 月名本地化（对标 Qt 6.8 QCalendarWidget 的
 *         `QCalendarModel::monthName(locale, month)` →
 *         `QCalendar::standaloneMonthName(locale, month, m_shownYear,
 *         QLocale::LongFormat)`，qcalendarwidget.cpp:877-880；本机 Qt 6.8.0
 *         探针：zh_CN =「一月..十二月」、en_US/C =「January..December」）。
 * @details 锁点（与正文编号一一对应）：
 *          ① 月名数据源是内置公历月名表——缺省（产品中文）逐项等于中文表；
 *          ② 设置 date 后显示页月名 = 表第 N 项（三月）；
 *          ③ 月份下拉 12 条与月名表同源（不是旧「%d月」格式化拼接）；
 *          ④ 切月（选中 2024-11）后显示页月名更新为表项「十一月」；
 *          ⑤ 注入 en_US ⇒ 查询与**已建菜单条目**都切英文表（对齐 Qt
 *             LocaleChange 的 updateMonthMenuNames，qcalendarwidget.cpp:
 *             3101-3105）；设置 date/切月后英文表项同步；de_DE ⇒ 德文表
 *             （Januar…）、ja_JP ⇒ 日文表（1月…），均按本机 Qt 6.8.0
 *             探针 LongFormat 值；
 *          ⑥ 导航条确实显示该月名：以**年份命中段位置/宽度**反证标题
 *             合成串（点标题年份段进就地编辑，m_yearEdit 的位置/宽度 =
 *             标题内年份子串）——中文「yyyy年<月名>」年份段在左且含「年」，
 *             拉丁「<月名> yyyy」年份段在右且不含「年」；同区域切月/切
 *             区域时该几何随月名表项变化。qt-align 宿主无字体文件（字形
 *             栅格为空、文本像素为零），故用布局/命中的权威口径
 *             XPainter_textWidth/Qt 同款字体度量锁「画/量同源」的合成串，
 *             不用像素差（像素差在该宿主恒 0，是测试环境限制不是产品行为）；
 *          ⑦ 越界月（setCurrentPage 原样存储 13，对齐 Qt showMonth）回退
 *             数字月名（标题「yyyy年M月」几何同样反证）；
 *          ⑧ IslamicCivil 月名已落地（Qt root 数据 Muharram..Dhuʻl-Hijjah）
 *             ⇒ 查询与已建菜单条目都取该表（setCalendar 换历法即重刷，
 *             首项 Muharram）；Jalali 见 calendarJalali 用例。
 */

/** @brief 反证导航条标题合成串（月名本地化）：点标题内年份段进就地编辑，
 *         断言 m_yearEdit 的位置/宽度等于 expected 标题里 yearPart 的几何。
 * @details qt-align 宿主无字体文件 ⇒ 字形像素为空，文本的**可观测权威
 *          口径**是字体度量（XPainter_textWidth，与实现 xcal_titleLayout
 *          同源），故本辅助锁「量宽串 == 期望串」而非像素。
 * @param cal          目标日历（宽度须已固定）。
 * @param widgetWidth  控件宽（标题水平居中公式用）。
 * @param title        期望的整条标题（如「2024年三月」/「March 2024」）。
 * @param yearPart     期望的年份子串（中文「2024年」/英文「2024」）。
 * @param yearFirst    true=年份段在标题前部（中文），false=尾部（英文）。
 */
static void xq_cal_assertTitleParts(XCalendarWidget* cal, int widgetWidth,
                                    const char* title, const char* yearPart,
                                    bool yearFirst)
{
    XFont font;
    int tw;
    int yw;
    int tx;
    int yearX;
    if (!cal || !title || !yearPart) return;
    font = XWidget_font((XWidget*)cal);
    tw = XPainter_textWidth(&font, title);
    yw = XPainter_textWidth(&font, yearPart);
    /* 显式 XClass 转换：XClassDeinit 为 XClass_deinit_base 裸别名宏
     * （XCalendarWidget.c 的 xcal_titleLayout 同款注释）。 */
    XClassDeinit((XClass*)&font);
    tx = (widgetWidth - tw) / 2;
    if (tx < 0) tx = 0;
    yearX = yearFirst ? tx : tx + tw - yw;
    xq_cal_press(cal, yearX + 2, 10);
    XQ_CHECK_PTR(cal->m_yearEdit);
    if (cal->m_yearEdit) {
        XQ_EQ_I64(XWidget_x((XWidget*)cal->m_yearEdit), yearX);
        XQ_EQ_I64(XWidget_width((XWidget*)cal->m_yearEdit), yw);
    }
    XCalendarWidget_endYearEdit(cal);
}

XQ_TEST(XCalendarWidget, monthNameLocalized)
{
    static const char* const zhNames[12] = {
        "一月", "二月", "三月", "四月", "五月", "六月",
        "七月", "八月", "九月", "十月", "十一月", "十二月" };
    static const char* const enNames[12] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December" };
    const int w = 280;
    const int h = 220;
    XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
    XDate d;
    XString* loc;
    int i;
    XQ_REQUIRE(cal != NULL);
    XWidget_resize((XWidget*)cal, w, h);

    /* ① 数据源 = 月名表（qt-align 宿主无 XGuiApplication ⇒ 平台区域为空
     * ⇒ 产品缺省中文）。 */
    for (i = 0; i < 12; ++i)
        XQ_EQ_STR(XCalendarWidget_monthName(cal, i + 1), zhNames[i]);
    /* 越界/空控件返回 NULL（Qt monthName 的 1..12 前置）。 */
    XQ_CHECK(XCalendarWidget_monthName(cal, 0) == NULL);
    XQ_CHECK(XCalendarWidget_monthName(cal, 13) == NULL);
    XQ_CHECK(XCalendarWidget_monthName(NULL, 1) == NULL);

    /* ② 设置 date ⇒ 显示页翻到该月，月名等于表第 N 项。 */
    d = XDate_create_date(2024, 3, 15);
    XCalendarWidget_setSelectedDate(cal, &d);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 3);
    XQ_EQ_STR(XCalendarWidget_monthName(cal,
                                        XCalendarWidget_monthShown(cal)),
              zhNames[2]);

    /* ③ 月份下拉条目同源月名表（点导航条月份文本建菜单）。 */
    {
        int x;
        for (x = w / 2; x < w && !cal->m_monthMenu; ++x)
            xq_cal_press(cal, x, 10);
    }
    XQ_CHECK_PTR(cal->m_monthMenu);
    if (cal->m_monthMenu) {
        for (i = 0; i < 12; ++i) {
            const XString* ts = XAction_text_const(cal->m_monthActions[i]);
            const char* text = ts ? XString_toUtf8(ts) : NULL;
            XQ_CHECK(text != NULL);
            if (text) XQ_EQ_STR(text, zhNames[i]);
        }
    }
    XCalendarWidget_endYearEdit(cal); /* 扫描命中年份段时开的编辑会话 */

    /* ④ 切月（选中 2024-11）⇒ 显示页月名更新为表项「十一月」。 */
    d = XDate_create_date(2024, 11, 5);
    XCalendarWidget_setSelectedDate(cal, &d);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 11);
    XQ_EQ_STR(XCalendarWidget_monthName(cal,
                                        XCalendarWidget_monthShown(cal)),
              zhNames[10]);

    /* ⑤ en_US ⇒ 英文表；已建菜单条目原地重刷。 */
    loc = XString_create_utf8("en_US");
    XQ_REQUIRE(loc != NULL);
    XWidget_setLocale((XWidget*)cal, loc);
    XQ_EQ_STR(XCalendarWidget_monthName(cal, 3), enNames[2]);
    XQ_EQ_STR(XCalendarWidget_monthName(cal, 11), enNames[10]);
    if (cal->m_monthMenu) {
        for (i = 0; i < 12; ++i) {
            const XString* ts = XAction_text_const(cal->m_monthActions[i]);
            const char* text = ts ? XString_toUtf8(ts) : NULL;
            if (text) XQ_EQ_STR(text, enNames[i]);
        }
    }
    /* 英文区域下设置 date ⇒ 显示页月名 = 英文表第 N 项（July）。 */
    d = XDate_create_date(2025, 7, 1);
    XCalendarWidget_setSelectedDate(cal, &d);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 7);
    XQ_EQ_STR(XCalendarWidget_monthName(cal,
                                        XCalendarWidget_monthShown(cal)),
              enNames[6]);
    /* 切月后英文月名同样按表项更新（2030-02 ⇒ February）。 */
    XCalendarWidget_setCurrentPage(cal, 2030, 2);
    XQ_EQ_STR(XCalendarWidget_monthName(cal,
                                        XCalendarWidget_monthShown(cal)),
              enNames[1]);
    /* 非中文语言按内置表：de_DE ⇒ 德文（Qt 探针 Januar/…/März），
     * ja_JP ⇒ 日文数字月名（Qt 探针 1月..12月）；未命中语言回退英文。 */
    XString_assign_utf8(loc, "ja_JP");
    XWidget_setLocale((XWidget*)cal, loc);
    XQ_EQ_STR(XCalendarWidget_monthName(cal, 1), "1\xE6\x9C\x88");
    XQ_EQ_STR(XCalendarWidget_monthName(cal, 12), "12\xE6\x9C\x88");
    XString_assign_utf8(loc, "de_DE");
    XWidget_setLocale((XWidget*)cal, loc);
    XQ_EQ_STR(XCalendarWidget_monthName(cal, 1), "Januar");
    XQ_EQ_STR(XCalendarWidget_monthName(cal, 3), "M\xC3\xA4rz");
    XQ_EQ_STR(XCalendarWidget_monthName(cal, 12), "Dezember");
    XString_assign_utf8(loc, "fr_FR");
    XWidget_setLocale((XWidget*)cal, loc);
    XQ_EQ_STR(XCalendarWidget_monthName(cal, 1), enNames[0]);
    /* 回 zh_CN ⇒ 中文表。 */
    XString_assign_utf8(loc, "zh_CN");
    XWidget_setLocale((XWidget*)cal, loc);
    XQ_EQ_STR(XCalendarWidget_monthName(cal, 1), zhNames[0]);

    /* ⑥ 导航条确实显示月名表：以年份命中段位置/宽度反证标题合成串
     *    （qt-align 宿主无字体文件、字形像素为空，度量是布局/命中的权威
     *    口径；像素差在该宿主恒 0，是环境限制不是产品行为）。中文当前页
     *    「2024年三月」：年份段在左且含「年」。 */
    XCalendarWidget_setCurrentPage(cal, 2024, 3);
    xq_cal_assertTitleParts(cal, w, "2024年三月", "2024年", true);
    /* 切月：2024-11 ⇒ 「2024年十一月」（月名表第 11 项，整串宽度变化
     * ⇒ 年份段起点随居中位置更新）。 */
    XCalendarWidget_setCurrentPage(cal, 2024, 11);
    xq_cal_assertTitleParts(cal, w, "2024年十一月", "2024年", true);
    /* en_US：同页标题「March 2024」——年份段在尾部、宽度不含「年」
     * （旧「yyyy年M月」实现无论区域都不会产生该几何）。 */
    XString_assign_utf8(loc, "en_US");
    XWidget_setLocale((XWidget*)cal, loc);
    XCalendarWidget_setCurrentPage(cal, 2024, 3);
    xq_cal_assertTitleParts(cal, w, "March 2024", "2024", false);
    /* en 切月：2024-11 ⇒ 「November 2024」，年份段位置随月名宽度更新。 */
    XCalendarWidget_setCurrentPage(cal, 2024, 11);
    xq_cal_assertTitleParts(cal, w, "November 2024", "2024", false);

    /* ⑦ 越界月（setCurrentPage 原样存储，Qt showMonth 同口径）回退
     *    数字月名：查询 NULL，标题回退「yyyy年M月」（几何反证合成串）。 */
    XString_assign_utf8(loc, "zh_CN");
    XWidget_setLocale((XWidget*)cal, loc);
    XCalendarWidget_setCurrentPage(cal, 2024, 13);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 13);
    XQ_CHECK(XCalendarWidget_monthName(cal, 13) == NULL);
    xq_cal_assertTitleParts(cal, w, "2024年13月", "2024年", true);

    /* ⑧ 非公历（IslamicCivil）月名已落地（Qt root 数据
     *    Muharram..Dhuʻl-Hijjah）⇒ 查询与已建菜单条目都取该表
     *    （setCalendar 换历法即重刷，首项 Muharram）。 */
    {
        XCalendar ic = XCalendar_create_system(XCalendarSystem_IslamicCivil);
        XCalendarWidget_setCalendar(cal, &ic);
        XQ_EQ_STR(XCalendarWidget_monthName(cal, 1), "Muharram");
        XQ_EQ_STR(XCalendarWidget_monthName(cal, 12), "Dhu\xCA\xBBl-Hijjah");
        if (cal->m_monthMenu && cal->m_monthActions[0]) {
            const XString* ts = XAction_text_const(cal->m_monthActions[0]);
            const char* text = ts ? XString_toUtf8(ts) : NULL;
            if (text) XQ_EQ_STR(text, "Muharram");
        }
    }

    XClassDelete((XClass*)loc);
    XClassDelete((XClass*)cal);
}

/** @brief Jalali（波斯历 / Solar Hijri）后端 + 控件生效锁（2026-11-27）。
 * @details 对齐依据 qjalalicalendar.cpp:16-19（2820 年周期常量）、:94-101
 *          （闰年）、:118-132（dateToJulianDay）、:134-154
 *          （julianDayToDate）、:156-162（daysInMonth），以及
 *          qcalendarwidget.cpp:877-880/:1180-1189/:1761-1766
 *          （月名/显示页/月份菜单）。
 *          期望值全部取自本机 Qt 6.8.0 探针（QCalendar + QCalendarWidget
 *          offscreen）：
 *          - 公历 2024-01-01 ↔ Jalali 1402-10-11（JDN 2460311）；
 *          - 公历 2024-01-15 ↔ Jalali 1402-10-25（yearShown=1402、
 *            monthShown=10，与 QCalendarWidget 探针同值）；
 *          - 1403 闰年（1403-12-30 valid、1402-12-30 invalid），
 *            1403 全年 366 天、1404 全年 365 天；
 *          - Jalali root 月名 Farvardin..Esfand（standaloneMonthName(C)）。
 *          锁点：① 后端 JDN/年月日/闰年/月天数/承载边界；②
 *          setCalendar(Jalali) 后 calendar() 回 Jalali + 显示页按历法重算；
 *          ③ 网格格内日号 = 该历法日号；④ 月份菜单首项 Farvardin（12 条
 *          同源月名表）；⑤ 导航条标题「Farvardin 1402」（拉丁月名 ⇒
 *          年份段在尾部）；⑥ 文本导航器解析按历法提交且日越界按该历法
 *          月天数钳位（键入 1402-12-30 ⇒ 1402-12-29 = 公历 2024-03-19）。 */
XQ_TEST(XCalendarWidget, calendarJalali)
{
    static const char* const jalaliNames[12] = {
        "Farvardin", "Ordibehesht", "Khordad", "Tir", "Mordad", "Shahrivar",
        "Mehr", "Aban", "Azar", "Dey", "Bahman", "Esfand" };
    const int w = 280;
    const int h = 220;
    XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
    XCalendar jal = XCalendar_create_system(XCalendarSystem_Jalali);
    XCalendar byName;
    XCalendar back;
    XDate g;
    XDate sel;
    XQ_REQUIRE(cal != NULL);
    XWidget_resize((XWidget*)cal, w, h);

    /* ① 后端：Jalali 有效、名字、JDN 往返、闰年/月天数（Qt 探针值）。 */
    XQ_CHECK(XCalendar_isValid(&jal));
    XQ_EQ_I64(XCalendar_system(&jal), (int)XCalendarSystem_Jalali);
    XQ_EQ_STR(XCalendar_name(&jal), "Jalali");
    byName = XCalendar_create_name("Persian");      /* qjalalicalendar.cpp:86-92 */
    XQ_EQ_I64(XCalendar_system(&byName), (int)XCalendarSystem_Jalali);
    byName = XCalendar_create_name("jalali");       /* 大小写不敏感 */
    XQ_EQ_I64(XCalendar_system(&byName), (int)XCalendarSystem_Jalali);
    g = XDate_create_date(2024, 1, 1);              /* Qt 探针：JDN 2460311 */
    XQ_EQ_I64(XDate_toJulianDay(&g), 2460311);
    {
        XCalendarYearMonthDay p = XCalendar_partsFromDate(&jal, &g);
        XQ_CHECK(p.m_isValid);
        XQ_EQ_I64(p.year, 1402);
        XQ_EQ_I64(p.month, 10);
        XQ_EQ_I64(p.day, 11);
    }
    g = XCalendar_dateFromParts(&jal, 1402, 10, 11);
    XQ_CHECK(XDate_isValid(&g));
    XQ_EQ_I64(XDate_toJulianDay(&g), 2460311);
    XQ_EQ_I64(XDate_year(&g), 2024);
    XQ_EQ_I64(XDate_month(&g), 1);
    XQ_EQ_I64(XDate_day(&g), 1);
    /* 闰年规则：1403 闰 / 1404 平 / 1402 平（Qt 探针）。 */
    XQ_CHECK(XCalendar_isLeapYear(&jal, 1403));
    XQ_CHECK(!XCalendar_isLeapYear(&jal, 1404));
    XQ_CHECK(!XCalendar_isLeapYear(&jal, 1402));
    XQ_EQ_I64(XCalendar_daysInYear(&jal, 1403), 366);
    XQ_EQ_I64(XCalendar_daysInYear(&jal, 1404), 365);
    XQ_EQ_I64(XCalendar_daysInMonth(&jal, 1, 1403), 31);
    XQ_EQ_I64(XCalendar_daysInMonth(&jal, 6, 1403), 31);
    XQ_EQ_I64(XCalendar_daysInMonth(&jal, 7, 1403), 30);
    XQ_EQ_I64(XCalendar_daysInMonth(&jal, 12, 1403), 30);
    XQ_EQ_I64(XCalendar_daysInMonth(&jal, 12, 1404), 29);
    XQ_EQ_I64(XCalendar_maximumDaysInMonth(&jal), 31);
    XQ_EQ_I64(XCalendar_minimumDaysInMonth(&jal), 29);
    XQ_EQ_I64(XCalendar_monthsInYear(&jal, 1403), 12);
    XQ_CHECK(XCalendar_isSolar(&jal) && !XCalendar_isLunar(&jal) &&
             !XCalendar_isLuniSolar(&jal));
    XQ_CHECK(XCalendar_isProleptic(&jal) && !XCalendar_hasYearZero(&jal) &&
             !XCalendar_isGregorian(&jal));
    XQ_CHECK(XCalendar_isDateValid(&jal, 1403, 12, 30));
    XQ_CHECK(!XCalendar_isDateValid(&jal, 1402, 12, 30));
    /* 承载边界（XDate 公历 1..9999）：Jalali 9378-10-12 = 9999-12-31，
     * 次日越 JDN 上限 ⇒ 无效（Qt 本身允许更大 JDN，属本库承载限制）。 */
    XQ_CHECK(XCalendar_isDateValid(&jal, 9378, 10, 12));
    XQ_CHECK(!XCalendar_isDateValid(&jal, 9378, 10, 13));
    XQ_CHECK(!XCalendar_isDateValid(&jal, 0, 1, 1));

    /* ② 选中 2024-01-15 后 setCalendar(Jalali)：calendar() 回 Jalali、
     *    显示页按新历法重算为 1402-10（Qt QCalendarWidget 探针同值）。 */
    sel = XDate_create_date(2024, 1, 15);
    XCalendarWidget_setSelectedDate(cal, &sel);
    XCalendarWidget_setCalendar(cal, &jal);
    back = XCalendarWidget_calendar(cal);
    XQ_EQ_I64(XCalendar_system(&back), (int)XCalendarSystem_Jalali);
    XQ_EQ_I64(XCalendarWidget_yearShown(cal), 1402);
    XQ_EQ_I64(XCalendarWidget_monthShown(cal), 10);

    /* ③ 网格格内日号 = 该历法日号：选中日 1402-10-25 所在格显示 "25"
     *    （旧「只落存储值、网格按公历排」会显示 "15"）。 */
    {
        int row;
        int col;
        bool found = false;
        for (row = 0; row < 6 && !found; ++row) {
            for (col = 0; col < 7 && !found; ++col) {
                XDate cell = XCalendarWidget_dateAt(cal, row, col);
                if (XDate_isValid(&cell) && XDate_compare(&cell, &sel) == 0) {
                    XString* s = XCalendarWidget_cellText(cal, row, col);
                    const char* u = s ? XString_toUtf8(s) : NULL;
                    XQ_CHECK(u != NULL);
                    if (u) XQ_EQ_STR(u, "25");
                    found = true;
                    if (s) XClassDelete(s);
                }
            }
        }
        XQ_CHECK_MSG(found, "选中日 2024-01-15（Jalali 1402-10-25）必须在网格内");
    }

    /* ④ 月份菜单首项 = Farvardin，12 条同源 Jalali 月名表（Qt 探针
     *    standaloneMonthName(C) 逐项值）；setCalendar 换历法即重刷。 */
    {
        int x;
        int i;
        int tx = 0;
        int tw = 0;
        /* 拉丁布局「<月名> yyyy」：月份段在标题前部（tx..tx+tw-yw）。
         * 标题串必须按**当前显示页**取（1402-10 的月名是 Dey，不是
         * Farvardin）；先按布局公式精确点月份段，字体度量拿不到时在
         * 标题带内逐像素回退（年份段只会进年份编辑，无副作用）。 */
        {
            char title[64];
            const char* mn = XCalendarWidget_monthName(
                cal, XCalendarWidget_monthShown(cal));
            XFont font;
            int yw;
            XSnprintf(title, sizeof(title), "%s %04d", mn ? mn : "",
                      XCalendarWidget_yearShown(cal));
            font = XWidget_font((XWidget*)cal);
            tw = XPainter_textWidth(&font, title);
            yw = XPainter_textWidth(&font, "1402");
            XClassDeinit((XClass*)&font);
            tx = (w - tw) / 2;
            if (tx < 0) tx = 0;
            if (tw > 0 && tw > yw) xq_cal_press(cal, tx + 2, 10);
        }
        for (x = tx; x < w && x < tx + tw && !cal->m_monthMenu; ++x)
            xq_cal_press(cal, x, 10);
        XQ_CHECK_PTR(cal->m_monthMenu);
        if (cal->m_monthMenu) {
            for (i = 0; i < 12; ++i) {
                const XString* ts;
                const char* text;
                XQ_CHECK_PTR(cal->m_monthActions[i]);
                if (!cal->m_monthActions[i]) continue;
                ts = XAction_text_const(cal->m_monthActions[i]);
                text = ts ? XString_toUtf8(ts) : NULL;
                XQ_CHECK_MSG(text != NULL, "month action %d", i);
                if (text) XQ_EQ_STR(text, jalaliNames[i]);
            }
        }
        XQ_EQ_STR(XCalendarWidget_monthName(cal, 1), "Farvardin");
        XQ_EQ_STR(XCalendarWidget_monthName(cal, 12), "Esfand");
        XQ_CHECK(XCalendarWidget_monthName(cal, 0) == NULL);
        XQ_CHECK(XCalendarWidget_monthName(cal, 13) == NULL);
    }
    XCalendarWidget_endYearEdit(cal); /* 扫描命中年份段时开的编辑会话 */

    /* ⑤ 导航条标题随历法月名走：拉丁月名表 ⇒ 年份段在尾部
     *    （对齐 Qt C/en_US LTR 的 monthButton→yearButton 顺序）。
     *    当前页 1402-10 ⇒「Dey 1402」（第 10 月 = Dey，30 天月）；
     *    切到 1402-01 ⇒「Farvardin 1402」。 */
    xq_cal_assertTitleParts(cal, w, "Dey 1402", "1402", false);
    XCalendarWidget_setCurrentPage(cal, 1402, 1);
    xq_cal_assertTitleParts(cal, w, "Farvardin 1402", "1402", false);

    /* ⑥ 文本导航器解析按历法：键入 1402-12-30 提交 ⇒ 1402 年 12 月只有
     *    29 天（非闰年）⇒ 日钳到 29，落公历 2024-03-19（Qt 探针
     *    dateFromParts(1402,12,29)=2024-03-19）；旧公历口径会把 1402-12-30
     *    当公历日期落成别的日号/年份。 */
    XCalendarWidget_setDateEditAcceptDelay(cal, 5000); /* 窗口内不走到期提交 */
    xq_cal_digits(cal, "14021230");
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    xq_cal_key(cal, XKey_Return);
    XQ_CHECK(!XCalendarWidget_isDateEditActive(cal));
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_EQ_I64(XDate_year(&s), 2024);
        XQ_EQ_I64(XDate_month(&s), 3);
        XQ_EQ_I64(XDate_day(&s), 19);
        XQ_EQ_I64(XCalendarWidget_yearShown(cal), 1402);
        XQ_EQ_I64(XCalendarWidget_monthShown(cal), 12);
    }

    XClassDelete((XClass*)cal);
}

/* [2026-12-11 第五波 WIDGET] 运行期改延迟不重启在途定时器：
 * Qt QCalendarTextNavigator::setDateEditAcceptDelay 只写 m_editDelay
 * （qcalendarwidget.cpp:777-780），旧定时器的截止时刻不变。旧 X 在
 * 在途时重启定时器 ⇒ 把延迟从 5000 改成 200 后 200ms 就提交。 */
XQ_TEST(XCalendarWidget, acceptDelayChangeKeepsInflightDeadline)
{
    XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
    XDate d;
    int64_t t0;
    XQ_REQUIRE(cal != NULL);
    d = XDate_create_date(2024, 1, 15);
    XCalendarWidget_setSelectedDate(cal, &d);
    XCalendarWidget_setDateEditAcceptDelay(cal, 5000);
    t0 = XDateTime_currentMSecsSinceEpoch();
    xq_cal_digits(cal, "20250308");
    XQ_CHECK(XCalendarWidget_isDateEditActive(cal));
    XQ_CHECK(XCalendarWidget_isDateEditTimerActive(cal));

    /* 在途把延迟改小：只写值，不动在途定时器。 */
    XCalendarWidget_setDateEditAcceptDelay(cal, 200);
    XQ_EQ_I64(XCalendarWidget_dateEditAcceptDelay(cal), 200);

    xq_cal_spinUntil(t0, 260);
    {
        XDate s = XCalendarWidget_selectedDate(cal);
        XQ_CHECK_MSG(XDate_year(&s) == 2024 && XDate_month(&s) == 1 &&
                     XDate_day(&s) == 15,
                     "在途改延迟不应重启定时器：260ms 仍应停在旧选中日期");
    }
    XQ_CHECK(XCalendarWidget_isDateEditTimerActive(cal));

    XClassDelete((XClass*)cal);
}

/* [2026-12-11 第五波 WIDGET] 双击当前日期发 activated（Qt
 * QCalendarView::mouseDoubleClickEvent → editingFinished → activated，
 * qcalendarwidget.cpp:1452-1466/2007-2010）；旧 X 只有键盘/导航器路径。
 * 双击非当前日期不发；双击本身不重复发 clicked。 */
XQ_TEST(XCalendarWidget, doubleClickCurrentDateEmitsActivated)
{
    XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
    XDate sel;
    int rowY = 52;   /* 导航 22 + 表头 18 ⇒ 第一行中心。 */
    int day1Start = -1;
    int day2Start = -1;
    int x;
    int day1Center;
    int day2Center;
    XQ_REQUIRE(cal != NULL);

    XObject_connect((XObject*)cal,
                    (size_t)XCalendarWidget_activated_signal(cal, NULL),
                    (XObject*)cal, xq_cal_onActivated,
                    XConnectionType_Direct);
    XObject_connect((XObject*)cal,
                    (size_t)XCalendarWidget_clicked_signal(cal, NULL),
                    (XObject*)cal, xq_cal_onClicked,
                    XConnectionType_Direct);
    XCalendarWidget_setCurrentPage(cal, 2024, 1);
    /* 黑盒扫描第一行找 1 号/2 号格子中心（同 gridClickSelectionOnRelease）。 */
    for (x = 0; x < 200; ++x) {
        xq_cal_click(cal, x, rowY);
        sel = XCalendarWidget_selectedDate(cal);
        if (day1Start < 0 && XDate_day(&sel) == 1) day1Start = x;
        else if (day1Start >= 0 && day2Start < 0 && XDate_day(&sel) == 2)
            day2Start = x;
        if (day2Start >= 0) break;
    }
    XQ_REQUIRE(day1Start > 0 && day2Start > day1Start);
    day1Center = (day1Start + day2Start) / 2;
    day2Center = day2Start + (day2Start - day1Start) / 2;

    /* 先让 1 号成为当前选中日期。 */
    xq_cal_click(cal, day1Center, rowY);
    xq_cal_activated = 0;
    xq_cal_clicked = 0;
    xq_cal_doubleClick(cal, day1Center, rowY);
    XQ_EQ_I64(xq_cal_activated, 1);
    /* 双击只补 activated，不重复发 clicked（clicked 由 press/release 发）。 */
    XQ_EQ_I64(xq_cal_clicked, 0);

    /* 双击非当前日期（2 号）不发 activated。 */
    xq_cal_activated = 0;
    xq_cal_doubleClick(cal, day2Center, rowY);
    XQ_EQ_I64(xq_cal_activated, 0);

    XClassDelete((XClass*)cal);
}

#endif /* XGUI_ON && XWIDGET_ON && XCALENDARWIDGET_ON */
