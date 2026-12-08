/**
 * @file       XLocale.h
 * @brief      最小区域设置层：只提供「每周首日」（firstDayOfWeek）这一项的
 *             真实区域来源（对标 QLocale::firstDayOfWeek）。
 * @details    范围刻意收窄：本模块**不**造完整 QLocale（数字/日期/时间/货币
 *             格式、排序、语言名等全部超出范围）。它只回答一个问题——给定
 *             区域名（BCP 47 / POSIX 风格，如 "zh_CN"、"en_US"），该地区的
 *             每周首日是星期几（1=Monday..7=Sunday）。这正是 Qt 6.8
 *             QCalendarModel 构造时 `m_firstDay(QLocale().firstDayOfWeek())`
 *             （qcalendarwidget.cpp:945）与 LocaleChange 时
 *             `setFirstColumnDay(locale().firstDayOfWeek())`
 *             （qcalendarwidget.cpp:3102）所依赖的唯一事实。
 *
 *             数据来源：Qt 6.8.3 的 `qlocale_data_p.h` 表 `locale_data[]`
 *             末段 `dow1st` 列（源数据为 Unicode CLDR weekData）。本文件的
 *             地区码表由该表逐行导出：**默认值 Monday(1)**；
 *             Sunday(7) / Saturday(6) / Friday(5) 的地区按导出的 CLDR
 *             清单列出；未在表中出现的地区（含无人区/特殊区）按 CLDR 的
 *             默认值 Monday(1)。取数时两者叠加：先查 Sunday/Saturday/
 *             Friday 集，都不匹配则 Monday——这与 CLDR `firstDay` 的
 *             root 值为 mon 一致。
 *
 *             为什么是 header-only（static inline）：GAP-02 的实现约束是
 *             「不改 CMakeLists.txt」。XGui 的源文件由
 *             `file(GLOB_RECURSE ...)` 收编且**无 CONFIGURE_DEPENDS**，
 *             新增 .c 不会被自动编进主库 ⇒ 本层全部做成 static inline 纯
 *             函数，放进已被 glob 的 `Application/` 目录，随 include 它的
 *             翻译单元（`XCalendarWidget.c`、对齐测试）自然落地，不需要
 *             主线程改 CMakeLists。
 *
 *             参数解析：接受 `zh_CN` / `zh-CN` / `en_US` / `en-US` /
 *             `zh_CN.UTF-8` / `C` 等写法——从语言子标签之后的第一个
 *             `_` 或 `-` 取地区码（两字母或三字母数字），大小写不敏感。
 *             区域名缺失（`NULL`/空串/`C`/`POSIX`/只有语言码）时取 CLDR
 *             默认 Monday(1)（与 QLocale() C locale 的 `dow1st=1` 一致）。
 *
 * @author     XinYueC 团队
 */
#ifndef XLOCALE_H
#define XLOCALE_H

#if XGUI_ON

#include <stddef.h>
#include "XGuiConfig.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 每周首日取值域（与 Qt::DayOfWeek 数值一致：1=Monday..7=Sunday）。 */
#define XLOCALE_FIRST_DAY_MIN 1
#define XLOCALE_FIRST_DAY_MAX 7

/* ---- CLDR weekData（经 Qt 6.8.3 qlocale_data_p.h 的 dow1st 列核对）---- */

/** @brief 每周首日 = Sunday(7) 的地区码（两位，连排；每 2 字符一个码）。 */
static const char xlocale_fd_sunday[] =
    "AGASBDBRBSBTBWBZCACODMDOETGTGUHKHNIDILINJMJPKEKHKRLAMHMMMOMTMXMZNINP"
    "PAPEPHPKPRPTPYSASGSVTHTTTWUMUSVEVIWSYEZAZW";

/** @brief 每周首日 = Saturday(6) 的地区码（阿拉伯 LOTR 地区）。 */
static const char xlocale_fd_saturday[] =
    "AFBHDJDZEGIQIRJOKWLYOMQASDSY";

/** @brief 每周首日 = Friday(5) 的地区码（马尔代夫）。 */
static const char xlocale_fd_friday[] = "MV";

/** @brief 在连排表里查找两字母地区码（大小写不敏感）。 */
static inline int xlocale_hasTerritory(const char* blob, const char* code,
                                       size_t len)
{
    size_t i;
    if (!blob || !code || len != 2) return 0;
    for (i = 0; blob[i] && blob[i + 1]; i += 2) {
        char a = blob[i], b = blob[i + 1];
        char ca = code[0], cb = code[1];
        if (ca >= 'a' && ca <= 'z') ca = (char)(ca - ('a' - 'A'));
        if (cb >= 'a' && cb <= 'z') cb = (char)(cb - ('a' - 'A'));
        if (a == ca && b == cb) return 1;
    }
    return 0;
}

/**
 * @brief      把区域名解析为「每周首日」（1=Monday..7=Sunday）。
 * @details    解析规则：
 *             ① `localeUtf8` 为 NULL/空串 ⇒ CLDR 默认 Monday(1)；
 *             ② POSIX 修饰（`C`/`POSIX`，含 `C.UTF-8`）⇒ Monday(1)；
 *             ③ 语言码之后找 `_` 或 `-` 分隔符取地区码（跳过 `@` 之后的
 *                modifier 与 `.` 之后的 charset）；地区码两字母 ⇒ 查表；
 *             ④ 三字母地区码（如 `en_840`）无法映射 ⇒ Monday(1)（本表的
 *                最小实现只覆盖 ISO 3166-1 alpha-2，与 Qt 的 territory
 *                code list 一致）；
 *             ⑤ 未命中任何例外集 ⇒ Monday(1)（CLDR root 值）。
 * @param      localeUtf8 区域名（UTF-8）；可为 NULL。
 * @return     1..7（1=Monday..7=Sunday）；恒在合法区间内。
 */
static inline int XLocale_firstDayOfWeek(const char* localeUtf8)
{
    const char* p;
    const char* sep;
    char code[2];
    size_t len = 0;
    if (!localeUtf8 || !localeUtf8[0]) return 1;
    /* C / POSIX（含 "C.UTF-8"）：与 QLocale C locale 一致 = Monday。 */
    if ((localeUtf8[0] == 'C' || localeUtf8[0] == 'P' ||
         localeUtf8[0] == 'c' || localeUtf8[0] == 'p')) {
        /* 仅当整个语言子标签就是 C/POSIX（长度 1 或后面接 . / @ / _ / -）。 */
        char c1 = localeUtf8[1];
        if (c1 == '\0' || c1 == '.' || c1 == '@' || c1 == '_' || c1 == '-')
            return 1;
    }
    /* 找语言子标签之后的第一个 '_' 或 '-'（地区分隔符）。 */
    sep = NULL;
    for (p = localeUtf8; *p && *p != '.' && *p != '@'; ++p) {
        if (*p == '_' || *p == '-') { sep = p; break; }
    }
    if (!sep) return 1; /* 只有语言码：回 CLDR 默认。 */
    p = sep + 1;
    while (*p == '_' || *p == '-') ++p;
    while (*p && *p != '.' && *p != '@' && len < 2) {
        code[len++] = *p++;
    }
    if (len != 2) return 1;
    if (xlocale_hasTerritory(xlocale_fd_sunday, code, len)) return 7;
    if (xlocale_hasTerritory(xlocale_fd_saturday, code, len)) return 6;
    if (xlocale_hasTerritory(xlocale_fd_friday, code, len)) return 5;
    return 1;
}

/**
 * @brief      从区域名取「每周首日」并保证落在 [1,7]。
 * @details    对 XLocale_firstDayOfWeek 的结果做一次防御性钳位——即使未来
 *             扩展映射表写错值，也不会把非法首日送进日历网格旋转公式。
 * @param      localeUtf8 区域名（UTF-8）；可为 NULL。
 * @return     1..7。
 */
static inline int XLocale_firstDayOfWeekClamped(const char* localeUtf8)
{
    int d = XLocale_firstDayOfWeek(localeUtf8);
    if (d < XLOCALE_FIRST_DAY_MIN) return XLOCALE_FIRST_DAY_MIN;
    if (d > XLOCALE_FIRST_DAY_MAX) return XLOCALE_FIRST_DAY_MAX;
    return d;
}

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XLOCALE_H */
