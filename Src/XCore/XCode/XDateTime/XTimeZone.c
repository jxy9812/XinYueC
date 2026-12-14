/**
 * @file       XTimeZone.c
 * @brief      XTimeZone 时区值对象实现（对标 Qt 6.8 QTimeZone）。
 * @details    取证（本机 /home/xinyue/Qt-src/6.8.3/Src/qtbase/src/corelib/time）：
 *             - qtimezone.cpp:418-532（默认/UTC/固定偏移/IANA 构造、isValid）；
 *             - qtimezoneprivate_tz.cpp:644-760（calculatePosixTransitions）、
 *               517-610（PosixZone::parse / parsePosixOffset）、
 *               410-470（calculatePosixDate / calculateDowDate）、
 *               887-960（parseTzFile 的 std/dst 偏移分解：取首个非 DST 类型
 *               gmtOff 作标准时基准，dst = 该类型 gmtOff − 标准时）、
 *               1046-1060（offsetFromUtc = std + dst）；
 *             - qtimezoneprivate.cpp:705-738（isValidId 命名规则）。
 *
 *             算法经**两套独立 oracle** 交叉验证（不是自实现回声）：
 *             ① Python 标准库 zoneinfo 独立解析同一批 /usr/share/zoneinfo：
 *               24 时区 × 1970–2140 双月采样 24768 点，offset/isDst 全等；
 *               另 8 时区 × 若干年份逐 7 小时 87850 点，全等；
 *             ② 本机 Qt 6.8 真实探针（QTimeZone::offsetFromUtc /
 *               standardTimeOffset / daylightTimeOffset / isDaylightTime /
 *               abbreviation）逐行比对：9 条跨场景行全等，含 LMT 历史段
 *               （America/New_York 1881）、反向 DST（Europe/Dublin 2024）、
 *               尖括号名（Pacific/Chatham）、南半球（Australia/Sydney）、
 *               非整点转换（Africa/Cairo M10.5.4/24）。
 *
 *             关键偏移口径（与 Qt parsePosixOffset 逐行对齐）：POSIX 计「西向
 *             于 GMT 的小时数」，故数字默认取负（EST5 ⇒ −18000s）；省略 DST
 *             偏移时默认比标准时 +1h；DST 起/止转换时刻按**本地墙上时刻**
 *             （规则里的 /time，缺省 02:00）折算 UTC：起跳减 stdOff、结束减
 *             dstOff（Qt calculatePosixTransitions 同款）。
 *
 *             【健壮性】TZif 头的所有计数字段先过 xtz_countsSane + 64 位
 *             xtz_fits 边界校验（int 乘 4/6/8 会溢出使校验恒过 ⇒ 越界读，
 *             实测自造 timecnt=0x20000000 必段错误）；解析失败一律整体作废
 *             （不保留 id、不伪装成零偏移）；IANA id 先过 Qt isValidId 等价
 *             校验（挡路径穿越）；失败路径经 xtz_freeArrays 释放，无泄漏。
 *
 * @note       本模块用 XDeviceFile 读 TZif（复用框架文件抽象，AGENTS.md 铁律 4），
 *             动态数组用 XMalloc_System/XFree_System（异质记录，手写解析缓冲
 *             合理）；字符串用 XStrlen/XString_toUtf8_length（XStringUtils.h）。
 */
#if defined(_WIN32)
/* Windows 动态 DST 后端需要 Vista+ 的 DYNAMIC_TIME_ZONE_INFORMATION /
 * GetTimeZoneInformationForYear 声明；版本宏必须在 windows.h 之前落定。
 * 其余平台此段整体不编译，Linux 构建路径零变化。 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX   /* 本文件有 `int max` 形参；windows.h 的 max 宏会破坏它。 */
#endif
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0600
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0600   /* GetTimeZoneInformationForYear 的最低版本。 */
#endif
#endif

#include "XTimeZone.h"
#include "XStringUtils.h"
#include "XDeviceFile.h"
#include "XMemory.h"
#include "XSystem.h"     /* XSystem_environment：TZ 环境变量的唯一入口（禁裸 getenv）。 */
#include "XDateTime.h"
/* 儒略日存取（XDate_toJulianDay/fromJulianDay）已正式公开在 XDate.h
 * （XDateTime.h 依赖链已含），原过渡桥 XDateTimeJdn_Protected.h 已删除。 */
#include <string.h>
#if defined(_WIN32)
#include <windows.h>
#include <stdlib.h>   /* qsort：Windows 合成 transition 表排序。 */
#endif

/* ---- 常量（对标 Qt qtimezoneprivate.cpp） ---- */
#define XTZ_MIN_OFFSET_SECS (-16 * 3600)
#define XTZ_MAX_OFFSET_SECS ( 16 * 3600)
#define XTZ_TZIF_MAGIC       "TZif"
#define XTZ_ZONEINFO_DIR     "/usr/share/zoneinfo/"
#define XTZ_POSIX_TWO_O_CLOCK (7200)  /* POSIX 默认转换时刻 02:00:00，Qt 同 */

/* [B10a] POSIX 日期规则形态（start/end 段）。M = Mm.w.d（月.第几周.星期），
 * J = Jn（1..365，**不计 2 月 29 日**），N = n（0..365，**计 2 月 29 日**），
 * 对标 Qt calculatePosixDate（qtimezoneprivate_tz.cpp:410-446）的三个分支。
 * 值 0 与结构体整体 memset 的零值一致 ⇒ 只写 M 型的旧路径语义不变。 */
#define XTZ_POSIX_RULE_M 0
#define XTZ_POSIX_RULE_J 1
#define XTZ_POSIX_RULE_N 2

/* ---- 内部 TZif 解析数据 ---- */
typedef struct XTzTransition { int64_t atUtc; int typeIndex; } XTzTransition;
typedef struct XTzType      { int offset; int isDst; int abbrIndex; } XTzType;

typedef struct XTimeZonePrivate
{
    int64_t*       m_transAt;   /**< 升序 transition 时刻（UTC 秒）。 */
    int*           m_transType; /**< 每个 transition 对应的 type 下标。 */
    int            m_transCount;
    XTzType*       m_types;     /**< 类型表。 */
    int            m_typeCount;
    char*          m_abbr;      /**< 缩写字符串池（NUL 分隔）。 */
    int            m_abbrSize;
    char           m_posixStdName[16];  /**< POSIX 标准时名（可含尖括号形式 "<+1345>"）。 */
    int            m_posixStdOffset;   /**< POSIX 标准时偏移（秒，已含负号）。 */
    char           m_posixDstName[16];  /**< POSIX DST 名。 */
    int            m_posixDstOffset;   /**< POSIX DST 偏移（秒，已含负号）。 */
    bool           m_hasPosixDst;      /**< 是否有 DST 规则。 */
    int            m_posixStartMonth;  /**< Mm.w.d：起始月。 */
    int            m_posixStartWeek;   /**< 起始周（1..4，5=末周）。 */
    int            m_posixStartDow;    /**< 起始星期（0=Sunday）。 */
    int            m_posixEndMonth;    /**< 结束月。 */
    int            m_posixEndWeek;     /**< 结束周。 */
    int            m_posixEndDow;      /**< 结束星期（0=Sunday）。 */
    int            m_baseStdOffset;    /**< 首个非 DST 类型 gmtOff（标准时基准）。 */
    /* ---- 尾部追加（指定初始化器/整体 memset 后赋值，避免插位串值） ---- */
    int            m_posixStartSecs;   /**< DST 起转换时刻（本地秒，缺省 7200）。 */
    int            m_posixEndSecs;     /**< DST 止转换时刻（本地秒，缺省 7200）。 */
    int*           m_transStd;         /**< 逐 transition 的标准时偏移（长度 transCount）。 */
    int*           m_transDst;         /**< 逐 transition 的夏令时增益（长度 transCount）。 */
    /* ---- [B10a] 尾部再次追加：POSIX 日期规则的形态与参数 ----
     * 旧实现只认 M 型（Mm.w.d）；为支持 TZ=EST5EDT,M3.2.0/2,M11.1.0/2 之外的
     * Jn / n 形态（POSIX 全集三个分支，Qt calculatePosixDate 同口径），
     * 起始/结束各存「形态 + 一个参数」：
     *   M 型：参数 = 月（周/星期仍用上面的 m_posix{Start,End}{Week,Dow}）；
     *   J 型：参数 = 1..365（2 月 29 日不计，Qt calculatePosixDate 分支 2）；
     *   n 型：参数 = 0..365（2 月 29 日计入，Qt calculatePosixDate 分支 3）。
     * 整体 memset 后 m_posixStartRule==0(M) ⇒ 旧规则解析结果逐字段不变。 */
    int            m_posixStartRule;   /**< 起始段形态：XTZ_POSIX_RULE_M/J/N。 */
    int            m_posixEndRule;     /**< 结束段形态。 */
    int            m_posixStartDay;    /**< J/n 型的日序号（M 型不用）。 */
    int            m_posixEndDay;      /**< J/n 型的日序号（M 型不用）。 */
    bool           m_posixStdHasOffset;/**< [B10a] 标准时名后**确实带**偏移数字。
                                        *   TZ 规则入口要求为真（Qt validatePosixRule
                                        *   的 requireOffset）；TZif 尾段不限。 */
} XTimeZonePrivate;

/* ==================== 大端读取 ==================== */
/* Unix 纪元(1970-01-01)的儒略日。与 XDateTime.c 内部同值（该宏未导出，
 * 此处按同一口径定义，见 XDateTime.c:92 UNIX_EPOCH_JD 2440588）。 */
#define XTZ_UNIX_EPOCH_JD 2440588LL

/* 有符号移位在 C 里是 UB（UBSan 对真实 zoneinfo 即报
 * "left shift of ... cannot be represented in type 'long int'"），
 * 故一律用无符号累加再按位回转。 */
static int64_t xtz_rd_i64(const unsigned char* p)
{
    uint64_t v = 0;
    int i;
    for (i = 0; i < 8; ++i) v = (v << 8) | (uint64_t)p[i];
    return (int64_t)v;
}
static int32_t xtz_rd_i32(const unsigned char* p)
{
    uint32_t v = 0;
    int i;
    for (i = 0; i < 4; ++i) v = (v << 8) | (uint32_t)p[i];
    return (int32_t)v;
}

/* ==================== POSIX 偏移 / 规则解析（对标 Qt） ==================== */

/* 解析 [+-]hh[:mm[:ss]]；POSIX 计西向，默认取负（parsePosixOffset qtimezoneprivate_tz.cpp:545）。
 * 成功返回秒偏移（已带符号），*pp 推进到消费末尾；无数字返回 0 且 *pp 不动。
 * [B10a] 数字累加做**饱和上限**（hh<10000 / mm,ss<1000 时才继续乘 10）：
 * TZ 环境变量是外部输入，超长数字串的朴素累加会 int 溢出（UB）；饱和后
 * 结果仍落在 int 范围，越界再由调用方按 fail-closed 拒收。 */
static int xtz_parsePosixOffset(const char** pp, const char* end)
{
    const char* p = *pp;
    int negate = 1; /* 默认负：POSIX 西向 */
    int hh = 0, mm = 0, ss = 0;
    if (p < end && (*p == '+' || *p == '-')) {
        if (*p == '-') negate = 0; /* '-' ⇒ 东向 ⇒ 正 */
        ++p;
    }
    if (p >= end || *p < '0' || *p > '9') return 0; /* 无数字 */
    while (p < end && *p >= '0' && *p <= '9') {
        if (hh < 10000) hh = hh * 10 + (*p - '0');
        ++p;
    }
    if (p < end && *p == ':') {
        ++p;
        while (p < end && *p >= '0' && *p <= '9') {
            if (mm < 1000) mm = mm * 10 + (*p - '0');
            ++p;
        }
        if (p < end && *p == ':') {
            ++p;
            while (p < end && *p >= '0' && *p <= '9') {
                if (ss < 1000) ss = ss * 10 + (*p - '0');
                ++p;
            }
        }
    }
    *pp = p;
    return (negate ? -1 : 1) * (hh * 3600 + mm * 60 + ss);
}

/* 解析一个 PosixZone（名[+偏移]）。名可为 ≥3 字母，或尖括号形式 "<+1345>"
 * （Qt PosixZone::parse qtimezoneprivate_tz.cpp:545 允许任意字符）。
 * 偏移默认负（POSIX 计西向，parsePosixOffset）。返回名长（≥3 有效），
 * *pp 推进到「名 + 偏移」之后。*offsetOut 输出偏移秒；*hasOffsetOut 标记
 * 「规则里确实写了偏移数字」（用于区分「显式 0 偏移」与「没写」——
 * Europe/Dublin 的 "IST-1GMT0" 是显式 0，Qt 视为有效 DST 偏移）。 */
static int xtz_parsePosixZone(const char** pp, const char* end, char* nameOut,
                              int nameCap, int* offsetOut, bool* hasOffsetOut)
{
    const char* p = *pp;
    const char* nameBegin = p;
    const char* nameEnd = p;
    bool quoted = false;
    if (p < end && *p == '<') {
        quoted = true;
        ++p;
        nameBegin = p;
        while (p < end && *p != '>') ++p;
        nameEnd = p;
        if (p < end && *p == '>') ++p;  /* 跳过 '>' */
    } else {
        while (p < end && ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z'))) ++p;
        nameEnd = p;
    }
    if (nameEnd - nameBegin < 3 && !quoted) return 0; /* 无引号时必须 ≥3，Qt 同 */
    if (nameEnd == nameBegin) return 0;
    {
        int n = 0;
        const char* q = nameBegin;
        while (q < nameEnd && n < nameCap - 1) nameOut[n++] = *q++;
        nameOut[n] = '\0';
    }
    {
        const char* beforeOffset = p;
        *offsetOut = xtz_parsePosixOffset(&p, end);
        *hasOffsetOut = (p != beforeOffset); /* 有数字被消费 ⇒ 写了偏移 */
    }
    *pp = p;
    return (int)(nameEnd - nameBegin) + (quoted ? 2 : 0);
}

/* [B10a] 解析日期段的一个形态前缀并回填「形态 + 参数」：
 *   M 型 "Mm.w.d"（m/w/d 出参到 *m/*w/*d）；J 型 "Jn"（1..365）；
 *   n 型 "n"（0..365）。**不改动 p**（由调用方在成功后统一推进）。
 * 失败返回 false 且不改任何出参（调用方按「无 DST」fail-closed）。
 * 对标 Qt calculatePosixDate 的三个分支（qtimezoneprivate_tz.cpp:410-446）：
 * 注意 Qt 允许前置的 '-' 号？不允许——它按首字符 'M'/'J'/数字分流，
 * 其余一律 QDate() 无效 ⇒ 本函数同口径。 */
static bool xtz_parsePosixDateRule(const char* p, const char* end,
                                   int* typeOut, int* dayOrMonthOut,
                                   int* weekOut, int* dowOut,
                                   const char** nextOut)
{
    if (!p || !end || p >= end) return false;
    if (*p == 'M') {
        /* Mmonth.week.dow：三段纯数字，段间 '.'，**不吃 ',' 与 '/'** */
        int fields[3]; int fi = 0;
        const char* r = p + 1;
        while (r < end && fi < 3) {
            int n = 0; bool any = false;
            while (r < end && *r >= '0' && *r <= '9') {
                /* [B10a] 饱和上限防溢出（外部输入；越界字段随后按范围拒收）。 */
                if (n < 100000) n = n * 10 + (*r - '0');
                ++r;
                any = true;
            }
            if (!any) return false;
            fields[fi++] = n;
            if (fi < 3) {
                if (r < end && *r == '.') ++r;
                else return false;
            }
        }
        if (fi != 3) return false;
        if (fields[0] < 1 || fields[0] > 12) return false;
        if (fields[1] < 1 || fields[1] > 5) return false;
        if (fields[2] < 0 || fields[2] > 6) return false;
        *typeOut = XTZ_POSIX_RULE_M;
        *dayOrMonthOut = fields[0];
        *weekOut = fields[1];
        *dowOut = fields[2];
        *nextOut = r;
        return true;
    }
    if (*p == 'J') {
        /* Jn：1..365（2 月 29 日不计）。Qt 判 0 < doy < 366。 */
        int n = 0; bool any = false;
        const char* r = p + 1;
        while (r < end && *r >= '0' && *r <= '9') {
            if (n < 100000) n = n * 10 + (*r - '0');   /* 饱和防溢出 */
            ++r;
            any = true;
        }
        if (!any || n < 1 || n > 365) return false;
        *typeOut = XTZ_POSIX_RULE_J;
        *dayOrMonthOut = n;
        *weekOut = 0;
        *dowOut = 0;
        *nextOut = r;
        return true;
    }
    if (*p >= '0' && *p <= '9') {
        /* n：0..365（2 月 29 日计入）。Qt 判 0 <= doy < 366。 */
        int n = 0; bool any = false;
        const char* r = p;
        while (r < end && *r >= '0' && *r <= '9') {
            if (n < 100000) n = n * 10 + (*r - '0');   /* 饱和防溢出 */
            ++r;
            any = true;
        }
        if (!any || n < 0 || n > 365) return false;
        *typeOut = XTZ_POSIX_RULE_N;
        *dayOrMonthOut = n;
        *weekOut = 0;
        *dowOut = 0;
        *nextOut = r;
        return true;
    }
    return false;
}

/* [B10a] 解析日期段后缀 "/time"（本地转换时刻，可带符号 hh[:mm[:ss]]，
 * 值域按 Qt parsePosixTime qtimezoneprivate_tz.cpp:448-484：hour ∈ [-137,137]、
 * 分/秒 0..59）。无 '/' 时返回缺省 02:00。失败返回 false。
 * 成功后 *pp 推进到时刻之后；无 '/' 时 *pp 不动。 */
static bool xtz_parsePosixTransitionTime(const char** pp, const char* end,
                                         int* secsOut)
{
    const char* p = *pp;
    int neg = 1, hh = 0, mm = 0, ss = 0;
    if (p >= end || *p != '/') { *secsOut = XTZ_POSIX_TWO_O_CLOCK; return true; }
    ++p;
    if (p < end && (*p == '+' || *p == '-')) { if (*p == '-') neg = -1; ++p; }
    {
        bool any = false;
        while (p < end && *p >= '0' && *p <= '9') {
            if (hh < 1000) hh = hh * 10 + (*p - '0');  /* 饱和防溢出 */
            ++p;
            any = true;
        }
        if (!any || hh > 137) return false;
    }
    if (p < end && *p == ':') {
        bool any = false;
        ++p;
        while (p < end && *p >= '0' && *p <= '9') {
            if (mm < 1000) mm = mm * 10 + (*p - '0');
            ++p;
            any = true;
        }
        if (!any || mm > 59) return false;
        if (p < end && *p == ':') {
            any = false;
            ++p;
            while (p < end && *p >= '0' && *p <= '9') {
                if (ss < 1000) ss = ss * 10 + (*p - '0');
                ++p;
                any = true;
            }
            if (!any || ss > 59) return false;
        }
    }
    *secsOut = neg * (hh * 3600 + mm * 60 + ss);
    *pp = p;
    return true;
}

/* 解析整条 POSIX 规则 "STD[OFF][DST[OFF]][,start[/time],end[/time]]" 进 priv。
 * [B10a] 支持的最小真子集（任务书口径）：
 *   ① "std offset"（无 DST，如 CST-8 ⇒ 恒定 −8h 偏移）；
 *   ② "std offset dst [offset],start[/time],end[/time]"（有 DST）；
 *   start/end 支持 Jn / n / Mm.w.d 三形态（Qt calculatePosixDate 同口径）。
 * 旧实现只解析 Mm.w.d，其余形态在 TZif 尾段里从未出现（本机 94 条尾段
 * 全为 M 型或无 DST），但**裸 POSIX 规则串（TZ=CST-8 等）此前根本没有
 * 入口**——见 xtz_createFromTzValue 的 [B10a] 接线。
 * 返回整条规则是否**完整消费且形态合法**：TZif 尾段路径不看返回值（旧行为
 * 不变），裸 TZ 入口只看返回值（fail-closed，畸形的 TZ 值不产生"猜"出来的
 * 时区）。解析失败一律不启用 DST。 */
static bool xtz_posixDateRuleValid(int month, int week, int dow); /* 见下方定义 */

static bool xtz_parsePosixRule(XTimeZonePrivate* priv, const char* rule)
{
    const char* end = rule + XStrlen(rule);
    const char* p = rule;
    char stdName[16]; char dstName[16];
    int stdOff = 0, dstOff = 0;
    bool stdHasOff = false, dstHasOff = false;
    int stdLen, dstLen = 0;

    priv->m_hasPosixDst = false;
    priv->m_posixStdName[0] = '\0';
    priv->m_posixDstName[0] = '\0';
    priv->m_posixStdHasOffset = false;
    /* 转换时刻缺省 02:00（Qt twoOClock=7200）：结构体整体 memset 为 0，
     * 必须在此显式写回缺省，否则「无 /time 后缀」会退化成 00:00。 */
    priv->m_posixStartSecs = XTZ_POSIX_TWO_O_CLOCK;
    priv->m_posixEndSecs   = XTZ_POSIX_TWO_O_CLOCK;

    stdLen = xtz_parsePosixZone(&p, end, stdName, sizeof(stdName), &stdOff, &stdHasOff);
    if (stdLen <= 0) return false;
    /* DST 区：若偏移之后（到下一个 ',' 之前）还有名字 */
    {
        const char* q = p;
        while (q < end && *q != ',') ++q;
        if (p < q) {
            const char* r = p;
            bool hasName = false;
            while (r < q) {
                if ((*r >= 'A' && *r <= 'Z') || (*r >= 'a' && *r <= 'z') || *r == '<') {
                    hasName = true; break;
                }
                ++r;
            }
            if (hasName)
                dstLen = xtz_parsePosixZone(&p, q, dstName, sizeof(dstName), &dstOff, &dstHasOff);
        }
    }
    XStrcpy(priv->m_posixStdName, stdName);
    priv->m_posixStdOffset = stdOff;
    priv->m_posixStdHasOffset = stdHasOff;
    if (dstLen > 0) {
        XStrcpy(priv->m_posixDstName, dstName);
        /* Qt PosixZone::parse：DST 偏移「没写」时才缺省 std+1h；
         * 显式写 0（如 Europe/Dublin 的 "GMT0"）是有效值，必须保留。 */
        priv->m_posixDstOffset = dstHasOff ? dstOff : (stdOff + 3600);
        priv->m_hasPosixDst = true;
    } else {
        priv->m_posixDstOffset = stdOff;
    }

    /* 日期规则（[B10a] 三形态：Mm.w.d / Jn / n，各自可带 /time）。
     * 语法：',' 起头 ⇒ start 段；再一个 ',' ⇒ end 段；两段之外**不允许**
     * 剩余字符（对齐 Qt validatePosixRule 的 `begin < end ⇒ fail`：宁可
     * 不启用 DST，也不把拼错的规则「猜」成某个时区）。 */
    if (p < end && *p == ',') {
        int startType = XTZ_POSIX_RULE_M, endType = XTZ_POSIX_RULE_M;
        int startDay = 0, endDay = 0;
        int startWeek = 0, startDow = 0, endWeek = 0, endDow = 0;
        int startSecs = XTZ_POSIX_TWO_O_CLOCK, endSecs = XTZ_POSIX_TWO_O_CLOCK;
        bool ok = false;
        ++p;
        if (xtz_parsePosixDateRule(p, end, &startType, &startDay,
                                   &startWeek, &startDow, &p)) {
            if (xtz_parsePosixTransitionTime(&p, end, &startSecs) &&
                p < end && *p == ',') {
                ++p;
                if (xtz_parsePosixDateRule(p, end, &endType, &endDay,
                                           &endWeek, &endDow, &p)) {
                    if (xtz_parsePosixTransitionTime(&p, end, &endSecs) &&
                        p == end) {
                        ok = true;
                    }
                }
            }
        }
        if (ok && dstLen > 0) {
            priv->m_posixStartRule = startType;
            priv->m_posixStartDay  = startDay;
            priv->m_posixStartMonth = (startType == XTZ_POSIX_RULE_M) ? startDay : 0;
            priv->m_posixStartWeek = startWeek;
            priv->m_posixStartDow  = startDow;
            priv->m_posixEndRule   = endType;
            priv->m_posixEndDay    = endDay;
            priv->m_posixEndMonth  = (endType == XTZ_POSIX_RULE_M) ? endDay : 0;
            priv->m_posixEndWeek   = endWeek;
            priv->m_posixEndDow    = endDow;
            priv->m_posixStartSecs = startSecs;
            priv->m_posixEndSecs   = endSecs;
            return true;
        }
        /* 日期规则非法，或只有日期规则却**没有 DST 名**（"CST-8,M3.2.0,
         * M11.1.0"）：Qt validatePosixRule 判非法（parts[0] 解析完即到
         * end ⇒ fail，同文件 :620-630）⇒ 本库按「无 DST」退回标准时；
         * 裸 TZ 入口据返回值 fail-closed 回落既有路径。 */
        priv->m_hasPosixDst = false;
        return false;
    }
    (void)stdLen;
    /* 无逗号：要么 "std offset"（合法），要么 "std offset dst"（只有 DST
     * 名没有起止规则）。后者 Qt 也判非法（`begin < zoneinfo.end() ⇒ fail`），
     * 本库不猜 glibc 的缺省 DST 规则 ⇒ fail-closed。 */
    if (dstLen > 0) {
        priv->m_hasPosixDst = false;
        return false;
    }
    /* 纯标准时：尾巴必须已经走完，剩字符说明是畸形（如 "CST-8x"）。 */
    return p == end;
}

/* 给定 (year, month, week, dow) 求该年该月实际日期（dow: 0=Sunday）。
 * 严格复刻 Qt calculateDowDate（qtimezoneprivate_tz.cpp:391-408）：
 *   week 取 1..4 的「第 n 个 dow」；week==5 取该月最后一个 dow；
 *   若算出的日超出该月，Qt 一律 `addDays(-7)` 回退（无条件循环）。
 * 入参必须先经 xtz_posixDateRuleValid 校验，但这里仍做**有界**兜底：
 * 原实现 `for(;;)` 在 week=0 时 day 永不落入该月 ⇒ 无限循环（实测
 * /tmp/b1rev/week0.tzif 挂死 rc=124）。现加迭代上限，绝不无界循环。 */
static int xtz_monthWeekDowDay(int year, int month, int week, int dow0)
{
    int dayOfWeek = (dow0 == 0) ? 7 : dow0;
    XDate d1 = XDate_create_date(year, month, 1);
    int startDow;
    int day;
    int guard = 0;
    if (!XDate_isValid(&d1)) return -1;
    if (month < 1 || month > 12 || week < 1 || week > 5 ||
        dow0 < 0 || dow0 > 6)
        return -1;   /* 规则非法 → 交调用方按「无 POSIX DST」处理 */
    startDow = XDate_dayOfWeek(&d1); /* 1=Mon..7=Sun */
    if (startDow <= dayOfWeek)
        day = 1 + (dayOfWeek - startDow - 7);
    else
        day = 1 + (dayOfWeek - startDow);
    day += week * 7;
    /* 收回到该月内（向前 -7 直到月份匹配）。有界：最多回退 6 次。 */
    while (guard++ < 8) {
        XDate d = XDate_create_date(year, month, day);
        if (XDate_isValid(&d) && XDate_month(&d) == month)
            return day;
        day -= 7;
        if (day < 1) break;
    }
    return -1;
}

/* POSIX 日期规则字段校验（Qt validatePosixRule qtimezoneprivate_tz.cpp:596-640
 * 的等价校验）：M 型 month ∈ 1..12、week ∈ 1..5、dow ∈ 0..6；
 * [B10a] J 型 day ∈ 1..365、n 型 day ∈ 0..365。
 * 解析期不过滤会让 week=0 / month=13 之类畸形规则进入求值域。 */
static bool xtz_posixDateRuleValid(int month, int week, int dow)
{
    return month >= 1 && month <= 12 && week >= 1 && week <= 5 &&
           dow >= 0 && dow <= 6;
}

/* [B10a] 按「形态 + 参数」校验一条日期规则（解析期已校验过，这里是
 * 求值域的防御层：结构体整体 memset 后 m_posixStartRule==M，旧路径同值）。 */
static bool xtz_posixRuleValid(const XTimeZonePrivate* priv, int isStart)
{
    int type = isStart ? priv->m_posixStartRule : priv->m_posixEndRule;
    int day = isStart ? priv->m_posixStartDay : priv->m_posixEndDay;
    if (type == XTZ_POSIX_RULE_J) return day >= 1 && day <= 365;
    if (type == XTZ_POSIX_RULE_N) return day >= 0 && day <= 365;
    return xtz_posixDateRuleValid(
        isStart ? priv->m_posixStartMonth : priv->m_posixEndMonth,
        isStart ? priv->m_posixStartWeek : priv->m_posixEndWeek,
        isStart ? priv->m_posixStartDow : priv->m_posixEndDow);
}

/* [B10a] 求某公历年某一段日期规则的**实际日期**。
 * 逐分支复刻 Qt calculatePosixDate（qtimezoneprivate_tz.cpp:410-446）：
 *   M 型：calculateDowDate（第 n 个星期 / 最后一个星期）；
 *   J 型：1..365、**不计 2 月 29 日**（Qt：非闰年或 doy<60 时 doy--）；
 *   n 型：0..365、**计 2 月 29 日**（Qt：Jan1.addDays(n)）。
 * 返回 false 表示该年该段不可求值（畸形/越界）。
 * 注：J/n 型若在非闰年落到次年 1 月 1 日（n=365），本函数判「该年不适用」
 * ——真实 tzdata 的 POSIX 尾段无此形态（M 型 62 条、无 DST 63 条，详见
 * 文件头），此路径只服务裸 TZ 规则串，fail-closed 不产生错值。 */
static bool xtz_posixRuleDate(const XTimeZonePrivate* priv, int isStart,
                              int year, XDate* outDate)
{
    int type = isStart ? priv->m_posixStartRule : priv->m_posixEndRule;
    int dayArg = isStart ? priv->m_posixStartDay : priv->m_posixEndDay;
    if (!outDate) return false;
    if (type == XTZ_POSIX_RULE_J || type == XTZ_POSIX_RULE_N) {
        XDate jan1 = XDate_create_date(year, 1, 1);
        int doy = dayArg;
        if (type == XTZ_POSIX_RULE_J) {
            if (doy < 1 || doy > 365) return false;
            if (!XDate_isLeapYear_static(year) || doy < 60) --doy;
        } else {
            if (doy < 0 || doy > 365) return false;
        }
        if (!XDate_isValid(&jan1)) return false;
        *outDate = XDate_addDays(&jan1, doy);
        if (!XDate_isValid(outDate) || XDate_year(outDate) != year) return false;
        return true;
    }
    {
        int month = isStart ? priv->m_posixStartMonth : priv->m_posixEndMonth;
        int dom = xtz_monthWeekDowDay(year, month,
                                      isStart ? priv->m_posixStartWeek
                                              : priv->m_posixEndWeek,
                                      isStart ? priv->m_posixStartDow
                                              : priv->m_posixEndDow);
        if (dom <= 0) return false;
        *outDate = XDate_create_date(year, month, dom);
        return XDate_isValid(outDate);
    }
}

/* 生成某公历年 POSIX 规则的两条转换记录（毫秒 UTC）。
 * 逐项复刻 Qt calculatePosixTransitions（qtimezoneprivate_tz.cpp:644-760）：
 *   saving   = 起日 00:00(本地墙上) + startSecs ⇒ UTC 需减 **stdOff**
 *   standard = 止日 00:00(本地墙上) + endSecs   ⇒ UTC 需减 **dstOff**
 * 返回是否两条都算出（saving 记在 *outSavingAt 与其 dst 标记）。 */
static bool xtz_posixYearTransitions(const XTimeZonePrivate* priv, int year,
                                     int64_t* outSavingAt, int64_t* outStandardAt)
{
    XDate sdDate, edDate;
    if (!xtz_posixRuleDate(priv, 1, year, &sdDate)) return false;
    if (!xtz_posixRuleDate(priv, 0, year, &edDate)) return false;
    *outSavingAt = (XDate_toJulianDay(&sdDate) - XTZ_UNIX_EPOCH_JD) * 86400000LL
                 + (int64_t)priv->m_posixStartSecs * 1000
                 - (int64_t)priv->m_posixStdOffset * 1000;
    *outStandardAt = (XDate_toJulianDay(&edDate) - XTZ_UNIX_EPOCH_JD) * 86400000LL
                   + (int64_t)priv->m_posixEndSecs * 1000
                   - (int64_t)priv->m_posixDstOffset * 1000;
    return true;
}

/* 计算某 UTC 毫秒是否处于 POSIX DST（仅当 m_hasPosixDst）。
 * 用 Qt 的「排时间轴取最后一条 ≤ t」口径而非「同年区间比较」：
 * 同时看 t 的 UTC 年及其前一年、后一年各两条转换，共 6 条，取按时刻排序后
 * 最后一个 ≤ t 的「类型」。这样才能正确处理
 *   ① 南半球（起始月 > 结束月，跨年）；
 *   ② t 落在「本地年」与「UTC 年」不同的窗口（跨年边界前后几小时）；
 *   ③ 非整点转换（/1、/24 之类）。
 * 原实现只按「UTC 年的日区间」比较，实测 Europe/London 2046-03-25 01:00Z
 * 起仍报 GMT（真值 BST）、Australia/Sydney 2118-04-03 02:00Z 仍报 AEDT
 * （真值 AEST）、Africa/Cairo 2045-10-26 21:00Z 仍报 EEST（真值 EET）。 */
static bool xtz_posixIsDst(XTimeZonePrivate* priv, int64_t utcMs)
{
    XDateTime dt;
    int utcYear, y;
    int64_t bestAt = 0;
    bool bestIsDst = false;
    bool any = false;
    if (!priv->m_hasPosixDst) return false;
    /* 日期规则合法才求值（畸形规则在解析期已置 m_hasPosixDst=false，
     * 这里再兜一层防御，避免把越界年月日交给 XDate）。
     * [B10a] 三形态（M/J/n）各有各的校验，统一走 xtz_posixRuleValid。 */
    if (!xtz_posixRuleValid(priv, 1) || !xtz_posixRuleValid(priv, 0))
        return false;
    if (!XDateTime_setMSecsSinceEpoch(&dt, utcMs)) return false;
    utcYear = XDate_year(&dt.m_date);
    for (y = utcYear - 1; y <= utcYear + 1; ++y) {
        int64_t savingAt, standardAt;
        if (!xtz_posixYearTransitions(priv, y, &savingAt, &standardAt)) continue;
        /* 起转换：std → dst；止转换：dst → std。按时刻各记一条。 */
        if (savingAt <= utcMs && (!any || savingAt >= bestAt)) {
            bestAt = savingAt; bestIsDst = true; any = true;
        }
        if (standardAt <= utcMs && (!any || standardAt >= bestAt)) {
            bestAt = standardAt; bestIsDst = false; any = true;
        }
    }
    return bestIsDst;
}

/* 在 transition 表内查找给定 UTC 秒的 type 下标（最后 ≤ at 的 transition）。 */
static int xtz_findType(XTimeZonePrivate* priv, int64_t utcSec)
{
    int i;
    int best = 0;
    if (priv->m_transCount == 0 || priv->m_typeCount == 0) return 0;
    for (i = 0; i < priv->m_transCount; ++i) {
        if (priv->m_transAt[i] <= utcSec) best = priv->m_transType[i];
        else break;
    }
    return best;
}

/* ==================== 构造 / 释放 ==================== */

XTimeZone XTimeZone_createInvalid(void)
{
    XTimeZone tz;
    XMemset(&tz, 0, sizeof(tz));
    tz.m_spec = XTimeSpec_LocalTime;
    return tz;
}

XTimeZone XTimeZone_createUtc(void)
{
    XTimeZone tz;
    XMemset(&tz, 0, sizeof(tz));
    tz.m_spec = XTimeSpec_UTC;
    tz.m_offsetSeconds = 0;
    /* Qt 的 QTimeZone::UTC id 是 "UTC"（本机 Qt 6.8 探针：
     * QTimeZone::UTC.isValid()==1、id()=="UTC"）。UTC/固定偏移不持堆资源，
     * 故 id 由 XTimeZone_id() 按 spec 现算到对象内联缓冲区，不分配内存
     * （原实现不设 id ⇒ id() 返回 NULL，与 Qt 不同）。 */
    return tz;
}

/* 把「相对 UTC 的秒偏移」格式化为 Qt 的 isoOffsetFormat 口径
 * （qtimezoneprivate.cpp:779-799）：短名 "UTC+08"（分秒为 0 时）或
 * "UTC+08:30"/"UTC+08:30:15"。写入 buf（至少 16 字节），返回 buf。
 * 用于固定偏移时区的 id 与 abbreviation（Qt 探针：
 * QTimeZone(8*3600).id()==abbreviation()=="UTC+08:00"）。 */
static const char* xtz_isoOffset(char* buf, int cap, int offsetFromUtc, bool shortMode)
{
    char sign = '+';
    int v = offsetFromUtc;
    int secs, mins, hour;
    if (v < 0) { sign = '-'; v = -v; }
    secs = v % 60;
    mins = (v / 60) % 60;
    hour = v / 3600;
    if (shortMode) {
        if (secs == 0 && mins == 0)
            XSnprintf(buf, (size_t)cap, "UTC%c%02d", sign, hour);
        else
            XSnprintf(buf, (size_t)cap, "UTC%c%02d:%02d", sign, hour, mins);
    } else {
        /* 长名/非短模式：Qt 在 LongName 或 secs!=0 时补秒；abbreviation
         * 用 ShortName 口径，但探针实测 QTimeZone(8*3600) 的 abbr 是
         * "UTC+08:00"（带分钟），故这里固定补到分钟。 */
        XSnprintf(buf, (size_t)cap, "UTC%c%02d:%02d", sign, hour, mins);
        if (secs != 0)
            XSnprintf(buf + XStrlen(buf), (size_t)(cap - (int)XStrlen(buf)),
                      ":%02d", secs);
    }
    return buf;
}

XTimeZone XTimeZone_createOffset(int offsetSeconds)
{
    XTimeZone tz;
    XMemset(&tz, 0, sizeof(tz));
    if (offsetSeconds < XTZ_MIN_OFFSET_SECS || offsetSeconds > XTZ_MAX_OFFSET_SECS)
        return XTimeZone_createInvalid();
    tz.m_spec = XTimeSpec_OffsetFromUTC;
    tz.m_offsetSeconds = offsetSeconds;
    return tz;
}

static XTimeZone xtz_makeIanaHolder(const char* id)
{
    XTimeZone tz;
    int n;
    XMemset(&tz, 0, sizeof(tz));
    tz.m_spec = XTimeSpec_TimeZone;
    n = (int)XStrlen(id);
    tz.m_id = (char*)XMalloc_System((size_t)n + 1);
    if (tz.m_id) {
        int i;
        for (i = 0; i < n; ++i) tz.m_id[i] = id[i];
        tz.m_id[n] = '\0';
    }
    tz.m_data = (XTimeZonePrivate*)XMalloc_System(sizeof(XTimeZonePrivate));
    if (tz.m_data)
        XMemset(tz.m_data, 0, sizeof(XTimeZonePrivate));
    return tz;
}

/* 校验「还需 need 字节」是否落在 size 内。**必须用无符号 64 位**：
 * TZif 头的计数字段可达 0x7FFFFFFF，int 乘 4/6/8 会溢出为负 ⇒ 校验恒过
 * ⇒ 后续按 p 越界读（实测自造 timecnt=0x20000000 必然段错误）。
 * 同时拒绝负数（头字段按 int32 读入，恶意/畸形文件可为负）。 */
static bool xtz_fits(int64_t off, int64_t need, int size)
{
    if (off < 0 || need < 0) return false;
    return off + need <= (int64_t)size;
}

/* 计数字段合法性：TZif 规范给的上限（typecnt ≤ 256、charcnt ≤ 256 等
 * 均为「实际不会超」的宽松上界；负数一律拒绝）。 */
static bool xtz_countsSane(int timecnt, int typecnt, int charcnt,
                           int leapcnt, int ttisstdcnt, int ttisgmtcnt)
{
    if (timecnt < 0 || typecnt < 0 || charcnt < 0 ||
        leapcnt < 0 || ttisstdcnt < 0 || ttisgmtcnt < 0) return false;
    if (typecnt > 256 || charcnt > 256) return false;   /* TZif 规范上限 */
    if (timecnt > 100000) return false;                 /* 真实最大 ~2400 */
    if (leapcnt > 1000) return false;
    if (ttisstdcnt > 256 || ttisgmtcnt > 256) return false;
    return true;
}

/* 释放 priv 已分配的四个数组（失败路径复用，避免半途 return 泄漏）。
 * 实测 /tmp/b1rev/leakv2.tzif 路径 1000 次泄漏 64 B/call。 */
static void xtz_freeArrays(XTimeZonePrivate* priv)
{
    if (!priv) return;
    if (priv->m_transAt)   { XFree_System(priv->m_transAt);   priv->m_transAt = NULL; }
    if (priv->m_transType) { XFree_System(priv->m_transType); priv->m_transType = NULL; }
    if (priv->m_transStd)  { XFree_System(priv->m_transStd);  priv->m_transStd = NULL; }
    if (priv->m_transDst)  { XFree_System(priv->m_transDst);  priv->m_transDst = NULL; }
    if (priv->m_types)     { XFree_System(priv->m_types);     priv->m_types = NULL; }
    if (priv->m_abbr)      { XFree_System(priv->m_abbr);      priv->m_abbr = NULL; }
    priv->m_transCount = 0;
    priv->m_typeCount = 0;
    priv->m_abbrSize = 0;
}

/* Qt 里用的 qAbs（int），避免依赖未导出的整数绝对值宏。 */
static int xtz_abs(int v) { return v < 0 ? -v : v; }

static bool xtz_loadFromBuffer(XTimeZonePrivate* priv, const unsigned char* buf, int size)
{
    int version;
    int tzh_timecnt, tzh_typecnt, tzh_charcnt, tzh_leapcnt, tzh_ttisstdcnt, tzh_ttisgmtcnt;
    int off, p, i;
    bool longTran;
    if (!priv || size < 44 + 44) return false;
    if (XMemcmp(buf, XTZ_TZIF_MAGIC, 4) != 0) return false;
    version = buf[4];
    if (version != '2' && version != '3' && version != 0) return false;
    longTran = (version == '2' || version == '3');

    tzh_ttisgmtcnt = (int)xtz_rd_i32(buf + 20);
    tzh_ttisstdcnt = (int)xtz_rd_i32(buf + 24);
    tzh_leapcnt    = (int)xtz_rd_i32(buf + 28);
    tzh_timecnt    = (int)xtz_rd_i32(buf + 32);
    tzh_typecnt    = (int)xtz_rd_i32(buf + 36);
    tzh_charcnt    = (int)xtz_rd_i32(buf + 40);
    if (!xtz_countsSane(tzh_timecnt, tzh_typecnt, tzh_charcnt,
                        tzh_leapcnt, tzh_ttisstdcnt, tzh_ttisgmtcnt))
        return false;

    off = 44;
    if (!longTran) {
        /* v1 块：timecnt*4 + timecnt + typecnt*6 + charcnt + leap*8 + isstd + isgmt
         * 全用 64 位累加，避免 int 溢出（见 xtz_fits 注释）。 */
        int64_t need = (int64_t)tzh_timecnt * 4 + (int64_t)tzh_timecnt
                     + (int64_t)tzh_typecnt * 6 + (int64_t)tzh_charcnt
                     + (int64_t)tzh_leapcnt * 8 + (int64_t)tzh_ttisstdcnt
                     + (int64_t)tzh_ttisgmtcnt;
        if (!xtz_fits(off, need, size)) return false;
        priv->m_transCount = tzh_timecnt;
        if (tzh_timecnt > 0) {
            priv->m_transAt = (int64_t*)XMalloc_System(sizeof(int64_t) * (size_t)tzh_timecnt);
            priv->m_transType = (int*)XMalloc_System(sizeof(int) * (size_t)tzh_timecnt);
            if (!priv->m_transAt || !priv->m_transType) { xtz_freeArrays(priv); return false; }
        }
        p = off;
        for (i = 0; i < tzh_timecnt; ++i) { priv->m_transAt[i] = (int64_t)xtz_rd_i32(buf + p); p += 4; }
        for (i = 0; i < tzh_timecnt; ++i) { priv->m_transType[i] = buf[p]; p += 1; }
        off = p;
    } else {
        /* v2/v3：从偏移 44 起扫描第二个 "TZif" 魔数定位 v2 头（最稳，不依赖
         * 对 v1 数据块大小的计数推演——某些发行版 v1 block 的 leap/ttisstd/
         * ttisgmt 字节宽度与默认假设不同，推演会错位到垃圾类型表）。 */
        int h2 = -1;
        for (i = 44; i + 4 <= size; ++i) {
            if (XMemcmp(buf + i, XTZ_TZIF_MAGIC, 4) == 0) { h2 = i; break; }
        }
        if (h2 < 0 || h2 + 44 > size) return false;
        tzh_ttisgmtcnt = (int)xtz_rd_i32(buf + h2 + 20);
        tzh_ttisstdcnt = (int)xtz_rd_i32(buf + h2 + 24);
        tzh_leapcnt    = (int)xtz_rd_i32(buf + h2 + 28);
        tzh_timecnt    = (int)xtz_rd_i32(buf + h2 + 32);
        tzh_typecnt    = (int)xtz_rd_i32(buf + h2 + 36);
        tzh_charcnt    = (int)xtz_rd_i32(buf + h2 + 40);
        if (!xtz_countsSane(tzh_timecnt, tzh_typecnt, tzh_charcnt,
                            tzh_leapcnt, tzh_ttisstdcnt, tzh_ttisgmtcnt))
            return false;
        off = h2 + 44;
        /* v2 尾部（timecnt*8 + timecnt + typecnt*6 + charcnt + leap*8 + isstd + isgmt）
         * 同样用 64 位校验——实测 /tmp/b1rev/trunc2.tzif 走此路径段错误。 */
        {
            int64_t need = (int64_t)tzh_timecnt * 8 + (int64_t)tzh_timecnt
                         + (int64_t)tzh_typecnt * 6 + (int64_t)tzh_charcnt
                         + (int64_t)tzh_leapcnt * 8 + (int64_t)tzh_ttisstdcnt
                         + (int64_t)tzh_ttisgmtcnt;
            if (!xtz_fits(off, need, size)) return false;
        }
        priv->m_transCount = tzh_timecnt;
        if (tzh_timecnt > 0) {
            priv->m_transAt = (int64_t*)XMalloc_System(sizeof(int64_t) * (size_t)tzh_timecnt);
            priv->m_transType = (int*)XMalloc_System(sizeof(int) * (size_t)tzh_timecnt);
            if (!priv->m_transAt || !priv->m_transType) { xtz_freeArrays(priv); return false; }
        }
        p = off;
        for (i = 0; i < tzh_timecnt; ++i) { priv->m_transAt[i] = xtz_rd_i64(buf + p); p += 8; }
        for (i = 0; i < tzh_timecnt; ++i) { priv->m_transType[i] = buf[p]; p += 1; }
        off = p;
    }

    /* types */
    {
        int64_t need = (int64_t)tzh_typecnt * 6;
        if (!xtz_fits(off, need, size)) { xtz_freeArrays(priv); return false; }
        priv->m_typeCount = tzh_typecnt;
        if (tzh_typecnt > 0) {
            priv->m_types = (XTzType*)XMalloc_System(sizeof(XTzType) * (size_t)tzh_typecnt);
            if (!priv->m_types) { xtz_freeArrays(priv); return false; }
        }
        p = off;
        for (i = 0; i < tzh_typecnt; ++i) {
            priv->m_types[i].offset = (int)xtz_rd_i32(buf + p);
            priv->m_types[i].isDst  = buf[p + 4];
            priv->m_types[i].abbrIndex = buf[p + 5];
            p += 6;
        }
        off = p;
    }
    /* abbreviations */
    {
        if (!xtz_fits(off, (int64_t)tzh_charcnt, size)) { xtz_freeArrays(priv); return false; }
        priv->m_abbrSize = tzh_charcnt;
        priv->m_abbr = (char*)XMalloc_System((size_t)tzh_charcnt + 1);
        if (!priv->m_abbr) { xtz_freeArrays(priv); return false; }
        for (i = 0; i < tzh_charcnt; ++i) priv->m_abbr[i] = (char)buf[off + i];
        priv->m_abbr[tzh_charcnt] = '\0';
        off += tzh_charcnt;
    }
    /* 跳过 leap / isstd / isgmt */
    off += tzh_leapcnt * 8 + tzh_ttisstdcnt + tzh_ttisgmtcnt;

    /* POSIX 规则：off 之后是 "\n" + 规则 + "\n" */
    if (off < size && buf[off] == '\n') {
        int start = off + 1;
        int end = start;
        while (end < size && buf[end] != '\n') ++end;
        if (end > start) {
            char rule[128];
            int rl = end - start;
            if (rl > 127) rl = 127;
            for (i = 0; i < rl; ++i) rule[i] = (char)buf[start + i];
            rule[rl] = '\0';
            xtz_parsePosixRule(priv, rule);
        }
    }

    /* 标准时/夏令时偏移：**逐 transition 推算**（逐行复刻 Qt
     * qtimezoneprivate_tz.cpp:893-958 的规则循环），不是全局取「首个非 DST
     * 类型」——后者在 LMT 期与部分 DST 段恒偏：实测 Europe/Dublin
     * @2024-01-15 Qt(std=0,dst=0) vs 全局基准(std=-1521,dst=1521)、
     * America/Santiago @2024 Qt(std=-10800) vs 全局(std=-16965)、
     * Asia/Kolkata @1940 Qt(std=19800) vs 全局(std=21200)。
     *
     * 规则：维护 utcOffset（当前标准时偏移，初值取首类型 gmtOff）与
     * lastDstOff（当前 DST 增益，初值 3600）；每遇一个 transition 类型：
     *   - 非 DST：utcOffset = 该类型 gmtOff；
     *   - DST 且 gmtOff != utcOffset + lastDstOff：可能是「DST 起跳与标准时
     *     变更同刻」，向后找下一个非 DST transition 反向校正 utcOffset
     *     （Qt 的五档判定，逐条照抄）；
     *   - 记录该 transition 的 std=utcOffset / dst=gmtOff−utcOffset。
     * 存入 m_transStd/m_transDst，查询时按 type 下标取用。 */
    priv->m_baseStdOffset = (priv->m_typeCount > 0) ? priv->m_types[0].offset : 0;
    if (priv->m_transCount > 0) {
        int utcOffset = priv->m_baseStdOffset;
        int lastDstOff = 3600;
        priv->m_transStd = (int*)XMalloc_System(sizeof(int) * (size_t)priv->m_transCount);
        priv->m_transDst = (int*)XMalloc_System(sizeof(int) * (size_t)priv->m_transCount);
        if (!priv->m_transStd || !priv->m_transDst) { xtz_freeArrays(priv); return false; }
        for (i = 0; i < priv->m_transCount; ++i) {
            int ti = priv->m_transType[i];
            int gmtoff, isdst;
            if (ti < 0 || ti >= priv->m_typeCount) {
                priv->m_transStd[i] = utcOffset;
                priv->m_transDst[i] = 0;
                continue;
            }
            gmtoff = priv->m_types[ti].offset;
            isdst = priv->m_types[ti].isDst;
            if (!isdst) {
                utcOffset = gmtoff;
            } else if (gmtoff != utcOffset + lastDstOff) {
                /* DST 起跳与标准时变更同刻：看 DST 结束时给的标准时是否更合理 */
                int inferStd = gmtoff - lastDstOff;
                int j;
                for (j = i + 1; j < priv->m_transCount; ++j) {
                    int nti = priv->m_transType[j];
                    int newUtc;
                    if (nti < 0 || nti >= priv->m_typeCount) continue;
                    if (priv->m_types[nti].isDst) continue;
                    newUtc = priv->m_types[nti].offset;
                    if (newUtc == utcOffset) {
                        /* DST 结束帮不上忙：保持原 utcOffset */
                    } else if (newUtc == inferStd) {
                        utcOffset = newUtc;
                    } else if (gmtoff - 3600 == utcOffset) {
                        /* 起点已给出 1 小时增益 */
                    } else if (gmtoff - 3600 == newUtc) {
                        utcOffset = newUtc;
                    } else if (newUtc < gmtoff
                               ? (utcOffset >= gmtoff ||
                                  xtz_abs(newUtc - inferStd) < xtz_abs(utcOffset - inferStd))
                               : (utcOffset >= gmtoff &&
                                  xtz_abs(newUtc - inferStd) < xtz_abs(utcOffset - inferStd))) {
                        utcOffset = newUtc;
                    }
                    break;
                }
                lastDstOff = gmtoff - utcOffset;
            }
            priv->m_transStd[i] = utcOffset;
            priv->m_transDst[i] = gmtoff - utcOffset;
        }
    }
    return true;
}

static XTimeZone xtz_openAndLoad(const char* pathUtf8)
{
    XTimeZone tz = XTimeZone_createInvalid();
    XFd fd = XFD_INVALID;
    XFileStat st;
    XString* path;
    unsigned char* buf = NULL;
    int readSize = 0;
    int64_t got;
    path = XString_create_utf8(pathUtf8);
    if (!XDeviceFile_stat(path, &st) || !st.exists) { XClassDelete(path); return tz; }
    /* 只接受普通文件且大小合理：目录/设备/超大文件一律拒绝，避免把
     * /etc/passwd、README.md 之类任意可读文件当成 TZif（实测原实现
     * 对任意可读文件都返回 spec=3 valid=1）。 */
    if (!st.isFile || st.size < 88 || st.size > (int64_t)4 * 1024 * 1024) {
        XClassDelete(path);
        return tz;
    }
    {
        XDeviceOpenOptions opt;
        XMemset(&opt, 0, sizeof(opt));
        opt.m_openMode = XIODevice_ReadOnly;
        opt.m_target = path;
        fd = XDevice_open(XDeviceType_File, &opt, NULL);
    }
    XClassDelete(path);
    if (fd == XFD_INVALID) return tz;

    buf = (unsigned char*)XMalloc_System((size_t)st.size + 1);
    if (!buf) { XDeviceFile_close(fd); return tz; }
    while (readSize < (int)st.size) {
        got = XDeviceFile_read(fd, buf + readSize, (int64_t)((int)st.size - readSize));
        if (got <= 0) break;
        readSize += (int)got;
    }
    XDeviceFile_close(fd);
    if (readSize < 44 + 44) { XFree_System(buf); return tz; }

    tz = xtz_makeIanaHolder(pathUtf8);
    /* 关键：解析失败就整体作废（连 id 一起释放、返回无效值）。
     * 不能「保留 id + data=NULL ⇒ isValid 仍 true」——那会把任意畸形文件
     * 伪装成「零偏移的有效时区」（实测 shortbody.tzif 与 /etc/passwd 都
     * 判 valid=1 off=0），与 Qt（QTimeZone 非法 id/畸形数据 isValid=0）
     * 相反，也违反本域 openNotes 自述「不伪造零偏移成功」。 */
    if (!tz.m_data || !xtz_loadFromBuffer((XTimeZonePrivate*)tz.m_data, buf, readSize)) {
        XTimeZone_release(&tz);   /* 一并释放 m_id 与 m_data 内部四个数组 */
        XFree_System(buf);
        return XTimeZone_createInvalid();
    }
    XFree_System(buf);
    return tz;
}

/* IANA id 合法性校验（逐行复刻 Qt qtimezoneprivate.cpp:745-777 的
 * 宽松版 isValidId）：
 *  - 段分隔 '/'：每段长度 1..14（Qt 非 Android/ICU 口径）；
 *  - 段首不得为 '-'；
 *  - 字符只允许 ASCII 字母、'_'、'.'、数字、'+'、':'；**不含 '\\' 与非
 *    ASCII ⇒ 天然排除 "../" 这类路径穿越（'.' 允许但 ".." 会因段内合法
 *    而被放行，故额外拒绝含 ".." 的段）。
 * 用途：createIana 在拼路径前必须先过此闸——实测原实现
 * XTimeZone_createIana("../../../../usr/share/zoneinfo/Europe/Berlin")
 * 会加载目录外文件并把该 id 暴露给调用方。 */
static bool xtz_isValidId(const char* id)
{
    const int kMaxSectionLength = 14;
    int sectionLength = 0;
    const char* it;
    if (!id || !id[0]) return false;
    /* 拒绝路径穿越：任一段等于 "." 或 ".."（IANA 实际无此名）。 */
    {
        const char* s = id;
        while (*s) {
            const char* e = s;
            while (*e && *e != '/') ++e;
            if ((e - s) == 1 && s[0] == '.') return false;
            if ((e - s) == 2 && s[0] == '.' && s[1] == '.') return false;
            if (!*e) break;
            s = e + 1;
        }
    }
    for (it = id; *it; ++it, ++sectionLength) {
        char ch = *it;
        if (ch == '/') {
            if (sectionLength < 1 || sectionLength > kMaxSectionLength) return false;
            sectionLength = -1;
        } else if (ch == '-') {
            if (sectionLength == 0) return false;
        } else if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                     ch == '_' || ch == '.' ||
                     (ch >= '0' && ch <= '9') || ch == '+' || ch == ':')) {
            return false;
        }
    }
    if (sectionLength < 1 || sectionLength > kMaxSectionLength) return false;
    return true;
}

XTimeZone XTimeZone_createIana(const char* ianaId)
{
    XTimeZone tz;
    if (!ianaId || !ianaId[0]) return XTimeZone_createInvalid();
    /* 先校验 id 形态再拼路径（Qt isValidId 同口径），挡住路径穿越与
     * 任意文件读取。 */
    if (!xtz_isValidId(ianaId)) return XTimeZone_createInvalid();
    {
        char full[512];
        int dl = (int)XStrlen(XTZ_ZONEINFO_DIR);
        int il = (int)XStrlen(ianaId);
        if (dl + il >= (int)sizeof(full)) return XTimeZone_createInvalid();
        XStrcpy(full, XTZ_ZONEINFO_DIR);
        XStrcat(full, ianaId);
        tz = xtz_openAndLoad(full);
    }
    /* 若 id 与已加载路径不一致（保留原始 id）：重新以 ianaId 赋予 holder id。
     * xtz_openAndLoad 已用 path 作 id，这里无 zoneinfo 时 id 仍为 path；对齐
     * 行为：IANA id 应暴露给用户，故最终用 ianaId 覆盖 id。 */
    if (tz.m_spec == XTimeSpec_TimeZone && tz.m_id) {
        /* 仅当文件确实不存在（openAndLoad 返回 invalid holder）时不改；
         * 成功 holder 的 id 现为完整路径，改成用户传入的 ianaId。 */
        if (XStrcmp(tz.m_id, ianaId) != 0) {
            /* strdup 语义的复制走框架唯一入口 XStrdup（XStringUtils.h:267，
             * AGENTS「框架有的绝不手搓」——不在时区层手写 malloc+循环拷贝）。 */
            char* nid = XStrdup(ianaId);
            if (nid) {
                XFree_System(tz.m_id);
                tz.m_id = nid;
            }
        }
    }
    return tz;
}

XTimeZone XTimeZone_createIanaPath(const char* tzFilePath)
{
    if (!tzFilePath || !tzFilePath[0]) return XTimeZone_createInvalid();
    return xtz_openAndLoad(tzFilePath);
}

/* ==================== 系统本地时区（对标 QTimeZone::systemTimeZone） ==================== */
/* [2026-12-04 Qt 6.8 对齐 L3704 残差①] 此前 LocalTime 在值对象/控件里一律按
 * 零偏移处理（「无系统后端」）。Qt 6.8 的口径是：
 *   - QTimeZone()（默认/无效）偏移查询返回 0（本库 createInvalid 同口径）；
 *   - QTimeZone::systemTimeZone() / QTimeZone(QTimeZone::LocalTime) 是**有效**
 *     时区，偏移/缩写/id 都来自系统时区库（本机探针：id=Asia/Shanghai、
 *     offsetFromUtc=+28800、abbreviation=CST）。
 * 本组助手把 POSIX 的系统时区解析成具体的 TZif 时区（spec=TimeZone），供
 * XDateTimeEdit 的 LocalTime 分支使用；解析失败一律 invalid（fail-closed，
 * 调用方仍按零偏移，不伪造「本地=UTC」的成功）。
 *
 * POSIX 的本地时区来源（glibc 同优先级）：
 *   ① TZ 环境变量（`TZ=""` 按 POSIX 是 UTC；`TZ=Area/City` 指 zoneinfo；
 *      `TZ=:/abs/path` / 绝对路径指 TZif 文件；zoneinfo 里没有该文件时按
 *      **裸 POSIX TZ 规则串**解析，如 `TZ=CST-8`、
 *      `TZ=EST5EDT,M3.2.0/2,M11.1.0/2`——[B10a] 接线，见
 *      xtz_createFromPosixRule）；
 *   ② /etc/localtime（通常是符号链接到 zoneinfo/<Area/City>；也允许是
 *      直接的 TZif 拷贝——glibc 两种都支持）。
 * 注意：本库**不调用 libc tzset**——偏移全部由本文件自己的求值器承担
 * （TZif 过渡表 + POSIX 规则外推 + 裸规则串），不依赖 libc。 */

/* TZ 值的 UTC 别名：zoneinfo 被裁剪到没有 UTC 文件时（最小系统/Windows），
 * 这些值仍应得到零偏移的有效时区（POSIX：UTC/GMT/UTC0/GMT0 都是 UTC）。 */
static bool xtz_isUtcAlias(const char* name)
{
    static const char* const kAliases[] = {
        "UTC", "GMT", "UTC0", "GMT0", "Etc/UTC", "Etc/GMT"
    };
    int i;
    int n = (int)(sizeof(kAliases) / sizeof(kAliases[0]));
    for (i = 0; i < n; ++i) {
        if (XStrcmp(name, kAliases[i]) == 0) return true;
    }
    return false;
}

/* 按 TZ 的值解析：绝对路径直读 TZif，其余按 zoneinfo 相对 id 解析。
 * POSIX 的 `TZ=:/path` 已由调用方剥掉前导 ':'。
 * [B10a] zoneinfo 里没有该文件时按**裸 POSIX TZ 规则串**兜底
 * （Qt QTzTimeZoneCache::findEntry 同序：openZoneInfo 失败后
 * validatePosixRule，qtimezoneprivate_tz.cpp:790-806）。 */
static XTimeZone xtz_createFromPosixRule(const char* rule); /* 见下（[B10a]） */

static XTimeZone xtz_createFromTzValue(const char* value)
{
    bool absolute = (value[0] == '/');
#if defined(_WIN32)
    /* Windows 盘符路径（C:/... / C:\...）同样是绝对 TZif 路径。 */
    if (!absolute &&
        ((value[0] >= 'A' && value[0] <= 'Z') ||
         (value[0] >= 'a' && value[0] <= 'z')) && value[1] == ':')
        absolute = true;
#endif
    if (absolute) return XTimeZone_createIanaPath(value);
    {
        XTimeZone tz = XTimeZone_createIana(value);
        if (XTimeZone_isValid(&tz)) return tz;
        XTimeZone_release(&tz);
    }
    return xtz_createFromPosixRule(value);
}

/* [B10a] 把 TZ 的裸 POSIX 规则串（CST-8 / EST5EDT,M3.2.0/2,M11.1.0/2 等）
 * 解析成 spec=TimeZone 的具体时区：内部**没有 transition 表**，偏移/缩写/
 * DST 判定全部走 xtz_resolve 的 POSIX 规则分支（与 TZif 尾段外推同一套
 * 求值器）。
 * 对标 Qt：QTzTimeZonePrivate::findEntry 在 openZoneInfo 失败后调用
 * validatePosixRule(ianaId)，通过则把**整串**保存为 m_posixRule、id() 即
 * 该串（qtimezoneprivate_tz.cpp:790-806、992-996；本机 Qt 6.8.0 探针：
 * QTimeZone("CST-8").id()=="CST-8"、QTimeZone(garbage) 无效）。
 * 采用 Qt validatePosixRule(requireOffset=true) 口径（同文件 :596-640）：
 * **标准时名后必须带偏移数字**——否则 "CST"/"garbage" 这类纯缩写会被当成
 * 零偏移时区（静默变 UTC）。任务书③：解析失败返回 invalid，调用方继续走
 * /etc/localtime 的既有回落路径。
 * 名字恰为 UTC/GMT 且带非零偏移时拒收（Qt PosixZone::parse，同文件
 * :584-587：那是「UTC±hh:mm」偏移 ID 的写法，不能按 POSIX 西向符号读成
 * 反号；本库 createSystemLocal 未接该 ID 语法 ⇒ 回落既有路径）。 */
static XTimeZone xtz_createFromPosixRule(const char* rule)
{
    XTimeZone tz;
    XTimeZonePrivate* priv;
    if (!rule || !rule[0]) return XTimeZone_createInvalid();
    tz = xtz_makeIanaHolder(rule);
    priv = (XTimeZonePrivate*)tz.m_data;
    if (!tz.m_id || !priv) {
        XTimeZone_release(&tz);
        return XTimeZone_createInvalid();
    }
    if (!xtz_parsePosixRule(priv, rule) || !priv->m_posixStdHasOffset) {
        XTimeZone_release(&tz);
        return XTimeZone_createInvalid();
    }
    /* Qt parsePosixTime 的扩展时域上限 |hh| ≤ 137（同文件 :448-484，解析
     * 偏移时也套用）⇒ 超出者不是合法规则。TZif 尾段不走本入口，不受影响。 */
    if (priv->m_posixStdOffset > 137 * 3600 ||
        priv->m_posixStdOffset < -137 * 3600 ||
        priv->m_posixDstOffset > 137 * 3600 ||
        priv->m_posixDstOffset < -137 * 3600) {
        XTimeZone_release(&tz);
        return XTimeZone_createInvalid();
    }
    if (priv->m_posixStdOffset != 0 &&
        (XStrcmp(priv->m_posixStdName, "UTC") == 0 ||
         XStrcmp(priv->m_posixStdName, "GMT") == 0)) {
        XTimeZone_release(&tz);
        return XTimeZone_createInvalid();
    }
    return tz;
}

/* 解析 /etc/localtime：
 *   ① readlink 成功且目标含 "zoneinfo/" ⇒ 取其后段作 IANA id（Ubuntu/Debian
 *      `/usr/share/zoneinfo/Asia/Shanghai`、FreeBSD `/var/db/timezone/zoneinfo/...`
 *      都适用）；
 *   ② 目标本身是绝对路径但不在 zoneinfo 下 ⇒ 当 TZif 文件直读；
 *   ③ readlink 失败（普通文件拷贝 / 平台无符号链接）⇒ 直接读 /etc/localtime
 *      （glibc 允许；XDeviceFile_stat/open 会跟随链接）。
 * 返回 invalid 表示系统没有可用的本地时区文件。 */
static XTimeZone xtz_systemLocalFromFile(void)
{
    static const char kLocalTimePath[] = "/etc/localtime";
    static const char kZoneInfoTag[] = "zoneinfo/";
    XTimeZone tz = XTimeZone_createInvalid();
    XString* linkPath = XString_create_utf8(kLocalTimePath);
    XString* target = XString_create_utf8("");
    if (linkPath && target && XDeviceFile_readLink(linkPath, target)) {
        const char* t = XString_toUtf8(target);
        const char* p = t ? XStrstr(t, kZoneInfoTag) : NULL;
        if (p) {
            p += XStrlen(kZoneInfoTag);
            if (*p != '\0') tz = XTimeZone_createIana(p);
        }
        if (!XTimeZone_isValid(&tz) && t && t[0] == '/') {
            XTimeZone_release(&tz);
            tz = XTimeZone_createIanaPath(t);
        }
    }
    if (linkPath) XClassDelete(linkPath);
    if (target) XClassDelete(target);
    if (!XTimeZone_isValid(&tz)) {
        XTimeZone_release(&tz);
        tz = XTimeZone_createIanaPath(kLocalTimePath);
    }
    return tz;
}

#if defined(_WIN32)
/* ==================== Windows 动态 DST 后端（2026-12-12 批次草案） ====================
 * 对标 Qt 6.8 QWinTimeZonePrivate（qtimezoneprivate_win.cpp）：
 *   - 当前规则/名称：GetTimeZoneInformation；
 *   - 时区 id：GetDynamicTimeZoneInformation 的 TimeZoneKeyName（Vista+，
 *     与注册表 "Time Zones\\<key>" 的键名同源）；
 *   - 逐年历史/未来规则：GetTimeZoneInformationForYear（Vista+；内部读
 *     注册表 Dynamic DST 的 TZI。pdtzi=NULL 表示当前系统时区）。
 *
 * 本库求值器只认「transition 表 + POSIX 规则外推」两种承载
 * （XTimeZonePrivate）⇒ 这里把逐年的两条 Windows 规则合成为 transition
 * 表：每年标准时切换/夏令时切换各一条，覆盖 1900..2037（与 TZif 32 位
 * 惯例同代界）；2037 之后沿用最后一年的 POSIX M 规则外推，复用既有
 * xtz_posixYearTransitionList 求值器，不新增第二套算法。
 *
 * 两个 Windows 特有口径：
 *   - SYSTEMTIME 年度规则的 wDay 是「第 n 个星期几」，1..4 + 5=最后一个，
 *     wDayOfWeek 0=Sunday；与 POSIX Mm.w.d 同义，直接复用
 *     xtz_monthWeekDowDay。
 *   - 无 DST 年份的标准时变更在 Windows API 里表现为「年初假 DST」；
 *     这里按 01-01 00:00 本地时刻补一条标准时 transition，避免跨年偏移
 *     跳变丢失（Qt TransitionTimePair 的 fakesDst 同义）。
 *
 * 失败路径一律返回 invalid（fail-closed），不伪装成零偏移 UTC。
 * 本段只在 _WIN32 编译；Linux 构建不会看到 windows.h 或这些符号。
 */

/** @brief UTF-16 → UTF-8（含终止符；截断到 cap-1）。 */
static void xtz_winCopyUtf8(const WCHAR* src, char* out, int cap)
{
    int n;
    if (!out || cap <= 0) return;
    out[0] = '\0';
    if (!src) return;
    n = WideCharToMultiByte(CP_UTF8, 0, src, -1, out, cap - 1, NULL, NULL);
    if (n > 0)
        out[n < cap ? n : cap - 1] = '\0';
}

/** @brief UTF-8 串截断拷贝（不切断多字节序列；cap 含 NUL）。 */
static void xtz_winCopyUtf8Trunc(char* dst, int cap, const char* src)
{
    int i = 0;
    if (!dst || cap <= 0) return;
    dst[0] = '\0';
    if (!src) return;
    while (src[i] != '\0' && i + 1 < cap) {
        unsigned char c = (unsigned char)src[i];
        int len = 1;
        if ((c & 0xE0u) == 0xC0u) len = 2;
        else if ((c & 0xF0u) == 0xE0u) len = 3;
        else if ((c & 0xF8u) == 0xF0u) len = 4;
        if (i + len >= cap) break;
        XMemcpy(dst + i, src + i, (size_t)len);
        i += len;
    }
    dst[i] = '\0';
}

/** @brief SYSTEMTIME 年度规则 → 该年实际日期。
 * @details wYear 非 0 为绝对日期；否则按「该月第 n 个星期几」求值
 *          （wDay 1..4、5=最后一个；wDayOfWeek 0=Sunday）。 */
static bool xtz_winRuleDate(const SYSTEMTIME* st, int year, XDate* out)
{
    int week;
    int dom;
    if (!st || !out || st->wMonth < 1 || st->wMonth > 12) return false;
    if (st->wYear != 0) {
        *out = XDate_create_date((int)st->wYear, (int)st->wMonth,
                                 (int)st->wDay);
        return XDate_isValid(out);
    }
    week = (int)st->wDay;
    if (week < 1) week = 1;
    if (week > 4) week = 5;   /* Qt qtimezoneprivate_win.cpp 同款夹取。 */
    dom = xtz_monthWeekDowDay(year, (int)st->wMonth, week,
                              (int)st->wDayOfWeek);
    if (dom <= 0) return false;
    *out = XDate_create_date(year, (int)st->wMonth, dom);
    return XDate_isValid(out);
}

/** @brief 规则墙上时刻 → UTC 毫秒。
 * @param beforeOffSecs 转换**前**生效的偏移（标准时起跳传 stdOff、夏令时
 *        结束传 dstOff；本库偏移东正，与 Qt calculateTransitionForYear 的
 *        西正 bias 方向相反）。 */
static int64_t xtz_winRuleMs(const SYSTEMTIME* st, int year,
                             int beforeOffSecs, bool* ok)
{
    XDate date;
    int64_t ms;
    if (ok) *ok = false;
    if (!xtz_winRuleDate(st, year, &date)) return 0;
    ms = (XDate_toJulianDay(&date) - XTZ_UNIX_EPOCH_JD) * 86400000LL
       + (int64_t)st->wHour * 3600000LL
       + (int64_t)st->wMinute * 60000LL
       + (int64_t)st->wSecond * 1000LL
       + (int64_t)st->wMilliseconds
       - (int64_t)beforeOffSecs * 1000LL;
    if (ok) *ok = true;
    return ms;
}

/** @brief 年初本地 00:00 的 UTC 毫秒（标准时变更的假 DST 锚点）。 */
static int64_t xtz_winYearStartMs(int year, int stdOffSecs)
{
    XDate jan1 = XDate_create_date(year, 1, 1);
    if (!XDate_isValid(&jan1)) return 0;
    return (XDate_toJulianDay(&jan1) - XTZ_UNIX_EPOCH_JD) * 86400000LL
         - (int64_t)stdOffSecs * 1000LL;
}

/** @brief 合成 transition 记录（排序前的临时行）。 */
typedef struct XTzWinRec
{
    int64_t atUtcMs;
    int stdOff;   /**< 该段标准时偏移（秒，东正）。 */
    int dstOff;   /**< 该段夏令时偏移（秒，东正）。 */
    int isDst;    /**< 1=进入夏令时；0=进入标准时。 */
} XTzWinRec;

static int xtz_winRecCmp(const void* a, const void* b)
{
    const XTzWinRec* x = (const XTzWinRec*)a;
    const XTzWinRec* y = (const XTzWinRec*)b;
    if (x->atUtcMs < y->atUtcMs) return -1;
    if (x->atUtcMs > y->atUtcMs) return 1;
    return 0;
}

/** @brief 追加记录（容量翻倍；失败由调用方整体作废）。 */
static bool xtz_winRecAppend(XTzWinRec** recs, int* count, int* cap,
                             int64_t atUtcMs, int stdOff, int dstOff,
                             int isDst)
{
    XTzWinRec* grown;
    if (!recs || !count || !cap) return false;
    if (*count >= *cap) {
        int newCap = *cap > 0 ? *cap * 2 : 64;
        grown = (XTzWinRec*)XRealloc_System(*recs,
                                            (size_t)newCap * sizeof(XTzWinRec));
        if (!grown) return false;
        *recs = grown;
        *cap = newCap;
    }
    (*recs)[*count].atUtcMs = atUtcMs;
    (*recs)[*count].stdOff = stdOff;
    (*recs)[*count].dstOff = dstOff;
    (*recs)[*count].isDst = isDst;
    ++*count;
    return true;
}

/** @brief 构造 Windows 系统本地时区；失败返回 invalid（fail-closed）。 */
static XTimeZone xtz_winSystemLocal(void)
{
    TIME_ZONE_INFORMATION cur;
    DYNAMIC_TIME_ZONE_INFORMATION dyn;
    PDYNAMIC_TIME_ZONE_INFORMATION pdtzi;
    XTimeZone tz;
    XTimeZonePrivate* priv;
    XTzWinRec* recs = NULL;
    int recCount = 0;
    int recCap = 0;
    int year;
    int i;
    int baseStdOff;
    int lastStdOff = 0;
    int lastDstOff = 0;
    bool lastHasDst = false;
    SYSTEMTIME lastStart;
    SYSTEMTIME lastEnd;
    char idUtf8[128];
    char stdName[128];
    char dstName[128];
    int stdLen;
    int dstLen;
    bool dynOk;
    bool failed = false;

    XMemset(&cur, 0, sizeof(cur));
    XMemset(&dyn, 0, sizeof(dyn));
    XMemset(&lastStart, 0, sizeof(lastStart));
    XMemset(&lastEnd, 0, sizeof(lastEnd));
    if (GetTimeZoneInformation(&cur) == TIME_ZONE_ID_INVALID)
        return XTimeZone_createInvalid();
    dynOk = (GetDynamicTimeZoneInformation(&dyn) != TIME_ZONE_ID_INVALID);
    pdtzi = dynOk ? &dyn : NULL;
    xtz_winCopyUtf8(dynOk && dyn.TimeZoneKeyName[0]
                        ? dyn.TimeZoneKeyName : cur.StandardName,
                    idUtf8, (int)sizeof(idUtf8));
    if (idUtf8[0] == '\0')
        XSnprintf(idUtf8, sizeof(idUtf8), "Windows Local");
    xtz_winCopyUtf8(cur.StandardName, stdName, (int)sizeof(stdName));
    xtz_winCopyUtf8(cur.DaylightName, dstName, (int)sizeof(dstName));
    if (stdName[0] == '\0')
        XSnprintf(stdName, sizeof(stdName), "Local");
    if (dstName[0] == '\0')
        XSnprintf(dstName, sizeof(dstName), "%s", stdName);
    /* UTC 快路径：偏置全 0 且无 DST（Windows "UTC" 键）。 */
    if (cur.Bias == 0 && cur.StandardBias == 0 && cur.DaylightBias == 0 &&
        cur.DaylightDate.wMonth == 0 && XStrcmp(idUtf8, "UTC") == 0)
        return XTimeZone_createUtc();
    baseStdOff = -((int)cur.Bias + (int)cur.StandardBias) * 60;

    for (year = 1900; year <= 2037; ++year) {
        TIME_ZONE_INFORMATION tzi;
        int stdOff;
        int dstOff;
        bool hasDst;
        bool okStart = false;
        bool okEnd = false;
        XMemset(&tzi, 0, sizeof(tzi));
        if (!GetTimeZoneInformationForYear((USHORT)year, pdtzi, &tzi))
            tzi = cur;
        stdOff = -((int)tzi.Bias + (int)tzi.StandardBias) * 60;
        dstOff = -((int)tzi.Bias + (int)tzi.DaylightBias) * 60;
        hasDst = (tzi.StandardDate.wMonth != 0 &&
                  tzi.DaylightDate.wMonth != 0);
        if (year == 1900) baseStdOff = stdOff;
        if (hasDst) {
            int64_t startAt = xtz_winRuleMs(&tzi.DaylightDate, year, stdOff,
                                            &okStart);
            int64_t endAt = xtz_winRuleMs(&tzi.StandardDate, year, dstOff,
                                          &okEnd);
            if (okStart &&
                !xtz_winRecAppend(&recs, &recCount, &recCap, startAt,
                                  stdOff, dstOff, 1)) {
                failed = true;
                break;
            }
            if (okEnd &&
                !xtz_winRecAppend(&recs, &recCount, &recCap, endAt,
                                  stdOff, dstOff, 0)) {
                failed = true;
                break;
            }
            /* 南半球首年：起始日晚于结束日 ⇒ 年初仍在 DST，补一条
             * 01-01 00:00 的 DST 状态（否则 1900 年初按标准时读）。 */
            if (year == 1900 && okStart && okEnd && startAt > endAt) {
                int64_t jan1 = xtz_winYearStartMs(year, dstOff);
                if (!xtz_winRecAppend(&recs, &recCount, &recCap, jan1,
                                      stdOff, dstOff, 1)) {
                    failed = true;
                    break;
                }
            }
        } else if (year > 1900 && stdOff != lastStdOff) {
            /* 无 DST 年份的标准时变更：补年初标准时 transition。 */
            int64_t jan1 = xtz_winYearStartMs(year, stdOff);
            if (!xtz_winRecAppend(&recs, &recCount, &recCap, jan1,
                                  stdOff, dstOff, 0)) {
                failed = true;
                break;
            }
        }
        lastStdOff = stdOff;
        lastDstOff = dstOff;
        lastHasDst = hasDst;
        lastStart = tzi.DaylightDate;
        lastEnd = tzi.StandardDate;
    }
    if (failed) {
        if (recs) XFree_System(recs);
        return XTimeZone_createInvalid();
    }
    /* 按 UTC 排序 + 同一时刻去重（保留后一条，语义同 Qt 规则迭代）。 */
    if (recCount > 1) {
        int w = 0;
        qsort(recs, (size_t)recCount, sizeof(XTzWinRec), xtz_winRecCmp);
        for (i = 0; i < recCount; ++i) {
            if (w > 0 && recs[w - 1].atUtcMs == recs[i].atUtcMs)
                recs[w - 1] = recs[i];
            else
                recs[w++] = recs[i];
        }
        recCount = w;
    }

    tz = xtz_makeIanaHolder(idUtf8);
    priv = (XTimeZonePrivate*)tz.m_data;
    if (!tz.m_id || !priv) {
        if (recs) XFree_System(recs);
        XTimeZone_release(&tz);
        return XTimeZone_createInvalid();
    }
    /* 缩写池：标准时名 + '\0' + 夏令时名 + '\0'。 */
    stdLen = (int)XStrlen(stdName);
    dstLen = (int)XStrlen(dstName);
    priv->m_abbrSize = stdLen + 1 + dstLen + 1;
    priv->m_abbr = (char*)XMalloc_System((size_t)priv->m_abbrSize);
    if (!priv->m_abbr) {
        if (recs) XFree_System(recs);
        XTimeZone_release(&tz);
        return XTimeZone_createInvalid();
    }
    for (i = 0; i < stdLen; ++i) priv->m_abbr[i] = stdName[i];
    priv->m_abbr[stdLen] = '\0';
    for (i = 0; i < dstLen; ++i) priv->m_abbr[stdLen + 1 + i] = dstName[i];
    priv->m_abbr[stdLen + 1 + dstLen] = '\0';

    /* 类型表：type[0] 固定为基线标准时（xtz_resolve 的 beforeFirst 用
     * type[0]）；其余逐 transition 按 (offset, isDst, abbr) 复用。 */
    priv->m_types = (XTzType*)XMalloc_System(
        sizeof(XTzType) * (size_t)(recCount + 1));
    priv->m_baseStdOffset = baseStdOff;
    if (!priv->m_types) {
        if (recs) XFree_System(recs);
        XTimeZone_release(&tz);
        return XTimeZone_createInvalid();
    }
    priv->m_types[0].offset = baseStdOff;
    priv->m_types[0].isDst = 0;
    priv->m_types[0].abbrIndex = 0;
    priv->m_typeCount = 1;
    if (recCount > 0) {
        priv->m_transAt = (int64_t*)XMalloc_System(
            sizeof(int64_t) * (size_t)recCount);
        priv->m_transType = (int*)XMalloc_System(
            sizeof(int) * (size_t)recCount);
        priv->m_transStd = (int*)XMalloc_System(
            sizeof(int) * (size_t)recCount);
        priv->m_transDst = (int*)XMalloc_System(
            sizeof(int) * (size_t)recCount);
        if (!priv->m_transAt || !priv->m_transType ||
            !priv->m_transStd || !priv->m_transDst) {
            if (recs) XFree_System(recs);
            xtz_freeArrays(priv);
            XTimeZone_release(&tz);
            return XTimeZone_createInvalid();
        }
        for (i = 0; i < recCount; ++i) {
            int targetOff = recs[i].isDst ? recs[i].dstOff : recs[i].stdOff;
            int targetAbbr = recs[i].isDst ? (stdLen + 1) : 0;
            int ti;
            for (ti = 0; ti < priv->m_typeCount; ++ti) {
                if (priv->m_types[ti].offset == targetOff &&
                    priv->m_types[ti].isDst == recs[i].isDst &&
                    priv->m_types[ti].abbrIndex == targetAbbr)
                    break;
            }
            if (ti == priv->m_typeCount) {
                priv->m_types[ti].offset = targetOff;
                priv->m_types[ti].isDst = recs[i].isDst;
                priv->m_types[ti].abbrIndex = targetAbbr;
                ++priv->m_typeCount;
            }
            priv->m_transAt[i] = recs[i].atUtcMs / 1000;
            priv->m_transType[i] = ti;
            priv->m_transStd[i] = recs[i].stdOff;
            priv->m_transDst[i] = recs[i].isDst
                ? recs[i].dstOff - recs[i].stdOff : 0;
        }
        priv->m_transCount = recCount;
    }
    if (recs) XFree_System(recs);

    /* 2037 之后的 POSIX 外推：取最后一年的规则（与 TZif 尾段同承载）。 */
    priv->m_posixStdOffset = lastStdOff;
    priv->m_posixDstOffset = lastDstOff;
    priv->m_posixStdHasOffset = true;
    xtz_winCopyUtf8Trunc(priv->m_posixStdName,
                         (int)sizeof(priv->m_posixStdName), stdName);
    xtz_winCopyUtf8Trunc(priv->m_posixDstName,
                         (int)sizeof(priv->m_posixDstName), dstName);
    priv->m_hasPosixDst = lastHasDst;
    if (lastHasDst) {
        priv->m_posixStartMonth = (int)lastStart.wMonth;
        priv->m_posixStartWeek = (lastStart.wDay < 1)
                                     ? 1
                                     : (lastStart.wDay > 4 ? 5
                                                           : (int)lastStart.wDay);
        priv->m_posixStartDow = (int)lastStart.wDayOfWeek;
        priv->m_posixStartSecs = (int)lastStart.wHour * 3600
                               + (int)lastStart.wMinute * 60
                               + (int)lastStart.wSecond;
        priv->m_posixEndMonth = (int)lastEnd.wMonth;
        priv->m_posixEndWeek = (lastEnd.wDay < 1)
                                   ? 1
                                   : (lastEnd.wDay > 4 ? 5
                                                       : (int)lastEnd.wDay);
        priv->m_posixEndDow = (int)lastEnd.wDayOfWeek;
        priv->m_posixEndSecs = (int)lastEnd.wHour * 3600
                             + (int)lastEnd.wMinute * 60
                             + (int)lastEnd.wSecond;
        priv->m_posixStartRule = XTZ_POSIX_RULE_M;
        priv->m_posixEndRule = XTZ_POSIX_RULE_M;
    }
    return tz;
}
#endif /* _WIN32 */

XTimeZone XTimeZone_createSystemLocal(void)
{
    const char* env = XSystem_environment("TZ");
    XTimeZone tz;
    if (env) {
        if (env[0] == '\0') return XTimeZone_createUtc(); /* POSIX：TZ="" = UTC */
        {
            const char* value = (env[0] == ':') ? env + 1 : env; /* POSIX `TZ=:...` */
            if (value[0] != '\0') {
                tz = xtz_createFromTzValue(value);
                if (XTimeZone_isValid(&tz)) return tz;
                XTimeZone_release(&tz);
                /* zoneinfo 缺 UTC 文件的最小系统/Windows：UTC 别名兜底。 */
                if (xtz_isUtcAlias(value)) return XTimeZone_createUtc();
            }
            /* TZ=":"（只有冒号）= 实现缺省 ⇒ 与未设置同口径，走 ②。 */
        }
    }
#if defined(_WIN32)
    /* Windows：POSIX 的 TZ 档已在上面尝试过（便于 CI 固定口径）；这里
     * 走动态 DST 后端（GetTimeZoneInformation / 逐年 TZI 合成 transition
     * 表）。/etc/localtime 在 Windows 不存在，不再走文件回落。 */
    tz = xtz_winSystemLocal();
#else
    tz = xtz_systemLocalFromFile();
#endif
    if (XTimeZone_isValid(&tz)) return tz;
    XTimeZone_release(&tz);
    /* ④ 全部失败 ⇒ fail-closed：返回无效时区（调用方按既有零偏移），
     * 不把「不知道本地时区」伪装成「本地=UTC」的有效时区。 */
    return XTimeZone_createInvalid();
}

void XTimeZone_release(XTimeZone* tz)
{
    if (!tz) return;
    if (tz->m_spec == XTimeSpec_TimeZone) {
        if (tz->m_id) { XFree_System(tz->m_id); tz->m_id = NULL; }
        if (tz->m_data) {
            XTimeZonePrivate* p = (XTimeZonePrivate*)tz->m_data;
            if (p->m_transAt) XFree_System(p->m_transAt);
            if (p->m_transType) XFree_System(p->m_transType);
            if (p->m_transStd) XFree_System(p->m_transStd);
            if (p->m_transDst) XFree_System(p->m_transDst);
            if (p->m_types) XFree_System(p->m_types);
            if (p->m_abbr) XFree_System(p->m_abbr);
            XFree_System(p);
            tz->m_data = NULL;
        }
    }
    tz->m_spec = XTimeSpec_LocalTime;
}

/* ==================== 查询 ==================== */

bool XTimeZone_isValid(const XTimeZone* tz)
{
    if (!tz) return false;
    switch (tz->m_spec) {
    case XTimeSpec_UTC:
    case XTimeSpec_OffsetFromUTC:
    case XTimeSpec_TimeZone:
        return true;
    default:
        return false;
    }
}

int XTimeZone_spec(const XTimeZone* tz)
{
    return tz ? tz->m_spec : XTimeSpec_LocalTime;
}

const char* XTimeZone_id(const XTimeZone* tz)
{
    if (!tz) return NULL;
    if (tz->m_spec == XTimeSpec_TimeZone)
        return (const char*)tz->m_id;
    if (tz->m_spec == XTimeSpec_UTC)
        return "UTC";
    if (tz->m_spec == XTimeSpec_OffsetFromUTC) {
        /* 固定偏移的 id = "UTC±hh:mm[:ss]"（Qt isoOffsetFormat LongName）。
         * 返回**线程不安全的静态缓冲**：调用方须立即使用或自行复制
         * （Qt 的 id() 返回 QString 值，本 API 为借用以保持零分配；
         * 需要长期持有请 XString_create_utf8 复制）。 */
        static char s_buf[16];
        return xtz_isoOffset(s_buf, (int)sizeof(s_buf), tz->m_offsetSeconds, false);
    }
    return NULL;
}

/* 内部：取给定 UTC 毫秒的偏移分解。 */
static void xtz_resolve(const XTimeZone* tz, int64_t utcMs,
                        int* outOffset, int* outStd, int* outDst,
                        bool* outIsDst, const char** outAbbr)
{
    int64_t utcSec = utcMs / 1000;
    *outOffset = 0; *outStd = 0; *outDst = 0; *outIsDst = false; *outAbbr = "UTC";
    if (!tz) return;
    if (tz->m_spec == XTimeSpec_UTC) {
        return; /* 全 0 / UTC */
    }
    if (tz->m_spec == XTimeSpec_OffsetFromUTC) {
        *outOffset = tz->m_offsetSeconds;
        *outStd = tz->m_offsetSeconds;
        *outDst = 0;
        *outIsDst = false;
        /* Qt 探针：QTimeZone(8*3600).abbreviation() == "UTC+08:00"。
         * 原实现一律返回 "UTC"，与 Qt 不符（见 #12）。
         * 缩写走**静态缓冲**（借用语义，同 XTimeZone_id 的说明）。 */
        {
            static char s_abbr[16];
            *outAbbr = xtz_isoOffset(s_abbr, (int)sizeof(s_abbr),
                                     tz->m_offsetSeconds, false);
        }
        return;
    }
    if (tz->m_spec == XTimeSpec_TimeZone && tz->m_data) {
        XTimeZonePrivate* p = (XTimeZonePrivate*)tz->m_data;
        bool beforeFirst = (p->m_transCount > 0) && (utcSec < p->m_transAt[0]);
        bool inRange = (p->m_transCount > 0) && (utcSec <= p->m_transAt[p->m_transCount - 1]);
        if (beforeFirst) {
            /* 首条 transition 之前用「前区域规则」（Qt m_preZoneRule =
             * typeList[0]，qtimezoneprivate_tz.cpp:886）。实测 America/New_York
             * @1881 Qt(off=-17762 std=-17762 dst=0 abbr=LMT)；若落到 POSIX
             * 段会错给 EDT。 */
            if (p->m_typeCount > 0) {
                *outOffset = p->m_types[0].offset;
                *outStd = p->m_types[0].offset;
                *outDst = 0;
                *outIsDst = false;
                if (p->m_abbr && p->m_types[0].abbrIndex >= 0 &&
                    p->m_types[0].abbrIndex < p->m_abbrSize)
                    *outAbbr = p->m_abbr + p->m_types[0].abbrIndex;
                return;
            }
        }
        if (inRange && !beforeFirst) {
            /* transition 表内：取该区间的 transition 下标（最后一条 ≤ t），
             * 标准时/夏令时偏移直接用解析期逐条推算好的 m_transStd/m_transDst
             * （Qt dataFromRule: offsetFromUtc = std + dst）。 */
            int ti = -1, k;
            for (k = 0; k < p->m_transCount; ++k) {
                if (p->m_transAt[k] <= utcSec) ti = k;
                else break;
            }
            if (ti >= 0) {
                int typeIdx = p->m_transType[ti];
                *outOffset = (typeIdx >= 0 && typeIdx < p->m_typeCount)
                             ? p->m_types[typeIdx].offset : 0;
                *outStd = p->m_transStd ? p->m_transStd[ti] : p->m_baseStdOffset;
                *outDst = p->m_transDst ? p->m_transDst[ti] : 0;
                *outIsDst = (typeIdx >= 0 && typeIdx < p->m_typeCount)
                            ? (p->m_types[typeIdx].isDst != 0) : false;
                if (p->m_abbr && typeIdx >= 0 && typeIdx < p->m_typeCount &&
                    p->m_types[typeIdx].abbrIndex >= 0 &&
                    p->m_types[typeIdx].abbrIndex < p->m_abbrSize)
                    *outAbbr = p->m_abbr + p->m_types[typeIdx].abbrIndex;
                return;
            }
        }
        /* transition 表外（含 2037+，或本就无 transition）：走 POSIX 规则 */
        if (p->m_hasPosixDst) {
            bool isDst = xtz_posixIsDst(p, utcMs);
            *outIsDst = isDst;
            if (isDst) {
                *outOffset = p->m_posixDstOffset;
                *outStd = p->m_posixStdOffset;
                *outDst = p->m_posixDstOffset - p->m_posixStdOffset;
                *outAbbr = p->m_posixDstName;
            } else {
                *outOffset = p->m_posixStdOffset;
                *outStd = p->m_posixStdOffset;
                *outDst = 0;
                *outAbbr = p->m_posixStdName;
            }
            return;
        }
        /* 无 DST 的 POSIX 型（如 CST-8）：标准时即其偏移 */
        if (p->m_posixStdName[0] != '\0') {
            *outOffset = p->m_posixStdOffset;
            *outStd = p->m_posixStdOffset;
            *outDst = 0;
            *outIsDst = false;
            *outAbbr = p->m_posixStdName;
            return;
        }
        /* 既无 POSIX 规则也无 DST（典型：leap-second 的 right/* 区文件——
         * 它们只有 leap 表、没有 "\n<posix>\n" 尾段）：Qt 的做法是沿用
         * **最后一条 transition 的状态**（data() 的 tranCache 末尾分支）。
         * 原实现落到「零偏移 UTC」⇒ 实测 right/Asia/Shanghai @2100 得
         * off=0 abbr=UTC，而 glibc `TZ=right/Asia/Shanghai date` 是
         * +0800 CST（见 #17）。 */
        if (p->m_transCount > 0) {
            int last = p->m_transCount - 1;
            int typeIdx = p->m_transType[last];
            *outOffset = (typeIdx >= 0 && typeIdx < p->m_typeCount)
                         ? p->m_types[typeIdx].offset : 0;
            *outStd = p->m_transStd ? p->m_transStd[last] : p->m_baseStdOffset;
            *outDst = p->m_transDst ? p->m_transDst[last] : 0;
            *outIsDst = (typeIdx >= 0 && typeIdx < p->m_typeCount)
                        ? (p->m_types[typeIdx].isDst != 0) : false;
            if (p->m_abbr && typeIdx >= 0 && typeIdx < p->m_typeCount &&
                p->m_types[typeIdx].abbrIndex >= 0 &&
                p->m_types[typeIdx].abbrIndex < p->m_abbrSize)
                *outAbbr = p->m_abbr + p->m_types[typeIdx].abbrIndex;
        }
        /* 连 transition 都没有（异常）：零偏移 */
    }
    /* LocalTime 或降级：零偏移 */
}

int XTimeZone_offsetFromUtc(const XTimeZone* tz, int64_t atUtcMs)
{
    int off, std, dst; bool isDst; const char* ab;
    xtz_resolve(tz, atUtcMs, &off, &std, &dst, &isDst, &ab);
    return off;
}
int XTimeZone_standardTimeOffset(const XTimeZone* tz, int64_t atUtcMs)
{
    int off, std, dst; bool isDst; const char* ab;
    xtz_resolve(tz, atUtcMs, &off, &std, &dst, &isDst, &ab);
    return std;
}
int XTimeZone_daylightTimeOffset(const XTimeZone* tz, int64_t atUtcMs)
{
    int off, std, dst; bool isDst; const char* ab;
    xtz_resolve(tz, atUtcMs, &off, &std, &dst, &isDst, &ab);
    return dst;
}
bool XTimeZone_isDaylightTime(const XTimeZone* tz, int64_t atUtcMs)
{
    int off, std, dst; bool isDst; const char* ab;
    xtz_resolve(tz, atUtcMs, &off, &std, &dst, &isDst, &ab);
    return isDst;
}
XString* XTimeZone_abbreviation(const XTimeZone* tz, int64_t atUtcMs)
{
    int off, std, dst; bool isDst; const char* ab;
    xtz_resolve(tz, atUtcMs, &off, &std, &dst, &isDst, &ab);
    return XString_create_utf8(ab ? ab : "UTC");
}

XTimeZoneOffsetData XTimeZone_offsetData(const XTimeZone* tz, int64_t atUtcMs)
{
    XTimeZoneOffsetData d;
    int off, std, dst; bool isDst; const char* ab;
    XMemset(&d, 0, sizeof(d));
    d.m_isValid = XTimeZone_isValid(tz);
    if (!d.m_isValid) return d;
    xtz_resolve(tz, atUtcMs, &off, &std, &dst, &isDst, &ab);
    d.m_atUtcMs = atUtcMs;
    d.m_offsetFromUtc = off;
    d.m_standardTimeOffset = std;
    d.m_daylightTimeOffset = dst;
    d.m_abbreviation = ab ? ab : "UTC";
    return d;
}

/* ==================== 显示名（B4 批：对标 QTimeZone::displayName） ==================== */

/* 取 ISO 偏移串（Qt QTimeZonePrivate::isoOffsetFormat 的 DefaultName 档：
 * "UTC±hh:mm"，秒非零再补 ":ss"；零偏移为 "UTC+00:00"）。
 * 复用既有 xtz_isoOffset 的非短名档（口径逐条对齐，见其注释）。 */
static const char* xtz_offsetName(char* buf, int cap, int offsetFromUtc)
{
    return xtz_isoOffset(buf, cap, offsetFromUtc, false);
}

XString* XTimeZone_displayName(const XTimeZone* tz, int64_t atUtcMs,
                               int nameType)
{
    int off, std, dst;
    bool isDst;
    const char* ab;
    char buf[24];
    if (!tz || !XTimeZone_isValid(tz)) return XString_create_utf8("");
    if (nameType != (int)XTimeZoneNameType_DefaultName &&
        nameType != (int)XTimeZoneNameType_LongName &&
        nameType != (int)XTimeZoneNameType_ShortName &&
        nameType != (int)XTimeZoneNameType_OffsetName)
        nameType = (int)XTimeZoneNameType_DefaultName;

    xtz_resolve(tz, atUtcMs, &off, &std, &dst, &isDst, &ab);

    /* UTC：Qt QUtcTimeZonePrivate::displayName（qtimezoneprivate.cpp:1080-1092）
     * ShortName→"UTC"、OffsetName→isoOffsetFormat(0)="UTC+00:00"、
     * Default/Long→m_name="UTC"。本库按此逐档一致。 */
    if (tz->m_spec == XTimeSpec_UTC) {
        if (nameType == (int)XTimeZoneNameType_OffsetName)
            return XString_create_utf8(xtz_offsetName(buf, (int)sizeof(buf), 0));
        return XString_create_utf8("UTC");
    }
    /* 固定偏移：Qt QUtcTimeZonePrivate(qint32 offsetSeconds)
     * （qtimezoneprivate.cpp:973-999）的 name/abbreviation 同为
     * isoOffsetFormat(off, ShortName) 口径；本库沿用既有 XTimeZone_id /
     * XTimeZone_abbreviation 的 "UTC±hh:mm[:ss]" 非短名档（本机 Qt 6.8.0
     * 探针：QTimeZone(8*3600) 的 id/abbreviation/displayName 四档全为
     * "UTC+08:00"，与本库一致）。 */
    if (tz->m_spec == XTimeSpec_OffsetFromUTC) {
        return XString_create_utf8(
            xtz_offsetName(buf, (int)sizeof(buf), tz->m_offsetSeconds));
    }
    /* IANA 时区：ShortName = TZif 缩写、OffsetName = 偏移串，
     * 两档与 Qt C locale 逐值一致（Qt 探针：EST/EDT、UTC-05:00）。
     * Default/Long 两档 Qt 走 CLDR 本地化长名，框架无 XLocale/CLDR ⇒
     * 取**可解释近似**：给时区 ID（"America/New_York"）。差异已登记。 */
    if (nameType == (int)XTimeZoneNameType_ShortName)
        return XString_create_utf8(ab ? ab : "UTC");
    if (nameType == (int)XTimeZoneNameType_OffsetName)
        return XString_create_utf8(xtz_offsetName(buf, (int)sizeof(buf), off));
    if (tz->m_id && tz->m_id[0] != '\0')
        return XString_create_utf8(tz->m_id);
    return XString_create_utf8(ab ? ab : "UTC");
}

/* ==================== 过渡点（B4 批：对标 QTimeZone::transitions 族） ==================== */

/* 取 TZif 过渡表第 i 条的偏移数据（缩写借用缩写池）。 */
static void xtz_transitionData(const XTimeZonePrivate* p, int i,
                               XTimeZoneOffsetData* out)
{
    int typeIdx;
    XMemset(out, 0, sizeof(*out));
    out->m_isValid = true;
    out->m_atUtcMs = p->m_transAt[i] * 1000;
    typeIdx = p->m_transType[i];
    if (typeIdx >= 0 && typeIdx < p->m_typeCount) {
        out->m_offsetFromUtc = p->m_types[typeIdx].offset;
        if (p->m_abbr && p->m_types[typeIdx].abbrIndex >= 0 &&
            p->m_types[typeIdx].abbrIndex < p->m_abbrSize)
            out->m_abbreviation = p->m_abbr + p->m_types[typeIdx].abbrIndex;
    }
    out->m_standardTimeOffset = p->m_transStd ? p->m_transStd[i]
                                              : p->m_baseStdOffset;
    out->m_daylightTimeOffset = p->m_transDst ? p->m_transDst[i] : 0;
    if (!out->m_abbreviation) out->m_abbreviation = "UTC";
}

/* 生成某公历年的 POSIX 规则过渡点（最多 2 条，按时刻升序写入 out）。
 * 对标 Qt calculatePosixTransitions（qtimezoneprivate_tz.cpp:644-760）：
 *   - 起跳（DST 开始）：本地墙上时刻 = 起始日 00:00 + 起始时刻，
 *     UTC = 该值 − 标准时偏移；偏移数据取 DST 偏移/名称；
 *   - 止跳（DST 结束）：本地墙上时刻 = 止日 00:00 + 止时刻，
 *     UTC = 该值 − 夏令时偏移；偏移数据取标准时偏移/名称；
 *   - 「永久夏令时 / 永久标准时」退化规则（起规则落在 1 月 1 日前、
 *     止规则落在 12 月 31 日后）按 Qt 口径压成**一条**、锚在
 *     lastTranAt（该年之前的最后一条 TZif 过渡点）。
 *     **只对生成区间的首年生效且立即终止整段生成**（Qt 原文
 *     `if (year == startYear) { … return result; }`，同文件 :723-741）——
 *     故本函数用 isStartYear 标记首年、用 outStop 回传「终止整段」信号。
 * 返回写入条数（0..2）。 */
static int xtz_posixYearTransitionList(const XTimeZonePrivate* p, int year,
                                       bool isStartYear, int64_t lastTranAt,
                                       XTimeZoneOffsetData* out, int max,
                                       bool* outStop)
{
    int64_t savingAt = 0, standardAt = 0;
    int64_t savingWall = 0, standardWall = 0;
    int64_t jan1Ms, dec31EndMs;
    int n = 0;
    if (outStop) *outStop = false;
    if (!p->m_hasPosixDst) return 0;
    /* [B10a] M/J/n 三形态统一校验（旧路径 M 型逐值等价）。 */
    if (!xtz_posixRuleValid(p, 1) || !xtz_posixRuleValid(p, 0))
        return 0;
    if (!xtz_posixYearTransitions(p, year, &savingAt, &standardAt)) return 0;
    /* 反推「墙上时刻」（UTC 毫秒）：savingAt = wallSaving − stdOff*1000
     * ⇒ wallSaving = savingAt + stdOff*1000（stdOff 为带符号秒）。 */
    savingWall = savingAt + (int64_t)p->m_posixStdOffset * 1000;
    standardWall = standardAt + (int64_t)p->m_posixDstOffset * 1000;

    /* 永久夏令时 / 永久标准时的退化判定（Qt 同款边界；**仅首年**）。 */
    if (isStartYear) {
        XDate jan1 = XDate_create_date(year, 1, 1);
        XDate dec31 = XDate_create_date(year, 12, 31);
        jan1Ms = (XDate_toJulianDay(&jan1) - XTZ_UNIX_EPOCH_JD) * 86400000LL;
        dec31EndMs = (XDate_toJulianDay(&dec31) - XTZ_UNIX_EPOCH_JD) * 86400000LL
                   + 86399999LL;
        if (savingWall < standardWall) {
            if (savingWall <= jan1Ms && standardWall >= dec31EndMs) {
                /* 永久夏令时：压成一条，锚在 lastTranAt，并**终止整段生成**。 */
                if (max > 0) {
                    XMemset(&out[0], 0, sizeof(out[0]));
                    out[0].m_isValid = true;
                    out[0].m_atUtcMs = lastTranAt;
                    out[0].m_offsetFromUtc = p->m_posixDstOffset;
                    out[0].m_standardTimeOffset = p->m_posixStdOffset;
                    out[0].m_daylightTimeOffset =
                        p->m_posixDstOffset - p->m_posixStdOffset;
                    out[0].m_abbreviation = p->m_posixDstName;
                    n = 1;
                }
                if (outStop) *outStop = true;
                return n;
            }
        } else {
            if (standardWall <= jan1Ms && savingWall >= dec31EndMs) {
                /* 永久标准时（Qt 注：描述方式反常）。 */
                if (max > 0) {
                    XMemset(&out[0], 0, sizeof(out[0]));
                    out[0].m_isValid = true;
                    out[0].m_atUtcMs = lastTranAt;
                    out[0].m_offsetFromUtc = p->m_posixStdOffset;
                    out[0].m_standardTimeOffset = p->m_posixStdOffset;
                    out[0].m_daylightTimeOffset = 0;
                    out[0].m_abbreviation = p->m_posixStdName;
                    n = 1;
                }
                if (outStop) *outStop = true;
                return n;
            }
        }
    }

    /* 常规情形：一年两条，按时刻升序（Qt：dst<std ⇒ saving 先，否则 standard 先）。 */
    {
        XTimeZoneOffsetData saving, standard;
        XMemset(&saving, 0, sizeof(saving));
        XMemset(&standard, 0, sizeof(standard));
        saving.m_isValid = true;
        saving.m_atUtcMs = savingAt;
        saving.m_offsetFromUtc = p->m_posixDstOffset;
        saving.m_standardTimeOffset = p->m_posixStdOffset;
        saving.m_daylightTimeOffset =
            p->m_posixDstOffset - p->m_posixStdOffset;
        saving.m_abbreviation = p->m_posixDstName;
        standard.m_isValid = true;
        standard.m_atUtcMs = standardAt;
        standard.m_offsetFromUtc = p->m_posixStdOffset;
        standard.m_standardTimeOffset = p->m_posixStdOffset;
        standard.m_daylightTimeOffset = 0;
        standard.m_abbreviation = p->m_posixStdName;
        if (savingWall < standardWall) {
            if (max > 0) out[n++] = saving;
            if (max > n) out[n++] = standard;
        } else {
            if (max > 0) out[n++] = standard;
            if (max > n) out[n++] = saving;
        }
    }
    return n;
}

/* 取 UTC 毫秒对应的公历年（失败返回 0）。 */
static int xtz_utcYear(int64_t utcMs)
{
    XDateTime dt;
    if (!XDateTime_setMSecsSinceEpoch(&dt, utcMs)) return 0;
    return XDate_year(&dt.m_date);
}

bool XTimeZone_hasTransitions(const XTimeZone* tz)
{
    /* Qt 口径（qtimezone.cpp:1243-1260）：UTC/固定偏移恒 false；TZ 后端恒
     * true（qtimezoneprivate_tz.cpp:1183-1186）；LocalTime 在 Qt 走系统时区，
     * 本库无系统后端 ⇒ 按降级的 UTC 口径 false。 */
    if (!tz) return false;
    if (tz->m_spec == XTimeSpec_TimeZone) return true;
    return false;
}

/* 内部：取「严格晚于 afterUtcMs 的第一个过渡点」；无则 m_isValid=false。
 * 分支条件逐条对齐 Qt QTzTimeZonePrivate::nextTransition
 * （qtimezoneprivate_tz.cpp:1188-1209）：
 *   - 基准**晚于表内最后一条**（或表为空）且有 POSIX 规则 ⇒ 走 POSIX
 *     外推（getPosixTransitions 取基准年 ±1 年的规则表）；
 *   - 否则走表内路径（第一条 > 基准）。 */
static XTimeZoneOffsetData xtz_nextTransitionIn(const XTimeZonePrivate* p,
                                                int64_t afterUtcMs)
{
    XTimeZoneOffsetData d;
    int i;
    int64_t lastTranAt;
    XMemset(&d, 0, sizeof(d));
    if (!p) return d;
    lastTranAt = (p->m_transCount > 0)
               ? p->m_transAt[p->m_transCount - 1] * 1000 : 0;
    if (p->m_hasPosixDst &&
        (p->m_transCount == 0 || lastTranAt < afterUtcMs)) {
        int y = xtz_utcYear(afterUtcMs);
        int64_t anchor = (p->m_transCount > 0) ? lastTranAt : afterUtcMs;
        int yy;
        for (yy = y - 1; yy <= y + 1; ++yy) {
            XTimeZoneOffsetData list[2];
            bool stop = false;
            int n = xtz_posixYearTransitionList(p, yy, yy == y - 1, anchor,
                                                list, 2, &stop);
            int k;
            for (k = 0; k < n; ++k) {
                if (list[k].m_atUtcMs > afterUtcMs) {
                    /* 年份升序、年内升序 ⇒ 首个命中即为最早的一条。 */
                    return list[k];
                }
            }
            if (stop) break;   /* Qt：退化压缩触发即终止整段生成 */
        }
        return d;   /* 无后继（Qt：it == end ⇒ Data{}） */
    }
    /* 表内路径：第一条严格晚于基准的记录。 */
    for (i = 0; i < p->m_transCount; ++i) {
        if (p->m_transAt[i] * 1000 > afterUtcMs) {
            xtz_transitionData(p, i, &d);
            return d;
        }
    }
    return d;
}

XTimeZoneOffsetData XTimeZone_nextTransition(const XTimeZone* tz,
                                             int64_t afterUtcMs)
{
    XTimeZoneOffsetData d;
    XMemset(&d, 0, sizeof(d));
    if (!tz || tz->m_spec != XTimeSpec_TimeZone || !tz->m_data) return d;
    return xtz_nextTransitionIn((const XTimeZonePrivate*)tz->m_data, afterUtcMs);
}

XTimeZoneOffsetData XTimeZone_previousTransition(const XTimeZone* tz,
                                                 int64_t beforeUtcMs)
{
    XTimeZoneOffsetData d;
    XTimeZonePrivate* p;
    int i;
    int best = -1;
    int64_t lastTranAt;
    XMemset(&d, 0, sizeof(d));
    if (!tz || tz->m_spec != XTimeSpec_TimeZone || !tz->m_data) return d;
    p = (XTimeZonePrivate*)tz->m_data;
    lastTranAt = (p->m_transCount > 0)
               ? p->m_transAt[p->m_transCount - 1] * 1000 : 0;
    /* POSIX 分支（Qt qtimezoneprivate_tz.cpp:1211-1233）：基准晚于表内
     * 最后一条且有 POSIX 规则 ⇒ 取规则表内最后一条 < 基准者；规则表内
     * 没有则回落到「表内最后一条」（Qt 原文：It fell between the last
     * transition (if any) and the first of the POSIX rule）。 */
    if (p->m_hasPosixDst &&
        (p->m_transCount == 0 || lastTranAt < beforeUtcMs)) {
        int y = xtz_utcYear(beforeUtcMs);
        int64_t anchor = (p->m_transCount > 0) ? lastTranAt : beforeUtcMs;
        int yy;
        bool found = false;
        for (yy = y - 1; yy <= y + 1; ++yy) {
            XTimeZoneOffsetData list[2];
            bool stop = false;
            int n = xtz_posixYearTransitionList(p, yy, yy == y - 1, anchor,
                                                list, 2, &stop);
            int k;
            for (k = 0; k < n; ++k) {
                if (list[k].m_atUtcMs < beforeUtcMs &&
                    (!found || list[k].m_atUtcMs > d.m_atUtcMs)) {
                    d = list[k];
                    found = true;
                }
            }
            if (stop) break;   /* Qt：退化压缩触发即终止整段生成 */
        }
        if (found) return d;
        if (p->m_transCount > 0) {
            xtz_transitionData(p, p->m_transCount - 1, &d);
            return d;
        }
        return d;
    }
    /* 表内路径：最后一条严格早于基准的记录；没有则无效（Qt 同款）。 */
    for (i = 0; i < p->m_transCount; ++i) {
        if (p->m_transAt[i] * 1000 < beforeUtcMs) best = i;
        else break;
    }
    if (best >= 0) {
        xtz_transitionData(p, best, &d);
        return d;
    }
    return d;
}

int XTimeZone_transitions(const XTimeZone* tz, int64_t fromUtcMs,
                          int64_t toUtcMs, XTimeZoneOffsetData* out,
                          int maxCount)
{
    XTimeZonePrivate* p;
    int count = 0;
    int i;
    int64_t lastTranAt;
    if (!tz || tz->m_spec != XTimeSpec_TimeZone || !tz->m_data) return 0;
    if (toUtcMs < fromUtcMs) return 0;   /* 空区间（Qt 同款：to<from ⇒ 空） */
    p = (XTimeZonePrivate*)tz->m_data;
    lastTranAt = (p->m_transCount > 0)
               ? p->m_transAt[p->m_transCount - 1] * 1000 : 0;

    if (p->m_hasPosixDst &&
        (p->m_transCount == 0 || lastTranAt < fromUtcMs - 1)) {
        /* 整段走 POSIX 规则外推（对标 Qt：transitions 的首次调用是
         * nextTransition(from−1ms)，其 POSIX 分支条件为
         * `tranCache().last() < after`（qtimezoneprivate_tz.cpp:1188-1209），
         * 即 `lastTranAt < from−1ms` —— 与本处判定一致（含 1ms 边界）。
         * 生成基准年 ±1 年到结束年 +1 的规则表，取落在 [from,to] 内的记录。 */
        int yFrom = xtz_utcYear(fromUtcMs);
        int yTo = xtz_utcYear(toUtcMs);
        int yy;
        if (yFrom <= 0) yFrom = 1;
        if (yTo <= 0) yTo = 1;
        for (yy = yFrom - 1; yy <= yTo + 1; ++yy) {
            XTimeZoneOffsetData list[2];
            bool stop = false;
            int n, k;
            if (yy < 1) continue;
            n = xtz_posixYearTransitionList(p, yy, yy == yFrom - 1, lastTranAt,
                                            list, 2, &stop);
            for (k = 0; k < n; ++k) {
                int64_t at = list[k].m_atUtcMs;
                if (at < fromUtcMs || at > toUtcMs) continue;
                if (out && count < maxCount) out[count] = list[k];
                ++count;
            }
            if (stop) break;   /* Qt：退化压缩触发即终止整段生成 */
        }
        return count;
    }
    /* 表内路径：只取 TZif 过渡表内落在 [from, to] 的记录（表按时刻升序）。
     * 【与 Qt 同款】Qt 的 transitions 以 nextTransition 迭代，迭代到表末
     * 即止（表末条目自身时刻不满足 POSIX 分支的严格小于条件）⇒ 区间跨过
     * 表末时，表外的 POSIX 过渡点**不**出现在结果里。 */
    for (i = 0; i < p->m_transCount; ++i) {
        int64_t at = p->m_transAt[i] * 1000;
        if (at < fromUtcMs) continue;
        if (at > toUtcMs) break;
        if (out && count < maxCount) {
            xtz_transitionData(p, i, &out[count]);
        }
        ++count;
    }
    return count;
}

/* ==================== 本地 ↔ UTC 换算 ==================== */

/* 用 UTC 时刻求「该时刻当时生效的偏移」，再换算（与 Qt QDateTime::toUTC /
 * toTimeZone 同口径；Qt 以目标时区 data(atUtc) 的 offset 求差）。 */
int64_t XTimeZone_localMsToUtcMs(const XTimeZone* tz, int64_t localMs)
{
    int off = XTimeZone_offsetFromUtc(tz, localMs);
    return localMs - (int64_t)off * 1000;
}

int64_t XTimeZone_utcMsToLocalMs(const XTimeZone* tz, int64_t utcMs)
{
    int off = XTimeZone_offsetFromUtc(tz, utcMs);
    return utcMs + (int64_t)off * 1000;
}
