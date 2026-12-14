/**
 * @file       XPainterTextAlignTest.c
 * @brief      XPainter capitalization 渲染消费 × Qt 6.8 QFont::capitalization
 *             对齐契约测试（FONT-CAP 2026-12-10）。
 * @details    对齐依据（Qt 取证，本机源码 /home/xinyue/Qt-src/6.8.3/
 *             Src/qtbase/src/gui/text/，行号为现场实际读到）：
 *             - qtextengine.cpp:45-52 Itemizer::generate：按 caps 分派
 *               （SmallCaps/Capitalize/AllLowercase|AllUppercase/MixedCase），
 *               MixedCase 走普通切分、零大小写变化；
 *             - qfont.cpp:260-269 alterCharForCapitalization：
 *               AllUppercase 与 SmallCaps 同走 c.toUpper()，
 *               AllLowercase 走 c.toLower()；
 *             - qtextengine.cpp:1369-1390：整形阶段逐码点**简单**大小写
 *               映射（QChar::toLower/toUpper）；
 *             - qtextengine.cpp:82-116 generateScriptItemsCapitalize：
 *               **每个词首**字符打 Uppercase、其余旗标不变——即 Qt 的
 *               Capitalize 不是「首字母大写其余小写」，其余字符保持原样；
 *               词边界来自 QUnicodeTools::WordBreaks（UAX #29，
 *               qtextboundaryfinder.cpp:18）；
 *             - qtextengine.cpp:140-164 generateScriptItemsSmallCaps：
 *               只切分 + 给小写段打 SmallCaps 标记（"mark the latter to
 *               be uppercased later"），大写段原样；
 *             - qfont.cpp:271-284 smallCapsFontPrivate：字形缩小在渲染层
 *               （pointSize * 0.7），X 的度量/字形链无同字体小号通道，
 *               SmallCaps 在 X 只做「小写->大写形态」，宽度=全大写串
 *               （有界差异，登记在 XPainter.c 助手块注）；
 *             - qfontmetrics.cpp:381/437：Qt 度量侧同样消费 capitalization
 *               ——绘制与度量必须同源，本套件两侧都锁。
 *             覆盖：
 *             - AllUppercase：'a'..'z' 逐字 textWidth == 'A'..'Z'；
 *             - 混合串 "ab1" 的宽度口径 == "AB1"；AllLowercase 反向；
 *             - Capitalize："ab1" 口径 == "Ab1"；"hello world" ==
 *               "Hello World"（每词首，qtextengine.cpp:82-116）；
 *               "aB1" == "AB1"（其余保持原样，不强制小写）；
 *               "1ab" == "1ab"（UAX#29 WB10 数字 x 字母不断词）；
 *             - SmallCaps：宽度 == 全大写串（形态映射口径）；
 *             - MixedCase 缺省回归护栏：比例字体下 "aBc" 的 Mixed 宽度
 *               与 AllUppercase 口径可区分（缺省未做变换）；渲染像素
 *               两路同源（Upper("ab1") 的图 == Plain("AB1") 的图）；
 *             - 非 ASCII：é/中 不崩、不越界；é->É 映射生效、中 原样；
 *             - 超长文本（> 256B 栈缓冲）走堆路径：宽度一致（泄漏由
 *               运行器零容忍门把关）；
 *             - 无效 UTF-8 序列不崩；可恢复字符仍映射；
 *             - textWidthRange 字节区间不变量（等长映射下区间不错位）。
 *             观测口径说明：变换后的**文本内容**在本库无公开读取口
 *             （painterApplyCapitalization 是 XPainter.c 文件内助手），
 *             文本级断言全部以「宽度/像素 == 字面目标串」的间接口径
 *             落地；比例字体下该口径可区分变换前后（非空洞断言），
 *             等宽回退时退化为等式恒真（mixedCaseRegressionGuard 里
 *             有 distinct 前提断言防空洞化）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"
#include "XMemory.h"

#include "XGuiConfig.h"

#if XGUI_ON && XPAINTER_ON

#include "XPainter.h"
#include "XImage.h"
#include "XFont.h"
#include <string.h>

/* ---- 工具 ---- */

/** @brief 建字体：缺省家族 XFontOutlineCommon（轮廓、比例宽），挂 caps。 */
static void xpc_initFont(XFont* font, int cap)
{
    XFont_init_ex(font, "XFontOutlineCommon", 16, -1, false);
    XFont_setCapitalization(font, cap);
}

/** @brief 单字符宽度（经 XPainter_textWidth 全链，含 capitalization）。 */
static int xpc_charWidth(const XFont* font, char c)
{
    char buf[2];
    buf[0] = c;
    buf[1] = '\0';
    return XPainter_textWidth(font, buf);
}

/** @brief ASCII 简单大写（测试侧独立参照，不 import 生产实现）。 */
static char xpc_refUpper(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - 0x20);
    return c;
}

/** @brief 把文本画进 320x64 预乘图（背景 0，基线 40）；失败返回 false。 */
static bool xpc_renderText(const XFont* font, const char* text, XImage* img)
{
    XPainter painter;
    bool ok;
    XImage_init_ex(img, 320, 64, XImageFormat_ARGB32_Premultiplied);
    if (XImage_isNull(img)) return false;
    XImage_fill(img, 0u);
    XPainter_init(&painter, NULL);
    ok = XPainter_begin_image(&painter, img);
    if (ok)
    {
        XPainter_setFont(&painter, font);
        ok = XPainter_drawText(&painter, 4, 40, text, 0xFF000000u);
        XPainter_end(&painter);
    }
    XPainter_deinit(&painter);
    return ok;
}

/** @brief 两图像逐字节相等（同尺寸同格式；含 bytesPerLine 裙边）。 */
static bool xpc_imagesEqual(const XImage* a, const XImage* b)
{
    size_t plane;
    if (XImage_width(a) != XImage_width(b) ||
        XImage_height(a) != XImage_height(b) ||
        XImage_bytesPerLine(a) != XImage_bytesPerLine(b))
        return false;
    plane = (size_t)XImage_bytesPerLine(a) * (size_t)XImage_height(a);
    return XMemcmp((const void*)XImage_constBits(a),
                  (const void*)XImage_constBits(b), plane) == 0;
}

/** @brief 渲染 A/B 两图并断言逐字节相等（任一渲染失败记失败）。 */
static void xpc_checkPixelsEqual(const XFont* fontA, const char* textA,
                                 const XFont* fontB, const char* textB,
                                 const char* what)
{
    XImage imgA;
    XImage imgB;
    bool okA = xpc_renderText(fontA, textA, &imgA);
    bool okB = xpc_renderText(fontB, textB, &imgB);
    if (okA && okB)
    {
        XQ_CHECK_MSG(xpc_imagesEqual(&imgA, &imgB), "%s", what);
    }
    else
    {
        xq_fail_at(__FILE__, __LINE__,
                   "%s：渲染失败（okA=%d okB=%d）", what, okA ? 1 : 0,
                   okB ? 1 : 0);
    }
    XClassDeinit((XClass*)&imgA);
    XClassDeinit((XClass*)&imgB);
}

/* ==================== AllUppercase：'a'..'z' == 'A'..'Z' ==================== */

XQ_TEST(XPainterText, allUppercaseWidthAZ)
{
    XFont plain;
    XFont upper;
    char c;
    xpc_initFont(&plain, XFont_MixedCase);
    xpc_initFont(&upper, XFont_AllUppercase);
    /* Qt：AllUppercase 走 c.toUpper()（qfont.cpp:260-269），度量与绘制
       同源（qfontmetrics.cpp:437）——逐字宽度必须等于映射目标字。 */
    for (c = 'a'; c <= 'z'; ++c)
    {
        XQ_CHECK_MSG(xpc_charWidth(&upper, c) ==
                         xpc_charWidth(&plain, xpc_refUpper(c)),
                     "AllUppercase 下 '%c' 宽度 == '%c'（qfont.cpp:260-269 "
                     "toUpper 口径）", c, xpc_refUpper(c));
    }
    /* 整串口径：26 字母一串 == 大写字面串。 */
    XQ_CHECK_MSG(XPainter_textWidth(&upper,
                     "abcdefghijklmnopqrstuvwxyz") ==
                 XPainter_textWidth(&plain,
                     "ABCDEFGHIJKLMNOPQRSTUVWXYZ"),
                 "AllUppercase 整串宽度 == 大写字面串宽度");
    XClassDeinit((XClass*)&plain);
    XClassDeinit((XClass*)&upper);
}

/* ==================== AllLowercase：'A'..'Z' == 'a'..'z' ==================== */

XQ_TEST(XPainterText, allLowercaseWidthAZ)
{
    XFont plain;
    XFont lower;
    char c;
    xpc_initFont(&plain, XFont_MixedCase);
    xpc_initFont(&lower, XFont_AllLowercase);
    for (c = 'A'; c <= 'Z'; ++c)
    {
        char ref = (char)(c + 0x20);
        XQ_CHECK_MSG(xpc_charWidth(&lower, c) == xpc_charWidth(&plain, ref),
                     "AllLowercase 下 '%c' 宽度 == '%c'", c, ref);
    }
    XQ_CHECK_MSG(XPainter_textWidth(&lower,
                     "ABCDEFGHIJKLMNOPQRSTUVWXYZ") ==
                 XPainter_textWidth(&plain,
                     "abcdefghijklmnopqrstuvwxyz"),
                 "AllLowercase 整串宽度 == 小写字面串宽度");
    XClassDeinit((XClass*)&plain);
    XClassDeinit((XClass*)&lower);
}

/* ==================== 混合串变换口径 + Latin-1 + 堆路径 ==================== */

XQ_TEST(XPainterText, uppercaseMixedStringAndHeapPath)
{
    XFont plain;
    XFont upper;
    xpc_initFont(&plain, XFont_MixedCase);
    xpc_initFont(&upper, XFont_AllUppercase);
    /* 任务书锁定项：混合串 'ab1' 变换后口径 == 'AB1'。 */
    XQ_CHECK_MSG(XPainter_textWidth(&upper, "ab1") ==
                 XPainter_textWidth(&plain, "AB1"),
                 "AllUppercase 下 \"ab1\" 宽度口径 == \"AB1\"");
    /* Latin-1：é(U+00E9) -> É(U+00C9)；ÿ(U+00FF) -> Ÿ(U+0178)
       （等长 2 字节映射，字节区间不变量的样本）。 */
    XQ_CHECK_MSG(XPainter_textWidth(&upper, "\xC3\xA9") ==
                 XPainter_textWidth(&plain, "\xC3\x89"),
                 "AllUppercase 下 é 宽度 == É（Latin-1 映射）");
    XQ_CHECK_MSG(XPainter_textWidth(&upper, "\xC3\xBF") ==
                 XPainter_textWidth(&plain, "\xC5\xB8"),
                 "AllUppercase 下 ÿ 宽度 == Ÿ（U+00FF -> U+0178）");
    /* 数字/符号不受影响：零变化文本零拷贝回原指针（行为护栏）。 */
    XQ_CHECK_MSG(XPainter_textWidth(&upper, "123 -=+.") ==
                 XPainter_textWidth(&plain, "123 -=+."),
                 "AllUppercase 下数字/符号串宽度不变");
    /* 超长（> 256B 栈缓冲）走堆路径：宽度仍与字面大写串一致。
       400 字节纯 ASCII。 */
    {
        char longLower[401];
        char longUpper[401];
        int i;
        for (i = 0; i < 400; ++i)
        {
            longLower[i] = (char)('a' + (i % 26));
            longUpper[i] = xpc_refUpper(longLower[i]);
        }
        longLower[400] = '\0';
        longUpper[400] = '\0';
        XQ_CHECK_MSG(XPainter_textWidth(&upper, longLower) ==
                     XPainter_textWidth(&plain, longUpper),
                     "400B 超长文本堆路径宽度 == 字面大写串宽度");
    }
    /* 超长多字节（200 x é = 400B，全部 2 字节码点）堆路径：
       逐码点等宽求和 -> 总宽 == 200 x É。 */
    {
        char accents[401];
        int i;
        for (i = 0; i < 200; ++i)
        {
            accents[2 * i] = (char)0xC3;
            accents[2 * i + 1] = (char)0xA9;
        }
        accents[400] = '\0';
        XQ_CHECK_MSG(XPainter_textWidth(&upper, accents) ==
                     200 * XPainter_textWidth(&plain, "\xC3\x89"),
                     "200 x é 堆路径宽度 == 200 x É（2 字节码点等长映射）");
    }
    XClassDeinit((XClass*)&plain);
    XClassDeinit((XClass*)&upper);
}

/* ==================== Capitalize：每词首大写、其余保持原样 ==================== */

XQ_TEST(XPainterText, capitalizeWordStarts)
{
    XFont plain;
    XFont cap;
    xpc_initFont(&plain, XFont_MixedCase);
    xpc_initFont(&cap, XFont_Capitalize);
    /* 任务书锁定项：'ab1' -> 'Ab1' 口径。 */
    XQ_CHECK_MSG(XPainter_textWidth(&cap, "ab1") ==
                 XPainter_textWidth(&plain, "Ab1"),
                 "Capitalize 下 \"ab1\" 宽度口径 == \"Ab1\"");
    /* Qt 原文（qtextengine.cpp:82-116）：每个词首打 Uppercase、其余
       旗标不变 -> "hello world" -> "Hello World"（每词，不止串首）。 */
    XQ_CHECK_MSG(XPainter_textWidth(&cap, "hello world") ==
                 XPainter_textWidth(&plain, "Hello World"),
                 "Capitalize 每词首大写（qtextengine.cpp:82-116 词边界口径）");
    /* 其余字符**保持原样**：已有大写 'B' 不被小写化 -> "aB1" -> "AB1"。
       （任务书转抄短语「其余小写」与 Qt 原文不符，按现场读到的原文
       断言，见 XPainter.c 助手块注登记。） */
    XQ_CHECK_MSG(XPainter_textWidth(&cap, "aB1") ==
                 XPainter_textWidth(&plain, "AB1"),
                 "Capitalize 下 \"aB1\" == \"AB1\"（其余保持原样不强制小写）");
    /* UAX#29 WB10：数字 x 字母不断词 -> "1ab" 的 'a' 不是词首，
       全串不变。 */
    XQ_CHECK_MSG(XPainter_textWidth(&cap, "1ab") ==
                 XPainter_textWidth(&plain, "1ab"),
                 "Capitalize 下 \"1ab\" 不变（WB10 数字与字母连词）");
    /* 标点起词：前一字符非字母/数字 -> 后随字母是词首。 */
    XQ_CHECK_MSG(XPainter_textWidth(&cap, "(ab)") ==
                 XPainter_textWidth(&plain, "(Ab)"),
                 "Capitalize 下 \"(ab)\" == \"(Ab)\"（标点后词首）");
    /* Latin-1 词首：é -> É。 */
    XQ_CHECK_MSG(XPainter_textWidth(&cap, "\xC3\xA9" "a") ==
                 XPainter_textWidth(&plain, "\xC3\x89" "a"),
                 "Capitalize 下 \"éa\" == \"Éa\"（Latin-1 词首映射）");
    XClassDeinit((XClass*)&plain);
    XClassDeinit((XClass*)&cap);
}

/* ==================== SmallCaps：小写 -> 大写形态（宽度=全大写串） ======== */

XQ_TEST(XPainterText, smallCapsUpperForm)
{
    XFont plain;
    XFont small;
    xpc_initFont(&plain, XFont_MixedCase);
    xpc_initFont(&small, XFont_SmallCaps);
    /* qtextengine.cpp:140-164：小写段打 SmallCaps（后转大写）、大写段
       原样；qfont.cpp:260-269：SmallCaps 与 AllUppercase 同走 toUpper。
       X 无 0.7 小号字形通道（qfont.cpp:271-284 渲染层缩放），宽度口径
       == 全大写串；字形不缩放为登记的有界差异。 */
    XQ_CHECK_MSG(XPainter_textWidth(&small, "abc") ==
                 XPainter_textWidth(&plain, "ABC"),
                 "SmallCaps 下 \"abc\" 宽度 == \"ABC\"（大写形态口径）");
    XQ_CHECK_MSG(XPainter_textWidth(&small, "ABC") ==
                 XPainter_textWidth(&plain, "ABC"),
                 "SmallCaps 下已大写 \"ABC\" 宽度不变");
    XQ_CHECK_MSG(XPainter_textWidth(&small, "aBc") ==
                 XPainter_textWidth(&plain, "ABC"),
                 "SmallCaps 下混合 \"aBc\" == \"ABC\"");
    XClassDeinit((XClass*)&plain);
    XClassDeinit((XClass*)&small);
}

/* ==================== MixedCase 缺省回归护栏 ==================== */

XQ_TEST(XPainterText, mixedCaseRegressionGuard)
{
    XFont plain;
    XFont upper;
    int wa;
    int wA;
    bool distinct;
    xpc_initFont(&plain, XFont_MixedCase);
    xpc_initFont(&upper, XFont_AllUppercase);
    wa = XPainter_textWidth(&plain, "a");
    wA = XPainter_textWidth(&plain, "A");
    distinct = (wa != wA);
    /* 前提断言：XFontOutlineCommon 为比例字体（a/A 步进可区分）。
       等宽回退时下方的「不相等」护栏退化为恒真等式，此断言把它标红
       防空洞化（DPR 用例同款家族可用性前提）。 */
    XQ_CHECK_MSG(distinct, "前提：缺省家族 a/A 步进可区分（比例字体）");
    /* 缺省护栏核心：MixedCase 不做变换 -> "aBc" 的宽度 != AllUppercase
       口径（= "ABC"）。若实现把 MixedCase 误走变换，此断言爆红。 */
    XQ_CHECK_MSG(XPainter_textWidth(&plain, "aBc") !=
                 XPainter_textWidth(&upper, "aBc"),
                 "MixedCase 缺省宽度 != AllUppercase 口径（缺省零变换护栏）");
    /* 全链 vs 区间链交叉核对：整串宽度 == [0,13) 区间宽度（两条不同
       实现路径，等长映射下必须一致；13 = "aBc 中é 12" 的字节数）。 */
    XQ_CHECK_MSG(XPainter_textWidth(&plain, "aBc 中\xC3\xA9 12") ==
                 XPainter_textWidthRange(&plain, "aBc 中\xC3\xA9 12", 0, 13),
                 "MixedCase 整串宽度 == 全区间宽度（整串/区间两链一致）");
    XClassDeinit((XClass*)&plain);
    XClassDeinit((XClass*)&upper);
}

/* ==================== 非 ASCII 不崩不越界 + 区间不变量 ==================== */

XQ_TEST(XPainterText, nonAsciiSafetyAndRange)
{
    XFont plain;
    XFont upper;
    xpc_initFont(&plain, XFont_MixedCase);
    xpc_initFont(&upper, XFont_AllUppercase);
    /* 中文（表外码点原样）：宽度口径 == 字面大写串、不崩。 */
    XQ_CHECK_MSG(XPainter_textWidth(&upper, "中文Abc") ==
                 XPainter_textWidth(&plain, "中文ABC"),
                 "AllUppercase 下中文原样、字母映射（\"中文Abc\"->\"中文ABC\"）");
    XQ_CHECK_MSG(XPainter_textWidth(&plain, "中文Abc") ==
                 XPainter_textWidth(&plain, "中文Abc"),
                 "MixedCase 下中文宽度自洽");
    /* 无效 UTF-8（悬垂首字节 0xC3 后跟 ASCII 'x'）：不崩不越界；可恢复
       字符仍映射 -> Upper 口径 == 字面 "\xC3X"（0xC3 字节照抄、'x' 映射
       成 'X'）。 */
    {
        const char broken[] = {(char)0xC3, 'x', '\0'};
        XQ_CHECK_MSG(XPainter_textWidth(&upper, broken) ==
                     XPainter_textWidth(&plain, "\xC3X"),
                     "无效 UTF-8 序列不崩；原字节照抄、后随字母仍映射");
    }
    /* 字节区间不变量：变换前后码点边界一致 -> textWidthRange 的
       startByte/endByte 可原样沿用。区间 [1,4) 覆盖 "abc"：
       Upper 口径 == Plain 字面 "XABCZ" 同区间（若变换移动了字节
       边界，区间会错位到别的字符、宽度对不上）。 */
    XQ_CHECK_MSG(XPainter_textWidthRange(&upper, "xabcz", 1, 4) ==
                 XPainter_textWidthRange(&plain, "XABCZ", 1, 4),
                 "textWidthRange 字节区间在变换下不错位（[1,4)==\"ABC\"）");
    /* 同区间下变换确实生效（比例字体口径：!= 未变换原文区间）。 */
    XQ_CHECK_MSG(XPainter_textWidthRange(&upper, "xabcz", 1, 4) !=
                 XPainter_textWidthRange(&plain, "xabcz", 1, 4),
                 "textWidthRange 下 AllUppercase 与原文区间宽度可区分");
    /* 区间含多字节码点（中 占 3 字节）不越界：区间 [0,5) 覆盖全串
       "中ab"（5 字节），Upper 口径 == "中AB"。 */
    XQ_CHECK_MSG(XPainter_textWidthRange(&upper, "中ab", 0, 5) ==
                 XPainter_textWidthRange(&plain, "中AB", 0, 5),
                 "textWidthRange 多字节区间口径一致（\"中ab\"[0,5)==\"中AB\"）");
    XClassDeinit((XClass*)&plain);
    XClassDeinit((XClass*)&upper);
}

/* ==================== 像素级同源：绘制路径消费变换后文本 ==================== */

XQ_TEST(XPainterText, pixelSameSourceRendering)
{
    XFont plain;
    XFont upper;
    xpc_initFont(&plain, XFont_MixedCase);
    xpc_initFont(&upper, XFont_AllUppercase);
    /* 渲染确定性前提（像素比较有效性的基线）。 */
    xpc_checkPixelsEqual(&plain, "Hello World", &plain, "Hello World",
                         "同字体同文本渲染逐字节确定（像素比较前提）");
    /* 绘制与度量同源（qfontmetrics.cpp:381/437 的度量侧消费同款）：
       Upper 字体画 "ab1" 的像素必须与 Plain 字体画字面 "AB1" 逐字节
       相等——若绘制侧未消费变换，"ab1" 画的是小写字形，比例字体下
       与 "AB1" 必然不等。 */
    xpc_checkPixelsEqual(&upper, "ab1", &plain, "AB1",
                         "Upper(\"ab1\") 渲染像素 == Plain(\"AB1\")（绘制同源）");
    /* Capitalize 像素口径：Cap("hello world") == Plain("Hello World")。 */
    {
        XFont cap;
        xpc_initFont(&cap, XFont_Capitalize);
        xpc_checkPixelsEqual(&cap, "hello world", &plain, "Hello World",
                             "Capitalize(\"hello world\") 像素 == "
                             "Plain(\"Hello World\")（绘制同源）");
        XClassDeinit((XClass*)&cap);
    }
    /* MixedCase 渲染回归护栏：Plain("aB") != Upper("aB")（比例字体下
       若缺省被误变换两图会变相等）。 */
    {
        XImage imgA;
        XImage imgB;
        bool okA = xpc_renderText(&plain, "aB", &imgA);
        bool okB = xpc_renderText(&upper, "aB", &imgB);
        if (okA && okB)
        {
            XQ_CHECK_MSG(!xpc_imagesEqual(&imgA, &imgB),
                         "MixedCase(\"aB\") 渲染像素 != Upper 口径（缺省护栏）");
        }
        else
        {
            xq_fail_at(__FILE__, __LINE__,
                       "缺省护栏像素用例渲染失败（okA=%d okB=%d）",
                       okA ? 1 : 0, okB ? 1 : 0);
        }
        XClassDeinit((XClass*)&imgA);
        XClassDeinit((XClass*)&imgB);
    }
    XClassDeinit((XClass*)&plain);
    XClassDeinit((XClass*)&upper);
}

#endif /* XGUI_ON && XPAINTER_ON */
