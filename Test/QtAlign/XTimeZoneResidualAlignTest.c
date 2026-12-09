/**
 * @file       XTimeZoneResidualAlignTest.c
 * @brief      时区/历法「残余」四项的 Qt 6.8 对齐契约测试。
 * @details    覆盖矩阵「登记未落」清单里的四项：
 *             ① XTimeZone::displayName（NameType 四档）；
 *             ② XTimeZone::transitions 族（hasTransitions /
 *                nextTransition / previousTransition / transitions）；
 *             ③ XDateTimeEdit 的 displayFormat **'t'** 时区段（t/tt/ttt/tttt）；
 *             ④ XCalendarWidget 的**非公历网格**改排（cellText/dateAt 对拍）。
 *
 *             【预期值来源（不依赖本机 Qt 运行时）】① 与 ③ 的**时区后缀**
 *             取自**本机 Qt 6.8.0 offscreen 探针实测**（g++ + pkg-config
 *             Qt6Widgets/Qt6Core）：
 *               - QTimeZone("America/New_York").displayName(QDateTime,
 *                 ShortName, QLocale::c()) == "EST"；
 *                 OffsetName == "UTC-05:00"；2024-07-15 为 "EDT"/
 *                 "UTC-04:00"；QTimeZone(8*3600) 四档全为 "UTC+08:00"；
 *                 QTimeZone::utc() 的 Short/Default/Long 为 "UTC"、
 *                 Offset 为 "UTC+00:00"。
 *               - QDateTimeEdit 的 't' 段四档：1 档 = 缩写（"EST"/"UTC"/
 *                 "UTC+08:00"）、2 档 = 偏移无冒号（"-0500"/"+0800"）、
 *                 3 档 = 偏移带冒号（"-05:00"/"+08:00"）、4 档 = CLDR 长名
 *                 （本库无 XLocale ⇒ 取**近似**：时区 ID，差异已登记）。
 *             **③ 的日期时间前缀 = 换算后墙上钟**（2026-11-29 修正）：
 *             Qt 的 QDateTimeEditPrivate::updateTimeZone 会把
 *             minimum/maximum/value 逐个换算到目标时区
 *             （`value.toDateTime().toTimeZone(timeZone)`，
 *             qdatetimeedit.cpp:1775-1789）⇒ 同一瞬时的另一种墙上钟
 *             （本机 Qt 6.8.0 探针在 TZ=Asia/Shanghai 下：本地 12:00
 *             = 04:00Z，UTC 档「2024-01-15 04:00 UTC」、New_York 档
 *             「2024-01-14 23:00 EST」）。本库 setTimeZone 已按同口径
 *             实现「瞬时重表达」（旧 tz 折 UTC → 新 tz 拉回墙上钟），
 *             故前缀也是**换算后墙上钟**。本库 LocalTime 无系统时区
 *             后端（按零偏移解释，既有偏差见 XDateTimeEdit.h 头注释）
 *             ⇒ 用例**显式把旧区钉成 UTC**，断言 12:00Z 这一瞬在
 *             +08:00 / New_York / 夏令时下的墙上钟（Qt 公式换旧区即同值，
 *             不依赖本机系统时区）。
 *             9999 年界有界偏差：Qt 在正偏移下产出公元 10000 年，本库
 *             饱和到 9999-12-31 23:59:59.999（已登记）。
 *             ② 用**自造 TZif 夹具**（本文件内构字节，见下）——过渡点
 *             完全确定，不受系统 tzdata 版本影响；POSIX 外推路径另用
 *             带 "\n<posix>\n" 尾段的第二套夹具覆盖，期望值取自**本机
 *             Qt 6.8.0 探针**（QTimeZone("EST5EDT,M3.2.0,M11.1.0") 的
 *             transitions 逐条：时刻/偏移/标准时/夏令时/缩写）。
 *             ④ 用**Qt 探针实测的 6×7 网格文本表**（QCalendarModel 的
 *             Qt::DisplayRole，即 cellText）对拍儒略历/伊斯兰历两页。
 *
 *             【已登记差异】① DefaultName/LongName 走 CLDR 本地化长名，
 *             框架无 XLocale ⇒ 取近似（IANA 给时区 ID）；④ Qt 的
 *             MinimumDayOffset（月初恰落在首列时整月上移一行）本库不改
 *             （既有回归锁定「2024-01 首格=2024-01-01」）⇒ 对拍页选用
 *             「月初不在首列」的历法页（儒略历 2021-12 / 伊斯兰历 1445-12）。
 *
 * @author     XinYueC 团队
 */
#include "xq_align.h"
#include <stdlib.h>   /* setenv/unsetenv/getenv：本用例钉 TZ=UTC */

#include "XGuiConfig.h"

/* 控件相关用例的门控（与既有 QtAlign 用例同款）：宏必须在判定前可见。 */
#if XGUI_ON && XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON
#include "XDateTimeEdit.h"
#include "XWidget.h"
#include "XClass.h"
#endif
#if XGUI_ON && XWIDGET_ON && XCALENDARWIDGET_ON
#include "XCalendarWidget.h"
#endif

#include "XCore/XCode/XDateTime/XCalendar.h"
#include "XCore/XCode/XDateTime/XTimeZone.h"
#include "XCore/XData/XDateTime/XDate.h"
#include "XCore/XData/XDateTime/XDateTime.h"
#include "XCore/XContainer/XString/XString.h"
#include "XCore/XCode/XAlgorithm/XStringUtils.h"
#include "XCore/XMemory/XMemory.h"
#include "XCore/XDevice/XDevice.h"
#include "XCore/XDevice/XDeviceFile.h"
#include "XCore/XIO/XIODevice/XIODevice.h"

#include <string.h>
#include <stdlib.h>   /* [B10a] getenv/setenv/unsetenv（Windows: _putenv_s） */

/* ==================== ① displayName ==================== */

/** @brief 取 displayName 文本（新建 XString，调用方释放；空串表示空）。 */
static const char* xtz_dn(const XTimeZone* tz, int64_t atUtcMs, int nameType,
                           char* buf, size_t cap)
{
    XString* s = XTimeZone_displayName(tz, atUtcMs, nameType);
    const char* utf8 = s ? XString_toUtf8(s) : NULL;
    buf[0] = '\0';
    if (utf8) {
        size_t n = XStrlen(utf8);
        if (n >= cap) n = cap - 1;
        XMemcpy(buf, utf8, n);
        buf[n] = '\0';
    }
    if (s) XClassDelete((XClass*)s);
    return buf;
}

XQ_TEST(XTimeZone, DisplayName)
{
    char buf[64];

    /* --- UTC：四档逐值对齐 Qt 探针（Short/Default/Long="UTC"，
     *     Offset="UTC+00:00"）。 --- */
    {
        XTimeZone utc = XTimeZone_createUtc();
        XQ_CHECK(XTimeZone_isValid(&utc));
        XQ_EQ_STR(xtz_dn(&utc, 0, (int)XTimeZoneNameType_ShortName, buf, sizeof(buf)), "UTC");
        XQ_EQ_STR(xtz_dn(&utc, 0, (int)XTimeZoneNameType_DefaultName, buf, sizeof(buf)), "UTC");
        XQ_EQ_STR(xtz_dn(&utc, 0, (int)XTimeZoneNameType_LongName, buf, sizeof(buf)), "UTC");
        XQ_EQ_STR(xtz_dn(&utc, 0, (int)XTimeZoneNameType_OffsetName, buf, sizeof(buf)), "UTC+00:00");
    }

    /* --- 固定偏移 +08:00：四档全为 "UTC+08:00"（Qt 探针同值）。 --- */
    {
        XTimeZone off = XTimeZone_createOffset(8 * 3600);
        XQ_CHECK(XTimeZone_isValid(&off));
        XQ_EQ_STR(xtz_dn(&off, 0, (int)XTimeZoneNameType_ShortName, buf, sizeof(buf)), "UTC+08:00");
        XQ_EQ_STR(xtz_dn(&off, 0, (int)XTimeZoneNameType_DefaultName, buf, sizeof(buf)), "UTC+08:00");
        XQ_EQ_STR(xtz_dn(&off, 0, (int)XTimeZoneNameType_LongName, buf, sizeof(buf)), "UTC+08:00");
        XQ_EQ_STR(xtz_dn(&off, 0, (int)XTimeZoneNameType_OffsetName, buf, sizeof(buf)), "UTC+08:00");
    }

    /* --- 负偏移：符号方向与 Qt isoOffsetFormat 一致。 --- */
    {
        XTimeZone off = XTimeZone_createOffset(-5 * 3600);
        XQ_EQ_STR(xtz_dn(&off, 0, (int)XTimeZoneNameType_OffsetName, buf, sizeof(buf)), "UTC-05:00");
    }

    /* --- IANA：Short/Offset 两档与 Qt C locale **逐值一致**；
     *     Default/Long 取近似（时区 ID），非空且含 ID。 --- */
    {
        XTimeZone ny = XTimeZone_createIana("America/New_York");
        if (XTimeZone_isValid(&ny)) {
            /* 2024-01-15 00:00Z ⇒ EST / UTC-05:00 */
            XQ_EQ_STR(xtz_dn(&ny, 1705320000000LL,
                             (int)XTimeZoneNameType_ShortName, buf, sizeof(buf)),
                      "EST");
            XQ_EQ_STR(xtz_dn(&ny, 1705320000000LL,
                             (int)XTimeZoneNameType_OffsetName, buf, sizeof(buf)),
                      "UTC-05:00");
            /* 2024-07-15 00:00Z ⇒ EDT / UTC-04:00 */
            XQ_EQ_STR(xtz_dn(&ny, 1721044800000LL,
                             (int)XTimeZoneNameType_ShortName, buf, sizeof(buf)),
                      "EDT");
            XQ_EQ_STR(xtz_dn(&ny, 1721044800000LL,
                             (int)XTimeZoneNameType_OffsetName, buf, sizeof(buf)),
                      "UTC-04:00");
            /* 近似口径：Default/Long 非空且含时区 ID。 */
            {
                const char* id = XTimeZone_id(&ny);
                const char* def = xtz_dn(&ny, 1705320000000LL,
                                         (int)XTimeZoneNameType_DefaultName,
                                         buf, sizeof(buf));
                const char* lng = xtz_dn(&ny, 1705320000000LL,
                                         (int)XTimeZoneNameType_LongName,
                                         buf, sizeof(buf));
                XQ_CHECK_MSG(id != NULL, "iana id must not be NULL");
                XQ_CHECK_MSG(def != NULL && def[0] != '\0',
                             "displayName(Default) must not be empty");
                XQ_CHECK_MSG(lng != NULL && lng[0] != '\0',
                             "displayName(Long) must not be empty");
                XQ_CHECK_MSG(id && def && strstr(def, id) != NULL,
                             "displayName(Default) must contain id=[%s] got=[%s]",
                             id ? id : "(null)", def ? def : "(null)");
                XQ_CHECK_MSG(id && lng && strstr(lng, id) != NULL,
                             "displayName(Long) must contain id=[%s] got=[%s]",
                             id ? id : "(null)", lng ? lng : "(null)");
            }
        }
        XTimeZone_release(&ny);
    }

    /* --- 无效时区：返回空串（不崩）。 --- */
    {
        XTimeZone bad = XTimeZone_createInvalid();
        XQ_CHECK(!XTimeZone_isValid(&bad));
        XQ_EQ_STR(xtz_dn(&bad, 0, (int)XTimeZoneNameType_DefaultName, buf, sizeof(buf)), "");
        XQ_EQ_STR(xtz_dn(NULL, 0, (int)XTimeZoneNameType_DefaultName, buf, sizeof(buf)), "");
    }
}

/* ==================== ② transitions（自造 TZif 夹具） ==================== */

/* 夹具设计（TZif v1：magic + 版本字节 0 + 计数头 + 数据块）：
 *   timecnt=4 / typecnt=2 / charcnt=8（"AAA\0BBB\0"）/ 无 leap
 *   过渡点（UTC 秒）：1000000000 / 1100000000 / 1200000000 / 1300000000
 *   类型下标：        0 / 1 / 0 / 1
 *   type0 = {utoff=+3600, isdst=0, abbr="AAA"}
 *   type1 = {utoff=+7200, isdst=1, abbr="BBB"}
 * ⇒ 期望：标准时 +3600；夏令时段 +7200（dst=+3600）。
 * 两套夹具的差别只在**尾部**：
 *   ① 无 POSIX 尾段（零填充）⇒ 过渡点集合完全确定（表内 4 条）；
 *   ② 带 "\n<posix>\n" 尾段 ⇒ 表外按 POSIX 规则外推。 */
#define XTZ_FX_TIMECNT   4
#define XTZ_FX_TYPECNT   2
#define XTZ_FX_CHARCNT   8
#define XTZ_FX_BODY      84                 /* 头部+数据块固定长度 */
#define XTZ_FX_SIZE      128                /* 含 POSIX 尾段的缓冲上限 */

static const int32_t kXtzFxTimes[XTZ_FX_TIMECNT] = {
    1000000000, 1100000000, 1200000000, 1300000000 };
static const unsigned char kXtzFxTypeIdx[XTZ_FX_TIMECNT] = { 0, 1, 0, 1 };

static void xtz_fx_put32(unsigned char* p, uint32_t v)
{
    p[0] = (unsigned char)((v >> 24) & 0xFFu);
    p[1] = (unsigned char)((v >> 16) & 0xFFu);
    p[2] = (unsigned char)((v >> 8) & 0xFFu);
    p[3] = (unsigned char)(v & 0xFFu);
}

/** @brief 构造 TZif 夹具字节（确定性，不依赖系统 tzdata）。
 * @param buf   输出缓冲。
 * @param cap   缓冲容量。
 * @param rule  POSIX 规则尾段（NULL = 无尾段，尾部零填充）。
 * @return 实际写入字节数。
 */
static int xtz_fx_build(unsigned char* buf, size_t cap, const char* rule)
{
    int i;
    int len = XTZ_FX_BODY;
    XMemset(buf, 0, cap);
    buf[0] = 'T'; buf[1] = 'Z'; buf[2] = 'i'; buf[3] = 'f';
    buf[4] = 0;                       /* 版本 1（v1 布局：32 位过渡时刻） */
    xtz_fx_put32(buf + 20, 0);        /* isutcnt  */
    xtz_fx_put32(buf + 24, 0);        /* isstdcnt */
    xtz_fx_put32(buf + 28, 0);        /* leapcnt  */
    xtz_fx_put32(buf + 32, XTZ_FX_TIMECNT);
    xtz_fx_put32(buf + 36, XTZ_FX_TYPECNT);
    xtz_fx_put32(buf + 40, XTZ_FX_CHARCNT);
    for (i = 0; i < XTZ_FX_TIMECNT; ++i)
        xtz_fx_put32(buf + 44 + i * 4, (uint32_t)kXtzFxTimes[i]);
    for (i = 0; i < XTZ_FX_TIMECNT; ++i)
        buf[60 + i] = kXtzFxTypeIdx[i];
    /* types：type0 = {3600, isdst=0, abbr@0}；type1 = {7200, isdst=1, abbr@4} */
    xtz_fx_put32(buf + 64, 3600u); buf[68] = 0; buf[69] = 0;
    xtz_fx_put32(buf + 70, 7200u); buf[74] = 1; buf[75] = 4;
    /* abbreviations："AAA\0BBB\0" */
    buf[76] = 'A'; buf[77] = 'A'; buf[78] = 'A'; buf[79] = '\0';
    buf[80] = 'B'; buf[81] = 'B'; buf[82] = 'B'; buf[83] = '\0';
    if (rule) {
        /* POSIX 尾段："\n" + 规则 + "\n"（TZif 规范；X 解析器按此定位）。 */
        size_t rl = XStrlen(rule);
        if (len + 2 + (int)rl + 1 > (int)cap) return 0;
        buf[len++] = '\n';
        for (i = 0; i < (int)rl; ++i) buf[len++] = (unsigned char)rule[i];
        buf[len++] = '\n';
    } else {
        /* 无尾段时零填充到 96 字节：X 的 TZif 读取端要求文件 ≥88 字节
         * （xtz_openAndLoad 的 st.size 下限），且尾部非 '\n' ⇒ 不触发
         * POSIX 规则解析 ⇒ 过渡点集合仅由表决定。 */
        if (cap < 96) return 0;
        len = 96;
    }
    return len;
}

/** @brief 在临时目录写夹具文件（路径写入调用方提供的 XString）。
 * @param out  调用方提供的 XString（须已 init）。
 * @param rule POSIX 规则尾段（NULL = 无尾段）。
 * @param name 文件名后缀（区分两套夹具）。
 * @return 成功返回 true。
 */
static bool xtz_fx_write(XString* out, const char* rule, const char* name)
{
    unsigned char buf[XTZ_FX_SIZE];
    XDeviceOpenOptions opt;
    XFd fd;
    bool ok = false;
    int len;
    if (!out) return false;
    if (!XDeviceFile_getSpecialPath(XSpecialPath_Temp, out)) return false;
    XString_append_utf8(out, "/xq_timezone_residual_");
    XString_append_utf8(out, name);
    XString_append_utf8(out, ".tzif");
    len = xtz_fx_build(buf, sizeof(buf), rule);
    if (len <= 0) return false;
    XMemset(&opt, 0, sizeof(opt));
    opt.m_openMode = XIODevice_WriteOnly | XIODevice_Truncate | XIODevice_Create;
    opt.m_target = out;
    fd = XDevice_open(XDeviceType_File, &opt, NULL);
    if (fd == XFD_INVALID) return false;
    {
        int64_t n = XDeviceFile_write(fd, buf, (int64_t)len);
        XDeviceFile_close(fd);
        ok = (n == (int64_t)len);
    }
    return ok;
}

XQ_TEST(XTimeZone, Transitions)
{
    unsigned char raw[XTZ_FX_SIZE];
    XString path;
    XTimeZone tz;
    XTimeZoneOffsetData list[8];
    int n;
    int i;

    /* 构造夹具并落盘（路径用 XString 值语义承载；无 POSIX 尾段）。 */
    XString_init(&path);
    XQ_REQUIRE(xtz_fx_write(&path, NULL, "table"));
    XQ_REQUIRE(XString_toUtf8_length(&path) > 0);

    tz = XTimeZone_createIanaPath(XString_toUtf8(&path));
    if (!XTimeZone_isValid(&tz)) {
        /* 夹具未能被解析 ⇒ 用例失败（不静默跳过）。 */
        XQ_CHECK_MSG(false, "TZif fixture must parse: %s",
                     XString_toUtf8(&path));
        XClassDeinit((XClass*)&path);
        return;
    }

    /* ① hasTransitions：TZ 后端恒 true（对标 Qt qtimezoneprivate_tz.cpp:1183）。 */
    XQ_CHECK(XTimeZone_hasTransitions(&tz));

    /* ② transitions(from,to)：区间内 4 条，端点含。 */
    n = XTimeZone_transitions(&tz, 0, 2000000000000LL, list, 8);
    XQ_EQ_I64(n, XTZ_FX_TIMECNT);
    if (n == XTZ_FX_TIMECNT) {
        for (i = 0; i < n; ++i) {
            XQ_EQ_I64(list[i].m_atUtcMs, (int64_t)kXtzFxTimes[i] * 1000);
            XQ_CHECK(list[i].m_isValid);
            if (i % 2 == 0) {
                XQ_EQ_I64(list[i].m_offsetFromUtc, 3600);
                XQ_EQ_I64(list[i].m_standardTimeOffset, 3600);
                XQ_EQ_I64(list[i].m_daylightTimeOffset, 0);
                XQ_EQ_STR(list[i].m_abbreviation, "AAA");
            } else {
                XQ_EQ_I64(list[i].m_offsetFromUtc, 7200);
                XQ_EQ_I64(list[i].m_standardTimeOffset, 3600);
                XQ_EQ_I64(list[i].m_daylightTimeOffset, 3600);
                XQ_EQ_STR(list[i].m_abbreviation, "BBB");
            }
        }
        /* ③ 单调性：UTC 时刻严格升序；换算成本地墙上钟后同样严格升序。 */
        for (i = 1; i < n; ++i) {
            XQ_CHECK_MSG(list[i].m_atUtcMs > list[i - 1].m_atUtcMs,
                         "transition utc must be strictly increasing: "
                         "%lld <= %lld",
                         (long long)list[i].m_atUtcMs,
                         (long long)list[i - 1].m_atUtcMs);
            {
                int64_t localPrev = list[i - 1].m_atUtcMs +
                                    (int64_t)list[i - 1].m_offsetFromUtc * 1000;
                int64_t localCur = list[i].m_atUtcMs +
                                   (int64_t)list[i].m_offsetFromUtc * 1000;
                XQ_CHECK_MSG(localCur > localPrev,
                             "transition local time must be strictly "
                             "increasing: %lld <= %lld",
                             (long long)localCur, (long long)localPrev);
            }
        }
    }

    /* ④ 空区间 / 越界区间：Qt 同款（to<from ⇒ 0 条；夹具过渡点最早在
     *     1000000000000ms ⇒ 上界取 999999999999 时一条都没有）。 */
    XQ_EQ_I64(XTimeZone_transitions(&tz, 2000000000000LL, 0, list, 8), 0);
    XQ_EQ_I64(XTimeZone_transitions(&tz, 0, 999999999999LL, list, 8), 0);
    XQ_EQ_I64(XTimeZone_transitions(&tz, 0, 1000000000000LL, list, 8), 1);
    XQ_EQ_I64(XTimeZone_transitions(&tz, 1000000000000LL, 1300000000000LL,
                                    list, 8), 4);
    XQ_EQ_I64(XTimeZone_transitions(&tz, 1400000000000LL, 2000000000000LL,
                                    list, 8), 0);

    /* ⑤ nextTransition（排他）：基准恰在过渡点上 ⇒ 返回**下一条**。 */
    {
        XTimeZoneOffsetData d = XTimeZone_nextTransition(&tz, 1000000000000LL);
        XQ_CHECK(d.m_isValid);
        XQ_EQ_I64(d.m_atUtcMs, 1100000000000LL);
        XQ_EQ_STR(d.m_abbreviation, "BBB");
    }
    {
        XTimeZoneOffsetData d = XTimeZone_nextTransition(&tz, 999999999999LL);
        XQ_CHECK(d.m_isValid);
        XQ_EQ_I64(d.m_atUtcMs, 1000000000000LL);
    }
    {
        /* 末条之后：无后继 ⇒ 无效。 */
        XTimeZoneOffsetData d = XTimeZone_nextTransition(&tz, 1300000000000LL);
        XQ_CHECK(!d.m_isValid);
    }

    /* ⑥ previousTransition（排他）。 */
    {
        XTimeZoneOffsetData d = XTimeZone_previousTransition(&tz, 1200000000000LL);
        XQ_CHECK(d.m_isValid);
        XQ_EQ_I64(d.m_atUtcMs, 1100000000000LL);
        XQ_EQ_STR(d.m_abbreviation, "BBB");
    }
    {
        XTimeZoneOffsetData d = XTimeZone_previousTransition(&tz, 1100000000001LL);
        XQ_CHECK(d.m_isValid);
        XQ_EQ_I64(d.m_atUtcMs, 1100000000000LL);
    }
    {
        /* 首条之前：无前驱 ⇒ 无效（Qt 同款）。 */
        XTimeZoneOffsetData d = XTimeZone_previousTransition(&tz, 1000000000000LL);
        XQ_CHECK(!d.m_isValid);
    }

    /* ⑦ UTC / 固定偏移：无过渡点（Qt 同款，hasTransitions()==false）。 */
    {
        XTimeZone utc = XTimeZone_createUtc();
        XTimeZone off = XTimeZone_createOffset(3600);
        XQ_CHECK(!XTimeZone_hasTransitions(&utc));
        XQ_CHECK(!XTimeZone_hasTransitions(&off));
        XQ_EQ_I64(XTimeZone_transitions(&utc, 0, 2000000000000LL, list, 8), 0);
    }

    XTimeZone_release(&tz);
    /* 夹具文件清理（不留垃圾）。 */
    XDeviceFile_remove(&path, XRemoveMode_Permanent, NULL);
    XClassDeinit((XClass*)&path);
}

/* ==================== ②-b POSIX 外推路径（表外过渡点） ==================== */

/** @brief POSIX 过渡点期望（atUtcMs / offset / std / dst / 缩写）。
 * @details 取自**本机 Qt 6.8.0 探针**实测
 *          `QTimeZone("EST5EDT,M3.2.0,M11.1.0")` 的
 *          transitions(2030-01-01, 2038-01-01)（g++ + pkg-config Qt6Core，
 *          QT_QPA_PLATFORM=offscreen），共 20 条（8 年 × 每年 2 条：
 *          3 月第 2 个周日进 DST、11 月第 1 个周日退 DST）。 */
typedef struct XtzPosixExp
{
    int64_t m_atUtcMs;
    int     m_offset;
    int     m_std;
    int     m_dst;
    const char* m_abbr;
} XtzPosixExp;

static const XtzPosixExp kXtzPosixExps[] = {
    { 1899356400000LL, -14400, -18000, 3600, "EDT" },
    { 1919916000000LL, -18000, -18000,    0, "EST" },
    { 1930806000000LL, -14400, -18000, 3600, "EDT" },
    { 1951365600000LL, -18000, -18000,    0, "EST" },
    { 1962860400000LL, -14400, -18000, 3600, "EDT" },
    { 1983420000000LL, -18000, -18000,    0, "EST" },
    { 1994310000000LL, -14400, -18000, 3600, "EDT" },
    { 2014869600000LL, -18000, -18000,    0, "EST" },
    { 2025759600000LL, -14400, -18000, 3600, "EDT" },
    { 2046319200000LL, -18000, -18000,    0, "EST" },
    { 2057209200000LL, -14400, -18000, 3600, "EDT" },
    { 2077768800000LL, -18000, -18000,    0, "EST" },
    { 2088658800000LL, -14400, -18000, 3600, "EDT" },
    { 2109218400000LL, -18000, -18000,    0, "EST" },
    { 2120108400000LL, -14400, -18000, 3600, "EDT" },
    { 2140668000000LL, -18000, -18000,    0, "EST" },
    { 2152162800000LL, -14400, -18000, 3600, "EDT" },
    { 2172722400000LL, -18000, -18000,    0, "EST" },
    { 2183612400000LL, -14400, -18000, 3600, "EDT" },
    { 2204172000000LL, -18000, -18000,    0, "EST" }
};
#define XTZ_POSIX_EXP_N ((int)(sizeof(kXtzPosixExps) / sizeof(kXtzPosixExps[0])))

XQ_TEST(XTimeZone, PosixTransitions)
{
    XString path;
    XTimeZone tz;
    XTimeZoneOffsetData list[32];
    int n;
    int i;

    /* 夹具：同前（4 条表内过渡点），**额外**带 "\n<posix>\n" 尾段
     * "EST5EDT,M3.2.0,M11.1.0" ⇒ 表外按 POSIX 规则外推。 */
    XString_init(&path);
    XQ_REQUIRE(xtz_fx_write(&path, "EST5EDT,M3.2.0,M11.1.0", "posix"));
    tz = XTimeZone_createIanaPath(XString_toUtf8(&path));
    if (!XTimeZone_isValid(&tz)) {
        XQ_CHECK_MSG(false, "POSIX TZif fixture must parse: %s",
                     XString_toUtf8(&path));
        XClassDeinit((XClass*)&path);
        return;
    }
    XQ_CHECK(XTimeZone_hasTransitions(&tz));

    /* ① 表外区间 [2030-01-01, 2038-01-01]：POSIX 外推 20 条，与 Qt 探针同值。 */
    n = XTimeZone_transitions(&tz, 1893456000000LL, 2208988800000LL,
                              list, 32);
    XQ_EQ_I64(n, XTZ_POSIX_EXP_N);
    if (n == XTZ_POSIX_EXP_N) {
        for (i = 0; i < n; ++i) {
            XQ_CHECK(list[i].m_isValid);
            XQ_EQ_I64(list[i].m_atUtcMs, kXtzPosixExps[i].m_atUtcMs);
            XQ_EQ_I64(list[i].m_offsetFromUtc, kXtzPosixExps[i].m_offset);
            XQ_EQ_I64(list[i].m_standardTimeOffset, kXtzPosixExps[i].m_std);
            XQ_EQ_I64(list[i].m_daylightTimeOffset, kXtzPosixExps[i].m_dst);
            XQ_EQ_STR(list[i].m_abbreviation, kXtzPosixExps[i].m_abbr);
        }
        /* 升序 + 本地墙上钟也升序（对拍单调性）。 */
        for (i = 1; i < n; ++i) {
            XQ_CHECK(list[i].m_atUtcMs > list[i - 1].m_atUtcMs);
            {
                int64_t lp = list[i - 1].m_atUtcMs +
                            (int64_t)list[i - 1].m_offsetFromUtc * 1000;
                int64_t lc = list[i].m_atUtcMs +
                             (int64_t)list[i].m_offsetFromUtc * 1000;
                XQ_CHECK(lc > lp);
            }
        }
    }

    /* ② next/previous 在 POSIX 段：与 Qt 探针同值
     *    （probe：next(1900000000000)=1919916000000 EST、
     *      prev(1900000000000)=1899356400000 EDT）。 */
    {
        XTimeZoneOffsetData d = XTimeZone_nextTransition(&tz, 1900000000000LL);
        XQ_CHECK(d.m_isValid);
        XQ_EQ_I64(d.m_atUtcMs, 1919916000000LL);
        XQ_EQ_I64(d.m_offsetFromUtc, -18000);
        XQ_EQ_STR(d.m_abbreviation, "EST");
    }
    {
        XTimeZoneOffsetData d = XTimeZone_previousTransition(&tz, 1900000000000LL);
        XQ_CHECK(d.m_isValid);
        XQ_EQ_I64(d.m_atUtcMs, 1899356400000LL);
        XQ_EQ_I64(d.m_offsetFromUtc, -14400);
        XQ_EQ_STR(d.m_abbreviation, "EDT");
    }

    /* ③ 表内区间仍走 TZif 表（不触发 POSIX 外推）：夹具 4 条。 */
    XQ_EQ_I64(XTimeZone_transitions(&tz, 0, 2000000000000LL, list, 32),
              XTZ_FX_TIMECNT);

    XTimeZone_release(&tz);
    XDeviceFile_remove(&path, XRemoveMode_Permanent, NULL);
    XClassDeinit((XClass*)&path);

    /* ④ 真实 IANA 时区（系统 zoneinfo 存在时）：America/New_York 的
     *    TZif 表止于 2037 ⇒ 2038 年起走 POSIX 规则外推，期望值取自
     *    **本机 Qt 6.8.0 探针**（QTimeZone("America/New_York")
     *    .transitions(2038-01-01, 2041-01-01)）。 */
    {
        XTimeZone ny = XTimeZone_createIana("America/New_York");
        if (XTimeZone_isValid(&ny)) {
            static const XtzPosixExp kNy2038[] = {
                { 2152162800000LL, -14400, -18000, 3600, "EDT" },
                { 2172722400000LL, -18000, -18000,    0, "EST" },
                { 2183612400000LL, -14400, -18000, 3600, "EDT" },
                { 2204172000000LL, -18000, -18000,    0, "EST" },
                { 2215062000000LL, -14400, -18000, 3600, "EDT" },
                { 2235621600000LL, -18000, -18000,    0, "EST" }
            };
            int m = (int)(sizeof(kNy2038) / sizeof(kNy2038[0]));
            n = XTimeZone_transitions(&ny, 2145916800000LL, 2240611200000LL,
                                      list, 32);
            XQ_EQ_I64(n, m);
            if (n == m) {
                for (i = 0; i < n; ++i) {
                    XQ_EQ_I64(list[i].m_atUtcMs, kNy2038[i].m_atUtcMs);
                    XQ_EQ_I64(list[i].m_offsetFromUtc, kNy2038[i].m_offset);
                    XQ_EQ_I64(list[i].m_standardTimeOffset, kNy2038[i].m_std);
                    XQ_EQ_I64(list[i].m_daylightTimeOffset, kNy2038[i].m_dst);
                    XQ_EQ_STR(list[i].m_abbreviation, kNy2038[i].m_abbr);
                }
            }
            /* next/previous 在 POSIX 段（Qt 探针同值）。 */
            {
                XTimeZoneOffsetData d = XTimeZone_nextTransition(&ny,
                                                                2160000000000LL);
                XQ_CHECK(d.m_isValid);
                XQ_EQ_I64(d.m_atUtcMs, 2172722400000LL);
                XQ_EQ_STR(d.m_abbreviation, "EST");
            }
            {
                XTimeZoneOffsetData d = XTimeZone_previousTransition(&ny,
                                                                    2160000000000LL);
                XQ_CHECK(d.m_isValid);
                XQ_EQ_I64(d.m_atUtcMs, 2152162800000LL);
                XQ_EQ_STR(d.m_abbreviation, "EDT");
            }
        }
        XTimeZone_release(&ny);
    }
}

/* ==================== XTimeZone：TZ 裸 POSIX 规则串（B10a） ====================
 * XTimeZone_createSystemLocal 此前只认 TZif 文件/IANA id；zoneinfo 里没有
 * 同名文件时直接回落 /etc/localtime。Qt 6.8 的口径是：openZoneInfo 失败后
 * 调 validatePosixRule(ianaId)，合法则把整串当 POSIX 规则
 * （qtimezoneprivate_tz.cpp:790-806 findEntry；:596-640 validatePosixRule；
 * :410-446 calculatePosixDate 的 M/J/n 三形态；:644-760
 * calculatePosixTransitions）。本用例锁最小真子集：
 *   ① "std offset"（无 DST，如 CST-8）；
 *   ② "std offset dst [offset],start[/time],end[/time]"，
 *      start/end ∈ {Jn, n, Mm.w.d}。
 * 期望值两套独立 oracle：
 *   - glibc 实测：`TZ=CST-8 date +%z` = +0800（POSIX 计西向，规则字段 -8 表示
 *     UTC+8）；`TZ=EST5EDT,M3.2.0/2,M11.1.0/2 date -d 2024-01-15/07-15` =
 *     -0500/-0400；`TZ=AAA3BBB,J60/2,J300/2`（2023 非闰年）换相在
 *     03-01T05:00Z / 10-27T04:00Z；`TZ=AAA3BBB,60/2,300/2`（n 计 2/29）在
 *     非闰年为 03-02T05:00Z / 10-28T04:00Z。
 *   - 本机 Qt 6.8.0 探针 QTimeZone(<rule>)：CST-8 → id="CST-8"、abbr=CST、
 *     offsetFromUtc=28800；EST5EDT 规则 → 冬 -18000 EST / 夏 -14400 EDT；
 *     J60 规则 2023-01-15 起的 nextTransition=03-01T05:00Z、next2=10-27T04:00Z。
 * 用例**自存/恢复 TZ**（运行器可能先跑首遍再跑复核遍）。
 * 【口径注解】任务书写「TZ=CST-8 偏移 -8h」——这里的 -8 是 POSIX `std offset`
 * 的**西向小时数符号**；offsetFromUtc 是 +8h（28800s）。Qt 探针与 glibc 一致，
 * 本用例按真实口径断言（并与 glibc `+0800` 互相印证）。 */
#if defined(_WIN32)
static int xtzr_tzSet(const char* name, const char* value)
{
    return _putenv_s(name, value);
}
static int xtzr_tzUnset(const char* name)
{
    return _putenv_s(name, "");
}
#else
static int xtzr_tzSet(const char* name, const char* value)
{
    return setenv(name, value, 1);
}
static int xtzr_tzUnset(const char* name)
{
    return unsetenv(name);
}
#endif

typedef struct XtzrTzSave
{
    int had;
    char value[512];
} XtzrTzSave;

static void xtzr_tzSave(XtzrTzSave* s)
{
    const char* v;
    if (!s) return;
    s->had = 0;
    s->value[0] = '\0';
    v = getenv("TZ");
    if (v) {
        s->had = 1;
        XSnprintf(s->value, sizeof(s->value), "%s", v);
    }
}

static void xtzr_tzRestore(const XtzrTzSave* s)
{
    if (!s) return;
    if (s->had) xtzr_tzSet("TZ", s->value);
    else xtzr_tzUnset("TZ");
}

/** @brief 取 abbreviation 文本（内部创建 XString，立即复制后释放）。 */
static const char* xtzr_abbr(const XTimeZone* tz, int64_t atUtcMs,
                             char* buf, size_t cap)
{
    XString* s = XTimeZone_abbreviation(tz, atUtcMs);
    const char* utf8 = s ? XString_toUtf8(s) : NULL;
    buf[0] = '\0';
    if (utf8) {
        size_t n = XStrlen(utf8);
        if (n >= cap) n = cap - 1;
        XMemcpy(buf, utf8, n);
        buf[n] = '\0';
    }
    if (s) XClassDelete((XClass*)s);
    return buf;
}

/** @brief 断言某时刻的偏移四元组 + 缩写（tag 用于定位）。 */
static void xtzr_expect(const XTimeZone* tz, int64_t atUtcMs, int wantOff,
                        int wantStd, int wantDst, bool wantIsDst,
                        const char* wantAbbr, const char* tag)
{
    char abbr[32];
    XQ_CHECK_MSG(XTimeZone_isValid(tz), "%s: zone must be valid", tag);
    if (!XTimeZone_isValid(tz)) return;
    XQ_CHECK_MSG(XTimeZone_offsetFromUtc(tz, atUtcMs) == wantOff,
                 "%s @%lld: offset got=%d want=%d", tag, (long long)atUtcMs,
                 XTimeZone_offsetFromUtc(tz, atUtcMs), wantOff);
    XQ_CHECK_MSG(XTimeZone_standardTimeOffset(tz, atUtcMs) == wantStd,
                 "%s @%lld: std got=%d want=%d", tag, (long long)atUtcMs,
                 XTimeZone_standardTimeOffset(tz, atUtcMs), wantStd);
    XQ_CHECK_MSG(XTimeZone_daylightTimeOffset(tz, atUtcMs) == wantDst,
                 "%s @%lld: dst got=%d want=%d", tag, (long long)atUtcMs,
                 XTimeZone_daylightTimeOffset(tz, atUtcMs), wantDst);
    XQ_CHECK_MSG(XTimeZone_isDaylightTime(tz, atUtcMs) == wantIsDst,
                 "%s @%lld: isDst got=%d want=%d", tag, (long long)atUtcMs,
                 (int)XTimeZone_isDaylightTime(tz, atUtcMs), (int)wantIsDst);
    XQ_CHECK_MSG(XStrcmp(xtzr_abbr(tz, atUtcMs, abbr, sizeof(abbr)), wantAbbr) == 0,
                 "%s @%lld: abbr got=%s want=%s", tag, (long long)atUtcMs,
                 abbr, wantAbbr);
}

XQ_TEST(XTimeZone, SystemLocalPosixRule)
{
    XtzrTzSave saved;
    const int64_t kWinter = 1705320000000LL; /* 2024-01-15T12:00Z */
    const int64_t kSummer = 1721044800000LL; /* 2024-07-15T12:00Z */

    xtzr_tzSave(&saved);

    /* ---------- ① TZ=CST-8：无 DST，固定偏移（POSIX 字段 -8 ⇒ UTC+8） ---------- */
    XQ_CHECK_MSG(xtzr_tzSet("TZ", "CST-8") == 0, "setenv TZ=CST-8 failed");
    {
        XTimeZone tz = XTimeZone_createSystemLocal();
        xtzr_expect(&tz, kWinter, 28800, 28800, 0, false, "CST", "TZ=CST-8 winter");
        xtzr_expect(&tz, kSummer, 28800, 28800, 0, false, "CST", "TZ=CST-8 summer");
        /* id = 规则原文（Qt 探针 QTimeZone("CST-8").id()=="CST-8"）。 */
        XQ_CHECK_MSG(XTimeZone_id(&tz) != NULL && XStrcmp(XTimeZone_id(&tz), "CST-8") == 0,
                     "TZ=CST-8 id got=%s want=CST-8",
                     XTimeZone_id(&tz) ? XTimeZone_id(&tz) : "(null)");
        /* 无 DST 规则（Qt 探针 hasDaylightTime()==0；hasTransitions 在 TZ 后端
         * 恒 true，见 qtimezoneprivate_tz.cpp:1183-1186）。 */
        XQ_CHECK(XTimeZone_isDaylightTime(&tz, kSummer) == false);
        XQ_CHECK(XTimeZone_hasTransitions(&tz) == true);
        XTimeZone_release(&tz);
    }

    /* ---------- ② TZ=EST5EDT,M3.2.0/2,M11.1.0/2：M 型日期规则 ---------- */
    XQ_CHECK_MSG(xtzr_tzSet("TZ", "EST5EDT,M3.2.0/2,M11.1.0/2") == 0,
                 "setenv TZ=EST5EDT rule failed");
    {
        XTimeZone tz = XTimeZone_createSystemLocal();
        xtzr_expect(&tz, kWinter, -18000, -18000, 0, false, "EST", "EST5EDT winter");
        xtzr_expect(&tz, kSummer, -14400, -18000, 3600, true, "EDT", "EST5EDT summer");
        XQ_CHECK_MSG(XTimeZone_id(&tz) != NULL &&
                     XStrcmp(XTimeZone_id(&tz), "EST5EDT,M3.2.0/2,M11.1.0/2") == 0,
                     "EST5EDT rule id got=%s want=rule",
                     XTimeZone_id(&tz) ? XTimeZone_id(&tz) : "(null)");
        /* 换相点（Qt 6.8 探针 + glibc 同值）：2023-03-12T07:00Z / 2022-11-06T06:00Z。 */
        {
            XTimeZoneOffsetData d = XTimeZone_nextTransition(&tz, 1673784000000LL);
            XQ_CHECK(d.m_isValid);
            XQ_EQ_I64(d.m_atUtcMs, 1678604400000LL);
            XQ_EQ_I64(d.m_offsetFromUtc, -14400);
            XQ_EQ_STR(d.m_abbreviation, "EDT");
        }
        {
            XTimeZoneOffsetData d = XTimeZone_previousTransition(&tz, 1673784000000LL);
            XQ_CHECK(d.m_isValid);
            XQ_EQ_I64(d.m_atUtcMs, 1667714400000LL);
            XQ_EQ_I64(d.m_offsetFromUtc, -18000);
            XQ_EQ_STR(d.m_abbreviation, "EST");
        }
        XTimeZone_release(&tz);
    }

    /* ---------- ③ start/end 的 Jn / n 形态（Qt calculatePosixDate 分支） ----------
     * J60 = 3 月 1 日（不计 2/29；闰年和平年同一天）；n=60 = 1 月 1 日起第 60 天
     * （计 2/29；非闰年即 3 月 2 日）。2023 年（非闰）两者换相点相差一天，
     * 正好把「J 不计闰日 / n 计闰日」的语义锁死。 */
    XQ_CHECK_MSG(xtzr_tzSet("TZ", "AAA3BBB,J60/2,J300/2") == 0,
                 "setenv TZ=AAA3BBB,J60 rule failed");
    {
        XTimeZone tz = XTimeZone_createSystemLocal();
        xtzr_expect(&tz, kWinter, -10800, -10800, 0, false, "AAA", "J60 winter");
        xtzr_expect(&tz, kSummer, -7200, -10800, 3600, true, "BBB", "J60 summer");
        {
            XTimeZoneOffsetData d = XTimeZone_nextTransition(&tz, 1673784000000LL);
            XQ_CHECK(d.m_isValid);
            XQ_EQ_I64(d.m_atUtcMs, 1677646800000LL); /* 2023-03-01T05:00Z */
            XQ_EQ_I64(d.m_offsetFromUtc, -7200);
            XQ_EQ_STR(d.m_abbreviation, "BBB");
        }
        {
            XTimeZoneOffsetData d = XTimeZone_nextTransition(&tz, 1677646800000LL);
            XQ_CHECK(d.m_isValid);
            XQ_EQ_I64(d.m_atUtcMs, 1698379200000LL); /* 2023-10-27T04:00Z */
            XQ_EQ_I64(d.m_offsetFromUtc, -10800);
            XQ_EQ_STR(d.m_abbreviation, "AAA");
        }
        XTimeZone_release(&tz);
    }
    XQ_CHECK_MSG(xtzr_tzSet("TZ", "AAA3BBB,60/2,300/2") == 0,
                 "setenv TZ=AAA3BBB,60 rule failed");
    {
        XTimeZone tz = XTimeZone_createSystemLocal();
        xtzr_expect(&tz, kWinter, -10800, -10800, 0, false, "AAA", "n60 winter");
        xtzr_expect(&tz, kSummer, -7200, -10800, 3600, true, "BBB", "n60 summer");
        {
            XTimeZoneOffsetData d = XTimeZone_nextTransition(&tz, 1673784000000LL);
            XQ_CHECK(d.m_isValid);
            XQ_EQ_I64(d.m_atUtcMs, 1677733200000LL); /* 2023-03-02T05:00Z（计 2/29） */
            XQ_EQ_I64(d.m_offsetFromUtc, -7200);
            XQ_EQ_STR(d.m_abbreviation, "BBB");
        }
        XTimeZone_release(&tz);
    }
    /* 闰年交叉验证（Qt 6.8 探针 + glibc 同值）：
     *   n=59 在 2024（闰）落在 02-29T05:00Z（**计 2/29**）；
     *   J=59 在 2024 仍落在 02-28T05:00Z（**不计 2/29**）。
     * 两者在闰年相差一天，进一步锁死 J/n 的闰日语义。 */
    XQ_CHECK_MSG(xtzr_tzSet("TZ", "AAA3BBB,59/2,300/2") == 0,
                 "setenv TZ=AAA3BBB,59 rule failed");
    {
        XTimeZone tz = XTimeZone_createSystemLocal();
        XTimeZoneOffsetData d = XTimeZone_nextTransition(&tz, kWinter);
        XQ_CHECK(d.m_isValid);
        XQ_EQ_I64(d.m_atUtcMs, 1709182800000LL); /* 2024-02-29T05:00Z */
        XQ_EQ_I64(d.m_offsetFromUtc, -7200);
        XQ_EQ_STR(d.m_abbreviation, "BBB");
        XTimeZone_release(&tz);
    }
    XQ_CHECK_MSG(xtzr_tzSet("TZ", "AAA3BBB,J59/2,J300/2") == 0,
                 "setenv TZ=AAA3BBB,J59 rule failed");
    {
        XTimeZone tz = XTimeZone_createSystemLocal();
        XTimeZoneOffsetData d = XTimeZone_nextTransition(&tz, kWinter);
        XQ_CHECK(d.m_isValid);
        XQ_EQ_I64(d.m_atUtcMs, 1709096400000LL); /* 2024-02-28T05:00Z */
        XQ_EQ_I64(d.m_offsetFromUtc, -7200);
        XQ_EQ_STR(d.m_abbreviation, "BBB");
        XTimeZone_release(&tz);
    }

    /* ---------- ④ TZ=garbage：fail-closed 回落既有 /etc/localtime 路径 ----------
     * 要求：不崩；**不静默变 UTC**。诚实口径：若本机 /etc/localtime 本身就是
     * UTC（或不存在 ⇒ fail-closed 无效），「不等于 UTC」无从成立 ⇒ 据实断言
     * 回落路径的既有结果（与直接解析 /etc/localtime 同值）。 */
    XQ_CHECK_MSG(xtzr_tzSet("TZ", "garbage") == 0, "setenv TZ=garbage failed");
    {
        XTimeZone sys = XTimeZone_createSystemLocal();
        XTimeZone direct = XTimeZone_createIanaPath("/etc/localtime");
        if (XTimeZone_isValid(&direct)) {
            int directWinter = XTimeZone_offsetFromUtc(&direct, kWinter);
            XQ_CHECK_MSG(XTimeZone_isValid(&sys),
                         "TZ=garbage must fall back to /etc/localtime");
            XQ_CHECK_MSG(XTimeZone_offsetFromUtc(&sys, kWinter) == directWinter &&
                         XTimeZone_offsetFromUtc(&sys, kSummer) ==
                             XTimeZone_offsetFromUtc(&direct, kSummer),
                         "TZ=garbage fallback differs from direct /etc/localtime");
            /* 只有当系统时区本身非 UTC 时才要求「不等于 UTC」（否则据实）。 */
            if (directWinter != 0) {
                XQ_CHECK_MSG(XTimeZone_offsetFromUtc(&sys, kWinter) != 0,
                             "TZ=garbage must not silently become UTC "
                             "(system local is not UTC)");
            } else {
                XQ_CHECK_MSG(true,
                             "[skip] /etc/localtime is UTC; fallback==UTC is truthful");
            }
            /* 不能被当成名叫 "garbage" 的 POSIX 规则（零偏移的伪成功）。 */
            XQ_CHECK_MSG(XTimeZone_id(&sys) == NULL ||
                         XStrcmp(XTimeZone_id(&sys), "garbage") != 0,
                         "TZ=garbage must not be accepted as a POSIX rule");
        } else {
            /* 本机连 /etc/localtime 都没有：既有路径就是 invalid（fail-closed），
             * 同样不许伪造「有效 UTC」。 */
            XQ_CHECK_MSG(!XTimeZone_isValid(&sys),
                         "TZ=garbage with no /etc/localtime must be invalid "
                         "(fail-closed, not a fabricated UTC)");
        }
        XTimeZone_release(&sys);
        XTimeZone_release(&direct);
    }

    xtzr_tzRestore(&saved);
}

/* ==================== ③ displayFormat 't'（XDateTimeEdit） ==================== */

#if XGUI_ON && XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON

/** @brief 取编辑框当前文本（借用指针，仅在本次调用内有效）。 */
static const char* xdt_textOf(XDateTimeEdit* e, char* buf, size_t cap)
{
    XLineEdit* le = XAbstractSpinBox_lineEdit((XAbstractSpinBox*)e);
    const char* t = le ? XLineEdit_text(le) : NULL;
    buf[0] = '\0';
    if (t) {
        size_t n = XStrlen(t);
        if (n >= cap) n = cap - 1;
        XMemcpy(buf, t, n);
        buf[n] = '\0';
    }
    return buf;
}

/** @brief 控件当前值在**当前时区**下的 UTC 瞬时（毫秒）。
 *  @details 「换区不换瞬时」的判定量：两个时区的墙上钟不同，各自折回 UTC
 *           必须逐毫秒相同（与本库 setTimeZone 的两步换算同源）。 */
static int64_t xdt_instantOf(XDateTimeEdit* e)
{
    const XTimeZone* tz = XDateTimeEdit_timeZone(e);
    return XTimeZone_localMsToUtcMs(
        tz, XDateTime_toMSecsSinceEpoch(XDateTimeEdit_dateTime(e)));
}

XQ_TEST(XDateTimeEdit, TimeZoneSection)
{
    XDateTimeEdit* e = XDateTimeEdit_create(NULL, 0);
    XDateTime dt;
    int64_t instant0;
    char buf[128];
    char tzSaved[128];
    int tzHad = 0;
    XQ_REQUIRE(e != NULL);
    /* 〔2026-12-04 Batch7〕LocalTime 已接系统时区后端：本用例的默认范围/
     * 默认值基线按 UTC 档书写（e2/e3 在构造期用默认 LocalTime 解释默认
     * 范围）⇒ 全程钉 TZ=UTC，退出恢复，结果不依赖运行机器。 */
    {
        const char* v = getenv("TZ");
        if (v) {
            size_t n = XStrlen(v);
            if (n >= sizeof(tzSaved)) n = sizeof(tzSaved) - 1;
            XMemcpy(tzSaved, v, n);
            tzSaved[n] = '\0';
            tzHad = 1;
        }
        xtzr_tzSet("TZ", "UTC");
    }

    /* 值固定为 2024-01-15 12:00:00.000（与 Qt 探针同值）。〔2026-12-04
     * Batch7 订正〕默认时区是无效 QTimeZone()=LocalTime，本库现按**系统本地
     * 时区**解释（TZ/​/etc/localtime，Qt 同语义）⇒ 必须**先显式落 UTC 再
     * setDateTime**，否则 12:00 会按本机时区折算、结果依赖运行环境 TZ。
     * 本用例的「旧时区」因此钉成 UTC，结果与系统时区无关。 */
    XDate_setDate(&dt.m_date, 2024, 1, 15);
    XTime_setHMS(&dt.m_time, 12, 0, 0, 0);
    {
        XTimeZone utc0 = XTimeZone_createUtc();
        XDateTimeEdit_setTimeZone(e, &utc0);
        XDateTimeEdit_setDateTime(e, &dt);
        instant0 = xdt_instantOf(e);
        XQ_EQ_I64(instant0, 1705320000000LL); /* 2024-01-15T12:00:00Z */
        XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm t");
        XQ_EQ_STR(xdt_textOf(e, buf, sizeof(buf)), "2024-01-15 12:00 UTC");
    }

    /* --- 固定偏移 +08:00：**瞬时重表达**（12:00Z → 20:00+08），四档后缀
     *     期望串取自 Qt 探针（UTC+08:00 / +0800 / +08:00 / UTC+08:00）。 --- */
    {
        XTimeZone off = XTimeZone_createOffset(8 * 3600);
        XDateTimeEdit_setTimeZone(e, &off); /* 旧区 = 上面的 UTC */
        XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm t");
        XQ_EQ_STR(xdt_textOf(e, buf, sizeof(buf)), "2024-01-15 20:00 UTC+08:00");
        XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm tt");
        XQ_EQ_STR(xdt_textOf(e, buf, sizeof(buf)), "2024-01-15 20:00 +0800");
        XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm ttt");
        XQ_EQ_STR(xdt_textOf(e, buf, sizeof(buf)), "2024-01-15 20:00 +08:00");
        XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm tttt");
        XQ_EQ_STR(xdt_textOf(e, buf, sizeof(buf)), "2024-01-15 20:00 UTC+08:00");
        /* 切换前后瞬时不变（固定偏移）。 */
        XQ_EQ_I64(xdt_instantOf(e), instant0);
    }

    /* --- UTC 时区：Short/Default/Long="UTC"、Offset="UTC+00:00"；
     *     20:00+08 折回 12:00Z（瞬时不变）。 --- */
    {
        XTimeZone utc = XTimeZone_createUtc();
        XDateTimeEdit_setTimeZone(e, &utc);
        XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm t");
        XQ_EQ_STR(xdt_textOf(e, buf, sizeof(buf)), "2024-01-15 12:00 UTC");
        XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm ttt");
        XQ_EQ_STR(xdt_textOf(e, buf, sizeof(buf)), "2024-01-15 12:00 +00:00");
        XQ_EQ_I64(xdt_instantOf(e), instant0);
    }

    /* --- IANA 时区（存在 zoneinfo 时）：EST / -0500 / -05:00 ---
     * 12:00Z 在 New_York 冬令时（-05:00）= 07:00 EST（Qt 同瞬时同值）。 */
    {
        XTimeZone ny = XTimeZone_createIana("America/New_York");
        if (XTimeZone_isValid(&ny)) {
            XDateTimeEdit_setTimeZone(e, &ny); /* 旧区 = 上面的 UTC */
            XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm t");
            XQ_EQ_STR(xdt_textOf(e, buf, sizeof(buf)), "2024-01-15 07:00 EST");
            XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm tt");
            XQ_EQ_STR(xdt_textOf(e, buf, sizeof(buf)), "2024-01-15 07:00 -0500");
            XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm ttt");
            XQ_EQ_STR(xdt_textOf(e, buf, sizeof(buf)), "2024-01-15 07:00 -05:00");
            /* tttt：CLDR 长名不可得 ⇒ 近似=时区 ID（非空且含 ID）。 */
            XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm tttt");
            {
                const char* txt = xdt_textOf(e, buf, sizeof(buf));
                const char* id = XTimeZone_id(&ny);
                XQ_CHECK_MSG(txt && txt[0] != '\0',
                             "tttt section must render non-empty");
                XQ_CHECK_MSG(id && txt && strstr(txt, id) != NULL,
                             "tttt section must contain id=[%s] got=[%s]",
                             id ? id : "(null)", txt ? txt : "(null)");
            }
            /* 切换前后瞬时不变（IANA）。 */
            XQ_EQ_I64(xdt_instantOf(e), instant0);
            /* 环回：IANA → 固定偏移 +08:00 ⇒ 20:00，瞬时仍不变。 */
            {
                XTimeZone off = XTimeZone_createOffset(8 * 3600);
                XDateTimeEdit_setTimeZone(e, &off);
                XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm ttt");
                XQ_EQ_STR(xdt_textOf(e, buf, sizeof(buf)),
                          "2024-01-15 20:00 +08:00");
                XQ_EQ_I64(xdt_instantOf(e), instant0);
            }
        }
        XTimeZone_release(&ny);
    }

    /* --- IANA 夏令时口径：+08:00 的 2024-07-15 12:00（= 04:00Z）换
     *     New_York = 00:00 EDT（-04:00，夏令时生效）⇒ 瞬时不变。 --- */
    {
        XTimeZone ny = XTimeZone_createIana("America/New_York");
        if (XTimeZone_isValid(&ny)) {
            XTimeZone off = XTimeZone_createOffset(8 * 3600);
            XDateTimeEdit_setTimeZone(e, &off);
            XDate_setDate(&dt.m_date, 2024, 7, 15);
            XTime_setHMS(&dt.m_time, 12, 0, 0, 0);
            XDateTimeEdit_setDateTime(e, &dt); /* 墙上钟 12:00+08 */
            XQ_EQ_I64(xdt_instantOf(e), 1721016000000LL); /* 04:00Z */
            XDateTimeEdit_setTimeZone(e, &ny);
            XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm t");
            XQ_EQ_STR(xdt_textOf(e, buf, sizeof(buf)), "2024-07-15 00:00 EDT");
            XQ_EQ_I64(xdt_instantOf(e), 1721016000000LL);
        }
        XTimeZone_release(&ny);
    }

    /* --- minimum/maximum 同法换算 + 9999 年界饱和（有界偏差） ---
     * 默认范围 [1752-09-14 00:00, 9999-12-31 23:59:59.999]（UTC 档）。
     * Qt 换 +08:00 时上界会越到公元 10000 年（10000-01-01 07:59:59.999）；
     * 本库饱和到 9999-12-31 23:59:59.999 ⇒ 断言「绝不出现 10000 年」。 */
    {
        XDateTimeEdit* e2 = XDateTimeEdit_create(NULL, 0);
        XTimeZone off = XTimeZone_createOffset(8 * 3600);
        XTimeZone utc = XTimeZone_createUtc();
        XTimeZone west = XTimeZone_createOffset(-5 * 3600);
        XTimeZone east14 = XTimeZone_createOffset(14 * 3600);
        const XDateTime* mn;
        const XDateTime* mx;
        XQ_REQUIRE(e2 != NULL);
        XDateTimeEdit_setTimeZone(e2, &off);
        mn = XDateTimeEdit_minimumDateTime(e2);
        mx = XDateTimeEdit_maximumDateTime(e2);
        /* 下界同法换算：1752-09-14 00:00Z → 08:00+08（同日）。 */
        XQ_EQ_I64(XDate_year(&mn->m_date), 1752);
        XQ_EQ_I64(XDate_month(&mn->m_date), 9);
        XQ_EQ_I64(XDate_day(&mn->m_date), 14);
        XQ_EQ_I64(XTime_hour(&mn->m_time), 8);
        XQ_EQ_I64(XTime_minute(&mn->m_time), 0);
        /* 上界饱和：9999-12-31 23:59:59.999（不是 10000-01-01）。 */
        XQ_EQ_I64(XDate_year(&mx->m_date), 9999);
        XQ_EQ_I64(XDate_month(&mx->m_date), 12);
        XQ_EQ_I64(XDate_day(&mx->m_date), 31);
        XQ_EQ_I64(XTime_hour(&mx->m_time), 23);
        XQ_EQ_I64(XTime_minute(&mx->m_time), 59);
        XQ_EQ_I64(XTime_second(&mx->m_time), 59);
        XQ_EQ_I64(XTime_msec(&mx->m_time), 999);
        /* 饱和后折回 / 再换极端偏移：允许按偏移量漂移（有界），但年
         * 恒为 9999（绝不产出公元 10000）。 */
        XDateTimeEdit_setTimeZone(e2, &utc);
        XQ_EQ_I64(XDate_year(&XDateTimeEdit_maximumDateTime(e2)->m_date), 9999);
        XDateTimeEdit_setTimeZone(e2, &west);
        XQ_EQ_I64(XDate_year(&XDateTimeEdit_maximumDateTime(e2)->m_date), 9999);
        XDateTimeEdit_setTimeZone(e2, &east14);
        XQ_EQ_I64(XDate_year(&XDateTimeEdit_maximumDateTime(e2)->m_date), 9999);
        XClassDelete((XClass*)e2);
    }

    /* --- 纯时间护栏（Qt updateTimeZone 尾段）：无日期段时换区会让
     *     00:00:00→01:00:00、23:59:59→00:59:59 ⇒ 时间范围倒置 ⇒ 重置为
     *     当前值当日 00:00:00.000/23:59:59.999。 --- */
    {
        XDateTimeEdit* e3 = XDateTimeEdit_create(NULL, 0);
        XTimeZone off = XTimeZone_createOffset(8 * 3600);
        XTimeZone utc = XTimeZone_createUtc();
        XTime tmin;
        XTime tmax;
        const XDateTime* mn;
        XQ_REQUIRE(e3 != NULL);
        XDateTimeEdit_setDisplayFormat(e3, "HH:mm:ss"); /* 无日期段 */
        XDate_setDate(&dt.m_date, 2024, 1, 15);
        XTime_setHMS(&dt.m_time, 12, 0, 0, 0);
        XDateTimeEdit_setDateTime(e3, &dt);
        /* 12:00（UTC 档）→ +08:00：值 20:00；范围 08:00..次日 07:59:59.999
         * ⇒ 倒置 ⇒ 护栏复位为 value 当日全天。 */
        XDateTimeEdit_setTimeZone(e3, &off);
        XQ_EQ_STR(xdt_textOf(e3, buf, sizeof(buf)), "20:00:00");
        tmin = XDateTimeEdit_minimumTime(e3);
        tmax = XDateTimeEdit_maximumTime(e3);
        XQ_EQ_I64(XTime_hour(&tmin), 0);
        XQ_EQ_I64(XTime_minute(&tmin), 0);
        XQ_EQ_I64(XTime_second(&tmin), 0);
        XQ_EQ_I64(XTime_msec(&tmin), 0);
        XQ_EQ_I64(XTime_hour(&tmax), 23);
        XQ_EQ_I64(XTime_minute(&tmax), 59);
        XQ_EQ_I64(XTime_second(&tmax), 59);
        XQ_EQ_I64(XTime_msec(&tmax), 999);
        /* 复位到「换区后值的日期」= 2024-01-15。 */
        mn = XDateTimeEdit_minimumDateTime(e3);
        XQ_EQ_I64(XDate_year(&mn->m_date), 2024);
        XQ_EQ_I64(XDate_month(&mn->m_date), 1);
        XQ_EQ_I64(XDate_day(&mn->m_date), 15);
        /* 值瞬时不变（20:00+08 = 12:00Z）。 */
        XQ_EQ_I64(xdt_instantOf(e3), 1705320000000LL);
        /* 再换回 UTC：范围又倒置（16:00 >= 15:59:59.999）⇒ 护栏再次
         * 复位，值回 12:00，瞬时仍不变。 */
        XDateTimeEdit_setTimeZone(e3, &utc);
        XQ_EQ_STR(xdt_textOf(e3, buf, sizeof(buf)), "12:00:00");
        tmin = XDateTimeEdit_minimumTime(e3);
        tmax = XDateTimeEdit_maximumTime(e3);
        XQ_EQ_I64(XTime_hour(&tmin), 0);
        XQ_EQ_I64(XTime_hour(&tmax), 23);
        XQ_EQ_I64(XTime_msec(&tmax), 999);
        XQ_EQ_I64(xdt_instantOf(e3), 1705320000000LL);
        XClassDelete((XClass*)e3);
    }

    /* --- 段语义（对标 Qt）：时区段计入 sectionCount，但公开 Section
     *     枚举里没有对应项 ⇒ sectionAt 回落 NoSection。 --- */
    {
        XDateTimeEdit_setDisplayFormat(e, "yyyy-MM-dd HH:mm t");
        XQ_EQ_I64(XDateTimeEdit_sectionCount(e), 6);
        XQ_EQ_I64(XDateTimeEdit_sectionAt(e, 5),
                  (int)XDateTimeEditSection_NoSection);
        /* 公开分段掩码不含时区位（Qt convertSections 不映射时区段）。 */
        XQ_CHECK((XDateTimeEdit_displayedSections(e) &
                  (int)XDateTimeEditSection_YearSection) != 0);
        XQ_CHECK((XDateTimeEdit_displayedSections(e) & 0x00040) == 0);
    }

    if (tzHad) xtzr_tzSet("TZ", tzSaved);
    else xtzr_tzUnset("TZ");
    XClassDelete((XClass*)e);
}

#endif /* XGUI_ON && XWIDGET_ON && XABSTRACTSPINBOX_ON && XDATETIMEEDIT_ON */

/* ==================== ④ 非公历网格（XCalendarWidget） ==================== */

#if XGUI_ON && XWIDGET_ON && XCALENDARWIDGET_ON

/** @brief 6×7 网格文本期望表（行优先，NULL 结尾）。 */
typedef struct XcalGridExp
{
    const char* m_cell[6][7];
} XcalGridExp;

/* Qt 6.8.0 offscreen 探针实测（QCalendarModel 的 Qt::DisplayRole，即
 * cellText；行 = Qt 模型的日期行 1..6，本库网格行 0..5 一一对应——
 * 这两页的「月初」都不在首列，Qt 的 MinimumDayOffset 不触发整月下移，
 * 故两套网格逐格同形）。 */
static const XcalGridExp kJulian2021_12 = {
    { { "30", "1", "2", "3", "4", "5", "6" },
      { "7", "8", "9", "10", "11", "12", "13" },
      { "14", "15", "16", "17", "18", "19", "20" },
      { "21", "22", "23", "24", "25", "26", "27" },
      { "28", "29", "30", "31", "1", "2", "3" },
      { "4", "5", "6", "7", "8", "9", "10" } }
};
static const XcalGridExp kIslamic1445_12 = {
    { { "26", "27", "28", "29", "30", "1", "2" },
      { "3", "4", "5", "6", "7", "8", "9" },
      { "10", "11", "12", "13", "14", "15", "16" },
      { "17", "18", "19", "20", "21", "22", "23" },
      { "24", "25", "26", "27", "28", "29", "30" },
      { "1", "2", "3", "4", "5", "6", "7" } }
};

/** @brief 逐格对拍网格文本。 */
static void xcw_checkGrid(XCalendarWidget* w, const XcalGridExp* exp,
                          const char* tag)
{
    int r, c;
    for (r = 0; r < 6; ++r) {
        for (c = 0; c < 7; ++c) {
            XString* s = XCalendarWidget_cellText(w, r, c);
            const char* got = s ? XString_toUtf8(s) : NULL;
            XQ_CHECK_MSG(got != NULL && strcmp(got, exp->m_cell[r][c]) == 0,
                         "%s cell(%d,%d) got=[%s] want=[%s]",
                         tag, r, c, got ? got : "(null)",
                         exp->m_cell[r][c]);
            if (s) XClassDelete((XClass*)s);
        }
    }
}

XQ_TEST(XCalendarWidget, NonGregorianGrid)
{
    XCalendarWidget* w = XCalendarWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);

    /* --- 儒略历 2021-12：网格按儒略历排（Qt 探针逐格对拍） --- */
    {
        XCalendar jul = XCalendar_create_system((int)XCalendarSystem_Julian);
        XDate first;
        XDate d;
        XCalendarWidget_setCalendar(w, &jul);
        XCalendarWidget_setCurrentPage(w, 2021, 12);
        XQ_EQ_I64(XCalendarWidget_yearShown(w), 2021);
        XQ_EQ_I64(XCalendarWidget_monthShown(w), 12);
        xcw_checkGrid(w, &kJulian2021_12, "julian-2021-12");

        /* 首日：2021-12 的 1 日落在哪一格（儒略历下 1 日是周二 ⇒ 列 1）。
         * 首日格 = 月首日 + 偏移天；偏移天由「1 日所在列」决定。 */
        first = XCalendar_dateFromParts(&jul, 2021, 12, 1);
        XQ_CHECK(XDate_isValid(&first));
        /* 12 月共 31 天（儒略历） */
        XQ_EQ_I64(XCalendar_daysInMonth(&jul, 12, 2021), 31);
        /* 列 1（第 2 列，周二）的格即 1 日 */
        d = XCalendarWidget_dateAt(w, 0, 1);
        XQ_CHECK(XDate_isValid(&d));
        XQ_EQ_I64(XDate_toJulianDay(&d), XDate_toJulianDay(&first));
        /* 邻月格（列 0）= 儒略历 2021-11-30 */
        d = XCalendarWidget_dateAt(w, 0, 0);
        {
            XDate prev = XCalendar_dateFromParts(&jul, 2021, 11, 30);
            XQ_CHECK(XDate_isValid(&prev));
            XQ_EQ_I64(XDate_toJulianDay(&d), XDate_toJulianDay(&prev));
        }
        /* 末格（行 5 列 6）= 2022-01-10（儒略历） */
        d = XCalendarWidget_dateAt(w, 5, 6);
        {
            XDate next = XCalendar_dateFromParts(&jul, 2022, 1, 10);
            XQ_CHECK(XDate_isValid(&next));
            XQ_EQ_I64(XDate_toJulianDay(&d), XDate_toJulianDay(&next));
        }
    }

    /* --- 表格伊斯兰历 1445-12：网格按伊斯兰历排 --- */
    {
        XCalendar islamic =
            XCalendar_create_system((int)XCalendarSystem_IslamicCivil);
        XDate first;
        XCalendarWidget_setCalendar(w, &islamic);
        XCalendarWidget_setCurrentPage(w, 1445, 12);
        XQ_EQ_I64(XCalendarWidget_yearShown(w), 1445);
        XQ_EQ_I64(XCalendarWidget_monthShown(w), 12);
        xcw_checkGrid(w, &kIslamic1445_12, "islamic-1445-12");
        /* 1445 年是伊斯兰历闰年 ⇒ 12 月 30 天 */
        XQ_EQ_I64(XCalendar_daysInMonth(&islamic, 12, 1445), 30);
        /* 1 日落在列 5（周六） */
        first = XCalendar_dateFromParts(&islamic, 1445, 12, 1);
        XQ_CHECK(XDate_isValid(&first));
        {
            XDate d = XCalendarWidget_dateAt(w, 0, 5);
            XQ_EQ_I64(XDate_toJulianDay(&d), XDate_toJulianDay(&first));
        }
    }

    /* --- 换历法 ⇒ 显示页按新历法重算（对标 Qt QCalendarModel::setCalendar） --- */
    {
        XCalendar jul = XCalendar_create_system((int)XCalendarSystem_Julian);
        XDate g = XDate_create_date(2024, 1, 1);
        XCalendarWidget_setCalendar(w, &jul);
        XCalendarWidget_setSelectedDate(w, &g);
        /* 格里历 2024-01-01 = 儒略历 2023-12-19（Qt 探针：yearShown=2023
         * monthShown=12） */
        XQ_EQ_I64(XCalendarWidget_yearShown(w), 2023);
        XQ_EQ_I64(XCalendarWidget_monthShown(w), 12);
    }

    /* --- 公历路径保持原样（回归保护：既有契约「2024-01 首格=2024-01-01」） --- */
    {
        XCalendar greg = XCalendar_create();
        XCalendarWidget_setCalendar(w, &greg);
        XCalendarWidget_setCurrentPage(w, 2024, 1);
        XQ_EQ_I64(XCalendarWidget_yearShown(w), 2024);
        XQ_EQ_I64(XCalendarWidget_monthShown(w), 1);
        {
            XString* s = XCalendarWidget_cellText(w, 0, 0);
            XQ_EQ_STR(s ? XString_toUtf8(s) : NULL, "1");
            if (s) XClassDelete((XClass*)s);
        }
        {
            XDate d = XCalendarWidget_dateAt(w, 0, 0);
            XDate want = XDate_create_date(2024, 1, 1);
            XQ_EQ_I64(XDate_toJulianDay(&d), XDate_toJulianDay(&want));
        }
    }

    XClassDelete((XClass*)w);
}

#endif /* XGUI_ON && XWIDGET_ON && XCALENDARWIDGET_ON */
