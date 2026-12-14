/**
 * @file       XTextDefaultSheetAlignTest.c
 * @brief      缺省样式表 CSS 属性面 B9B 批次的对齐回归（2026-12-10）：
 *             `font` 简写 / `border` 简写（表格宽度槽）/ 通用属性选择器。
 * @details    背景（任务书 B9B，台账 B9 leftover 的 CSS 属性面残余）：
 *             - `font` 简写：Qt 6.8.3 parseShorthandFontProperty
 *               （qcssparser.cpp:1295-1319）——先重置 style/weight，按序
 *               吃前导 style/weight 分量，再一个 size，剩余给 family；
 *               消费点 extractFont :1364。本层拆四键走**既有单属性路径**
 *               （合成声明串喂 xtd_applyCssDeclarations），按声明源序
 *               生效（前段→简写→后段，对齐 extractFont 的逐声明序）。
 *             - `border` 简写：Qt 6.8.3 qcssparser.cpp:640-647 展开四边；
 *               rich text 侧只落 frame/table 级字段（qtexthtmlparser.cpp:
 *               1232-1243 `case QCss::Border:` → tableBorder/borderBrush/
 *               borderStyle）与 td/th 的 tableCellBorder*（:1195-1199）。
 *               本层只有表格级整数宽度槽 ⇒ 只落**宽度分量**；HTML border
 *               属性仅在 CSS 未给非零宽时补（attr 守卫 qtexthtmlparser.cpp:
 *               1810-1811 `if (key == "border" && !node->tableBorder)`）。
 *             - 属性选择器：Qt parseAttrib（qcssparser.cpp:2707-2737）+
 *               QTextHtmlStyleSelector::attributeValue 查节点全量属性表
 *               （qtexthtmlparser.cpp:1957-1962）；属性表口径：裸属性值
 *               "1"（parseAttributes :1660）、空值不入表（:1673）、值比较
 *               大小写敏感（MatchEqual :2121-2124）。
 *             - **结构性伪类（:first-child 等）与 @media 嵌套不做**（取证
 *               结论见 XTextDocument.c 能力总注释 B9B 段：伪类三文件
 *               grep 零命中；@media 顶层扁平列表）——不加断言，只登记。
 * @note       C99；所有对象释放，漏删即运行器判 `[LEAK]`（--leak-tolerance=0）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON

#include "XClass.h"
#include "XString.h"
#include "XTextDocument.h"

#if XTEXTDOCUMENT_ON

#include <string.h>
#include <stdio.h>

/** @brief 文档内第一个有片段的片段（跨块扫描；无内容返回 NULL）。 */
static const XTDFragment* xtds_firstInkedFragment(XTextDocument* doc)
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

/** @brief 全文中上色为 argb 的片段数（未命中元素数 = 总片段数 − 命中数）。 */
static int xtds_countColor(XTextDocument* doc, uint32_t argb)
{
    int n = XTextDocument_blockCount(doc);
    int hit = 0;
    int i;
    int j;
    for (i = 0; i < n; ++i) {
        const XTDBlock* blk = XTextDocument_findBlockByNumber(doc, i);
        if (!blk) continue;
        for (j = 0; j < (int)blk->fragmentCount; ++j)
            if (blk->fragments[j].fmt.fgColor == argb) ++hit;
    }
    return hit;
}

/**
 * @brief [B9B-1] `font` 简写四键全生效（italic/bold/字号/字族）。
 * @details Qt parseShorthandFontProperty（qcssparser.cpp:1295-1319）：
 *          前导 style/weight 分量任意序，然后一个 size，剩余为 family。
 *          `12px` 经本层既有 px→pt 折算（n*3+2)/4 = 9pt——与单属性
 *          font-size 同一条路径（xtd_cssFontSize）。
 */
XQ_TEST(XTextDefaultSheet, fontShorthandFourKeys)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setDefaultStyleSheet(
        doc, "p{font: italic bold 12px \"Arial\"}");
    XTextDocument_setHtml(doc, "<p>x</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.italic, "font 简写应置 italic（任务书②）");
    XQ_CHECK_MSG(f->fmt.bold, "font 简写应置 bold（任务书②）");
    XQ_EQ_I64(f->fmt.fontPointSize, 9); /* 12px -> (12*3+2)/4 = 9pt。 */
    XQ_REQUIRE(f->fmt.fontFamily != NULL);
    XQ_EQ_STR(XString_toUtf8(f->fmt.fontFamily), "Arial");

    /* 前导 style/weight 互换取序同样全生效——Qt 前导分量循环
     * （qcssparser.cpp:1302-1308 的 while）对 style/weight 逐个吃、与
     * 两者间的先后无关；但都须在 size 之前（size 后的分量 Qt 并入
     * 字族，qcssparser.cpp:1310-1317，本层同款不设 it/b）。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "p{font: bold italic 12px \"Arial\"}");
    XTextDocument_setHtml(doc, "<p>y</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.italic && f->fmt.bold,
                 "font 简写前导分量换序后仍应全生效（实得 it=%d b=%d）",
                 (int)f->fmt.italic, (int)f->fmt.bold);
    XQ_EQ_I64(f->fmt.fontPointSize, 9);

    /* 内联 style 路径同款（同一解析核）。 */
    XTextDocument_setDefaultStyleSheet(doc, "");
    XTextDocument_setHtml(
        doc, "<p style=\"font: bold italic 16px serif\">z</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.bold && f->fmt.italic,
                 "内联 font 简写应生效（实得 b=%d it=%d）",
                 (int)f->fmt.bold, (int)f->fmt.italic);
    XQ_EQ_I64(f->fmt.fontPointSize, 12); /* 16px -> (16*3+2)/4 = 12pt。 */

    XClassDelete((XClass*)doc);
}

/**
 * @brief [B9B-1b] `font` 简写的**重置与源序**语义。
 * @details Qt：简写出现即重置 style/weight（qcssparser.cpp:1297-1299
 *          `font->setStyle(StyleNormal); font->setWeight(Normal);`），
 *          且声明按**源序**逐条 apply（extractFont :1349-1372 的 for
 *          循环）⇒ `font-style` 在前被简写重置吞掉、在后则覆盖简写。
 */
XQ_TEST(XTextDefaultSheet, fontShorthandSourceOrderAndReset)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    /* 简写在前、单属性在后 ⇒ 单属性胜（源序）。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "p{font: 14px serif; font-style: italic}");
    XTextDocument_setHtml(doc, "<p>a</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.italic, "font 后的 font-style 应按源序胜出");
    XQ_CHECK_MSG(!f->fmt.bold, "font 简写应把 bold 重置为非粗");

    /* 单属性在前、简写在后 ⇒ 简写重置吞掉（Qt :1297-1299 同款）。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "p{font-style: italic; font-weight: bold; font: 14px serif}");
    XTextDocument_setHtml(doc, "<p>b</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(!f->fmt.italic && !f->fmt.bold,
                 "font 简写应重置其前的 style/weight（实得 it=%d b=%d）",
                 (int)f->fmt.italic, (int)f->fmt.bold);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [返修-B9B 2026-12-10] `font` 简写**非末声明**时字族止于 ';'。
 * @details Qt：声明按 ';' 切分、值列表不含 ';'（parseRuleset 的
 *          `} while (test(SEMICOLON));`，qcssparser.cpp:2599-2622），
 *          字族只吃单声明值列表的剩余 Value（parseShorthandFontProperty
 *          qcssparser.cpp:1295 的 values 即单声明值列表；
 *          setFontFamilyFromValues(values, font, i) qcssparser.cpp:1316）
 *          ⇒ `font:12px Arial; color:#ff0000` 的字族恰为 Arial，';'
 *          之后的 color 是另一条声明（照常生效）。此前本层字族分支扫到
 *          串尾，吞成 "Arial; color:#ff0000"（字体回退+导出脏字族）；
 *          旧用例简写全为「字族在末尾」形状，锁不住该缺陷。
 */
XQ_TEST(XTextDefaultSheet, fontShorthandFamilyStopsAtSemicolon)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    /* 缺省样式表：font 后还有 color ⇒ 字族恰为 Arial、color 照常生效。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "p{font: 12px Arial; color:#ff0000}");
    XTextDocument_setHtml(doc, "<p>x</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_REQUIRE(f->fmt.fontFamily != NULL);
    XQ_EQ_STR(XString_toUtf8(f->fmt.fontFamily), "Arial");
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "font 之后的 color 应照常生效（实得 0x%08X）",
                 f->fmt.fgColor);
    XQ_EQ_I64(f->fmt.fontPointSize, 9); /* 12px -> 9pt，简写四键不受影响。 */

    /* 内联 style 同款（同一简写核）。 */
    XTextDocument_setDefaultStyleSheet(doc, "");
    XTextDocument_setHtml(
        doc, "<p style=\"font:12px Arial; color:#ff0000\">y</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_REQUIRE(f->fmt.fontFamily != NULL);
    XQ_EQ_STR(XString_toUtf8(f->fmt.fontFamily), "Arial");
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "内联 font 之后的 color 应照常生效（实得 0x%08X）",
                 f->fmt.fgColor);

    /* font 居中（前 color、后 font-style）：字族干净、两侧声明都生效。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "p{color:#00ff00; font: bold 14px serif; font-style: italic}");
    XTextDocument_setHtml(doc, "<p>z</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_REQUIRE(f->fmt.fontFamily != NULL);
    XQ_EQ_STR(XString_toUtf8(f->fmt.fontFamily), "serif");
    XQ_CHECK_MSG(f->fmt.bold, "居中简写的 bold 应生效");
    XQ_CHECK_MSG(f->fmt.italic, "font 之后的 font-style 应按源序生效");
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF00FF00u,
                 "font 之前的 color 应生效（实得 0x%08X）", f->fmt.fgColor);

    /* 带引号字族 + 后随声明：引号内若无分号则同界（Qt 值列表同款）。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "p{font: italic 12px \"Arial\"; color:#ff0000}");
    XTextDocument_setHtml(doc, "<p>w</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_REQUIRE(f->fmt.fontFamily != NULL);
    XQ_EQ_STR(XString_toUtf8(f->fmt.fontFamily), "Arial");
    XQ_CHECK_MSG(f->fmt.italic, "带引号字族的简写 style 分量应生效");

    XClassDelete((XClass*)doc);
}

/**
 * @brief [B9B-2] `border` 简写的宽度分量落**表格**边框槽 + 级联序。
 * @details Qt rich text 侧 border 只落 frame/table 级（本层有表格整数
 *          宽度槽）：简写 `border:Npx …` 与长手 `border-width:Npx`
 *          都落 tableBorder（qtexthtmlparser.cpp:1232-1243/1228-1231）；
 *          级联序 样式表 → 内联 style → HTML border 属性仅补零
 *          （attr 守卫 :1810-1811 `!node->tableBorder`）。
 *          色/线型分量 X 无槽（渲染层缺口，不加断言）。
 */
XQ_TEST(XTextDefaultSheet, borderShorthandTableWidth)
{
    XTextDocument* doc = XTextDocument_create();
    XTDTableFormat tf;

    XQ_REQUIRE(doc != NULL);

    /* 缺省样式表的简写宽度命中表格。 */
    XTextDocument_setDefaultStyleSheet(doc, "table{border:3px solid red}");
    XTextDocument_setHtml(doc, "<table><tr><td>x</td></tr></table>");
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.border, 3);

    /* 内联 style 覆盖样式表。 */
    XTextDocument_setDefaultStyleSheet(doc, "table{border:3px solid red}");
    XTextDocument_setHtml(
        doc, "<table style=\"border:2px solid blue\"><tr><td>x</td></tr>"
             "</table>");
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.border, 2);

    /* CSS 已给非零宽 ⇒ HTML border 属性被跳过（Qt attr 守卫同款）。 */
    XTextDocument_setDefaultStyleSheet(doc, "table{border:5px}");
    XTextDocument_setHtml(
        doc, "<table border=\"1\"><tr><td>x</td></tr></table>");
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.border, 5);

    /* CSS 宽度为零（border:none）⇒ attr 补零值。 */
    XTextDocument_setDefaultStyleSheet(doc, "table{border:none}");
    XTextDocument_setHtml(
        doc, "<table border=\"2\"><tr><td>x</td></tr></table>");
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.border, 2);

    /* 长手 border-width 同槽（Qt case BorderWidth → tableBorder）。 */
    XTextDocument_setDefaultStyleSheet(doc, "");
    XTextDocument_setHtml(
        doc,
        "<table style=\"border-width:4px\"><tr><td>x</td></tr></table>");
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.border, 4);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [返修-B9B 2026-12-10] 多声明规则里的 border 同样落宽。
 * @details Qt 对规则内**每条**声明都 apply（applyCssDeclarations 的
 *          `for (int i = 0; i < declarations.size(); ++i)`，
 *          qtexthtmlparser.cpp:1207；case QCss::BorderWidth / QCss::Border
 *          同在循环内，:1228-1243）⇒ border 不是首条声明也生效、同块
 *          多条 border 声明按源序后者胜。此前本层只比对首个 ':' 前的
 *          名字 ⇒ `table{color:red; border:3px solid}` 的 border 被
 *          静默丢弃、HTML border 属性守卫反而补了 attr 值。
 */
XQ_TEST(XTextDefaultSheet, borderWidthFromNonFirstDeclaration)
{
    XTextDocument* doc = XTextDocument_create();
    XTDTableFormat tf;

    XQ_REQUIRE(doc != NULL);

    /* border 居中（color 在前）⇒ CSS 3px 生效，HTML border=1 不补
     * （Qt attr 守卫 `!node->tableBorder`：CSS 已给非零宽）。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "table{color:red; border:3px solid}");
    XTextDocument_setHtml(
        doc, "<table border=\"1\"><tr><td>x</td></tr></table>");
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.border, 3);

    /* border 在首、color 在后 ⇒ 照常 3px（源序内其它声明不干扰）。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "table{border:3px solid; color:red}");
    XTextDocument_setHtml(doc, "<table><tr><td>x</td></tr></table>");
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.border, 3);

    /* 同块两条 border 声明：按源序后者胜（Qt 逐声明 apply 覆盖）。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "table{border:5px solid; border-width:1px}");
    XTextDocument_setHtml(doc, "<table><tr><td>x</td></tr></table>");
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.border, 1);

    /* 居中长手 border-width + 前后无关声明 ⇒ 照常落。 */
    XTextDocument_setDefaultStyleSheet(
        doc,
        "table{color:red; border-width:4px; background-color:#ffffff}");
    XTextDocument_setHtml(doc, "<table><tr><td>x</td></tr></table>");
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.border, 4);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [B9B-3] 通用属性选择器 `[title=x]` 命中/不命中与 `[title]` 存在性。
 * @details Qt：parseAttrib（qcssparser.cpp:2707-2737）+ 节点全量属性表
 *          （qtexthtmlparser.cpp:1957-1962）。属性表口径：裸属性值 "1"
 *          （parseAttributes :1660）、空值不入表（:1673）、值比较大小写
 *          敏感（MatchEqual :2121-2124）。
 */
XQ_TEST(XTextDefaultSheet, attrSelectorTitle)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    /* [title=x]：只命中 title=x 的那一块（a 红；b/c 无红）。 */
    XTextDocument_setDefaultStyleSheet(doc, "p[title=x]{color:#ff0000}");
    XTextDocument_setHtml(
        doc, "<p title=\"x\">a</p><p title=\"y\">b</p><p>c</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "[title=x] 应命中 title=x 的 p（实得 0x%08X）",
                 f->fmt.fgColor);
    XQ_EQ_I64(xtds_countColor(doc, 0xFFFF0000u), 1);

    /* 无规则基线：正文黑。 */
    XTextDocument_setDefaultStyleSheet(doc, "");
    XTextDocument_setHtml(doc, "<p title=\"y\">b</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0u, "无规则时正文应为黑（实得 0x%08X）",
                 f->fmt.fgColor);

    /* [title] 存在性：裸属性命中（值 "1"）。 */
    XTextDocument_setDefaultStyleSheet(doc, "p[title]{color:#0000ff}");
    XTextDocument_setHtml(doc, "<p title>d</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFF0000FFu,
                 "[title] 应命中裸属性（Qt 值 \"1\" 同款；实得 0x%08X）",
                 f->fmt.fgColor);

    /* 空值不命中（Qt parseAttributes :1673 空值不入表）。 */
    XTextDocument_setHtml(doc, "<p title=\"\">e</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFF0000FFu,
                 "[title] 不得命中空值属性（Qt parseAttributes 空值不入表）");

    /* 值比较大小写敏感（Qt MatchEqual）。 */
    XTextDocument_setDefaultStyleSheet(doc, "p[title=x]{color:#ff0000}");
    XTextDocument_setHtml(doc, "<p title=\"X\">f</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor != 0xFFFF0000u,
                 "[title=x] 不得命中 title=X（值比较大小写敏感）");

    XClassDelete((XClass*)doc);
}

/**
 * @brief [B9B-3b] 属性选择器与组合器（祖先 `[attr]` / 兄弟段 `[attr]`）。
 * @details Qt 对祖先与兄弟节点同样查属性表（basicSelectorMatches 对
 *          selector 的每个 basicSelector 逐段做属性判据，
 *          qcssparser.cpp:2107-2155）。本层祖先走 ctx 属性表、兄弟走
 *          XtdCssSib 属性对表（B9B 新增）。兄弟组合器须有父元素
 *          （顶层元素无父 ⇒ 不匹配，Qt previousSiblingNode 同款——
 *          既有用例已锁，这里包一层 div 给出父）。
 */
XQ_TEST(XTextDefaultSheet, attrSelectorWithCombinators)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;

    XQ_REQUIRE(doc != NULL);
    /* 祖先带属性（后代组合器）：div 内 p 红、div 外 p 不红。 */
    XTextDocument_setDefaultStyleSheet(doc, "div[title=t] p{color:#ff0000}");
    XTextDocument_setHtml(doc, "<div title=\"t\"><p>a</p></div><p>b</p>");
    f = xtds_firstInkedFragment(doc);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fgColor == 0xFFFF0000u,
                 "div[title=t] p 应命中（实得 0x%08X）", f->fmt.fgColor);
    XQ_EQ_I64(xtds_countColor(doc, 0xFFFF0000u), 1);

    /* 兄弟段带属性（`+` 组合器；兄弟记录同样携带属性对表）：
     * 只有紧邻 title=t 的那个 p（b）变蓝，c 不变。 */
    XTextDocument_setDefaultStyleSheet(
        doc, "p[title=t] + p{color:#0000ff}");
    XTextDocument_setHtml(
        doc, "<div><p title=\"t\">a</p><p>b</p><p>c</p></div>");
    XQ_EQ_I64(xtds_countColor(doc, 0xFF0000FFu), 1);

    XClassDelete((XClass*)doc);
}

#endif /* XTEXTDOCUMENT_ON */

#endif /* XGUI_ON */
