/**
 * @file       XTimeZone.h
 * @brief      XTimeZone 时区值对象（对标 Qt 6.8 QTimeZone）。
 * @details    对标 Qt 6.8 原文（qtimezone.h / qtimezone.cpp /
 *             qtimezoneprivate_tz.cpp / qtimezoneprivate.cpp）：
 *             - qtimezone.h:25-247 QTimeZone 公共 API（IANA 构造、固定偏移
 *               构造、offsetFromUtc/standardTimeOffset/daylightTimeOffset/
 *               isDaylightTime/abbreviation/id/isValid 等）；
 *             - qtimezone.cpp:418-470 默认构造 = 无效、QTimeZone(int) = 固定
 *               偏移（范围 ±16h）、QTimeZone(ianaId) 经系统后端解析；
 *             - qtimezoneprivate_tz.cpp:150-410 TZif v2/v3 解析（transitions/
 *               types/abbreviations + POSIX 规则外推）；
 *             - qtimezoneprivate.cpp:705-738 isValidId（IANA 命名规则）。
 *
 *             【所有权契约（AGENTS.md 铁律 4/8）】
 *             - UTC（spec=UTC）、固定偏移（spec=OffsetFromUTC）为**值对象**，
 *               内部无堆资源，按值传递/返回，无需 create/delete（与 Qt 的
 *               ShortData 语义一致，qtimezone.h:83 QTimeZone(ShortData)）；
 *             - IANA 时区（spec=TimeZone，读 /usr/share/zoneinfo 或内建 UTC
 *               表）为**拥有堆资源**的句柄：由 XTimeZone_create_iana /
 *               XTimeZone_create_iana_path 创建，**必须** XTimeZone_release
 *               释放（对应类型带 _ref/_move 三态）。spec=LocalTime 的值对象
 *               仍按**无效时区**口径（Qt 默认 QTimeZone()：isValid=false、
 *               偏移查询 0）；需要「系统本地时区」时走
 *               **XTimeZone_createSystemLocal**（对标 Qt
 *               QTimeZone::systemTimeZone()/QTimeZone(QTimeZone::LocalTime)，
 *               2026-12-04 接线：POSIX 读 TZ + /etc/localtime 的 TZif；
 *               Windows 动态 DST 后端 2026-12-12 草案接入，见 openNotes）。
 *
 *             【本轮交付的最小可信子集，且完整可用、有断言、不破坏既有
 *             XDateTime 行为】
 *             ① UTC 固定偏移：offsetFromUtc/standardTimeOffset/
 *                daylightTimeOffset/isDaylightTime/abbreviation/id/isValid；
 *             ② IANA TZif v2/v3 解析：transitions + types + abbreviations +
 *                POSIX 规则外推（覆盖 2037 之后 Qt 的重复口径，已与本机 Qt
 *                6.8.0 实跑对拍）；
 *             ③ 控件联动所需查询 API（offsetData/abbreviation 按 UTC 时刻）。
 *
 *             【B4 批补齐（时区/历法残余域）】
 *             ④ displayName（对标 QTimeZone::displayName）：框架无 XLocale/
 *                CLDR ⇒ ShortName/OffsetName 两档与 Qt C locale **逐值一致**，
 *                DefaultName/LongName 走**可解释近似**（IANA 给时区 ID，
 *                UTC/固定偏移给与 Qt 一致的串）——近似口径见
 *                XTimeZone_displayName 的 @details 与本文件 @note。
 *             ⑤ 过渡点族：hasTransitions / nextTransition /
 *                previousTransition / transitions(from,to)（对标 Qt 6.8 的
 *                transitions 双参签名，见下 @note）。
 *
 * @note     【与任务书的一处签名差异（按 Qt 实现）】任务书写
 *           `QTimeZone::transitions(QDateTime from)`（qtimezone.h:82），
 *           但 Qt 6.8.3 原文（qtimezone.h:198 / qtimezone.cpp:1345）为
 *           **双参** `transitions(const QDateTime &fromDateTime,
 *           const QDateTime &toDateTime)`（两端含），本库按 Qt 双参落地
 *           （XTimeZone_transitions(tz, fromUtcMs, toUtcMs, out, max)）。
 *
 *             【未落地 / 范围外，见 openNotes】（不塞空壳）：
 *             comment/territory、asBackendZone、availableTimeZoneIds 全量枚举、
 *             fromSecondsAheadOfUtc 别名、**Windows 系统本地时区后端已接
 *             （2026-12-12 草案）**——GetTimeZoneInformation /
 *             GetDynamicTimeZoneInformation 取当前规则与 TimeZoneKeyName，
 *             GetTimeZoneInformationForYear 逐年读 Dynamic DST 规则并合成
 *             transition 表（1900..2037），2037 后走 POSIX M 规则外推；
 *             失败 fail-closed 为 invalid（不伪造零偏移 UTC）。**该分支只在
 *             Windows 编译，待 Windows 真机验证 DST 边界后才可翻矩阵**、
 *             isTimeZoneIdAvailable 全库扫描（需遍历 zoneinfo 目录）、
 *             CLDR 本地化长名（displayName 的 Default/Long 档，需 XLocale）。
 * @warning    spec=TimeZone 的对象由 XTimeZone_create_iana* 创建，调用方
 *             必须 XTimeZone_release 释放；UTC/固定偏移对象禁止 XTimeZone_release
 *             （无堆资源）。XTimeZone_createSystemLocal 成功时同样返回
 *             spec=TimeZone 的句柄，**必须** XTimeZone_release。
 * @author     XinYueC 团队
 */
#ifndef XTIMEZONE_H
#define XTIMEZONE_H

#include <stdint.h>
#include <stdbool.h>
#include "XDateTime.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 时区规格（数值对齐 Qt::TimeSpec，qnamespace.h:1239-1244）。 */
typedef enum XTimeSpec
{
    XTimeSpec_LocalTime    = 0, /**< 本地时区（值对象此 spec=**无效时区**，Qt 默认
                                 *   QTimeZone() 口径：isValid=false、偏移 0；系统本地
                                 *   时区请用 XTimeZone_createSystemLocal）。 */
    XTimeSpec_UTC          = 1, /**< UTC（零偏移）。 */
    XTimeSpec_OffsetFromUTC = 2,/**< 固定 UTC 偏移（秒）。 */
    XTimeSpec_TimeZone     = 3  /**< IANA 时区（读 TZif，拥有堆资源）。 */
} XTimeSpec;

/** @brief 显示名类型（对标 QTimeZone::NameType，数值一致：
 *         qtimezone.h:153-158 DefaultName=0/LongName=1/ShortName=2/OffsetName=3）。 */
typedef enum XTimeZoneNameType
{
    XTimeZoneNameType_DefaultName = 0, /**< 缺省名（Qt 走 CLDR 长名）。 */
    XTimeZoneNameType_LongName    = 1, /**< 长名（Qt 走 CLDR 长名）。 */
    XTimeZoneNameType_ShortName   = 2, /**< 短名/缩写（TZif 缩写，如 "EST"）。 */
    XTimeZoneNameType_OffsetName  = 3  /**< 偏移名（"UTC±hh:mm[:ss]"）。 */
} XTimeZoneNameType;

/** @brief 偏移数据（对标 QTimeZone::OffsetData）。
 * @note   m_abbreviation 为**借用**指针（尾部追加字段，见下）。
 */
typedef struct XTimeZoneOffsetData
{
    int64_t m_atUtcMs;        /**< 该偏移生效的 UTC 时刻（毫秒）。 */
    int     m_offsetFromUtc;  /**< 相对 UTC 的总偏移（秒）。 */
    int     m_standardTimeOffset; /**< 标准时偏移（秒）。 */
    int     m_daylightTimeOffset;  /**< 夏令时偏移（秒，0=非夏令时）。 */
    bool    m_isValid;        /**< 数据是否有效（IANA 解析成功）。 */
    /* ---- 尾部追加（避免插位打乱既有初值/字段偏移） ---- */
    const char* m_abbreviation; /**< 该时刻生效的缩写（**借用**，禁止释放）。
                                 * IANA：指向 TZif 缩写池（随 XTimeZone_release 失效）；
                                 * UTC：静态字面量 "UTC"；
                                 * 固定偏移：函数内静态缓冲（与 XTimeZone_id 同款
                                 * 零分配口径，线程不安全、连续调用会被覆盖）。 */
} XTimeZoneOffsetData;

/**
 * @brief XTimeZone 值对象（对标 QTimeZone）。
 * @note   UTC/固定偏移为纯值（无堆资源）；TimeZone 为拥有堆资源的句柄。
 *         详见文件头「所有权契约」。
 */
typedef struct XTimeZone
{
    int  m_spec;          /**< XTimeSpec 枚举码。 */
    int  m_offsetSeconds; /**< OffsetFromUTC 的固定偏移秒；其余口径忽略。 */
    char* m_id;           /**< IANA id（堆字符串，仅 TimeZone 拥有；UTC/Offset 为 NULL）。 */
    void* m_data;         /**< TimeZone 内部解析数据（XTimeZonePrivate*，仅 TimeZone 拥有；其余 NULL）。 */
} XTimeZone;

/* ==================== 构造 / 有效性 / 释放 ==================== */

/** @brief 构造无效时区（对标 QTimeZone() noexcept：short data，isValid=false）。 */
XTimeZone XTimeZone_createInvalid(void);
/** @brief 构造 UTC 时区（spec=UTC，零偏移，abbr="UTC"；对标 QTimeZone(QDateTime()).timeSpec()）。 */
XTimeZone XTimeZone_createUtc(void);
/** @brief 构造固定偏移时区（spec=OffsetFromUTC；范围 ±57600s = ±16h，越界返回无效；对标 QTimeZone(int)）。 */
XTimeZone XTimeZone_createOffset(int offsetSeconds);
/** @brief 按 IANA id 从系统 zoneinfo 构造（读 /usr/share/zoneinfo/<id>；失败返回无效；对标 QTimeZone(ianaId)）。 */
XTimeZone XTimeZone_createIana(const char* ianaId);
/** @brief 按显式 TZif 文件路径构造（无系统路径/板端裁剪时用；失败返回无效）。 */
XTimeZone XTimeZone_createIanaPath(const char* tzFilePath);
/**
 * @brief 解析**系统本地时区**（对标 Qt 6.8 QTimeZone::systemTimeZone() /
 *        QTimeZone(QTimeZone::LocalTime) 的系统解析口径）。
 * @details 解析顺序（2026-12-04 接线；POSIX 直读 TZif，**不依赖 libc
 *          tzset/localtime_r**——本库的偏移查询由自身 TZif 解析承担）：
 *          ① `TZ` 环境变量（XSystem_environment，非 getenv）：
 *             - 存在且为空 ⇒ UTC（POSIX：`TZ=""` 即 UTC）；
 *             - 以 ':' 开头 ⇒ 去掉 ':' 再按下面两档处理（POSIX `TZ=:...`）；
 *             - 绝对路径（`/usr/...`，Windows 盘符 `C:/...`）⇒ 直接按
 *               TZif 文件读（XTimeZone_createIanaPath）；
 *             - 其余 `Area/City` ⇒ zoneinfo 相对路径（XTimeZone_createIana）；
 *             - 值恰为 `UTC`/`GMT`/`UTC0`/`GMT0` 且 zoneinfo 里没有该文件
 *               （最小系统/Windows）⇒ 固定零偏移的 UTC 时区；
 *             值不可解析时**继续**走 ②（按「全部失败才降级」口径处理）。
 *          ② `readlink("/etc/localtime")`：目标里 `zoneinfo/` 之后的段即
 *             IANA id ⇒ ②-a 用 XTimeZone_createIana 解析；目标本身是绝对
 *             路径但不在 zoneinfo 下 ⇒ ②-b 直接按 TZif 读；
 *          ③ ② 读不到链路时直接 `XTimeZone_createIanaPath("/etc/localtime")`
 *             （glibc 允许直接读该文件；发行版常把它做成符号链接，stat/open
 *             自动跟随）。
 *          ④ **全部失败 ⇒ 返回无效时区（fail-closed）**：调用方按既有
 *             零偏移口径处理，不伪造「本地=UTC」的成功（与
 *             XTimeZone_createIana 的失败口径一致）。
 * @note Windows 后端（2026-12-12 草案）走 GetTimeZoneInformation /
 *       GetDynamicTimeZoneInformation + GetTimeZoneInformationForYear 的
 *       动态 DST 合成实现（见文件内 xtz_winSystemLocal）；解析失败返回
 *       invalid（fail-closed），不伪造零偏移 UTC。TZ 为绝对 TZif 路径时
 *       Windows 亦可解析；该分支待 Windows 真机 DST 边界验证。
 * @return 成功返回 spec=TimeZone 的**拥有堆资源**句柄（**调用方必须
 *         XTimeZone_release**；TZ 为 UTC 别名且无 zoneinfo 时为 spec=UTC
 *         值对象，release 为 no-op）；失败返回 spec=LocalTime 的无效值
 *         （isValid=false，offset 查询 0）。
 */
XTimeZone XTimeZone_createSystemLocal(void);
/** @brief 释放 IANA 时区拥有的堆资源（id + data）；UTC/固定偏移为 no-op（无堆资源）。 */
void XTimeZone_release(XTimeZone* tz);

/** @brief 是否为有效时区（对标 QTimeZone::isValid()）。 */
bool XTimeZone_isValid(const XTimeZone* tz);
/** @brief 取规格码；NULL 返回 XTimeSpec_LocalTime。 */
int XTimeZone_spec(const XTimeZone* tz);
/**
 * @brief 取时区 id（对标 QTimeZone::id()）。
 * @details 三者口径对齐 Qt 6.8（本机探针逐值）：
 *          - TimeZone：返回持有的 IANA id 借用指针（随 XTimeZone_release 失效）；
 *          - UTC：返回静态字面量 "UTC"（Qt: QTimeZone::UTC.id()=="UTC"）；
 *          - OffsetFromUTC：返回 "UTC±hh:mm[:ss]"，如 "UTC+08:00"。
 * @param tz 时区；NULL/无效返回 NULL。
 * @return **借用**指针，禁止释放、禁止跨线程长期持有。
 * @warning 固定偏移分支使用**函数内静态缓冲**（零分配换取）：连续两次调用会
 *          覆盖前一次结果，且**线程不安全**。需长期持有/跨线程时请调用方
 *          自行 `XString_create_utf8(...)` 复制。
 */
const char* XTimeZone_id(const XTimeZone* tz);
/* ==================== 偏移 / 夏令时查询（对标 qtimezone.h:186-193） ==================== */

/**
 * @brief 给定 UTC 时刻的总偏移（秒，= 标准时 + 夏令时；对标 offsetFromUtc）。
 * @param tz 时区（NULL/无效返回 0）。
 * @param atUtc 该时刻的 UTC 毫秒（XDateTime_toMSecsSinceEpoch 同锚口径）。
 * @return 相对 UTC 的秒偏移。
 */
int XTimeZone_offsetFromUtc(const XTimeZone* tz, int64_t atUtcMs);
/** @brief 给定 UTC 时刻的标准时偏移（秒；对标 standardTimeOffset）。 */
int XTimeZone_standardTimeOffset(const XTimeZone* tz, int64_t atUtcMs);
/** @brief 给定 UTC 时刻的夏令时偏移（秒；0=非夏令时；对标 daylightTimeOffset）。 */
int XTimeZone_daylightTimeOffset(const XTimeZone* tz, int64_t atUtcMs);
/** @brief 给定 UTC 时刻是否处于夏令时（对标 isDaylightTime）。 */
bool XTimeZone_isDaylightTime(const XTimeZone* tz, int64_t atUtcMs);
/**
 * @brief 给定 UTC 时刻的时区缩写（如 "CST"/"EST"/"EDT"；堆 XString*，调用方释放；对标 abbreviation）。
 * @return 新建 XString*（**调用方 XClassDelete**）。口径对齐 Qt 6.8 本机探针：
 *         - IANA：TZif 的缩写（"EST"/"EDT"/"+1245" 等，尖括号已剥离）；
 *         - UTC：\"UTC\"；
 *         - 固定偏移：\"UTC±hh:mm[:ss]\"（如 QTimeZone(8*3600).abbreviation()
 *           ==\"UTC+08:00\"）。
 * @note 返回的是**新对象**（非借用），与 XTimeZone_id 的借用语义不同。
 */
XString* XTimeZone_abbreviation(const XTimeZone* tz, int64_t atUtcMs);

/**
 * @brief 给定 UTC 时刻的完整偏移数据（对标 QTimeZone::offsetData）。
 * @return XTimeZoneOffsetData；无效/解析失败返回 m_isValid=false。
 */
XTimeZoneOffsetData XTimeZone_offsetData(const XTimeZone* tz, int64_t atUtcMs);

/* ==================== 显示名（对标 QTimeZone::displayName，qtimezone.h:178-183） ==================== */

/**
 * @brief 取时区在给定时刻的显示名（对标 QTimeZone::displayName(QDateTime,
 *        QTimeZone::NameType, const QLocale&)）。
 * @details **近似实现（框架无 XLocale/CLDR）**——按 Qt 6.8.0 本机探针
 *          （qtimezoneprivate.cpp:179-199 / 1022-1038 / 1072-1092）逐档对齐：
 *          - ShortName：**缩写**（TZif 缩写 "EST"/"EDT"；UTC 为 "UTC"；
 *            固定偏移为 "UTC+08:00"）——与 Qt C locale **逐值一致**；
 *          - OffsetName：**偏移串** "UTC±hh:mm[:ss]"（零偏移恒带 ":00"，
 *            如 "UTC-05:00"）——与 Qt C locale **逐值一致**；
 *          - DefaultName / LongName：Qt 走 CLDR 本地化长名（如
 *            "Eastern Standard Time"），**本库无 XLocale 与 CLDR 数据**
 *            ⇒ 取**可解释近似**：IANA 时区给 **时区 ID**（如
 *            "America/New_York"）、UTC 给 "UTC"、固定偏移给 "UTC±hh:mm[:ss]"
 *            （后两者与 Qt 逐值一致）。此差异**已登记**，不冒充一致。
 * @param tz 时区（NULL/无效返回空串）。
 * @param atUtcMs 该时刻的 UTC 毫秒。
 * @param nameType XTimeZoneNameType 枚举码；越界按 DefaultName 处理。
 * @return 新建 XString*（**调用方 XClassDelete**）；失败/无效返回空串对象。
 */
XString* XTimeZone_displayName(const XTimeZone* tz, int64_t atUtcMs,
                               int nameType);

/* ==================== 过渡点（对标 QTimeZone::transitions 族，
 *                     qtimezone.h:195-198） ==================== */

/**
 * @brief 该时区是否有过渡点（对标 QTimeZone::hasTransitions）。
 * @details Qt 口径（qtimezone.cpp:1243-1260）：UTC 与固定偏移恒 false；
 *          IANA 时区（TZ 后端）恒 true（qtimezoneprivate_tz.cpp:1183-1186
 *          无条件返回 true，即便该区无 DST 规则）；spec=LocalTime 的**无效**
 *          值对象（Qt 默认 QTimeZone()）返回 false；系统本地时区经
 *          XTimeZone_createSystemLocal 解析成 TimeZone 规格后再查。
 * @param tz 时区；NULL 返回 false。
 * @return 有过渡点返回 true。
 */
bool XTimeZone_hasTransitions(const XTimeZone* tz);

/**
 * @brief 严格晚于给定时刻的**第一个**过渡点（对标 QTimeZone::nextTransition）。
 * @details 过渡点取自 TZif 过渡表；表外（2037 之后）按 POSIX 规则外推
 *          （对标 Qt getPosixTransitions / calculatePosixTransitions，
 *          qtimezoneprivate_tz.cpp:1084-1090 / 644-760）。
 * @param tz 时区（NULL/无效/无过渡点返回 m_isValid=false 的结果）。
 * @param afterUtcMs 基准 UTC 毫秒（**排他**：严格晚于该时刻）。
 * @return XTimeZoneOffsetData；无后继过渡点时 m_isValid=false。
 */
XTimeZoneOffsetData XTimeZone_nextTransition(const XTimeZone* tz,
                                             int64_t afterUtcMs);

/**
 * @brief 严格早于给定时刻的**最后一个**过渡点（对标
 *        QTimeZone::previousTransition）。
 * @param tz 时区（NULL/无效/无过渡点返回 m_isValid=false 的结果）。
 * @param beforeUtcMs 基准 UTC 毫秒（**排他**：严格早于该时刻）。
 * @return XTimeZoneOffsetData；无前驱过渡点时 m_isValid=false。
 */
XTimeZoneOffsetData XTimeZone_previousTransition(const XTimeZone* tz,
                                                 int64_t beforeUtcMs);

/**
 * @brief 枚举 [from, to] 区间内的全部过渡点（对标
 *        QTimeZone::transitions(QDateTime from, QDateTime to)）。
 * @details Qt 口径（qtimezone.cpp:1345-1368 + qtimezoneprivate.cpp:582-599）：
 *          区间**两端都含**；结果按时刻升序；表外部分按 POSIX 规则外推。
 * @param tz 时区；NULL/无效返回 0。
 * @param fromUtcMs 起始 UTC 毫秒（含）。
 * @param toUtcMs 结束 UTC 毫秒（含）；小于 from 时返回 0（空区间）。
 * @param out 输出数组（可为 NULL ⇒ 只回计数）；调用方提供存储。
 * @param maxCount out 的容量（条）。
 * @return 区间内的过渡点**总条数**（按时刻升序）；out 非 NULL 且容量不足
 *         时只写入前 maxCount 条（其余丢弃），返回值仍是总条数
 *         ⇒ 调用方按「返回值 > maxCount」判断需要扩容重查。
 */
int XTimeZone_transitions(const XTimeZone* tz, int64_t fromUtcMs,
                          int64_t toUtcMs, XTimeZoneOffsetData* out,
                          int maxCount);

/* ==================== 便捷：本地时间 ↔ UTC 换算（控件联动核心） ==================== */

/**
 * @brief 把「该时区的本地时间」换算为 UTC 毫秒（对标 QDateTime.toUTC 的时区口径）。
 * @param tz 时区（NULL/无效按 UTC 零偏移）。
 * @param localMs 该时区本地时刻的 UTC 毫秒（即「墙上钟」对应的 UTC 瞬间）。
 * @return 真实 UTC 毫秒；IANA 下取「该本地时刻当时生效的偏移」求差。
 */
int64_t XTimeZone_localMsToUtcMs(const XTimeZone* tz, int64_t localMs);
/**
 * @brief 把 UTC 毫秒换算为「该时区的本地时间」毫秒（墙上钟；对标 QDateTime.toTimeZone）。
 * @return 本地时刻的 UTC 毫秒表示。
 */
int64_t XTimeZone_utcMsToLocalMs(const XTimeZone* tz, int64_t utcMs);

#ifdef __cplusplus
}
#endif

#endif /* XTIMEZONE_H */
