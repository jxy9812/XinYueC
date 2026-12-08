/**
 * @file       XTextDocumentMarginStyleAlignTest.c
 * @brief      文档级标量属性的**排版/导入消费**对齐回归（T1 documentMargin
 *             + T2 defaultStyleSheet；2026-11-24）。
 * @details    背景：`XTextDocument_documentMargin` 与
 *             `XTextDocument_setDefaultStyleSheet` 此前都是「仅状态承载」——
 *             grep 除 XTextDocument.c 的属性读写与 clone 外零消费：
 *             - documentMargin：Qt 6.8 的 `setDocumentMargin`（qtextdocument.cpp:
 *               776-790）把值写进**文档根 frame 的 margin** 并触发整篇重排，
 *               QTextDocumentLayout 据此内缩内容区（首行顶 :3005、可用宽
 *               :2967-2968、换页界 :3023、尺寸 :3053/:3057）；
 *             - defaultStyleSheet：Qt 6.8 的 `setDefaultStyleSheet`
 *               （qtextdocument.cpp:960-983）把它解析成 **UserAgent origin**
 *               样式表，HTML 导入时由 `QTextHtmlParser::declarationsForNode`
 *               （qtexthtmlparser.cpp:2223-2252）逐节点匹配，且先于 HTML 属性/
 *               内联 style（:676 → :678）⇒ 级联「内联 style > HTML 属性 >
 *               缺省样式表」；Qt 文档明言「改样式表不影响既有内容」。
 *
 *             本文件为两条属性各锁回归（用例内注明口径与有界子集）。
 *             T3（indentWidth）核对结论：**已由 B25-④ 接线**（
 *             `XTextEdit.c` 的 `xte_listIndentPx` 读
 *             `XTextDocument_indentWidth`，既有锁
 *             `XAuditWiring.listIndentFollowsIndentWidth`）⇒ 本文件不重复。
 * @note       C99；所有对象释放，漏删即运行器判 `[LEAK]`（--leak-tolerance=0）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON

#include "XClass.h"
#include "XFont.h"
#include "XImage.h"
#include "XString.h"
#include "XWidget.h"
#include "XTextDocument.h"

#if XTEXTEDIT_ON
#include "XTextEdit.h"
#endif

#if XTEXTDOCUMENT_ON

#include "XTextDocumentLayout.h"

#include <string.h>
#include <stdio.h>

/* ==================== 测试脚手架 ==================== */

/** @brief 16px 框架轮廓字体（与其它文本对齐用例同族同字号）。 */
static void xtms_makeFont(XFont* font)
{
    XFont_init(font);
    XFont_setFamily(font, "XFontOutlineCommon");
    XFont_setPixelSize(font, 16);
}

/** @brief 文档 + 已设字体的自建布局器（文档拥有布局器）。 */
static XTextDocument* xtms_makeDoc(void)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocumentLayout* lay;
    XFont font;
    if (!doc) return NULL;
    lay = XTextDocument_documentLayout(doc);
    if (lay) {
        xtms_makeFont(&font);
        XTextDocumentLayout_setFont(lay, &font);
        XClassDeinit((XClass*)&font);
    }
    return doc;
}

/** @brief 首块首片段（无内容返回 NULL）。 */
static const XTDFragment* xtms_firstFragment(XTextDocument* doc)
{
    const XTDBlock* blk;
    if (!doc) return NULL;
    blk = XTextDocument_findBlockByNumber(doc, 0);
    if (!blk || blk->fragmentCount == 0) return NULL;
    return &blk->fragments[0];
}

/** @brief 文档内**第一个有片段的片段**（跨块扫描；无内容返回 NULL）。
 *  @details HTML 的块级标签（div/p/h1…）会把首块占用/推进，正文未必落在
 *           块 0（例：`<div><p>x</p></div>` 的文本在块 1）。 */
static const XTDFragment* xtms_firstInkedFragment(XTextDocument* doc)
{
    int n;
    int i;
    if (!doc) return NULL;
    n = XTextDocument_blockCount(doc);
    for (i = 0; i < n; ++i) {
        const XTDBlock* blk = XTextDocument_findBlockByNumber(doc, i);
        if (blk && blk->fragmentCount > 0) return &blk->fragments[0];
    }
    return NULL;
}

/** @brief 文档内第 n 个有内容的片段（跨块扫描；块级标签会把正文推到后面的块）。
 *  @details 例：`<div><p>x</p></div><p>y</p>` 的 x 在块 1、y 在块 2
 *           （首块被 div 占用）——按块下标断言会错位。 */
static const XTDFragment* xtms_inkedFragment(XTextDocument* doc, int n)
{
    int i;
    int seen = 0;
    if (!doc) return NULL;
    for (i = 0; i < XTextDocument_blockCount(doc); ++i) {
        const XTDBlock* blk = XTextDocument_findBlockByNumber(doc, i);
        if (!blk || blk->fragmentCount == 0) continue;
        if (seen == n) return &blk->fragments[0];
        ++seen;
    }
    return NULL;
}

/** @brief 指定块指定片段的字符格式（越界返回 NULL）。 */
static const XTDFragment* xtms_fragment(XTextDocument* doc, int blockIndex,
                                        int fragIndex)
{
    const XTDBlock* blk;
    if (!doc) return NULL;
    blk = XTextDocument_findBlockByNumber(doc, blockIndex);
    if (!blk || fragIndex < 0 || fragIndex >= (int)blk->fragmentCount)
        return NULL;
    return &blk->fragments[fragIndex];
}

/* ==================== T1：documentMargin 排版消费 ==================== */

/**
 * @brief [T1-1] documentMargin 内缩内容区并计入文档尺寸（两侧各一次）。
 * @details Qt 依据：根 frame margin = documentMargin ⇒ 首行顶
 *          `layoutStruct.y = topMargin`（qtextdocumentlayout.cpp:3005）、
 *          尺寸 `fd->size.height = ... + bottomMargin` / `size.width =
 *          actualWidth + marginWidth`（:3053/:3057）。断言全用**相对量**
 *          （0 → 6 的位移 = 12），不写死字体行高。
 *          另有：同值 setDocumentMargin 早退（Qt :779 `if (d->documentMargin
 *          != margin)`）。
 */
XQ_TEST(XTextMargin, documentMarginInsetsLayout)
{
    XTextDocument* doc = xtms_makeDoc();
    XTextDocumentLayout* lay;
    XSizeF page;
    XSizeF s0;
    XSizeF s6;
    XTextDocLayoutRow row;
    double ideal0;
    double ideal6;

    XQ_REQUIRE(doc != NULL);
    lay = XTextDocument_documentLayout(doc);
    XQ_REQUIRE(lay != NULL);

    /* 页宽固定 200、页高 -1（不分页）：只观察内容区几何。 */
    page.width = 200.0f;
    page.height = -1.0f;
    XTextDocument_setPageSize(doc, page);
    XTextDocument_setDocumentMargin(doc, 0.0);
    XTextDocument_appendText(doc, "hello", NULL);

    s0 = XTextDocument_size(doc);
    ideal0 = XTextDocument_idealWidth(doc);
    XQ_REQUIRE(XTextDocumentLayout_rowAt(lay, 0, &row));
    XQ_EQ_I64(row.m_yAbs, 0);
    XQ_CHECK_MSG(s0.height > 0.0f, "文档高应 > 0（实得 %f）",
                 (double)s0.height);

    /* 变值 ⇒ 通知布局器置脏（Qt 同款 documentChanged）。 */
    XTextDocument_setDocumentMargin(doc, 6.0);
    XQ_CHECK_MSG(lay->m_dirty != 0,
                 "变值 setDocumentMargin 应通知布局器整篇重排（置脏）");

    s6 = XTextDocument_size(doc);
    ideal6 = XTextDocument_idealWidth(doc);
    XQ_REQUIRE(XTextDocumentLayout_rowAt(lay, 0, &row));
    XQ_EQ_I64(row.m_yAbs, 6);
    XQ_CHECK_MSG((int)(s6.height + 0.5) == (int)(s0.height + 0.5) + 12,
                 "文档高应上下各含一次 documentMargin（h0=%f h6=%f）",
                 (double)s0.height, (double)s6.height);
    XQ_CHECK_MSG((int)(s6.width + 0.5) == 200,
                 "页宽固定档文档宽 = 页宽（实得 %f）", (double)s6.width);
    XQ_CHECK_MSG((int)(ideal6 + 0.5) == (int)(ideal0 + 0.5) + 12,
                 "理想宽应左右各含一次 documentMargin（i0=%f i6=%f）",
                 ideal0, ideal6);

    /* 同值早退：不置脏（Qt :779 同值分支不重排）。 */
    (void)XTextDocument_size(doc);
    XQ_CHECK_MSG(lay->m_dirty == 0, "重排后布局应已置净");
    XTextDocument_setDocumentMargin(doc, 6.0);
    XQ_CHECK_MSG(lay->m_dirty == 0,
                 "同值 setDocumentMargin 应早退、不通知布局器");

    XClassDelete((XClass*)doc);
}

/**
 * @brief [T1-2] documentMargin 收窄可用行宽（换行变多、行右缘不越内容区）。
 * @details Qt 依据：`newContentsWidth = frameWidth - 2*(border+padding)
 *          - leftMargin - rightMargin`（qtextdocumentlayout.cpp:2967-2968，
 *          根 frame 的左右 margin 即 documentMargin）。
 */
XQ_TEST(XTextMargin, documentMarginNarrowsLineWidth)
{
    XTextDocument* doc = xtms_makeDoc();
    XTextDocumentLayout* lay;
    XSizeF page;
    XTextDocLayoutRow row;
    int rows0;
    int rows20;

    XQ_REQUIRE(doc != NULL);
    lay = XTextDocument_documentLayout(doc);
    XQ_REQUIRE(lay != NULL);

    page.width = 120.0f;
    page.height = -1.0f;
    XTextDocument_setPageSize(doc, page);
    XTextDocument_setDocumentMargin(doc, 0.0);
    XTextDocument_appendText(
        doc, "alpha bravo charlie delta echo foxtrot golf hotel india", NULL);

    rows0 = XTextDocumentLayout_rowCount(lay);
    XQ_CHECK_MSG(rows0 > 0, "应至少排出一行（实得 %d）", rows0);
    XQ_REQUIRE(XTextDocumentLayout_rowAt(lay, 0, &row));
    XQ_CHECK_MSG(row.m_line.m_x + row.m_line.m_width <= 120,
                 "行右缘不得超页宽（x=%d w=%d）", row.m_line.m_x,
                 row.m_line.m_width);

    /* 左右各内缩 20 ⇒ 可用宽 80 ⇒ 行数增加、行右缘 ≤ 80。 */
    XTextDocument_setDocumentMargin(doc, 20.0);
    rows20 = XTextDocumentLayout_rowCount(lay);
    XQ_CHECK_MSG(rows20 > rows0,
                 "左右各内缩 20 后可用宽变窄、行数应增加（%d → %d）",
                 rows0, rows20);
    XQ_REQUIRE(XTextDocumentLayout_rowAt(lay, 0, &row));
    XQ_EQ_I64(row.m_yAbs, 20);
    XQ_CHECK_MSG(row.m_line.m_x + row.m_line.m_width <= 80,
                 "行右缘不得超过内容区右界 120-40（x=%d w=%d）",
                 row.m_line.m_x, row.m_line.m_width);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [T1-3] documentMargin 参与分页界（页内容底界内缩）且负值原样消费。
 * @details Qt 依据：`pageBottom = (page+1)*pageHeight - pageBottomMargin`
 *          （qtextdocumentlayout.cpp:3023，pageBottomMargin 含根 frame 底
 *          margin）；负 margin 在 Qt 中原样保存并参与内缩（探针
 *          setDocumentMargin(-3) 返回 -3）。
 */
XQ_TEST(XTextMargin, documentMarginPaginatesAndNegative)
{
    XTextDocument* doc = xtms_makeDoc();
    XTextDocumentLayout* lay;
    XSizeF page;
    XTextDocLayoutRow row;
    double h0;
    double hNeg;
    int p0;
    int p10;

    XQ_REQUIRE(doc != NULL);
    lay = XTextDocument_documentLayout(doc);
    XQ_REQUIRE(lay != NULL);

    page.width = 200.0f;
    page.height = 80.0f;
    XTextDocument_setPageSize(doc, page);
    XTextDocument_setDocumentMargin(doc, 0.0);
    XTextDocument_appendText(doc, "one\ntwo\nthree\nfour\nfive", NULL);

    p0 = XTextDocument_pageCount(doc);
    /* 上下各内缩 10 ⇒ 页内容高 80 → 60 ⇒ 每页行数变少、页数增加
     * （字体 16 的行高 24：60 只装得下两行）。 */
    XTextDocument_setDocumentMargin(doc, 10.0);
    p10 = XTextDocument_pageCount(doc);
    XQ_CHECK_MSG(p10 > p0,
                 "上下各内缩 10 后页内容高变小、页数应增加（%d → %d）",
                 p0, p10);

    /* 负值：回到不分页，观察 ±2×margin 的尺寸位移与首行 y。 */
    page.height = -1.0f;
    XTextDocument_setPageSize(doc, page);
    XTextDocument_setDocumentMargin(doc, 0.0);
    h0 = XTextDocument_size(doc).height;
    XTextDocument_setDocumentMargin(doc, -3.0);
    hNeg = XTextDocument_size(doc).height;
    XQ_REQUIRE(XTextDocumentLayout_rowAt(lay, 0, &row));
    XQ_EQ_I64(row.m_yAbs, -3);
    XQ_CHECK_MSG((int)(hNeg + 0.5) == (int)(h0 + 0.5) - 6,
                 "负 documentMargin 两侧各减 3（h0=%f hNeg=%f）", h0, hNeg);

    XClassDelete((XClass*)doc);
}

/* ==================== T2：defaultStyleSheet 导入期应用 ==================== */

/**
 * @brief [T2-1] 标签选择器生效，且内联元素的样式随闭合标签回收。
 * @details Qt 口径：缺省样式表在导入时按节点匹配（qtexthtmlparser.cpp:
 *          2223-2252），`b{...}` 作用于 `<b>`；内联元素的作用域由文档
 *          模型承担（本框架由解析器内联格式栈承担）。
 */
XQ_TEST(XTextDefaultSheet, tagRuleAndInlineScope)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;
    const XTDBlock* blk;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setDefaultStyleSheet(doc, "b{color:#ff0000}");
    XTextDocument_setHtml(doc, "<b>x</b>y");

    f = xtms_firstFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.bold, "b 的语义格式应保留");
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "缺省样式表 b{color:#ff0000} 应落到 b 片段（实得 0x%08X）",
                 f->fmt.fgColor);

    /* "<b>x</b>y" ⇒ 两块片段：x（红）与 y（默认色，b 的样式已随闭合回收） */
    blk = XTextDocument_findBlockByNumber(doc, 0);
    XQ_REQUIRE(blk != NULL);
    XQ_CHECK_MSG((int)blk->fragmentCount == 2,
                 "应分为 x/y 两片段（实得 %d）", (int)blk->fragmentCount);
    if (blk->fragmentCount == 2)
        XQ_CHECK_MSG(blk->fragments[1].fmt.fgColor != 0xFFFF0000u,
                     "b 的缺省样式不应泄漏到闭合后的文本");

    XClassDelete((XClass*)doc);
}

/**
 * @brief [T2-2] `body{…}` 只在**真有 `<body>` 标签**时生效；`*{…}` 命中
 *        具体元素节点；`<title>` 规则不污染正文。
 * @details **2026-11-29 按 Qt 6.8 探针翻正**：Qt 的 QTextHtmlParser **不
 *          合成** html/head/body 节点（qtexthtmlparser.cpp:539-551 的
 *          parse() 只建一个空根节点 + 输入里真实出现的标签），故
 *          `body{...}` 对裸片段不生效。本机 Qt 6.8.0 offscreen 探针
 *          （probe4 BODYF 段）实测：
 *          - `body{color:#ff0000}` + setHtml("plain") ⇒ 黑字；
 *          - `body{color:#ff0000}` + `<body><p>x</p></body>` ⇒ 红字；
 *          - `html{color:#ff0000}` + `<p>x</p>` ⇒ 黑字；
 *          - `*{color:#ff0000}` + `<p>x</p>` ⇒ 红字。
 *          旧实现开场按 html→body 各匹配一次（错的），本锁随之翻正。
 */
XQ_TEST(XTextDefaultSheet, bodyRuleRequiresExplicitBodyNode)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    /* 裸片段：body 规则**不**生效（Qt 无合成节点）。 */
    XTextDocument_setDefaultStyleSheet(doc, "body{color:#0000ff}");
    XTextDocument_setHtml(doc, "plain");
    f = xtms_firstFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFF0000FFu,
                 "裸片段不得吃到 body{color}（实得 0x%08X）", f->fmt.fgColor);

    /* 显式 <body>：生效。 */
    XTextDocument_setHtml(doc, "<body><p>plain</p></body>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF0000FFu,
                 "显式 <body> 应命 body{color}（实得 0x%08X）", f->fmt.fgColor);

    /* 通配选择器按真实元素节点生效（**裸文本无元素节点 ⇒ 不命中**，
     * 本机 Qt 6.8.0 探针 probe5：`*{color}` + setHtml("plain") ⇒ 黑字）。 */
    XTextDocument_setDefaultStyleSheet(doc, "*{color:#00ff00}");
    XTextDocument_setHtml(doc, "<p>plain</p>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF00FF00u,
                 "*{color} 应对元素生效（实得 0x%08X）", f->fmt.fgColor);

    /* title 规则不污染正文（title 是 head 元信息，Qt 不产正文节点）。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "title{color:#ff0000} p{font-weight:bold}");
    XTextDocument_setHtml(doc, "<title>T</title><p>x</p>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.bold, "p{font-weight:bold} 应生效");
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFFFF0000u,
                 "title 规则不得污染正文（实得 0x%08X）", f->fmt.fgColor);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [T2-3] `.class` 与 `#id` 简单选择器匹配元素属性。
 * @details Qt 用 QCss::StyleSelector 做 CSS 2.1 选择器匹配；本库取有界
 *          子集（简单选择器 + 逗号列表）。
 */
XQ_TEST(XTextDefaultSheet, classAndIdSelectors)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setDefaultStyleSheet(doc, ".warn{color:#00ff00}");
    XTextDocument_setHtml(doc, "<span class=\"warn\">a</span>");
    f = xtms_firstFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF00FF00u,
                 ".warn 应命中 class=warn（实得 0x%08X）", f->fmt.fgColor);

    XTextDocument_setDefaultStyleSheet(doc, "#t{font-style:italic}");
    XTextDocument_setHtml(doc, "<span id=\"t\">b</span>");
    f = xtms_firstFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.italic, "#t 应命中 id=t");

    /* 不匹配的类/ID 不生效。 */
    XTextDocument_setDefaultStyleSheet(doc, ".other{color:#ff0000}");
    XTextDocument_setHtml(doc, "<span class=\"warn\">c</span>");
    f = xtms_firstFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFFFF0000u,
                 "不匹配的选择器不得生效（实得 0x%08X）", f->fmt.fgColor);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [T2-3b] font-family 声明落到片段的字体族对象（块级元素亦生效）。
 * @details 字族是**堆对象**（XString）⇒ 本用例同时是字族生命周期的泄漏锁：
 *          通用应用路径（块级 p）与收尾清理必须配对（漏删即 `[LEAK]`）。
 */
XQ_TEST(XTextDefaultSheet, fontFamilyFromSheetIsAppliedAndOwned)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setDefaultStyleSheet(doc, "p{font-family:XFontOutlineCommon}");
    XTextDocument_setHtml(doc, "<p>x</p>");
    f = xtms_firstFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_REQUIRE(f->fmt.fontFamily != NULL);
    XQ_EQ_STR(XString_toUtf8(f->fmt.fontFamily), "XFontOutlineCommon");

    /* 引号与逗号列表取第一项（对齐 xtd_cssFontFamily 的既有解析口径）。 */
    XTextDocument_setDefaultStyleSheet(doc, "p{font-family:'XFontOutlineCommon',serif}");
    XTextDocument_setHtml(doc, "<p>y</p>");
    f = xtms_firstFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_REQUIRE(f->fmt.fontFamily != NULL);
    XQ_EQ_STR(XString_toUtf8(f->fmt.fontFamily), "XFontOutlineCommon");

    XClassDelete((XClass*)doc);
}

/**
 * @brief [T2-4] 级联优先级：内联 style > HTML 属性 > 缺省样式表。
 * @details Qt 原文顺序：qtexthtmlparser.cpp:676 `applyCssDeclarations(
 *          declarationsForNode(...))`（含缺省样式表）→ :678
 *          `applyAttributes(...)`（HTML 属性与内联 style 后写）。
 */
XQ_TEST(XTextDefaultSheet, cascadeInlineAndAttributesWin)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;
    const XTDBlock* blk;

    XQ_REQUIRE(doc != NULL);
    /* 仅缺省样式表：红色 + 右对齐。 */
    XTextDocument_setDefaultStyleSheet(doc, "p{color:#ff0000;text-align:right}");
    XTextDocument_setHtml(doc, "<p>x</p>");
    f = xtms_firstFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "p{color} 应生效（实得 0x%08X）", f->fmt.fgColor);
    blk = XTextDocument_findBlockByNumber(doc, 0);
    XQ_REQUIRE(blk != NULL);
    XQ_CHECK_MSG(blk->alignment == (int)XTDAlignment_Right,
                 "p{text-align:right} 应落到块对齐（实得 %d）",
                 blk->alignment);

    /* 属性覆盖缺省样式表的对齐；内联 style 覆盖缺省样式表的颜色。 */
    XTextDocument_setHtml(
        doc, "<p align=\"center\" style=\"color:#0000ff\">x</p>");
    f = xtms_firstFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF0000FFu,
                 "内联 style 应覆盖缺省样式表颜色（实得 0x%08X）",
                 f->fmt.fgColor);
    blk = XTextDocument_findBlockByNumber(doc, 0);
    XQ_REQUIRE(blk != NULL);
    XQ_CHECK_MSG(blk->alignment == (int)XTDAlignment_HCenter,
                 "align 属性应覆盖缺省样式表对齐（实得 %d）", blk->alignment);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [T2-5] 改样式表不影响既有内容（Qt 文档原话），appendHtml 也应用。
 * @details Qt：`setDefaultStyleSheet` 只影响「新插入的 HTML」（qtextdocument
 *          .cpp:952-960）；`appendHtml`（QTextDocumentFragment::fromHtml）
 *          同走导入器 ⇒ 同样匹配缺省样式表。
 */
XQ_TEST(XTextDefaultSheet, changeDoesNotAffectExistingAndAppend)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setDefaultStyleSheet(doc, "b{color:#ff0000}");
    XTextDocument_setHtml(doc, "<b>x</b>");
    XTextDocument_setDefaultStyleSheet(doc, "b{color:#00ff00}");

    f = xtms_firstFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "改样式表不应影响既有内容（实得 0x%08X）", f->fmt.fgColor);

    /* 新插入的 HTML 走新样式表。 */
    XTextDocument_appendHtml(doc, "<b>y</b>");
    XQ_CHECK_MSG(XTextDocument_blockCount(doc) >= 2,
                 "appendHtml 应另起块（块数 %d）",
                 XTextDocument_blockCount(doc));
    f = xtms_fragment(doc, 1, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF00FF00u,
                 "appendHtml 应使用当前缺省样式表（实得 0x%08X）",
                 f->fmt.fgColor);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [T2-6] 伪类（除 `:link` 外）整条跳过；注释/多行声明/选择器列表
 *        可用；后代组合器**已支持**（见 T2-8）。
 * @details **2026-11-29 翻正**：Qt 的 QCss 支持后代（空格）与子（`>`）
 *          组合器——本机 Qt 6.8.0 探针 probe3 DESC/CHILD 段实测
 *          `div p{color:red}` 命中、`div > p{color:green}` 命中、`p + p`
 *          **不**命中（QTextHtmlStyleSelector 只实现 parentNode ⇒ 兄弟
 *          组合器不可达）。旧锁把「后代组合器整条跳过」钉住（错的），
 *          现已按 Qt 翻正，后代/子组合器挪到 T2-8 正向断言。
 *          仍未支持：`:hover`/`:visited` 等其它伪类（Qt 的 QCss 只对
 *          `<a href>` 注入 `:link`）、属性选择器除 `[href]` 外的属性。
 */
XQ_TEST(XTextDefaultSheet, unsupportedSelectorsIgnoredAndListWorks)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    /* 附件兄弟组合器（`+`）：不可达 ⇒ 整条不命中。 */
    XTextDocument_setDefaultStyleSheet(doc, "p + p{color:#ff0000}");
    XTextDocument_setHtml(doc, "<p>x</p><p>y</p>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFFFF0000u,
                 "兄弟组合器应整条不命中（实得 0x%08X）", f->fmt.fgColor);

    /* 伪类选择器（:hover）：整条不命中。 */
    XTextDocument_setDefaultStyleSheet(doc, "b:hover{color:#00ff00}");
    XTextDocument_setHtml(doc, "<b>y</b>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFF00FF00u,
                 "hover 伪类应整条跳过（实得 0x%08X）", f->fmt.fgColor);

    /* 注释 + 选择器列表（h1, .k）+ 多行声明。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "/* head */ h1, .k {\n  color:#00ff00;\n  font-weight:bold;\n}");
    XTextDocument_setHtml(doc, "<h1>x</h1>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF00FF00u,
                 "选择器列表 h1 应命中（实得 0x%08X）", f->fmt.fgColor);
    XQ_CHECK_MSG(f->fmt.bold, "多行声明的 font-weight 应生效");

    XTextDocument_setHtml(doc, "<span class=\"k\">y</span>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF00FF00u,
                 "选择器列表 .k 应命中（实得 0x%08X）", f->fmt.fgColor);

    /* 空样式表 = 无操作。 */
    XTextDocument_setDefaultStyleSheet(doc, "");
    XTextDocument_setHtml(doc, "<b>z</b>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0u,
                 "空样式表不得产生格式（实得 0x%08X）", f->fmt.fgColor);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [T2-8] 后代 / 子组合器（Qt 6.8 真语义）。
 * @details 本机 Qt 6.8.0 探针 probe3 DESC/CHILD 段：`div p{color:red}`
 *          对 `<div><p>x</p></div>` 命中、对并列的 `<p>y</p>` 不命中；
 *          `div > p{color:green}` 只命中**直接子代**（`<div><span><p>` 里
 *          的 p 不命中）。实现走解析期元素上下文栈（XtdCssCtx）。
 */
XQ_TEST(XTextDefaultSheet, descendantAndChildCombinators)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setDefaultStyleSheet(doc, "div p{color:#ff0000}");
    XTextDocument_setHtml(doc, "<div><p>x</p></div><p>y</p>");
    f = xtms_inkedFragment(doc, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "div p 应命中 div 内的 p（实得 0x%08X）", f->fmt.fgColor);
    /* 第二个 p（div 外）不命中（元素作用域在闭合时回收颜色）。 */
    f = xtms_inkedFragment(doc, 1);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFFFF0000u,
                 "div 外的 p 不得命中（实得 0x%08X）", f->fmt.fgColor);

    XTextDocument_setDefaultStyleSheet(doc, "div > p{color:#00ff00}");
    XTextDocument_setHtml(doc, "<div><p>x</p></div><div><span><p>y</p></span></div>");
    f = xtms_inkedFragment(doc, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF00FF00u,
                 "div > p 应命中直接子代（实得 0x%08X）", f->fmt.fgColor);
    f = xtms_inkedFragment(doc, 1);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFF00FF00u,
                 "隔层的 p 不得命中子组合器（实得 0x%08X）", f->fmt.fgColor);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [T2-9] 属性选择器 `[href]` 与伪类 `:link`（Qt 对 `<a href>`
 *        注入 extraPseudo="link"）。
 * @details Qt 原文：`declarationsForNode` 里
 *          `if (nodes.at(node)->id == Html_a && hasHref) extraPseudo =
 *          "link";`（qtexthtmlparser.cpp:2240-2245）。本机 Qt 6.8.0 探针
 *          probe3 ATTR/LINK 段：`a[href]{color:red}` 命中带 href 的 `<a>`、
 *          不命中 `<a name>`；`a:link{color:blue}` 同理。
 */
XQ_TEST(XTextDefaultSheet, attributeAndLinkSelectors)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setDefaultStyleSheet(doc, "a[href]{color:#ff0000}");
    XTextDocument_setHtml(doc, "<a href=\"u\">x</a><a name=\"n\">y</a>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "a[href] 应命中带 href 的 a（实得 0x%08X）", f->fmt.fgColor);

    XTextDocument_setDefaultStyleSheet(doc, "a:link{color:#0000ff}");
    XTextDocument_setHtml(doc, "<a href=\"u\">x</a><a>z</a>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF0000FFu,
                 "a:link 应命中带 href 的 a（实得 0x%08X）", f->fmt.fgColor);
    /* 无 href 的 <a> 不命中 :link，也不命中 a[href]。 */
    XTextDocument_setDefaultStyleSheet(doc, "a[href]{color:#ff0000}");
    XTextDocument_setHtml(doc, "<a name=\"n\">y</a>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFFFF0000u,
                 "a[href] 不得命中无 href 的 a（实得 0x%08X）", f->fmt.fgColor);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [T2-10] `@media` 按文档 CssMedia 过滤（**整串**等值、空串不参与）。
 * @details Qt：`@media` 规则进 `mediaRules`，匹配时
 *          `media.contains(medium, CaseInsensitive)`，medium =
 *          `metaInformation(CssMedia)`（qcssparser.cpp:2232-2241），且
 *          medium 为空时**整段不参与**。本机 Qt 6.8.0 探针 probe3 MEDIA /
 *          probe4 MEDIA 段实测：CssMedia="" ⇒ screen/print/all 全不生效；
 *          "screen" ⇒ 只 screen；"print" ⇒ 只 print；"all" ⇒ 只 all；
 *          规则 `@media screen, print` + 文档 "print" ⇒ 生效；
 *          文档 "screen,tv" + 规则 `@media screen` ⇒ **不**生效（整串比较）。
 */
XQ_TEST(XTextDefaultSheet, mediaQueryFiltering)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setDefaultStyleSheet(
        doc,
        "@media screen{p{color:#ff0000}} @media print{p{color:#0000ff}} "
        "@media all{p{font-weight:bold}}");

    /* 空 CssMedia：三条全不生效。 */
    XTextDocument_setHtml(doc, "<p>x</p>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0u && !f->fmt.bold,
                 "空 CssMedia 下 @media 全不生效（色 0x%08X bold=%d）",
                 f->fmt.fgColor, (int)f->fmt.bold);

    XTextDocument_setMetaInformation(doc, (int)XTDMetaInformation_CssMedia,
                                     "screen");
    XTextDocument_setHtml(doc, "<p>x</p>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "CssMedia=screen 只吃 screen 规则（实得 0x%08X）",
                 f->fmt.fgColor);
    XQ_CHECK_MSG(!f->fmt.bold, "CssMedia=screen 不得吃 all 规则");

    XTextDocument_setMetaInformation(doc, (int)XTDMetaInformation_CssMedia,
                                     "print");
    XTextDocument_setHtml(doc, "<p>x</p>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF0000FFu,
                 "CssMedia=print 只吃 print 规则（实得 0x%08X）",
                 f->fmt.fgColor);

    /* 整串比较：文档 "screen,tv" 不等于规则里的 "screen"。 */
    XTextDocument_setDefaultStyleSheet(doc, "@media screen{p{color:#ff0000}}");
    XTextDocument_setMetaInformation(doc, (int)XTDMetaInformation_CssMedia,
                                     "screen,tv");
    XTextDocument_setHtml(doc, "<p>x</p>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFFFF0000u,
                 "CssMedia 是整串比较、不按逗号拆（实得 0x%08X）",
                 f->fmt.fgColor);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [T2-11] 特异性三元组排序（id > class/attr/伪类 > tag）与同分后者胜。
 * @details Qt 的 QCss 把规则按 `selector.specificity()` 进
 *          `QMultiMap<uint, StyleRule>`（qcssparser.cpp:2244-2249）。
 *          本机 Qt 6.8.0 探针 probe3 SPEC1..4：`#i` > `.c` > `p`（与书写
 *          顺序无关）、同分后者胜、`p.c` > `.c`。
 */
XQ_TEST(XTextDefaultSheet, specificityOrdering)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    /* 顺序反过来也必须 id 胜。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "#i{color:#0000ff} .c{color:#00ff00} p{color:#ff0000}");
    XTextDocument_setHtml(doc, "<p class=\"c\" id=\"i\">x</p>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF0000FFu,
                 "#id 应压过 .class 与 tag（实得 0x%08X）", f->fmt.fgColor);

    XTextDocument_setDefaultStyleSheet(doc, "p.c{color:#ff0000} .c{color:#00ff00}");
    XTextDocument_setHtml(doc, "<p class=\"c\">x</p>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "p.c 应压过 .c（实得 0x%08X）", f->fmt.fgColor);

    /* 逗号列表按**命中分句**自身特异性入序（Qt matchRule：
     * qcssparser.cpp:2174-2187 逐分句 selectorMatches，命中分句按
     * selector.specificity() 入 QMultiMap）。`p, #x` 对
     * `<p class="c">` 只有 `p` 分句命中 ⇒ 权重是 tag(1)；若按整串
     * 累加会把不命中的 `#x` 也算进去（id 级）⇒ 红色 p 反而压过蓝色
     * .c。Qt 6.8 探针实证 `<p class="c">` 为蓝。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "p, #x{color:#ff0000} .c{color:#0000ff}");
    XTextDocument_setHtml(doc, "<p class=\"c\">x</p>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF0000FFu,
                 "p, #x 命中 <p class=c> 时按命中分句 p 计权重 ⇒ .c 蓝胜（实得 0x%08X）",
                 f->fmt.fgColor);

    /* 命中分句里确有高特异性者时仍取最高（`#x` 同时命中 ⇒ id 级胜）。 */
    XTextDocument_setDefaultStyleSheet(
        doc, ".c{color:#0000ff} p, #x{color:#ff0000}");
    XTextDocument_setHtml(doc, "<p class=\"c\" id=\"x\">x</p>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "命中分句含 #x 时取最高特异性 ⇒ 红胜（实得 0x%08X）",
                 f->fmt.fgColor);

    XTextDocument_setDefaultStyleSheet(
        doc, "p{color:#ff0000} p{color:#00ff00}");
    XTextDocument_setHtml(doc, "<p>x</p>");
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF00FF00u,
                 "同特异性后者胜（实得 0x%08X）", f->fmt.fgColor);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [T2-12] 继承：`white-space` 与 `list-style-type`（可继承属性）。
 * @details QCss `isInheritable`（qcssparser.cpp:365-388）含
 *          WhiteSpace / ListStyleType。本机 Qt 6.8.0 探针 probe3
 *          WS/INH4 段：`div{white-space:pre}` 下 "  a\n  b  " 原样保留；
 *          `ul{list-style-type:square}` ⇒ 列表 style=-3；`li{...}` 不生效。
 *          本层 white-space 走元素栈的继承查询、list-style 落到列表上下文。
 */
XQ_TEST(XTextDefaultSheet, inheritableProperties)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;
    char* plain;
    const XTDBlock* blk;

    XQ_REQUIRE(doc != NULL);
    /* white-space:pre 继承到后代文本（空白保留，不折叠成单空格）。 */
    XTextDocument_setDefaultStyleSheet(doc, "div{white-space:pre}");
    XTextDocument_setHtml(doc, "<div>  a\n  b  </div>");
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strstr(plain, "  a") != NULL && strstr(plain, "b  ") != NULL,
                 "div{white-space:pre} 应保留空白（实得 [%s]）", plain);
    XFree_System(plain);

    /* list-style-type 从 ul 继承到列表项。块位 listStyleCode 是
     * XTDListStyle 的**绝对值编码**（Square=-3 ⇒ 3；见 XTDBlock 注）。 */
    XTextDocument_setDefaultStyleSheet(doc, "ul{list-style-type:square}");
    XTextDocument_setHtml(doc, "<ul><li>x</li></ul>");
    blk = XTextDocument_findBlockByNumber(doc, 0);
    XQ_REQUIRE(blk != NULL);
    XQ_CHECK_MSG(blk->listStyleCode == 3u,
                 "ul{list-style-type:square} 应落到列表样式（实得 %u）",
                 (unsigned)blk->listStyleCode);
    f = xtms_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);

    XClassDelete((XClass*)doc);
}

#if XWIDGET_ON && XTEXTEDIT_ON

/** @brief 图内「红字」像素计数（r 高、g/b 低；缺省前景为黑，不误计）。 */
static int xtms_countRedPixels(XImage* img)
{
    int count = 0;
    int x;
    int y;
    if (!img) return 0;
    for (y = 0; y < XImage_height(img); ++y) {
        for (x = 0; x < XImage_width(img); ++x) {
            uint32_t px = XImage_pixel(img, x, y);
            uint32_t r = (px >> 16) & 0xFFu;
            uint32_t g = (px >> 8) & 0xFFu;
            uint32_t b = px & 0xFFu;
            if (r > 150u && g < 100u && b < 100u) ++count;
        }
    }
    return count;
}

/**
 * @brief [T2-7] 端到端：缺省样式表经 XTextEdit 富文本预览**可见**（红墨）。
 * @details 消费链：`XTextEdit_document()` 的文档设缺省样式表 →
 *          `XTextEdit_setHtml` → `XTextDocument_setHtml` 导入（T2）→
 *          片段 `fmt.fgColor` → 富文本预览绘制（XTextEdit.c:1491 读
 *          `f->fmt.fgColor`）→ 离屏抓图红像素。对照组清空样式表后
 *          同一内容不应有红墨。
 */
XQ_TEST(XTextDefaultSheet, renderedInkFollowsStyleSheet)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XFont f;
    XImage* img;
    int red;

    XQ_REQUIRE(te != NULL);
    f = XWidget_font((XWidget*)te);
    XFont_setPixelSize(&f, 24);
    XWidget_setFont((XWidget*)te, &f);
    XClassDeinit((XClass*)&f);
    XWidget_resize((XWidget*)te, 320, 120);

    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setDefaultStyleSheet(doc, "p{color:#ff0000}");
    XTextEdit_setHtml(te, "<p>Red</p>");
    XTextEdit_setRichPreview(te, true);

    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    red = xtms_countRedPixels(img);
    XClassDelete((XClass*)img);
    XQ_CHECK_MSG(red > 0, "缺省样式表的红色应进入渲染（红像素 %d）", red);

    /* 对照组：同一内容无样式表 ⇒ 黑字、无红墨。 */
    XTextDocument_setDefaultStyleSheet(doc, "");
    XTextEdit_setHtml(te, "<p>Red</p>");
    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    red = xtms_countRedPixels(img);
    XClassDelete((XClass*)img);
    XQ_CHECK_MSG(red == 0, "无样式表时不应出现红墨（红像素 %d）", red);

    XClassDelete((XClass*)te);
}

#endif /* XWIDGET_ON && XTEXTEDIT_ON */

#endif /* XTEXTDOCUMENT_ON */

#endif /* XGUI_ON */
