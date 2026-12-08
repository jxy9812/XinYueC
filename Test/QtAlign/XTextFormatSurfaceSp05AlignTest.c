/**
 * @file       XTextFormatSurfaceSp05AlignTest.c
 * @brief      [SP-05 2026-12-05] XTDCharFormat 属性面补齐（上划线/字距/
 *             词距）+ CSS 子集扩展（兄弟组合器 `+`/`~`、text-decoration
 *             列表、letter-spacing/word-spacing）+ XPlainTextEdit
 *             mergeCurrentCharFormat 选区落格式的回归锁。
 *
 * @details    对齐依据（Qt 6.8.3 原文）：
 *             - 属性键：FontOverline=0x2006、FontLetterSpacing=0x1FE1、
 *               FontWordSpacing=0x1FE2、FontLetterSpacingType=0x1FE9
 *               （qtextformat.h:104-137）；QFont::SpacingType 两档
 *               PercentageSpacing=0 / AbsoluteSpacing=1（qfont.h:107-110）；
 *             - QTextCharFormat::setFont 把 QFont 的 overline/letterSpacing/
 *               wordSpacing 映射为上述属性（qtextformat.cpp:2100-2140）；
 *             - 消费端：XPainter 逐字形附加字距/词距
 *               （painterFontExtraAdvance，XPainter.c:15663-15692）与
 *               上划线绘制（painterDrawStrikeOverline，
 *               XPainter.c:21092-21109）；HTML 导出 text-decoration:overline
 *               （qtextdocument.cpp:2596-2628）；
 *             - CSS：QCss extractFont 支持 letter-spacing（em ⇒ 百分比
 *               (v+1)*100 / px ⇒ 绝对）、word-spacing（px）与
 *               text-decoration 值列表（qcssparser.cpp:1235-1293）；
 *               isInheritable 含 LetterSpacing/WordSpacing
 *               （qcssparser.cpp:380-383）；
 *             - 兄弟组合器：QTextHtmlStyleSelector::previousSiblingNode
 *               （qtexthtmlparser.cpp:1992-2006，顶层 parent==0 返回空 ⇒
 *               `p + p` 在顶层不匹配）+ QCss
 *               MatchNextSelectorIfDirectAdjecent/IndirectAdjecent
 *               （qcssparser.cpp:2078-2105）。本机 Qt 6.8.0 offscreen 探针
 *               （/tmp/qtprobe_sp05）逐条实测：div 内 `p + p`/`p ~ p` 命中、
 *               顶层 `p + p` 不命中、文本空白不阻断兄弟关系、span 会阻断
 *               `p + p`；
 *             - 选区合并：QWidgetTextControl::mergeCurrentCharFormat →
 *               QTextCursor::mergeCharFormat，有选区走
 *               QTextDocumentPrivate::setCharFormat(MergeFormat)
 *               （qwidgettextcontrol.cpp:3082-3087 / qtextcursor.cpp:
 *               1917-1932 / qtextdocument_p.cpp:659-729）。
 *
 *             有界子集（用例内逐条登记）：
 *             - CSS 兄弟窗口每层最近 8 个已开元素兄弟（`~` 的有界子集；
 *               `+` 恒精确）；void 标签（br）仍按既有解析器行为压栈。
 *             - XPlainTextEdit 的平铺模型不渲染富格式，且内容变更时镜像
 *               文档按纯文本重建（格式丢失）——本文件锁「合并后可查」，
 *               不锁渲染/持久。
 * @note       C99；所有对象释放，漏删即运行器判 [LEAK]。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XTEXTDOCUMENT_ON

#include "XClass.h"
#include "XFont.h"
#include "XImage.h"
#include "XString.h"
#include "XTextDocument.h"
#include "XTextDocumentLayout.h"
#include "XTextFormat.h"
#include "XMemory.h"

#if XINPUTMETHOD_ON
#include "XPlainTextEdit.h"
#include "XTextControl.h"
#endif

#include <math.h>
#include <string.h>
#include <stdio.h>

/* ==================== 测试脚手架 ==================== */

/** @brief 释放 charFormatAt 输出里的字符串字段（其余为纯值）。 */
static void sp05_freeXtd(XTDCharFormat* f)
{
    if (!f) return;
    if (f->fontFamily) {
        XClassDelete((XClass*)f->fontFamily);
        f->fontFamily = NULL;
    }
    if (f->anchorHref) {
        XClassDelete((XClass*)f->anchorHref);
        f->anchorHref = NULL;
    }
}

/** @brief 文档内第 n 个**有文本**的片段（跨块扫描；块级标签会把正文推后）。 */
static const XTDFragment* sp05_inked(XTextDocument* doc, int n)
{
    int i;
    int seen = 0;
    if (!doc) return NULL;
    for (i = 0; i < XTextDocument_blockCount(doc); ++i) {
        const XTDBlock* blk = XTextDocument_findBlockByNumber(doc, i);
        int j;
        if (!blk) continue;
        for (j = 0; j < blk->fragmentCount; ++j) {
            const char* t = blk->fragments[j].text
                                ? XString_toUtf8(blk->fragments[j].text)
                                : NULL;
            if (!t || !t[0]) continue;
            if (seen == n) return &blk->fragments[j];
            ++seen;
        }
    }
    return NULL;
}

/** @brief 按文本内容找片段（相邻同格式文本会被解析器合并成一个片段，
 *         如 `<p>a</p><span>x</span>` 的 "ax" ⇒ 不能按第 n 个片段定位）。 */
static const XTDFragment* sp05_findText(XTextDocument* doc, const char* needle)
{
    int i;
    if (!doc || !needle) return NULL;
    for (i = 0; i < XTextDocument_blockCount(doc); ++i) {
        const XTDBlock* blk = XTextDocument_findBlockByNumber(doc, i);
        int j;
        if (!blk) continue;
        for (j = 0; j < blk->fragmentCount; ++j) {
            const char* t = blk->fragments[j].text
                                ? XString_toUtf8(blk->fragments[j].text)
                                : NULL;
            if (t && strcmp(t, needle) == 0) return &blk->fragments[j];
        }
    }
    return NULL;
}

/** @brief 16px 框架轮廓字体（与其它文本对齐用例同族同字号）。 */
static void sp05_makeFont(XFont* font)
{
    XFont_init(font);
    XFont_setFamily(font, "XFontOutlineCommon");
    XFont_setPixelSize(font, 16);
}

/** @brief 文档 + 文档自带布局器（调用方删除文档）。 */
static XTextDocument* sp05_makeDoc(void)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocumentLayout* lay;
    XFont font;
    if (!doc) return NULL;
    lay = XTextDocument_documentLayout(doc);
    if (lay) {
        sp05_makeFont(&font);
        XTextDocumentLayout_setFont(lay, &font);
        XClassDeinit((XClass*)&font);
    }
    return doc;
}

/** @brief 文档布局器按页出图（400×60、零边距）。 */
static bool sp05_drawDoc(XTextDocument* doc, XImage* image)
{
    XTextDocumentLayout* lay;
    XSizeF size;
    if (!doc || !image) return false;
    lay = XTextDocument_documentLayout(doc);
    if (!lay) return false;
    XTextDocument_setDocumentMargin(doc, 0.0);
    size.width = 400;
    size.height = 60;
    XTextDocumentLayout_setPageSize(lay, size);
    XTextDocumentLayout_setPageMargins(lay, 0, 0, 0, 0);
    return XTextDocumentLayout_drawToImage(lay, 0, image);
}

/** @brief 非白像素包围盒（无墨返回 false）。 */
static bool sp05_inkBox(XImage* image, int* minX, int* maxX,
                        int* minY, int* maxY)
{
    int x;
    int y;
    int x0 = -1, x1 = -1, y0 = -1, y1 = -1;
    if (!image) return false;
    for (y = 0; y < XImage_height(image); ++y) {
        for (x = 0; x < XImage_width(image); ++x) {
            if (XImage_pixel(image, x, y) == 0xFFFFFFFFu) continue;
            if (x0 < 0 || x < x0) x0 = x;
            if (x1 < 0 || x > x1) x1 = x;
            if (y0 < 0 || y < y0) y0 = y;
            if (y1 < 0 || y > y1) y1 = y;
        }
    }
    if (x0 < 0) return false;
    if (minX) *minX = x0;
    if (maxX) *maxX = x1;
    if (minY) *minY = y0;
    if (maxY) *maxY = y1;
    return true;
}

/* ==================== ① 属性键往返（XTDCharFormat ⇄ XTextFormat） ========= */

/**
 * @brief 上划线/字距/词距在转换桥上往返（属性键 + 值 + 类型）。
 * @details Qt 键值：FontOverline=0x2006（bool）、FontLetterSpacing=0x1FE1
 *          （double）、FontLetterSpacingType=0x1FE9（int，0=百分比/
 *          1=绝对）、FontWordSpacing=0x1FE2（double）。
 */
XQ_TEST(XTextFormatSurface, charFormatSpacingRoundTrip)
{
    XTDCharFormat src;
    XTextFormat tf;
    XTDCharFormat back;

    XMemset(&src, 0, sizeof(src));
    src.overline = 1;
    src.letterSpacingSet = 1;
    src.letterSpacingAbsolute = 0;
    src.letterSpacingValue = 150.0f;
    src.wordSpacingSet = 1;
    src.wordSpacingValue = 4.0f;

    XMemset(&tf, 0, sizeof(tf));
    XTextFormat_init(&tf, XTextFormatType_CharFormat);
    XTextDocument_charFormatToTextFormat(&tf, &src);
    XQ_CHECK(XTextFormat_hasProperty(&tf, XTextFormatProperty_FontOverline));
    XQ_CHECK(XTextFormat_boolProperty(&tf, XTextFormatProperty_FontOverline));
    XQ_CHECK(XTextFormat_hasProperty(
        &tf, XTextFormatProperty_FontLetterSpacing));
    XQ_CHECK_MSG(fabs(XTextFormat_doubleProperty(
                          &tf, XTextFormatProperty_FontLetterSpacing) -
                      150.0) < 1e-6,
                 "字距值应=150");
    XQ_EQ_I64(XTextFormat_intProperty(
                  &tf, XTextFormatProperty_FontLetterSpacingType),
              0); /* PercentageSpacing */
    XQ_CHECK(XTextFormat_hasProperty(&tf,
                                     XTextFormatProperty_FontWordSpacing));
    XQ_CHECK_MSG(fabs(XTextFormat_doubleProperty(
                          &tf, XTextFormatProperty_FontWordSpacing) -
                      4.0) < 1e-6,
                 "词距值应=4");

    XMemset(&back, 0, sizeof(back));
    XTextDocument_textFormatToCharFormat(&back, &tf);
    XQ_CHECK(back.overline == 1u);
    XQ_CHECK(back.letterSpacingSet == 1u);
    XQ_CHECK(back.letterSpacingAbsolute == 0u);
    XQ_CHECK_MSG(fabs((double)back.letterSpacingValue - 150.0) < 1e-6,
                 "回读字距值应=150（实得 %f）", (double)back.letterSpacingValue);
    XQ_CHECK(back.wordSpacingSet == 1u);
    XQ_CHECK_MSG(fabs((double)back.wordSpacingValue - 4.0) < 1e-6,
                 "回读词距值应=4（实得 %f）", (double)back.wordSpacingValue);
    sp05_freeXtd(&back);
    XTextFormat_deinit(&tf);

    /* 绝对档：type=1（QFont::AbsoluteSpacing）。 */
    XMemset(&src, 0, sizeof(src));
    src.letterSpacingSet = 1;
    src.letterSpacingAbsolute = 1;
    src.letterSpacingValue = 3.0f;
    XMemset(&tf, 0, sizeof(tf));
    XTextFormat_init(&tf, XTextFormatType_CharFormat);
    XTextDocument_charFormatToTextFormat(&tf, &src);
    XQ_EQ_I64(XTextFormat_intProperty(
                  &tf, XTextFormatProperty_FontLetterSpacingType),
              1);
    XMemset(&back, 0, sizeof(back));
    XTextDocument_textFormatToCharFormat(&back, &tf);
    XQ_CHECK(back.letterSpacingSet == 1u && back.letterSpacingAbsolute == 1u);
    XQ_CHECK_MSG(fabs((double)back.letterSpacingValue - 3.0) < 1e-6,
                 "绝对字距应=3（实得 %f）", (double)back.letterSpacingValue);
    sp05_freeXtd(&back);
    XTextFormat_deinit(&tf);
}

/**
 * @brief 未设位不落表：空格式转换后**没有**字距/词距键（hasProperty
 *        false ⇒ 回落到字体缺省，与显式 0 可辨）；上划线 false 同样不落键
 *        （反向桥 boolProperty 缺省 false，行为等价）。
 */
XQ_TEST(XTextFormatSurface, unsetSpacingNotLanded)
{
    XTDCharFormat src;
    XTextFormat tf;
    XTDCharFormat back;

    XMemset(&src, 0, sizeof(src));
    XMemset(&tf, 0, sizeof(tf));
    XTextFormat_init(&tf, XTextFormatType_CharFormat);
    XTextDocument_charFormatToTextFormat(&tf, &src);
    XQ_CHECK(!XTextFormat_hasProperty(
        &tf, XTextFormatProperty_FontLetterSpacing));
    XQ_CHECK(!XTextFormat_hasProperty(
        &tf, XTextFormatProperty_FontLetterSpacingType));
    XQ_CHECK(!XTextFormat_hasProperty(&tf,
                                      XTextFormatProperty_FontWordSpacing));
    XQ_CHECK(!XTextFormat_hasProperty(&tf, XTextFormatProperty_FontOverline));

    XMemset(&back, 0, sizeof(back));
    XTextDocument_textFormatToCharFormat(&back, &tf);
    XQ_CHECK(back.letterSpacingSet == 0u);
    XQ_CHECK(back.wordSpacingSet == 0u);
    XQ_CHECK(back.overline == 0u);
    sp05_freeXtd(&back);
    XTextFormat_deinit(&tf);
}

/**
 * @brief 文档片段的属性往返：带 overline/字距/词距写入 → charFormatAt
 *        读回一致（渲染/导出消费的同一内联承载）。
 */
XQ_TEST(XTextFormatSurface, fragmentFormatCarried)
{
    XTextDocument* doc = XTextDocument_create();
    XTDCharFormat fmt;
    XTDCharFormat out;

    XQ_REQUIRE(doc != NULL);
    XMemset(&fmt, 0, sizeof(fmt));
    fmt.overline = 1;
    fmt.letterSpacingSet = 1;
    fmt.letterSpacingAbsolute = 1;
    fmt.letterSpacingValue = 2.0f;
    fmt.wordSpacingSet = 1;
    fmt.wordSpacingValue = 5.0f;
    XTextDocument_appendText(doc, "abc", &fmt);

    XMemset(&out, 0, sizeof(out));
    XTextDocument_charFormatAt(doc, 1, &out);
    XQ_CHECK(out.overline == 1u);
    XQ_CHECK(out.letterSpacingSet == 1u);
    XQ_CHECK(out.letterSpacingAbsolute == 1u);
    XQ_CHECK_MSG(fabs((double)out.letterSpacingValue - 2.0) < 1e-6,
                 "片段字距应=2（实得 %f）", (double)out.letterSpacingValue);
    XQ_CHECK(out.wordSpacingSet == 1u);
    XQ_CHECK_MSG(fabs((double)out.wordSpacingValue - 5.0) < 1e-6,
                 "片段词距应=5（实得 %f）", (double)out.wordSpacingValue);
    sp05_freeXtd(&out);
    XClassDelete((XClass*)doc);
}

/**
 * @brief HTML 导出/回读：toHtml 写上划线（text-decoration:overline），
 *        setHtml 回读后片段仍有 overline（Qt 导出/解析同键）。
 */
XQ_TEST(XTextFormatSurface, htmlRoundTripOverline)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocument* back = XTextDocument_create();
    XTDCharFormat fmt;
    const XTDFragment* f;
    char* html;

    XQ_REQUIRE(doc != NULL && back != NULL);
    XMemset(&fmt, 0, sizeof(fmt));
    fmt.overline = 1;
    XTextDocument_appendText(doc, "abc", &fmt);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "text-decoration:overline") != NULL,
                 "toHtml 应写上划线：%s", html);
    XTextDocument_setHtml(back, html);
    f = sp05_inked(back, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.overline == 1u,
                 "setHtml 回读应保留上划线（实得 %d）", (int)f->fmt.overline);
    XFree_System(html);
    XClassDelete((XClass*)back);
    XClassDelete((XClass*)doc);
}

/* ==================== ①b 选区落格式的跨块路径（复核修复锁） ============ */

/**
 * @brief 多块选区的格式覆盖必须刷到**首块尾段**（[SP-05 复核修复]）。
 * @details 旧实现先在劈分前取首块 endFi=旧 fragmentCount，bi1<bi2 时
 *          劈分新生成的尾片段落在 [startFi, endFi) 之外 -> 只刷到后面的
 *          块。Qt QTextCursor::mergeCharFormat 跨块时经
 *          QTextDocumentPrivate::setCharFormat 逐片段合并
 *          （qtextcursor.cpp:1917-1932 / qtextdocument_p.cpp:659-729）。
 *          "ab\ncd" 选 [1,4) 必须同时刷 b（块 0 尾）与 c（块 1 首）。
 */
XQ_TEST(XTextDocument, setCharFormatRangeAcrossBlocks)
{
    XTextDocument* doc = XTextDocument_create();
    XTextCharFormat fmt;
    XTDCharFormat at;
    int applied;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setPlainText(doc, "ab\ncd");
    fmt = XTextCharFormat_make();
    XTextCharFormat_setFontWeight(&fmt, 700);
    XTextCharFormat_setFontOverline(&fmt, true);

    applied = XTextDocument_setCharFormatRange(doc, 1, 3, &fmt, true);
    XQ_EQ_I64(applied, 2); /* b（块0尾）+ c（块1首） */

    /* charFormatAt 取「光标前一字符」格式：pos2->b、pos4->c。 */
    XMemset(&at, 0, sizeof(at));
    XTextDocument_charFormatAt(doc, 2, &at);
    XQ_CHECK_MSG(at.bold && at.overline,
                 "多块选区首块尾字符 b 应被刷（bold=%d overline=%d）",
                 (int)at.bold, (int)at.overline);
    sp05_freeXtd(&at);
    XMemset(&at, 0, sizeof(at));
    XTextDocument_charFormatAt(doc, 4, &at);
    XQ_CHECK_MSG(at.bold && at.overline,
                 "多块选区第二块首字符 c 应被刷（bold=%d overline=%d）",
                 (int)at.bold, (int)at.overline);
    sp05_freeXtd(&at);
    XMemset(&at, 0, sizeof(at));
    XTextDocument_charFormatAt(doc, 0, &at); /* 块首 -> a */
    XQ_CHECK_MSG(!at.bold && !at.overline, "选区外的 a 不得被刷");
    sp05_freeXtd(&at);
    XMemset(&at, 0, sizeof(at));
    XTextDocument_charFormatAt(doc, 5, &at); /* 前一字符 d */
    XQ_CHECK_MSG(!at.bold && !at.overline, "选区外的 d 不得被刷");
    sp05_freeXtd(&at);

    /* 单块跨片段（b + 块分隔符）：仍只刷 b 一个片段。 */
    applied = XTextDocument_setCharFormatRange(doc, 1, 2, &fmt, true);
    XQ_EQ_I64(applied, 1);
    XMemset(&at, 0, sizeof(at));
    XTextDocument_charFormatAt(doc, 2, &at);
    XQ_CHECK(at.bold && at.overline);
    sp05_freeXtd(&at);

    /* 复核探针同形（全新文档、未先劈分）：range(1,2) 覆盖 b+分隔符
     * 必须 applied=1（旧实现此处 applied=0 且 b 未刷）。 */
    {
        XTextDocument* fresh = XTextDocument_create();
        XQ_REQUIRE(fresh != NULL);
        XTextDocument_setPlainText(fresh, "ab\ncd");
        XQ_EQ_I64(XTextDocument_setCharFormatRange(fresh, 1, 2, &fmt, true),
                  1);
        XMemset(&at, 0, sizeof(at));
        XTextDocument_charFormatAt(fresh, 2, &at);
        XQ_CHECK_MSG(at.bold && at.overline,
                     "全新文档 range(1,2) 的 b 应被刷（bold=%d overline=%d）",
                     (int)at.bold, (int)at.overline);
        sp05_freeXtd(&at);
        XMemset(&at, 0, sizeof(at));
        XTextDocument_charFormatAt(fresh, 4, &at); /* 前一字符 c 不得被刷 */
        XQ_CHECK(!at.bold && !at.overline);
        sp05_freeXtd(&at);
        XClassDelete((XClass*)fresh);
    }

    XTextFormat_deinit(&fmt);
    XClassDelete((XClass*)doc);
}

/**
 * @brief 空操作区间（只覆盖块分隔符）不得推撤销步/置 modified。
 * @details 旧实现无条件 editBeforeChange/editAfterChange：纯分隔符选区
 *          留下一步空撤销并把文档标脏，SP-05 的选区合并路径使该行为在
 *          用户可达路径上出现。
 */
XQ_TEST(XTextDocument, setCharFormatRangeNoopKeepsUndoState)
{
    XTextDocument* doc = XTextDocument_create();
    XTextCharFormat fmt;
    int undoBefore;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setPlainText(doc, "ab\ncd");
    XTextDocument_clearUndoRedoStacks(doc, XTDStacks_UndoAndRedoStacks);
    XTextDocument_setModified(doc, false);
    undoBefore = XTextDocument_availableUndoSteps(doc);

    fmt = XTextCharFormat_make();
    XTextCharFormat_setFontWeight(&fmt, 700);
    /* range(2,1) 只覆盖块 0/1 之间的分隔符。 */
    XQ_EQ_I64(XTextDocument_setCharFormatRange(doc, 2, 1, &fmt, true), 0);
    XQ_CHECK_MSG(!XTextDocument_isModified(doc),
                 "空操作 setCharFormatRange 不得置 modified");
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), undoBefore);
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 0);

    XTextFormat_deinit(&fmt);
    XClassDelete((XClass*)doc);
}

/* ==================== ② 绘制消费（上划线 / 字距） ==================== */

/**
 * @brief 绘制消费锁：上划线让墨迹包围盒**上移**、绝对字距让墨迹**变宽**。
 * @details 走 XTextDocumentLayout_drawToImage（xtdl_fragFont 把片段格式
 *          落到 XFont；XPainter 按 XFont 装饰/字距绘制），非只查属性表。
 */
XQ_TEST(XTextFormatSurface, drawHonorsOverlineAndSpacing)
{
    XTextDocument* base;
    XTextDocument* over;
    XTextDocument* space;
    XImage imgBase;
    XImage imgOver;
    XImage imgSpace;
    XTDCharFormat fmt;
    int minYBase = 0, minYOver = 0;
    int maxXBase = 0, maxXSpace = 0;
    int minX = 0, minY = 0, maxY = 0;

    base = sp05_makeDoc();
    over = sp05_makeDoc();
    space = sp05_makeDoc();
    XQ_REQUIRE(base != NULL && over != NULL && space != NULL);

    XTextDocument_appendText(base, "xxxx", NULL);
    XMemset(&fmt, 0, sizeof(fmt));
    fmt.overline = 1;
    XTextDocument_appendText(over, "xxxx", &fmt);

    XTextDocument_appendText(space, "iiii", NULL);
    XMemset(&fmt, 0, sizeof(fmt));
    fmt.letterSpacingSet = 1;
    fmt.letterSpacingAbsolute = 1;
    fmt.letterSpacingValue = 12.0f;
    {
        XTextDocument* spaced = sp05_makeDoc();
        XQ_REQUIRE(spaced != NULL);
        XTextDocument_appendText(spaced, "iiii", &fmt);
        XImage_init_ex(&imgSpace, 400, 60, XImageFormat_ARGB32);
        XQ_REQUIRE(sp05_drawDoc(spaced, &imgSpace));
        XQ_REQUIRE(sp05_inkBox(&imgSpace, NULL, &maxXSpace, NULL, NULL));
        XImage_init_ex(&imgBase, 400, 60, XImageFormat_ARGB32);
        XQ_REQUIRE(sp05_drawDoc(base, &imgBase));
        XQ_REQUIRE(sp05_inkBox(&imgBase, NULL, &maxXBase, NULL, NULL));
        XImage_init_ex(&imgOver, 400, 60, XImageFormat_ARGB32);
        XQ_REQUIRE(sp05_drawDoc(over, &imgOver));
        XQ_REQUIRE(sp05_inkBox(&imgOver, NULL, NULL, &minYOver, NULL));
        XQ_REQUIRE(sp05_inkBox(&imgBase, NULL, NULL, &minYBase, NULL));
        XClassDelete((XClass*)spaced);
    }
    (void)minX;
    (void)minY;
    (void)maxY;
    /* 最后一个字形之后的附加步进不产生墨迹 ⇒ 实测增宽 < 4×12；
     * 但只要有字距消费就一定明显变宽（A/B：断掉字体接线两者相等）。 */
    XQ_CHECK_MSG(maxXSpace - maxXBase >= 12,
                 "绝对字距应让墨迹变宽 ≥12px（base=%d spaced=%d）",
                 maxXBase, maxXSpace);
    XQ_CHECK_MSG(minYOver < minYBase,
                 "上划线应让墨迹上移（base minY=%d over minY=%d）",
                 minYBase, minYOver);
    XClassDeinit((XClass*)&imgBase);
    XClassDeinit((XClass*)&imgOver);
    XClassDeinit((XClass*)&imgSpace);
    XClassDelete((XClass*)space);
    XClassDelete((XClass*)over);
    XClassDelete((XClass*)base);
}

/* ==================== ③ CSS 兄弟组合器（+ / ~） ==================== */

/** @brief 建文档 + 设缺省样式表 + 装载 HTML（调用方删除文档）。 */
static XTextDocument* sp05_makeStyled(const char* sheet, const char* html)
{
    XTextDocument* doc = XTextDocument_create();
    if (!doc) return NULL;
    XTextDocument_setDefaultStyleSheet(doc, sheet);
    XTextDocument_setHtml(doc, html);
    return doc;
}

/**
 * @brief 兄弟组合器命中：`div p + p` 命中紧邻前一个 p、`div p ~ p`
 *        命中任意前序 p、`div p + span` 命中 span、链式 `+` 可组合。
 * @details 探针（/tmp/qtprobe_sp05）：div 内兄弟关系按**元素**计（文本
 *          空白不阻断）；span 会阻断 `p + p`。本库每层保留最近 8 个兄弟
 *          （有界子集）。
 */
XQ_TEST(XTextDefaultSheet, siblingCombinators)
{
    XTextDocument* doc;
    const XTDFragment* f;

    /* 相邻兄弟：只有第二个 p 命中（span 阻断后面的 p + p）。 */
    doc = sp05_makeStyled("div p + p{color:#ff0000}",
                          "<div><p>a</p><p>b</p><span>x</span><p>c</p></div>");
    XQ_REQUIRE(doc != NULL);
    f = sp05_findText(doc, "a");
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFFFF0000u,
                 "a 不得命中 p + p（实得 0x%08X）", f->fmt.fgColor);
    f = sp05_findText(doc, "b");
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "b 应命中 div p + p（实得 0x%08X）", f->fmt.fgColor);
    f = sp05_findText(doc, "c");
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFFFF0000u,
                 "c 的前一个兄弟是 span，不得命中 p + p（实得 0x%08X）",
                 f->fmt.fgColor);
    XClassDelete((XClass*)doc);

    /* 一般兄弟：b、c 都命中（中间隔着 span）。 */
    doc = sp05_makeStyled("div p ~ p{color:#00ff00}",
                          "<div><p>a</p><p>b</p><span>x</span><p>c</p></div>");
    XQ_REQUIRE(doc != NULL);
    f = sp05_findText(doc, "b");
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF00FF00u,
                 "b 应命中 div p ~ p（实得 0x%08X）", f->fmt.fgColor);
    f = sp05_findText(doc, "c");
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF00FF00u,
                 "c 应命中 div p ~ p（实得 0x%08X）", f->fmt.fgColor);
    XClassDelete((XClass*)doc);

    /* `+` 的左复合选择器可带类、右复合选择器可命中非 p 元素。 */
    doc = sp05_makeStyled("div .x + span{color:#0000ff}",
                          "<div><p class=\"x\">a</p><span>b</span></div>");
    XQ_REQUIRE(doc != NULL);
    f = sp05_findText(doc, "b");
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF0000FFu,
                 "span 应命中 .x + span（实得 0x%08X）", f->fmt.fgColor);
    XClassDelete((XClass*)doc);

    /* 链式兄弟：`p + span + p` 命中第三个元素。 */
    doc = sp05_makeStyled("div p + span + p{color:#123456}",
                          "<div><p>a</p><span>x</span><p>b</p></div>");
    XQ_REQUIRE(doc != NULL);
    f = sp05_findText(doc, "b");
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF123456u,
                 "b 应命中 p + span + p（实得 0x%08X）", f->fmt.fgColor);
    XClassDelete((XClass*)doc);
}

/**
 * @brief 顶层兄弟不匹配（Qt previousSiblingNode 在 parent==0 时返回空）；
 *        显式 `<body>` 包裹后才匹配——与 Qt 6.8.0 探针逐条同口径。
 */
XQ_TEST(XTextDefaultSheet, siblingNeedsParentElement)
{
    XTextDocument* doc = sp05_makeStyled("p + p{color:#ff0000}",
                                         "<p>a</p><p>b</p>");
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    f = sp05_findText(doc, "b");
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFFFF0000u,
                 "顶层 p + p 不得命中（Qt parent==0；实得 0x%08X）",
                 f->fmt.fgColor);
    XClassDelete((XClass*)doc);

    doc = sp05_makeStyled("body p + p{color:#ff0000}",
                          "<body><p>a</p><p>b</p></body>");
    XQ_REQUIRE(doc != NULL);
    f = sp05_findText(doc, "b");
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "body 内 p + p 应命中（实得 0x%08X）", f->fmt.fgColor);
    XClassDelete((XClass*)doc);
}

/* ==================== ④ CSS 字距/词距/装饰列表 ==================== */

/**
 * @brief 缺省样式表：text-decoration 值列表（三线可组合）+
 *        letter-spacing/word-spacing 可继承到后代。
 */
XQ_TEST(XTextDefaultSheet, spacingAndDecorationDeclarations)
{
    XTextDocument* doc;
    const XTDFragment* f;

    doc = sp05_makeStyled(
        "div{letter-spacing:3px;word-spacing:4px}"
        "p{text-decoration:underline overline line-through}",
        "<div><p>a b</p></div>");
    XQ_REQUIRE(doc != NULL);
    f = sp05_inked(doc, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.underline && f->fmt.overline && f->fmt.strikeOut,
                 "text-decoration 列表应同时置三线（u=%d o=%d s=%d）",
                 (int)f->fmt.underline, (int)f->fmt.overline,
                 (int)f->fmt.strikeOut);
    XQ_CHECK_MSG(f->fmt.letterSpacingSet && f->fmt.letterSpacingAbsolute,
                 "letter-spacing:3px 应继承为绝对字距（set=%d abs=%d）",
                 (int)f->fmt.letterSpacingSet,
                 (int)f->fmt.letterSpacingAbsolute);
    XQ_CHECK_MSG(fabs((double)f->fmt.letterSpacingValue - 3.0) < 1e-6,
                 "继承字距应=3（实得 %f）", (double)f->fmt.letterSpacingValue);
    XQ_CHECK_MSG(f->fmt.wordSpacingSet &&
                     fabs((double)f->fmt.wordSpacingValue - 4.0) < 1e-6,
                 "继承词距应=4（实得 %f）", (double)f->fmt.wordSpacingValue);
    XClassDelete((XClass*)doc);

    /* 祖先的 letter-spacing 不泄漏到 div 之后的后代。 */
    doc = sp05_makeStyled("div{letter-spacing:3px}",
                          "<div><p>a</p></div><p>b</p>");
    XQ_REQUIRE(doc != NULL);
    f = sp05_findText(doc, "b");
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(!f->fmt.letterSpacingSet,
                 "div 外的 p 不得继承 letter-spacing");
    XClassDelete((XClass*)doc);

    /* 内联 style：em ⇒ 百分比档 (v+1)*100。 */
    doc = sp05_makeStyled(
        "",
        "<p style=\"letter-spacing:0.5em;word-spacing:5px;"
        "text-decoration:overline\">ab</p>");
    XQ_REQUIRE(doc != NULL);
    f = sp05_inked(doc, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.letterSpacingSet && !f->fmt.letterSpacingAbsolute,
                 "0.5em 应为百分比档（set=%d abs=%d）",
                 (int)f->fmt.letterSpacingSet,
                 (int)f->fmt.letterSpacingAbsolute);
    XQ_CHECK_MSG(fabs((double)f->fmt.letterSpacingValue - 150.0) < 1e-6,
                 "0.5em 应折 150%%（实得 %f）",
                 (double)f->fmt.letterSpacingValue);
    XQ_CHECK_MSG(f->fmt.wordSpacingSet &&
                     fabs((double)f->fmt.wordSpacingValue - 5.0) < 1e-6,
                 "word-spacing:5px 应=5（实得 %f）",
                 (double)f->fmt.wordSpacingValue);
    XQ_CHECK(f->fmt.overline == 1u);
    XClassDelete((XClass*)doc);
}

/* ==================== ⑤ mergeCurrentCharFormat 选区落格式 ==================== */

#if XINPUTMETHOD_ON

/**
 * @brief 有选区：modifier 合并进选区覆盖的镜像文档片段（可查），选区外
 *        不变；呼应 Qt QTextCursor::mergeCharFormat 的 setCharFormat
 *        (MergeFormat) 分支。
 */
XQ_TEST(XPlainTextEdit, mergeSelectionLandsOnDocument)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTextCharFormat modifier;
    XTDCharFormat head;
    XTDCharFormat mid;
    XTDCharFormat tail;

    XQ_REQUIRE(pte != NULL && pte->m_control != NULL);
    XPlainTextEdit_setPlainText(pte, "abcdef");
    doc = XPlainTextEdit_document(pte);
    XQ_REQUIRE(doc != NULL);

    /* 选区 [1,4) = "bcd"（光标在 4、锚点在 1）。 */
    XTextControl_setTextCursor(pte->m_control, 4, 1, false);
    modifier = XTextCharFormat_make();
    XTextCharFormat_setFontWeight(&modifier, 700);
    XTextCharFormat_setFontOverline(&modifier, true);
    XPlainTextEdit_mergeCurrentCharFormatEx(pte, &modifier);

    XMemset(&head, 0, sizeof(head));
    XMemset(&mid, 0, sizeof(mid));
    XMemset(&tail, 0, sizeof(tail));
    XTextDocument_charFormatAt(doc, 2, &mid);  /* 块中⇒前一字符 b（选中） */
    XTextDocument_charFormatAt(doc, 0, &head); /* 块首⇒片段 0 a（未选中） */
    XTextDocument_charFormatAt(doc, 5, &tail); /* 前一字符 e（未选中） */
    XQ_CHECK_MSG(mid.bold && mid.overline,
                 "选区内的 b 应带粗体+上划线（bold=%d overline=%d）",
                 (int)mid.bold, (int)mid.overline);
    XQ_CHECK_MSG(!head.bold && !head.overline,
                 "选区外的 a 不应被改（bold=%d overline=%d）",
                 (int)head.bold, (int)head.overline);
    XQ_CHECK_MSG(!tail.bold && !tail.overline,
                 "选区外的 e 不应被改（bold=%d overline=%d）",
                 (int)tail.bold, (int)tail.overline);
    sp05_freeXtd(&head);
    sp05_freeXtd(&mid);
    sp05_freeXtd(&tail);
    XTextFormat_deinit(&modifier);
    XClassDelete((XClass*)pte);
}

/**
 * @brief 跨块选区（多行）merge：首块尾段与第二块首段都必须落格式。
 * @details [SP-05 复核修复锁] 旧 setCharFormatRange 在多块选区漏刷首块
 *          尾段：QPlainTextEdit 选 [1,4) merge bold 后 b 仍是 400、只有 c
 *          变 700（复核探针 /tmp/sp05x/xpte_probe）。Qt 同选区 b/c 均
 *          bold（/tmp/sp05x/qt_pte3，qtextcursor.cpp:1917-1932）。
 */
XQ_TEST(XPlainTextEdit, mergeSelectionAcrossBlocks)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTextCharFormat modifier;
    XTDCharFormat b;
    XTDCharFormat c;
    XTDCharFormat a;
    XTDCharFormat d;

    XQ_REQUIRE(pte != NULL && pte->m_control != NULL);
    XPlainTextEdit_setPlainText(pte, "ab\ncd");
    doc = XPlainTextEdit_document(pte);
    XQ_REQUIRE(doc != NULL);
    /* 选区 [1,4) = b + 块分隔符 + c（光标 4、锚点 1）。 */
    XTextControl_setTextCursor(pte->m_control, 4, 1, false);
    modifier = XTextCharFormat_make();
    XTextCharFormat_setFontWeight(&modifier, 700);
    XTextCharFormat_setFontOverline(&modifier, true);
    XPlainTextEdit_mergeCurrentCharFormatEx(pte, &modifier);

    XMemset(&b, 0, sizeof(b));
    XMemset(&c, 0, sizeof(c));
    XMemset(&a, 0, sizeof(a));
    XMemset(&d, 0, sizeof(d));
    XTextDocument_charFormatAt(doc, 2, &b); /* 前一字符 b */
    XTextDocument_charFormatAt(doc, 4, &c); /* 前一字符 c */
    XTextDocument_charFormatAt(doc, 0, &a); /* 块首 a */
    XTextDocument_charFormatAt(doc, 5, &d); /* 前一字符 d */
    XQ_CHECK_MSG(b.bold && b.overline,
                 "跨块选区首块尾字符 b 应被刷（bold=%d overline=%d）",
                 (int)b.bold, (int)b.overline);
    XQ_CHECK_MSG(c.bold && c.overline,
                 "跨块选区第二块首字符 c 应被刷（bold=%d overline=%d）",
                 (int)c.bold, (int)c.overline);
    XQ_CHECK_MSG(!a.bold && !a.overline, "选区外的 a 不得被刷");
    XQ_CHECK_MSG(!d.bold && !d.overline, "选区外的 d 不得被刷");
    sp05_freeXtd(&a);
    sp05_freeXtd(&b);
    sp05_freeXtd(&c);
    sp05_freeXtd(&d);
    XTextFormat_deinit(&modifier);
    XClassDelete((XClass*)pte);
}

/**
 * @brief 无选区：只改当前插入格式（后续输入状态），既有文档片段不变。
 */
XQ_TEST(XPlainTextEdit, mergeNoSelectionKeepsDocument)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTextCharFormat modifier;
    XTextCharFormat cur;
    XTDCharFormat mid;

    XQ_REQUIRE(pte != NULL && pte->m_control != NULL);
    XPlainTextEdit_setPlainText(pte, "abcdef");
    doc = XPlainTextEdit_document(pte);
    XQ_REQUIRE(doc != NULL);
    XTextControl_setTextCursor(pte->m_control, 3, 3, false); /* 无选区 */

    modifier = XTextCharFormat_make();
    XTextCharFormat_setFontWeight(&modifier, 700);
    XTextCharFormat_setFontOverline(&modifier, true);
    XPlainTextEdit_mergeCurrentCharFormatEx(pte, &modifier);
    cur = XTextCharFormat_make();
    XPlainTextEdit_currentCharFormatEx(pte, &cur);
    XQ_CHECK_MSG(XTextCharFormat_fontWeight(&cur) >= 700,
                 "插入格式字重应=700（实得 %d）",
                 XTextCharFormat_fontWeight(&cur));
    XQ_CHECK_MSG(XTextCharFormat_fontOverline(&cur),
                 "插入格式应带上划线");

    XMemset(&mid, 0, sizeof(mid));
    XTextDocument_charFormatAt(doc, 2, &mid);
    XQ_CHECK_MSG(!mid.bold && !mid.overline,
                 "无选区 merge 不得改既有片段（bold=%d overline=%d）",
                 (int)mid.bold, (int)mid.overline);
    sp05_freeXtd(&mid);
    XTextFormat_deinit(&cur);
    XTextFormat_deinit(&modifier);
    XClassDelete((XClass*)pte);
}

#endif /* XINPUTMETHOD_ON */

/* ==================== [SP-05b 2026-12-06] capitalization/stretch ========= */

/**
 * @brief capitalization/stretch 在转换桥上往返（键 + 值 + 已设位）。
 * @details Qt 键 FontCapitalization=0x1FE0（int 0..4）、FontStretch=0x1FEA
 *          （int 百分比），qtextformat.h:138/:148；未设位不落表。
 */
XQ_TEST(XTextFormatSurface, capitalizationStretchRoundTrip)
{
    XTDCharFormat src;
    XTextFormat tf;
    XTDCharFormat back;

    XMemset(&src, 0, sizeof(src));
    src.capitalizationSet = 1;
    src.capitalization = 1u; /* XFont_AllUppercase */
    src.stretchSet = 1;
    src.stretchValue = 125;  /* XFont_Expanded */

    XMemset(&tf, 0, sizeof(tf));
    XTextFormat_init(&tf, XTextFormatType_CharFormat);
    XTextDocument_charFormatToTextFormat(&tf, &src);
    XQ_CHECK(XTextFormat_hasProperty(
        &tf, XTextFormatProperty_FontCapitalization));
    XQ_EQ_I64(XTextFormat_intProperty(
                  &tf, XTextFormatProperty_FontCapitalization),
              1);
    XQ_CHECK(XTextFormat_hasProperty(&tf, XTextFormatProperty_FontStretch));
    XQ_EQ_I64(XTextFormat_intProperty(&tf, XTextFormatProperty_FontStretch),
              125);

    XMemset(&back, 0, sizeof(back));
    XTextDocument_textFormatToCharFormat(&back, &tf);
    XQ_CHECK(back.capitalizationSet == 1u);
    XQ_EQ_I64(back.capitalization, 1);
    XQ_CHECK(back.stretchSet == 1u);
    XQ_EQ_I64(back.stretchValue, 125);
    sp05_freeXtd(&back);
    XTextFormat_deinit(&tf);

    /* 未设位：空格式转换后两键都不落，回读仍未设。 */
    XMemset(&src, 0, sizeof(src));
    XMemset(&tf, 0, sizeof(tf));
    XTextFormat_init(&tf, XTextFormatType_CharFormat);
    XTextDocument_charFormatToTextFormat(&tf, &src);
    XQ_CHECK(!XTextFormat_hasProperty(
        &tf, XTextFormatProperty_FontCapitalization));
    XQ_CHECK(!XTextFormat_hasProperty(&tf, XTextFormatProperty_FontStretch));
    XMemset(&back, 0, sizeof(back));
    XTextDocument_textFormatToCharFormat(&back, &tf);
    XQ_CHECK(back.capitalizationSet == 0u && back.stretchSet == 0u);
    sp05_freeXtd(&back);
    XTextFormat_deinit(&tf);
}

/**
 * @brief [族1/3] AllUppercase：绘制取字可见变换（逐像素对比）。
 * @details 只覆盖 caps==1（XFont_AllUppercase）这一族；全小写 caps==2 与
 *          首字母大写 caps==4 分别由 drawHonorsAllLowercase /
 *          drawHonorsCapitalizeWords 两条用例覆盖（每族一条，落实
 *          AGENTS.md「族分派必须有每族一条测试」纪律）。
 *          Qt qtextengine.cpp:42-54 按 capitalization 改字形；X 在
 *          xtdl_drawSeg 取字副本上做 ASCII 变换：带 AllUppercase 的 "abc"
 *          应逐像素等于真 "ABC"，且异于原样 "abc"。A/B：摘掉变换两者相等。
 */
XQ_TEST(XTextFormatSurface, drawHonorsCapitalization)
{
    XTextDocument* lower;
    XTextDocument* upperRef;
    XTextDocument* caps;
    XImage imgLower;
    XImage imgUpper;
    XImage imgCaps;
    XTDCharFormat fmt;
    int diffCapsUpper = 0;
    int diffCapsLower = 0;
    int x, y;

    lower = sp05_makeDoc();
    upperRef = sp05_makeDoc();
    caps = sp05_makeDoc();
    XQ_REQUIRE(lower != NULL && upperRef != NULL && caps != NULL);

    XTextDocument_appendText(lower, "abc", NULL);
    XTextDocument_appendText(upperRef, "ABC", NULL);
    XMemset(&fmt, 0, sizeof(fmt));
    fmt.capitalizationSet = 1;
    fmt.capitalization = 1u; /* AllUppercase */
    XTextDocument_appendText(caps, "abc", &fmt);

    XImage_init_ex(&imgLower, 400, 60, XImageFormat_ARGB32);
    XImage_init_ex(&imgUpper, 400, 60, XImageFormat_ARGB32);
    XImage_init_ex(&imgCaps, 400, 60, XImageFormat_ARGB32);
    XQ_REQUIRE(sp05_drawDoc(lower, &imgLower));
    XQ_REQUIRE(sp05_drawDoc(upperRef, &imgUpper));
    XQ_REQUIRE(sp05_drawDoc(caps, &imgCaps));

    /* 全大写取字：带 AllUppercase 的 "abc" 应**逐像素**等于真 "ABC"，
     * 且与未变换的 "abc" 不同。这是最强的可见效果判据（A/B：摘掉
     * xtdl_applyCapitalization 后 diffCapsUpper>0、diffCapsLower==0）。 */
    for (y = 0; y < XImage_height(&imgCaps); ++y) {
        for (x = 0; x < XImage_width(&imgCaps); ++x) {
            uint32_t pc = XImage_pixel(&imgCaps, x, y);
            if (pc != XImage_pixel(&imgUpper, x, y)) ++diffCapsUpper;
            if (pc != XImage_pixel(&imgLower, x, y)) ++diffCapsLower;
        }
    }
    XQ_CHECK_MSG(diffCapsUpper == 0,
                 "AllUppercase 的 abc 应逐像素等于 ABC（差异 %d 像素）",
                 diffCapsUpper);
    XQ_CHECK_MSG(diffCapsLower > 0,
                 "AllUppercase 的 abc 应与原样 abc 不同（差异 %d 像素）",
                 diffCapsLower);

    XClassDeinit((XClass*)&imgLower);
    XClassDeinit((XClass*)&imgUpper);
    XClassDeinit((XClass*)&imgCaps);
    XClassDelete((XClass*)caps);
    XClassDelete((XClass*)upperRef);
    XClassDelete((XClass*)lower);
}

/** @brief 两幅 400×60 位图的逐像素差异数（全图扫描）。 */
static int sp05_imgDiff(XImage* a, XImage* b)
{
    int diff = 0;
    int x, y;
    for (y = 0; y < XImage_height(a); ++y)
        for (x = 0; x < XImage_width(a); ++x)
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++diff;
    return diff;
}

/**
 * @brief [族2/3] AllLowercase（caps==2）：绘制取字可见变换。
 * @details 对齐 xtdl_applyCapitalization 的全小写分支（XTextDocumentLayout.c
 *          :921）。带 AllLowercase 的 "ABC" 应逐像素等于真 "abc"、异于原样
 *          "ABC"。A/B：摘掉该分支（整函数 return false）即红。
 */
XQ_TEST(XTextFormatSurface, drawHonorsAllLowercase)
{
    XTextDocument* lowerRef;
    XTextDocument* upperRaw;
    XTextDocument* lowerCaps;
    XImage imgLowerRef;
    XImage imgUpperRaw;
    XImage imgLowerCaps;
    XTDCharFormat fmt;
    int diffToLower;
    int diffToUpper;

    lowerRef = sp05_makeDoc();
    upperRaw = sp05_makeDoc();
    lowerCaps = sp05_makeDoc();
    XQ_REQUIRE(lowerRef && upperRaw && lowerCaps);
    XTextDocument_appendText(lowerRef, "abc", NULL);
    XTextDocument_appendText(upperRaw, "ABC", NULL);
    XMemset(&fmt, 0, sizeof(fmt));
    fmt.capitalizationSet = 1;
    fmt.capitalization = 2u; /* XFont_AllLowercase */
    XTextDocument_appendText(lowerCaps, "ABC", &fmt);

    XImage_init_ex(&imgLowerRef, 400, 60, XImageFormat_ARGB32);
    XImage_init_ex(&imgUpperRaw, 400, 60, XImageFormat_ARGB32);
    XImage_init_ex(&imgLowerCaps, 400, 60, XImageFormat_ARGB32);
    XQ_REQUIRE(sp05_drawDoc(lowerRef, &imgLowerRef));
    XQ_REQUIRE(sp05_drawDoc(upperRaw, &imgUpperRaw));
    XQ_REQUIRE(sp05_drawDoc(lowerCaps, &imgLowerCaps));

    diffToLower = sp05_imgDiff(&imgLowerCaps, &imgLowerRef);
    diffToUpper = sp05_imgDiff(&imgLowerCaps, &imgUpperRaw);
    XQ_CHECK_MSG(diffToLower == 0,
                 "AllLowercase 的 ABC 应逐像素等于 abc（差异 %d）", diffToLower);
    XQ_CHECK_MSG(diffToUpper > 0,
                 "AllLowercase 的 ABC 应异于原样 ABC（差异 %d）", diffToUpper);

    XClassDeinit((XClass*)&imgLowerRef);
    XClassDeinit((XClass*)&imgUpperRaw);
    XClassDeinit((XClass*)&imgLowerCaps);
    XClassDelete((XClass*)lowerCaps);
    XClassDelete((XClass*)upperRaw);
    XClassDelete((XClass*)lowerRef);
}

/**
 * @brief [族3/3] Capitalize（caps==4）：逐词首大写绘制变换。
 * @details 对齐 xtdl_applyCapitalization 的逐词首分支（XTextDocumentLayout.c
 *          :925-937）。带 Capitalize 的 "hello world" 应逐像素等于真
 *          "Hello World"（每词首字母大写、其余保持小写），且异于原样
 *          "hello world"。A/B：摘掉该分支即红。
 */
XQ_TEST(XTextFormatSurface, drawHonorsCapitalizeWords)
{
    XTextDocument* ref;
    XTextDocument* raw;
    XTextDocument* capsDoc;
    XImage imgRef;
    XImage imgRaw;
    XImage imgCaps;
    XTDCharFormat fmt;
    int diffToRef;
    int diffToRaw;

    ref = sp05_makeDoc();
    raw = sp05_makeDoc();
    capsDoc = sp05_makeDoc();
    XQ_REQUIRE(ref && raw && capsDoc);
    XTextDocument_appendText(ref, "Hello World", NULL);
    XTextDocument_appendText(raw, "hello world", NULL);
    XMemset(&fmt, 0, sizeof(fmt));
    fmt.capitalizationSet = 1;
    fmt.capitalization = 4u; /* XFont_Capitalize */
    XTextDocument_appendText(capsDoc, "hello world", &fmt);

    XImage_init_ex(&imgRef, 400, 60, XImageFormat_ARGB32);
    XImage_init_ex(&imgRaw, 400, 60, XImageFormat_ARGB32);
    XImage_init_ex(&imgCaps, 400, 60, XImageFormat_ARGB32);
    XQ_REQUIRE(sp05_drawDoc(ref, &imgRef));
    XQ_REQUIRE(sp05_drawDoc(raw, &imgRaw));
    XQ_REQUIRE(sp05_drawDoc(capsDoc, &imgCaps));

    diffToRef = sp05_imgDiff(&imgCaps, &imgRef);
    diffToRaw = sp05_imgDiff(&imgCaps, &imgRaw);
    XQ_CHECK_MSG(diffToRef == 0,
                 "Capitalize 的 hello world 应逐像素等于 Hello World（差异 %d）",
                 diffToRef);
    XQ_CHECK_MSG(diffToRaw > 0,
                 "Capitalize 应异于原样 hello world（差异 %d）", diffToRaw);

    XClassDeinit((XClass*)&imgRef);
    XClassDeinit((XClass*)&imgRaw);
    XClassDeinit((XClass*)&imgCaps);
    XClassDelete((XClass*)capsDoc);
    XClassDelete((XClass*)raw);
    XClassDelete((XClass*)ref);
}

/**
 * @brief toHtml/setHtml 大小写双向：uppercase/lowercase/small-caps span 往返。
 * @details Qt QTextHtmlExporter::emitCharFormatStyle（qtextdocument.cpp:2736-
 *          2744）写 text-transform:/font-variant:；CSS 回读经
 *          setTextTransformFromValue（qcssparser.cpp:1331-1347）。
 */
XQ_TEST(XTextFormatSurface, htmlRoundTripCapitalization)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocument* back = XTextDocument_create();
    XTDCharFormat fmt;
    const XTDFragment* f;
    char* html;

    XQ_REQUIRE(doc != NULL && back != NULL);
    XMemset(&fmt, 0, sizeof(fmt));
    fmt.capitalizationSet = 1;
    fmt.capitalization = 1u; /* AllUppercase */
    XTextDocument_appendText(doc, "abc", &fmt);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "text-transform:uppercase") != NULL,
                 "toHtml 应写 text-transform:uppercase：%s", html);
    XTextDocument_setHtml(back, html);
    f = sp05_inked(back, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.capitalizationSet == 1u &&
                 f->fmt.capitalization == 1u,
                 "setHtml 回读应保留全大写（实得 set=%d cap=%d）",
                 (int)f->fmt.capitalizationSet,
                 (int)f->fmt.capitalization);
    XFree_System(html);
    XClassDelete((XClass*)back);
    XClassDelete((XClass*)doc);
}

/**
 * @brief CSS 声明命中：text-transform/font-variant/font-stretch 落属性面。
 * @details Qt QCss setTextTransform/SetFontVariant（qcssparser.cpp:1331-1347）
 *          与可继承性（:379-381）；font-stretch 为 X 扩展（属性往返可验）。
 */
XQ_TEST(XTextDefaultSheet, capitalizationStretchDeclarations)
{
    const XTDFragment* f;
    XTextDocument* doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setHtml(doc, "<span style=\"text-transform:uppercase\">a</span>");
    f = sp05_inked(doc, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK(f->fmt.capitalizationSet == 1u && f->fmt.capitalization == 1u);
    XTextDocument_setHtml(doc, "<span style=\"font-variant:small-caps\">a</span>");
    f = sp05_inked(doc, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK(f->fmt.capitalizationSet == 1u && f->fmt.capitalization == 3u);
    XTextDocument_setHtml(doc, "<span style=\"font-stretch:125%\">a</span>");
    f = sp05_inked(doc, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK(f->fmt.stretchSet == 1u);
    XQ_EQ_I64(f->fmt.stretchValue, 125);
    XTextDocument_setHtml(doc, "<span style=\"font-stretch:condensed\">a</span>");
    f = sp05_inked(doc, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK(f->fmt.stretchSet == 1u);
    XQ_EQ_I64(f->fmt.stretchValue, 75);
    XClassDelete((XClass*)doc);
}

/**
 * @brief 缺省样式表层叠：div{text-transform:uppercase} 命中后代元素。
 * @details 对齐 QCss 可继承收集（qcssparser.cpp:379-381）；验证 CSS 属性面
 *          经 setDefaultStyleSheet 真正作用到文档片段（不是仅内联声明）。
 */
XQ_TEST(XTextDefaultSheet, capitalizationFromDefaultSheet)
{
    XTextDocument* doc = sp05_makeStyled(
        "p{text-transform:uppercase}", "<p>abc</p>");
    const XTDFragment* f;
    XQ_REQUIRE(doc != NULL);
    f = sp05_inked(doc, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.capitalizationSet == 1u &&
                 f->fmt.capitalization == 1u,
                 "缺省样式表 text-transform 应命中片段（set=%d cap=%d）",
                 (int)f->fmt.capitalizationSet,
                 (int)f->fmt.capitalization);
    XClassDelete((XClass*)doc);
}

#endif /* XGUI_ON && XTEXTDOCUMENT_ON */
