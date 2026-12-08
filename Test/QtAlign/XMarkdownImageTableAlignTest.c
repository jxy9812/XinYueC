/**
 * @file       XMarkdownImageTableAlignTest.c
 * @brief      Markdown 图片 / GFM 管道表格 / toHtml 列表属性 × Qt 6.8 对齐
 *             契约测试（§B2）。
 * @details    对齐依据（Qt 6.8.3 原文行号 + 本机 Qt 6.8.0 offscreen 探针
 *             /tmp/mdextprobe/probe.cpp、probe3.cpp、probe4.cpp、
 *             probe6.cpp、probe7.cpp 的逐值实测）：
 *             - ①图片（qtextmarkdownimporter.cpp:409-413 MD_SPAN_IMG 设
 *               QTextImageFormat::name=src、:536-543 先累计 alt 再
 *               insertImage）：探针 image ⇒ 一块一图片片段、
 *               `plain=«\uFFFC»`、frag img=1 name=«img.png»；本实现落
 *               XTDFragment.image + imageName（name 属性同源），纯文本
 *               形态差异（U+FFFC vs 空）在交付说明登记；
 *             - ②资源未命中（远程/本地文件）：Qt 走
 *               QTextDocument::loadResource，本框架**未建加载器** ⇒
 *               URL 原文文本占位（不崩、不吞内容）；
 *             - ③GFM 表格（qtmi.cpp:292-296 MD_BLOCK_TABLE 先
 *               insertTable(1,1)、:270-282 TH 设 cell 粗体、:253-268 TD
 *               按 detail->align 设 BlockAlignment）：探针 table2x3
 *               （`| a | b | c |` + `|:--|:-:|--:|` + `| 1 | 22 | 333 |`）
 *               ⇒ blocks=8（前导空块 + 6 单元格 + 尾随空块）、
 *               plain=«\na\nb\nc\n1\n22\n333\n»（单元间 '\n' 不是 '\t'）、
 *               header bold=700/align=0x1、body align=0x81/0x84/0x82、
 *               header cell background 无值（Qt 只加粗、**不加底色**）。
 *               特性门控：仅 `features & XMarkdownFeature_Tables` 时解析
 *               （md4c.c:6173-6181）；CommonMark 档（=0）探针 blocks=1
 *               table=no。pivot 守卫：空表头/列表标记/ATX/围栏/水平线/
 *               引用行都不当表头（空行+分隔行探针 blocks=1
 *               plain «|---| | x |»）。
 *             - ①b 图片导入单步撤销：qtextmarkdownimporter.cpp:162
 *               beginEditBlock ⇒ setMarkdown 恒一步；图片/表格单元格图片
 *               导入后 availableUndoSteps=1、一次 undo 回空文档。
 *             - ④列对齐三种：`:---`=Left / `:---:`=HCenter / `---:`=Right
 *               （MdAlignment，qtmi.cpp:96-108；探针 0x81/0x84/0x82）；
 *             - ⑤表头渲染：解析层片段 Bold（渲染层 XTextEdit 双描边），
 *               文本断言 + toHtml `<b>`；另用离屏 grab 断言**精确**
 *               网格色 0xFFB0B0B0 像素真实绘制（抗锯齿文字灰阶不满足
 *               等值，判据可区分）。
 *             - ⑥toHtml 列表属性（QTextHtmlExporter::emitBlock，
 *               qtextdocument.cpp:3142-3330）：`<ul type="circle|square">`、
 *               `<ol><ol type="a|A|i|I"><ol start="N">`、每个列表开标签
 *               带 `style="margin-top: 0px; ... -qt-list-indent: N;"`、
 *               有序后缀 ')' 追加 `-qt-list-number-suffix: ')';`、`<li>`
 *               带 Qt 的静态块样式串。断言为**列表段逐字节**与 Qt 探针
 *               一致（整文档外壳仍是本框架简化头 `<html><body>`，与 Qt
 *               的 doctype/head 不同——结构等价层面）。
 *             - ⑦嵌套列表：Qt 把子列表开在父 `<li>` 内
 *               （qtextdocument.cpp:3290-3330）；探针 nested-ul 的闭合序
 *               `l3</li></ul></li></ul></li></ul>` 与 mixed-nested 的
 *               `b</li></ol></li>\n<li ...>c</li></ul>` 逐字节断言。
 *             - ⑧泄漏门：运行器 --leak-tolerance=0 零容忍。
 *             - ⑨既有 XMarkdown/XTextDocument/XTextEdit/XTextBrowser 套件
 *               全绿（见交付说明的过滤跑命令）。
 * @note       只依赖公共 API（XMarkdownParser_parse_utf8 + XTextDocument
 *             的图片/资源/表格块 getter + XTextEdit 的 setMarkdown/
 *             setRichPreview + XWidget_grab 离屏渲染）。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "xq_align.h"
#include "XGuiConfig.h" /* 开关头先于门控包含：关断档（-DXGUI_ON=0 /
                           -DXTEXTDOCUMENT_ON=0）也必须能干净编译。 */

#if XGUI_ON && XTEXTDOCUMENT_ON

#include "XMarkdownParser.h"
#include "XTextDocument.h"
#include "XTextEdit.h"
#include "XStringUtils.h"
#include "XMemory.h"
#include "XWidget.h"
#include "XFont.h"
#include "XImage.h"

/* Qt 探针逐字节的 `<li>` 开标签（qtextdocument.cpp:3225-3240 的
 * blockFmt 样式串在缺省文档格式下的输出）。 */
#define XMIT_LI_OPEN                                                       \
    "<li style=\" margin-top:6px; margin-bottom:6px; margin-left:0px;"     \
    " margin-right:0px; -qt-block-indent:0; text-indent:0px;\">"

/* 2026-11-23 C10：公开 clear 已对齐 Qt（连 addResource 登记表一起清）⇒
 * Markdown 导入期的供图改走**文档级资源提供者**（Qt 同款：importer 只
 * 发 insertImage，像素由渲染/文档层 loadResource 链取）。userData 为
 * XImage*。 */
static const void* xmit_imageProvider(void* userData, int type,
                                      const char* url)
{
    if (type == (int)XTDResourceType_ImageResource && url &&
        XStrcmp(url, "img.png") == 0)
        return userData;
    return NULL;
}

/** @brief 解析 Markdown（GitHub 档）到新文档。 */
static XTextDocument* xmit_parse(const char* md)
{
    XTextDocument* doc = XTextDocument_create();
    if (!doc) return NULL;
    XMarkdownParser_parse_utf8(md, doc, (int)XMarkdownDialect_GitHub);
    return doc;
}

/** @brief 断言纯文本与 Qt 探针逐字节一致（失败打印原文）。 */
static void xmit_expectPlain(XTextDocument* doc, const char* plain,
                             const char* what)
{
    char* got;
    if (!doc) {
        xq_fail_at(__FILE__, __LINE__, "%s：文档为空", what);
        return;
    }
    got = XTextDocument_toPlainText(doc);
    xq_check_impl(got != NULL && XStrcmp(got, plain) == 0, "toPlainText",
                  __FILE__, __LINE__, "%s：toPlainText=«%s» 期望 «%s»", what,
                  got ? got : "(null)", plain);
    if (got) XFree_System(got);
}

/** @brief 断言块 bi 是表格单元格且行列号匹配。 */
static void xmit_expectCell(const XTextDocument* doc, int bi, int row, int col,
                            const char* text, const char* what)
{
    const XTDBlock* b = XTextDocument_findBlockByNumber(doc, bi);
    xq_check_impl(XTextDocument_blockIsTableItem(doc, bi), "isTableItem",
                  __FILE__, __LINE__, "%s：块%d 不是表格单元格", what, bi);
    xq_check_impl(XTextDocument_blockTableRow(doc, bi) == row, "tableRow",
                  __FILE__, __LINE__, "%s：块%d row=%d 期望 %d", what, bi,
                  XTextDocument_blockTableRow(doc, bi), row);
    xq_check_impl(XTextDocument_blockTableCol(doc, bi) == col, "tableCol",
                  __FILE__, __LINE__, "%s：块%d col=%d 期望 %d", what, bi,
                  XTextDocument_blockTableCol(doc, bi), col);
    if (b) {
        const char* got = b->fragmentCount > 0 && b->fragments[0].text
                              ? XString_toUtf8(b->fragments[0].text)
                              : "";
        xq_check_impl(got && XStrcmp(got, text) == 0, "cellText",
                      __FILE__, __LINE__, "%s：块%d 文本=«%s» 期望 «%s»",
                      what, bi, got ? got : "(null)", text);
    }
}

/** @brief 断言 HTML 含子串（失败打印全文）。 */
static void xmit_expectHtml(const char* html, const char* needle,
                            const char* what)
{
    xq_check_impl(html && strstr(html, needle) != NULL, "html contains",
                  __FILE__, __LINE__, "%s：未找到 «%s»\nHTML=%s", what, needle,
                  html ? html : "(null)");
}

/* ==================== ① 图片片段 + 资源名（Qt 探针 image） ==================== */

XQ_TEST(XMarkdownImageTableAlign, imageFragmentAndResourceName)
{
    XTextDocument* doc;
    XImage img;
    char* html;
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XImage_init_ex(&img, 4, 3, XImageFormat_ARGB32);
    /* 公开 clear 会清登记表 ⇒ 供图走 provider（C10；Qt 同款）。 */
    XTextDocument_setResourceProvider(doc, xmit_imageProvider, &img);
    XMarkdownParser_parse_utf8("![alt](img.png)", doc,
                               (int)XMarkdownDialect_GitHub);
    /* Qt 探针 image：blocks=1、plain=«\uFFFC»、一图片片段 name=img.png。
       本实现纯文本为空（既有 insertImage 口径，差异已登记）。 */
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_EQ_I64(XTextDocument_fragmentCount(doc, 0), 1);
    {
        const XTDFragment* f = XTextDocument_fragment(doc, 0, 0);
        XQ_CHECK(f != NULL);
        if (f) {
            XQ_CHECK_MSG(f->image != NULL, "图片片段应有 image 像素");
            XQ_CHECK_MSG(f->imageName != NULL, "图片片段应记资源名");
            if (f->image) {
                XQ_EQ_I64(XImage_width(f->image), 4);
                XQ_EQ_I64(XImage_height(f->image), 3);
            }
        }
    }
    XQ_EQ_STR(XTextDocument_fragmentImageName(doc, 0, 0), "img.png");
    html = XTextDocument_toHtml(doc);
    /* Qt 探针 toHtml：`<img src="img.png" alt="alt" title="" />`；本实现
       无 alt/title 槽位，src + 原尺寸属性（结构等价）。 */
    xmit_expectHtml(html, "<img src=\"img.png\"", "图片 src");
    if (html) XFree_System(html);
    /* clone 随片段深拷贝 imageName/image（Qt clone 复制片段格式）。 */
    {
        XTextDocument* clone = XTextDocument_clone(doc);
        XQ_CHECK(clone != NULL);
        if (clone) {
            const XTDFragment* f = XTextDocument_fragment(clone, 0, 0);
            XQ_CHECK(f != NULL && f->image != NULL);
            XQ_EQ_STR(XTextDocument_fragmentImageName(clone, 0, 0), "img.png");
            XClassDelete((XClass*)clone);
        }
    }
    XClassDeinit((XClass*)&img); /* provider 已用完（C10）。 */
    XClassDelete((XClass*)doc);
}

/* ==================== ①b 图片导入恰好一步撤销（Qt beginEditBlock 口径） ==================== */

XQ_TEST(XMarkdownImageTableAlign, imageUndoSingleStep)
{
    XTextDocument* doc = XTextDocument_create();
    XImage img;
    char* got;
    XQ_REQUIRE(doc != NULL);
    XImage_init_ex(&img, 4, 3, XImageFormat_ARGB32);
    XTextDocument_addResource(doc, (int)XTDResourceType_ImageResource,
                              "img.png", &img);
    XClassDeinit((XClass*)&img);
    XTextDocument_setUndoRedoEnabled(doc, true);
    /* Qt 6.8.3 qtextmarkdownimporter.cpp:162 beginEditBlock ⇒ setMarkdown
       整次导入一步撤销；图片片段写入必须走编辑块内的合并快照入口
       （xtd_editBeforeChange），否则每张图多压一步（复核实测旧实现=2 步）。 */
    XMarkdownParser_parse_utf8("![alt](img.png)", doc,
                               (int)XMarkdownDialect_GitHub);
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
    XTextDocument_undo(doc);
    got = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(got != NULL);
    XQ_EQ_STR(got, "");
    XFree_System(got);
    /* 表格单元格内图片（复核实测旧实现=2 步）：图片片段写入 + 表格块
       写入同属一个编辑块 ⇒ 仍恰好一步。 */
    XMarkdownParser_parse_utf8(
        "| ![x](img.png) | b |\n|---|---|\n| 1 | 2 |\n", doc,
        (int)XMarkdownDialect_GitHub);
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
    XTextDocument_undo(doc);
    got = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(got != NULL);
    XQ_EQ_STR(got, "");
    XFree_System(got);
    XClassDeinit((XClass*)&img); /* provider 已用完（C10：图像活到导入结束）。 */
    XClassDelete((XClass*)doc);
}

/* ==================== ② 缺资源 ⇒ URL 文本占位（不崩） ==================== */

XQ_TEST(XMarkdownImageTableAlign, imageMissingResourceUrlPlaceholder)
{
    XTextDocument* doc;
    /* 站内/相对资源名未注册：URL 原文占位（Qt 会走 loadResource）。 */
    doc = xmit_parse("![alt](missing.png)");
    XQ_REQUIRE(doc != NULL);
    xmit_expectPlain(doc, "missing.png", "missing-local");
    XQ_EQ_I64(XTextDocument_fragmentCount(doc, 0), 1);
    {
        const XTDFragment* f = XTextDocument_fragment(doc, 0, 0);
        XQ_CHECK(f != NULL && f->image == NULL);
    }
    XClassDelete((XClass*)doc);
    /* 远程 URL：本轮不建网络加载器 ⇒ URL 文本占位。 */
    doc = xmit_parse("![alt](https://example.com/a.png)");
    XQ_REQUIRE(doc != NULL);
    xmit_expectPlain(doc, "https://example.com/a.png", "missing-remote");
    XClassDelete((XClass*)doc);
    /* 空目的地：落 alt 原文（有 alt 才落）。 */
    doc = xmit_parse("![](alt)");
    XQ_REQUIRE(doc != NULL);
    xmit_expectPlain(doc, "alt", "empty-dest-alt");
    XClassDelete((XClass*)doc);
    /* 行内混排：前后文本原样保留。 */
    doc = xmit_parse("a ![x](nope.png) b");
    XQ_REQUIRE(doc != NULL);
    xmit_expectPlain(doc, "a nope.png b", "inline-missing");
    XClassDelete((XClass*)doc);
}

/* ==================== ③ 表格结构 + toPlainText（Qt 探针 table2x3） ==================== */

XQ_TEST(XMarkdownImageTableAlign, gfTableStructureAndPlainText)
{
    static const char* md =
        "| a | b | c |\n"
        "|:--|:-:|--:|\n"
        "| 1 | 22 | 333 |\n";
    XTextDocument* doc = xmit_parse(md);
    XQ_REQUIRE(doc != NULL);
    /* 探针：3 列表头 + 1 行表体 ⇒ blocks=8 =
       前导空块 + 6 单元格 + 尾随空块。 */
    XQ_EQ_I64(XTextDocument_blockCount(doc), 8);
    xmit_expectPlain(doc, "\na\nb\nc\n1\n22\n333\n", "table2x3");
    XQ_CHECK_MSG(!XTextDocument_blockIsTableItem(doc, 0),
                 "首块应为前导空块（非表格）");
    xmit_expectCell(doc, 1, 0, 0, "a", "table2x3");
    xmit_expectCell(doc, 2, 0, 1, "b", "table2x3");
    xmit_expectCell(doc, 3, 0, 2, "c", "table2x3");
    xmit_expectCell(doc, 4, 1, 0, "1", "table2x3");
    xmit_expectCell(doc, 5, 1, 1, "22", "table2x3");
    xmit_expectCell(doc, 6, 1, 2, "333", "table2x3");
    XQ_CHECK_MSG(!XTextDocument_blockIsTableItem(doc, 7),
                 "末块应为尾随空块（非表格）");
    /* 表体短行补空列 / 长行截断（探针 short-row/long-row）。 */
    XClassDelete((XClass*)doc);
    doc = xmit_parse("| a | b |\n|---|---|\n| 1 |\n");
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 6);
    xmit_expectPlain(doc, "\na\nb\n1\n\n", "short-row");
    xmit_expectCell(doc, 3, 1, 0, "1", "short-row");
    xmit_expectCell(doc, 4, 1, 1, "", "short-row");
    XClassDelete((XClass*)doc);
    doc = xmit_parse("| a | b |\n|---|---|\n| 1 | 2 | 3 | 4 |\n");
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 6);
    xmit_expectCell(doc, 3, 1, 0, "1", "long-row");
    xmit_expectCell(doc, 4, 1, 1, "2", "long-row");
    XClassDelete((XClass*)doc);
}

/* ==================== ③b 特性门控与表头（pivot）守卫 ==================== */

XQ_TEST(XMarkdownImageTableAlign, tableFeatureGatingAndPivotGuards)
{
    static const char* md =
        "| a | b |\n"
        "|---|---|\n"
        "| 1 | 2 |\n";
    XTextDocument* doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    /* CommonMark 档（features=0）：必须不建表（Qt 6.8.3 md4c.c:6173-6181
       只在 MD_FLAG_TABLES 置位时识别分隔行；本机 Qt 6.8.0 探针
       MarkdownDialectCommonMark ⇒ blocks=1 table=no）。 */
    XMarkdownParser_parse_utf8(md, doc, (int)XMarkdownDialect_CommonMark);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_CHECK_MSG(!XTextDocument_blockIsTableItem(doc, 0),
                 "CommonMark 档不得建表");
    xmit_expectPlain(doc, "| a | b | |---|---| | 1 | 2 |", "commonmark-no-table");
    XClassDelete((XClass*)doc);

    /* 空表头（空行 + 分隔行）：md4c 要求 pivot 行是 MD_LINE_TEXT，空行不是
       ⇒ 不建表（Qt 6.8.0 探针：blocks=1、plain «|---| | x |»）。 */
    doc = xmit_parse("\n|---|\n| x |\n");
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_CHECK_MSG(!XTextDocument_blockIsTableItem(doc, 0),
                 "空表头不得建表");
    xmit_expectPlain(doc, "|---| | x |", "empty-header-no-table");
    XClassDelete((XClass*)doc);

    /* 列表项首行带管道：不是顶层表头（列表标记行不是 MD_LINE_TEXT）。
       本框架不支持列表内表格（已登记子集边界），但**内容不得被吞**——
       列表项按续行文本落。 */
    doc = xmit_parse("1. | a | b |\n   |---|---|\n   | 1 | 2 |\n");
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_CHECK_MSG(!XTextDocument_blockIsTableItem(doc, 0),
                 "列表标记行不得当顶层表头");
    {
        const XTDBlock* b = XTextDocument_findBlockByNumber(doc, 0);
        XQ_CHECK(b != NULL && b->isListItem);
    }
    xmit_expectPlain(doc, "| a | b | |---|---| | 1 | 2 |", "list-pipe-kept");
    XClassDelete((XClass*)doc);
}

/* ==================== ④ 列对齐三种（Left/HCenter/Right） ==================== */

XQ_TEST(XMarkdownImageTableAlign, columnAlignments)
{
    static const char* md =
        "| a | b | c |\n"
        "|:--|:-:|--:|\n"
        "| 1 | 22 | 333 |\n";
    XTextDocument* doc = xmit_parse(md);
    XQ_REQUIRE(doc != NULL);
    /* 探针 body align：0x81=Left|VCenter / 0x84=HCenter|VCenter /
       0x82=Right|VCenter（本模型只承载水平位）。表头 Qt TH 分支不设对齐：
       header 0x1=Left。 */
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 1) & 0x0F,
              (int)XTDAlignment_Left);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 2) & 0x0F,
              (int)XTDAlignment_Left);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 3) & 0x0F,
              (int)XTDAlignment_Left);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 4) & 0x0F,
              (int)XTDAlignment_Left);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 5) & 0x0F,
              (int)XTDAlignment_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 6) & 0x0F,
              (int)XTDAlignment_Right);
    /* 缺省列（无冒号）= Left。 */
    XClassDelete((XClass*)doc);
    doc = xmit_parse("| a | b |\n|---|---|\n| 1 | 2 |\n");
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 3) & 0x0F,
              (int)XTDAlignment_Left);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 4) & 0x0F,
              (int)XTDAlignment_Left);
    XClassDelete((XClass*)doc);
}

/* ==================== ⑤ 表头加粗（文本断言 + toHtml）与渲染网格 ==================== */

XQ_TEST(XMarkdownImageTableAlign, headerBoldAndGridRender)
{
    static const char* md =
        "| a | b | c |\n"
        "|:--|:-:|--:|\n"
        "| 1 | 22 | 333 |\n";
    XTextDocument* doc = xmit_parse(md);
    XTextEdit* te;
    XImage* img;
    int iw;
    int ih;
    int x;
    int y;
    int gray = 0;
    int ink = 0;
    XQ_REQUIRE(doc != NULL);
    /* 表头行片段 Bold（Qt 探针 header cell fontWeight=700；Qt 用 cell
       format、本模型落在片段上——渲染等价）。 */
    {
        const XTDFragment* f = XTextDocument_fragment(doc, 1, 0);
        XQ_CHECK(f != NULL && f->fmt.bold);
        f = XTextDocument_fragment(doc, 2, 0);
        XQ_CHECK(f != NULL && f->fmt.bold);
        f = XTextDocument_fragment(doc, 4, 0);
        XQ_CHECK(f != NULL && !f->fmt.bold);
    }
    {
        char* html = XTextDocument_toHtml(doc);
        /* 表头序列化成粗体标签（Qt exporter 把 cell bold 写成
           `<span style="font-weight:700">`；本框架片段序列化用 `<b>`——
           结构等价）。 */
        xmit_expectHtml(html, "<td>\n<p><b>a</b></p></td>", "表头粗体");
        xmit_expectHtml(html, "<p align=\"center\">22</p>", "居中列导出");
        /* [B4D 2026-12-07 用户拍板「按容器真实值」] 表开标签改为按容器
         * 真实值输出：Markdown 导入表 = xtd_tableAdd 的 API 缺省族
         * （border=1/cellSpacing=0/cellPadding=4/collapse）⇒ 如实写出
         * `cellspacing="0"`（QTextHtmlExporter::emitTable 的属性顺序：
         * border -> style -> align -> cellspacing -> cellpadding，
         * qtextdocument.cpp:3416-3427；此前缺省族走硬编码串、省略
         * cellspacing，等于不读容器值）。 */
        xmit_expectHtml(html,
                        "<table border=\"1\""
                        " style=\" border-collapse:collapse;\""
                        " cellspacing=\"0\" cellpadding=\"4\">",
                        "表格开标签");
        if (html) XFree_System(html);
    }
    XClassDelete((XClass*)doc);

    /* 离屏渲染：网格线（#B0B0B0 灰）真实绘制，正文黑字在格内。 */
    te = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(te != NULL);
    {
        XFont f = XWidget_font((XWidget*)te);
        XFont_setPixelSize(&f, 20);
        XWidget_setFont((XWidget*)te, &f);
        XClassDeinit(&f);
    }
    XWidget_resize((XWidget*)te, 420, 160);
    XTextEdit_setMarkdown(te, md);
    XTextEdit_setRichPreview(te, true);
    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    iw = XImage_width(img);
    ih = XImage_height(img);
    for (y = 0; y < ih; ++y) {
        for (x = 0; x < iw; ++x) {
            uint32_t p = XImage_pixel(img, x, y);
            if (p == 0xFFFFFFFFu) continue;
            ink++;
            /* 精确网格色断言（XTE_TABLE_BORDER=0xFFB0B0B0）：抗锯齿文字
               灰阶不满足等值，故能区分「真网格线」与「文字灰边」。 */
            if (p == 0xFFB0B0B0u) gray++;
        }
    }
    xq_check_impl(gray > 20, "tableGridPixels", __FILE__, __LINE__,
                  "表格网格精确色(#B0B0B0)像素=%d（期望 >20，证明网格已绘制）",
                  gray);
    xq_check_impl(ink > 60, "tableTextPixels", __FILE__, __LINE__,
                  "表格区非白像素=%d（期望 >60，证明单元格文本已绘制）",
                  ink);
    XClassDelete((XClass*)img);
    XClassDelete((XClass*)te);
}

/* ==================== ⑥ toHtml 列表属性（Qt 探针逐字节） ==================== */

XQ_TEST(XMarkdownImageTableAlign, toHtmlListAttributes)
{
    XTextDocument* doc;
    char* html;
    /* 无序 '-' ⇒ `<ul>`（Disc 不写 type）；Qt 探针 ul-dash。 */
    doc = xmit_parse("- a\n- b\n");
    XQ_REQUIRE(doc != NULL);
    html = XTextDocument_toHtml(doc);
    xmit_expectHtml(html,
                    "<ul style=\"margin-top: 0px; margin-bottom: 0px;"
                    " margin-left: 0px; margin-right: 0px;"
                    " -qt-list-indent: 1;\">\n" XMIT_LI_OPEN "a</li>\n"
                    XMIT_LI_OPEN "b</li></ul>",
                    "ul-disc");
    if (html) XFree_System(html);
    XClassDelete((XClass*)doc);
    /* '*' ⇒ type="circle"（Qt 探针 ul-star-plus 第一段）。 */
    doc = xmit_parse("* a\n");
    XQ_REQUIRE(doc != NULL);
    html = XTextDocument_toHtml(doc);
    xmit_expectHtml(html,
                    "<ul type=\"circle\" style=\"margin-top: 0px;"
                    " margin-bottom: 0px; margin-left: 0px;"
                    " margin-right: 0px; -qt-list-indent: 1;\">",
                    "ul-circle");
    if (html) XFree_System(html);
    XClassDelete((XClass*)doc);
    /* '+' ⇒ type="square"。 */
    doc = xmit_parse("+ a\n");
    XQ_REQUIRE(doc != NULL);
    html = XTextDocument_toHtml(doc);
    xmit_expectHtml(html,
                    "<ul type=\"square\" style=\"margin-top: 0px;"
                    " margin-bottom: 0px; margin-left: 0px;"
                    " margin-right: 0px; -qt-list-indent: 1;\">",
                    "ul-square");
    if (html) XFree_System(html);
    XClassDelete((XClass*)doc);
    /* 有序 start=5 ⇒ `<ol start="5" ...>`（Qt 探针 ol-start5）。 */
    doc = xmit_parse("5. five\n6. six\n");
    XQ_REQUIRE(doc != NULL);
    html = XTextDocument_toHtml(doc);
    xmit_expectHtml(html,
                    "<ol start=\"5\" style=\"margin-top: 0px;"
                    " margin-bottom: 0px; margin-left: 0px;"
                    " margin-right: 0px; -qt-list-indent: 1;\">",
                    "ol-start5");
    xmit_expectHtml(html, XMIT_LI_OPEN "five</li>\n" XMIT_LI_OPEN
                    "six</li></ol>",
                    "ol-start5-items");
    if (html) XFree_System(html);
    XClassDelete((XClass*)doc);
    /* 缺省 start=1 不写 start 属性（Qt 探针 ol）。 */
    doc = xmit_parse("1. one\n2. two\n");
    XQ_REQUIRE(doc != NULL);
    html = XTextDocument_toHtml(doc);
    xmit_expectHtml(html, "<ol style=\"margin-top: 0px;", "ol-no-start");
    xq_check_impl(html && strstr(html, "<ol start=") == NULL, "ol-no-start-attr",
                  __FILE__, __LINE__, "start=1 不应写 start 属性：%s", html);
    if (html) XFree_System(html);
    XClassDelete((XClass*)doc);
    /* `1)` 分隔符 ⇒ 序号后缀 ')'（Qt 探针 1) 的
       `-qt-list-number-suffix: ')';`）。 */
    doc = xmit_parse("1) a\n2) b\n");
    XQ_REQUIRE(doc != NULL);
    html = XTextDocument_toHtml(doc);
    xmit_expectHtml(html,
                    "<ol style=\"margin-top: 0px; margin-bottom: 0px;"
                    " margin-left: 0px; margin-right: 0px;"
                    " -qt-list-indent: 1;"
                    " -qt-list-number-suffix: ')';\"",
                    "ol-suffix-paren");
    if (html) XFree_System(html);
    XClassDelete((XClass*)doc);
    /* 有序 type 四档（Qt exporter switch，qtextdocument.cpp:3174-3177）：
       Markdown 恒 Decimal，Alpha/Roman 由 HTML `<ol type>` 管线落块后
       再导出——验证 toHtml 的 type="a|A|i|I" 全档。 */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setHtml(doc, "<ol type=\"a\" start=\"4\"><li>a</li></ol>");
    html = XTextDocument_toHtml(doc);
    xmit_expectHtml(html,
                    "<ol type=\"a\" start=\"4\" style=\"margin-top: 0px;",
                    "ol-type-alpha");
    if (html) XFree_System(html);
    XTextDocument_setHtml(doc, "<ol type=\"I\"><li>a</li></ol>");
    html = XTextDocument_toHtml(doc);
    xmit_expectHtml(html,
                    "<ol type=\"I\" style=\"margin-top: 0px;",
                    "ol-type-upper-roman");
    if (html) XFree_System(html);
    XClassDelete((XClass*)doc);
}

/* ==================== ⑦ 嵌套列表 toHtml（Qt 探针 nested/mixed） ==================== */

XQ_TEST(XMarkdownImageTableAlign, nestedListToHtml)
{
    XTextDocument* doc = xmit_parse("- l1\n  - l2\n    - l3\n");
    char* html;
    XQ_REQUIRE(doc != NULL);
    html = XTextDocument_toHtml(doc);
    /* Qt 探针 nested-ul：子列表开在父 <li> 内、闭合序
       `l3</li></ul></li></ul></li></ul>`。 */
    xmit_expectHtml(html,
                    XMIT_LI_OPEN "l1\n"
                    "<ul style=\"margin-top: 0px; margin-bottom: 0px;"
                    " margin-left: 0px; margin-right: 0px;"
                    " -qt-list-indent: 2;\">\n" XMIT_LI_OPEN "l2\n"
                    "<ul style=\"margin-top: 0px; margin-bottom: 0px;"
                    " margin-left: 0px; margin-right: 0px;"
                    " -qt-list-indent: 3;\">\n" XMIT_LI_OPEN
                    "l3</li></ul></li></ul></li></ul>",
                    "nested-ul");
    if (html) XFree_System(html);
    XClassDelete((XClass*)doc);
    /* 混合嵌套（Qt 探针 mixed-nested）：子 ol 在 ul 的 li 内，回父层
       闭合子列表后继续父 <li>。 */
    doc = xmit_parse("- a\n  1. b\n- c\n");
    XQ_REQUIRE(doc != NULL);
    html = XTextDocument_toHtml(doc);
    xmit_expectHtml(html,
                    XMIT_LI_OPEN "a\n"
                    "<ol style=\"margin-top: 0px; margin-bottom: 0px;"
                    " margin-left: 0px; margin-right: 0px;"
                    " -qt-list-indent: 2;\">\n" XMIT_LI_OPEN
                    "b</li></ol></li>\n" XMIT_LI_OPEN "c</li></ul>",
                    "mixed-nested");
    if (html) XFree_System(html);
    XClassDelete((XClass*)doc);
}

/* ==================== 附：表格导入恰好一步撤销（对齐列表 undo 口径） ==================== */

XQ_TEST(XMarkdownImageTableAlign, tableUndoSingleStep)
{
    XTextDocument* doc = XTextDocument_create();
    char* got;
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setUndoRedoEnabled(doc, true);
    XMarkdownParser_parse_utf8(
        "| a | b |\n|---|---|\n| 1 | 2 |\n", doc,
        (int)XMarkdownDialect_GitHub);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 6);
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
    XTextDocument_undo(doc);
    got = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(got != NULL);
    XQ_EQ_STR(got, "");
    XFree_System(got);
    XClassDelete((XClass*)doc);
}

/* ==================== 附：列内行内格式照常解析（Qt 探针 table-inline） ==================== */

XQ_TEST(XMarkdownImageTableAlign, tableInlineFormats)
{
    XTextDocument* doc = xmit_parse("| *h1* | `h2` |\n|---|---|\n| x | y |\n");
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 6);
    {
        const XTDFragment* f = XTextDocument_fragment(doc, 1, 0);
        XQ_CHECK(f != NULL && f->fmt.bold && f->fmt.italic);
        /* 表头 cell 级粗体覆盖行内代码（Qt：cell format FooterWeight=700
           独立于片段自带的 mono 字体）。 */
        f = XTextDocument_fragment(doc, 2, 0);
        XQ_CHECK(f != NULL && f->fmt.bold);
        XQ_CHECK(f != NULL && f->fmt.fontFamily != NULL);
        if (f && f->fmt.fontFamily)
            XQ_EQ_STR(XString_toUtf8(f->fmt.fontFamily), "monospace");
    }
    XClassDelete((XClass*)doc);
}

#endif /* XGUI_ON && XTEXTDOCUMENT_ON */
