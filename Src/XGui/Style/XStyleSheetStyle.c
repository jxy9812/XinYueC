#if XGUI_ON

#include "XStyleSheetStyle.h"
#include "XAlgorithm.h"
#include "XStringUtils.h"
#include "XMemory.h"
#include "XClass.h"
#include "XPainter.h"
#include "XFont.h"
#include "XObject.h"
#include "XWidget.h" /* XWidget_styleSheet（级联控件级源）+ isWidgetType 守卫。 */
#include "XStyle_Protected.h" /* XStyle_setName（样式键；受保护面）。 */
#include "XVariant.h" /* XVariant_data 显式声明（此前隐式声明按 int 取返回，
                       * 64 位下指针截断，属实际隐患，顺带归位）。 */

/* ===== G4 新增 include（lane-palette-text 线：扩展取色链与文本属性消费） ===== */
#include "XChar.h" /* text-transform 码点映射（XChar_toUpper/ToLower/isSpace）。 */
#include "XCssValue.h" /* palette(role)/渐变类型化解析（值解析线合同 API）。 */
#include "XPalette.h" /* palette 角色色解析设施（XPalette_color）。 */
#include "XCommonStyle.h" /* XCommonStyle_elideText（表头标签省略号收口）。 */
#include "XAlignment.h" /* [L5257] 表头标签按 m_textAlignment 对齐排版。 */
#include "XStyleOption.h" /* XStyleOptionHeader（表头标签省略模式）+ 规范枚举
                           * XAbstractItemViewTextElideMode（省略编号唯一来源）。 */

/* ===== G3 新增 include（lane-image-box 线：渐变栅格化数学原语） ===== */
#include <math.h> /* 渐变栅格化 sqrt/atan2/fmod（math.h 为白名单头）。 */
#include "XGuiApplication.h" /* palette 应用级回落（XGuiApplication_palette）。 */

#if XSTYLE_ON

/* ==================== 级联多源常量 ==================== */

/** @brief 样式表 origin 取值：对标 Qt 6.8.3 qcssparser_p.h
 *         StyleSheetOrigin_Inline（枚举第 5 位=4）；QStyleSheetStyle::
 *         styleRules 对应用级表与控件级表均置 Inline，源间位阶由 depth
 *         区分（应用级 depth=1、控件级第 i 个（近→远）depth=size-i+2，
 *         权重式 (origin+depth)*0x100000）。 */
#define XSSS_ORIGIN_INLINE 4

/** @brief 级联源收集上限（应用级 1 + 控件链 7）。Qt 无上限；本库按栈
 *         上收集数组定容，超深嵌套且逐层都带样式表的场景按近控件优先
 *         截断（深度位阶保证近者恒胜，截断只丢远端弱源）。 */
#define XSSS_MAX_CASCADE_SOURCES 8

/* ---- 表头段位置伪类位（:first/:last/:middle/:only-one）----
 *
 * 对齐 Qt 6.8.3：QStyleSheetStyle::renderRule 在 QStyleOptionHeader 分支
 * 按 opt.position 派生这四位（qstylesheetstyle.cpp:1995-2003），名表在
 * qcssparser.cpp:275/284/287/295。它们**没有 XStyleState 来源**（不像
 * :hover/:pressed 由 state 派生），只能由绘制点附加，因此本文件用
 * extraPseudo 通道把它们并入 statePseudos 后再走同一套匹配。
 *
 * 值契约：与 XCssStyleSheet.c 的 XCSS_PSEUDOCLASS_* 逐值同步（改一侧
 * 必须同步另一侧）；取 0x80000 起连续四位，接在
 * XCssPseudo_Vertical(0x40000) 之后，不改既有值。 */
#define XSSS_PSEUDOCLASS_FIRST     0x00080000u
#define XSSS_PSEUDOCLASS_LAST      0x00100000u
#define XSSS_PSEUDOCLASS_MIDDLE    0x00200000u
#define XSSS_PSEUDOCLASS_ONLY_ONE  0x00400000u

/** @brief 控件源解析缓存容量。≥ 1+XSSS_MAX_CASCADE_SOURCES，保证单次
 *         收集走查内不会环形替换掉本次已收集的条目（收集到的规则指针
 *         在走查期间恒有效）。 */
#define XSSS_SOURCE_CACHE_SIZE 16



/* ==================== 值解析 ==================== */

/** @brief 16 进制单字符 → 值（-1 非法）。 */
static int xsss_hexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/** @brief 十进制浮点数解析（可选符号/整数/小数；无 libc；至少 1 位
 *         数字才成功）。
 *
 *  对标 QStringView::toDouble 子集：不认指数记号（CSS 长度/颜色分量
 *  场景够用）；失败时不动 *pp。 */
static bool xsss_parseDouble(const char** pp, double* out)
{
    const char* p = *pp;
    double v = 0.0;
    double frac = 0.0;
    double scale = 0.1;
    bool neg = false;
    bool any = false;
    if (*p == '+' || *p == '-') {
        neg = (*p == '-');
        ++p;
    }
    while (XIsDigit((unsigned char)*p)) {
        v = v * 10.0 + (double)(*p - '0');
        ++p;
        any = true;
    }
    if (*p == '.') {
        ++p;
        while (XIsDigit((unsigned char)*p)) {
            frac += (double)(*p - '0') * scale;
            scale *= 0.1;
            ++p;
            any = true;
        }
    }
    if (!any) return false;
    v += frac;
    *out = neg ? -v : v;
    *pp = p;
    return true;
}

/** @brief 长度单位后缀匹配（大小写不敏感；2 字符 px/pt/em/ex、
 *         1 字符 %；其余 None）。 */
static XCssLengthUnit xsss_lengthUnit(const char* p)
{
    if ((p[0] == 'p' || p[0] == 'P') && (p[1] == 'x' || p[1] == 'X'))
        return XCssLengthUnit_Px;
    if ((p[0] == 'p' || p[0] == 'P') && (p[1] == 't' || p[1] == 'T'))
        return XCssLengthUnit_Pt;
    if ((p[0] == 'e' || p[0] == 'E') && (p[1] == 'm' || p[1] == 'M'))
        return XCssLengthUnit_Em;
    if ((p[0] == 'e' || p[0] == 'E') && (p[1] == 'x' || p[1] == 'X'))
        return XCssLengthUnit_Ex;
    if (p[0] == '%') return XCssLengthUnit_Percent;
    return XCssLengthUnit_None;
}

bool XCssParseLengthEx(const char* value, XCssLength* out)
{
    const char* p;
    double v = 0.0;
    if (!value || !out) return false;
    out->m_value = 0.0;
    out->m_unit = XCssLengthUnit_None;
    while (*value && XIsSpace((unsigned char)*value)) ++value;
    p = value;
    if (!xsss_parseDouble(&p, &v)) return false;
    while (*p && XIsSpace((unsigned char)*p)) ++p; /* 数字与单位间空白容忍。 */
    if (*p == '\0') {
        /* 裸数字按 Px（Qt LengthData::None 经 lengthValueFromData
         * scale=1 等效 px；此处直接归 Px 语义更明确）。 */
        out->m_value = v;
        out->m_unit = XCssLengthUnit_Px;
        return true;
    }
    {
        XCssLengthUnit u = xsss_lengthUnit(p);
        if (u == XCssLengthUnit_None) return false; /* 尾部垃圾整串拒绝。 */
        p += (u == XCssLengthUnit_Percent) ? 1 : 2;
        while (*p && XIsSpace((unsigned char)*p)) ++p; /* 单位后空白容忍。 */
        if (*p != '\0') return false; /* "12px3" 之类拒绝。 */
        out->m_value = v;
        out->m_unit = u;
        return true;
    }
}

/** @brief 舍入到最近整数（半值远离零，对标 qRound）。 */
static int xsss_roundHalfAway(double v)
{
    return (int)(v >= 0.0 ? v + 0.5 : v - 0.5);
}

/** @brief Pt→Px（CSS：1pt = 1/72in、1px = 1/96in ⇒ px = pt × 96/72）。 */
static double xsss_ptToPx(double pt)
{
    return pt * 96.0 / 72.0;
}

bool XCssParseLength(const char* value, int* out)
{
    XCssLength len;
    if (!value || !out) return false;
    if (!XCssParseLengthEx(value, &len)) return false;
    switch (len.m_unit) {
    case XCssLengthUnit_Px:
        *out = xsss_roundHalfAway(len.m_value);
        return true;
    case XCssLengthUnit_Pt:
        *out = xsss_roundHalfAway(xsss_ptToPx(len.m_value));
        return true;
    case XCssLengthUnit_Em:
    case XCssLengthUnit_Ex:
        /* 旧签名无字体上下文：按 16px 基准（ex 取其半，与带上下文
         * 消费端的 x 高口径一致）；头文件注释同步声明。 */
        *out = xsss_roundHalfAway(len.m_value * 16.0 /
                                  (len.m_unit == XCssLengthUnit_Ex ? 2.0 : 1.0));
        return true;
    case XCssLengthUnit_Percent:
        /* 旧签名无矩形上下文：百分比按 0（"50%"→50px 属静默错值；
         * 带上下文的消费端经 xsss_lengthPx 换算）。 */
        *out = 0;
        return true;
    default:
        return false;
    }
}

/* ==================== 具名色 ==================== */

/* 148 项对标 Qt 6.8.3 rgbTbl + rebeccapurple 扩展（共 149 项 =
 * qcolor.cpp rgbTbl 全表逐项对标 [SVG 1.0 具名色全表 + transparent] +
 * rebeccapurple 扩展项——get_named_rgb 小写并剔除名字内部空白后二分；
 * 本表沿用其排序，值取 rgb(r,g,b) 8 位三元组 + alpha 字节，
 * transparent 为 Qt 表尾条目（alpha 0）。
 * 查找线性扫 + 大小写不敏感 + 忽略内部空白（语义同 get_named_rgb，
 * 条目量级线性即可）。 */
static const struct
{
    const char* n;
    unsigned char r, g, b, a;
} xsss_namedColors[] = {
    { "aliceblue", 240, 248, 255, 255 },
    { "antiquewhite", 250, 235, 215, 255 },
    { "aqua", 0, 255, 255, 255 },
    { "aquamarine", 127, 255, 212, 255 },
    { "azure", 240, 255, 255, 255 },
    { "beige", 245, 245, 220, 255 },
    { "bisque", 255, 228, 196, 255 },
    { "black", 0, 0, 0, 255 },
    { "blanchedalmond", 255, 235, 205, 255 },
    { "blue", 0, 0, 255, 255 },
    { "blueviolet", 138, 43, 226, 255 },
    { "brown", 165, 42, 42, 255 },
    { "burlywood", 222, 184, 135, 255 },
    { "cadetblue", 95, 158, 160, 255 },
    { "chartreuse", 127, 255, 0, 255 },
    { "chocolate", 210, 105, 30, 255 },
    { "coral", 255, 127, 80, 255 },
    { "cornflowerblue", 100, 149, 237, 255 },
    { "cornsilk", 255, 248, 220, 255 },
    { "crimson", 220, 20, 60, 255 },
    { "cyan", 0, 255, 255, 255 },
    { "darkblue", 0, 0, 139, 255 },
    { "darkcyan", 0, 139, 139, 255 },
    { "darkgoldenrod", 184, 134, 11, 255 },
    { "darkgray", 169, 169, 169, 255 },
    { "darkgreen", 0, 100, 0, 255 },
    { "darkgrey", 169, 169, 169, 255 },
    { "darkkhaki", 189, 183, 107, 255 },
    { "darkmagenta", 139, 0, 139, 255 },
    { "darkolivegreen", 85, 107, 47, 255 },
    { "darkorange", 255, 140, 0, 255 },
    { "darkorchid", 153, 50, 204, 255 },
    { "darkred", 139, 0, 0, 255 },
    { "darksalmon", 233, 150, 122, 255 },
    { "darkseagreen", 143, 188, 143, 255 },
    { "darkslateblue", 72, 61, 139, 255 },
    { "darkslategray", 47, 79, 79, 255 },
    { "darkslategrey", 47, 79, 79, 255 },
    { "darkturquoise", 0, 206, 209, 255 },
    { "darkviolet", 148, 0, 211, 255 },
    { "deeppink", 255, 20, 147, 255 },
    { "deepskyblue", 0, 191, 255, 255 },
    { "dimgray", 105, 105, 105, 255 },
    { "dimgrey", 105, 105, 105, 255 },
    { "dodgerblue", 30, 144, 255, 255 },
    { "firebrick", 178, 34, 34, 255 },
    { "floralwhite", 255, 250, 240, 255 },
    { "forestgreen", 34, 139, 34, 255 },
    { "fuchsia", 255, 0, 255, 255 },
    { "gainsboro", 220, 220, 220, 255 },
    { "ghostwhite", 248, 248, 255, 255 },
    { "gold", 255, 215, 0, 255 },
    { "goldenrod", 218, 165, 32, 255 },
    { "gray", 128, 128, 128, 255 },
    { "green", 0, 128, 0, 255 },
    { "greenyellow", 173, 255, 47, 255 },
    { "grey", 128, 128, 128, 255 },
    { "honeydew", 240, 255, 240, 255 },
    { "hotpink", 255, 105, 180, 255 },
    { "indianred", 205, 92, 92, 255 },
    { "indigo", 75, 0, 130, 255 },
    { "ivory", 255, 255, 240, 255 },
    { "khaki", 240, 230, 140, 255 },
    { "lavender", 230, 230, 250, 255 },
    { "lavenderblush", 255, 240, 245, 255 },
    { "lawngreen", 124, 252, 0, 255 },
    { "lemonchiffon", 255, 250, 205, 255 },
    { "lightblue", 173, 216, 230, 255 },
    { "lightcoral", 240, 128, 128, 255 },
    { "lightcyan", 224, 255, 255, 255 },
    { "lightgoldenrodyellow", 250, 250, 210, 255 },
    { "lightgray", 211, 211, 211, 255 },
    { "lightgreen", 144, 238, 144, 255 },
    { "lightgrey", 211, 211, 211, 255 },
    { "lightpink", 255, 182, 193, 255 },
    { "lightsalmon", 255, 160, 122, 255 },
    { "lightseagreen", 32, 178, 170, 255 },
    { "lightskyblue", 135, 206, 250, 255 },
    { "lightslategray", 119, 136, 153, 255 },
    { "lightslategrey", 119, 136, 153, 255 },
    { "lightsteelblue", 176, 196, 222, 255 },
    { "lightyellow", 255, 255, 224, 255 },
    { "lime", 0, 255, 0, 255 },
    { "limegreen", 50, 205, 50, 255 },
    { "linen", 250, 240, 230, 255 },
    { "magenta", 255, 0, 255, 255 },
    { "maroon", 128, 0, 0, 255 },
    { "mediumaquamarine", 102, 205, 170, 255 },
    { "mediumblue", 0, 0, 205, 255 },
    { "mediumorchid", 186, 85, 211, 255 },
    { "mediumpurple", 147, 112, 219, 255 },
    { "mediumseagreen", 60, 179, 113, 255 },
    { "mediumslateblue", 123, 104, 238, 255 },
    { "mediumspringgreen", 0, 250, 154, 255 },
    { "mediumturquoise", 72, 209, 204, 255 },
    { "mediumvioletred", 199, 21, 133, 255 },
    { "midnightblue", 25, 25, 112, 255 },
    { "mintcream", 245, 255, 250, 255 },
    { "mistyrose", 255, 228, 225, 255 },
    { "moccasin", 255, 228, 181, 255 },
    { "navajowhite", 255, 222, 173, 255 },
    { "navy", 0, 0, 128, 255 },
    { "oldlace", 253, 245, 230, 255 },
    { "olive", 128, 128, 0, 255 },
    { "olivedrab", 107, 142, 35, 255 },
    { "orange", 255, 165, 0, 255 },
    { "orangered", 255, 69, 0, 255 },
    { "orchid", 218, 112, 214, 255 },
    { "palegoldenrod", 238, 232, 170, 255 },
    { "palegreen", 152, 251, 152, 255 },
    { "paleturquoise", 175, 238, 238, 255 },
    { "palevioletred", 219, 112, 147, 255 },
    { "papayawhip", 255, 239, 213, 255 },
    { "peachpuff", 255, 218, 185, 255 },
    { "peru", 205, 133, 63, 255 },
    { "pink", 255, 192, 203, 255 },
    { "plum", 221, 160, 221, 255 },
    { "powderblue", 176, 224, 230, 255 },
    { "purple", 128, 0, 128, 255 },
    { "rebeccapurple", 102, 51, 153, 255 },
    { "red", 255, 0, 0, 255 },
    { "rosybrown", 188, 143, 143, 255 },
    { "royalblue", 65, 105, 225, 255 },
    { "saddlebrown", 139, 69, 19, 255 },
    { "salmon", 250, 128, 114, 255 },
    { "sandybrown", 244, 164, 96, 255 },
    { "seagreen", 46, 139, 87, 255 },
    { "seashell", 255, 245, 238, 255 },
    { "sienna", 160, 82, 45, 255 },
    { "silver", 192, 192, 192, 255 },
    { "skyblue", 135, 206, 235, 255 },
    { "slateblue", 106, 90, 205, 255 },
    { "slategray", 112, 128, 144, 255 },
    { "slategrey", 112, 128, 144, 255 },
    { "snow", 255, 250, 250, 255 },
    { "springgreen", 0, 255, 127, 255 },
    { "steelblue", 70, 130, 180, 255 },
    { "tan", 210, 180, 140, 255 },
    { "teal", 0, 128, 128, 255 },
    { "thistle", 216, 191, 216, 255 },
    { "tomato", 255, 99, 71, 255 },
    { "transparent", 0, 0, 0, 0 },
    { "turquoise", 64, 224, 208, 255 },
    { "violet", 238, 130, 238, 255 },
    { "wheat", 245, 222, 179, 255 },
    { "white", 255, 255, 255, 255 },
    { "whitesmoke", 245, 245, 245, 255 },
    { "yellow", 255, 255, 0, 255 },
    { "yellowgreen", 154, 205, 50, 255 },
};

/** @brief 具名色查找（大小写不敏感 + 忽略名字内部空白，对标
 *         qcolor.cpp get_named_rgb 的小写+去空白预处理）。
 *  @note   [2026-11-23 性能] 表按名字字典序升序排列（无重复），查找由
 *          线性扫描（149 项 × strcmp，实测占绘制 CPU ~2%）改为二分
 *          （≈8 次 strcmp）。前提「表已排序」由一次性的静态检查落实；
 *          排序被后续维护破坏时回退线性扫描——不静默给出错误颜色。 */
static bool xsss_lookupNamedColorLinear(const char* buf, uint32_t* out)
{
    size_t i;
    for (i = 0; i < sizeof(xsss_namedColors) / sizeof(xsss_namedColors[0]); ++i) {
        const uint32_t rgb =
            ((uint32_t)xsss_namedColors[i].r << 16) |
            ((uint32_t)xsss_namedColors[i].g << 8) |
            (uint32_t)xsss_namedColors[i].b;
        if (XStrcmp(xsss_namedColors[i].n, buf) == 0) {
            *out = ((uint32_t)xsss_namedColors[i].a << 24) | rgb;
            return true;
        }
    }
    return false;
}

static bool xsss_namedColorsSorted(void)
{
    static int cached = -1;
    size_t i;
    if (cached >= 0) return cached != 0;
    cached = 1;
    for (i = 1; i < sizeof(xsss_namedColors) / sizeof(xsss_namedColors[0]); ++i) {
        if (XStrcmp(xsss_namedColors[i - 1].n, xsss_namedColors[i].n) >= 0) {
            cached = 0;
            break;
        }
    }
    return cached != 0;
}

static bool xsss_lookupNamedColor(const char* p, size_t len, uint32_t* out)
{
    char buf[32];
    size_t w = 0;
    size_t i;
    for (i = 0; i < len; ++i) {
        char c = p[i];
        if (c == ' ' || c == '\t') continue;
        if (w + 1 >= sizeof(buf)) return false;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        buf[w++] = c;
    }
    if (w == 0) return false;
    buf[w] = '\0';
    if (!xsss_namedColorsSorted())
        return xsss_lookupNamedColorLinear(buf, out);
    {
        size_t lo = 0;
        size_t hi = sizeof(xsss_namedColors) / sizeof(xsss_namedColors[0]);
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            int cmp = XStrcmp(xsss_namedColors[mid].n, buf);
            if (cmp == 0) {
                *out = ((uint32_t)xsss_namedColors[mid].a << 24) |
                       ((uint32_t)xsss_namedColors[mid].r << 16) |
                       ((uint32_t)xsss_namedColors[mid].g << 8) |
                       (uint32_t)xsss_namedColors[mid].b;
                return true;
            }
            if (cmp < 0) lo = mid + 1;
            else hi = mid;
        }
    }
    return false;
}

/* ==================== 十六进制色 ==================== */

/** @brief # 十六进制色（对标 qcolor.cpp get_hex_rgb 的长度分支）：
 *         3=#RGB（位重复展开）、4=#RGBA（CSS Colors 4 新增，alpha
 *         收尾；Qt 6.8.3 无 4 位分支，按任务要求补）、6=#RRGGBB、
 *         8=#AARRGGBB（Qt len==8 口径 alpha 在前；CSS4 的 #RRGGBBAA
 *         与之同为 8 位冲突，保留 Qt/既有断言口径，其语义由 rgba()
 *         表达）、9=#RRRGGGBBB（12 位通道 → 高 8 位）、12=
 *         #RRRRGGGGBBBB（16 位通道 → 高 8 位）。输出 ARGB。 */
static bool xsss_parseHexColor(const char* p, size_t len, uint32_t* out)
{
    uint32_t r = 0, g = 0, b = 0, a = 0xFF;
    size_t i;
    if (len == 3 || len == 4) {
        for (i = 0; i < len; ++i) {
            int d = xsss_hexDigit(p[i]);
            if (d < 0) return false;
            d *= 17; /* 4 位展开 8 位。 */
            switch (i) {
            case 0: r = (uint32_t)d; break;
            case 1: g = (uint32_t)d; break;
            case 2: b = (uint32_t)d; break;
            default: a = (uint32_t)d; break; /* #RGBA：alpha 收尾。 */
            }
        }
    } else if (len == 6 || len == 8) {
        uint32_t ch[4] = { 0, 0, 0, 0 };
        for (i = 0; i < len; ++i) {
            int d = xsss_hexDigit(p[i]);
            if (d < 0) return false;
            ch[i / 2] = (ch[i / 2] << 4) | (uint32_t)d;
        }
        if (len == 6) {
            r = ch[0]; g = ch[1]; b = ch[2];
        } else {
            a = ch[0]; r = ch[1]; g = ch[2]; b = ch[3]; /* AARRGGBB。 */
        }
    } else if (len == 9 || len == 12) {
        int per = (len == 9) ? 3 : 4;
        uint32_t ch[3] = { 0, 0, 0 };
        int c;
        for (c = 0; c < 3; ++c) {
            for (i = 0; i < (size_t)per; ++i) {
                int d = xsss_hexDigit(p[c * per + i]);
                if (d < 0) return false;
                ch[c] = (ch[c] << 4) | (uint32_t)d;
            }
            ch[c] >>= (per == 3) ? 4 : 8; /* 12 位通道 >>4、16 位通道 >>8
                                              ——均取高 8 位（Qt len==12 走
                                              16 位 qRgba64 再折 8 位）。 */
        }
        r = ch[0]; g = ch[1]; b = ch[2];
    } else {
        return false;
    }
    *out = (a << 24) | (r << 16) | (g << 8) | b;
    return true;
}

/* ==================== 函数式色 ==================== */

/** @brief 色彩函数分量 → 0..maxRange 整数（% 按量程折算；对标
 *         qcssparser parseColorValue 的 Percentage 折算 + QVariant
 *         toInt 截断口径）。 */
static int xsss_compChannel(double v, bool pct, int maxRange)
{
    double d = pct ? v * (double)maxRange / 100.0 : v;
    if (d <= 0.0) return 0;
    if (d >= (double)maxRange) return maxRange;
    return (int)d; /* Qt toInt 截断（非舍入），保持一致。 */
}

/** @brief alpha 分量 → 0..255（Qt parseColorValue 口径：% ×255/100；
 *         裸数 ≤1 视作 0..1 浮点 ×255，>1 按 0..255 值；截断夹取）。 */
static int xsss_compAlpha(double v, bool pct)
{
    double d;
    if (pct)
        d = v * 255.0 / 100.0;
    else
        d = (v <= 1.0) ? v * 255.0 : v;
    if (d <= 0.0) return 0;
    if (d >= 255.0) return 255;
    return (int)d;
}

/** @brief HSL → RGB（对标 qcolor.cpp toRgb 的 HSL 分支：色相归一
 *         [0,1)、temp2 = l<0.5 ? l*(1+s) : l+s-l*s、temp1 = 2l-temp2、
 *         三相位各走六段折线）。 */
static double xsss_hslValue(double v1, double v2, double vH)
{
    if (vH < 0.0) vH += 1.0;
    else if (vH > 1.0) vH -= 1.0;
    if (6.0 * vH < 1.0) return v1 + (v2 - v1) * 6.0 * vH;
    if (2.0 * vH < 1.0) return v2;
    if (3.0 * vH < 2.0) return v1 + (v2 - v1) * (2.0 / 3.0 - vH) * 6.0;
    return v1;
}

static void xsss_hslToRgb(double h01, double s, double l,
                          double* r, double* g, double* b)
{
    double temp1, temp2, tr, tg, tb;
    if (s <= 0.0) { /* 无饱和（含 l==0 全黑 / l==1 全白）。 */
        *r = *g = *b = l;
        return;
    }
    if (l < 0.5)
        temp2 = l * (1.0 + s);
    else
        temp2 = l + s - l * s;
    temp1 = 2.0 * l - temp2;
    tr = h01 + 1.0 / 3.0;
    tg = h01;
    tb = h01 - 1.0 / 3.0;
    /* 参数序：Hue_2_RGB(v1=temp1 暗值, v2=temp2 亮值, vH=相位)。 */
    *r = xsss_hslValue(temp1, temp2, tr);
    *g = xsss_hslValue(temp1, temp2, tg);
    *b = xsss_hslValue(temp1, temp2, tb);
}

/** @brief HSV → RGB（对标 qcolor.cpp toRgb 的 HSV 分支六段折线：
 *         i=色相六分、i&1 ? q=v*(1-s*f) : q=v*(1-s*(1-f))）。 */
static void xsss_hsvToRgb(double hDeg, double s, double v,
                          double* r, double* g, double* b)
{
    int i;
    double f, p, q, t;
    if (s <= 0.0) {
        *r = *g = *b = v;
        return;
    }
    hDeg /= 60.0;
    i = (int)hDeg;
    f = hDeg - (double)i;
    p = v * (1.0 - s);
    if (i & 1)
        q = v * (1.0 - (s * f));
    else
        q = v * (1.0 - (s * (1.0 - f)));
    t = v * (1.0 - (s * (1.0 - f)));
    switch (i) {
    case 0: *r = v; *g = t; *b = p; break;
    case 1: *r = q; *g = v; *b = p; break;
    case 2: *r = p; *g = v; *b = t; break;
    case 3: *r = p; *g = q; *b = v; break;
    case 4: *r = t; *g = p; *b = v; break;
    default: *r = v; *g = p; *b = q; break;
    }
}

/** @brief rgb/rgba/hsl/hsla/hsv/hsva 函数色解析（对标 qcssparser
 *         parseColorValue）：
 *         - 函数名 3/4 字符：rgb/hsv/hsl 前缀，恰 4 字符且第 4 字符
 *           'a' 即带 alpha（rgba/hsla/hsva）；
 *         - 逗号分隔分量（rgb/hsl/hsv 必 3 个、*a 必 4 个，数量不符
 *           整体失败——Qt tokenCount 校验同口径）；
 *         - 百分比量程 maxRange = (rgb || 分量非首) ? 255 : 359
 *           （色相百分比 ×359/100，Qt 原文口径）；
 *         - 裸数分量按 Qt QVariant::toInt 截断后夹取（rgb 0..255、
 *           色相 0..359、s/l/v 0..255）；
 *         - 换算后通道 qRound 到 8 位（Qt 走 16 位存储再 >>8，数学
 *           等价；其 16 位下的"值==1 归 0"舍入补偿在 8 位下无对应
 *           物，不实现）。 */
static bool xsss_parseFunctionColor(const char* p, size_t len, uint32_t* out)
{
    char name[8];
    char tok[32];
    size_t nl = 0;
    bool isRgb, isHsv, isHsl, hasAlpha;
    const char* open = p;
    const char* end;
    const char* q;
    const char* comp[4];
    size_t clen[4];
    double v[4];
    bool pct[4];
    int n = 0;
    int i;
    int c0, c1, c2, a = 255;
    double r, g, b;
    while (open < p + len && *open != '(') ++open;
    if (open >= p + len || p[len - 1] != ')') return false;
    nl = (size_t)(open - p);
    if (nl != 3 && nl != 4) return false;
    for (i = 0; i < (int)nl; ++i) {
        char c = p[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        name[i] = c;
    }
    name[nl] = '\0';
    isRgb = name[0] == 'r' && name[1] == 'g' && name[2] == 'b';
    isHsv = name[0] == 'h' && name[1] == 's' && name[2] == 'v';
    isHsl = name[0] == 'h' && name[1] == 's' && name[2] == 'l';
    if (!isRgb && !isHsv && !isHsl) return false;
    hasAlpha = (nl == 4 && name[3] == 'a');
    if (nl == 4 && !hasAlpha) return false; /* 4 字符仅允许 *a 变体。 */
    end = p + len - 1; /* 指向 ')'。 */
    q = open + 1;
    while (q < end && n < 4) {
        const char* tokStart = q;
        while (q < end && *q != ',') ++q;
        comp[n] = tokStart;
        clen[n] = (size_t)(q - tokStart);
        ++n;
        if (q < end && *q == ',') ++q;
    }
    if (q < end) return false; /* 分量多于 4。 */
    if (n != (hasAlpha ? 4 : 3)) return false;
    for (i = 0; i < n; ++i) {
        const char* s = comp[i];
        const char* e = comp[i] + clen[i];
        const char* tp;
        size_t tl = 0;
        while (s < e && XIsSpace((unsigned char)*s)) ++s;
        while (e > s && XIsSpace((unsigned char)e[-1])) --e;
        if (s < e && e[-1] == '%') {
            --e;
            pct[i] = true;
        } else {
            pct[i] = false;
        }
        while (s < e && XIsSpace((unsigned char)*s)) ++s;
        while (e > s && XIsSpace((unsigned char)e[-1])) --e;
        tl = (size_t)(e - s);
        if (tl == 0 || tl >= sizeof(tok)) return false;
        XMemcpy(tok, s, tl);
        tok[tl] = '\0';
        tp = tok;
        if (!xsss_parseDouble(&tp, &v[i]) || *tp != '\0') return false;
    }
    if (isRgb) {
        c0 = xsss_compChannel(v[0], pct[0], 255);
        c1 = xsss_compChannel(v[1], pct[1], 255);
        c2 = xsss_compChannel(v[2], pct[2], 255);
    } else {
        c0 = xsss_compChannel(v[0], pct[0], 359); /* 色相（Qt 量程 359）。 */
        c1 = xsss_compChannel(v[1], pct[1], 255);
        c2 = xsss_compChannel(v[2], pct[2], 255);
    }
    if (hasAlpha) a = xsss_compAlpha(v[3], pct[3]);
    if (isRgb) {
        /* 已是 0..255 整数，归一到 0..1 分数走统一 qRound 合成。 */
        r = (double)c0 / 255.0;
        g = (double)c1 / 255.0;
        b = (double)c2 / 255.0;
    } else {
        r = g = b = 0.0;
        if (isHsl)
            xsss_hslToRgb((double)c0 / 360.0, (double)c1 / 255.0,
                          (double)c2 / 255.0, &r, &g, &b);
        else
            xsss_hsvToRgb((double)c0, (double)c1 / 255.0,
                          (double)c2 / 255.0, &r, &g, &b);
    }
    {
        int ir = xsss_roundHalfAway(r * 255.0);
        int ig = xsss_roundHalfAway(g * 255.0);
        int ib = xsss_roundHalfAway(b * 255.0);
        if (ir < 0) ir = 0;
        if (ir > 255) ir = 255;
        if (ig < 0) ig = 0;
        if (ig > 255) ig = 255;
        if (ib < 0) ib = 0;
        if (ib > 255) ib = 255;
        *out = ((uint32_t)a << 24) | ((uint32_t)ir << 16) |
               ((uint32_t)ig << 8) | (uint32_t)ib;
    }
    return true;
}

/**
 * @brief 解析颜色（具名色 SVG 全表 / # 十六进制族 / rgb·hsl·hsv 函数
 *        族；详见头文件口径注释）。
 */
bool XCssParseColor(const char* value, uint32_t* out)
{
    const char* p;
    size_t len;
    if (!value || !out) return false;
    while (*value && XIsSpace((unsigned char)*value)) ++value;
    p = value;
    len = XStrlen(p);
    while (len > 0 && XIsSpace((unsigned char)p[len - 1])) --len;
    if (len > 0 && p[0] == '#') {
        ++p;
        --len;
        return xsss_parseHexColor(p, len, out);
    }
    {
        /* 函数式色：名字(参数) 形态（名字 3/4 字符、以 ')' 收尾）。
         * 直接进函数解析器（经 XCssParseColorToken 回环会无限递归）。 */
        size_t nl = 0;
        while (nl < len && p[nl] != '(') ++nl;
        if (nl >= 3 && nl <= 4 && nl < len && p[len - 1] == ')')
            return xsss_parseFunctionColor(p, len, out);
    }
    /* 具名色（含 transparent → 0x00000000，对标 Value_Transparent）。 */
    return xsss_lookupNamedColor(p, len, out);
}

/** @brief 限长颜色 token 解析（供 border 简写拆分；非 NUL 结尾）。 */
bool XCssParseColorToken(const char* value, size_t len, uint32_t* out)
{
    char buf[32];
    if (!value || len == 0 || len >= sizeof(buf)) return false;
    XMemcpy(buf, value, len);
    buf[len] = '\0';
    return XCssParseColor(buf, out);
}

/* ==================== 声明值读取（防御性剥注释） ==================== */

/** @brief 声明值防御性读取：拷贝进缓冲并剥块注释（斜杠星开、星斜杠
 *         收，未闭合剥到串尾），随后去首尾空白。
 *
 *  任务批一 #7 双保险：块注释本应由解析器滤除，消费端再剥一次，防
 *  解析器线实现差异或历史样式表漏网（如 "red" 与分号之间夹着未滤净
 *  的注释体，旧值带注释尾巴致颜色解析失败）。缓冲不足（值 > cap-1
 *  字节）返回 NULL，按无值处理——渲染回落底层样式，不给半截值。 */
static const char* xsss_declText(const XCssDeclaration* d, char* buf, size_t cap)
{
    const char* src;
    size_t w = 0;
    bool inComment = false;
    if (!d || !d->m_value || !buf || cap < 4) return NULL;
    src = XString_toUtf8(d->m_value);
    if (!src) return NULL;
    while (*src && w + 1 < cap) {
        if (!inComment && src[0] == '/' && src[1] == '*') {
            inComment = true;
            src += 2;
            continue;
        }
        if (inComment && src[0] == '*' && src[1] == '/') {
            inComment = false;
            src += 2;
            continue;
        }
        if (!inComment) buf[w++] = *src;
        ++src;
    }
    buf[w] = '\0';
    /* 去首尾空白。 */
    {
        char* b = buf;
        char* e = buf + w;
        while (*b && XIsSpace((unsigned char)*b)) ++b;
        while (e > b && XIsSpace((unsigned char)e[-1])) --e;
        *e = '\0';
        if (b != buf) XMemmove(buf, b, (size_t)(e - b) + 1);
    }
    return buf;
}

/* ==================== 长度消费端换算 ==================== */

/** @brief em/ex/% 参考不可得时的字体高回落基准（px）。
 *
 *  12pt @96dpi = 16px（对标 Qt 默认字号 12pt 的像素量级）；仅旧
 *  兼容签名 XCssParseLength 使用。 */
#define XSSS_FALLBACK_FONT_PX 16

/**
 * @brief 长度换算上下文（百分比 / em / ex 的参考系）。
 *
 *  消费端口径（任务批一 #1）：% 有矩形按矩形（横向类长度参考宽、
 *  纵向类参考高）；em/ex 按 painter 当前字体高（ex 取其半——Qt
 *  6.8.3 lengthValueFromData 用 QFontMetrics xHeight/height，XFont
 *  无 x 高查询，按高/2 近似）；参考不可得按 0 并注释。
 */
typedef struct XCssLengthContext
{
    int refWidth;      /**< 百分比横向参考（像素；0=不可得）。 */
    int refHeight;     /**< 百分比纵向参考（像素；0=不可得）。 */
    int fontPixelSize; /**< em/ex 参考字体高（像素；0=不可得）。 */
} XCssLengthContext;

/** @brief 长度 → 像素（None/参考不可得按 0；horizontal 选百分比
 *         参考轴：横向类长度参考宽、纵向类参考高）。 */
static int xsss_lengthPx(const XCssLength* len, const XCssLengthContext* ctx,
                         bool horizontal)
{
    double v = len->m_value;
    switch (len->m_unit) {
    case XCssLengthUnit_Px:
        return xsss_roundHalfAway(v);
    case XCssLengthUnit_Pt:
        return xsss_roundHalfAway(xsss_ptToPx(v));
    case XCssLengthUnit_Em:
        return (ctx && ctx->fontPixelSize > 0)
                   ? xsss_roundHalfAway(v * ctx->fontPixelSize)
                   : 0; /* 无字体上下文按 0（口径见结构注释）。 */
    case XCssLengthUnit_Ex:
        /* ex = x 高（Qt QFontMetrics::xHeight）；无查询按字体高/2。 */
        return (ctx && ctx->fontPixelSize > 0)
                   ? xsss_roundHalfAway(v * ctx->fontPixelSize / 2.0)
                   : 0;
    case XCssLengthUnit_Percent: {
        int ref = ctx ? (horizontal ? ctx->refWidth : ctx->refHeight) : 0;
        return ref > 0 ? xsss_roundHalfAway(v * ref / 100.0) : 0;
    }
    default:
        return 0;
    }
}

/** @brief 上下文构造：画笔字体 + 参考矩形（任一不可得传 NULL/0）。 */
static XCssLengthContext xsss_lengthContext(XPainter* painter,
                                            const XRect* rect)
{
    XCssLengthContext ctx;
    ctx.refWidth = rect ? rect->width : 0;
    ctx.refHeight = rect ? rect->height : 0;
    ctx.fontPixelSize = 0;
    if (painter) {
        const XFont* f = XPainter_font(painter);
        if (f) {
            ctx.fontPixelSize = XFont_pixelSize(f);
            if (ctx.fontPixelSize <= 0)
                ctx.fontPixelSize =
                    XFont_bitmapPixelSize(f, XSSS_FALLBACK_FONT_PX);
        }
    }
    return ctx;
}

/* ==================== 值/声明查询 ==================== */

/** @brief 在规则内查声明值（规则内同属性多声明：后声明胜）。
 *
 *  对标 Qt 6.8.3 两处口径：级联权重 = rule.order +
 *  specificity*0x100 + (origin+depth)*0x100000（StyleSelector::
 *  matchRule，qcssparser.cpp）——无 importance 轨道，!important 仅在
 *  解析期落 Declaration::important 标志、匹配期完全不消费；规则内
 *  值提取（ValueExtractor::extractBox/extractFont 等）按声明序扫描、
 *  同属性后者覆盖。根修：旧实现 `(d->m_important == found->m_important)`
 *  恒真且带 importance 分支，与上述两处口径均不符。 */
static const XCssDeclaration* xsss_findDecl(const XCssStyleRule* rule,
                                            XCssProperty id)
{
    int i;
    for (i = rule->m_declarationCount - 1; i >= 0; --i) {
        const XCssDeclaration* d = &rule->m_declarations[i];
        if (d->m_propertyId == id) return d;
    }
    return NULL;
}

/** @brief 对象类名（vtable 名；关闭名称配置时返回 NULL）。 */
static const char* xsss_className(const XObject* obj)
{
    XVtable* vt;
    if (!obj) return NULL;
    vt = XClassGetVtable((const XClass*)obj);
    return XVTABLE_GET_NAME(vt);
}

/** @brief 对象 objectName（UTF-8；无则 NULL）。 */
static const char* xsss_objectName(const XObject* obj)
{
    const XString* n;
    if (!obj) return NULL;
    n = XObject_objectName(obj);
    return n ? XString_toUtf8(n) : NULL;
}

/** @brief 宿主表自绘表头的**虚拟节点**判定（仅供 `::section` 查询的
 *         祖先链导航使用，不改绘制路径）。
 *
 *  Qt 架构：QTableView/QTableWidget 自建两个 QHeaderView 子控件
 *  （qtableview.cpp:581-589 水平/垂直 `new QHeaderView(..., q)` +
 *  `setHorizontalHeader/setVerticalHeader`），表头段由子控件
 *  paintSection 绘制（qheaderview.cpp:2958-2982），故 QSS 选择器链的
 *  节点关系是「QHeaderView 的 parent 为 QTableView/QTableWidget」。
 *  本库 XTableWidget/XTableView 的行/列头是**宿主表自绘**（XTableWidget.c
 *  的 VX_tableWidget_paintEvent 两趟 CE_HeaderSection/Label、widget
 *  实参=宿主表），没有真实表头子件 ⇒ 选择器链若按真实 parent 导航，
 *  `QTableWidget QHeaderView::section` 的末段（宿主表）与祖先段永远
 *  落在同一条父链上，必不相遇。此判定把这类宿主表在 `::section` 查询
 *  中视为「虚拟表头子件」：末段命中宿主表后，向祖先段导航的第一步
 *  原地停留（虚拟子件的 parent 就是宿主表），后续再沿真实父链上溯。
 *
 *  **安全边界**：判定只被 xsss_selectorMatchesImpl 在末段伪元素为
 *  section（收集态）或本次查询 want=="section"（查询态）时调用；
 *  控件级查询（want==NULL）不进入本判定 ⇒ 不会把宿主表体当表头画。
 *  独立 XHeaderView 有真实 parent，不走虚拟节点（返回 false）。 */
static bool xsss_headerVirtualHost(const XObject* obj)
{
    if (!obj) return false;
    if (XObject_inherits(obj, "XHeaderView")) return false;
    return XObject_inherits(obj, "XTableWidget") ||
           XObject_inherits(obj, "XTableView");
}

/** @brief 表头 `::section` 选择器的**受限元素名别名**（只影响 QSS
 *         选择器匹配，不改控件类名/vtable 名/绘制路径）。
 *
 *  Qt 用户写 `QHeaderView::section` 期望命中表头段；本库表头段有两个
 *  真实绘制 widget，二者都不是"独立子控件"：
 *  - `XHeaderView`：独立表头控件（QSS 代理在 CE_Header 上补
 *    Section/Label 两趟后命中，见 VXStyleSheetStyle_drawControl）；
 *  - `XTableWidget`：行头/列头由宿主表两趟 CE_HeaderSection/Label 自绘
 *    （widget 实参=宿主表本身，XTableWidget 不是 QHeaderView 子控件）。
 *  `QTableCornerButton` 同理映射到真实子件 `XTableCornerButton`
 *  （QSS 代理同样在 CE_Header 上补分趟）。
 *
 *  `QTableWidget` / `QTableView` 两个别名**只为后代链的祖先段**而设
 *  （xsss_headerAncestorAlias，与末段别名分开）：Qt 的
 *  `QTableWidget QHeaderView::section` / `QTableView QHeaderView::section`
 *  里，祖先段是表头子控件的 parent（宿主表）；本库经
 *  xsss_headerVirtualHost 把末段命中对象虚拟成表头子件后，祖先段要能
 *  在**同一个宿主表对象**上匹配，故补这两个受限祖先别名（QTableWidget→
 *  XTableWidget、QTableView→XTableView 含 XTableWidget 派生类；
 *  qobjectdefs.h 的 inherits 口径同 XObject_inherits）。它们**不用于
 *  末段**：Qt 的末段 node 是 QHeaderView/QTableCornerButton 子控件，
 *  `QTableView::section` 之类并不会因宿主表派生自 QTableView 而命中
 *  表头段——若混进末段别名会造成假命中。同样只在 `::section` 查询下
 *  生效——控件级 `QTableWidget { ... }` 不由此扩面。
 *
 *  **受限范围**：仅当查询伪元素是 "section" 时启用（调用侧
 *  allowHeaderAlias 开关；收集态按选择器末段伪元素判定，二者对同一
 *  选择器等价——见 xsss_selectorMatchesImpl）。控件级规则（无伪元素）
 *  不扩面：`QHeaderView { ... }` 若不设限会匹配宿主 XTableWidget 的
 *  表体，把表格本体当表头画。`QHeaderView::up-arrow` /
 *  `QHeaderView::down-arrow` 不在本别名范围（本库 XHeaderView 尚无
 *  排序箭头绘制面，放行只会得到无消费端的假命中）——登记 residual。
 *
 *  命中目标按 `XObject_inherits`（类名沿 vtable 父链上溯，X 侧的
 *  superClass() 等价物）判定，与 Qt `QStyleSheetStyleSelector::nodeNames`
 *  逐级追加 className() 并上溯 superClass() 的口径一致
 *  （qstylesheetstyle.cpp:1550-1565 实读）⇒ XTableWidget/XHeaderView 的
 *  **派生类**同样命中 `QHeaderView`。既有 X 类名命中路径不变：先按
 *  vtable 名精确比较，不等才查本表（`XTableWidget::section` /
 *  `XHeaderView::section` / `XTableCornerButton::section` 逐字节原样
 *  命中）。 */
static bool xsss_headerSectionAlias(const XObject* obj, const char* want)
{
    if (!obj || !want) return false;
    if (XStrcasecmp(want, "QHeaderView") == 0)
        return XObject_inherits(obj, "XHeaderView") ||
               XObject_inherits(obj, "XTableWidget");
    if (XStrcasecmp(want, "QTableCornerButton") == 0)
        return XObject_inherits(obj, "XTableCornerButton");
    return false;
}

/** @brief `::section` 后代链**祖先段**的受限元素名别名（不用于末段）。
 *
 *  Qt 的表头子控件类名只有 QHeaderView / QTableCornerButton；宿主表
 *  类名 QTableWidget/QTableView 只可能出现在选择器的祖先段
 *  （`QTableWidget QHeaderView::section`）。末段若也放行这两个名字，
 *  `QTableView::section` 会被错误地命中到宿主表自绘的段上（Qt 的末段
 *  node 是表头子控件，不是宿主表）⇒ 本函数只由
 *  xsss_basicMatches 的祖先段专用参数调用。 */
static bool xsss_headerAncestorAlias(const XObject* obj, const char* want)
{
    if (!obj || !want) return false;
    if (XStrcasecmp(want, "QTableWidget") == 0)
        return XObject_inherits(obj, "XTableWidget");
    if (XStrcasecmp(want, "QTableView") == 0)
        return XObject_inherits(obj, "XTableView");
    return false;
}

/** @brief 由 XStyleState 位映射伪类位（用于规则匹配）。
 *
 *  逐位对标 Qt 6.8.3 qstylesheetstyle.cpp 的 pseudoClass(QStyle::State)：
 *  - Hover 在 Enabled 分支内派生（禁用控件不发 :hover），且 MouseOver
 *    与 Sunken 并置——按下时 :hover 与 :pressed 同时命中（Qt 语义；
 *    旧实现的「按下压制 Hover」系 night #5 历史偏离，本批按任务裁定
 *    恢复 Qt 口径，随之删除 qfusionstyle isDown 优先的旧注口径）；
 *  - On 态并入 Checked 位（Qt 的 PseudoClass_On 无名表入口，样式裁决
 *    只看 Checked）；Off → Unchecked（Qt 名表 "off"/"unchecked" 同位）；
 *  - Open/Closed：Qt 对 (Open|On|Sunken) 之外无条件发 Closed（显式负态）；
 *  - Horizontal/Vertical：Qt 对 !Horizontal 无条件发 Vertical（缺省垂直）；
 *  - 不映射位（两边一致或无 State 来源）：Raised、Down/UpArrow、
 *    FocusAtBorder、AutoRaise、Editing、KeyboardFocusChange（Qt
 *    pseudoClass 同样不产生）；Top/Bottom（Qt 由各绘制点手工附加，
 *    非 state 派生）；State_HasEditFocus（QT_KEYPAD_NAVIGATION 专属，
 *    本库无此位）。
 */
static uint32_t xsss_statePseudos(uint32_t state)
{
    uint32_t ps = 0;
    if (state & XStyleState_Enabled) {
        ps |= XCssPseudo_Enabled;
        if (state & XStyleState_MouseOver) ps |= XCssPseudo_Hover;
    } else {
        ps |= XCssPseudo_Disabled;
    }
    if (state & XStyleState_Active) ps |= XCssPseudo_Active;
    if (state & XStyleState_Window) ps |= XCssPseudo_Window;
    if (state & XStyleState_Sunken) ps |= XCssPseudo_Pressed;
    if (state & XStyleState_HasFocus) ps |= XCssPseudo_Focus;
    if (state & XStyleState_On) ps |= XCssPseudo_Checked;
    if (state & XStyleState_Off) ps |= XCssPseudo_Unchecked;
    if (state & XStyleState_NoChange) ps |= XCssPseudo_Indeterminate;
    if (state & XStyleState_Selected) ps |= XCssPseudo_Selected;
    if (state & (XStyleState_Open | XStyleState_On | XStyleState_Sunken))
        ps |= XCssPseudo_Open;
    else
        ps |= XCssPseudo_Closed;
    if (state & XStyleState_Children) ps |= XCssPseudo_Children;
    if (state & XStyleState_Sibling) ps |= XCssPseudo_Sibling;
    if (state & XStyleState_Item) ps |= XCssPseudo_Item;
    if (state & XStyleState_Horizontal) ps |= XCssPseudo_Horizontal;
    else ps |= XCssPseudo_Vertical;
    if (state & XStyleState_ReadOnly) ps |= XCssPseudo_ReadOnly;
    return ps;
}

/** @brief 关系链前段伪类通配位（全 1：`(伪类集 & ANY) == 伪类集` 恒真，
 *         即伪类约束被忽略）。
 *
 *  口径声明（R-90，对标 Qt 6.8 qcssparser：Selector::pseudoClass 只读
 *  basicSelectors.last()，祖先/父段伪类一律不参与匹配、规则照常应用）：
 *  此前前段以 statePseudos(0) 求值——state=0 映射出 Disabled 位，致
 *  :enabled/:hover/:focus 永不命中、:disabled 恒命中，整条关系规则
 *  失效/误应用，偏差方向恰与 Qt 相反。现按 Qt 口径忽略前段伪类。
 */
#define XSSS_PSEUDOS_ANY 0xFFFFFFFFu

/** @brief 单个属性选择器匹配（按 ValueMatchType 分派；[name] 存在性
 *         要求对全部准则生效）。
 *
 *  属性值来源：XObject 动态属性（XObject_property_const），对标 QSS 的
 *  QObject::property 匹配。
 */
static bool xsss_attrMatches(const XCssAttributeSelector* attr,
                             const XObject* obj)
{
    XString* name;
    XVariant* v;
    const char* want;
    if (!attr || !attr->m_name) return true; /* 无属性限定。 */
    if (!obj) return false;
    name = attr->m_name;
    v = XObject_property_const(obj, name);
    if (!v) return false; /* [name] 要求属性存在。 */
    want = XString_toUtf8(attr->m_value);
    {
        const char* actual = (const char*)XVariant_data(v);
        if (!actual) return false;
        if (!want) return false;
        /* 按 ValueMatchType 分派（对标 QCss::StyleSelector 匹配）。 */
        switch (attr->m_match) {
        case XCssValueMatch_NoMatch:
            return true;
        case XCssValueMatch_Equal:
            return XStrcmp(actual, want) == 0;
        case XCssValueMatch_Includes: {
            /* 空格分词包含。 */
            const char* q = actual;
            size_t wl = XStrlen(want);
            while (*q) {
                const char* tok;
                size_t tl;
                while (*q == ' ') ++q;
                tok = q;
                while (*q && *q != ' ') ++q;
                tl = (size_t)(q - tok);
                if (tl == wl && XStrncmp(tok, want, wl) == 0) return true;
            }
            return false;
        }
        case XCssValueMatch_DashMatch: {
            size_t wl = XStrlen(want);
            if (XStrcmp(actual, want) == 0) return true;
            return XStrncmp(actual, want, wl) == 0 && actual[wl] == '-';
        }
        case XCssValueMatch_BeginsWith:
            return XStrncmp(actual, want, XStrlen(want)) == 0;
        case XCssValueMatch_EndsWith: {
            size_t al = XStrlen(actual);
            size_t wl = XStrlen(want);
            return al >= wl && XStrcmp(actual + al - wl, want) == 0;
        }
        case XCssValueMatch_Contains:
            return XStrstr(actual, want) != NULL;
        default:
            return false;
        }
    }
}

/** @brief ID 列表匹配（对标 basicSelectorMatches 的
 *         `sel.ids != nodeIds(node)` 列表等值判定）。
 *
 *  Qt 口径：选择器 ID 列表与节点的 id 列表整体相等才算命中；QSS 的
 *  nodeIds 恒为 [objectName]（空 objectName → 空列表，
 *  qstylesheetstyle.cpp QStyleSheetStyleSelector::nodeIds）。故
 *  `#a` 命中 objectName==a；`#a#b` 多 ID 要求节点 id 列表逐位相等，
 *  单 objectName 恒不满足（Qt QSS 亦如此——多 ID 选择器永不命中，
 *  解析端仍按 Qt 全量存储，此处如实消费）。
 */
static bool xsss_idsMatch(const XCssBasicSelector* sel, const XObject* obj)
{
    const char* id;
    int wantCount;
    if (!sel->m_id) return true; /* 选择器无 ID 限定。 */
    id = xsss_objectName(obj);
    if (!id || id[0] == '\0') return false; /* 节点 id 列表空 ≠ 非空选择器列表。 */
    wantCount = 1 + sel->m_idCount; /* 选择器侧 ID 总数（首 ID + 尾部多 ID）。 */
    if (wantCount != 1) return false; /* 节点侧列表长恒 1：多 ID 恒不等值。 */
    {
        const char* want = XString_toUtf8(sel->m_id);
        return want && XStrcmp(id, want) == 0;
    }
}

/** @brief 属性选择器全列匹配（首属性 + 尾部多属性须全部命中，对标
 *         basicSelectorMatches 逐项校验、任一失败即整段失败）。 */
static bool xsss_attrsMatch(const XCssBasicSelector* sel, const XObject* obj)
{
    int i;
    if (!xsss_attrMatches(&sel->m_attribute, obj)) return false;
    for (i = 0; i < sel->m_attributeCount; ++i)
        if (!xsss_attrMatches(&sel->m_attributes[i], obj)) return false;
    return true;
}

/** @brief 伪元素等值判定（字符串口径；have==NULL 仅当 want==NULL 命中。
 *         收集期记录的 XString* 与查询期 want 共用此一处分档）。 */
static bool xsss_pseudoElemTextMatches(const XString* have, const char* want)
{
    const char* s;
    if (!have) return want == NULL;
    if (!want) return false;
    s = XString_toUtf8(have);
    return s && XStrcasecmp(s, want) == 0;
}

/** @brief 末段伪元素判定（对标 Selector::pseudoElement() 只读末段：
 *         want==NULL 要求末段无伪元素（普通属性查询路径，Qt
 *         declarationsForNode 跳过带伪元素的规则）；want 非空要求末段
 *         伪元素与 want 等值（大小写不敏感；QSS 子控件名约定全小写）。
 *         前段的伪元素与伪类一样不参与匹配（XSSS_PSEUDOS_ANY 同口径）。 */
static bool xsss_pseudoElementMatches(const XCssBasicSelector* last,
                                      const char* want)
{
    return xsss_pseudoElemTextMatches(last->m_pseudoElement, want);
}

/** @brief 单段基础选择器匹配（元素名=类名、#id 列表、伪类、属性全列）。
 *
 *  @param allowHeaderAlias 末段表头 `::section` 查询放行受限元素名别名
 *         （`QHeaderView`→XHeaderView/XTableWidget、
 *         `QTableCornerButton`→XTableCornerButton，见
 *         xsss_headerSectionAlias）。普通查询/控件级规则传 false。
 *  @param allowHeaderAncestorAlias 同一 section 查询的**祖先段**放行
 *         宿主表元素名别名（`QTableWidget`→XTableWidget、
 *         `QTableView`→XTableView 含 XTableWidget 派生类，见
 *         xsss_headerAncestorAlias）。末段传 false（Qt 的末段 node 是
 *         表头子控件，不是宿主表）。 */
static bool xsss_basicMatches(const XCssBasicSelector* sel,
                              const XObject* obj, uint32_t statePseudos,
                              bool allowHeaderAlias,
                              bool allowHeaderAncestorAlias)
{
    const char* cls;
    if (!sel) return false;
    if (sel->m_elementName) {
        const char* want = XString_toUtf8(sel->m_elementName);
        cls = xsss_className(obj);
        if (!cls || !want) return false;
        if (XStrcasecmp(cls, want) != 0 &&
            !(allowHeaderAlias && xsss_headerSectionAlias(obj, want)) &&
            !(allowHeaderAncestorAlias &&
              xsss_headerAncestorAlias(obj, want)))
            return false;
    }
    if (!xsss_idsMatch(sel, obj)) return false;
    if (sel->m_pseudoClasses &&
        (sel->m_pseudoClasses & statePseudos) != sel->m_pseudoClasses)
        return false;
    return xsss_attrsMatch(sel, obj);
}

/** @brief 选择器链匹配核心（逐字对标 qcssparser.cpp
 *         StyleSelector::selectorMatches 的右→左 do-while 走查）。
 *
 *  末段在 obj 上匹配（伪类按 obj 状态求值；其余段伪类一律忽略，
 *  XSSS_PSEUDOS_ANY，对标「伪类仅末段生效」）。段间导航按本库存储的
 *  m_relationToPrev（存于后段，等价 Qt 存于前段的 relationToNext）：
 *  - Ancestor/IndirectAdjacent 段失败可重试（前走父链/兄链直到命中或
 *    耗尽），其余关系（Parent/DirectAdjacent）失败立即整链失败；
 *  - Parent/Ancestor 经 XObject_parent 前走；'+'/'~' 经
 *    XObject_previousSibling 前走（Qt 的 previousSiblingNode 为恒空桩、
 *    '+'/'~' 永不命中，本库按兄弟导航线 API 提供真实实现——行为超出
 *    而非偏离 Qt，对齐 QCss 遍历意图）。
 *  pseudoElementWant 见 xsss_pseudoElementMatches（只约束末段）。
 *  表头 `::section` 查询另放行受限元素名别名（QHeaderView /
 *  QTableCornerButton，见 xsss_headerSectionAlias 与函数内
 *  allowHeaderAlias 口径）。
 *
 *  `::section` 查询下宿主表（XTableWidget/XTableView）是「虚拟表头
 *  子件」：Qt 里表头段由 QHeaderView 子控件绘制，其 parent 是宿主表
 *  （qtableview.cpp:581-589、qheaderview.cpp:2958-2982）；本库宿主表
 *  自绘表头没有真实子件，故末段命中宿主表后第一次向祖先段导航原地
 *  停留（虚拟子件的 parent = 宿主表），后续再沿真实父链上溯——见
 *  xsss_headerVirtualHost。该规则只影响 section 选择器链的祖先段
 *  匹配；'+'/'~' 兄弟关系在虚拟节点上无真实兄弟，按未命中收口（与
 *  Qt 的 previousSiblingNode 恒空桩同向，属受限范围）。
 *
 *  收集模式（collectMode，身份规则表填充专用）：末段伪类恒按
 *  XSSS_PSEUDOS_ANY（不裁剪只记录）且跳过伪元素判定——两个谓词延迟
 *  到查询期重放（xsss_widgetRule），其余走查（含前段 ANY、导航与重
 *  试语义）与本函数普通模式逐字一致；outLast 带回末段供记录伪类掩
 *  码与伪元素。导航不受影响的不变量：末段在 obj 上只判一次、失败即
 *  整链失败（无末段重试），故末段两谓词的淘汰不改变前段导航轨迹。 */
static bool xsss_selectorMatchesImpl(const XCssSelector* sel,
                                     const XObject* obj,
                                     uint32_t statePseudos,
                                     const char* pseudoElementWant,
                                     bool collectMode,
                                     const XCssBasicSelector** outLast)
{
    const XObject* cur;
    int i;
    bool match;
    bool allowHeaderAlias;
    bool virtualHeaderPending;
    if (!sel || sel->m_basicCount <= 0) return false;
    if (outLast)
        *outLast = &sel->m_basics[sel->m_basicCount - 1];
    /* 受限表头元素名别名的放行开关（见 xsss_headerSectionAlias）：
     * - 收集态：伪元素/伪类判定被延迟到查询期，故按**选择器自身末段**
     *   伪元素判定——末段是 `::section` 的选择器才容许别名命中，登记
     *   的 m_pseudoElem 仍是 "section"，普通查询（want==NULL）在查询期
     *   过滤掉，不会把 `QHeaderView::section` 泄漏成控件级规则；
     * - 查询态：按**本次请求的伪元素**判定；want 非 "section" 的查询
     *   （子控件等其他伪元素）不放行。
     * 两者对同一选择器等价：末段伪元素与 want 必须等值（
     * xsss_pseudoElementMatches），故别名命中集合在收集/查询两态一致，
     * 身份规则表的集合代数不变量（头文件结构注）不被破坏。 */
    if (collectMode) {
        allowHeaderAlias = xsss_pseudoElemTextMatches(
            sel->m_basics[sel->m_basicCount - 1].m_pseudoElement,
            "section");
    } else {
        allowHeaderAlias = pseudoElementWant != NULL &&
                           XStrcasecmp(pseudoElementWant, "section") == 0;
    }
    /* 宿主表在 section 查询中是虚拟表头子件（见
     * xsss_headerVirtualHost）：仅多段链且末段确实走表头别名路径时
     * 启用，向祖先段导航的第一步原地停留。单段链无导航，不需要。 */
    virtualHeaderPending = allowHeaderAlias && sel->m_basicCount > 1 &&
                           xsss_headerVirtualHost(obj);
    if (sel->m_basicCount == 1) {
        /* 单段链：relationToPrev==None，无导航。末段别名只放行
         * QHeaderView/QTableCornerButton（祖先宿主表别名不参与）。 */
        return xsss_basicMatches(&sel->m_basics[0], obj,
                                 collectMode ? XSSS_PSEUDOS_ANY
                                             : statePseudos,
                                 allowHeaderAlias, false) &&
               (collectMode ||
                xsss_pseudoElementMatches(&sel->m_basics[0],
                                          pseudoElementWant));
    }
    i = sel->m_basicCount - 1;
    cur = obj;
    match = true;
    for (;;) {
        /* Qt：末段必须命中；其余段在 Ancestor/IndirectAdjacent 关系下
         * 失败可沿导航继续重试（段 i 与 i+1 的关系存于本库后段的
         * m_relationToPrev）。末段只放行表头子控件别名；祖先段只放行
         * 宿主表祖先别名（QTableWidget/QTableView），两者不混用。 */
        match = xsss_basicMatches(&sel->m_basics[i], cur,
                                  i == sel->m_basicCount - 1
                                      ? (collectMode ? XSSS_PSEUDOS_ANY
                                                     : statePseudos)
                                      : XSSS_PSEUDOS_ANY,
                                  i == sel->m_basicCount - 1
                                      ? allowHeaderAlias : false,
                                  i == sel->m_basicCount - 1
                                      ? false : allowHeaderAlias);
        if (match && i == sel->m_basicCount - 1 && !collectMode &&
            !xsss_pseudoElementMatches(&sel->m_basics[i],
                                       pseudoElementWant))
            match = false; /* 末段伪元素不符按未命中处理（可重试仅限
                              Ancestor/IndirectAdjacent 语义不适用——伪元素
                              只看末段形态本身，直接失败）。 */
        if (!match) {
            if (i == sel->m_basicCount - 1) break;
            if (sel->m_basics[i + 1].m_relationToPrev !=
                    XCssRelation_Ancestor &&
                sel->m_basics[i + 1].m_relationToPrev !=
                    XCssRelation_IndirectAdjacent)
                break;
        }
        if (match ||
            (sel->m_basics[i + 1].m_relationToPrev != XCssRelation_Ancestor &&
             sel->m_basics[i + 1].m_relationToPrev !=
                 XCssRelation_IndirectAdjacent))
            --i;
        if (i < 0) break;
        /* 段 i 与段 i+1 的关系驱动导航（对标 sel.relationToNext 分派）。 */
        if (virtualHeaderPending && i + 1 == sel->m_basicCount - 1) {
            /* 虚拟表头子件的一次性自环：末段在宿主表上命中后，祖先段
             * 应先在同一宿主表上匹配（Qt 的表头子件 parent 即宿主表，
             * qtableview.cpp:581-589），随后才沿真实父链上溯。兄弟
             * 关系在虚拟节点上没有真实前兄弟 ⇒ 直接未命中。 */
            virtualHeaderPending = false;
            if (sel->m_basics[i + 1].m_relationToPrev !=
                    XCssRelation_Ancestor &&
                sel->m_basics[i + 1].m_relationToPrev !=
                    XCssRelation_Parent)
                cur = NULL;
        } else if (sel->m_basics[i + 1].m_relationToPrev ==
                       XCssRelation_Ancestor ||
                   sel->m_basics[i + 1].m_relationToPrev ==
                       XCssRelation_Parent) {
            cur = (const XObject*)XObject_parent((XObject*)cur);
        } else if (sel->m_basics[i + 1].m_relationToPrev ==
                       XCssRelation_DirectAdjacent ||
                   sel->m_basics[i + 1].m_relationToPrev ==
                       XCssRelation_IndirectAdjacent) {
            cur = XObject_previousSibling(cur);
        }
        /* None：Qt 原式两分支皆不命中、节点原地不动（解析器保证段间恒有
         * 关系，此分支防御性保持 Qt 同构的「不导航」而非回退父链）。 */
        if (!cur) {
            match = false;
            break;
        }
        /* Qt 循环条件：i>=0 且（命中 或 关系为可重试的 Ancestor/
         * IndirectAdjacent）。 */
        if (!(match ||
              sel->m_basics[i + 1].m_relationToPrev == XCssRelation_Ancestor ||
              sel->m_basics[i + 1].m_relationToPrev ==
                  XCssRelation_IndirectAdjacent))
            break;
    }
    return match;
}

/** @brief 选择器链匹配（普通模式；见 xsss_selectorMatchesImpl）。 */
static bool xsss_selectorMatches(const XCssSelector* sel, const XObject* obj,
                                 uint32_t statePseudos,
                                 const char* pseudoElementWant)
{
    return xsss_selectorMatchesImpl(sel, obj, statePseudos,
                                    pseudoElementWant, false, NULL);
}

/* ==================== 级联多源收集与解析缓存 ==================== */

/** @brief 控件级样式表源解析缓存：按源文本内容等值查找，未命中则解析
 *         落表（环形替换淘汰）。
 *
 *  缓存与失效时机（口径总注）：
 *  - 键=源文本深拷贝的内容等值（指针相同走快路径；控件 setStyleSheet
 *    恒产生新 XString，且深拷贝比对杜绝「旧串释放→新串复用同地址」的
 *    误命中）；
 *  - 解析失败按 Qt 口径整表弃用（缓存空表，避免逐帧反复重解析坏串）；
 *  - 淘汰=环形替换（容量 XSSS_SOURCE_CACHE_SIZE ≥ 单次收集触及的
 *    槽位上限 1+XSSS_MAX_CASCADE_SOURCES，保证单次收集走查内不会
 *    替换掉本次已收集条目——收集到的规则指针在走查期间恒有效）；
 *  - 替换在用条目前先失效控件身份规则表（块内 m_rule 指进被替换条目
 *    的规则数组，悬空指针必须先行切断，代次推进即切断）；
 *  - XStyleSheetStyle_setStyleSheet 只失效渲染缓存、不清源缓存（应用
 *    级表变化与控件源互不牵连）；本对象析构经 xsss_sourceCacheClear
 *    全量释放。 */
static void xsss_widgetCacheGenBump(XStyleSheetStyle* self);

static const XCssStyleSheet* xsss_sourceSheet(XStyleSheetStyle* self,
                                              const XString* text)
{
    int i;
    XStyleSheetStyleSource* e;
    int slot;
    if (!self || !text) return NULL;
    for (i = 0; i < self->m_sourceCapacity; ++i) {
        e = &self->m_sources[i];
        if (e->m_inUse &&
            (e->m_text == text ||
             (e->m_text && text &&
              XString_equals(e->m_text, text, XChar_CaseSensitive))))
            return &e->m_sheet;
    }
    if (self->m_sourceCapacity == 0) {
        int cap = XSSS_SOURCE_CACHE_SIZE;
        XStyleSheetStyleSource* grown =
            (XStyleSheetStyleSource*)XMalloc_System(
                sizeof(XStyleSheetStyleSource) * (size_t)cap);
        if (!grown) return NULL;
        for (i = 0; i < cap; ++i) {
            grown[i].m_text = NULL;
            XCssStyleSheet_init(&grown[i].m_sheet);
            grown[i].m_inUse = false;
        }
        self->m_sources = grown;
        self->m_sourceCapacity = cap;
        self->m_sourceCount = 0;
        self->m_sourceCursor = 0;
    }
    slot = self->m_sourceCursor % self->m_sourceCapacity;
    ++self->m_sourceCursor;
    e = &self->m_sources[slot];
    {
        bool wasInUse = e->m_inUse;
        if (wasInUse) {
            /* 控件身份规则表可能指进被替换条目：代次推进全量失效。 */
            xsss_widgetCacheGenBump(self);
            XClassDelete((XClass*)e->m_text);
            XCssStyleSheet_clear(&e->m_sheet);
        } else {
            ++self->m_sourceCount;
        }
        e->m_text = XString_create_with_length_utf8(
            XString_toUtf8(text), XString_toUtf8_length(text));
        if (e->m_text) {
            e->m_inUse = true;
            (void)XCssStyleSheet_parse(&e->m_sheet,
                                       XString_toUtf8(e->m_text));
        } else {
            /* 拷贝失败（OOM）：不留半条目，回落无源。 */
            e->m_inUse = false;
            if (!wasInUse) --self->m_sourceCount;
        }
    }
    return e->m_inUse ? &e->m_sheet : NULL;
}

/** @brief 释放控件源解析缓存全量条目（析构路径）。 */
static void xsss_sourceCacheClear(XStyleSheetStyle* self)
{
    int i;
    if (!self) return;
    for (i = 0; i < self->m_sourceCapacity; ++i) {
        XStyleSheetStyleSource* e = &self->m_sources[i];
        if (e->m_inUse) {
            XClassDelete((XClass*)e->m_text);
            XCssStyleSheet_clear(&e->m_sheet);
            e->m_inUse = false;
        }
        e->m_text = NULL;
    }
    if (self->m_sources) XFree_System(self->m_sources);
    self->m_sources = NULL;
    self->m_sourceCount = 0;
    self->m_sourceCapacity = 0;
    self->m_sourceCursor = 0;
}

/** @brief 收集级联源（应用级 + 控件链，控件链近→远），对标
 *         QStyleSheetStyle::styleRules 的 appSs/objectSs 装配。
 *
 *  - 应用级：self->m_sheet（经 XStyle_installStyleSheet 装在全局默认
 *    样式对象里时即全局表），origin=Inline、depth=1（Qt appSs 同值）；
 *  - 控件级：控件自身 + 沿 XObject_parent 的祖先（Qt objectSs 按
 *    控件→根收集、空表跳过），depth = size - i + 2（Qt 原式，近控件
 *    深度大者恒胜；远端祖先为弱源）；Qt 逐 QObject 查 styleSheet
 *    动态属性，本库文本挂在 XWidget 上，以 isWidgetType 守卫取
 *    XWidget_styleSheet（非控件祖先无源 ≈ Qt 空表跳过）；
 *  - 超 XSSS_MAX_CASCADE_SOURCES 截断远端（深度位阶下只丢弱源）。
 *
 *  @return 源数；sheets[i]/depths[i] 为源规则表与其 depth。 */
static int xsss_collectSources(XStyleSheetStyle* self, const XObject* obj,
                               const XCssStyleSheet* sheets[], int depths[])
{
    int count = 0;
    if (self->m_sheet.m_ruleCount > 0) {
        sheets[count] = &self->m_sheet;
        depths[count] = 1;
        ++count;
    }
    if (obj) {
        const XCssStyleSheet* chain[XSSS_MAX_CASCADE_SOURCES];
        int chainCount = 0;
        const XObject* cur = obj;
        while (cur && chainCount < XSSS_MAX_CASCADE_SOURCES) {
            if (XObject_isWidgetType(cur)) {
                const XString* text = XWidget_styleSheet((const XWidget*)cur);
                if (text && XString_toUtf8_length(text) > 0) {
                    const XCssStyleSheet* s = xsss_sourceSheet(self, text);
                    if (s && s->m_ruleCount > 0 && chainCount <
                            XSSS_MAX_CASCADE_SOURCES)
                        chain[chainCount++] = s;
                }
            }
            cur = (const XObject*)XObject_parent((XObject*)cur);
        }
        {
            int i;
            for (i = 0; i < chainCount && count < XSSS_MAX_CASCADE_SOURCES;
                 ++i) {
                sheets[count] = chain[i];
                depths[count] = chainCount - i + 2;
                ++count;
            }
        }
    }
    return count;
}

/** @brief 全源级联扫描核心（xsss_scanRules / xsss_scanDecl 共用）。
 *
 *  走查序=源序（应用级→控件链近→远）×规则序×选择器序；裁决用
 *  `>=` 同权取后。declId >= 0（**声明级**）时只有声明了该属性的命中
 *  参与比较，并带回其规则内该属性的最后一条声明（*outDecl）——这是
 *  Qt 6.8.3 declarations()（qstylesheetstyle.cpp:1739-1756 把全部命中
 *  规则的声明按权重升序串接、同属性后出现者覆盖）的单属性等价：低权重
 *  规则先应用，高权重规则只在它自己写了该属性时才覆盖。declId < 0
 *  （**规则级**，旧口径）整条规则赢家，*outDecl 恒 NULL。
 */
static const XCssStyleRule* xsss_scanCascade(XStyleSheetStyle* self,
                                             const XObject* obj,
                                             uint32_t statePseudos,
                                             const char* pseudoElementWant,
                                             int declId,
                                             const XCssDeclaration** outDecl,
                                             const XCssSelector** outSel,
                                             uint32_t* outWeight)
{
    const XCssStyleSheet* sheets[XSSS_MAX_CASCADE_SOURCES];
    int depths[XSSS_MAX_CASCADE_SOURCES];
    uint32_t bestWeight = 0;
    const XCssStyleRule* bestRule = NULL;
    const XCssDeclaration* bestDecl = NULL;
    const XCssSelector* bestSel = NULL;
    int count = xsss_collectSources(self, obj, sheets, depths);
    int s;
    if (outDecl) *outDecl = NULL;
    for (s = 0; s < count; ++s) {
        const XCssStyleSheet* sheet = sheets[s];
        uint32_t originDepth =
            (uint32_t)(XSSS_ORIGIN_INLINE + depths[s]) * 0x100000u;
        int ri;
        for (ri = 0; ri < sheet->m_ruleCount; ++ri) {
            const XCssStyleRule* rule = &sheet->m_rules[ri];
            int si;
            for (si = 0; si < rule->m_selectorCount; ++si) {
                const XCssSelector* sel = &rule->m_selectors[si];
                const XCssDeclaration* d = NULL;
                uint32_t w;
                if (!xsss_selectorMatches(sel, obj, statePseudos,
                                          pseudoElementWant))
                    continue;
                if (declId >= 0) {
                    d = xsss_findDecl(rule, (XCssProperty)declId);
                    if (!d) continue; /* 未写该属性：不参与声明级裁决。 */
                }
                w = (uint32_t)ri +
                    (uint32_t)sel->m_specificity * 0x100u + originDepth;
                if (!bestRule || w >= bestWeight) {
                    bestRule = rule;
                    bestSel = sel;
                    bestWeight = w;
                    if (declId >= 0) bestDecl = d;
                }
            }
        }
    }
    if (outDecl) *outDecl = bestDecl;
    if (outSel) *outSel = bestSel;
    if (outWeight) *outWeight = bestWeight;
    return bestRule;
}

/** @brief 全源级联扫描：返回权重最高的匹配规则（同权后到者胜）。
 *
 *  逐条对标 Qt 6.8.3：
 *  - matchRule 权重式（qcssparser.cpp）：
 *      weight = rule.order + specificity*0x100 + (uint(origin)+depth)*0x100000
 *    （uint 运算同 Qt；rule.order=规则在表内序号，对标
 *    StyleSheet::buildIndexes 的 nr.order = i）；
 *  - 裁决序（styleRulesForNode 经 QMultiMap 升序收集后按序应用、后
 *    声明覆盖）：本扫描按源序（应用级→控件链近→远）×规则序×选择器序
 *    前走，`>=` 替换即同权取后；
 *  - pseudoElementWant：NULL=普通属性路径，末段不得带伪元素（对标
 *    declarationsForNode 跳过伪元素规则——旧实现伪元素规则误配基础
 *    控件，本批修正）；非 NULL=伪元素查询路径（末段伪元素须等值）。
 *
 *  @param outSel/outWeight 可选出参（回退路径用：身份规则表降级块与
 *         非控件对象的逐查询扫描；主路径经 xsss_widgetRule）。
 */
/** @brief 整体失效：代次 ++ 即全部控件身份规则表死块（块内容不清，
 *         惰性重填；块本体由控件持有、控件析构归还）。三处推进点：
 *         应用级 setStyleSheet、控件级 setStyleSheet（经
 *         XStyle_invalidateStyleSheetRenderCache）、源条目环形替换。 */
static void xsss_widgetCacheGenBump(XStyleSheetStyle* self)
{
    if (self) ++self->m_gen;
}

static const XCssStyleRule* xsss_scanRules(XStyleSheetStyle* self,
                                           const XObject* obj, uint32_t state,
                                           uint32_t extraPseudos,
                                           const char* pseudoElementWant,
                                           const XCssSelector** outSel,
                                           uint32_t* outWeight)
{
    /* extraPseudos：无 XStyleState 来源的伪类位（表头段位置四位，
     * 见本文件头 XSSS_PSEUDOCLASS_* 块），与 state 派生位并集后参与
     * 匹配——对标 Qt renderRule 的 `pseudoClass(state) | extraClass`。 */
    return xsss_scanCascade(self, obj,
                            xsss_statePseudos(state) | extraPseudos,
                            pseudoElementWant, -1, NULL, outSel, outWeight);
}

/** @brief 全源**声明级**级联扫描：返回「声明了该属性」的最高权重规则内
 *         该属性的最后一条声明（Qt declarations() 串接语义的单属性等价，
 *         见 xsss_scanCascade 注释）。
 *
 *  根因（表头末列白盒回归）：旧实现只裁决单条赢家规则，属性读取全部
 *  只在这条规则里找；`XTableWidget::section:last { border-right: none }`
 *  特异度高（1+1×0x10，XCssStyleSheet.c:576-582）整条顶替 `::section`，
 *  末列因此只剩 border-right:none，背景/其余三边/字体全部丢失，
 *  xsssHdr_drawSection 无背景无边框返回 false，落回控件级盒路径被画成
 *  白色圆角盒。本函数让每条属性各自找「声明了它的最高权重规则」，高
 *  特异度规则只覆盖自己写的属性。
 *
 *  @param outWeight 可选，带回命中规则权重（未命中 0；真实权重恒
 *         ≥ (origin+1)*0x100000，0 可作「未写」哨兵）。
 */
static const XCssDeclaration* xsss_scanDecl(XStyleSheetStyle* self,
                                            const XObject* obj, uint32_t state,
                                            uint32_t extraPseudos,
                                            const char* pseudoElementWant,
                                            XCssProperty id,
                                            uint32_t* outWeight)
{
    const XCssDeclaration* d = NULL;
    uint32_t w = 0;
    (void)xsss_scanCascade(self, obj,
                           xsss_statePseudos(state) | extraPseudos,
                           pseudoElementWant, (int)id, &d, NULL, &w);
    if (outWeight) *outWeight = d ? w : 0;
    return d;
}

/* ---- 控件身份规则表（第三层缓存；结构契约见 XStyleSheetStyle.h 注）
 *      主路径：每 (控件,样式,代次) 收集一次全量身份命中，状态裁剪延
 *      迟到查询期——消灭 1015 版「负结论确认重扫」与逐属性重复扫描。 ---- */

/** @brief 收集态全源走查：与 xsss_scanRules 同一走查序，但末段伪类
 *         恒按 XSSS_PSEUDOS_ANY（不裁剪只记录掩码）、末段伪元素不淘
 *         汰只记录；逐命中选择器登记 {规则,权重,末段伪类掩码,末段伪
 *         元素}。收集序=源序×规则序×选择器序（查询期同序过滤+`>=`
 *         同权取后，与逐 (状态,伪元素) 全源扫描逐位等价，证明见头文
 *         件结构注与 xsss_selectorMatchesImpl 不变量注）。
 *
 *  @return 命中选择器总数（可能超 max）；仅前 max 条落表。 */
static int xsss_scanRulesCollect(XStyleSheetStyle* self, const XObject* obj,
                                 XsssWidgetRuleHit* hits, int max)
{
    const XCssStyleSheet* sheets[XSSS_MAX_CASCADE_SOURCES];
    int depths[XSSS_MAX_CASCADE_SOURCES];
    int count = xsss_collectSources(self, obj, sheets, depths);
    int n = 0;
    int s;
    for (s = 0; s < count; ++s) {
        const XCssStyleSheet* sheet = sheets[s];
        uint32_t originDepth =
            (uint32_t)(XSSS_ORIGIN_INLINE + depths[s]) * 0x100000u;
        int ri;
        for (ri = 0; ri < sheet->m_ruleCount; ++ri) {
            const XCssStyleRule* rule = &sheet->m_rules[ri];
            int si;
            for (si = 0; si < rule->m_selectorCount; ++si) {
                const XCssSelector* sel = &rule->m_selectors[si];
                const XCssBasicSelector* last = NULL;
                if (!xsss_selectorMatchesImpl(sel, obj, 0, NULL, true,
                                              &last))
                    continue;
                if (n < max) {
                    hits[n].m_rule = rule;
                    hits[n].m_weight = (uint32_t)ri +
                        (uint32_t)sel->m_specificity * 0x100u + originDepth;
                    hits[n].m_pseudoMask = last->m_pseudoClasses;
                    hits[n].m_pseudoElem = last->m_pseudoElement;
                }
                ++n;
            }
        }
    }
    return n;
}

/** @brief 取（必要时懒建/重填）控件身份规则表块。
 *
 *  键三重校验 (样式实例, 代次, vtable)，失配即原块重填（定长块原位
 *  复用，免分配抖动）；obj 非控件（含 NULL）返回 NULL，调用方回落
 *  逐查询全源扫描（与 1015 版 rcache 的 obj==NULL 短路同口径）。
 *  块由控件持有（XWidget::m_sssStyleCache），样式侧零新表。重填期
 *  间源条目环形替换会推进代次：本块随即失配、下次查询重填；本次走
 *  查内收集到的规则指针受 XSSS_SOURCE_CACHE_SIZE ≥ 单次收集触及槽
 *  位上限的容量保证恒有效（见 xsss_sourceSheet 容量注）。 */
static XsssWidgetCache* xsss_widgetCache(XStyleSheetStyle* self,
                                         const XObject* obj)
{
    XWidget* w;
    XsssWidgetCache* c;
    if (!self || !obj || !XObject_isWidgetType(obj)) return NULL;
    w = (XWidget*)obj;
    c = (XsssWidgetCache*)w->m_sssStyleCache;
    if (c && c->m_style == self && c->m_gen == self->m_gen &&
        c->m_class == XClassGetVtable((XClass*)obj))
        return c;
    if (!c) {
        c = (XsssWidgetCache*)XMalloc_System(sizeof(*c));
        if (!c) return NULL; /* OOM：永久回落即时扫描，永不出错。 */
        w->m_sssStyleCache = c;
    }
    c->m_style = self;
    c->m_gen = self->m_gen;
    c->m_class = XClassGetVtable((XClass*)obj);
    c->m_count = xsss_scanRulesCollect(self, obj, c->m_hits,
                                       XSSS_WIDGET_HITS_MAX);
    if (c->m_count > XSSS_WIDGET_HITS_MAX) c->m_count = -1; /* 降级标记。 */
    return c;
}

/** @brief 控件身份规则表查询：过滤期裁剪末段伪类与伪元素，同序同权
 *         取后。与 xsss_scanRules(self, obj, state, extra, want, ·, ·)
 *         逐位等价（集合代数证明见 XStyleSheetStyle.h 结构注）；块不可用
 *         （obj 非控件/OOM/超容量降级）时回落即时全源扫描保底。
 *
 *  @param extraPseudos 无 state 来源的伪类位（表头段位置四位，见文件头
 *         XSSS_PSEUDOCLASS_* 块）；普通属性路径传 0。
 *  @param outWeight 可选，带回赢家命中权重（未命中 0）——声明级查询的
 *         快路径据此免二次扫描即得权重。 */
static const XCssStyleRule* xsss_widgetRuleW(XStyleSheetStyle* self,
                                             const XObject* obj,
                                             uint32_t state,
                                             uint32_t extraPseudos,
                                             const char* pseudoElementWant,
                                             uint32_t* outWeight)
{
    XsssWidgetCache* c;
    const XCssStyleRule* bestRule = NULL;
    uint32_t bestWeight = 0;
    uint32_t ps;
    int i;
    if (outWeight) *outWeight = 0;
    if (!self) return NULL;
    c = xsss_widgetCache(self, obj);
    if (!c || c->m_count < 0) {
        uint32_t w = 0;
        bestRule = xsss_scanRules(self, obj, state, extraPseudos,
                                  pseudoElementWant, NULL, &w);
        if (outWeight && bestRule) *outWeight = w;
        return bestRule;
    }
    ps = xsss_statePseudos(state) | extraPseudos;
    for (i = 0; i < c->m_count; ++i) {
        const XsssWidgetRuleHit* hit = &c->m_hits[i];
        if ((hit->m_pseudoMask & ps) != hit->m_pseudoMask) continue;
        if (!xsss_pseudoElemTextMatches(hit->m_pseudoElem,
                                        pseudoElementWant))
            continue;
        if (!bestRule || hit->m_weight >= bestWeight) {
            bestRule = hit->m_rule;
            bestWeight = hit->m_weight;
        }
    }
    if (outWeight && bestRule) *outWeight = bestWeight;
    return bestRule;
}

/** @brief 控件身份规则表查询（免权重壳）。 */
static const XCssStyleRule* xsss_widgetRule(XStyleSheetStyle* self,
                                            const XObject* obj,
                                            uint32_t state,
                                            uint32_t extraPseudos,
                                            const char* pseudoElementWant)
{
    return xsss_widgetRuleW(self, obj, state, extraPseudos, pseudoElementWant,
                            NULL);
}

/** @brief 控件身份规则表的**声明级（叠加）**查询：返回命中规则中
 *         「声明了该属性」的最高权重规则内该属性的最后一条声明（同权取后）。
 *
 *  **仅表头 `::section` 伪元素路径使用**（经 xsss_declTextW / 表头专用
 *  族裁决）。通用控件属性路径必须走规则级 xsss_widgetDeclW，保持修复前
 *  语义——声明级叠加若同时用于通用路径，简写族里「低权重长写反压高权重
 *  简写」会让 outline（Outline 简写 vs outline-width/color/style）与
 *  border 宽（xg3_borderWidthPx 的 BorderWidth→Border 回落）跟整条规则
 *  口径分裂（复审第 2 轮 issues#1/#2）；叠加只在本函数服务的表头路径
 *  启用，两头都收敛。
 *
 *  与 xsss_widgetRule 的差别只在裁决粒度：那边整条规则赢家、未写该属性
 *  即负结论；这边每条属性各自找「写了它的最高权重规则」，未写该属性的
 *  高权重规则不参与该属性的裁决——正是 Qt declarations() 串接语义的单
 *  属性等价（低权重先应用、高权重只覆盖自己写的属性，见 xsss_scanCascade
 *  注释）。表头末列白盒回归的根因修复点：`::section:last { border-right:
 *  none }` 自此只覆盖 border-right，背景/其余三边/字体仍取自 `::section`。
 *
 *  块不可用（非控件/OOM/超容量降级）时回落 xsss_scanDecl 即时全源扫描。
 *
 *  @param extraPseudos 无 state 来源的伪类位（表头段位置四位）；普通属性
 *         路径传 0。@param pseudoElementWant NULL=普通属性路径。
 *  @param outWeight 可选，带回命中规则权重（未命中 0；真实权重恒
 *         ≥ (origin+1)*0x100000，0 可作「未写」哨兵）——简写族长写/
 *         简写混排的消费端按此裁决先后（见 xsss_declKey）。
 *  @return 命中声明（借用，随规则表失效）；未命中 NULL。 */
static const XCssDeclaration* xsss_stackDeclW(XStyleSheetStyle* self,
                                              const XObject* obj,
                                              uint32_t state,
                                              uint32_t extraPseudos,
                                              const char* pseudoElementWant,
                                              XCssProperty id,
                                              uint32_t* outWeight)
{
    XsssWidgetCache* c;
    const XCssStyleRule* winner;
    const XCssDeclaration* bestDecl;
    uint32_t winnerWeight = 0;
    uint32_t bestWeight = 0;
    uint32_t ps;
    int i;
    if (outWeight) *outWeight = 0;
    if (!self) return NULL;
    c = xsss_widgetCache(self, obj);
    if (!c || c->m_count < 0)
        /* 无身份表（非控件/OOM/超容量降级）：直接一次声明级全源扫描，
         * 不先做规则级扫描再重扫（与旧口径同量级）。 */
        return xsss_scanDecl(self, obj, state, extraPseudos,
                             pseudoElementWant, id, outWeight);
    winner = xsss_widgetRuleW(self, obj, state, extraPseudos,
                              pseudoElementWant, &winnerWeight);
    if (!winner) return NULL;
    /* 快路径（绝大多数绘制查询）：规则级赢家自己写了该属性时，它必是
     * 声明级赢家——其它命中规则权重不高于它，同权时它在同权组最后。 */
    bestDecl = xsss_findDecl(winner, id);
    if (bestDecl) {
        if (outWeight) *outWeight = winnerWeight;
        return bestDecl;
    }
    /* 慢路径（叠加语义的实际修复点）：赢家没写该属性时，沿全部命中
     * 规则找「写了它的最高权重规则」，而不是整条换人后直接答 NULL。 */
    ps = xsss_statePseudos(state) | extraPseudos;
    bestDecl = NULL;
    for (i = 0; i < c->m_count; ++i) {
        const XsssWidgetRuleHit* hit = &c->m_hits[i];
        const XCssDeclaration* d;
        if ((hit->m_pseudoMask & ps) != hit->m_pseudoMask) continue;
        if (!xsss_pseudoElemTextMatches(hit->m_pseudoElem,
                                        pseudoElementWant))
            continue;
        if (bestDecl && hit->m_weight < bestWeight) continue; /* 权重更低必败。 */
        d = xsss_findDecl(hit->m_rule, id);
        if (!d) continue; /* 该规则未写此属性：不参与本属性裁决。 */
        if (!bestDecl || hit->m_weight >= bestWeight) {
            bestDecl = d;
            bestWeight = hit->m_weight;
        }
    }
    if (outWeight && bestDecl) *outWeight = bestWeight;
    return bestDecl;
}

/** @brief 控件身份规则表的**规则级（单赢家）**查询：整条规则赢家内查
 *         该属性的最后一条声明；赢家没写该属性即负结论。
 *
 *  通用控件属性路径一律走本函数——与修复前的 xsss_lookup 语义逐位一致
 *  （赢家由 xsss_widgetRuleW 给出，权重为赢家权重）。声明级叠加只在
 *  表头路径（xsss_stackDeclW）启用，原因见其注释。
 *
 *  @param outWeight 可选，带回赢家权重（赢家未写该属性时不表态=0）。
 *  @return 命中声明（借用，随规则表失效）；未命中 NULL。 */
static const XCssDeclaration* xsss_widgetDeclW(XStyleSheetStyle* self,
                                               const XObject* obj,
                                               uint32_t state,
                                               uint32_t extraPseudos,
                                               const char* pseudoElementWant,
                                               XCssProperty id,
                                               uint32_t* outWeight)
{
    const XCssStyleRule* winner;
    const XCssDeclaration* d;
    uint32_t w = 0;
    if (outWeight) *outWeight = 0;
    if (!self) return NULL;
    winner = xsss_widgetRuleW(self, obj, state, extraPseudos,
                              pseudoElementWant, &w);
    if (!winner) return NULL;
    d = xsss_findDecl(winner, id);
    if (!d) return NULL;
    if (outWeight) *outWeight = w;
    return d;
}

/** @brief 不带权重的规则级（单赢家）查询（xsss_widgetDeclW 的免权重壳）。 */
static const XCssDeclaration* xsss_widgetDecl(XStyleSheetStyle* self,
                                              const XObject* obj,
                                              uint32_t state,
                                              uint32_t extraPseudos,
                                              const char* pseudoElementWant,
                                              XCssProperty id)
{
    return xsss_widgetDeclW(self, obj, state, extraPseudos, pseudoElementWant,
                            id, NULL);
}

/** @brief 级联「先后」判据键：权重为主、层序为次（同权=同一规则内，
 *         层序由调用方的族内优先级给定，保持本库既有的声明序近似）。
 *         键大者后应用（覆盖前者）。 */
static uint64_t xsss_declKey(uint32_t weight, int layer)
{
    return ((uint64_t)weight << 4) | (uint32_t)(layer & 0xF);
}

/** @brief 声明查询二选一：stack=true 走声明级叠加（仅表头 ::section
 *         伪元素路径），false 走规则级单赢家（通用控件属性路径，保持
 *         修复前语义）。
 *
 *  根因（复审第 2 轮）：声明级叠加若同时用于通用路径，简写族里「低权重
 *  长写反压高权重简写」会让 outline 族与 xg3_borderWidthPx 跟整条规则
 *  口径分裂（issues#1/#2）。叠加只保留在表头路径，通用路径统一回规则级。
 */
static const XCssDeclaration* xsss_declByMode(
    XStyleSheetStyle* self, bool stack, const XObject* obj, uint32_t state,
    uint32_t extraPseudos, const char* pseudoElement, XCssProperty id,
    uint32_t* outWeight)
{
    if (stack)
        return xsss_stackDeclW(self, obj, state, extraPseudos, pseudoElement,
                               id, outWeight);
    return xsss_widgetDeclW(self, obj, state, extraPseudos, pseudoElement, id,
                            outWeight);
}

/** @brief 简写族内两候选的「后应用者」裁决（带伪元素/附加伪类上下文）。
 *
 *  同一逻辑属性的简写族（`background`/`background-color`、`border`/
 *  `border-width` 等）要裁决先后。表头路径（stack=true）用声明级叠加：
 *  低权重规则里的长写不能盖掉高权重规则里的简写（如 base
 *  `background-color` + `:hover { background:url() }` 时 url 丢失——Qt
 *  是按权重升序串接全集、后声明覆盖）。通用路径（stack=false）两级查询
 *  都取同一赢家规则，键比较退化为层序（同权重），即既有近似口径。
 *  层序大者视为更晚声明——本库不保留规则内声明序。
 *
 *  @param stack true=声明级叠加（表头路径），false=规则级单赢家（通用）。
 *  @param idA/layerA、idB/layerB 两候选及其层序。一方未命中返回另一方。
 *  @return 级联键较大的声明。 */
static const XCssDeclaration* xsss_pickLaterDecl(
    XStyleSheetStyle* self, const XObject* obj, uint32_t state,
    uint32_t extraPseudos, const char* pseudoElement, bool stack,
    XCssProperty idA, int layerA, XCssProperty idB, int layerB)
{
    uint32_t wa = 0;
    uint32_t wb = 0;
    const XCssDeclaration* a = xsss_declByMode(self, stack, obj, state,
                                               extraPseudos, pseudoElement,
                                               idA, &wa);
    const XCssDeclaration* b = xsss_declByMode(self, stack, obj, state,
                                               extraPseudos, pseudoElement,
                                               idB, &wb);
    if (!a) return b;
    if (!b) return a;
    return xsss_declKey(wa, layerA) >= xsss_declKey(wb, layerB) ? a : b;
}

/** @brief 无伪元素上下文的简写族裁决（普通控件属性路径，规则级）。 */
static const XCssDeclaration* xsss_pickLaterDecl2(XStyleSheetStyle* self,
                                                  const XObject* obj,
                                                  uint32_t state,
                                                  XCssProperty idA,
                                                  int layerA,
                                                  XCssProperty idB,
                                                  int layerB)
{
    return xsss_pickLaterDecl(self, obj, state, 0, NULL, false, idA, layerA,
                              idB, layerB);
}

/** @brief 表头伪元素路径的声明值文本 + 命中规则权重（声明级叠加）。
 *
 *  仅表头 `::section` 路径使用：低权重 `::section` 与高权重
 *  `::section:last` 叠加，`last` 只覆盖自己写的属性。
 *
 *  注意：返回 NULL 不代表权重为 0——声明存在但 m_value 为空的边界下，
 *  权重仍可能已回带（声明级/规则级查询均如此）；调用方必须先判返回值
 *  再使用权重（本文件调用方均已先判）。
 */
static const char* xsss_declTextW(XStyleSheetStyle* self, const XObject* obj,
                                  uint32_t state, uint32_t extraPseudos,
                                  const char* pseudoElement, XCssProperty id,
                                  char* buf, size_t cap, uint32_t* outWeight)
{
    const XCssDeclaration* d = xsss_stackDeclW(self, obj, state, extraPseudos,
                                               pseudoElement, id, outWeight);
    if (!d || !d->m_value) return NULL;
    return xsss_declText(d, buf, cap);
}

/**
 * @brief 在级联全源（应用级 + 控件自身 + 祖先 sheets）中查该属性的最优
 *        先声明。主路径=控件身份规则表的**规则级**裁决（xsss_widgetDecl）：
 *        整条规则赢家内查该属性，赢家没写即未命中——修复前单赢家语义，
 *        通用路径保持逐字节不变。声明级叠加只在表头 ::section 路径启用
 *        （xsss_stackDeclW / xsss_declTextW，见其注释）。
 */
static const XCssDeclaration* xsss_lookup(XStyleSheetStyle* self,
                                          const XObject* obj, uint32_t state,
                                          XCssProperty id)
{
    if (!self) return NULL;
    return xsss_widgetDecl(self, obj, state, 0, NULL, id);
}

/* ==================== 底层样式回落 ==================== */

/** @brief 底层样式（显式设置或全局默认）。 */
static XStyle* xsss_source(XStyleSheetStyle* self)
{
    if (self->m_source) return self->m_source;
    return XStyle_defaultStyle();
}

/* ==================== 绘制分派 ==================== */

/* ===== G4 新增区前置声明（定义在文件尾 G4 锚点内） ===== */
static bool xsss4_resolveColorValue(const char* value,
                                    const XStyleOption* option,
                                    uint32_t* outColor, bool* outIsGradient,
                                    XCssGradient* outGradient);
static bool xsss4_applyFontVariant(XFont* font, const char* text);
static bool xsss4_applySpacingLength(XFont* font, const char* text,
                                     const XCssLengthContext* ctx,
                                     bool isLetter);
static void xsss_applyTextTransform(XStyleSheetStyle* self,
                                    const XObject* obj,
                                    XStyleOption* option);

/* ===== 子元素矩形路径前置声明（定义在文件尾 G3 区，qtalign 2026-11-11） ===== */
static int xg3_borderWidthPx(XStyleSheetStyle* self, const XObject* obj,
                             uint32_t state, const XCssLengthContext* ctx);

/** @brief 应用文本色覆盖（绘制前：影响底层文本渲染色）。
 *
 *  对标 QSS 级联：命中 color 时覆盖 option 文本色后交底层绘制；
 *  背景色在底层绘制之后单独覆盖（见 xsss_applyBackground）。
 *
 *  G4 扩展取色链：XCssParseColor 未命中时依次尝试 palette(角色名)
 *  与渐变函数（对标 qcssparser.cpp parseColorValue 的
 *  PlainColor→Palette→Gradient 三态序）。渐变命中时文本管线单色画
 *  笔不可消费——维持不覆盖（能力边界登记 XGui.md），渐变值在背景
 *  路径衔接栅格化消费（衔接点见文件尾 G4 锚注）。 */
static void xsss_applyTextColor(XStyleSheetStyle* self, const XObject* obj,
                                XStyleOption* option)
{
    const XCssDeclaration* fg;
    uint32_t color;
    char buf[256];
    const char* text;
    bool isGradient = false;
    XCssGradient gradient;
    if (!self || !option) return;
    if (self->m_sheet.m_ruleCount == 0) return;
    fg = xsss_lookup(self, obj, option->m_state,
                     XCssProperty_Color);
    if (!fg || !fg->m_value) return;
    text = xsss_declText(fg, buf, sizeof(buf));
    if (!text || !*text) return;
    if (!xsss4_resolveColorValue(text, option, &color, &isGradient,
                                 &gradient))
        return;
    if (isGradient) return;
    option->m_textColor = color;
}

/* ==================== 字体消费端 ==================== */

/** @brief 字号关键字 → 相对档位 -3..3（对标 qcssparser
 *         setFontSizeFromValue 的 fontSizeAdjustment：已核对子集
 *         small=-1/medium=0/large=1/x-large=2/xx-large=3；xx-small/
 *         x-small 不在 Qt KnownIdentifier 表，按任务要求补齐 CSS
 *         7 级同索引口径）。 */
static bool xsss_fontSizeKeyword(const char* s, int* adjustment)
{
    static const char* const kws[7] = { "xx-small", "x-small", "small",
                                        "medium",   "large",   "x-large",
                                        "xx-large" };
    int i;
    if (!s) return false;
    for (i = 0; i < 7; ++i) {
        if (XStrcasecmp(s, kws[i]) == 0) {
            *adjustment = i - 3;
            return true;
        }
    }
    return false;
}

/** @brief 应用字号（px/pt/关键字/em/ex/%）。
 *
 *  分派对标 setFontSizeFromValue：pt → XFont_setPointSizeF（Qt
 *  setPointSizeF 同构）、px → XFont_setPixelSize、关键字 → 相对
 *  档位。em/ex/% 以 ctx->fontPixelSize（画笔当前字号）为参考系——
 *  CSS 语义上字号 % 相对继承字号而非盒矩形（与盒模型 % 参考系不
 *  同，摘要已声明）；参考不可得按 0 不调整。关键字档位系数取 CSS
 *  规范 7 级 {60,75,89,100,120,150,200}%（Qt 端为 defaultFont 尺寸
 *  × updateFontHelper 系数表；该系数原文在沙箱内多路抓取均被截断
 *  未能逐值核对，索引口径按 setFontSizeFromValue 已核对部分对齐）。
 */
static bool xsss_applyFontSize(XFont* font, const char* text,
                               const XCssLengthContext* ctx)
{
    int adj = 0;
    XCssLength len;
    if (!font || !text || !*text) return false;
    if (xsss_fontSizeKeyword(text, &adj)) {
        static const int factors[7] = { 60, 75, 89, 100, 120, 150, 200 };
        if (!ctx || ctx->fontPixelSize <= 0) return false;
        XFont_setPixelSize(
            font, xsss_roundHalfAway(ctx->fontPixelSize *
                                     factors[adj + 3] / 100.0));
        return true;
    }
    if (!XCssParseLengthEx(text, &len)) return false;
    switch (len.m_unit) {
    case XCssLengthUnit_Px:
        if (len.m_value <= 0.0) return false; /* 0/负不调整（旧口径 px>0 生效）。 */
        XFont_setPixelSize(font, xsss_roundHalfAway(len.m_value));
        return true;
    case XCssLengthUnit_Pt:
        if (len.m_value <= 0.0) return false;
        XFont_setPointSizeF(font, len.m_value); /* 对标 Qt pt→setPointSizeF。 */
        return true;
    case XCssLengthUnit_Em:
    case XCssLengthUnit_Ex:
    case XCssLengthUnit_Percent: {
        double px;
        if (!ctx || ctx->fontPixelSize <= 0) return false;
        px = len.m_value * ctx->fontPixelSize;
        if (len.m_unit == XCssLengthUnit_Ex)
            px /= 2.0; /* x 高近似（见 XCssLengthContext 注释）。 */
        else if (len.m_unit == XCssLengthUnit_Percent)
            px /= 100.0;
        if (px <= 0.0) return false;
        XFont_setPixelSize(font, xsss_roundHalfAway(px));
        return true;
    }
    default:
        return false;
    }
}

/** @brief 应用 font-weight（bold/normal 关键字 + 100..900 数值；
 *         对标 setFontWeightFromValue：Normal/Bold 关键字 → 权重
 *         枚举、数值夹取——XFont 权重表 100..900，区间外忽略）。 */
static bool xsss_applyFontWeight(XFont* font, const char* text)
{
    const char* q;
    double v = 0.0;
    if (!font || !text) return false;
    if (XStrcasecmp(text, "bold") == 0) {
        XFont_setWeight(font, XFont_Bold);
        return true;
    }
    if (XStrcasecmp(text, "normal") == 0) {
        XFont_setWeight(font, XFont_Normal);
        return true;
    }
    if (!XIsDigit((unsigned char)text[0])) return false;
    q = text;
    if (!xsss_parseDouble(&q, &v) || *q != '\0') return false;
    if (v < 100.0 || v > 900.0) return false;
    XFont_setWeight(font, xsss_roundHalfAway(v));
    return true;
}

/** @brief 应用 font-style（italic/oblique/normal；对标
 *         setFontStyleFromValue）。 */
static bool xsss_applyFontStyle(XFont* font, const char* text)
{
    if (!font || !text) return false;
    if (XStrcasecmp(text, "italic") == 0 ||
        XStrcasecmp(text, "oblique") == 0) {
        XFont_setItalic(font, true);
        return true;
    }
    if (XStrcasecmp(text, "normal") == 0) {
        XFont_setItalic(font, false);
        return true;
    }
    return false;
}

/** @brief 应用 font-family（对标 setFontFamilyFromValues 列表语义 +
 *         XFont 单字族约束取首个有效字族）：
 *         - 逗号分隔字族列表取首个非空段；
 *         - 引号 "..."/'...' 剥除（引号内空格保留）；
 *         - 未引号多词字族（"Times New Roman"）空白折叠合并。 */
static bool xsss_applyFontFamily(XFont* font, const char* text)
{
    char family[128];
    const char* p = text;
    if (!font || !text) return false;
    while (*p) {
        const char* seg;
        const char* q;
        const char* e;
        char qch = 0;
        size_t w = 0;
        seg = p;
        while (*p && *p != ',') ++p;
        q = seg;
        e = p;
        if (*p == ',') ++p;
        while (q < e && XIsSpace((unsigned char)*q)) ++q;
        while (e > q && XIsSpace((unsigned char)e[-1])) --e;
        if (q < e && (q[0] == '"' || q[0] == '\'')) {
            qch = q[0];
            ++q;
            if (e > q && e[-1] == qch) --e;
        }
        for (; q < e && w + 1 < sizeof(family); ++q) {
            char c = q[0];
            if (qch == 0 && (c == '"' || c == '\'')) continue;
            if (qch == 0 && XIsSpace((unsigned char)c)) {
                if (w > 0 && family[w - 1] != ' ') family[w++] = ' ';
                continue;
            }
            family[w++] = c;
        }
        while (w > 0 && family[w - 1] == ' ') --w;
        family[w] = '\0';
        if (w > 0) {
            XFont_setFamily(font, family);
            return true; /* 首个有效字族即用（Qt setFamilies 首项生效）。 */
        }
        /* 首段为空（",, serif" 之类）→ 继续下一段。 */
    }
    return false;
}

/** @brief font 简写解析（对标 extractFont → parseShorthandFontProperty
 *         分派；token 流：样式/字重关键字 → 字号（含字号关键字）→
 *         字族）。
 *
 *  口径：
 *  - 斜杠行高容忍跳过："12px/30px" 截去行高、独立 "/1.5" token 整体
 *    忽略（行高不作用于 XFont；Qt 侧 line-height 不入 QFont）；
 *  - 引号段（"My Font"/'My Font'）整体作字族段（可含空格）；
 *  - 逗号字族列表取首个有效段；
 *  - 其余未知 token（小型大写变体等）忽略。 */
static bool xsss_applyFontShorthand(XFont* font, const char* text,
                                    const XCssLengthContext* ctx)
{
    char family[128];
    size_t fw = 0;
    bool hasFamily = false;
    bool familyDone = false;
    bool applied = false;
    const char* p = text;
    if (!font || !text) return false;
    while (*p) {
        char tok[64];
        size_t tl = 0;
        bool comma = false;
        if (XIsSpace((unsigned char)*p)) {
            ++p;
            continue;
        }
        if (*p == '"' || *p == '\'') {
            /* 引号段：字族段，可含空格，剥引号。 */
            char qch = *p++;
            while (*p && *p != qch && tl + 1 < sizeof(tok)) {
                if (XIsSpace((unsigned char)*p)) {
                    if (tl > 0 && tok[tl - 1] != ' ') tok[tl++] = ' ';
                } else {
                    tok[tl++] = *p;
                }
                ++p;
            }
            if (*p == qch) ++p;
            while (tl > 0 && tok[tl - 1] == ' ') --tl;
            tok[tl] = '\0';
            if (*p == ',') {
                comma = true;
                ++p;
            }
            if (!hasFamily && !familyDone && tl > 0) {
                XMemcpy(family, tok, tl + 1);
                fw = tl;
                hasFamily = true;
            }
            if (comma) familyDone = true;
            continue;
        }
        while (*p && !XIsSpace((unsigned char)*p) && *p != ',' &&
               tl + 1 < sizeof(tok))
            tok[tl++] = *p++;
        tok[tl] = '\0';
        if (*p == ',') {
            comma = true;
            ++p;
        }
        if (tl == 0) continue;
        if (tok[0] == '/') continue; /* 独立行高段 "/1.5" 容忍跳过。 */
        {
            /* 截去贴写行高（"12px/30px"）。 */
            size_t k;
            for (k = 1; k < tl; ++k) {
                if (tok[k] == '/') {
                    tok[k] = '\0';
                    break;
                }
            }
        }
        /* 分类：样式/字重关键字 → 字号 → 字族累积。 */
        if (XStrcasecmp(tok, "bold") == 0) {
            XFont_setWeight(font, XFont_Bold);
            applied = true;
        } else if (XStrcasecmp(tok, "normal") == 0) {
            XFont_setWeight(font, XFont_Normal);
            XFont_setItalic(font, false);
            applied = true;
        } else if (XStrcasecmp(tok, "italic") == 0 ||
                   XStrcasecmp(tok, "oblique") == 0) {
            XFont_setItalic(font, true);
            applied = true;
        } else if (XIsDigit((unsigned char)tok[0]) &&
                   xsss_applyFontWeight(font, tok)) {
            applied = true;
        } else if (xsss_applyFontSize(font, tok, ctx)) {
            applied = true; /* 长度或字号关键字。 */
        } else if (!familyDone) {
            /* 未引号字族段：多词空格合并（"Times New Roman"）。 */
            size_t i;
            if (hasFamily && fw > 0 && fw + 1 < sizeof(family))
                family[fw++] = ' ';
            for (i = 0; tok[i] && fw + 1 < sizeof(family); ++i)
                family[fw++] = tok[i];
            hasFamily = true;
        }
        if (comma) familyDone = true;
    }
    if (hasFamily && fw > 0) {
        family[fw] = '\0';
        XFont_setFamily(font, family);
        applied = true;
    }
    return applied;
}

/** @brief 字体族声明候选（font 简写 vs 长写，按级联键排序后逐条应用）。 */
typedef struct XsssFontDecl
{
    const XCssDeclaration* m_decl; /**< 候选声明（借用）。 */
    uint64_t m_key;                /**< 级联键（xsss_declKey）。 */
    int m_kind;                    /**< 0=family 1=size 2=weight 3=style
                                        4=font 简写。 */
} XsssFontDecl;

/** @brief 按级联键升序应用字体族声明（同键保持传入序）。
 *
 *  `font` 简写会一次性重置 family/size/weight/style，因此族内**必须**
 *  按 Qt declarations() 的串接序逐条应用（低权重先、高权重后），否则
 *  低权重规则的 `font` 简写会覆盖高权重规则的 `font-weight`。同权重
 *  （同一规则内）沿用本库既有口径：长写在先、简写在后（layer 4）。
 *
 *  @return 有应用返回 true。 */
static bool xsss_fontDeclsApply(XFont* font, XCssLengthContext* ctx,
                                XsssFontDecl* list, int n)
{
    int i;
    int j;
    bool changed = false;
    char buf[256];
    const char* text;
    for (i = 1; i < n; ++i) { /* 插入排序：稳定、n ≤ 5。 */
        XsssFontDecl cur = list[i];
        j = i - 1;
        while (j >= 0 && list[j].m_key > cur.m_key) {
            list[j + 1] = list[j];
            --j;
        }
        list[j + 1] = cur;
    }
    for (i = 0; i < n; ++i) {
        if (!list[i].m_decl || !list[i].m_decl->m_value) continue;
        text = xsss_declText(list[i].m_decl, buf, sizeof(buf));
        if (!text || !*text) continue;
        switch (list[i].m_kind) {
        case 0:
            if (xsss_applyFontFamily(font, text)) changed = true;
            break;
        case 1:
            if (xsss_applyFontSize(font, text, ctx)) changed = true;
            break;
        case 2:
            if (xsss_applyFontWeight(font, text)) changed = true;
            break;
        case 3:
            if (xsss_applyFontStyle(font, text)) changed = true;
            break;
        default:
            if (xsss_applyFontShorthand(font, text, ctx)) changed = true;
            break;
        }
    }
    return changed;
}

/** @brief 收集字体族五条候选（含权重与层序；未命中的 decl 为 NULL）。
 *
 *  @param stack true=声明级叠加（表头 ::section 路径）；false=规则级单
 *         赢家（通用控件路径，与修复前口径一致）。 */
static int xsss_fontDeclsCollect(XStyleSheetStyle* self, const XObject* obj,
                                 uint32_t state, uint32_t extraPseudos,
                                 const char* pseudoElement, bool stack,
                                 XsssFontDecl out[5])
{
    static const XCssProperty kIds[5] = {
        XCssProperty_FontFamily, XCssProperty_FontSize,
        XCssProperty_FontWeight, XCssProperty_FontStyle,
        XCssProperty_Font
    };
    int i;
    for (i = 0; i < 5; ++i) {
        uint32_t w = 0;
        out[i].m_decl = xsss_declByMode(self, stack, obj, state, extraPseudos,
                                        pseudoElement, kIds[i], &w);
        out[i].m_key = xsss_declKey(w, i);
        out[i].m_kind = i;
    }
    return 5;
}

/** @brief 应用字体覆盖（绘制前：font-family/font-size/weight/style 及
 *         G4 的 font-variant/letter-spacing/word-spacing 命中时重设画
 *         家字体，对标 extractFont 的逐声明分派）。 */
static void xsss_applyFont(XStyleSheetStyle* self, const XObject* obj,
                           const XStyleOption* option, XPainter* painter)
{
    const XCssDeclaration* variant;
    const XCssDeclaration* letterSp;
    const XCssDeclaration* wordSp;
    XsssFontDecl fontDecls[5];
    XFont font;
    XCssLengthContext ctx;
    char buf[256];
    const char* text;
    XString* famOrig;
    bool changed = false;
    if (!self || !option || !painter) return;
    if (self->m_sheet.m_ruleCount == 0) return;
    /* 基准字体与 em/ex/% 参考系：画笔当前字体（底层绘制会再按控件
     * 字体覆盖；字号相对单位的参考系=该基准的像素高）。 */
    {
        const XFont* cur = XPainter_font(painter);
        if (!cur) return;
        font = *cur;
        ctx = xsss_lengthContext(painter, NULL);
    }
    famOrig = font.m_family;
    /* 字体族取自规则级赢家（stack=false：通用路径保持修复前单赢家口径，
     * 五行候选同权，排序后即既有「长写→font 简写」应用序）；variant/
     * letter-spacing/word-spacing 是独立属性，免权重单点查询即可。 */
    (void)xsss_fontDeclsCollect(self, obj, option->m_state, 0, NULL, false,
                                fontDecls);
    if (xsss_fontDeclsApply(&font, &ctx, fontDecls, 5)) changed = true;
    /* G4 文本属性消费：font-variant / letter-spacing / word-spacing
     * → 画家字体旗标（对标 setTextVariantFromValue →
     * QFont::setCapitalization、setLetterSpacingFromValue →
     * QFont::setLetterSpacing(AbsoluteSpacing)）。可见效果受字体渲染
     * 器能力边界约束（旗标当前渲染链零消费，登记 XGui.md），旗标本
     * 身按 Qt 口径落盘。 */
    variant = xsss_lookup(self, obj, option->m_state,
                          XCssProperty_FontVariant);
    letterSp = xsss_lookup(self, obj, option->m_state,
                           XCssProperty_LetterSpacing);
    wordSp = xsss_lookup(self, obj, option->m_state,
                         XCssProperty_WordSpacing);
    if (variant && variant->m_value) {
        text = xsss_declText(variant, buf, sizeof(buf));
        if (text && *text && xsss4_applyFontVariant(&font, text))
            changed = true;
    }
    if (letterSp && letterSp->m_value) {
        text = xsss_declText(letterSp, buf, sizeof(buf));
        if (text && *text &&
            xsss4_applySpacingLength(&font, text, &ctx, true))
            changed = true;
    }
    if (wordSp && wordSp->m_value) {
        text = xsss_declText(wordSp, buf, sizeof(buf));
        if (text && *text &&
            xsss4_applySpacingLength(&font, text, &ctx, false))
            changed = true;
    }
    if (changed) XPainter_setFont(painter, &font);
    /* 工作字体被 setFamily 替换出的自建家族串就地释放：画家经
     * VXFont_copy 已深拷贝接管（驻留家族共享同一串），本地不释放即
     * 每次绘制漏一串（LSan 实证，QSS font 简写/font-family 路径）。
     * 不可释情形=共享串：未替换（指针=初值，仍与画家当前字体共享）
     * 与进程期共享串（默认家族单例 + 家族串驻留表成员，2026-10-20
     * 驻留收编）——一律经 XFont_isSharedFamily 判定（已公开），原
     * XFont_init 探针只识别默认单例，驻留收编后会误删驻留串令全进程
     * 同家族字体悬空。 */
    if (font.m_family != famOrig && !XFont_isSharedFamily(font.m_family))
        XClassDelete((XClass*)font.m_family);
}

/** @brief 应用文本装饰（绘制前：作用于画家字体——完整对标 Qt
 *         setTextDecorationFromValues → QFont）。
 *
 *  Qt 语义：值表逐项处理——underline/overline/line-through 各自置
 *  位、none 清全部三者；blink 与未知标识不在 KnownIdentifier 表、
 *  直接忽略；空格组合即多值顺序逐个生效（"underline none" net 为
 *  无装饰，顺序敏感，与 Qt 一致）。装饰线由文本渲染器按字体标志
 *  绘制，而非在矩形上补画线。 */
static void xsss_applyTextDecoration(XStyleSheetStyle* self,
                                     const XObject* obj,
                                     XStyleOption* option,
                                     XPainter* painter)
{
    const XCssDeclaration* d;
    const XFont* cur;
    XFont font;
    char buf[256];
    const char* v;
    bool set = false;
    if (!self || !option || !painter) return;
    if (self->m_sheet.m_ruleCount == 0) return;
    d = xsss_lookup(self, obj, option->m_state,
                    XCssProperty_TextDecoration);
    if (!d || !d->m_value) return;
    v = xsss_declText(d, buf, sizeof(buf));
    if (!v || !*v) return;
    cur = XPainter_font(painter);
    if (!cur) return;
    font = *cur;
    while (*v) {
        char tok[64];
        size_t tl = 0;
        while (v[tl] && !XIsSpace((unsigned char)v[tl]) &&
               tl + 1 < sizeof(tok))
            ++tl;
        XMemcpy(tok, v, tl);
        tok[tl] = '\0';
        v += tl;
        while (*v && XIsSpace((unsigned char)*v)) ++v;
        if (tl == 0) continue;
        if (XStrcasecmp(tok, "underline") == 0) {
            XFont_setUnderline(&font, true);
            set = true;
        } else if (XStrcasecmp(tok, "overline") == 0) {
            XFont_setOverline(&font, true);
            set = true;
        } else if (XStrcasecmp(tok, "line-through") == 0) {
            XFont_setStrikeOut(&font, true);
            set = true;
        } else if (XStrcasecmp(tok, "none") == 0) {
            XFont_setUnderline(&font, false);
            XFont_setOverline(&font, false);
            XFont_setStrikeOut(&font, false);
            set = true;
        }
        /* blink 与未知装饰忽略（对标 Qt 未知标识跳过）。 */
    }
    if (set) XPainter_setFont(painter, &font);
}

/* G3 新增区（文件尾锚点之间）背景图像/渐变/border-image/outline/image
 * 属性消费入口的前置声明（定义在尾部）。 */
/** @brief url 路径缓冲容量（资源路径 + NUL；超长整串拒绝不截断）。 */
#define XSSS3_URL_CAP 512

static void xg3_drawGradient(XStyleSheetStyle* self, const XObject* obj,
                             const XStyleOption* option, XPainter* painter,
                             const XRect* boxRect, const XCssGradient* grad,
                             const char* keyText);
static void xg3_drawBackgroundImage(XStyleSheetStyle* self,
                                    const XObject* obj,
                                    const XStyleOption* option,
                                    XPainter* painter, const XRect* boxRect,
                                    const char* shorthandUrl);
static bool xg3_borderImageDraw(XStyleSheetStyle* self, const XObject* obj,
                                const XStyleOption* option, XPainter* painter,
                                const XRect* boxRect,
                                const XCssLengthContext* ctx);
static void xg3_outlineDraw(XStyleSheetStyle* self, const XObject* obj,
                            const XStyleOption* option, XPainter* painter,
                            const XRect* boxRect, const XCssLengthContext* ctx);
static void xg3_ruleImageDraw(XStyleSheetStyle* self, const XObject* obj,
                              const XStyleOption* option, XPainter* painter,
                              const XRect* boxRect,
                              const XCssLengthContext* ctx);
/** @brief 普通边框绘制实现（原 xsss_drawBorder 函数体；定义见分派壳
 *         之后）。 */
static void xg3_borderDrawImpl(XStyleSheetStyle* self, const XObject* obj,
                               const XStyleOption* option, XPainter* painter,
                               const XRect* boxRect,
                               const XCssLengthContext* ctx);

/** @brief 应用背景色/背景图像覆盖（绘制后：QSS 背景优先于底层面板填充）。
 *
 *  透明语义（任务批一 #6）：alpha==0 跳过 fillRect（对标 Qt 透明
 *  画刷填充为无操作，底层面板透出；transparent 具名色即此路径）。
 *  G3 扩展（对标 QRenderRule::drawBackground 的分支序）：背景值经
 *  G4 取色链 xsss4_resolveColorValue（色→palette→渐变三态序，G4 锚
 *  注约定接线点）解析——纯色/palette 角色色按原口径填充、渐变走
 *  G3 栅格化（xg3_drawGradient，ObjectBoundingMode 坐标）；值非色
 *  时尝试 url(...)（uri 分支——装载平铺绘制）；background-image
 *  声明独立消费（repeat/position 见 G3 新增区 xg3_drawBackground-
 *  Image）。无图像/渐变声明时各扩展入口首行短路，行为与旧实现
 *  逐字节一致（G4 并入前未识别值=不绘制，此后 palette 色生效）。 */
static void xsss_applyBackground(XStyleSheetStyle* self, const XObject* obj,
                                 const XStyleOption* option,
                                 XPainter* painter, const XRect* boxRect)
{
    const XCssDeclaration* bg;
    uint32_t color;
    char buf[256];
    const char* text;
    if (!self || !option || !painter) return;
    if (self->m_sheet.m_ruleCount == 0) return;
    /* BackgroundColor 与 background 简写同族：按级联键裁决后应用者
     * （同权重时 long-hand 优先——本库既有口径）。声明级级联只保证
     * 「每条属性取最高权重规则」，族内先后还要再比一次，否则高权重
     * 规则的 `background: url(...)` 会被低权重规则的 background-color
     * 顶掉（Qt declarations() 按权重升序串接、后声明覆盖）。 */
    bg = xsss_pickLaterDecl2(self, obj, option->m_state,
                             XCssProperty_BackgroundColor, 1,
                             XCssProperty_Background, 0);
    text = (bg && bg->m_value) ? xsss_declText(bg, buf, sizeof(buf)) : NULL;
    if (text && *text) {
        bool isGradient = false;
        XCssGradient grad;
        char url[XSSS3_URL_CAP];
        if (xsss4_resolveColorValue(text, option, &color, &isGradient,
                                    &grad)) {
            if (isGradient) {
                /* 渐变画刷（对标 drawBackground 的 brush 分支；坐标
                 * ObjectBoundingMode 口径，栅格化在 xg3_drawGradient）。 */
                xg3_drawGradient(self, obj, option, painter, boxRect,
                                 &grad, text);
            } else if ((color & 0xFF000000u) != 0) {
                /* 全透明 → 不填充（透明画刷无像素，同旧口径）。 */
                XPainter_fillRect(painter,
                                  boxRect ? boxRect : &option->m_rect,
                                  color);
            }
        } else if (XCssParseUrlPath(text, url, sizeof(url))) {
            /* background 简写携带 url(...)（对标 extractBackground 的
             * uri 分支）；repeat/position 与 background-image 同路。 */
            xg3_drawBackgroundImage(self, obj, option, painter, boxRect,
                                    url);
        }
    }
    xg3_drawBackgroundImage(self, obj, option, painter, boxRect, NULL);
}

/* ==================== 盒模型 ==================== */

/** @brief 单声明长度取值 → 像素（带上下文；失败不动 *out）。 */
static bool xsss_declPx(XStyleSheetStyle* self, const XObject* obj,
                        uint32_t state, XCssProperty id,
                        const XCssLengthContext* ctx, bool horizontal,
                        int* out)
{
    const XCssDeclaration* d;
    char buf[256];
    const char* text;
    XCssLength len;
    d = xsss_lookup(self, obj, state, id);
    if (!d || !d->m_value) return false;
    text = xsss_declText(d, buf, sizeof(buf));
    if (!text || !*text) return false;
    if (!XCssParseLengthEx(text, &len)) return false;
    *out = xsss_lengthPx(&len, ctx, horizontal);
    return true;
}

/** @brief CSS 盒简写多值展开（对标 qtbase qcssparser
 *         ValueExtractor::lengthValues）。
 *
 *  根因（R-28）：此前简写值整体喂给前缀解析，"4px 8px" 被吞成 4 当
 *  单值四边；margin 的多值展开分支因此成死代码。CSS 盒语义（Qt 同）：
 *  token 序为顺时针「上 右 下 左」——1 值=四边；2 值=上下/左右；
 *  3 值=上/左右/下；4 值=上右下左。out 为调用方约定的 左/上/右/下
 *  序；返回有效长度 token 数（0=无可解析长度，交由单侧声明回落）。
 *  各边独立换算（% 按轴：左右参考宽、上下参考高；em/ex 按上下文
 *  字体高）。 */
static int xsss_boxExpand(const char* value, const XCssLengthContext* ctx,
                          int out[4])
{
    XCssLength vals[4];
    XCssLength ordered[4];
    int n = 0;
    int i;
    for (i = 0; i < 4; ++i) {
        vals[i].m_value = 0.0;
        vals[i].m_unit = XCssLengthUnit_None;
        ordered[i] = vals[i];
        out[i] = 0;
    }
    while (value && *value && n < 4) {
        char buf[64];
        size_t tl = 0;
        while (value[tl] && !XIsSpace((unsigned char)value[tl]) &&
               tl + 1 < sizeof(buf))
            ++tl;
        XMemcpy(buf, value, tl);
        buf[tl] = '\0';
        value += tl;
        while (*value && XIsSpace((unsigned char)*value)) ++value;
        if (tl > 0 && XCssParseLengthEx(buf, &vals[n])) ++n;
    }
    switch (n) {
    case 1: /* 单值四边。 */
        ordered[0] = ordered[1] = ordered[2] = ordered[3] = vals[0];
        break;
    case 2: /* 上下=值1、左右=值2。 */
        ordered[1] = ordered[3] = vals[0];
        ordered[0] = ordered[2] = vals[1];
        break;
    case 3: /* 上=值1、左右=值2、下=值3。 */
        ordered[1] = vals[0];
        ordered[0] = ordered[2] = vals[1];
        ordered[3] = vals[2];
        break;
    case 4: /* 顺时针 上右下左 → 左/上/右/下。 */
        ordered[1] = vals[0];
        ordered[2] = vals[1];
        ordered[3] = vals[2];
        ordered[0] = vals[3];
        break;
    default:
        break;
    }
    for (i = 0; i < 4; ++i)
        out[i] = xsss_lengthPx(&ordered[i], ctx, i == 0 || i == 2);
    return n;
}

/** @brief 查询盒模型内边距（padding 简写 + 单侧长写）。
 *
 *  stack=true（表头路径，声明级叠加）：简写提供四边基准值，单侧长写
 *  只在级联键**严格更大**时覆盖该边——跨规则高权重覆盖低权重，同权重
 *  保持本库既有口径（简写优先，层序：单侧 0 < 简写 1）；否则低权重规则
 *  的 `padding-left` 会顶掉高权重规则的 `padding` 简写。
 *  stack=false（通用控件路径，规则级单赢家）：两级查询都取同一赢家规则，
 *  键比较退化为层序——简写可解析即四边生效、单侧不覆盖，与修复前逐位
 *  一致。
 *
 *  @param stack true=声明级叠加（表头路径），false=规则级单赢家。
 *  @param extraPseudos/pseudoElement 伪元素上下文（普通控件路径传
 *         0/NULL）。
 */
static void xsss_paddingResolve(XStyleSheetStyle* self, const XObject* obj,
                                uint32_t state, uint32_t extraPseudos,
                                const char* pseudoElement, bool stack,
                                const XCssLengthContext* ctx, int out[4])
{
    static const XCssProperty kPadSide[4] = {
        XCssProperty_PaddingLeft, XCssProperty_PaddingTop,
        XCssProperty_PaddingRight, XCssProperty_PaddingBottom
    };
    const XCssDeclaration* d;
    char buf[256];
    const char* text;
    uint32_t w = 0;
    uint64_t shKey = 0;
    bool hasSh = false;
    int i;
    out[0] = out[1] = out[2] = out[3] = 0; /* 左/上/右/下。 */
    d = xsss_declByMode(self, stack, obj, state, extraPseudos, pseudoElement,
                        XCssProperty_Padding, &w);
    if (d && d->m_value) {
        text = xsss_declText(d, buf, sizeof(buf));
        if (text && *text && xsss_boxExpand(text, ctx, out) > 0) {
            hasSh = true;
            shKey = xsss_declKey(w, 1);
        }
    }
    /* 单侧长写（% 按轴：左右参考宽、上下参考高）。 */
    for (i = 0; i < 4; ++i) {
        uint32_t ws = 0;
        XCssLength len;
        int v;
        d = xsss_declByMode(self, stack, obj, state, extraPseudos,
                            pseudoElement, kPadSide[i], &ws);
        if (!d || !d->m_value) continue;
        text = xsss_declText(d, buf, sizeof(buf));
        if (!text || !*text || !XCssParseLengthEx(text, &len)) continue;
        v = xsss_lengthPx(&len, ctx, i == 0 || i == 2);
        if (!hasSh || xsss_declKey(ws, 0) > shKey) out[i] = v;
    }
}

/** @brief 查询盒模型内边距（padding 系列声明；1/2/3/4 值简写展开）。 */
static void xsss_padding(XStyleSheetStyle* self, const XObject* obj,
                         uint32_t state, const XCssLengthContext* ctx,
                         int out[4])
{
    xsss_paddingResolve(self, obj, state, 0, NULL, false, ctx, out);
}

/** @brief 查询盒模型外边距（margin 声明；1/2/3/4 值简写展开）。
 *
 *  注：属性表（XCssStyleSheet 的枚举与 k_propNames）只有 margin 整体
 *  声明、无 margin-left 等单侧成员，故仅简写一源（与枚举一致）。
 */
static void xsss_margin(XStyleSheetStyle* self, const XObject* obj,
                        uint32_t state, const XCssLengthContext* ctx,
                        int out[4])
{
    const XCssDeclaration* d;
    char buf[256];
    const char* text;
    out[0] = out[1] = out[2] = out[3] = 0; /* 左/上/右/下。 */
    d = xsss_lookup(self, obj, state, XCssProperty_Margin);
    if (!d || !d->m_value) return;
    text = xsss_declText(d, buf, sizeof(buf));
    if (text && *text) xsss_boxExpand(text, ctx, out);
}

/** @brief 绘制 QSS 边框（border-style/width/color/radius 命中时；
 *         solid/dashed/dotted/none 全支持，对标 qcss 的 BorderStyle）。
 *
 *  G3 起为分派壳：border-image 命中时九宫格切片替代普通边框（对标
 *  QRenderRule::drawBorder 的 hasBorderImage 提前返回分支）；否则
 *  普通边框；随后 outline 族描边与 image:/icon 属性绘制接力（对标
 *  drawRule 的 frame → drawImage 序）。各扩展入口无命中时首行短路，
 *  无 border-image/outline/image 声明时行为与旧实现逐字节一致。
 */
static void xsss_drawBorder(XStyleSheetStyle* self, const XObject* obj,
                            const XStyleOption* option, XPainter* painter,
                            const XRect* boxRect, const XCssLengthContext* ctx)
{
    if (!self || !option || !painter) return;
    if (self->m_sheet.m_ruleCount == 0) return;
    if (!xg3_borderImageDraw(self, obj, option, painter, boxRect, ctx))
        xg3_borderDrawImpl(self, obj, option, painter, boxRect, ctx);
    xg3_outlineDraw(self, obj, option, painter, boxRect, ctx);
    xg3_ruleImageDraw(self, obj, option, painter, boxRect, ctx);
}

/** @brief 普通边框绘制（原 xsss_drawBorder 函数体，逐字节保留）。
 *
 *  宽度取值口径：border 简写整串不再整喂解析（严格化后带尾 token
 *  会整串拒绝），改为逐 token 取首个可解析长度分量；宽度/圆角走
 *  带上下文换算（boxRect 为 % 参考矩形、画笔字体为 em/ex 参考）。
 *  颜色口径（任务批一 #6）：hasColor 与色值分离——旧实现以 0 双义
 *  「未指定/全透明」，透明色被误回落文本色；现全透明（alpha==0）
 *  直接跳过绘制（对标透明画笔不产生像素），未指定才走 currentColor
 *  回落；setPen 移到色值落定之后（旧实现回落色算出后未再上笔）。
 */
static void xg3_borderDrawImpl(XStyleSheetStyle* self, const XObject* obj,
                               const XStyleOption* option, XPainter* painter,
                               const XRect* boxRect,
                               const XCssLengthContext* ctx)
{
    const XCssDeclaration* bw;   /* border-width 长写。 */
    const XCssDeclaration* bl;   /* border 简写。 */
    const XCssDeclaration* bc;
    const XCssDeclaration* br;
    const XCssDeclaration* bs;
    uint32_t wBW = 0;
    uint32_t wB = 0;
    uint32_t wBC = 0;
    uint32_t wBS = 0;
    uint64_t kBW;
    uint64_t kB;
    int lw = 0;              /* 简写里的长度分量。 */
    bool lhasW = false;
    bool lnone = false;      /* 简写里的 none（style=None 语义）。 */
    bool lhasC = false;
    uint32_t lc = 0;
    int lstyle = 0;
    bool lhasStyle = false;
    int width = 0;
    bool hasWidth = false;
    bool hasColor = false; /* 「未指定色」与「色为全透明」分离。 */
    uint32_t color = 0;
    int radius = 0;
    int style = 0; /* 0 solid / 1 dashed / 2 dotted / -1 none。 */
    char bbuf[256];
    const char* text;
    XRect r;
    if (!self || !option || !painter) return;
    if (self->m_sheet.m_ruleCount == 0) return;
    /* 子属性级裁决（通用控件路径）：border 简写分别写 width/style/color，
     * 未写的子属性不参与覆盖；与对应长写按级联键比先后。本路径走规则级
     * 单赢家（xsss_widgetDeclW），四个候选恒来自同一赢家规则，故级联键
     * 比较退化为族内层序——同权重统一取「长写优先」（本库不保留规则内
     * 声明序，宽度/颜色旧实现即长写优先，线型一并统一）。
     * 跨规则的声明级叠加只在表头 ::section 路径（xsssHdr_sideBorder 用
     * xsss_stackDeclW 的权重裁决），通用路径保持修复前口径（复审第 2 轮
     * issues#2 的收窄方案）。 */
    bl = xsss_widgetDeclW(self, obj, option->m_state, 0, NULL,
                          XCssProperty_Border, &wB);
    bw = xsss_widgetDeclW(self, obj, option->m_state, 0, NULL,
                          XCssProperty_BorderWidth, &wBW);
    bc = xsss_widgetDeclW(self, obj, option->m_state, 0, NULL,
                          XCssProperty_BorderColor, &wBC);
    bs = xsss_widgetDeclW(self, obj, option->m_state, 0, NULL,
                          XCssProperty_BorderStyle, &wBS);
    kBW = xsss_declKey(wBW, 1);
    kB = xsss_declKey(wB, 0);
    /* 1) 先拆 border 简写的三个子属性。 */
    if (bl && bl->m_value) {
        text = xsss_declText(bl, bbuf, sizeof(bbuf));
        while (text && *text) {
            char tok[64];
            size_t tl = 0;
            XCssLength len;
            uint32_t token = 0;
            while (text[tl] && !XIsSpace((unsigned char)text[tl]) &&
                   tl + 1 < sizeof(tok))
                ++tl;
            XMemcpy(tok, text, tl);
            tok[tl] = '\0';
            text += tl;
            while (*text && XIsSpace((unsigned char)*text)) ++text;
            if (XCssParseColorToken(tok, tl, &token)) {
                lc = token;
                lhasC = true;
            } else if (XStrcasecmp(tok, "none") == 0) {
                lnone = true;
            } else if (XStrcasecmp(tok, "solid") == 0) {
                lstyle = 0;
                lhasStyle = true;
            } else if (XStrcasecmp(tok, "dashed") == 0) {
                lstyle = 1;
                lhasStyle = true;
            } else if (XStrcasecmp(tok, "dotted") == 0) {
                lstyle = 2;
                lhasStyle = true;
            } else if (tl > 0 && XCssParseLengthEx(tok, &len)) {
                lw = xsss_lengthPx(&len, ctx, true);
                lhasW = true;
            }
        }
    }
    /* 2) 宽度：border-width 长写 vs 简写长度分量（只有写了长度才表态）。 */
    if (lhasW && (!bw || kB > kBW)) {
        width = lw;
        hasWidth = true;
    } else if (bw && bw->m_value) {
        /* 简写/单值统一逐 token 取首个长度分量。 */
        text = xsss_declText(bw, bbuf, sizeof(bbuf));
        while (text && *text && !hasWidth) {
            char tok[64];
            size_t tl = 0;
            XCssLength len;
            while (text[tl] && !XIsSpace((unsigned char)text[tl]) &&
                   tl + 1 < sizeof(tok))
                ++tl;
            XMemcpy(tok, text, tl);
            tok[tl] = '\0';
            text += tl;
            while (*text && XIsSpace((unsigned char)*text)) ++text;
            if (XCssParseLengthEx(tok, &len)) {
                width = xsss_lengthPx(&len, ctx, true);
                hasWidth = true;
            }
        }
    }
    /* 3) 颜色：border-color 长写 vs 简写色 token。 */
    if (lhasC && (!bc || kB > xsss_declKey(wBC, 1))) {
        color = lc;
        hasColor = true;
    } else if (bc && bc->m_value) {
        text = xsss_declText(bc, bbuf, sizeof(bbuf));
        if (text && *text && XCssParseColor(text, &color)) hasColor = true;
    }
    /* 4) 线型：border-style 长写 vs 简写线型关键字（none 整条不画）。 */
    if ((lnone || lhasStyle) && (!bs || kB > xsss_declKey(wBS, 1))) {
        if (lnone) return;
        style = lstyle;
    } else if (bs && bs->m_value) {
        text = xsss_declText(bs, bbuf, sizeof(bbuf));
        if (text && *text && XStrcasecmp(text, "none") == 0) return;
        if (text && *text && XStrcasecmp(text, "dashed") == 0) style = 1;
        else if (text && *text && XStrcasecmp(text, "dotted") == 0) style = 2;
    }
    if (!hasWidth || width <= 0) return;
    if (hasColor && (color & 0xFF000000u) == 0)
        return; /* 全透明边框不产生像素（对标透明画笔）。 */
    if (!hasColor) {
        /* CSS 语义：border 无色时回落 currentColor（QSS color 声明
         * → 文本色 → 不透明白）。 */
        const XCssDeclaration* fg = xsss_lookup(self, obj,
                                                option->m_state,
                                                XCssProperty_Color);
        text = fg ? xsss_declText(fg, bbuf, sizeof(bbuf)) : NULL;
        if (text && *text && XCssParseColor(text, &color))
            hasColor = true;
        else if (option->m_textColor) {
            color = option->m_textColor;
            hasColor = true;
        } else {
            color = 0xFF000000u;
        }
    }
    /* 画笔色落定后再上笔（alpha 通道随色值完整传递）。 */
    XPainter_setPen(painter, color);
    r = boxRect ? *boxRect : option->m_rect;
    if (width >= 2) {
        r.x += width / 2;
        r.y += width / 2;
        r.width -= width;
        r.height -= width;
    }
    br = xsss_lookup(self, obj, option->m_state,
                     XCssProperty_BorderRadius);
    if (br && br->m_value) {
        text = xsss_declText(br, bbuf, sizeof(bbuf));
        if (text && *text)
            (void)xsss_declPx(self, obj, option->m_state,
                              XCssProperty_BorderRadius, ctx, true,
                              &radius);
    }
#if XPAINTER_SHAPE_ON
    if (radius > 0) {
        /* 圆角描边内收到边框环中线（D1 根修，2026-10-01）：整数光栅
         * 的闭合折线描边把路径右/下边界坐标 x+w/y+h 落成盒外 1px 的
         * 像素列/行（XFusionStyle.c 圆角框「右/下内缩 1px」与
         * XVirtualKeyboard.c xkb_roundRect「宽高 -5」皆为此既档口径
         * 的调用侧补偿），再经控件裁剪后 1px 圆角边框只剩顶/左、
         * 右/底直段整段缺失（用户实机报告 D1 实锚：堆叠页/导航钮四
         * 边逐像素比对，右/底缺失处为纯白）。描边矩形改按「左/上
         * +W/2、宽/高 -1-2*(W/2)」内收：W=1 时右/下各入 1px，环完整
         * 落在盒内；W>=3 奇数宽的右/下中心线 x1-W/2 与旧径逐像素同
         * 值；偶数宽中心线内移 1px（旧落环外圈列，现无在绘调用方）。
         * 直角/虚线分支仍用上方旧 r（drawLine 含端点，几何本就闭
         * 合）；radius 仍取 QSS 声明值；带画刷的填充口径不经本分支
         * （xsss2_ruleBorder / outline 镜像块不在本任务白名单，维持
         * 旧径，登记 XGui.md）。 */
        XRect sr = boxRect ? *boxRect : option->m_rect;
        sr.x += width / 2;
        sr.y += width / 2;
        sr.width -= 1 + (width / 2) * 2;
        sr.height -= 1 + (width / 2) * 2;
        if (sr.width > 0 && sr.height > 0)
            XPainter_drawRoundedRect(painter, &sr, radius, radius);
        return;
    }
#endif
    if (style == 1 || style == 2) {
        /* 虚线/点线：四边分段绘制（4px 段+4px 空 / 2px 点+4px 空）。 */
        int seg = (style == 1) ? 4 : 2;
        int gap = 4;
        int i;
        int x0 = r.x;
        int y0 = r.y;
        int x1 = r.x + r.width - 1;
        int y1 = r.y + r.height - 1;
        for (i = 0; i <= x1 - x0; i += seg + gap) {
            int e = i + seg - 1;
            if (e > x1 - x0) e = x1 - x0;
            XPainter_drawLine(painter, x0 + i, y0, x0 + e, y0);
            XPainter_drawLine(painter, x0 + i, y1, x0 + e, y1);
        }
        for (i = 0; i <= y1 - y0; i += seg + gap) {
            int e = i + seg - 1;
            if (e > y1 - y0) e = y1 - y0;
            XPainter_drawLine(painter, x0, y0 + i, x0, y0 + e);
            XPainter_drawLine(painter, x1, y0 + i, x1, y0 + e);
        }
        return;
    }
    /* 直角边框：drawLine 四边（线宽 1px/次，width>1 时多层内缩）。 */
    {
        int i;
        for (i = 0; i < width; ++i) {
            XPainter_drawLine(painter, r.x + i, r.y + i,
                              r.x + r.width - 1 - i, r.y + i);
            XPainter_drawLine(painter, r.x + r.width - 1 - i, r.y + i,
                              r.x + r.width - 1 - i,
                              r.y + r.height - 1 - i);
            XPainter_drawLine(painter, r.x + r.width - 1 - i,
                              r.y + r.height - 1 - i, r.x + i,
                              r.y + r.height - 1 - i);
            XPainter_drawLine(painter, r.x + i, r.y + r.height - 1 - i,
                              r.x + i, r.y + i);
        }
    }
}

/** @brief 应用盒模型（绘制前：margin 外扩 / padding 内缩内容区，
 *         对标 QStyleSheetStyle 的 box 计算；长度换算带上下文）。 */
static void xsss_applyBoxModel(XStyleSheetStyle* self, const XObject* obj,
                               XStyleOption* option,
                               const XCssLengthContext* ctx)
{
    int pad[4];
    int mar[4];
    if (!self || !option) return;
    if (self->m_sheet.m_ruleCount == 0) return;
    xsss_padding(self, obj, option->m_state, ctx, pad);
    xsss_margin(self, obj, option->m_state, ctx, mar);
    if (pad[0] || pad[1] || pad[2] || pad[3] ||
        mar[0] || mar[1] || mar[2] || mar[3]) {
        /* content = 原矩形 + margin - padding。 */
        option->m_rect.x += mar[0] - pad[0];
        option->m_rect.y += mar[1] - pad[1];
        option->m_rect.width += mar[0] + mar[2] - pad[0] - pad[2];
        option->m_rect.height += mar[1] + mar[3] - pad[1] - pad[3];
        if (option->m_rect.width < 1) option->m_rect.width = 1;
        if (option->m_rect.height < 1) option->m_rect.height = 1;
    }
}

/** @brief 计算背景/边框盒矩形（原矩形 + margin）。 */
static XRect xsss_boxRect(XStyleSheetStyle* self, const XObject* obj,
                          uint32_t state, const XRect* rect,
                          const XCssLengthContext* ctx)
{
    XRect box = *rect;
    int mar[4];
    xsss_margin(self, obj, state, ctx, mar);
    box.x -= mar[0];
    box.y -= mar[1];
    box.width += mar[0] + mar[2];
    box.height += mar[1] + mar[3];
    if (box.width < 1) box.width = 1;
    if (box.height < 1) box.height = 1;
    return box;
}

static void VXStyleSheetStyle_drawPrimitive(XStyle* self, int pe,
                                            const XStyleOption* option,
                                            XPainter* painter,
                                            const XWidget* widget)
{
    XStyleSheetStyle* ss = (XStyleSheetStyle*)self;
    XStyle* src = xsss_source(ss);
    XStyleOptionAny optAny;
    XStyleOption* opt = &optAny.m_base;
    if (option) {
        XCssLengthContext ctx =
            xsss_lengthContext(painter, &option->m_rect);
        /* 〔2026-11-21 根修：对象切片**通用化**〕原先这里是 `opt = *option;`
         * 再对 FocusRect **单独**补一份整拷（下面的 focOpt 分支）——
         * 只堵了 PE_FrameFocusRect 一个入口，其余派生选项（Header/Tab/
         * TabWidgetFrame/ViewItem/TitleBar…）照样被切片 ⇒ 下游按
         * m_optionType 强转读派生字段即越界读（ASan 实锤 CE_Header 读 928 B
         * 越过 872 B 基类对象）。
         * 现在统一走 `XStyleOption_copyAny`（按类型整份拷贝）：
         * opt 指向联合体基类视图（同址），派生字段完整保留，
         * 后续 xsss_apply* 只改基类字段 ⇒ 一个入口覆盖全部 23 个类型。 */
        XStyleOption_copyAny(&optAny, option);
        xsss_applyTextColor(ss, (const XObject*)widget, opt);
        xsss_applyFont(ss, (const XObject*)widget, opt, painter);
        xsss_applyTextDecoration(ss, (const XObject*)widget, opt, painter);
        /* G4：text-transform（option->m_text 通道纯字符串变换，见
         * xsss_applyTextTransform 注释的消费面与不接入面登记）。 */
        xsss_applyTextTransform(ss, (const XObject*)widget, opt);
        xsss_applyBoxModel(ss, (const XObject*)widget, opt, &ctx);
        if (src && src != self)
            XStyle_drawPrimitive_base(src, pe, opt, painter, widget);
        {
            XRect box = xsss_boxRect(ss, (const XObject*)widget,
                                     option->m_state, &option->m_rect,
                                     &ctx);
            xsss_applyBackground(ss, (const XObject*)widget, option,
                                 painter, &box);
            xsss_drawBorder(ss, (const XObject*)widget, option, painter,
                            &box, &ctx);
        }
        return;
    }
    if (src && src != self)
        XStyle_drawPrimitive_base(src, pe, option, painter, widget);
}

/* HDR 新增区（定义在文件尾 G2 区之后）：表头段 ::section 伪元素绘制。
 * 前置声明以便 drawControl 早于定义处调用。 */
static bool xsssHdr_drawSectionHeader(XStyleSheetStyle* self,
                                      int ce,
                                      const XStyleOption* option,
                                      XPainter* painter,
                                      const XWidget* widget);
static bool xsssHdr_hasSectionRule(XStyleSheetStyle* self,
                                   const XStyleOption* option,
                                   const XWidget* widget,
                                   const char* pseudoElement,
                                   uint32_t extraPseudos);
static uint32_t xsssHdr_optionPositionPseudos(const XStyleOption* option);

/** @brief drawControl 通用块：控件级盒（文本/字体/装饰/盒模型 + 背景/
 *         边框）并转发底层样式。
 *
 *  自 VXStyleSheetStyle_drawControl 原位抽出，供两处复用：
 *  - 普通控件绘制路径（抽前行为逐字节不变）；
 *  - CE_Header 补分派后「::section 规则没写背景/边框」时 Section 趟的
 *    底层回退（与 XTableWidget 列头 Section 趟 false 回退同口径）。
 *
 *  option==NULL 时直达底层转发（与原实现一致）；对象切片根修
 *  （XStyleOption_copyAny）与判空口径原样保留。 */
static void xsss_drawControlGeneric(XStyleSheetStyle* self, int ce,
                                    const XStyleOption* option,
                                    XPainter* painter,
                                    const XWidget* widget)
{
    XStyle* src = xsss_source(self);
    XStyleOptionAny optAny;
    XStyleOption* opt = &optAny.m_base;
    if (!option) {
        if (src && src != (XStyle*)self)
            XStyle_drawControl_base(src, ce, option, painter, widget);
        return;
    }
    {
        XCssLengthContext ctx =
            xsss_lengthContext(painter, &option->m_rect);
        /* 〔2026-11-21 根修：对象切片〕原为 `opt = *option;`（基类 872 B
         * 接派生选项 ⇒ 派生字段丢失、m_optionType 仍写派生类型 ⇒ 下游强转
         * 越界读，ASan 实锤 xcs_drawHeader 读 928 B 越过 872 B 栈对象）。
         * 改按类型整份拷贝；opt 指向联合体基类视图（同址，派生字段完整）。 */
        XStyleOption_copyAny(&optAny, option);
        xsss_applyTextColor(self, (const XObject*)widget, opt);
        xsss_applyFont(self, (const XObject*)widget, opt, painter);
        xsss_applyTextDecoration(self, (const XObject*)widget, opt, painter);
        /* G4：text-transform（option->m_text 通道纯字符串变换，见
         * xsss_applyTextTransform 注释的消费面与不接入面登记）。 */
        xsss_applyTextTransform(self, (const XObject*)widget, opt);
        xsss_applyBoxModel(self, (const XObject*)widget, opt, &ctx);
        if (src && src != (XStyle*)self)
            XStyle_drawControl_base(src, ce, opt, painter, widget);
        {
            XRect box = xsss_boxRect(self, (const XObject*)widget,
                                     option->m_state, &option->m_rect,
                                     &ctx);
            xsss_applyBackground(self, (const XObject*)widget, option,
                                 painter, &box);
            xsss_drawBorder(self, (const XObject*)widget, option, painter,
                            &box, &ctx);
        }
    }
}

static void VXStyleSheetStyle_drawControl(XStyle* self, int ce,
                                          const XStyleOption* option,
                                          XPainter* painter,
                                          const XWidget* widget)
{
    XStyleSheetStyle* ss = (XStyleSheetStyle*)self;
    /* 表头段：QSS `...::section` 规则优先（对标 Qt
     * QStyleSheetStyle::drawControl 的 CE_HeaderSection 分支，
     * qstylesheetstyle.cpp:4103-4120）。命中即由该分支自绘背景/四边
     * 边框，并由随后的 CE_HeaderLabel 趟绘制标签（含 font-weight 与
     * padding），**不再**走控件级盒路径，也不落底层
     * xcs_drawHeaderSection 的 Button 底+双线；无 :section 规则时返回
     * false，行为与修复前逐字节一致。
     *
     * 分两趟（对齐 Qt 两处共用同一 subRule）：CE_HeaderSection 那一趟
     * 只画段 chrome（背景+四边边框），不画标签；随后的 CE_HeaderLabel
     * 调用单独画标签（不重画 chrome），两趟共用同一 labelRect 公式。 */
    if (ce == XStyleCE_HeaderSection || ce == XStyleCE_HeaderLabel) {
        if (xsssHdr_drawSectionHeader(ss, ce, option, painter, widget))
            return;
    }
    /* CE_Header 补分派（独立表头/角按钮的 `::section` 命中通道）：
     * Qt 的 QCommonStyle::drawControl(CE_Header) 内部经 proxy() 分派为
     * CE_HeaderSection → CE_HeaderLabel 两趟（qcommonstyle.cpp:2192-2208
     * 实读），QSS 代理由此才看得到 `::section`。本库 XHeaderView
     * （独立表头）与 XTableCornerButton（角按钮）只发单趟 CE_Header
     * （XHeaderView.c VXHeaderView_paintSection / XTableView.c
     * VXTableCornerButton_paintEvent 实读）⇒ 在此按 Qt 代理语义补两趟：
     *  - 命中 `::section` 规则（含受限别名 `QHeaderView::section` /
     *    `QTableCornerButton::section`，以及后代链
     *    `QTableWidget QHeaderView::section`
     *    / `QTableView QHeaderView::section`
     *    / `QTableWidget > QHeaderView::section`，见
     *    xsss_headerSectionAlias / xsss_headerAncestorAlias /
     *    xsss_headerVirtualHost）时
     *     Section/Label 趟都由 HDR 分支自绘并返回；
     *  - Section 规则没写背景/边框（如仅 color/font）时 Section 趟回
     *    控件级盒+底层（与 XTableWidget 两趟的 false 回退同口径），
     *    Label 趟仍由 HDR 画（颜色/字体声明由它消费）；
     *  - 无 `::section` 规则时**原单趟转发**（像素基线与修复前逐像素
     *    一致：不进入本分支，直接走通用块）。 */
    if (ce == XStyleCE_Header && option && widget) {
        if (xsssHdr_hasSectionRule(ss, option, widget, "section",
                                   xsssHdr_optionPositionPseudos(option))) {
            if (!xsssHdr_drawSectionHeader(ss, XStyleCE_HeaderSection,
                                           option, painter, widget)) {
                XStyleOptionAny secAny;
                XStyleOption* sec = &secAny.m_base;
                XStyleOption_copyAny(&secAny, option);
                sec->m_type = XStyleCE_HeaderSection;
                xsss_drawControlGeneric(ss, XStyleCE_HeaderSection, sec,
                                        painter, widget);
            }
            (void)xsssHdr_drawSectionHeader(ss, XStyleCE_HeaderLabel,
                                            option, painter, widget);
            return;
        }
    }
    xsss_drawControlGeneric(ss, ce, option, painter, widget);
}

/* G2 新增区（文件尾锚点之间）子控件分派入口的前置声明（定义在尾部）。 */
static void xsss2_dispatchSubControls(XStyleSheetStyle* self, int cc,
                                      const XStyleOption* option,
                                      XPainter* painter,
                                      const XWidget* widget);

static void VXStyleSheetStyle_drawComplexControl(XStyle* self, int cc,
                                                 const XStyleOption* option,
                                                 XPainter* painter,
                                                 const XWidget* widget)
{
    XStyleSheetStyle* ss = (XStyleSheetStyle*)self;
    XStyle* src = xsss_source(ss);
    /* 禁止基类切片拷贝：XStyleOption opt = *option 只复制基类字段，
     * Complex 族扩展（subControls/activeSubControls 及派生选项）全部
     * 丢失，下游按原尺寸读取=栈垃圾——CC_TitleBar 的 subControls 读到
     * 堆指针值致标题栏按钮/标签全部不绘（昆仑通态真机 2026-09-28 探
     * 针实证 sc=0xbe8565a0）。老复杂控件（滚动条/滑块）恰好只用基类
     * 字段（m_scroll 系与 m_horizontal 等均在基类）故潜伏。字体是画笔级状态
     * 仍照常生效；textColor/box 基字段改写对复杂控件跳过（QSS 对复
     * 杂控件子件的着色本就应画在子基元上）。 */
    if (option)
        xsss_applyFont(ss, (const XObject*)widget, option, painter);
    if (src && src != self)
        XStyle_drawComplexControl_base(src, cc, option, painter, widget);
    if (option) {
        XCssLengthContext ctx =
            xsss_lengthContext(painter, &option->m_rect);
        XRect box = xsss_boxRect(ss, (const XObject*)widget,
                                 option->m_state, &option->m_rect, &ctx);
        xsss_applyBackground(ss, (const XObject*)widget, option, painter,
                             &box);
        xsss_drawBorder(ss, (const XObject*)widget, option, painter, &box,
                        &ctx);
        /* 子控件分派（对标 QStyleSheetStyle::drawComplexControl 的
         * renderRule(w, opt, pseudoElement) 逐子控件查询）：命中子控件
         * 规则的子件按 QRenderRule 语义（背景/边框/圆角）覆盖绘制，
         * 未命中与无规则零附加绘制（函数内首行短路，行为逐字节不变）。
         * 置于控件级盒覆盖之后——子件 chrome 位于控件背景之上（Qt
         * 同序：控件盒 → 子控件）。 */
        xsss2_dispatchSubControls(ss, cc, option, painter, widget);
    }
}

/* ==================== 尺寸计算（对标 QStyleSheetStyle::sizeFromContents：
 *   底层样式尺寸 + width/height 覆盖 + min/max 夹取 + margin/padding
 *   外扩） ==================== */

static XSize VXStyleSheetStyle_sizeFromContents(XStyle* self, int ct,
                                                const XStyleOption* option,
                                                XSize contentSize)
{
    XStyleSheetStyle* ss = (XStyleSheetStyle*)self;
    XStyle* src = xsss_source(ss);
    XSize size;
    int v = 0;
    int pad[4];
    int mar[4];
    XCssLengthContext ctx;
    const XObject* obj = option ? (const XObject*)option->m_styleObject
                                : NULL;
    uint32_t state = option ? option->m_state : 0;
    if (src && src != self)
        size = XStyle_sizeFromContents_base(src, ct, option, contentSize);
    else
        size = contentSize;
    if (!ss || ss->m_sheet.m_ruleCount == 0) return size;
    /* 尺寸路径无画笔/矩形上下文：% 与 em/ex 参考不可得按 0（不改写
     * 尺寸，见 XCssLengthContext 口径注释）；px/pt 正常换算。 */
    ctx.refWidth = 0;
    ctx.refHeight = 0;
    ctx.fontPixelSize = 0;
    /* width/height 覆盖（v>0 才写，0 值不塌缩尺寸）。 */
    if (xsss_declPx(ss, obj, state, XCssProperty_Width, &ctx, true, &v) &&
        v > 0)
        size.width = v;
    if (xsss_declPx(ss, obj, state, XCssProperty_Height, &ctx, false,
                    &v) &&
        v > 0)
        size.height = v;
    /* min/max 夹取（v>0 才夹）。 */
    if (xsss_declPx(ss, obj, state, XCssProperty_MinWidth, &ctx, true,
                    &v) &&
        v > 0 && size.width < v)
        size.width = v;
    if (xsss_declPx(ss, obj, state, XCssProperty_MinHeight, &ctx, false,
                    &v) &&
        v > 0 && size.height < v)
        size.height = v;
    if (xsss_declPx(ss, obj, state, XCssProperty_MaxWidth, &ctx, true,
                    &v) &&
        v > 0 && size.width > v)
        size.width = v;
    if (xsss_declPx(ss, obj, state, XCssProperty_MaxHeight, &ctx, false,
                    &v) &&
        v > 0 && size.height > v)
        size.height = v;
    /* margin + padding 外扩。 */
    xsss_padding(ss, obj, state, &ctx, pad);
    xsss_margin(ss, obj, state, &ctx, mar);
    size.width += mar[0] + mar[2] + pad[0] + pad[2];
    size.height += mar[1] + mar[3] + pad[1] + pad[3];
    return size;
}

/* ==================== 子元素矩形（对标 QStyleSheetStyle::subElementRect
 *   的按钮三件套，qstylesheetstyle.cpp:6143-6170 的 6153-6168 分支） ==================== */

/** @brief 子元素矩形：QSS 盒模型存在时按 rule.borderRect/contentsRect
 *         收窄按钮的 bevel/contents/focus 三件套。
 *
 *  Qt 6.8.3 原文（qstylesheetstyle.cpp:6143-6170，按钮分支 6153-6168；
 *  本机源码树 /home/xinyue/Qt-src/6.8.3 .../widgets/styles/
 *  qstylesheetstyle.cpp）：
 *  命中 QStyleOptionButton（X 侧以 m_optionType==Button 判，对标
 *  `qstyleoption_cast<const QStyleOptionButton*>`）且
 *  `rule.hasBox() || !rule.hasNativeBorder()` 时，SE_PushButtonBevel
 *  返回 `rule.borderRect(opt->rect)`
 *  （= 原矩形 − margin），SE_PushButtonContents/SE_PushButtonFocusRect
 *  返回 `rule.contentsRect(opt->rect)`
 *  （= 原矩形 − margin − 边框 − padding），方向经 visualRect 翻转；
 *  否则回落 `baseStyle()->subElementRect(...)`。
 *  本机 Qt 6.8.3 + offscreen 实测（按钮 100x40，
 *  `margin:6px; padding:3px; border:2px solid`）：bevel=(6,6,88,28)、
 *  contents/focus=(11,11,78,18)；纯 `margin:6px` 时 bevel=(6,6,88,28)，
 *  纯 `padding:3px` 时 bevel=原矩形。
 *
 *  X 侧接入面：XPushButton::hitButton 已按 Qt 口径消费
 *  SE_PushButtonBevel（XPushButton.c:345 注释点名「QSS margin 收窄未
 *  生效」），此前本类未重载 SubElementRect ⇒ margin 对命中区无效。
 *  本函数补上该缺口；非按钮三件套/无盒模型时逐字节回落原路径（默认
 *  样式与旧行为不变）。
 *
 *  如实登记的偏差：
 *  ① Qt 的 borderRect 只在 hasBox() 为真时扣 margin；X 无 ruleset 对象，
 *     hasBox 按「margin/padding 任一非 0」判定（0 值与未声明几何等价，
 *     落回源样式）；
 *  ② Qt 的 contentsRect 还扣 `nativeFrameWidth`（未声明 QSS 边框时的
 *     原生边框宽），X 的 QSS 代理无 native 边框宽概念，只扣 QSS 声明
 *     边框宽（xg3_borderWidthPx 的 BorderWidth→Border 单宽口径，与绘制
 *     同源）；
 *  ③ 仅支持统一边框宽：逐边 `border-left-width` 等只影响绘制、不进本
 *     几何（绘制侧逐边解析，见 xg3_borderDrawImpl）；
 *  ④ Qt 的 HasMenu+::menu-indicator 分支不接（X 无该伪元素分派面，
 *     见 XStyleSheetStyle_styleRuleForPseudoElement 的登记）；
 *  ⑤ **绘制侧的 margin 方向与 Qt 相反，属本类既有偏离、不在本函数
 *     修正范围**：Qt 的 borderRect/background 盒 = 原矩形 − margin
 *     （qstylesheetstyle.cpp:1098-1104），而本文件的 xsss_boxRect
 *     （XStyleSheetStyle.c:2930-2944）把背景/边框盒算成原矩形 + margin
 *     （外扩）。本函数按任务口径与 Qt 原文取「− margin」（即收窄，与
 *     XPushButton.c:345 注释的「按 QSS margin 收窄命中区」一致）；
 *     margin 非 0 时绘制盒与命中盒方向不一致，待绘制侧另行对齐。 */
static XRect VXStyleSheetStyle_subElementRect(XStyle* self, int sr,
                                              const XStyleOption* option,
                                              const XWidget* widget)
{
    XStyleSheetStyle* ss = (XStyleSheetStyle*)self;
    XStyle* src = xsss_source(ss);
    const XObject* obj;
    XCssLengthContext ctx;
    XRect r;
    int mar[4];
    int pad[4];
    int bw;
    bool hasBox;

    if (sr != XStyleSE_PushButtonContents &&
        sr != XStyleSE_PushButtonBevel &&
        sr != XStyleSE_PushButtonFocusRect)
        goto xsss_subFallback;
    if (!option)
        goto xsss_subFallback;
    /* 对标 Qt `qstyleoption_cast<const QStyleOptionButton *>(opt)` 失败即
     * 回落：X 的选项类型标签是 m_optionType（XStyleOptionButton_init
     * 置 Button；裸 XStyleOption_init 为 Default）。 */
    if (option->m_optionType != XStyleOptionType_Button)
        goto xsss_subFallback;
    /* 规则匹配对象：Qt renderRule(w, opt) 以控件为准；X 的命中点
     * （XPushButton::hitButton）只传 widget，option 的 m_styleObject
     * 可能为空，故 widget 优先、option 兜底。 */
    obj = widget ? (const XObject*)widget : option->m_styleObject;
    /* 无画笔上下文（与 sizeFromContents 同口径）：px/pt 正常换算，
     * %/em 的参考取控件矩形宽高 / 0（无字体上下文）。 */
    ctx.refWidth = option->m_rect.width;
    ctx.refHeight = option->m_rect.height;
    ctx.fontPixelSize = 0;
    xsss_margin(ss, obj, option->m_state, &ctx, mar);
    xsss_padding(ss, obj, option->m_state, &ctx, pad);
    bw = xg3_borderWidthPx(ss, obj, option->m_state, &ctx);
    hasBox = mar[0] != 0 || mar[1] != 0 || mar[2] != 0 || mar[3] != 0 ||
             pad[0] != 0 || pad[1] != 0 || pad[2] != 0 || pad[3] != 0;
    if (!hasBox && bw <= 0 &&
        !xsss_lookup(ss, obj, option->m_state, XCssProperty_BorderStyle))
        goto xsss_subFallback; /* 只有原生边框：回落源样式
                                  （Qt 的 hasNativeBorder() 分支）。 */
    r = option->m_rect;
    if (sr == XStyleSE_PushButtonBevel) {
        /* rule.borderRect：原矩形 − margin（不扣边框/padding）。 */
        r = XRect_adjusted(&r, mar[0], mar[1], -mar[2], -mar[3]);
    } else {
        /* rule.contentsRect：再扣边框与 padding。 */
        r = XRect_adjusted(&r, mar[0] + bw + pad[0],
                           mar[1] + bw + pad[1],
                           -(mar[2] + bw + pad[2]),
                           -(mar[3] + bw + pad[3]));
    }
    r = XStyle_visualRect(option->m_direction, &option->m_rect, &r);
    return r;

xsss_subFallback:
    /* 与 Qt `return baseStyle()->subElementRect(cc, opt, w)` 同构；
     * 本类既有 sizeFromContents 也以源样式为「baseStyle」。 */
    if (src && src != self)
        return XStyle_subElementRect_base(src, sr, option, widget);
    return XClass_Parent(XWindowsStyle, EXStyle_SubElementRect,
                         XRect(*)(XStyle*, int, const XStyleOption*,
                                  const XWidget*))(
            self, sr, option, widget);
}

/* ==================== 生命周期 ==================== */

static void VXStyleSheetStyle_deinit(XStyleSheetStyle* self);

/** @brief 像素度量（对标 Qt QStyleSheetStyle::pixelMetric：未由样式表
 *         规则接管的度量一律回落源样式 baseStyle()->pixelMetric）。
 *
 *  @details 本库 QSS 代理此前**不**接管 PixelMetric，全部落回
 *  XWindowsStyle/XCommonStyle 的度量表；而代理的绘制却委派给源样式
 *  （XFusionStyle）。两侧度量不同源 ⇒ 同一控件的「预留几何」与
 *  「实绘几何」分叉：微调框步进列即因此错位（代理侧
 *  PM_SpinBoxFrameWidth=2、实绘侧 Fusion=3）。
 *
 *  仅接管 PM_SpinBoxFrameWidth 一项（其余度量回落父类，避免牵动
 *  全局观感）：Qt 的 QStyleSheetStyle::pixelMetric 尾部同样是
 *  `return baseStyle()->pixelMetric(m, opt, w);`
 *  （qstylesheetstyle.cpp:4989），即「未接管则回落源样式」。
 */
static int VXStyleSheetStyle_pixelMetric(XStyle* self, int pm,
                                         const XStyleOption* option)
{
    XStyleSheetStyle* ss = (XStyleSheetStyle*)self;
    XStyle* src = xsss_source(ss);
    if (pm == XStylePM_SpinBoxFrameWidth && src && src != self) {
        return XStyle_pixelMetric_base(src, pm, option);
    }
    return XClass_Parent(XWindowsStyle, EXStyle_PixelMetric,
                         int(*)(XStyle*, int, const XStyleOption*))(
            (XStyle*)self, pm, option);
}

XVtable* XStyleSheetStyle_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XStyleSheetStyle)
    XVTABLE_INHERIT_XCLASS(XWindowsStyle);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXStyleSheetStyle_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_PixelMetric,
                             VXStyleSheetStyle_pixelMetric);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawPrimitive,
                             VXStyleSheetStyle_drawPrimitive);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawControl,
                             VXStyleSheetStyle_drawControl);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawComplexControl,
                             VXStyleSheetStyle_drawComplexControl);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_SizeFromContents,
                             VXStyleSheetStyle_sizeFromContents);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_SubElementRect,
                             VXStyleSheetStyle_subElementRect);
    return XVTABLE_DEFAULT;
}

void XStyleSheetStyle_init(XStyleSheetStyle* self)
{
    static uint32_t g_xsssInstanceGen = 0; /* 全局实例代次序（每次 init
                                            * 单调推进，永不复用）。 */
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XWindowsStyle_init(&self->m_base);
    XClassSetVtable(self, XStyleSheetStyle);
    /* 样式键：样式表风格是独立样式（Qt 侧 QStyleSheetStyle 亦非工厂
       产物，name() 为空），不复用基类 XWindowsStyle 的 "windows" 键；
       置 NULL → XStyle_name 回落虚表类名 "XStyleSheetStyle"。 */
    XStyle_setName((XStyle*)&self->m_base, NULL);
    XCssStyleSheet_init(&self->m_sheet);
    self->m_source = NULL;
    /* 全局唯一起始代次：换样式实例（全新 installStyleSheet 建新对象）
     * 后，旧控件块即使落在新实例地址复用上也会因 m_gen 失配重填——
     * m_style 指针比对之外的第二道防线（旧实例代次不复现）。 */
    self->m_gen = ++g_xsssInstanceGen;
}

XStyleSheetStyle* XStyleSheetStyle_create_ex(XMemoryType memory)
{
    XStyleSheetStyle* self = (XStyleSheetStyle*)XMemory_malloc(
        sizeof(*self), memory);
    if (!self) return NULL;
    XStyleSheetStyle_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

static void VXStyleSheetStyle_deinit(XStyleSheetStyle* self)
{
    if (!self) return;
    xsss_sourceCacheClear(self); /* 控件源解析缓存（含其拥有的字符串）。 */
    XCssStyleSheet_clear(&self->m_sheet);
    if (self->m_sourceOwned && self->m_source) {
        XClassDelete(self->m_source);
        self->m_source = NULL;
        self->m_sourceOwned = false;
    }
    XClass_Deinit_Parent(XWindowsStyle, (XWindowsStyle*)self);
}

void XStyleSheetStyle_invalidateRenderCache(XStyleSheetStyle* self)
{
    if (!self) return;
    xsss_widgetCacheGenBump(self); /* 代次推进，全部控件块惰性失效。 */
}

bool XStyleSheetStyle_setStyleSheet(XStyleSheetStyle* self, const char* css)
{
    bool ok;
    if (!self) return false;
    ok = XCssStyleSheet_parse(&self->m_sheet, css);
    /* 应用级规则表变化 → 控件身份规则表失效（控件级源解析缓存与本表
     * 互不牵连，不随本次失效）。 */
    XStyleSheetStyle_invalidateRenderCache(self);
    return ok;
}

void XStyleSheetStyle_setSourceStyle(XStyleSheetStyle* self, XStyle* source)
{
    if (!self) return;
    self->m_source = source;
    self->m_sourceOwned = false;
    /* 对标 QStyleSheetStyle：被包装样式即代理样式（QStyle::proxy）。 */
    ((XStyle*)self)->m_proxy = source;
}
void XStyleSheetStyle_setSourceStyle_move(XStyleSheetStyle* self, XStyle* source)
{
    if (!self) return;
    if (self->m_sourceOwned && self->m_source && self->m_source != source)
        XClassDelete(self->m_source);
    self->m_source = source;
    self->m_sourceOwned = (source != NULL);
    /* 对标 QStyleSheetStyle：被包装样式即代理样式（QStyle::proxy）。 */
    ((XStyle*)self)->m_proxy = source;
}

int XStyleSheetStyle_ruleCount(const XStyleSheetStyle* self)
{
    return self ? self->m_sheet.m_ruleCount : 0;
}

const XCssStyleRule* XStyleSheetStyle_styleRuleForPseudoElement(
    XStyleSheetStyle* self, const XWidget* widget, uint32_t state,
    const char* pseudoElement)
{
    if (!self || !widget) return NULL;
    /* 查询与属性查询共用同一份控件身份规则表：伪元素约束在过滤期裁
     * 决（键不含伪元素），级联口径一致。 */
    return xsss_widgetRule(self, (const XObject*)widget, state, 0,
                           (pseudoElement && *pseudoElement) ? pseudoElement
                                                             : NULL);
}

bool XStyleSheetStyle_hasStyleRuleForPseudoElement(
    XStyleSheetStyle* self, const XWidget* widget, uint32_t state,
    const char* pseudoElement)
{
    return XStyleSheetStyle_styleRuleForPseudoElement(self, widget, state,
                                                      pseudoElement) != NULL;
}

/* ==================== ===== G2 新增区 开始（lane-subcontrol 线专属，
   其他线勿碰；复杂控件子控件分派辅助函数集中于此） ==================== */

/* ---- 子控件 → Qt QSS 伪元素名映射与覆盖裁定（如实登记） ----
 *
 * 对标 Qt 6.8.3 QStyleSheetStyle::drawComplexControl 的
 * renderRule(w, opt, pseudoElement) 逐子控件查询。子控件名取 Qt QSS
 * 命名（qstylesheetstyle.cpp knownPseudoElements / Qt 文档
 * 「Style Sheet Syntax」子控件节；本会话经 code.qt.io 抓取 6.8.3
 * qstylesheetstyle.cpp 佐证的映射：ComboBox 的 drop-down 映射
 * SC_ComboBoxArrow、Slider 族 Groove/Handle/Tickmark、ScrollBar 族
 * Slider/AddPage/SubPage/AddLine/SubLine、SpinBox 族 Up/DownButton、
 * GroupBox 族 Title/Indicator）：
 *   SC_SpinBoxUp/Down        → "up-button" / "down-button"
 *   SC_ComboBoxArrow         → "drop-down"
 *   SC_ScrollBarSubLine/AddLine → "sub-line" / "add-line"
 *   SC_ScrollBarSubPage/AddPage → "sub-page" / "add-page"
 *   SC_ScrollBarSlider       → "handle"
 *   SC_SliderGroove/Handle   → "groove" / "handle"
 *   SC_SliderTickmarks       → "tickmark"
 *   SC_GroupBoxCheckBox/Label → "indicator" / "title"
 *
 * 不覆盖的 CC/SC（避免虚构，逐项登记）：
 * - CC_TitleBar：Qt 存在 PseudoElement_TitleBar* 但其名表字符串未能在
 *   本会话核实（网络抓取在 drawComplexControl 前截断），不凭记忆造名；
 * - CC_Dial：knownPseudoElements 无 Dial 伪元素（同上佐证）；
 * - CC_MdiControls：Mdi* 名表未核实，且底层分派器对该 CC 无实现
 *   （XCommonStyle.c VXCommonStyle_drawComplexControl default 分支）；
 * - CC_ToolButton：底层 xcs_drawToolButton 无独立菜单钮几何（箭头
 *   居中绘制，XCommonStyle.c:2010-2041），::menu-button 的 chrome
 *   无对应落位，画了即错位；
 * - SC_SpinBoxFrame/EditField、SC_ComboBoxFrame/EditField/
 *   ListBoxPopup、SC_GroupBoxFrame/Contents、SC_ScrollBarFirst/Last：
 *   Qt 不按伪元素绘制（frame/edit-field 属控件级盒，走本文件既有的
 *   控件级盒覆盖路径）；
 * - CC_Slider 的 sub-page/add-page：Qt 6.8 有 SliderSubPage/AddPage
 *   伪元素，但本库 SC 位集无对应位（XStyleOption.h:249-251 仅
 *   Groove/Handle/Tickmarks），无位可分派。
 *
 * 几何口径（如实登记为近似）：本库底层样式（XCommonStyle 各
 * xcs_draw*）按内联固定值绘制子控件，与 VXCommonStyle_subControlRect
 * 的公式不一致（如 xcs_drawSpinBox 按钮列恒 16px、xcs_drawScrollBar
 * 的 groove 从按钮区后起槽）；故子控件矩形逐 CC 镜像底层绘制的几何
 * 表达式（注释逐处标注出处行），仅 CC_TitleBar 例外（排版三方同源，
 * 可用 XStyle_subControlRect_base）——因无名表未启用，此例外暂无消费方。
 * m_subControls 位域不读：本库绝大多数复杂控件调用点传基类
 * XStyleOption（XScrollBar.c:164、XSlider.c:340、XSpinBox.c:510、
 * XComboBox.c:152、XGroupBox.c:166 均为 XStyleOption_init），该字段
 * 越界读取=栈垃圾（本函数区上方注释记载的真机事故同源）；子件存在
 * 性改按各 CC 底层绘制的实际条件（基类字段）判定。
 */

/** @brief 子控件候选（子控件位 + 对应 Qt QSS 伪元素/子控件名）。 */
typedef struct XSSSSubControlSpec
{
    int m_sc;           /**< 子控件位（XStyleSubControl 位标志）。 */
    const char* m_name; /**< 伪元素/子控件名（UTF-8，Qt QSS 命名）。 */
} XSSSSubControlSpec;

/** @brief 单控件子控件候选容量上限（各表最大 5 项，取整 8 防御）。 */
#define XSSS2_MAX_SUBS 8

/* 各 CC 候选表（覆盖裁定见区首注释；顺序即绘制覆盖序，后项叠前项）。 */
static const XSSSSubControlSpec xsss2_spinBoxSubs[] = {
    { XStyleSC_SpinBoxUp, "up-button" },
    { XStyleSC_SpinBoxDown, "down-button" },
};
static const XSSSSubControlSpec xsss2_comboBoxSubs[] = {
    { XStyleSC_ComboBoxArrow, "drop-down" },
};
static const XSSSSubControlSpec xsss2_scrollBarSubs[] = {
    { XStyleSC_ScrollBarSubLine, "sub-line" },
    { XStyleSC_ScrollBarAddLine, "add-line" },
    { XStyleSC_ScrollBarSubPage, "sub-page" },
    { XStyleSC_ScrollBarAddPage, "add-page" },
    { XStyleSC_ScrollBarSlider, "handle" },
};
static const XSSSSubControlSpec xsss2_sliderSubs[] = {
    { XStyleSC_SliderGroove, "groove" },
    { XStyleSC_SliderHandle, "handle" },
    { XStyleSC_SliderTickmarks, "tickmark" },
};
static const XSSSSubControlSpec xsss2_groupBoxSubs[] = {
    { XStyleSC_GroupBoxCheckBox, "indicator" },
    { XStyleSC_GroupBoxLabel, "title" },
};

/** @brief 取 CC 的子控件候选表（无映射的 CC 返回 NULL，调用侧跳过）。 */
static const XSSSSubControlSpec* xsss2_subControlSpecs(int cc, int* count)
{
    *count = 0;
    switch (cc) {
    case XStyleCC_SpinBox:
        *count = (int)(sizeof(xsss2_spinBoxSubs) /
                       sizeof(xsss2_spinBoxSubs[0]));
        return xsss2_spinBoxSubs;
    case XStyleCC_ComboBox:
        *count = (int)(sizeof(xsss2_comboBoxSubs) /
                       sizeof(xsss2_comboBoxSubs[0]));
        return xsss2_comboBoxSubs;
    case XStyleCC_ScrollBar:
        *count = (int)(sizeof(xsss2_scrollBarSubs) /
                       sizeof(xsss2_scrollBarSubs[0]));
        return xsss2_scrollBarSubs;
    case XStyleCC_Slider:
        *count = (int)(sizeof(xsss2_sliderSubs) /
                       sizeof(xsss2_sliderSubs[0]));
        return xsss2_sliderSubs;
    case XStyleCC_GroupBox:
        *count = (int)(sizeof(xsss2_groupBoxSubs) /
                       sizeof(xsss2_groupBoxSubs[0]));
        return xsss2_groupBoxSubs;
    default:
        /* CC_TitleBar/CC_Dial/CC_MdiControls/CC_ToolButton：见区首裁定。 */
        return NULL;
    }
}

/** @brief 子件存在性判定（对齐底层绘制的实际条件，基类字段）。
 *
 *  各分支条件与 XCommonStyle 的 xcs_draw* 一致（出处逐行标注）；
 *  未列出的 sc 恒存在（底层无条件绘制）。 */
static bool xsss2_subControlPresent(int cc, const XStyleOption* option,
                                    int sc)
{
    switch (cc) {
    case XStyleCC_SpinBox:
        /* NoButtons（m_spinSymbols==2）不画按钮
         * （XCommonStyle.c:1245 xcs_drawSpinBox）。 */
        if (sc == XStyleSC_SpinBoxUp || sc == XStyleSC_SpinBoxDown)
            return option->m_spinSymbols != 2;
        return true;
    case XStyleCC_ComboBox:
        /* 箭头区只在宽度容纳时画（XCommonStyle.c:2432
         * r.width > arrowW+4，arrowW=16）。 */
        if (sc == XStyleSC_ComboBoxArrow)
            return option->m_rect.width > 16 + 4;
        return true;
    case XStyleCC_ScrollBar:
        /* 两端步进按钮按选项开关（XCommonStyle.c:1934
         * m_scrollSubLine/m_scrollAddLine）。 */
        if (sc == XStyleSC_ScrollBarSubLine) return option->m_scrollSubLine;
        if (sc == XStyleSC_ScrollBarAddLine) return option->m_scrollAddLine;
        return true;
    case XStyleCC_Slider:
        /* 刻度按刻度位置开关（XCommonStyle.c:1676
         * m_sliderTickPosition != 0）。 */
        if (sc == XStyleSC_SliderTickmarks)
            return option->m_sliderTickPosition != 0;
        return true;
    case XStyleCC_GroupBox:
        /* 勾选框按 m_checkable、标题按 m_text（XCommonStyle.c:1509/
         * 1516 xcs_drawGroupBox）。 */
        if (sc == XStyleSC_GroupBoxCheckBox) return option->m_checkable;
        if (sc == XStyleSC_GroupBoxLabel)
            return option->m_text && option->m_text[0] != '\0';
        return true;
    default:
        return true;
    }
}

/** @brief 子控件矩形（逐 CC 镜像底层绘制的几何表达式；近似口径见区首）。
 *
 *  @return false = 底层该 CC 早退不绘（如矩形过小）或子件无几何。 */
static bool xsss2_subControlRect(XStyle* srcStyle, int cc,
                                 const XStyleOption* option, int sc,
                                 XRect* out)
{
    const XRect* r = &option->m_rect;
    switch (cc) {
    case XStyleCC_SpinBox: {
        /* 与底层绘制同源：改走源样式的 subControlRect（其内部经
         * xcs_spinBoxColumn 单点推导），不再镜像写死的 16px。
         * 此前本处硬编码 16px/右缘齐平，与样式公式（含 fw 扣减、
         * 按高度推导列宽）分叉——QSS ::up-button 的 chrome 因此
         * 落在实绘按钮列之外，压住输入框右边框。 */
        XRect q;
        if (r->width <= 2 || r->height <= 2) return false;
        if (sc != XStyleSC_SpinBoxUp && sc != XStyleSC_SpinBoxDown)
            return false;
        if (!srcStyle) return false;
        q = XStyle_subControlRect_base(srcStyle, XStyleCC_SpinBox, option, sc,
                                       NULL);
        if (q.width <= 0 || q.height <= 0) return false;
        *out = q;
        return true;
    }
    case XStyleCC_ComboBox: {
        /* xcs_drawComboBox（XCommonStyle.c:2433-2435）：右端 16px 列。 */
        if (r->width <= 2 || r->height <= 2) return false;
        if (sc != XStyleSC_ComboBoxArrow) return false;
        XRect_init(out, r->x + r->width - 16, r->y, 16, r->height);
        return true;
    }
    case XStyleCC_ScrollBar: {
        /* xcs_drawScrollBar（XCommonStyle.c 的 CC_ScrollBar 绘制；
         * handleLen/handlePos 同源整数式）：
         * groove=居中 8px 带（有按钮时扣两端 16px）、slider 在 groove
         * 内按**句柄位置**游走（P0-18：m_sliderPosition，未填回落
         * m_sliderValue）、upsideDown 时从另一端数（P0-17），
         * 页面=groove 减 slider 的两段。 */
        bool horizontal = option->m_horizontal;
        int btn = (option->m_scrollSubLine || option->m_scrollAddLine)
                      ? 16 : 0;
        int contentLen = horizontal ? r->width : r->height;
        int range = option->m_sliderMax - option->m_sliderMin;
        int page = option->m_sliderPageStep;
        int handleLen;
        int travel;
        int handlePos;
        int sliderPos;
        XRect groove;
        int sliderStart;
        if (r->width <= 2 || r->height <= 2) return false;
        if (horizontal)
            XRect_init(&groove, btn, (r->height - 8) / 2,
                       r->width - btn * 2, 8);
        else
            XRect_init(&groove, (r->width - 8) / 2, btn,
                       8, r->height - btn * 2);
        if (range <= 0) {
            handleLen = contentLen;
        } else {
            handleLen = contentLen * page / (range + page);
            if (handleLen < 16) handleLen = 16;
            if (handleLen > contentLen) handleLen = contentLen;
        }
        travel = contentLen - handleLen;
        sliderPos = option->m_sliderPositionSet ? option->m_sliderPosition
                                                : option->m_sliderValue;
        if (range > 0 && travel > 0) {
            handlePos = option->m_upsideDown
                ? (option->m_sliderMax - sliderPos) * travel / range
                : (sliderPos - option->m_sliderMin) * travel / range;
        } else {
            handlePos = 0;
        }
        sliderStart = (horizontal ? groove.x : groove.y) + handlePos;
        switch (sc) {
        case XStyleSC_ScrollBarSubLine:
            if (horizontal) XRect_init(out, r->x, r->y, 16, r->height);
            else XRect_init(out, r->x, r->y, r->width, 16);
            return true;
        case XStyleSC_ScrollBarAddLine:
            if (horizontal)
                XRect_init(out, r->x + r->width - 16, r->y, 16, r->height);
            else
                XRect_init(out, r->x, r->y + r->height - 16,
                           r->width, 16);
            return true;
        case XStyleSC_ScrollBarGroove:
            *out = groove;
            return true;
        case XStyleSC_ScrollBarSlider:
            if (horizontal)
                XRect_init(out, sliderStart, groove.y, handleLen,
                           groove.height);
            else
                XRect_init(out, groove.x, sliderStart, groove.width,
                           handleLen);
            return true;
        case XStyleSC_ScrollBarSubPage:
            if (horizontal)
                XRect_init(out, groove.x, groove.y,
                           sliderStart - groove.x, groove.height);
            else
                XRect_init(out, groove.x, groove.y, groove.width,
                           sliderStart - groove.y);
            return true;
        case XStyleSC_ScrollBarAddPage: {
            int end = (horizontal ? groove.x + groove.width
                                  : groove.y + groove.height);
            if (horizontal)
                XRect_init(out, sliderStart + handleLen, groove.y,
                           end - (sliderStart + handleLen), groove.height);
            else
                XRect_init(out, groove.x, sliderStart + handleLen,
                           groove.width, end - (sliderStart + handleLen));
            return true;
        }
        default:
            return false;
        }
    }
    case XStyleCC_Slider: {
        /* xcs_drawSlider（XCommonStyle.c 的 CC_Slider 绘制）：groove=居中
         * 5px 带、handle 恒 16px 按**句柄位置**游走（P0-18：
         * m_sliderPosition，未填回落 m_sliderValue）、upsideDown 从另一端
         * 数（P0-17）、刻度铺整条（排除后成刻度带）。
         * 定位式与底层绘制**同一函数**（XStyle_sliderPositionFromValue），
         * 避免取整误差让 QSS chrome 与实绘把手错位。 */
        bool horizontal = option->m_horizontal;
        int sliderPos = option->m_sliderPositionSet
            ? option->m_sliderPosition : option->m_sliderValue;
        if (r->width <= 2 || r->height <= 2) return false;
        if (sc == XStyleSC_SliderGroove) {
            if (horizontal)
                XRect_init(out, r->x + 1, r->y + (r->height - 5) / 2,
                           r->width - 2, 5);
            else
                XRect_init(out, r->x + (r->width - 5) / 2, r->y + 1,
                           5, r->height - 2);
            return true;
        }
        if (sc == XStyleSC_SliderHandle) {
            int avail = (horizontal ? r->width : r->height) - 16;
            int handlePos = 8 + XStyle_sliderPositionFromValue(
                option->m_sliderMin, option->m_sliderMax, sliderPos,
                avail, option->m_upsideDown != 0);
            if (horizontal)
                XRect_init(out, handlePos - 8, r->y + 1, 16, r->height - 2);
            else
                XRect_init(out, r->x + 1, handlePos - 8, r->width - 2, 16);
            return true;
        }
        if (sc == XStyleSC_SliderTickmarks) {
            *out = *r; /* 刻度带=整矩形，排除 groove/handle 后成上下条带。 */
            return true;
        }
        return false;
    }
    case XStyleCC_GroupBox: {
        /* xcs_drawGroupBox（XCommonStyle.c:1509-1520）：titleH=16、
         * 勾选框 (x+6, y+1, 13, 13)、标题文本区随勾选框右移 16px、
         * 文本宽=XStrlen 字节数（与底层绘制的既有口径一致）。 */
        int titleH = 16;
        if (r->width <= 2 || r->height <= 2) return false;
        if (sc == XStyleSC_GroupBoxCheckBox) {
            XRect_init(out, r->x + 6, r->y + (titleH - 13) / 2, 13, 13);
            return true;
        }
        if (sc == XStyleSC_GroupBoxLabel) {
            if (!option->m_text) return false;
            XRect_init(out,
                       r->x + 6 + (option->m_checkable ? 16 : 0), r->y,
                       (int)XStrlen(option->m_text), titleH);
            return true;
        }
        return false;
    }
    default:
        return false;
    }
}

/** @brief 按规则取声明值文本（复用声明读取与解析设施；失败返回 NULL）。 */
static const char* xsss2_ruleDeclText(const XCssStyleRule* rule,
                                      XCssProperty id, char* buf,
                                      size_t cap)
{
    const XCssDeclaration* d = xsss_findDecl(rule, id);
    if (!d || !d->m_value) return NULL;
    return xsss_declText(d, buf, cap);
}

/** @brief 按规则绘制背景（QRenderRule 语义子集：纯色背景，透明跳过；
 *         逐语义镜像并行线的 xsss_applyBackground，数据源改给定的
 *         子控件规则）。 */
static void xsss2_ruleBackground(const XCssStyleRule* rule,
                                 XPainter* painter, const XRect* rect)
{
    uint32_t color;
    char buf[256];
    const char* text;
    text = xsss2_ruleDeclText(rule, XCssProperty_BackgroundColor, buf,
                              sizeof(buf));
    if (!text)
        text = xsss2_ruleDeclText(rule, XCssProperty_Background, buf,
                                  sizeof(buf));
    if (!text || !*text) return;
    if (!XCssParseColor(text, &color)) return;
    if ((color & 0xFF000000u) == 0) return; /* 全透明 → 不填充。 */
    XPainter_fillRect(painter, rect, color);
}

/** @brief 按规则绘制边框（QRenderRule 语义子集：width/color/style/
 *         radius，逐语义镜像并行线的 xsss_drawBorder，数据源改给定的
 *         子控件规则；无 width 不画、style none 不画、全透明色不画）。 */
static void xsss2_ruleBorder(const XCssStyleRule* rule,
                             const XStyleOption* option,
                             XPainter* painter, const XRect* rect,
                             const XCssLengthContext* ctx)
{
    const char* text;
    char buf[256];
    int width = 0;
    bool hasWidth = false;
    bool hasColor = false;
    uint32_t color = 0;
    int radius = 0;
    int style = 0; /* 0 solid / 1 dashed / 2 dotted / -1 none。 */
    XRect r = *rect;
    /* 宽度：BorderWidth 单声明，缺省回落 Border 简写；逐 token 取
     * 首个可解析长度分量（镜像 xsss_drawBorder 口径）。 */
    text = xsss2_ruleDeclText(rule, XCssProperty_BorderWidth, buf,
                              sizeof(buf));
    if (!text) text = xsss2_ruleDeclText(rule, XCssProperty_Border, buf,
                                         sizeof(buf));
    while (text && *text && !hasWidth) {
        char tok[64];
        size_t tl = 0;
        XCssLength len;
        while (text[tl] && !XIsSpace((unsigned char)text[tl]) &&
               tl + 1 < sizeof(tok))
            ++tl;
        XMemcpy(tok, text, tl);
        tok[tl] = '\0';
        text += tl;
        while (*text && XIsSpace((unsigned char)*text)) ++text;
        if (XCssParseLengthEx(tok, &len)) {
            width = xsss_lengthPx(&len, ctx, true);
            hasWidth = true;
        }
    }
    /* 颜色：BorderColor 单声明。 */
    text = xsss2_ruleDeclText(rule, XCssProperty_BorderColor, buf,
                              sizeof(buf));
    if (text && *text && XCssParseColor(text, &color)) hasColor = true;
    /* 风格：BorderStyle 单声明（none 整体不画）。 */
    text = xsss2_ruleDeclText(rule, XCssProperty_BorderStyle, buf,
                              sizeof(buf));
    if (text && *text) {
        if (XStrcasecmp(text, "none") == 0) return;
        if (XStrcasecmp(text, "dashed") == 0) style = 1;
        else if (XStrcasecmp(text, "dotted") == 0) style = 2;
    }
    /* Border 简写扫描：颜色 token 与风格关键字（镜像 xsss_drawBorder）。 */
    text = xsss2_ruleDeclText(rule, XCssProperty_Border, buf, sizeof(buf));
    while (text && *text) {
        char tok[64];
        size_t tl = 0;
        uint32_t token = 0;
        while (text[tl] && !XIsSpace((unsigned char)text[tl]) &&
               tl + 1 < sizeof(tok))
            ++tl;
        XMemcpy(tok, text, tl);
        tok[tl] = '\0';
        text += tl;
        while (*text && XIsSpace((unsigned char)*text)) ++text;
        if (!hasColor && XCssParseColorToken(tok, tl, &token)) {
            color = token;
            hasColor = true;
        } else if (XStrcasecmp(tok, "solid") == 0) {
            style = 0;
        } else if (XStrcasecmp(tok, "dashed") == 0) {
            style = 1;
        } else if (XStrcasecmp(tok, "dotted") == 0) {
            style = 2;
        } else if (XStrcasecmp(tok, "none") == 0) {
            return;
        }
    }
    if (!hasWidth || width <= 0) return;
    if (hasColor && (color & 0xFF000000u) == 0)
        return; /* 全透明边框不产生像素（对标透明画笔）。 */
    if (!hasColor) {
        /* CSS 语义回落 currentColor：本规则 color 声明 → 选项文本色
         * → 不透明白（镜像 xsss_drawBorder 回落链，色源限本规则）。 */
        text = xsss2_ruleDeclText(rule, XCssProperty_Color, buf,
                                  sizeof(buf));
        if (text && *text && XCssParseColor(text, &color))
            hasColor = true;
        else if (option->m_textColor) {
            color = option->m_textColor;
            hasColor = true;
        } else {
            color = 0xFF000000u;
        }
    }
    XPainter_setPen(painter, color);
    if (width >= 2) {
        r.x += width / 2;
        r.y += width / 2;
        r.width -= width;
        r.height -= width;
    }
    /* 圆角：BorderRadius 带上下文换算（镜像 xsss_drawBorder）。 */
    text = xsss2_ruleDeclText(rule, XCssProperty_BorderRadius, buf,
                              sizeof(buf));
    if (text && *text) {
        XCssLength len;
        if (XCssParseLengthEx(text, &len))
            radius = xsss_lengthPx(&len, ctx, true);
    }
#if XPAINTER_SHAPE_ON
    if (radius > 0) {
        XPainter_drawRoundedRect(painter, &r, radius, radius);
        return;
    }
#endif
    if (style == 1 || style == 2) {
        /* 虚线/点线：四边分段绘制（4px 段+4px 空 / 2px 点+4px 空）。 */
        int seg = (style == 1) ? 4 : 2;
        int gap = 4;
        int i;
        int x0 = r.x;
        int y0 = r.y;
        int x1 = r.x + r.width - 1;
        int y1 = r.y + r.height - 1;
        for (i = 0; i <= x1 - x0; i += seg + gap) {
            int e = i + seg - 1;
            if (e > x1 - x0) e = x1 - x0;
            XPainter_drawLine(painter, x0 + i, y0, x0 + e, y0);
            XPainter_drawLine(painter, x0 + i, y1, x0 + e, y1);
        }
        for (i = 0; i <= y1 - y0; i += seg + gap) {
            int e = i + seg - 1;
            if (e > y1 - y0) e = y1 - y0;
            XPainter_drawLine(painter, x0, y0 + i, x0, y0 + e);
            XPainter_drawLine(painter, x1, y0 + i, x1, y0 + e);
        }
        return;
    }
    /* 直角边框：drawLine 四边（线宽 1px/次，width>1 时多层内缩）。 */
    {
        int i;
        for (i = 0; i < width; ++i) {
            XPainter_drawLine(painter, r.x + i, r.y + i,
                              r.x + r.width - 1 - i, r.y + i);
            XPainter_drawLine(painter, r.x + r.width - 1 - i, r.y + i,
                              r.x + r.width - 1 - i,
                              r.y + r.height - 1 - i);
            XPainter_drawLine(painter, r.x + r.width - 1 - i,
                              r.y + r.height - 1 - i, r.x + i,
                              r.y + r.height - 1 - i);
            XPainter_drawLine(painter, r.x + i, r.y + r.height - 1 - i,
                              r.x + i, r.y + i);
        }
    }
}

/** @brief 按规则绘制子件 chrome（背景 → 边框；盒模型几何不在本批，
 *         仅背景色/边框/圆角——任务口径）。 */
static void xsss2_drawRuleChrome(const XCssStyleRule* rule,
                                 const XStyleOption* option,
                                 XPainter* painter, const XRect* rect,
                                 const XCssLengthContext* ctx)
{
    xsss2_ruleBackground(rule, painter, rect);
    xsss2_ruleBorder(rule, option, painter, rect, ctx);
}

/** @brief 裁剪到「子件矩形扣除同控件其余子件矩形」的区域。
 *
 *  语义：命中规则的子件 chrome 只落自己的矩形；未命中子件的底层
 *  外观不被覆盖（「未命中的子件整体转发底层样式」的绘制域保障，
 *  如 slider::groove 规则不得抹掉底层 handle）。
 *  @return 区域为空（完全被兄弟覆盖）返回 false，调用侧跳过绘制。
 */
static bool xsss2_clipExclude(XPainter* painter, const XRect* rect,
                              const XRect* siblings, int count, int skip)
{
    XRegion region;
    XRegion sib;
    XRegion tmp;
    bool empty = true;
    int i;
    XRegion_init(&region);
    XRegion_addRect(&region, rect);
    for (i = 0; i < count; ++i) {
        if (i == skip) continue;
        if (XRegion_isEmpty(&region)) break;
        XRegion_init(&sib);
        XRegion_addRect(&sib, &siblings[i]);
        XRegion_init(&tmp);
        XRegion_subtracted(&region, &sib, &tmp);
        XRegion_copy(&tmp, &region);
        XRegion_deinit(&tmp);
        XRegion_deinit(&sib);
    }
    empty = XRegion_isEmpty(&region);
    if (!empty)
        XPainter_setClipRegion(painter, &region,
                               XPainterClipOperation_IntersectClip);
    XRegion_deinit(&region);
    return !empty;
}

/** @brief 复杂控件子控件分派（对标 QStyleSheetStyle::drawComplexControl
 *         的 renderRule(w, opt, pseudoElement) 逐子控件查询）。
 *
 *  流程：候选表 → 存在性（基类字段条件）→ 矩形（镜像底层几何）→
 *  规则查询（xsss_scanRules 按伪元素名，级联口径与属性查询一致）→
 *  命中者按 QRenderRule 语义（背景/边框/圆角）绘制，裁剪排除同控件
 *  其余子件矩形。无规则（m_sheet 空）或全不命中：零附加绘制，行为
 *  与转发底层样式逐字节一致。 */
static void xsss2_dispatchSubControls(XStyleSheetStyle* self, int cc,
                                      const XStyleOption* option,
                                      XPainter* painter,
                                      const XWidget* widget)
{
    const XSSSSubControlSpec* specs;
    XRect rects[XSSS2_MAX_SUBS];
    const XCssStyleRule* rules[XSSS2_MAX_SUBS];
    int specCount = 0;
    int count = 0;
    int i;
    if (!self || !option || !painter) return;
    if (self->m_sheet.m_ruleCount == 0) return; /* 无规则：零行为差。 */
    specs = xsss2_subControlSpecs(cc, &specCount);
    if (!specs || specCount <= 0) return;
    if (specCount > XSSS2_MAX_SUBS) specCount = XSSS2_MAX_SUBS;
    /* 首趟：存在判定 + 几何近似 + 规则查询（未命中也收集矩形——
     * 兄弟排除需要全部在绘子件的矩形）。 */
    for (i = 0; i < specCount; ++i) {
        XRect r;
        if (!xsss2_subControlPresent(cc, option, specs[i].m_sc)) continue;
        if (!xsss2_subControlRect(xsss_source(self), cc, option,
                                  specs[i].m_sc, &r)) continue;
        rects[count] = r;
        rules[count] = xsss_widgetRule(self, (const XObject*)widget,
                                       option->m_state, 0, specs[i].m_name);
        ++count;
    }
    /* 二趟：命中规则的子件绘制 chrome（背景/边框/圆角），painter
     * 状态（含裁剪）save/restore 包裹，不外泄。 */
    for (i = 0; i < count; ++i) {
        XCssLengthContext ctx;
        if (!rules[i]) continue;
        ctx = xsss_lengthContext(painter, &rects[i]);
        if (!XPainter_save(painter)) continue;
        if (xsss2_clipExclude(painter, &rects[i], rects, count, i))
            xsss2_drawRuleChrome(rules[i], option, painter, &rects[i],
                                 &ctx);
        XPainter_restore(painter);
    }
}

/* ==================== ===== G2 新增区 结束 ==================== */

/* ==================== ===== HDR 新增区 开始（lane-qss-header 线专属，
 * 其他线勿动；表头段 ::section 伪元素绘制） ==================== */

/* ---- 根因与对齐口径 ----
 *
 * 修复前：XTableWidget 列头绘制点（XTableWidget.c:3166-3180）以
 * CE_HeaderSection/CE_HeaderLabel 调 XStyle_drawControl_base，而
 * VXStyleSheetStyle_drawControl（本文件 :2520 附近）只走「控件级盒」
 * 属性路径（伪元素 NULL），因此任何 `...::section {...}` 规则**永不
 * 命中**——PyQt 版 theme.py:425 的 QHeaderView::section 同款规则在 C
 * 端起不到作用，列头只能是 XCommonStyle::xcs_drawHeaderSection 的
 * 「Button 底 + 双线边框」。
 *
 * 〔2026-12-12 别名批〕上面「QHeaderView::section 起不到作用」的历史
 * 叙述已被收敛（保留作根因记录）：受限元素名别名把 QHeaderView 映射
 * 到 XTableWidget/XHeaderView、QTableCornerButton 映射到
 * XTableCornerButton（只对 `::section` 查询生效，见
 * xsss_headerSectionAlias），且 VXStyleSheetStyle_drawControl 在
 * CE_Header 上按 Qt 的 proxy 语义补 Section/Label 两趟 ⇒ 独立表头
 * XHeaderView 与角按钮（只发单趟 CE_Header 的两处）也吃得到
 * `::section`。
 *
 * 对齐 Qt 6.8.3（逐条）：
 *  - qstylesheetstyle.cpp:4103-4119 CE_HeaderSection 分支：
 *    `QRenderRule subRule = renderRule(w, opt, PseudoElement_HeaderViewSection)`，
 *    非 native 边框时 `subRule.drawRule(p, opt->rect)`——即画背景+四边
 *    边框到段矩形；native 时回底层并 `configurePalette`（ButtonText/
 *    Button）。
 *  - qstylesheetstyle.cpp:4122-4150 CE_HeaderLabel 分支：取**同一**
 *    :section 规则，有 font 时 `p->setFont(subRule.font.resolve(...))`
 *    后交底层画文本，否则回底层——font-weight:bold 由此生效。
 *  - qstylesheetstyle.cpp:6262-6281 SE_HeaderLabel：`subRule.hasBox()
 *    || !subRule.hasNativeBorder()` 时返回 `subRule.contentsRect(rect)`
 *    ——padding 因此把文本矩形内缩（contentsRect = borderRect 内缩
 *    border + padding，见 :1124-1134）。
 *  - qstylesheetstyle.cpp:1995-2003：QStyleOptionHeader 的 position 派生
 *    PseudoClass_OnlyOne/First/Last/Middle，即 `::section:last` 的由来；
 *    名表见 qcssparser.cpp:275/284/287/295。
 *  - qheaderview.cpp:2922-2934 initStyleOptionForIndex：position 由
 *    首/末**可见**段判定（isFirstVisibleSection/isLastVisibleSection），
 *    单段即 OnlyOneSection。
 *  - qtableview.cpp:551-572 QTableCornerButton::paintEvent：角按钮同样
 *    drawControl(CE_Header) 且 `opt.position = OnlyOneSection`，故
 *    `QTableCornerButton::section` 与 `::section:only-one` 同源。
 *
 * 本区只做「绘制点显式声明伪元素」这一件事：控件级路径（伪元素 NULL）
 * 逐字节不变；无 `::section` 规则时整段短路回底层样式，与修复前一致。 */

/** @brief 取表头段 Qt 侧 position 语义的伪类位（:first/:last/:middle/
 *         :only-one）与定位用伪元素名。
 *
 *  与 Qt 的两处偏差，均如实登记：
 *  - 本库表头没有「隐藏段」概念可参与首末判定（Qt 用 isFirstVisible
 *    Section/isLastVisibleSection，qheaderview.cpp:2925-2926）；调用侧
 *    传入的是「首个/末个**正在绘制**的列」，hidden 列由调用侧跳过。
 *  - Qt 反向下 position 会把 Beginning/End 对调（qheaderview.cpp:2929-
 *    2932）；本库无 RTL 表头布局，恒按 LTR 判定。
 *
 *  @param section 段号（0 基）。@param count 段总数。
 *  @return XSSS_PSEUDOCLASS_* 位组合。 */
static uint32_t xsssHdr_positionPseudoClass(int section, int count)
{
    bool first;
    bool last;
    if (count <= 0 || section < 0) return 0;
    first = (section == 0);
    last = (section == count - 1);
    if (first && last) return XSSS_PSEUDOCLASS_ONLY_ONE;
    if (first) return XSSS_PSEUDOCLASS_FIRST;
    if (last) return XSSS_PSEUDOCLASS_LAST;
    return XSSS_PSEUDOCLASS_MIDDLE;
}

/** @brief 由表头选项的 position 派生 `::section` 位置伪类位。
 *
 *  仅 `XStyleOptionType_Header` 读取 m_position；其它 CE_Header 调用方
 *  （角按钮 XTableCornerButton）按 Qt QTableCornerButton::paintEvent 的
 *  OnlyOneSection 处理（qtableview.cpp:568）。供 CE_Header→Section/Label
 *  补分派的规则存在性判定（VXStyleSheetStyle_drawControl）与
 *  xsssHdr_drawSectionHeader 共用，保证两处位置语义同源。 */
static uint32_t xsssHdr_optionPositionPseudos(const XStyleOption* option)
{
    const XStyleOptionHeader* hdr = NULL;
    int section = 0;
    int count = 1;
    if (option && option->m_optionType == XStyleOptionType_Header)
        hdr = (const XStyleOptionHeader*)option;
    if (hdr) {
        switch (hdr->m_position) {
        case XStyleOptionHeaderSectionPosition_OnlyOneSection:
            count = 1;
            section = 0;
            break;
        case XStyleOptionHeaderSectionPosition_Beginning:
            count = 3;
            section = 0;
            break;
        case XStyleOptionHeaderSectionPosition_End:
            count = 3;
            section = 2;
            break;
        default: /* Middle */
            count = 3;
            section = 1;
            break;
        }
    }
    return xsssHdr_positionPseudoClass(section, count);
}

/** @brief 表头段伪元素上下文下的声明值文本（**声明级**级联）。
 *
 *  根因（末列白盒回归）：旧实现先用 xsss_widgetRule 取「单条赢家规则」，
 *  再从这条规则里读所有声明；`XTableWidget::section:last { border-right:
 *  none }` 特异度（1+1×0x10）高于 `XTableWidget::section`（1），整条顶替
 *  父规则后末列只剩 border-right:none——背景/其余三边/字体全部丢失，
 *  xsssHdr_drawSection 无背景无边框返回 false，落回控件级盒路径被画成
 *  白色圆角盒。改走 xsss_widgetDecl：每条属性各自取「写了它的最高权重
 *  规则」的声明，高特异度规则只覆盖它自己写的属性（Qt declarations()
 *  串接口径，见 xsss_scanCascade 注释）。
 *
 *  @param pseudoElement 伪元素名（"section"）。 */
static const char* xsssHdr_declText(XStyleSheetStyle* self,
                                    const XObject* obj, uint32_t state,
                                    uint32_t extraPseudos,
                                    const char* pseudoElement,
                                    XCssProperty id, char* buf, size_t cap)
{
    return xsss_declTextW(self, obj, state, extraPseudos, pseudoElement, id,
                          buf, cap, NULL);
}

/** @brief 同 xsssHdr_declText，另回带声明所在规则权重（未命中 0）。 */
static const char* xsssHdr_declTextW(XStyleSheetStyle* self,
                                     const XObject* obj, uint32_t state,
                                     uint32_t extraPseudos,
                                     const char* pseudoElement,
                                     XCssProperty id, char* buf, size_t cap,
                                     uint32_t* outWeight)
{
    return xsss_declTextW(self, obj, state, extraPseudos, pseudoElement, id,
                          buf, cap, outWeight);
}

/** @brief 单边边框取值（对齐 Qt ValueExtractor::extractBorder 的
 *         逐边优先级，qcssparser.cpp:596-653）。
 *
 *  Qt 的实参**声明出现序**扫描；本库声明表是「属性 ID + 值」且同属性
 *  取最后一条（xsss_findDecl 反向找），故等价口径为：单边族优先于
 *  简写族，简写族优先于整体 `border`。
 *  取值顺序（每边独立）：`border-<side>` 简写 → `border-<side>-width/
 *  color/style` 单项 → `border-width/color/style` → `border` 简写。
 *  `border: none` 与 `border-<side>: none` 一律解析为「该边不画」，
 *  与 Qt BorderStyle_None 一致（qcssparser.cpp:935-947）。
 *
 *  各层取值走 xsssHdr_declTextW（声明级级联 + 权重）：`::section` 与
 *  `::section:last` 同时命中时，`border: none` / `border-bottom` 仍由
 *  `::section` 提供，只有 `:last` 自己写的 `border-right` 被覆盖。
 *  层序 L0..L3 只在**同权重**（同一规则内）时作为声明序近似；跨规则
 *  一律权重说话——避免低权重规则的侧边简写反压高权重规则的
 *  `border: none`（Qt 按权重升序串接全集、后声明覆盖）。
 *
 *  @param outWidth 输出宽度（px；0=不画）。@param outColor 输出 ARGB。
 *  @return 该边应绘制返回 true。 */
static bool xsssHdr_sideBorder(XStyleSheetStyle* self, const XObject* obj,
                               uint32_t state, uint32_t extraPseudos,
                               const char* pseudoElement, int side,
                               const XCssLengthContext* ctx,
                               const XStyleOption* option,
                               int* outWidth, uint32_t* outColor)
{
    static const XCssProperty kSideShorthand[4] = {
        XCssProperty_BorderLeft, XCssProperty_BorderTop,
        XCssProperty_BorderRight, XCssProperty_BorderBottom
    };
    static const XCssProperty kSideWidth[4] = {
        XCssProperty_BorderLeftWidth, XCssProperty_BorderTopWidth,
        XCssProperty_BorderRightWidth, XCssProperty_BorderBottomWidth
    };
    static const XCssProperty kSideColor[4] = {
        XCssProperty_BorderLeftColor, XCssProperty_BorderTopColor,
        XCssProperty_BorderRightColor, XCssProperty_BorderBottomColor
    };
    static const XCssProperty kSideStyle[4] = {
        XCssProperty_BorderLeftStyle, XCssProperty_BorderTopStyle,
        XCssProperty_BorderRightStyle, XCssProperty_BorderBottomStyle
    };
    static const XCssProperty kAllWidth[4] = {
        XCssProperty_BorderWidth, XCssProperty_BorderWidth,
        XCssProperty_BorderWidth, XCssProperty_BorderWidth
    };
    static const XCssProperty kAllColor[4] = {
        XCssProperty_BorderColor, XCssProperty_BorderColor,
        XCssProperty_BorderColor, XCssProperty_BorderColor
    };
    static const XCssProperty kAllStyle[4] = {
        XCssProperty_BorderStyle, XCssProperty_BorderStyle,
        XCssProperty_BorderStyle, XCssProperty_BorderStyle
    };
    char buf[256];
    const char* text;
    uint32_t w;
    uint64_t widthKey = 0; /* 宽度子属性当前生效的级联键（0=未表态）。 */
    uint64_t colorKey = 0; /* 颜色子属性当前生效的级联键。 */
    int width = 0;
    uint32_t color = 0;
    bool hasWidth = false;
    bool hasColor = false;
    /* `border: none` 在 Qt 里不是"该边不画"这条独立语义，而是把该边的
     * width/style 置为 0/None（qcssparser.cpp:596-653 的 borderValue 写
     * 回 borders[edge]=0、styles[edge]=None，随后被**更后出现**的
     * border-right:1px 覆盖）——所以「none」必须和下一位一起参与分层，
     * 不能一见到就 return。层级（低→高，仅同权重时生效）：
     *   L0 border 整体简写 → L1 border-width/style/color 族 →
     *   L2 border-<side> 简写 → L3 border-<side>-width/style/color。
     * 高层没表态时沿用低层；高层表态（含 none）即覆盖。跨规则时级联键
     * （权重<<4 | 层序）大者胜：低权重规则的层序再高也压不过高权重规则
     * ——Qt declarations() 按权重升序串接全集、后声明覆盖（见
     * xsss_scanCascade 注释）。 */
    if (!self) return false;
    if (side < 0 || side > 3) return false;
    *outWidth = 0;
    *outColor = 0;
    /* ---- L0：border 整体简写（同权时最低优先）。none → 该边宽 0。 ---- */
    text = xsssHdr_declTextW(self, obj, state, extraPseudos, pseudoElement,
                             XCssProperty_Border, buf, sizeof(buf), &w);
    if (text && *text) {
        const char* p = text;
        uint64_t k = xsss_declKey(w, 0);
        int lw = 0;
        uint32_t lc = 0;
        bool lhasW = false;
        bool lhasC = false;
        bool lnone = false;
        while (*p) {
            char tok[64];
            size_t tl = 0;
            XCssLength len;
            uint32_t c = 0;
            while (p[tl] && !XIsSpace((unsigned char)p[tl]) &&
                   tl + 1 < sizeof(tok))
                ++tl;
            XMemcpy(tok, p, tl);
            tok[tl] = '\0';
            p += tl;
            while (*p && XIsSpace((unsigned char)*p)) ++p;
            if (XCssParseColorToken(tok, tl, &c)) {
                lc = c;
                lhasC = true;
            } else if (XStrcasecmp(tok, "none") == 0) {
                lnone = true;
            } else if (tl > 0 && XCssParseLengthEx(tok, &len)) {
                lw = xsss_lengthPx(&len, ctx, side == 0 || side == 2);
                lhasW = true;
            }
        }
        if ((lnone || lhasW) && k >= widthKey) {
            width = lnone ? 0 : lw;
            hasWidth = true;
            widthKey = k;   /* 表态：该边宽度以此层为准。 */
        }
        if (lhasC && k >= colorKey) {
            color = lc;
            hasColor = true;
            colorKey = k;
        }
    }
    /* ---- L1：border-width / -style / -color 族（四边同值）。 ---- */
    text = xsssHdr_declTextW(self, obj, state, extraPseudos, pseudoElement,
                             kAllWidth[side], buf, sizeof(buf), &w);
    if (text && *text) {
        const char* p = text;
        XCssLength vals[4];
        int n = 0;
        while (*p && n < 4) {
            char tok[64];
            size_t tl = 0;
            while (p[tl] && !XIsSpace((unsigned char)p[tl]) &&
                   tl + 1 < sizeof(tok))
                ++tl;
            XMemcpy(tok, p, tl);
            tok[tl] = '\0';
            p += tl;
            while (*p && XIsSpace((unsigned char)*p)) ++p;
            if (tl > 0 && XCssParseLengthEx(tok, &vals[n])) ++n;
        }
        if (n > 0 && xsss_declKey(w, 1) >= widthKey) {
            /* CSS 盒序「上右下左」→ 本函数 side 序 左/上/右/下；
             * 1/2/3/4 值展开同 qcssparser.cpp:448-475 lengthValues。 */
            int boxIdx = (side == 0) ? 3 : (side == 1 ? 0
                                                       : (side == 2 ? 1 : 2));
            int pick;
            if (n == 1) pick = 0;
            else if (n == 2) pick = (side == 1 || side == 3) ? 0 : 1;
            else if (n == 3) pick = (side == 1) ? 0 : ((side == 3) ? 2 : 1);
            else pick = boxIdx;
            width = xsss_lengthPx(&vals[pick], ctx,
                                  side == 0 || side == 2);
            hasWidth = true;
            widthKey = xsss_declKey(w, 1);
        }
    }
    text = xsssHdr_declTextW(self, obj, state, extraPseudos, pseudoElement,
                             kAllStyle[side], buf, sizeof(buf), &w);
    if (text && *text) {
        if (XStrcasecmp(text, "none") == 0 &&
            xsss_declKey(w, 2) >= widthKey) {
            width = 0;
            hasWidth = true;
            widthKey = xsss_declKey(w, 2);
        }
    }
    text = xsssHdr_declTextW(self, obj, state, extraPseudos, pseudoElement,
                             kAllColor[side], buf, sizeof(buf), &w);
    if (text && *text && xsss_declKey(w, 3) >= colorKey) {
        /* border-color 多值（上右下左）取首 token——表头段实际只用
         * 单值形态，多值按首值近似（如实登记）。 */
        char tok[64];
        size_t tl = 0;
        uint32_t c = 0;
        while (text[tl] && !XIsSpace((unsigned char)text[tl]) &&
               tl + 1 < sizeof(tok))
            ++tl;
        XMemcpy(tok, text, tl);
        tok[tl] = '\0';
        if (XCssParseColorToken(tok, tl, &c)) {
            color = c;
            hasColor = true;
            colorKey = xsss_declKey(w, 3);
        }
    }
    /* ---- L2：border-<side> 简写（width/style/color 一并）。 ---- */
    text = xsssHdr_declTextW(self, obj, state, extraPseudos, pseudoElement,
                             kSideShorthand[side], buf, sizeof(buf), &w);
    if (text && *text) {
        const char* p = text;
        uint64_t k = xsss_declKey(w, 4);
        int sw = 0;
        uint32_t sc = 0;
        bool shasW = false;
        bool shasC = false;
        bool snone = false;
        while (*p) {
            char tok[64];
            size_t tl = 0;
            XCssLength len;
            uint32_t c = 0;
            while (p[tl] && !XIsSpace((unsigned char)p[tl]) &&
                   tl + 1 < sizeof(tok))
                ++tl;
            XMemcpy(tok, p, tl);
            tok[tl] = '\0';
            p += tl;
            while (*p && XIsSpace((unsigned char)*p)) ++p;
            if (XCssParseColorToken(tok, tl, &c)) {
                sc = c;
                shasC = true;
            } else if (XStrcasecmp(tok, "none") == 0) {
                snone = true;
            } else if (XStrcasecmp(tok, "solid") == 0 ||
                       XStrcasecmp(tok, "dashed") == 0 ||
                       XStrcasecmp(tok, "dotted") == 0) {
                /* 线型：表头段边框恒实线，不区分。 */
            } else if (tl > 0 && XCssParseLengthEx(tok, &len)) {
                sw = xsss_lengthPx(&len, ctx, side == 0 || side == 2);
                shasW = true;
            }
        }
        if ((snone || shasW) && k >= widthKey) {
            width = snone ? 0 : sw;
            hasWidth = true;
            widthKey = k;
        }
        if (shasC && k >= colorKey) {
            color = sc;
            hasColor = true;
            colorKey = k;
        }
    }
    /* ---- L3：border-<side>-width / -style / -color（同权时最高优先）。 ---- */
    text = xsssHdr_declTextW(self, obj, state, extraPseudos, pseudoElement,
                             kSideWidth[side], buf, sizeof(buf), &w);
    if (text && *text && xsss_declKey(w, 5) >= widthKey) {
        XCssLength len;
        if (XCssParseLengthEx(text, &len)) {
            width = xsss_lengthPx(&len, ctx, side == 0 || side == 2);
            hasWidth = true;
            widthKey = xsss_declKey(w, 5);
        }
    }
    text = xsssHdr_declTextW(self, obj, state, extraPseudos, pseudoElement,
                             kSideStyle[side], buf, sizeof(buf), &w);
    if (text && *text) {
        if (XStrcasecmp(text, "none") == 0 &&
            xsss_declKey(w, 6) >= widthKey) {
            width = 0;
            hasWidth = true;
            widthKey = xsss_declKey(w, 6);
        }
    }
    text = xsssHdr_declTextW(self, obj, state, extraPseudos, pseudoElement,
                             kSideColor[side], buf, sizeof(buf), &w);
    if (text && *text && xsss_declKey(w, 7) >= colorKey) {
        uint32_t c = 0;
        if (XCssParseColor(text, &c)) {
            color = c;
            hasColor = true;
            colorKey = xsss_declKey(w, 7);
        }
    }
    if (!hasWidth || width <= 0) return false;
    /* currentColor 回落链（同 xsss2_ruleBorder）：本规则 color → 选项
     * 文本色 → 不透明黑。 */
    if (!hasColor) {
        text = xsssHdr_declText(self, obj, state, extraPseudos,
                                pseudoElement, XCssProperty_Color, buf,
                                sizeof(buf));
        if (text && *text && XCssParseColor(text, &color)) {
            hasColor = true;
        } else if (option && option->m_textColor) {
            color = option->m_textColor;
            hasColor = true;
        } else {
            color = 0xFF000000u;
        }
    }
    if ((color & 0xFF000000u) == 0) return false; /* 全透明不产生像素。 */
    *outWidth = width;
    *outColor = color;
    return true;
}

/** @brief 表头段 QSS 绘制（背景 + 四边独立边框）。
 *
 *  几何：段矩形即 opt->rect（对标 Qt CE_HeaderSection 的
 *  `subRule.drawRule(p, opt->rect)`，qstylesheetstyle.cpp:4116）。
 *  四边独立是必需的：PyQt 版的 `border:none; border-right:1px solid
 *  #E4E8EC; border-bottom:1px solid #D5DBE2` 与 `:last { border-right:
 *  none }` 只有在「四边各自可取宽度」时才画得对；既有
 *  xsss2_ruleBorder 只认整体 border-width，会把这套规则画成
 *  「四边全 1px」或「一条不画」。
 *
 *  @return 命中可绘制规则并已绘制返回 true；否则 false（调用侧回底层）。 */
static bool xsssHdr_drawSection(XStyleSheetStyle* self,
                                const XStyleOption* option,
                                XPainter* painter, const XWidget* widget,
                                const char* pseudoElement,
                                uint32_t extraPseudos)
{
    const XObject* obj = (const XObject*)widget;
    XCssLengthContext ctx;
    XRect r;
    uint32_t color = 0;
    char buf[256];
    const char* text;
    int widths[4] = { 0, 0, 0, 0 }; /* 左/上/右/下。 */
    uint32_t colors[4] = { 0, 0, 0, 0 };
    bool draw[4] = { false, false, false, false };
    bool drewAny = false;
    int i;
    if (!self || !option || !painter || !widget) return false;
    if (self->m_sheet.m_ruleCount == 0) return false;
    /* 存在性闸（无 :section 规则时整段回底层，保持旧行为且免逐属性查询）；
     * 存在后各属性按声明级级联独立取值——即 Qt declarations() 叠加语义：
     * 高权重 `:last` 只覆盖它写的 border-right，背景/其余三边仍取
     * `::section`（见 xsss_scanCascade 注释）。 */
    if (!xsss_widgetRule(self, obj, option->m_state, extraPseudos,
                         pseudoElement))
        return false;
    ctx = xsss_lengthContext(painter, &option->m_rect);
    r = option->m_rect;
    /* 1) 背景色（声明级级联：低权重 `::section` 写背景、高权重
     *    `::section:last` 只写 border-right 时，背景仍取自前者——
     *    对齐 Qt declarations() 串接，见 xsss_scanCascade 注释）。
     *    BackgroundColor 与 background 简写同族：按级联键取后者
     *    （同权重时 long-hand 优先，本库既有口径）。全透明不填充。 */
    {
        const XCssDeclaration* d = xsss_pickLaterDecl(
            self, obj, option->m_state, extraPseudos, pseudoElement, true,
            XCssProperty_BackgroundColor, 1, XCssProperty_Background, 0);
        text = (d && d->m_value) ? xsss_declText(d, buf, sizeof(buf)) : NULL;
    }
    if (text && *text && XCssParseColor(text, &color) &&
        (color & 0xFF000000u) != 0) {
        XPainter_fillRect(painter, &r, color);
        drewAny = true;
    }
    /* 2) 四边独立边框（同样声明级级联：每条边各取自己写了的规则）。 */
    for (i = 0; i < 4; ++i)
        draw[i] = xsssHdr_sideBorder(self, obj, option->m_state,
                                     extraPseudos, pseudoElement, i, &ctx,
                                     option, &widths[i], &colors[i]);
    for (i = 0; i < 4; ++i) {
        int w;
        int x0;
        int y0;
        int x1;
        int y1;
        int k;
        if (!draw[i]) continue;
        XPainter_setPen(painter, colors[i]);
        w = widths[i];
        if (w < 1) w = 1;
        for (k = 0; k < w; ++k) {
            x0 = r.x;
            y0 = r.y;
            x1 = r.x + r.width - 1;
            y1 = r.y + r.height - 1;
            switch (i) {
            case 0: /* 左 */
                x0 = x1 = r.x + k;
                break;
            case 1: /* 上 */
                y0 = y1 = r.y + k;
                break;
            case 2: /* 右 */
                x0 = x1 = r.x + r.width - 1 - k;
                break;
            default: /* 下 */
                y0 = y1 = r.y + r.height - 1 - k;
                break;
            }
            XPainter_drawLine(painter, x0, y0, x1, y1);
            drewAny = true;
        }
    }
    /* 无背景也无可见边框：视为「无 native 边框可画」，交回调用侧落
     * 底层（对齐 Qt `!subRule.hasNativeBorder() ? drawRule : baseStyle()`
     * 的二选一，qstylesheetstyle.cpp:4106-4117——不会出现「样式画了
     * 一半又叠底层」的双绘）。 */
    return drewAny;
}

/** @brief 表头段标签矩形（把 :section 的 padding/border 内缩，对标 Qt
 *         SE_HeaderLabel 的 `subRule.contentsRect(opt->rect)`，
 *         qstylesheetstyle.cpp:6262-6281）。
 *
 *  Qt 的 contentsRect = 原矩形 − margin − 四边边框 − padding
 *  （qstylesheetstyle.cpp:1124-1134 paddingRect/contentsRect）。表头段
 *  无 margin 声明路径（margin 对段无意义），故此处只减边框 + padding。
 *
 *  @return 内缩后的文本矩形；无 :section 规则时返回原矩形。 */
static XRect xsssHdr_labelRect(XStyleSheetStyle* self,
                               const XStyleOption* option,
                               XPainter* painter, const XWidget* widget,
                               const char* pseudoElement,
                               uint32_t extraPseudos)
{
    const XObject* obj = (const XObject*)widget;
    XCssLengthContext ctx;
    XRect r;
    int pad[4];
    int i;
    if (!self || !option || !painter || !widget) return option->m_rect;
    r = option->m_rect;
    if (self->m_sheet.m_ruleCount == 0) return r;
    /* 存在性闸（无 :section 规则时不内缩，保持旧行为）；各属性取值走
     * 声明级级联 xsssHdr_declText——`:last` 只覆盖 border-right 时
     * padding/border-bottom 仍取自 `::section`。 */
    if (!xsss_widgetRule(self, obj, option->m_state, extraPseudos,
                         pseudoElement))
        return r;
    ctx = xsss_lengthContext(painter, &option->m_rect);
    /* 边框内缩：逐边取 width（与 xsssHdr_drawSection 同源函数保证一致）。 */
    for (i = 0; i < 4; ++i) {
        int w = 0;
        uint32_t c = 0;
        if (!xsssHdr_sideBorder(self, obj, option->m_state, extraPseudos,
                                pseudoElement, i, &ctx, option, &w, &c))
            continue;
        if (i == 0) { r.x += w; r.width -= w; }
        else if (i == 1) { r.y += w; r.height -= w; }
        else if (i == 2) { r.width -= w; }
        else { r.height -= w; }
    }
    /* padding：**:section 伪元素的声明**为数据源（对齐 Qt
     * SE_HeaderLabel 取 subRule.contentsRect 而非控件级规则，见
     * qstylesheetstyle.cpp:6263-6265）。简写多值按 CSS 盒序展开
     * （xsss_boxExpand），单侧 padding-* 按级联键覆盖（同 xsss_padding
     * 共用 xsss_paddingResolve，声明级级联）。 */
    xsss_paddingResolve(self, obj, option->m_state, extraPseudos,
                        pseudoElement, true, &ctx, pad);
    r.x += pad[0];
    r.y += pad[1];
    r.width -= pad[0] + pad[2];
    r.height -= pad[1] + pad[3];
    if (r.width < 1) r.width = 1;
    if (r.height < 1) r.height = 1;
    return r;
}

/** @brief 表头段字体（:section 的 font-weight/font-size 等；对标 Qt
 *         CE_HeaderLabel 的 `p->setFont(subRule.font.resolve(...))`，
 *         qstylesheetstyle.cpp:4142-4146），并把文本色落 option。
 *
 *  字形只在本段绘制期间生效：调用侧必须在绘制后 XPainter_restore
 *  （或等价重设）——字体是画家级状态。
 *
 *  @param inOutOption 输入原始选项；输出 textColor 覆盖（0=不改）。
 *  @return 有字体改动返回 true（调用侧负责恢复画家属性的时机）。 */
static bool xsssHdr_applyLabelFont(XStyleSheetStyle* self,
                                   const XStyleOption* option,
                                   XPainter* painter, const XWidget* widget,
                                   const char* pseudoElement,
                                   uint32_t extraPseudos,
                                   uint32_t* outTextColor)
{
    const XObject* obj = (const XObject*)widget;
    XsssFontDecl fontDecls[5];
    char buf[256];
    const char* text;
    XFont font;
    XCssLengthContext ctx;
    XString* famOrig;
    bool changed = false;
    if (!self || !option || !painter || !widget) return false;
    if (self->m_sheet.m_ruleCount == 0) return false;
    /* 存在性闸；取值走声明级级联（xsssHdr_declText）：`:last` 只覆盖
     * border-right 时 color/font-weight 仍取自 `::section`。 */
    if (!xsss_widgetRule(self, obj, option->m_state, extraPseudos,
                         pseudoElement))
        return false;
    /* 文本色：Qt CE_HeaderLabel 走 `subRule.configurePalette(&hdr.palette,
     * ButtonText, Button)`（qstylesheetstyle.cpp:4141）——即 `color`
     * 声明覆盖 ButtonText。 */
    if (outTextColor) {
        text = xsssHdr_declText(self, obj, option->m_state, extraPseudos,
                                pseudoElement, XCssProperty_Color, buf,
                                sizeof(buf));
        if (text && *text) {
            uint32_t c = 0;
            if (XCssParseColor(text, &c)) *outTextColor = c;
        }
    }
    /* 字体：与 xsss_applyFont 同口径（含 font 简写 vs 长写的级联键排序），
     * 但数据源是 :section 伪元素声明（非控件级规则）。 */
    {
        const XFont* cur = XPainter_font(painter);
        if (!cur) return false;
        font = *cur;
        ctx = xsss_lengthContext(painter, &option->m_rect);
    }
    famOrig = font.m_family;
    (void)xsss_fontDeclsCollect(self, obj, option->m_state, extraPseudos,
                                pseudoElement, true, fontDecls);
    if (xsss_fontDeclsApply(&font, &ctx, fontDecls, 5)) changed = true;
    if (changed) XPainter_setFont(painter, &font);
    /* 家族串所有权：同 xsss_applyFont 尾部注释（画家已深拷贝接管，
     * 自建非驻留串在此释放；共享串不得删）。 */
    if (font.m_family != famOrig && !XFont_isSharedFamily(font.m_family))
        XClassDelete((XClass*)font.m_family);
    return changed;
}

/** @brief 是否存在可用的 `::section` 规则（标签趟的命中判定）。 */
static bool xsssHdr_hasSectionRule(XStyleSheetStyle* self,
                                   const XStyleOption* option,
                                   const XWidget* widget,
                                   const char* pseudoElement,
                                   uint32_t extraPseudos)
{
    if (!self || !option || !widget) return false;
    if (self->m_sheet.m_ruleCount == 0) return false;
    return xsss_widgetRule(self, (const XObject*)widget, option->m_state,
                           extraPseudos, pseudoElement) != NULL;
}

/** @brief 表头段绘制总入口（由 VXStyleSheetStyle_drawControl 的
 *         CE_HeaderSection / CE_HeaderLabel 分支调用）。
 *
 *  契约：命中 `::section` 规则时返回 true（调用侧不再落底层样式）；
 *  返回 false 表示无 :section 规则，调用侧按原样回退底层样式（行为
 *  与修复前逐字节一致）。
 *
 *  ce 分两趟（对齐 Qt CE_Header 依次绘制 CE_HeaderSection 再
 *  CE_HeaderLabel，qcommonstyle.cpp:2196-2206；两趟共用同一 subRule）：
 *  - `XStyleCE_HeaderSection`：只画背景 + 四边边框；
 *  - `XStyleCE_HeaderLabel`：只画标签（字体/padding/颜色）。
 *  分趟而非一趟通吃，是为了让「只画标签」的调用方（如
 *  XCommonStyle::xcs_drawHeader 先 Section 后 Label）不会重复叠加。
 *
 *  伪元素名与段位置从 option 取得：`m_optionType ==
 *  XStyleOptionType_Header` 的选项读其 m_section/m_position；否则按
 *  单段（OnlyOneSection）处理——对齐 Qt QTableCornerButton::paintEvent
 *  的 `position = OnlyOneSection`（qtableview.cpp:568）。 */
static bool xsssHdr_drawSectionHeader(XStyleSheetStyle* self,
                                      int ce,
                                      const XStyleOption* option,
                                      XPainter* painter,
                                      const XWidget* widget)
{
    const XStyleOptionHeader* hdr = NULL;
    /* 〔2026-11-21 根修：对象切片〕原为 `XStyleOption opt; ... opt = *option;`
     * ——基类 872 B 接 928 B 的 XStyleOptionHeader ⇒ 派生字段（m_position /
     * m_textElideMode / m_sortIndicator …）全丢。本函数自身在切片**之前**
     * 就读了 hdr->m_position（用的还是原指针，侥幸没错），但切片后转发给
     * xsssHdr_drawSection/drawLabel 的 `opt` 仍带 m_optionType=Header ⇒
     * 下游按 Header 强转再读派生字段即越界。改整份拷贝。 */
    XStyleOptionAny optAny;
    XStyleOption* opt = &optAny.m_base;
    XRect labelRect;
    uint32_t extraPseudos;
    uint32_t textColor = 0;
    int textW;
    int textH;
    if (!self || !option || !painter || !widget) return false;
    if (self->m_sheet.m_ruleCount == 0) return false;
    if (option->m_optionType == XStyleOptionType_Header)
        hdr = (const XStyleOptionHeader*)option;
    /* 位置伪类位与 CE_Header→Section/Label 补分派的存在性判定同源
     * （见 xsssHdr_optionPositionPseudos 注释）。 */
    extraPseudos = xsssHdr_optionPositionPseudos(option);
    XStyleOption_copyAny(&optAny, option);
    if (ce == XStyleCE_HeaderSection) {
        /* 段 chrome：背景 + 四边边框。 */
        return xsssHdr_drawSection(self, opt, painter, widget, "section",
                                   extraPseudos);
    }
    /* 标签：字体 + 颜色 + padding 内缩 + 居中文本（Qt CE_HeaderLabel）。
     * 规则不存在时返回 false（调用侧回底层，同修复前）。 */
    if (!xsssHdr_hasSectionRule(self, option, widget, "section",
                                extraPseudos))
        return false;
    labelRect = xsssHdr_labelRect(self, option, painter, widget, "section",
                                  extraPseudos);
    if (!XPainter_save(painter)) return false;
    (void)xsssHdr_applyLabelFont(self, option, painter, widget, "section",
                                 extraPseudos, &textColor);
    if (textColor) opt->m_textColor = textColor;
    if (option->m_text && option->m_text[0]) {
        char elideBuf[256];
        const char* shown = option->m_text;
        int elideMode = (int)XAbstractItemViewTextElideMode_ElideRight;
        textW = XPainter_textWidth(XPainter_font(painter), option->m_text);
        textH = XPainter_textHeight(XPainter_font(painter));
        if (textH < 14) textH = 14;
        if (!opt->m_textColor) {
#if XPALETTE_ON
            XColor c = XPalette_color((XPalette*)&option->m_palette,
                                      XPaletteColorGroup_Current,
                                      XPaletteColorRole_ButtonText);
            opt->m_textColor = XColor_rgba(&c);
#endif
            if (!opt->m_textColor) opt->m_textColor = 0xFF000000u;
        }
        /* [Qt 6.8 对齐 2026-11-10] 放不下时**省略号收口**，绝不整段
         * 不画（Qt 6.8 QCommonStyle::drawControl(CE_HeaderLabel) 用
         * QFontMetrics::elidedText 后仍绘制，qcommonstyle.cpp:1694-1699：
         * 文本永远有输出，只是尾部带 "…"）。
         *
         * [原缺陷] 旧实现是「超宽整段不画」⇒ 表头文字**空白**：客户端
         * 历史页 16 列里 4 列（输出频率(Hz)/搅拌转速(rpm)/浊度1(NTU)/
         * 浊度2(NTU)）因 ::section 的 padding 6px 8px + border-right 1px
         * 把可用宽压到 93/103/83/83，而文字宽 94/105/85/85 → 差 1~2px
         * 就整列空白。Qt 语义下这 4 列应显示为「输出频率(H…」这类省略号
         * 形态，与表格单元格的 elide 口径一致。
         *
         * 可用宽 = labelRect.width（= 段宽 − padding − border，
         * 与 Qt SE_HeaderLabel 的 contentsRect 同源，见
         * xsssHdr_labelRect 注释）。 */
        /* 省略模式取自表头选项（框架规范枚举，编号与视图/单元格同源，
         * 见 XStyleOptionHeader::m_textElideMode 与
         * XAbstractItemView_elidedText）。 */
        if (hdr) {
            int m = (int)hdr->m_textElideMode;
            if (m >= (int)XAbstractItemViewTextElideMode_ElideLeft &&
                m <= (int)XAbstractItemViewTextElideMode_ElideNone)
                elideMode = m;
        }
        if (textW > labelRect.width) {
            shown = XCommonStyle_elideText(elideBuf, (int)sizeof(elideBuf),
                                           option->m_text, elideMode,
                                           labelRect.width,
                                           XPainter_font(painter));
            textW = XPainter_textWidth(XPainter_font(painter), shown);
        }
        /* [L5257 2026-11-30] 标签文本对齐消费：Qt 的 QSS 分支把
         * CE_HeaderLabel 原样转发底层样式（qstylesheetstyle.cpp:
         * 4122-4152）⇒ 排版语义与 xcs_drawHeaderLabel 同一——按
         * XStyleOptionHeader::m_textAlignment 对齐（QHeaderView::
         * initStyleOption 下发，qheaderview.cpp:2887-2891；非表头选项
         * 或 0 位 ⇒ AlignCenter 保持既有口径）。 */
        {
            int ta = hdr ? (int)hdr->m_textAlignment : 0;
            XSize tsz;
            XRect tr;
            if ((ta & XAlignment_HorizontalMask) == 0)
                ta |= (int)XAlignment_HCenter;
            if ((ta & XAlignment_VerticalMask) == 0)
                ta |= (int)XAlignment_VCenter;
            XSize_init(&tsz, textW, textH);
            tr = XStyle_alignedRect(0, ta, &tsz, &labelRect);
            XPainter_drawText(painter, tr.x, tr.y + textH - 4,
                              shown, opt->m_textColor);
        }
    }
    XPainter_restore(painter);
    return true;
}

/* ==================== ===== HDR 新增区 结束 ==================== */

/* ==================== ===== G4 新增区 开始（lane-palette-text 线专属，
 * 其他线勿动） ==================== */

/* ---- G4 ① 扩展取色链：XCssParseColor → palette(角色) → 渐变 ----
 *
 * 【渐变消费衔接点（交付 A 线=image-box 线）】本线已把渐变值解析为
 * 类型化 XCssGradient 并送达调用侧；栅格化消费（XImage 缓存绘制，
 * 性能红线=装饰尺寸变化才重栅格化）是 A 线名下职责。A 线并入时的
 * 唯一接线点：xsss_applyBackground（A 线名下函数）内
 * 「if (!XCssParseColor(text, &color)) return;」改调
 * xsss4_resolveColorValue(text, option, &color, &isGradient, &g)，
 * isGradient==true 分支按 (尺寸,值) 单槽缓存把 g 栅格化后填充 boxRect。
 * 同 TU 内 static 函数直接可见，无需头文件改动。A 线并入前该值维持
 * 原行为（未识别→不绘制），零回归。 */

/** @brief palette 角色取色（角色枚举 → ARGB；0=取色无效）。
 *
 *  调色板两源序：选项调色板 option->m_palette（XStyleOption.h:611
 *  「按需填充」；控件级 prep 位点已按 XWidget_palette 折入应用级，
 *  如 XRubberBand.c:65 opt.m_palette = XWidget_palette(...)）→ 应用
 *  调色板 XGuiApplication_palette()（对标 QGuiApplication::palette
 *  兜底）。组口径与既有 xcs_color（XCommonStyle.c:144）一致取
 *  Current（读写映射 Active）。XPALETTE_ON=0 时恒 0（解析侧
 *  XCssParsePaletteRole 同门控恒 false，本函数成死分支仍保编译）。 */
static uint32_t xsss4_paletteRoleColor(const XStyleOption* option, int role)
{
#if XPALETTE_ON
    XColor c;
    uint32_t argb;
    if (!option) return 0;
    c = XPalette_color((XPalette*)&option->m_palette,
                       XPaletteColorGroup_Current, (XPaletteColorRole)role);
    argb = XColor_rgba(&c);
    if (argb != 0) return argb;
#if XGUIAPPLICATION_ON
    /* 选项未携带调色板（按需填充未覆盖的 prep 位点）→ 应用级回落。 */
    {
        XPalette app = XGuiApplication_palette();
        c = XPalette_color(&app, XPaletteColorGroup_Current,
                           (XPaletteColorRole)role);
        argb = XColor_rgba(&c);
        if (argb != 0) return argb;
    }
#endif /* XGUIAPPLICATION_ON */
    return 0;
#else
    (void)option;
    (void)role;
    return 0;
#endif /* XPALETTE_ON */
}

/** @brief 扩展取色链（XCssParseColor 消费侧扩展点）。
 *
 *  对标 Qt 6.8.3 qcssparser.cpp parseColorValue 的 PlainColor→Palette
 *  →Gradient 三态序，整串受理不留半截值：
 *  - XCssParseColor 命中 → 纯色 *outColor；
 *  - palette(角色名) 命中 → 经 xsss4_paletteRoleColor 解析为纯色；
 *    两源调色板均取色无效（NoRole/未填充，rgba()==0）按未命中处理；
 *  - 渐变函数整串解析命中 → *outGradient 且 *outIsGradient=true
 *    （值送达语义，栅格化消费衔接点见本区头注）。
 *  全未命中返回 false 且不写任何输出（同 XCssParseColor 族口径）。 */
static bool xsss4_resolveColorValue(const char* value,
                                    const XStyleOption* option,
                                    uint32_t* outColor, bool* outIsGradient,
                                    XCssGradient* outGradient)
{
    uint32_t color = 0;
    int role = 0;
    XCssGradient gradient;
    if (!value || !*value || !outColor || !outIsGradient || !outGradient)
        return false;
    if (XCssParseColor(value, &color)) {
        *outColor = color;
        *outIsGradient = false;
        return true;
    }
    if (XCssParsePaletteRole(value, &role)) {
        color = xsss4_paletteRoleColor(option, role);
        if (color == 0) return false;
        *outColor = color;
        *outIsGradient = false;
        return true;
    }
    if (XCssParseGradient(value, &gradient)) {
        *outGradient = gradient;
        *outIsGradient = true;
        return true;
    }
    return false;
}

/* ---- G4 ② 文本属性消费 ---- */

/** @brief font-variant 应用（normal/small-caps → 大小写旗标；对标
 *         setTextVariantFromValue → QFont::setCapitalization）。
 *
 *  能力边界：XFont.m_capitalization 当前渲染链零消费（全库引用仅
 *  XFont.c/.h 的存储/拷贝/比较，Src/XData/XFont/ 之外无读者，字形
 *  绘制管线 XPainter.c painterDrawCodepoint 无大小写分支）——旗标
 *  按 Qt 口径落画家字体，可见效果待字体渲染器支持，登记 XGui.md
 *  不硬造。 */
static bool xsss4_applyFontVariant(XFont* font, const char* text)
{
    if (!font || !text) return false;
    if (XStrcasecmp(text, "small-caps") == 0) {
        XFont_setCapitalization(font, XFont_SmallCaps);
        return true;
    }
    if (XStrcasecmp(text, "normal") == 0) {
        XFont_setCapitalization(font, XFont_MixedCase);
        return true;
    }
    return false;
}

/** @brief letter-spacing / word-spacing 长度值应用（common）。
 *
 *  对标 setLetterSpacingFromValue / setWordSpacingFromValue：normal
 *  → 间距清零；<length> → 绝对像素间距（px 直取、pt 经 xsss_ptToPx、
 *  em/ex 按画家字号参考——与 xsss_applyFontSize 同参考系；% 非 CSS
 *  间距语法，拒绝）。XFont 间距为绝对像素口径（XFont_SpacingType，
 *  无 word 间距类型字段）。能力边界：m_letterSpacing/m_wordSpacing
 *  两字段渲染链零消费（XPainter 字形 advance 链
 *  painterDrawCodepoint/painterDrawTextRun 无间距钩点）——值落盘、
 *  可见效果登记 XGui.md。 */
static bool xsss4_applySpacingLength(XFont* font, const char* text,
                                     const XCssLengthContext* ctx,
                                     bool isLetter)
{
    XCssLength len;
    float px;
    if (!font || !text || !*text) return false;
    if (XStrcasecmp(text, "normal") == 0) {
        if (isLetter) {
            XFont_setLetterSpacingType(font, XFont_AbsoluteSpacing);
            XFont_setLetterSpacing(font, 0.0f);
        } else {
            XFont_setWordSpacing(font, 0.0f);
        }
        return true;
    }
    if (!XCssParseLengthEx(text, &len)) return false;
    switch (len.m_unit) {
    case XCssLengthUnit_Px:
        px = (float)len.m_value;
        break;
    case XCssLengthUnit_Pt:
        px = (float)xsss_ptToPx(len.m_value);
        break;
    case XCssLengthUnit_Em:
    case XCssLengthUnit_Ex:
        if (!ctx || ctx->fontPixelSize <= 0) return false;
        px = (float)(len.m_value * (double)ctx->fontPixelSize);
        if (len.m_unit == XCssLengthUnit_Ex) px /= 2.0f;
        break;
    default:
        return false;
    }
    if (isLetter) {
        XFont_setLetterSpacingType(font, XFont_AbsoluteSpacing);
        XFont_setLetterSpacing(font, px);
    } else {
        XFont_setWordSpacing(font, px);
    }
    return true;
}

/** @brief text-transform 模式（对标 qcssparser 值域四关键字：
 *         uppercase/lowercase/capitalize/none；未知值忽略）。 */
typedef enum XCssTextTransform
{
    XCssTextTransform_None = 0,   /**< none：不变换（MixedCase）。 */
    XCssTextTransform_Upper,      /**< uppercase：全大写。 */
    XCssTextTransform_Lower,      /**< lowercase：全小写。 */
    XCssTextTransform_Capitalize  /**< capitalize：词首大写。 */
} XCssTextTransform;

/** @brief text-transform 值关键字 → 模式。 */
static bool xsss4_textTransformMode(const char* text, XCssTextTransform* out)
{
    if (!text || !out) return false;
    if (XStrcasecmp(text, "uppercase") == 0) {
        *out = XCssTextTransform_Upper;
        return true;
    }
    if (XStrcasecmp(text, "lowercase") == 0) {
        *out = XCssTextTransform_Lower;
        return true;
    }
    if (XStrcasecmp(text, "capitalize") == 0) {
        *out = XCssTextTransform_Capitalize;
        return true;
    }
    if (XStrcasecmp(text, "none") == 0) {
        *out = XCssTextTransform_None;
        return true;
    }
    return false;
}

/** @brief 变换文本暂存环（进程级单例；绘制主线程顺序消费）。
 *
 *  option->m_text 为借用指针（XStyleOption.h:614）不可就地改写，而
 *  变换结果须存活到源样式绘制返回之后——落环不落单发堆（免逐帧分
 *  配、免所有权移交）。环深 4 覆盖同帧嵌套分派（实践深度 ≤2，如组
 *  合框弹层）；更深嵌套同帧并存 >4 份变换文本时最早槽被回收复用
 *  （能力边界，登记 XGui.md）。LSan 口径：BSS 静态对象退出时仍可达，
 *  不计漏。 */
static const char* xsss4_transformScratch(const char* utf8, size_t len)
{
    static XString ring[4];
    static int slot = 0;
    static bool seeded = false;
    if (!seeded) {
        int i;
        for (i = 0; i < 4; ++i) XString_init(&ring[i]);
        seeded = true;
    }
    slot = (slot + 1) & 3;
    if (!XString_assign_with_length_utf8(&ring[slot], utf8, len))
        return NULL;
    return XString_toUtf8(&ring[slot]);
}

/** @brief UTF-8 文本 text-transform（码点级映射；失败返回 NULL）。
 *
 *  通道：XChar_fromUtf8Stream 解码 → 逐单元映射 → XChar_toUtf8Stream
 *  回编码（代理对双向安全：XChar.c:905-911 解码侧、:927-938 编码侧
 *  实证）。口径：
 *  - 大小写映射逐单元（QChar::toUpper/toLower 对齐），无 QString
 *    toUpper 的 1:N 膨胀（ß→SS 类），输出字节数不膨胀 → 绘制端字节
 *    宽度计量（XCommonStyle textW=XStrlen(m_text)）无位移副作用；
 *  - 增补平面（代理对单元）无单单元映射，原样保留（登记 XGui.md）；
 *  - capitalize 空白分词近似（XChar_isSpace，含 U+00A0/U+3000）：
 *    词首单元大写、其余不动（QFont::Capitalize 文档口径「每词首字
 *    母大写」；Qt 用 Unicode 分词，此处为登记近似）。 */
static const char* xsss4_transformUtf8(const char* src,
                                       XCssTextTransform mode)
{
    size_t len;
    XChar* chs = NULL;
    int64_t count;
    int64_t i;
    int64_t bytes;
    char* out;
    const char* result;
    bool atWordStart = true;
    if (!src) return NULL;
    len = XStrlen(src);
    if (len == 0) return NULL;
    /* 容量：XChar 单元数 ≤ UTF-8 字节数（4 字节序列产 2 单元），
     * +1 供终止符（fromUtf8Stream 终止符必须放得下，否则整串拒绝）。 */
    chs = (XChar*)XMalloc_System((len + 1) * sizeof(XChar));
    if (!chs) return NULL;
    count = XChar_fromUtf8Stream((const uint8_t*)src, len, chs, len + 1);
    if (count <= 0) {
        XFree_System(chs);
        return NULL;
    }
    for (i = 0; i < count; ++i) {
        XChar ch = chs[i];
        if (XChar_isHighSurrogate(ch) || XChar_isLowSurrogate(ch)) {
            atWordStart = false; /* 增补平面占位：不映射、不切词。 */
            continue;
        }
        if (mode == XCssTextTransform_Upper) {
            chs[i] = XChar_toUpper(ch);
        } else if (mode == XCssTextTransform_Lower) {
            chs[i] = XChar_toLower(ch);
        } else if (mode == XCssTextTransform_Capitalize) {
            if (XChar_isSpace(ch)) {
                atWordStart = true;
            } else if (atWordStart) {
                chs[i] = XChar_toUpper(ch);
                atWordStart = false;
            }
        }
    }
    bytes = XChar_toUtf8Stream(chs, count, NULL, 0);
    if (bytes < 0) {
        XFree_System(chs);
        return NULL;
    }
    out = (char*)XMalloc_System((size_t)bytes + 1);
    if (!out) {
        XFree_System(chs);
        return NULL;
    }
    if (XChar_toUtf8Stream(chs, count, (uint8_t*)out, (size_t)bytes + 1) <
        0) {
        XFree_System(chs);
        XFree_System(out);
        return NULL;
    }
    XFree_System(chs);
    result = xsss4_transformScratch(out, (size_t)bytes);
    XFree_System(out);
    return result;
}

/** @brief 应用 text-transform（绘制前：变换 option 文本副本）。
 *
 *  纯字符串变换（任务口径），消费面=option->m_text 通道：底层样式
 *  绘制按钮标签/页签/复选框/表项等文本均读该字段（XCommonStyle.c
 *  :544/:594/:1578 等）。不接入面（登记 XGui.md）：
 *  - drawComplexControl 复杂控件路径（与 m_textColor 同口径——切片
 *    拷贝风险，见该函数注释）；
 *  - 尺寸提示链 sizeFromContents（Qt 经 QFontMetrics 感知
 *    capitalization，本库尺寸链不感知变换——紧布局下变换文本可能
 *    溢出原生尺寸，登记为已知偏差）；
 *  - 行编辑/文本编辑等控件自绘文本不经 option->m_text 通道。 */
static void xsss_applyTextTransform(XStyleSheetStyle* self,
                                    const XObject* obj,
                                    XStyleOption* option)
{
    const XCssDeclaration* d;
    XCssTextTransform mode;
    char buf[256];
    const char* text;
    const char* transformed;
    if (!self || !option) return;
    if (self->m_sheet.m_ruleCount == 0) return;
    if (!option->m_text || !option->m_text[0]) return;
    d = xsss_lookup(self, obj, option->m_state,
                    XCssProperty_TextTransform);
    if (!d || !d->m_value) return;
    text = xsss_declText(d, buf, sizeof(buf));
    if (!text || !*text) return;
    if (!xsss4_textTransformMode(text, &mode)) return;
    if (mode == XCssTextTransform_None) return;
    transformed = xsss4_transformUtf8(option->m_text, mode);
    if (!transformed) return;
    option->m_text = transformed;
}

/* ==================== ===== G4 新增区 结束 ==================== */

/* ==================== ===== G3 新增区 开始（lane-image-box 线专属，
   其他线勿碰；背景图像/渐变栅格化/border-image 九宫格/outline 族/
   image-icon 属性消费辅助函数集中于此） ==================== */

/** @brief 图像装载单槽缓存。
 *
 *  键=url 路径内容等值（性能红线：禁止每帧装载磁盘图像——命中同键
 *  直接复用 XImage；装载失败也记账（m_failed），避免失败路径逐帧重
 *  试磁盘）。槽内 XImage 懒创建、进程期持有（内容键控，样式表更换
 *  后同键图像内容恒等，无需失效钩子；静态可达不被 LSan 计泄漏，同
 *  单例语义）。绘制管线单线程（主线程渲染），无锁。 */
typedef struct XSSS3ImageSlot
{
    bool m_keySet;      /**< m_key 是否有效。 */
    bool m_failed;      /**< 当前键上次装载失败（负缓存）。 */
    char m_key[XSSS3_URL_CAP]; /**< 缓存键（url 路径）。 */
    XImage* m_image;    /**< 缓存图像（槽拥有；懒创建）。 */
} XSSS3ImageSlot;

/** @brief 渐变栅格化单槽缓存：键=(盒宽, 盒高, 声明值文本)。
 *
 *  性能红线：装饰尺寸变化才重栅格化——尺寸或值文本任一变化即换键
 *  重算，命中则零重算直接 drawImage（对标 QStyleSheetStyle 装饰缓
 *  存的单槽近似；多控件同值同尺寸共享同一栅格图，内容等值故正确）。 */
typedef struct XSSS3GradSlot
{
    bool m_valid;       /**< 槽内容是否有效。 */
    int m_width;        /**< 缓存栅格宽。 */
    int m_height;       /**< 缓存栅格高。 */
    char m_key[256];    /**< 缓存键（声明值文本，超长截断仅损命中率）。 */
    XImage* m_image;    /**< 缓存栅格（槽拥有；懒创建，ARGB32 预乘）。 */
} XSSS3GradSlot;

static XSSS3ImageSlot xg3_bgImageSlot;    /**< background-image / background:url(...)。 */
static XSSS3ImageSlot xg3_borderImageSlot; /**< border-image。 */
static XSSS3ImageSlot xg3_iconImageSlot;  /**< image:/icon: 属性。 */
static XSSS3GradSlot xg3_gradSlot;        /**< 渐变栅格。 */

/** @brief 铺贴模式（对标 qcssparser TileMode：1=stretch 2=repeat
 *         3=round；0=未给出）。 */
#define XSSS3_TILE_STRETCH 1
#define XSSS3_TILE_REPEAT 2
#define XSSS3_TILE_ROUND 3

/** @brief 有界串拷贝（NUL 收尾；超长截断——仅损缓存命中率不损正确）。 */
static void xg3_keyCopy(char* dst, size_t cap, const char* src)
{
    size_t i = 0;
    if (!dst || cap == 0) return;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

/** @brief 大小写不敏感前缀匹配（无 libc；url( 外壳识别用）。 */
static bool xg3_istartsWith(const char* p, const char* prefix)
{
    size_t i;
    if (!p || !prefix) return false;
    for (i = 0; prefix[i]; ++i) {
        char a = p[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (a != prefix[i]) return false;
    }
    return true;
}

/** @brief 就地切出 url(...) 段：把配对 ')' 改写为 NUL，*restOut 指向
 *         其后（供后续切片/关键字 token 解析）。
 *
 *  @return text 以 url( 开头（大小写不敏感）且找到配对括号返回 true；
 *          路径含 ')' 不支持（CSS 引号语法内括号场景，登记不支持）。 */
static bool xg3_splitUrlToken(char* text, char** restOut)
{
    char* p = text;
    if (!text || !restOut) return false;
    while (*p && XIsSpace((unsigned char)*p)) ++p;
    if (!xg3_istartsWith(p, "url(")) return false;
    p += 4;
    while (*p && *p != ')') ++p;
    if (*p != ')') return false;
    *p = '\0';
    *restOut = p + 1;
    return true;
}

/** @brief 切分后的 url token 路径提取：xg3_splitUrlToken 已把配对
 *         ')' 改写为 NUL，而 XCssParseUrlPath 要求末字符为 ')'——
 *         此处临时还原该字符并把串终止在切分点，按完整 url(...)
 *         外壳复用解析器（剥引号/收空白/超长整体拒绝同其合同），
 *         解析完成后复原切分态（rest token 消费方不受扰）。
 *
 *  @param buf 就地切分后的声明缓冲（切分点前为 url token 区）。
 *  @param split 切分点（原 ')' 的下一槽位，即 rest 首地址）。
 *  @return 解析成功且路径写入 url 返回 true；外壳残缺/路径超长
 *          返回 false（不截断）。 */
static bool xg3_urlPathFromSplit(char* buf, char* split, char* url,
                                 size_t cap)
{
    char saved;
    bool ok;
    if (!buf || !split || split <= buf) return false;
    saved = *split;   /* 暂存 rest 首 token 首字符。 */
    *split = '\0';    /* 串终止在切分点（暂掩 rest）。 */
    split[-1] = ')';  /* 还原 url( 外壳右括号。 */
    ok = XCssParseUrlPath(buf, url, cap);
    split[-1] = '\0'; /* 复原切分态。 */
    *split = saved;
    return ok;
}

/** @brief 图像槽取图：键命中直返（负缓存命中返 NULL）；换键重装载。 */
static const XImage* xg3_slotImage(XSSS3ImageSlot* slot, const char* url)
{
    if (!slot || !url || !*url) return NULL;
    if (!slot->m_image) {
        slot->m_image = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (!slot->m_image) return NULL;
    }
    if (slot->m_keySet && XStrcmp(slot->m_key, url) == 0)
        return slot->m_failed ? NULL : slot->m_image;
    /* 换键：重装载（失败置负缓存，免逐帧重试磁盘——性能红线）。 */
    if (!XImage_load_2(slot->m_image, url, NULL) ||
        XImage_isNull(slot->m_image)) {
        slot->m_failed = true;
    } else {
        slot->m_failed = false;
    }
    slot->m_keySet = true;
    xg3_keyCopy(slot->m_key, sizeof(slot->m_key), url);
    return slot->m_failed ? NULL : slot->m_image;
}

/** @brief 当前 (对象,状态) 的级联最高权重规则（镜像 xsss_lookup 的
 *         裁决口径；供按名取声明——opacity/icon-size 等无名表属性走
 *         声明原名扫描）。统一收口控件身份规则表（旧版镜像
 *         rcache_get/put 的 sel/weight 读后即弃，随之消除）。 */
static const XCssStyleRule* xg3_winningRule(XStyleSheetStyle* self,
                                            const XObject* obj,
                                            uint32_t state)
{
    return xsss_widgetRule(self, obj, state, 0, NULL);
}

/** @brief 按声明原名（大小写不敏感）取值文本（无名表属性消费口：
 *         解析器对未识别属性恒存原名配 Unknown，见
 *         XCssStyleSheet.c 声明追加注释）。
 *
 *  @return 命中返回声明值文本（buf 内）；未命中返回 NULL。同规则内
 *          取首个命中声明（级联裁决已由 winningRule 完成）。 */
static const char* xg3_declTextByName(const XCssStyleRule* rule,
                                      const char* name, char* buf,
                                      size_t cap)
{
    int i;
    if (!rule || !name || !buf || cap < 4) return NULL;
    for (i = 0; i < rule->m_declarationCount; ++i) {
        const XCssDeclaration* d = &rule->m_declarations[i];
        const char* nm = d->m_propertyName ? XString_toUtf8(d->m_propertyName)
                                           : NULL;
        if (nm && XStrcasecmp(nm, name) == 0)
            return xsss_declText(d, buf, cap);
    }
    return NULL;
}

/** @brief opacity 声明值（0.0~1.0，缺省 1.0）。
 *
 *  定性（Qt 6.8.3 原文）：Qt 的 "opacity" 是 styleHint 名
 *  （SH_ToolTipLabel_Opacity，qstylesheetstyle.cpp knownStyleHints）
 *  ——仅提示 tooltip 窗口整体透明度，不存在元素级绘制透明消费；此处
 *  为 XGui 扩展语义：作用于本线绘制的装饰图像（背景图/渐变/九宫格/
 *  image 属性）的 painter 透明度，非元素整体（登记偏离）。 */
static float xg3_opacityOf(XStyleSheetStyle* self, const XObject* obj,
                           uint32_t state)
{
    const XCssStyleRule* rule;
    char buf[64];
    const char* text;
    const char* p;
    double v = 0.0;
    if (!self) return 1.0f;
    rule = xg3_winningRule(self, obj, state);
    if (!rule) return 1.0f;
    text = xg3_declTextByName(rule, "opacity", buf, sizeof(buf));
    if (!text || !*text) return 1.0f;
    p = text;
    if (!xsss_parseDouble(&p, &v)) return 1.0f;
    if (v < 0.0) v = 0.0;
    if (v > 1.0) v = 1.0;
    return (float)v;
}

/** @brief 装饰绘制透明度进入（<1 时设画笔透明度；@return 是否需收尾，
 *         prevOut 带出进入前的画笔透明度供收尾还原）。 */
static bool xg3_opacityBegin(XStyleSheetStyle* self, const XObject* obj,
                             uint32_t state, XPainter* painter,
                             float* prevOut)
{
    float o;
    if (!painter) return false;
    if (prevOut) *prevOut = XPainter_opacity(painter);
    o = xg3_opacityOf(self, obj, state);
    if (o >= 0.999f) return false;
    XPainter_setOpacity(painter, o);
    return true;
}

/** @brief 装饰绘制透明度收尾（还原进入前值；不依赖 save/restore 配对）。 */
static void xg3_opacityEnd(bool active, XPainter* painter, float prev)
{
    if (active && painter) XPainter_setOpacity(painter, prev);
}

/** @brief 渐变参数 t（0~1，pad spread 口径钳位）。
 *
 *  坐标口径（对标 Qt QSS 渐变默认 ObjectBoundingMode——qcssparser
 *  parseBrushValue 的 CoordinateMode 缺省分支）：坐标组按盒宽/高分
 *  轴缩放（椭圆径向与 Qt 光栅引擎的对象包围盒矩阵一致）。
 *  - 线性：点在 (p1→p2) 轴上的投影比；轴退化（零向量）取 0；
 *  - 径向：到圆心的分轴归一化距离；radius≤0 取 1（外停靠色）；
 *  - 锥形：点方位角（度，y 向下屏幕系）减起始角 mod 360 → [0,1)。
 *  spread：XCssValue 合同仅校验不落盘（Qt QSS 缺省 PadSpread），
 *  按钳位实现；reflect/repeat 未实现（登记）。 */
static double xg3_gradientT(const XCssGradient* g, double px, double py,
                            int w, int h)
{
    double t;
    switch (g->m_type) {
    case XCssGradient_Linear: {
        double p1x = g->m_x1 * (double)w;
        double p1y = g->m_y1 * (double)h;
        double dx = (g->m_x2 - g->m_x1) * (double)w;
        double dy = (g->m_y2 - g->m_y1) * (double)h;
        double len2 = dx * dx + dy * dy;
        if (len2 <= 0.0) return 0.0;
        t = ((px - p1x) * dx + (py - p1y) * dy) / len2;
        break;
    }
    case XCssGradient_Radial: {
        double rx = g->m_radius * (double)w;
        double ry = g->m_radius * (double)h;
        double u;
        double v;
        if (rx <= 0.0 || ry <= 0.0) return 1.0;
        u = (px - g->m_cx * (double)w) / rx;
        v = (py - g->m_cy * (double)h) / ry;
        t = sqrt(u * u + v * v);
        break;
    }
    default: { /* XCssGradient_Conical。 */
        double dx = px - g->m_cx * (double)w;
        double dy = py - g->m_cy * (double)h;
        double deg;
        if (dx == 0.0 && dy == 0.0) return 0.0;
        deg = atan2(dy, dx) * (180.0 / 3.14159265358979323846);
        t = fmod(deg - g->m_angle, 360.0) / 360.0;
        if (t < 0.0) t += 1.0;
        break;
    }
    }
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    return t;
}

/** @brief 停靠点插值取直连 ARGB（对标 QGradient::setStops 的按位
 *         置排序 + 区间线性插值；界外取端点停靠色）。 */
static uint32_t xg3_stopColorAt(const XCssGradientStop* stops, int n,
                                double t)
{
    int i;
    if (n <= 0) return 0xFF000000u;
    if (t <= stops[0].m_position) return stops[0].m_color;
    for (i = 1; i < n; ++i) {
        if (t <= stops[i].m_position) {
            double span = stops[i].m_position - stops[i - 1].m_position;
            double f = span > 0.0 ? (t - stops[i - 1].m_position) / span
                                  : 0.0;
            uint32_t c0 = stops[i - 1].m_color;
            uint32_t c1 = stops[i].m_color;
            /* 四通道同式：两侧先转 int 再相减（uint32_t 与 int 相减
             * 按常规算术转换走模 2^32——0-255 回绕成 ~4.29e9，乘 f
             * 截断后 <<24/<<16/<<8 高位叠字节产出杂纹，故 b 通道旧
             * 写法恒对而 a/r/g 渐深即错）。 */
            uint32_t a = (uint32_t)((double)(int)((c0 >> 24) & 0xFFu) +
                                    f * (double)((int)((c1 >> 24) & 0xFFu) -
                                                 (int)((c0 >> 24) & 0xFFu)));
            uint32_t r = (uint32_t)((double)(int)((c0 >> 16) & 0xFFu) +
                                    f * (double)((int)((c1 >> 16) & 0xFFu) -
                                                 (int)((c0 >> 16) & 0xFFu)));
            uint32_t gg = (uint32_t)((double)(int)((c0 >> 8) & 0xFFu) +
                                     f * (double)((int)((c1 >> 8) & 0xFFu) -
                                                  (int)((c0 >> 8) & 0xFFu)));
            uint32_t b = (uint32_t)((double)(int)(c0 & 0xFFu) +
                                    f * (double)((int)(c1 & 0xFFu) -
                                                 (int)(c0 & 0xFFu)));
            return (a << 24) | (r << 16) | (gg << 8) | b;
        }
    }
    return stops[n - 1].m_color;
}

/** @brief 渐变逐像素栅格化（直连 ARGB 插值后预乘写入 ARGB32 预乘
 *         目标；Qt 光栅按预乘插值，直连插值在半透明停靠点处有亚阈值
 *         观感差，登记口径）。 */
static void xg3_gradientFill(const XCssGradient* g, int w, int h,
                             XImage* img)
{
    XCssGradientStop stops[16];
    int n = g->m_stopCount > 16 ? 16 : g->m_stopCount;
    int i;
    int x;
    int y;
    int bpl;
    if (n <= 0) return;
    for (i = 0; i < n; ++i) stops[i] = g->m_stops[i];
    /* 插入排序按位置升序（n≤16；对标 QGradient::setStops 排序语义）。 */
    for (i = 1; i < n; ++i) {
        XCssGradientStop key = stops[i];
        int j = i - 1;
        while (j >= 0 && stops[j].m_position > key.m_position) {
            stops[j + 1] = stops[j];
            --j;
        }
        stops[j + 1] = key;
    }
    bpl = XImage_bytesPerLine(img);
    if (bpl < w * 4) return;
    for (y = 0; y < h; ++y) {
        uint32_t* row = (uint32_t*)(XImage_scanLine(img, y));
        if (!row) return;
        for (x = 0; x < w; ++x) {
            double t = xg3_gradientT(g, (double)x + 0.5, (double)y + 0.5,
                                     w, h);
            uint32_t c = xg3_stopColorAt(stops, n, t);
            uint32_t a = (c >> 24) & 0xFFu;
            uint32_t r = (c >> 16) & 0xFFu;
            uint32_t gg = (c >> 8) & 0xFFu;
            uint32_t b = c & 0xFFu;
            if (a < 0xFFu) { /* 预乘（(v*a+127)/255 舍入）。 */
                r = (r * a + 127u) / 255u;
                gg = (gg * a + 127u) / 255u;
                b = (b * a + 127u) / 255u;
            }
            row[x] = (a << 24) | (r << 16) | (gg << 8) | b;
        }
    }
}

/** @brief 渐变栅格取图（单槽缓存：键=(宽,高,值文本)；换键重算）。 */
static const XImage* xg3_gradientImage(const XCssGradient* g, int w, int h,
                                       const char* keyText)
{
    XSSS3GradSlot* slot = &xg3_gradSlot;
    if (!g || w < 1 || h < 1) return NULL;
    if (slot->m_valid && slot->m_width == w && slot->m_height == h &&
        slot->m_image && XStrcmp(slot->m_key, keyText) == 0)
        return slot->m_image;
    if (!slot->m_image) {
        slot->m_image = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (!slot->m_image) return NULL;
    }
    if (!XImage_reinit_ex(slot->m_image, w, h,
                          XImageFormat_ARGB32_Premultiplied))
        return NULL;
    xg3_gradientFill(g, w, h, slot->m_image);
    slot->m_valid = true;
    slot->m_width = w;
    slot->m_height = h;
    xg3_keyCopy(slot->m_key, sizeof(slot->m_key), keyText);
    return slot->m_image;
}

/** @brief 渐变背景绘制入口（栅格化到盒尺寸后整幅绘制；pad 口径下
 *         与画刷填充等价）。 */
static void xg3_drawGradient(XStyleSheetStyle* self, const XObject* obj,
                             const XStyleOption* option, XPainter* painter,
                             const XRect* boxRect, const XCssGradient* grad,
                             const char* keyText)
{
    XRect r;
    const XImage* img;
    bool opSaved;
    float opPrev = 1.0f;
    if (!self || !option || !painter || !grad || !keyText) return;
    r = boxRect ? *boxRect : option->m_rect;
    if (r.width < 1 || r.height < 1) return;
    img = xg3_gradientImage(grad, r.width, r.height, keyText);
    if (!img) return;
    opSaved = xg3_opacityBegin(self, obj, option->m_state, painter,
                               &opPrev);
    XPainter_drawImage(painter, img, r.x, r.y);
    xg3_opacityEnd(opSaved, painter, opPrev);
}

/** @brief 边框宽查询（镜像 xg3_borderDrawImpl 宽度口径：BorderWidth
 *         声明回落 Border 简写，逐 token 取首个可解析长度）。 */
static int xg3_borderWidthPx(XStyleSheetStyle* self, const XObject* obj,
                             uint32_t state, const XCssLengthContext* ctx)
{
    const XCssDeclaration* bw;
    char buf[256];
    const char* text;
    int width = 0;
    if (!self || !ctx) return 0;
    bw = xsss_lookup(self, obj, state, XCssProperty_BorderWidth);
    if (!bw) bw = xsss_lookup(self, obj, state, XCssProperty_Border);
    if (!bw || !bw->m_value) return 0;
    text = xsss_declText(bw, buf, sizeof(buf));
    while (text && *text) {
        char tok[64];
        size_t tl = 0;
        XCssLength len;
        while (text[tl] && !XIsSpace((unsigned char)text[tl]) &&
               tl + 1 < sizeof(tok))
            ++tl;
        XMemcpy(tok, text, tl);
        tok[tl] = '\0';
        text += tl;
        while (*text && XIsSpace((unsigned char)*text)) ++text;
        if (XCssParseLengthEx(tok, &len)) {
            width = xsss_lengthPx(&len, ctx, true);
            break;
        }
    }
    return width;
}

/** @brief 单片绘制：同尺寸且源在原点走 drawImage 直绘，其余走源
 *         矩形缩放（九宫格/边条/中心共用；3 参 drawImage 整幅直绘
 *         语义只与 sx=sy=0 等价——九宫非原点角片误入此路会画成整图
 *         左上内容）。 */
static void xg3_drawImagePiece(XPainter* painter, const XImage* img,
                               int dx, int dy, int dw, int dh,
                               int sx, int sy, int sw, int sh)
{
    if (!painter || !img || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
        return;
#if XPAINTER_IMAGE_RECT_ON
    if (dw == sw && dh == sh && sx == 0 && sy == 0) {
        XPainter_drawImage(painter, img, dx, dy);
        return;
    }
    XPainter_drawImage_3(painter, dx, dy, dw, dh, img, sx, sy, sw, sh);
#else
    /* 裁剪配置退路（XSTYLE_ON 构建下 IMAGE_RECT_ON 恒 1，见
     * XGuiConfig.h 裁剪链；此分支仅保编译完备）：非 1:1 缩到源尺寸。 */
    {
        XImage piece;
        XRect src;
        if (dw != sw || dh != sh) {
            dw = sw < dw ? sw : dw;
            dh = sh < dh ? sh : dh;
            sw = dw;
            sh = dh;
        }
        XImage_init(&piece);
        src.x = sx;
        src.y = sy;
        src.width = sw;
        src.height = sh;
        XImage_copyRect(img, &src, &piece);
        XPainter_drawImage(painter, &piece, dx, dy);
        XClassDeinit(&piece);
    }
#endif /* XPAINTER_IMAGE_RECT_ON */
}

/** @brief 横向边条绘制（顶/底边：横向按铺贴规则、纵向拉伸到条高）。 */
static void xg3_stripDrawH(XPainter* painter, const XImage* img, int mode,
                           int tx, int ty, int tw, int th,
                           int sx, int sy, int sw, int sh)
{
    if (tw <= 0 || th <= 0 || sw <= 0 || sh <= 0) return;
    if (mode == XSSS3_TILE_REPEAT) {
        int x0 = tx;
        while (x0 < tx + tw) {
            int wi = (sw < tx + tw - x0) ? sw : (tx + tw - x0);
            xg3_drawImagePiece(painter, img, x0, ty, wi, th, sx, sy, wi,
                               sh);
            x0 += sw;
        }
        return;
    }
    if (mode == XSSS3_TILE_ROUND) {
        int n = (tw + sw / 2) / sw;
        int tileW;
        int k;
        if (n < 1) n = 1;
        tileW = tw / n;
        for (k = 0; k < n; ++k)
            xg3_drawImagePiece(painter, img, tx + k * tileW, ty, tileW,
                               th, sx, sy, sw, sh);
        return;
    }
    xg3_drawImagePiece(painter, img, tx, ty, tw, th, sx, sy, sw, sh);
}

/** @brief 纵向边条绘制（左/右边：纵向按铺贴规则、横向拉伸到条宽）。 */
static void xg3_stripDrawV(XPainter* painter, const XImage* img, int mode,
                           int tx, int ty, int tw, int th,
                           int sx, int sy, int sw, int sh)
{
    if (tw <= 0 || th <= 0 || sw <= 0 || sh <= 0) return;
    if (mode == XSSS3_TILE_REPEAT) {
        int y0 = ty;
        while (y0 < ty + th) {
            int hi = (sh < ty + th - y0) ? sh : (ty + th - y0);
            xg3_drawImagePiece(painter, img, tx, y0, tw, hi, sx, sy, sw,
                               hi);
            y0 += sh;
        }
        return;
    }
    if (mode == XSSS3_TILE_ROUND) {
        int n = (th + sh / 2) / sh;
        int tileH;
        int k;
        if (n < 1) n = 1;
        tileH = th / n;
        for (k = 0; k < n; ++k)
            xg3_drawImagePiece(painter, img, tx, ty + k * tileH, tw,
                               tileH, sx, sy, sw, sh);
        return;
    }
    xg3_drawImagePiece(painter, img, tx, ty, tw, th, sx, sy, sw, sh);
}

/** @brief border-image 消费：命中并成功绘制返回 true（调用侧跳过
 *         普通边框，对标 QRenderRule::drawBorder 的 hasBorderImage
 *         提前返回分支 + qDrawBorderPixmap 九宫格语义）。
 *
 *  语法（对标 Declaration::borderImageValue）：url(...) 后 1~4 个整
 *  数切片（顺时针 上右下左，1 值=四边、2 值=下=上/左=右、3 值=
 *  左=右），尾关键字 repeat/round/stretch（1 个=双向、2 个=横/纵；
 *  缺省 stretch）；切片缺省回落边框宽（对标 QRenderRule::fixupBorder
 *  的 cuts[0]==-1 分支）。目标边距=边框宽（无边框宽声明时=切片尺寸，
 *  自然尺寸框）。角片 1:1 不缩放、边条按横/纵铺贴规则、中心拉伸
 *  （qDrawBorderPixmap 缺省口径）。装载失败回落普通边框（不黑块）。 */
static bool xg3_borderImageDraw(XStyleSheetStyle* self, const XObject* obj,
                                const XStyleOption* option,
                                XPainter* painter, const XRect* boxRect,
                                const XCssLengthContext* ctx)
{
    const XCssDeclaration* d;
    char buf[512];
    char* rest = NULL;
    char url[XSSS3_URL_CAP];
    const XImage* img;
    int cuts[4]; /* 上/右/下/左。 */
    int hMode = XSSS3_TILE_STRETCH;
    int vMode = XSSS3_TILE_STRETCH;
    int kwCount = 0;      /* 铺贴关键字个数（1=双向，2=横/纵）。 */
    int cutCount = 0;
    int bw;
    int tm[4];
    int iw;
    int ih;
    XRect r;
    bool opSaved;
    float opPrev = 1.0f;
    int i;
    if (!self || !option || !painter) return false;
    if (self->m_sheet.m_ruleCount == 0) return false;
    d = xsss_lookup(self, obj, option->m_state, XCssProperty_BorderImage);
    if (!d || !d->m_value) return false;
    if (!xsss_declText(d, buf, sizeof(buf)) || !buf[0]) return false;
    if (!xg3_splitUrlToken(buf, &rest)) return false;
    if (!xg3_urlPathFromSplit(buf, rest, url, sizeof(url))) return false;
    /* 切片整数（顺时针）与尾关键字解析。 */
    while (rest && *rest) {
        char tok[64];
        size_t tl = 0;
        const char* p = rest;
        double num = 0.0;
        while (p[tl] && !XIsSpace((unsigned char)p[tl]) &&
               tl + 1 < sizeof(tok))
            ++tl;
        XMemcpy(tok, p, tl);
        tok[tl] = '\0';
        rest = (char*)p + tl;
        while (*rest && XIsSpace((unsigned char)*rest)) ++rest;
        if (XStrcasecmp(tok, "repeat") == 0 ||
            XStrcasecmp(tok, "round") == 0 ||
            XStrcasecmp(tok, "stretch") == 0) {
            /* 关键字序（CSS/Qt 双关键字口径）：1 个=横纵同值；
             * 2 个=首者横向、后写者纵向。 */
            int mode = (XStrcasecmp(tok, "repeat") == 0)
                           ? XSSS3_TILE_REPEAT
                           : (XStrcasecmp(tok, "round") == 0)
                                 ? XSSS3_TILE_ROUND
                                 : XSSS3_TILE_STRETCH;
            if (kwCount == 0) {
                hMode = mode;
                vMode = mode;
            } else {
                vMode = mode; /* 首关键字已占横向。 */
            }
            ++kwCount;
        } else if (xsss_parseDouble(&p, &num) && cutCount < 4) {
            int v = xsss_roundHalfAway(num);
            if (v < 0) v = 0;
            switch (cutCount) {
            case 0: /* 1 值=四边。 */
                cuts[0] = cuts[1] = cuts[2] = cuts[3] = v;
                break;
            case 1: /* 2 值：右/左。 */
                cuts[1] = cuts[3] = v;
                break;
            case 2: /* 3 值：下。 */
                cuts[2] = v;
                break;
            default: /* 4 值：左。 */
                cuts[3] = v;
                break;
            }
            ++cutCount;
        }
        /* 其余 token 忽略（对标未知值跳过）。 */
    }
    if (cutCount == 0) {
        /* 切片缺省 → 边框宽（对标 fixupBorder）。 */
        bw = xg3_borderWidthPx(self, obj, option->m_state, ctx);
        cuts[0] = cuts[1] = cuts[2] = cuts[3] = bw > 0 ? bw : 0;
    }
    img = xg3_slotImage(&xg3_borderImageSlot, url);
    if (!img) return false;
    iw = XImage_width(img);
    ih = XImage_height(img);
    if (iw < 1 || ih < 1) return false;
    /* 切片钳位到图像范围（左右/上下互挤）。 */
    for (i = 0; i < 4; ++i) {
        if (cuts[i] < 0) cuts[i] = 0;
    }
    if (cuts[0] > ih) cuts[0] = ih;
    if (cuts[2] > ih - cuts[0]) cuts[2] = ih - cuts[0];
    if (cuts[1] > iw) cuts[1] = iw;
    if (cuts[3] > iw - cuts[1]) cuts[3] = iw - cuts[1];
    /* 目标边距：边框宽声明优先，否则切片尺寸（自然框）。 */
    bw = xg3_borderWidthPx(self, obj, option->m_state, ctx);
    for (i = 0; i < 4; ++i) tm[i] = bw > 0 ? bw : cuts[i];
    r = boxRect ? *boxRect : option->m_rect;
    if (r.width < 1 || r.height < 1) return true;
    opSaved = xg3_opacityBegin(self, obj, option->m_state, painter,
                               &opPrev);
    /* 四角（1:1 不缩放）。 */
    if (tm[3] > 0 && tm[0] > 0)
        xg3_drawImagePiece(painter, img, r.x, r.y, cuts[3], cuts[0],
                           0, 0, cuts[3], cuts[0]);
    if (tm[2] > 0 && tm[0] > 0)
        xg3_drawImagePiece(painter, img, r.x + r.width - cuts[1], r.y,
                           cuts[1], cuts[0], iw - cuts[1], 0, cuts[1],
                           cuts[0]);
    if (tm[3] > 0 && tm[2] > 0)
        xg3_drawImagePiece(painter, img, r.x, r.y + r.height - cuts[3],
                           cuts[3], cuts[2], 0, ih - cuts[2],
                           cuts[3], cuts[2]);
    if (tm[1] > 0 && tm[2] > 0)
        xg3_drawImagePiece(painter, img, r.x + r.width - cuts[1],
                           r.y + r.height - cuts[2], cuts[1], cuts[2],
                           iw - cuts[1], ih - cuts[2], cuts[1],
                           cuts[2]);
    /* 上/下边条（横铺贴规则）。 */
    if (r.width > cuts[1] + cuts[3] && tm[0] > 0)
        xg3_stripDrawH(painter, img, hMode, r.x + cuts[3], r.y,
                       r.width - cuts[1] - cuts[3], tm[0], cuts[3], 0,
                       iw - cuts[1] - cuts[3], cuts[0]);
    if (r.width > cuts[1] + cuts[3] && tm[2] > 0)
        xg3_stripDrawH(painter, img, hMode, r.x + cuts[3],
                       r.y + r.height - tm[2], r.width - cuts[1] - cuts[3],
                       tm[2], cuts[3], ih - cuts[2],
                       iw - cuts[1] - cuts[3], cuts[2]);
    /* 左/右边条（纵铺贴规则）。 */
    if (r.height > cuts[0] + cuts[2] && tm[3] > 0)
        xg3_stripDrawV(painter, img, vMode, r.x, r.y + cuts[0], tm[3],
                       r.height - cuts[0] - cuts[2], 0, cuts[0], cuts[3],
                       ih - cuts[0] - cuts[2]);
    if (r.height > cuts[0] + cuts[2] && tm[1] > 0)
        xg3_stripDrawV(painter, img, vMode, r.x + r.width - tm[1],
                       r.y + cuts[0], tm[1], r.height - cuts[0] - cuts[2],
                       iw - cuts[1], cuts[0], cuts[1],
                       ih - cuts[0] - cuts[2]);
    /* 中心（双向拉伸；对标 qDrawBorderPixmap 中片的 stretch 缺省）。 */
    if (r.width > cuts[1] + cuts[3] && r.height > cuts[0] + cuts[2])
        xg3_drawImagePiece(painter, img, r.x + cuts[3], r.y + cuts[0],
                           r.width - cuts[1] - cuts[3],
                           r.height - cuts[0] - cuts[2], cuts[3], cuts[0],
                           iw - cuts[1] - cuts[3], ih - cuts[0] - cuts[2]);
    xg3_opacityEnd(opSaved, painter, opPrev);
    return true;
}

/** @brief 背景图像消费：background-image 声明（或 background 简写
 *         的 url，经 shorthandUrl 入参）装载 + repeat 四模式平铺 +
 *         position 定位（对标 QRenderRule::drawBackgroundImage）。
 *
 *  口径：缺省 repeat=Repeat（双向平铺）、position=左上（对标
 *  QRenderRule 缺省 Repeat_XY/AlignTop|AlignLeft）；覆盖盒=边框盒内
 *  缩边框宽（Qt 缺省 Origin_Padding → paddingRect）；裁剪=边框盒
 *  （Qt 缺省 Origin_Border）。background-origin/clip 声明按
 *  border/padding/content 消费（见下）；background-attachment：本
 *  绘制入口无滚动偏移输入，scroll 与 fixed 等价（登记）。平铺相位
 *  保持对齐位置（off = 对齐点相对覆盖盒原点的负模，对标 Qt 的
 *  phase 保持）。 */
static void xg3_drawBackgroundImage(XStyleSheetStyle* self,
                                    const XObject* obj,
                                    const XStyleOption* option,
                                    XPainter* painter, const XRect* boxRect,
                                    const char* shorthandUrl)
{
    const XCssDeclaration* d;
    char buf[512];
    char url[XSSS3_URL_CAP];
    const char* path = NULL;
    const XImage* img;
    XCssGradient grad;
    XCssRepeatMode repeat = XCssRepeat_Repeat; /* Qt 缺省 Repeat_XY。 */
    double posX = 0.0;
    double posY = 0.0;
    bool posXIsPct = false;
    bool posYIsPct = false;
    XCssLengthContext ctx;
    XRect clipR;
    XRect area;
    int bw = 0;
    int iw;
    int ih;
    int x0;
    int y0;
    int offX;
    int offY;
    int startX;
    int startY;
    int x;
    int y;
    bool opSaved;
    float opPrev = 1.0f;
    if (!self || !option || !painter) return;
    if (self->m_sheet.m_ruleCount == 0) return;
    if (shorthandUrl && *shorthandUrl) {
        path = shorthandUrl;
    } else {
        d = xsss_lookup(self, obj, option->m_state,
                        XCssProperty_BackgroundImage);
        if (!d || !d->m_value) return;
        if (!xsss_declText(d, buf, sizeof(buf)) || !buf[0]) return;
        /* background-image 也可为渐变函数（对标 extractBackground）。 */
        if (XCssParseGradient(buf, &grad)) {
            xg3_drawGradient(self, obj, option, painter, boxRect, &grad,
                             buf);
            return;
        }
        /* 路径取值对齐 background 简写/image: 属性绿通路：对未切分
         * 的完整声明文本直接解析（url(...) 外壳完整；勿先经
         * xg3_splitUrlToken——其把 ')' 改写为 NUL 后
         * XCssParseUrlPath 的末字符 ')' 校验恒败）。 */
        if (!XCssParseUrlPath(buf, url, sizeof(url))) return;
        path = url;
    }
    img = xg3_slotImage(&xg3_bgImageSlot, path);
    if (!img) return;
    iw = XImage_width(img);
    ih = XImage_height(img);
    if (iw < 1 || ih < 1) return;
    /* repeat/position 声明（缺省 Repeat/左上）。 */
    d = xsss_lookup(self, obj, option->m_state,
                    XCssProperty_BackgroundRepeat);
    if (d && d->m_value) {
        char rbuf[64];
        const char* rtext = xsss_declText(d, rbuf, sizeof(rbuf));
        if (rtext && *rtext)
            (void)XCssParseBackgroundRepeat(rtext, &repeat);
    }
    d = xsss_lookup(self, obj, option->m_state,
                    XCssProperty_BackgroundPosition);
    if (d && d->m_value) {
        char pbuf[128];
        const char* ptext = xsss_declText(d, pbuf, sizeof(pbuf));
        if (ptext && *ptext)
            (void)XCssParseBackgroundPosition(ptext, &posX, &posY,
                                              &posXIsPct, &posYIsPct);
    }
    ctx = xsss_lengthContext(painter, boxRect ? boxRect : &option->m_rect);
    clipR = boxRect ? *boxRect : option->m_rect;
    /* 覆盖盒 = 边框盒内缩边框宽（Qt Origin_Padding 缺省）。 */
    bw = xg3_borderWidthPx(self, obj, option->m_state, &ctx);
    area = clipR;
    area.x += bw;
    area.y += bw;
    area.width -= bw * 2;
    area.height -= bw * 2;
    /* background-origin 声明（border/padding/content；缺省 padding）。 */
    d = xsss_lookup(self, obj, option->m_state,
                    XCssProperty_BackgroundOrigin);
    if (d && d->m_value) {
        char obuf[64];
        const char* otext = xsss_declText(d, obuf, sizeof(obuf));
        if (otext && *otext && XStrcasecmp(otext, "border") == 0) {
            area = clipR;
        } else if (otext && *otext &&
                   XStrcasecmp(otext, "content") == 0) {
            int padO[4];
            xsss_padding(self, obj, option->m_state, &ctx, padO);
            area.x += padO[0];
            area.y += padO[1];
            area.width -= padO[0] + padO[2];
            area.height -= padO[1] + padO[3];
        }
    }
    /* background-clip 声明（border/padding/content；缺省 border）。 */
    d = xsss_lookup(self, obj, option->m_state,
                    XCssProperty_BackgroundClip);
    if (d && d->m_value) {
        char cbuf[64];
        const char* ctext = xsss_declText(d, cbuf, sizeof(cbuf));
        if (ctext && *ctext && XStrcasecmp(ctext, "padding") == 0) {
            clipR.x += bw;
            clipR.y += bw;
            clipR.width -= bw * 2;
            clipR.height -= bw * 2;
        } else if (ctext && *ctext && XStrcasecmp(ctext, "content") == 0) {
            int padC[4];
            xsss_padding(self, obj, option->m_state, &ctx, padC);
            clipR.x += bw + padC[0];
            clipR.y += bw + padC[1];
            clipR.width -= (bw + padC[0]) + (bw + padC[2]);
            clipR.height -= (bw + padC[1]) + (bw + padC[3]);
        }
    }
    if (area.width < 1 || area.height < 1) return;
    if (clipR.width < 1 || clipR.height < 1) return;
    /* 对齐位置（对标 QStyle::alignedRect 的位置分量）。 */
    x0 = area.x + (posXIsPct
                       ? (int)((double)(area.width - iw) * posX / 100.0)
                       : xsss_roundHalfAway(posX));
    y0 = area.y + (posYIsPct
                       ? (int)((double)(area.height - ih) * posY / 100.0)
                       : xsss_roundHalfAway(posY));
    opSaved = xg3_opacityBegin(self, obj, option->m_state, painter,
                               &opPrev);
    XPainter_save(painter);
    XPainter_setClipRect(painter, &clipR,
                         XPainterClipOperation_IntersectClip);
    switch (repeat) {
    case XCssRepeat_NoRepeat:
        XPainter_drawImage(painter, img, x0, y0);
        break;
    case XCssRepeat_RepeatX:
        /* 横向全带宽平铺（相位保持），纵向单行由裁剪约束。 */
        offX = (x0 - area.x) % iw;
        if (offX < 0) offX += iw;
        startX = area.x - offX;
        for (x = startX; x < area.x + area.width; x += iw)
            XPainter_drawImage(painter, img, x, y0);
        break;
    case XCssRepeat_RepeatY:
        offY = (y0 - area.y) % ih;
        if (offY < 0) offY += ih;
        startY = area.y - offY;
        for (y = startY; y < area.y + area.height; y += ih)
            XPainter_drawImage(painter, img, x0, y);
        break;
    default: /* XCssRepeat_Repeat：双向平铺。 */
        offX = (x0 - area.x) % iw;
        if (offX < 0) offX += iw;
        offY = (y0 - area.y) % ih;
        if (offY < 0) offY += ih;
        startX = area.x - offX;
        startY = area.y - offY;
        for (y = startY; y < area.y + area.height; y += ih)
            for (x = startX; x < area.x + area.width; x += iw)
                XPainter_drawImage(painter, img, x, y);
        break;
    }
    XPainter_restore(painter);
    xg3_opacityEnd(opSaved, painter, opPrev);
}

/** @brief 矩形描边（outline 用；镜像 xg3_borderDrawImpl 的直角多层/
 *         虚线点线分段/圆角三路，独立成 helper 供 outline 单独消费）。 */
static void xg3_strokeRect(XPainter* painter, XRect r, int width,
                           uint32_t color, int style, int radius)
{
    int i;
    if (width < 1 || r.width < 1 || r.height < 1) return;
    XPainter_setPen(painter, color);
    if (width >= 2) {
        r.x += width / 2;
        r.y += width / 2;
        r.width -= width;
        r.height -= width;
    }
#if XPAINTER_SHAPE_ON
    if (radius > 0) {
        XPainter_drawRoundedRect(painter, &r, radius, radius);
        return;
    }
#endif
    if (style == 1 || style == 2) {
        /* 虚线/点线：四边分段绘制（4px 段+4px 空 / 2px 点+4px 空）。 */
        int seg = (style == 1) ? 4 : 2;
        int gap = 4;
        int x0 = r.x;
        int y0 = r.y;
        int x1 = r.x + r.width - 1;
        int y1 = r.y + r.height - 1;
        for (i = 0; i <= x1 - x0; i += seg + gap) {
            int e = i + seg - 1;
            if (e > x1 - x0) e = x1 - x0;
            XPainter_drawLine(painter, x0 + i, y0, x0 + e, y0);
            XPainter_drawLine(painter, x0 + i, y1, x0 + e, y1);
        }
        for (i = 0; i <= y1 - y0; i += seg + gap) {
            int e = i + seg - 1;
            if (e > y1 - y0) e = y1 - y0;
            XPainter_drawLine(painter, x0, y0 + i, x0, y0 + e);
            XPainter_drawLine(painter, x1, y0 + i, x1, y0 + e);
        }
        return;
    }
    /* 直角描边：drawLine 四边（线宽 1px/次，width>1 时多层内缩）。 */
    for (i = 0; i < width; ++i) {
        XPainter_drawLine(painter, r.x + i, r.y + i,
                          r.x + r.width - 1 - i, r.y + i);
        XPainter_drawLine(painter, r.x + r.width - 1 - i, r.y + i,
                          r.x + r.width - 1 - i, r.y + r.height - 1 - i);
        XPainter_drawLine(painter, r.x + r.width - 1 - i,
                          r.y + r.height - 1 - i, r.x + i,
                          r.y + r.height - 1 - i);
        XPainter_drawLine(painter, r.x + i, r.y + r.height - 1 - i,
                          r.x + i, r.y + i);
    }
}

/** @brief outline 族描边消费（outline/outline-width/color/style/
 *         radius/offset；对标 QRenderRule::drawOutline 的
 *         qDrawBorder 语义）。
 *
 *  定性：Qt 的 drawOutline 直接按给定矩形 qDrawBorder（outline
 *  offset 在 6.8.3 绘制路径未被消费，仅解析）；此处按 CSS 口径把
 *  outline-offset 应用为矩形外扩/内缩（登记与 Qt 的差异）。宽度/
 *  风格/颜色回落链镜像普通边框（单侧声明回落简写、无色回落
 *  currentColor 链）；"outline: none" 与 outline-style:none 均不画。 */
static void xg3_outlineDraw(XStyleSheetStyle* self, const XObject* obj,
                            const XStyleOption* option, XPainter* painter,
                            const XRect* boxRect, const XCssLengthContext* ctx)
{
    const XCssDeclaration* d;
    char buf[256];
    const char* text;
    int width = 0;
    bool hasWidth = false;
    bool hasColor = false;
    uint32_t color = 0;
    int style = 0;
    int radius = 0;
    int offset = 0;
    XRect r;
    if (!self || !option || !painter) return;
    if (self->m_sheet.m_ruleCount == 0) return;
    /* 风格：none 短路（含 outline 简写 none）。 */
    d = xsss_lookup(self, obj, option->m_state, XCssProperty_OutlineStyle);
    if (d && d->m_value) {
        text = xsss_declText(d, buf, sizeof(buf));
        if (text && *text && XStrcasecmp(text, "none") == 0) return;
        if (text && *text && XStrcasecmp(text, "dashed") == 0) style = 1;
        else if (text && *text && XStrcasecmp(text, "dotted") == 0) style = 2;
    }
    /* 宽度：OutlineWidth 回落 Outline 简写首个可解析长度。 */
    d = xsss_lookup(self, obj, option->m_state, XCssProperty_OutlineWidth);
    if (!d) d = xsss_lookup(self, obj, option->m_state, XCssProperty_Outline);
    if (d && d->m_value) {
        text = xsss_declText(d, buf, sizeof(buf));
        while (text && *text && !hasWidth) {
            char tok[64];
            size_t tl = 0;
            XCssLength len;
            while (text[tl] && !XIsSpace((unsigned char)text[tl]) &&
                   tl + 1 < sizeof(tok))
                ++tl;
            XMemcpy(tok, text, tl);
            tok[tl] = '\0';
            text += tl;
            while (*text && XIsSpace((unsigned char)*text)) ++text;
            if (XCssParseLengthEx(tok, &len)) {
                width = xsss_lengthPx(&len, ctx, true);
                hasWidth = true;
            }
            if (XStrcasecmp(tok, "none") == 0) return;
        }
    }
    if (!hasWidth || width <= 0) return;
    /* 颜色：OutlineColor → Outline 简写色 token → currentColor 链。 */
    d = xsss_lookup(self, obj, option->m_state, XCssProperty_OutlineColor);
    if (d && d->m_value) {
        text = xsss_declText(d, buf, sizeof(buf));
        if (text && *text && XCssParseColor(text, &color)) hasColor = true;
    }
    d = xsss_lookup(self, obj, option->m_state, XCssProperty_Outline);
    if (!hasColor && d && d->m_value) {
        text = xsss_declText(d, buf, sizeof(buf));
        while (text && *text && !hasColor) {
            char tok[64];
            size_t tl = 0;
            uint32_t token = 0;
            while (text[tl] && !XIsSpace((unsigned char)text[tl]) &&
                   tl + 1 < sizeof(tok))
                ++tl;
            XMemcpy(tok, text, tl);
            tok[tl] = '\0';
            text += tl;
            while (*text && XIsSpace((unsigned char)*text)) ++text;
            if (XCssParseColorToken(tok, tl, &token)) {
                color = token;
                hasColor = true;
            }
        }
    }
    if (!hasColor) {
        const XCssDeclaration* fg = xsss_lookup(self, obj,
                                                option->m_state,
                                                XCssProperty_Color);
        text = fg ? xsss_declText(fg, buf, sizeof(buf)) : NULL;
        if (text && *text && XCssParseColor(text, &color)) hasColor = true;
        else if (option->m_textColor) {
            color = option->m_textColor;
            hasColor = true;
        } else {
            color = 0xFF000000u;
        }
    }
    if (hasColor && (color & 0xFF000000u) == 0)
        return; /* 全透明描边不产生像素（对标透明画笔）。 */
    /* 偏移与圆角。 */
    d = xsss_lookup(self, obj, option->m_state, XCssProperty_OutlineOffset);
    if (d && d->m_value) {
        text = xsss_declText(d, buf, sizeof(buf));
        if (text && *text) {
            XCssLength len;
            if (XCssParseLengthEx(text, &len))
                offset = xsss_lengthPx(&len, ctx, true);
        }
    }
    d = xsss_lookup(self, obj, option->m_state, XCssProperty_OutlineRadius);
    if (d && d->m_value) {
        text = xsss_declText(d, buf, sizeof(buf));
        if (text && *text) {
            XCssLength len;
            if (XCssParseLengthEx(text, &len))
                radius = xsss_lengthPx(&len, ctx, true);
        }
    }
    r = boxRect ? *boxRect : option->m_rect;
    r.x -= offset;
    r.y -= offset;
    r.width += offset * 2;
    r.height += offset * 2;
    xg3_strokeRect(painter, r, width, color, style, radius);
}

/** @brief image:/icon: 属性消费（对标 QRenderRule::drawImage：内容
 *         盒内按对齐绘制，缺省居中）。
 *
 *  口径：image（或 icon）声明值为 url(...)，经单槽缓存装载；尺寸=
 *  图像自然尺寸，icon-size（无名表属性，按声明原名扫描）为两整数
 *  时缩放到该尺寸；对齐=image-position 声明关键字（left/right/top/
 *  bottom/center 组合），缺省居中。内容盒=边框盒内缩（边框宽+
 *  padding）。登记：Qt 的 icon 属性在 CE_PushButtonLabel 按规则
 *  替换控件自身图标（label 路径不在本线名下文件），XGui 此处为
 *  叠加绘制——控件自带图标时会并存；子控件规则（::drop-down 等）
 *  的 image 消费在 G2 线锚点区内，不在本线范围。 */
static void xg3_ruleImageDraw(XStyleSheetStyle* self, const XObject* obj,
                              const XStyleOption* option, XPainter* painter,
                              const XRect* boxRect,
                              const XCssLengthContext* ctx)
{
    const XCssDeclaration* d;
    const XCssStyleRule* rule;
    char buf[256];
    char sbuf[64];
    const char* text;
    char url[XSSS3_URL_CAP];
    const XImage* img;
    XRect r;
    int pad[4];
    int bw;
    int iw;
    int ih;
    int dw;
    int dh;
    int x;
    int y;
    int ax = -1; /* -1=center 0=left/top 1=right/bottom。 */
    int ay = -1;
    bool opSaved;
    float opPrev = 1.0f;
    if (!self || !option || !painter || !ctx) return;
    if (self->m_sheet.m_ruleCount == 0) return;
    d = xsss_lookup(self, obj, option->m_state, XCssProperty_QtImage);
    if (!d) d = xsss_lookup(self, obj, option->m_state, XCssProperty_QtIcon);
    if (!d || !d->m_value) return;
    text = xsss_declText(d, buf, sizeof(buf));
    if (!text || !*text) return;
    if (!XCssParseUrlPath(text, url, sizeof(url))) return;
    img = xg3_slotImage(&xg3_iconImageSlot, url);
    if (!img) return;
    iw = XImage_width(img);
    ih = XImage_height(img);
    if (iw < 1 || ih < 1) return;
    dw = iw;
    dh = ih;
    /* icon-size（无名表属性，按原名扫描）：两整数 = 目标尺寸。 */
    rule = xg3_winningRule(self, obj, option->m_state);
    text = xg3_declTextByName(rule, "icon-size", sbuf, sizeof(sbuf));
    if (text && *text) {
        int vals[2];
        int n = 0;
        const char* p = text;
        while (*p && n < 2) {
            char tok[32];
            size_t tl = 0;
            double num = 0.0;
            const char* q = p;
            while (p[tl] && !XIsSpace((unsigned char)p[tl]) &&
                   tl + 1 < sizeof(tok))
                ++tl;
            XMemcpy(tok, p, tl);
            tok[tl] = '\0';
            p += tl;
            while (*p && XIsSpace((unsigned char)*p)) ++p;
            if (xsss_parseDouble(&q, &num)) {
                int v = xsss_roundHalfAway(num);
                if (v < 1) v = 1;
                vals[n] = v;
                ++n;
            }
        }
        if (n == 1) {
            dw = dh = vals[0];
        } else if (n == 2) {
            dw = vals[0];
            dh = vals[1];
        }
    }
    /* image-position 对齐关键字。 */
    d = xsss_lookup(self, obj, option->m_state,
                    XCssProperty_QtImageAlignment);
    if (d && d->m_value) {
        text = xsss_declText(d, buf, sizeof(buf));
        while (text && *text) {
            char tok[32];
            size_t tl = 0;
            while (text[tl] && !XIsSpace((unsigned char)text[tl]) &&
                   tl + 1 < sizeof(tok))
                ++tl;
            XMemcpy(tok, text, tl);
            tok[tl] = '\0';
            text += tl;
            while (*text && XIsSpace((unsigned char)*text)) ++text;
            if (XStrcasecmp(tok, "left") == 0) ax = 0;
            else if (XStrcasecmp(tok, "right") == 0) ax = 1;
            else if (XStrcasecmp(tok, "top") == 0) ay = 0;
            else if (XStrcasecmp(tok, "bottom") == 0) ay = 1;
            /* center 轴中立：保持缺省 -1。 */
        }
    }
    /* 内容盒 = 边框盒内缩（边框宽 + padding）。 */
    r = boxRect ? *boxRect : option->m_rect;
    bw = xg3_borderWidthPx(self, obj, option->m_state, ctx);
    xsss_padding(self, obj, option->m_state, ctx, pad);
    r.x += bw + pad[0];
    r.y += bw + pad[1];
    r.width -= (bw + pad[0]) + (bw + pad[2]);
    r.height -= (bw + pad[1]) + (bw + pad[3]);
    if (r.width < 1 || r.height < 1) return;
    x = r.x + (ax == 0 ? 0
                       : (ax == 1 ? r.width - dw : (r.width - dw) / 2));
    y = r.y + (ay == 0 ? 0
                       : (ay == 1 ? r.height - dh : (r.height - dh) / 2));
    if (x < r.x) x = r.x;
    if (y < r.y) y = r.y;
    opSaved = xg3_opacityBegin(self, obj, option->m_state, painter,
                               &opPrev);
    xg3_drawImagePiece(painter, img, x, y, dw, dh, 0, 0, iw, ih);
    xg3_opacityEnd(opSaved, painter, opPrev);
}

/* ==================== ===== G3 新增区 结束 ==================== */

#endif /* XSTYLE_ON */

#endif /* XGUI_ON */
