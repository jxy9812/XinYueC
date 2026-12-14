/**
 * @file       XTextAnchorAlignTest.c
 * @brief      XTextEdit::scrollToAnchor × Qt 6.8 对齐契约测试（B6）。
 * @details    对齐依据（Qt 6.8.3 原文行号 + 本机 Qt 6.8.0 offscreen 探针
 *             /tmp/qtprobe_anchor/probe3.cpp 的逐值实测）：
 *
 *             - **锚点登记**：HTML `<a name="x">` 与任意起始标签的
 *               `id="x"` 都成为命名锚点——qtexthtmlparser.cpp:1759-1761
 *               （Html_a 的 name ⇒ setAnchorNames）与 :1907-1910（通用
 *               id ⇒ setAnchor(true)+setAnchorNames）。探针 case1/case5a/
 *               case5b：`<a name="sec2">`、`<a id>`、`<h2 id>` 三种写法
 *               scrollToAnchor 后 vbar 均落到目标块顶（154/154/158）。
 *             - **滚动定位**：QWidgetTextControl::anchorPosition 取
 *               rectForPosition 的行顶（qwidgettextcontrol.cpp:3116-
 *               3141），QTextEdit::scrollToAnchor 用它设垂直滚动条
 *               （qtextedit.cpp:2373-2389）。探针 case1：40 块文档里
 *               block5 顶=154，scrollToAnchor("sec2") ⇒ vbar=154，目标行
 *               位于视口顶。
 *             - **同名取首个**：QWidgetTextControl::anchorPosition 按
 *               文档顺序扫描、先命中先返回。探针 case4：同名锚在 block5
 *               与 block25 ⇒ vbar=154（=block5 顶），不是 754。
 *             - **块内多片段锚点**：Qt 取锚点所在**片段**的
 *               rectForPosition（qwidgettextcontrol.cpp:3128-3137），不是
 *               整块末尾；本层 XTERichGeom 的 fragOff/fragLen 是片段内
 *               偏移，须按前序片段文本长换算成块内偏移再比较（Review
 *               2026-11-18 实锅：未换算时 `<p><b>…</b><a name>` 的块中
 *               锚点全部落到块末行）。用例 midBlockAnchorUsesOwnVisualLine
 *               用同块双锚点（early<late）钉住。
 *             - **编辑态行高**：XTE_LINE_HEIGHT=16 只是兜底，编辑态滚动
 *               按内嵌编辑器实测行高（XPlainTextEdit_cursorRect 的
 *               height）；用例 editModeUsesMeasuredLineHeight 断言
 *               滚动值 = 块号 × 实测行高。
 *             - **未知锚点 = 滚回文档顶（Qt 实文，不是「不动」）**：
 *               anchorPosition 未命中返回 QPointF()（y=0）⇒ 无条件
 *               `vbar->setValue(0)`。探针 case2：vbar=100 时
 *               scrollToAnchor("no-such-anchor") ⇒ 0。Qt 自身 doc 注释
 *               （qtextedit.cpp:2368-2372 "does nothing if ... isn't
 *               found"）与实文不一致，本批按工程铁律「Qt 6.8 真语义
 *               优先」取实文（任务书 ② 的「不动」前提已登记冲突）。
 *             - **空锚点早退**：qtextedit.cpp:2376-2377 `name.isEmpty()
 *               return;`，vbar 不动（探针 case3：before=0 after=0）。
 *             - **不可见 ⇒ 挂起、show 首帧消费（SCROLLANCHOR 2026-12-10）**：
 *               qtextedit.cpp:2379-2382 `if (!isVisible()) { d->
 *               anchorToScrollToWhenVisible = name; return; }` + showEvent
 *               :1892-1903（消费后清空）。不可见时滚动范围未建，立即
 *               setValue 会被钳成 0 且显示后无补滚，整次调用丢失。锁定点：
 *               隐藏期间调用不滚动（值不变，杀死旧的「立即 setValue」）、
 *               重新 show 后滚到目标（杀死「无补滚」）、消费后不重放、
 *               单槽后调盖前调（qtextedit_p.h:99 单 QString 槽）。
 *             - **Markdown 标题不自动建锚点**：探针 case6 实测
 *               setMarkdown("# Title") 后 document()->toHtml() 无
 *               `<a name`，scrollToAnchor("Title") 按未命中处理 ⇒ 本测
 *               用文档侧表 anchorCount/anchorPosition 直接钉住「零锚点」。
 *             - **clear 清表**：`XTextDocument_clear`（经
 *               xtd_clearBlocksOnly）清空锚点表，再 scroll 不得命中旧位置。
 *             - **安全**：NULL 控件 / NULL 锚点 / 空串按 Qt 早退，不改滚动。
 *
 * @note       本测试只消费公共 API：XTextEdit_setHtml/setRichPreview/
 *             scrollToAnchor/document、XTextDocument_anchorCount/
 *             anchorPosition/clear、XAbstractScrollArea_verticalScrollBar、
 *             XScrollBar_value。目标行几何断言用「第 N 块 × 当前字体
 *             行高」：40 个等高单行块、无换行、无标题，预览布局的块顶
 *             y 与测试同源（同一 XWidget_font + XPainter_textHeight 度量，
 *             XTextEdit.c 的 xte_walkRich 即此口径）。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "xq_align.h"
#include "XGuiConfig.h" /* 开关头先于门控包含：裁剪构建也必须能干净编译。 */

#if XGUI_ON && XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON && \
    XTEXTEDIT_ON && XTEXTDOCUMENT_ON

#include "XTextEdit.h"
#include "XTextDocument.h"
#include "XAbstractScrollArea.h"
#include "XScrollBar.h"
#include "XWidget.h"
#include "XPainter.h"
#include "XFont.h"
#include "XStringUtils.h"
#include "XMemory.h"

#include <string.h>

/** @brief 测试文档块数（40 块足够产生滚动范围）。 */
#define XTA_BLOCKS 40
/** @brief 命名锚点所在块号（首个）。 */
#define XTA_ANCHOR_AT 5
/** @brief 同名重复锚点的第二处块号。 */
#define XTA_DUP_AT 25

/** @brief 构造 N 个等高 `<p>` 块；anchorHtml 非 NULL 时插在指定块首。
 *  @param out 输出缓冲。
 *  @param cap 缓冲容量（本测试固定 4096，内容约 1.2KB，不会截断）。
 *  @param at5 第 XTA_ANCHOR_AT 块前插入的 HTML（NULL=不插）。
 *  @param at25 第 XTA_DUP_AT 块前插入的 HTML（NULL=不插）。 */
static void xta_buildHtml(char* out, size_t cap, const char* at5,
                          const char* at25)
{
    int i;
    size_t o = 0;
    if (!out || cap < 64) return;
    out[0] = '\0';
    o += (size_t)XSnprintf(out + o, cap - o, "<html><body>");
    for (i = 0; i < XTA_BLOCKS; ++i) {
        if (i == XTA_ANCHOR_AT && at5)
            o += (size_t)XSnprintf(out + o, cap - o, "%s", at5);
        if (i == XTA_DUP_AT && at25)
            o += (size_t)XSnprintf(out + o, cap - o, "%s", at25);
        o += (size_t)XSnprintf(out + o, cap - o,
                               "<p>line %d ................</p>", i);
    }
    XSnprintf(out + o, cap - o, "</body></html>");
}

/** @brief 建宿主 + XTextEdit（子控件形态，避免顶层窗装饰干扰几何），
 *         设好几何与显示态，并给出壳垂直滚动条与当前字体行高。
 *  @param hostOut 输出宿主（调用方最后 XClassDelete 整个树）。
 *  @param vsbOut 输出壳垂直滚动条（借用，随宿主失效）。
 *  @param lineHOut 输出 XWidget_font 的文本行高（px）。
 *  @return 新控件；失败 NULL（宿主已自行清理）。 */
static XTextEdit* xta_setup(XWidget** hostOut, XScrollBar** vsbOut,
                            int* lineHOut)
{
    XWidget* host;
    XTextEdit* te;
    XFont font;
    if (hostOut) *hostOut = NULL;
    if (vsbOut) *vsbOut = NULL;
    if (lineHOut) *lineHOut = 0;
    host = XWidget_create(NULL, 0);
    if (!host) return NULL;
    te = XTextEdit_create(host, 0);
    if (!te) {
        XClassDelete((XClass*)host);
        return NULL;
    }
    XWidget_resize((XWidget*)te, 360, 100);
    /* [SCROLLANCHOR 2026-12-10] 宿主必须显示：scrollToAnchor 的「不可见
     * ⇒ 挂起」闸按 Qt isVisible 口径判定（子件生效可见要求父链可见）。
     * 旧夹具只 show 子控件、宿主恒隐藏 ⇒ te 生效不可见，新闸下逐用例
     * 全部挂起不滚（旧行为「不判可见性」恰被这条夹具隐式依赖）。宿主
     * 在位 ⇒ SHOW 事件沿树传播，te 生效可见，可见路径断言保持原口径。 */
    XWidget_show(host);
    XWidget_show((XWidget*)te);
    if (hostOut) *hostOut = host;
    if (vsbOut)
        *vsbOut = XAbstractScrollArea_verticalScrollBar(
            (XAbstractScrollArea*)te);
    font = XWidget_font((const XWidget*)te);
    if (lineHOut) *lineHOut = XPainter_textHeight(&font);
    XClassDeinit(&font);
    return te;
}

/** @brief ① HTML `<a name="sec2">` ⇒ scrollToAnchor 滚动到目标行顶。
 *  @details 40 块等高文档，锚点在第 5 块（0 起）⇒ 预览布局的块顶
 *           y = 5 × 行高（每块一个可视行）；滚动值应精确等于该 y，
 *           且目标行顶落在视口内。 */
XQ_TEST(XTextAnchor, namedAnchorScrollsToTargetLine)
{
    XWidget* host = NULL;
    XScrollBar* vsb = NULL;
    XTextEdit* te;
    XTextDocument* doc;
    char html[4096];
    int lineH = 0;
    int expected;
    int vh;
    te = xta_setup(&host, &vsb, &lineH);
    XQ_REQUIRE(te != NULL);
    XQ_REQUIRE(host != NULL);
    XQ_REQUIRE(vsb != NULL);
    XQ_REQUIRE(lineH > 0);

    xta_buildHtml(html, sizeof(html),
                  "<p><a name=\"sec2\"></a>ANCHOR-TARGET</p>", NULL);
    XTextEdit_setHtml(te, html);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    /* 锚点单独占一个 `<p>` 段：40 个 line 段 + 1 个锚点段 = 41 块
     * （Qt 6.8.0 探针 case1 同形文档 blocks=41）。 */
    XQ_EQ_I64(XTextDocument_blockCount(doc), XTA_BLOCKS + 1);
    XQ_EQ_I64(XTextDocument_anchorCount(doc), 1);
    XQ_CHECK_MSG(XTextDocument_anchorPosition(doc, "sec2") >= 0,
                 "`<a name=\"sec2\">` 未登记为锚点");

    XTextEdit_setRichPreview(te, true);
    XQ_CHECK(XTextEdit_isRichPreview(te));
    XQ_CHECK_MSG(XScrollBar_maximum(vsb) > 0, "滚动范围未建立（max=%d）",
                 XScrollBar_maximum(vsb));

    XScrollBar_setValue(vsb, 0);
    XTextEdit_scrollToAnchor(te, "sec2");
    expected = XTA_ANCHOR_AT * lineH;
    XQ_EQ_I64(XScrollBar_value(vsb), expected);

    {
        XWidget* vp = XAbstractScrollArea_viewport(
            (const XAbstractScrollArea*)te);
        vh = vp ? XWidget_height(vp) : XWidget_height((XWidget*)te);
    }
    XQ_CHECK_MSG(vh > 0 && XScrollBar_value(vsb) + vh > expected,
                 "目标行应可见：value=%d vh=%d targetY=%d",
                 XScrollBar_value(vsb), vh, expected);

    /* 锚点表随 clone 复制（Qt clone 复制片段 charFormat ⇒ AnchorName
     * 属性随内容到副本；本层侧表须显式复制）。 */
    {
        XTextDocument* copy = XTextDocument_clone(doc);
        XQ_REQUIRE(copy != NULL);
        XQ_EQ_I64(XTextDocument_anchorCount(copy), 1);
        XQ_EQ_I64(XTextDocument_anchorPosition(copy, "sec2"),
                  XTextDocument_anchorPosition(doc, "sec2"));
        XClassDelete((XClass*)copy);
    }

    XClassDelete((XClass*)host); /* 父子所有权：连带销毁 te 与内部文档。 */
}

/** @brief ①b 块内多片段锚点按**锚点所在片段的可视行**定位。
 *  @details 回归 Review 2026-11-18 实锅：XTERichGeom 的 fragOff/fragLen 是
 *           片段内偏移，而 xte_docLocate 给出的是块内偏移；不换算会让
 *           块内第 2 个及以后片段的锚点全部匹配不上，回落块末行
 *           （`<p><b>…</b><a name>` 实跑双锚点同值）。本用例在同一 `<p>`
 *           内用 `<b>` 制造片段切分：early 锚点在长 bold 片段之后的普通
 *           片段首，late 锚点在同一片段靠后；窄控件强制软换行。断言
 *           early 的滚动值严格小于 late（旧口径两者都等于块末行 ⇒ 相等）。
 *           Qt 对照：QWidgetTextControl::anchorPosition 取锚点所在片段
 *           rectForPosition（qwidgettextcontrol.cpp:3128-3137），不是块尾。 */
XQ_TEST(XTextAnchor, midBlockAnchorUsesOwnVisualLine)
{
    XWidget* host = NULL;
    XScrollBar* vsb = NULL;
    XTextEdit* te;
    XTextDocument* doc;
    char html[8192];
    size_t o = 0;
    int lineH = 0;
    int i;
    int vEarly;
    int vLate;
    te = xta_setup(&host, &vsb, &lineH);
    XQ_REQUIRE(te != NULL && host != NULL && vsb != NULL);
    XQ_REQUIRE(lineH > 0);
    XWidget_resize((XWidget*)te, 160, 100); /* 窄窗：长段必软换行多行。 */

    o += (size_t)XSnprintf(html + o, sizeof(html) - o,
                           "<html><body><p>lead <b>");
    for (i = 0; i < 80; ++i)
        o += (size_t)XSnprintf(html + o, sizeof(html) - o, "word ");
    o += (size_t)XSnprintf(html + o, sizeof(html) - o,
                           "</b><a name=\"early\"></a>");
    for (i = 0; i < 40; ++i)
        o += (size_t)XSnprintf(html + o, sizeof(html) - o, "norm ");
    o += (size_t)XSnprintf(html + o, sizeof(html) - o,
                           "<a name=\"late\"></a>");
    for (i = 0; i < 6; ++i)
        o += (size_t)XSnprintf(html + o, sizeof(html) - o, "tail ");
    o += (size_t)XSnprintf(html + o, sizeof(html) - o, "</p>");
    for (i = 0; i < 20; ++i)
        o += (size_t)XSnprintf(html + o, sizeof(html) - o,
                               "<p>filler %d ................</p>", i);
    XSnprintf(html + o, sizeof(html) - o, "</body></html>");

    XTextEdit_setHtml(te, html);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_CHECK_MSG(XTextDocument_anchorPosition(doc, "early") >= 0,
                 "early 锚点未登记");
    XQ_CHECK_MSG(XTextDocument_anchorPosition(doc, "late") >
                     XTextDocument_anchorPosition(doc, "early"),
                 "late 锚点位置应在 early 之后");

    XTextEdit_setRichPreview(te, true);
    XQ_REQUIRE(XScrollBar_maximum(vsb) > 0);
    XTextEdit_scrollToAnchor(te, "early");
    vEarly = XScrollBar_value(vsb);
    XTextEdit_scrollToAnchor(te, "late");
    vLate = XScrollBar_value(vsb);
    XQ_CHECK_MSG(vEarly < vLate,
                 "块内多片段锚点应各落各的可视行：early=%d late=%d"
                 "（相等即回落块末行，片段内/块内偏移口径未换算）",
                 vEarly, vLate);

    XClassDelete((XClass*)host);
}

/** @brief ①c 编辑态按**实测行高**滚动（不是编译期常量 16）。
 *  @details 回归 Review 2026-11-18 次要项：XTE_LINE_HEIGHT=16 是字体度量
 *           失败兜底，内嵌编辑器真实行高由字体实测（XPlainTextEdit.c 的
 *           xpe_ctlLineHeight；本机默认字体经 XTextEdit_cursorRect 实测
 *           24px）。本用例在编辑态（默认 m_richPreview=false）滚到第 5
 *           块锚点，断言滚动值 = 5 × XTextEdit_cursorRect().height；旧
 *           常量口径会差 5×(24−16)=40px。 */
XQ_TEST(XTextAnchor, editModeUsesMeasuredLineHeight)
{
    XWidget* host = NULL;
    XTextEdit* te;
    XTextDocument* doc;
    XScrollBar* editorVsb;
    XRect cr;
    char html[4096];
    int lineH;
    te = xta_setup(&host, NULL, NULL);
    XQ_REQUIRE(te != NULL && host != NULL);
    XQ_REQUIRE(te->m_editor != NULL);
    XWidget_resize((XWidget*)te, 200, 100);
    xta_buildHtml(html, sizeof(html),
                  "<p><a name=\"sec2\"></a>ANCHOR-TARGET</p>", NULL);
    XTextEdit_setHtml(te, html);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_CHECK(XTextDocument_anchorPosition(doc, "sec2") >= 0);
    XQ_CHECK_MSG(!XTextEdit_isRichPreview(te), "默认应为编辑态");

    editorVsb = XAbstractScrollArea_verticalScrollBar(
        (XAbstractScrollArea*)te->m_editor);
    XQ_REQUIRE(editorVsb != NULL);
    XQ_REQUIRE(XScrollBar_maximum(editorVsb) > 0);
    cr = XTextEdit_cursorRect(te);
    lineH = cr.height;
    XQ_REQUIRE(lineH > 0);
    XScrollBar_setValue(editorVsb, 0);
    XTextEdit_scrollToAnchor(te, "sec2");
    XQ_EQ_I64(XScrollBar_value(editorVsb), XTA_ANCHOR_AT * lineH);

    XClassDelete((XClass*)host);
}

/** @brief ② 未知锚点按 Qt 6.8 实文滚回文档顶（不是「不动」）。
 *  @details Qt 源码 qtextedit.cpp:2373-2389 + 本机 6.8.0 探针 case2：
 *           anchorPosition 未命中返回 QPointF()（0,0）⇒ vbar->setValue(0)。
 *           这里先滚到锚点行（value>0），再查未知名，断言 value==0——
 *           若实现退化为「不动」，value 会保持原值，本断言即失败。 */
XQ_TEST(XTextAnchor, unknownAnchorFollowsQtActualBehavior)
{
    XWidget* host = NULL;
    XScrollBar* vsb = NULL;
    XTextEdit* te;
    char html[4096];
    int lineH = 0;
    int before;
    te = xta_setup(&host, &vsb, &lineH);
    XQ_REQUIRE(te != NULL && host != NULL && vsb != NULL);
    xta_buildHtml(html, sizeof(html),
                  "<p><a name=\"sec2\"></a>ANCHOR-TARGET</p>", NULL);
    XTextEdit_setHtml(te, html);
    XTextEdit_setRichPreview(te, true);
    XQ_REQUIRE(XScrollBar_maximum(vsb) > XTA_ANCHOR_AT * lineH);

    XTextEdit_scrollToAnchor(te, "sec2");
    XQ_EQ_I64(XScrollBar_value(vsb), XTA_ANCHOR_AT * lineH);

    XScrollBar_setValue(vsb, XTA_ANCHOR_AT * lineH);
    before = XScrollBar_value(vsb);
    XQ_CHECK_MSG(before > 0, "前置滚动值应为正：%d", before);
    XTextEdit_scrollToAnchor(te, "no-such-anchor");
    XQ_EQ_I64(XScrollBar_value(vsb), 0); /* Qt 实文：未命中 ⇒ 顶。 */

    XClassDelete((XClass*)host);
}

/** @brief ③ XTextDocument_clear 清空锚点表，再 scroll 不命中旧位置。 */
XQ_TEST(XTextAnchor, clearEmptiesAnchorTable)
{
    XWidget* host = NULL;
    XScrollBar* vsb = NULL;
    XTextEdit* te;
    XTextDocument* doc;
    char html[4096];
    int lineH = 0;
    te = xta_setup(&host, &vsb, &lineH);
    XQ_REQUIRE(te != NULL && host != NULL && vsb != NULL);
    xta_buildHtml(html, sizeof(html),
                  "<p><a name=\"sec2\"></a>ANCHOR-TARGET</p>", NULL);
    XTextEdit_setHtml(te, html);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_anchorCount(doc), 1);
    XQ_CHECK(XTextDocument_anchorPosition(doc, "sec2") >= 0);

    XTextDocument_clear(doc);
    XQ_EQ_I64(XTextDocument_anchorCount(doc), 0);
    XQ_EQ_I64(XTextDocument_anchorPosition(doc, "sec2"), -1);

    /* 文档已空：滚动值归 0，再按旧名滚动不得命中旧位置（Qt 未命中口径
     * ⇒ 顶；这里已是顶，断言保持 0 即「不跳到旧锚点行」）。 */
    XTextEdit_setRichPreview(te, true);
    XScrollBar_setValue(vsb, 0);
    XTextEdit_scrollToAnchor(te, "sec2");
    XQ_EQ_I64(XScrollBar_value(vsb), 0);

    XClassDelete((XClass*)host);
}

/** @brief ④ 同名锚点取首个（Qt 文档顺序扫描口径）。 */
XQ_TEST(XTextAnchor, duplicateNameKeepsFirst)
{
    XWidget* host = NULL;
    XScrollBar* vsb = NULL;
    XTextEdit* te;
    XTextDocument* doc;
    char html[4096];
    int lineH = 0;
    int firstY;
    int secondY;
    te = xta_setup(&host, &vsb, &lineH);
    XQ_REQUIRE(te != NULL && host != NULL && vsb != NULL);
    xta_buildHtml(html, sizeof(html),
                  "<p><a name=\"dup\">first</a></p>",
                  "<p><a name=\"dup\">second</a></p>");
    XTextEdit_setHtml(te, html);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    /* 同名去重：表内只有一个条目。 */
    XQ_EQ_I64(XTextDocument_anchorCount(doc), 1);
    XQ_CHECK(XTextDocument_anchorPosition(doc, "dup") >= 0);

    XTextEdit_setRichPreview(te, true);
    XQ_REQUIRE(XScrollBar_maximum(vsb) > XTA_DUP_AT * lineH);
    XTextEdit_scrollToAnchor(te, "dup");
    firstY = XTA_ANCHOR_AT * lineH;
    secondY = XTA_DUP_AT * lineH;
    XQ_EQ_I64(XScrollBar_value(vsb), firstY);
    XQ_CHECK_MSG(XScrollBar_value(vsb) != secondY,
                 "同名锚点不得命中后登记项：value=%d secondY=%d",
                 XScrollBar_value(vsb), secondY);

    XClassDelete((XClass*)host);
}

/** @brief ⑤ `<a id>` 与通用 `<h2 id>` 都登记为锚点（Qt 通用 id 口径）。 */
XQ_TEST(XTextAnchor, idAttributeRegistersAnchor)
{
    XWidget* host = NULL;
    XScrollBar* vsb = NULL;
    XTextEdit* te;
    XTextDocument* doc;
    char html[4096];
    int lineH = 0;
    te = xta_setup(&host, &vsb, &lineH);
    XQ_REQUIRE(te != NULL && host != NULL && vsb != NULL);

    /* `<a id>`：与 `<a name>` 同位置同滚动结果。 */
    xta_buildHtml(html, sizeof(html),
                  "<p><a id=\"secid\"></a>ANCHOR-ID</p>", NULL);
    XTextEdit_setHtml(te, html);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_anchorCount(doc), 1);
    XQ_CHECK_MSG(XTextDocument_anchorPosition(doc, "secid") >= 0,
                 "`<a id=\"secid\">` 未登记为锚点");
    XTextEdit_setRichPreview(te, true);
    XQ_REQUIRE(XScrollBar_maximum(vsb) > XTA_ANCHOR_AT * lineH);
    XTextEdit_scrollToAnchor(te, "secid");
    XQ_EQ_I64(XScrollBar_value(vsb), XTA_ANCHOR_AT * lineH);

    /* 通用 id：`<h2 id="hid">`（非 a 标签）同样登记；块顶 y 与块内字号
     * 无关（标题行高只影响该块自身高度，不影响块顶）。 */
    xta_buildHtml(html, sizeof(html),
                  "<h2 id=\"hid\">HEAD</h2>", NULL);
    XTextEdit_setHtml(te, html);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_anchorCount(doc), 1);
    XQ_CHECK_MSG(XTextDocument_anchorPosition(doc, "hid") >= 0,
                 "`<h2 id=\"hid\">` 未登记为锚点（Qt 通用 id 分支）");
    XScrollBar_setValue(vsb, 0);
    XTextEdit_scrollToAnchor(te, "hid");
    XQ_EQ_I64(XScrollBar_value(vsb), XTA_ANCHOR_AT * lineH);

    XClassDelete((XClass*)host);
}

/** @brief ⑥ appendHtml 尾追加同样登记锚点（解析器 clearFirst=false 路径）。 */
XQ_TEST(XTextAnchor, appendHtmlRegistersAnchor)
{
    XWidget* host = NULL;
    XTextEdit* te;
    XTextDocument* doc;
    char html[4096];
    te = xta_setup(&host, NULL, NULL);
    XQ_REQUIRE(te != NULL && host != NULL);
    XTextEdit_setPlainText(te, "first\nsecond");
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_anchorCount(doc), 0);
    XTextDocument_appendHtml(doc, "<p><a name=\"app\"></a>APPEND</p>");
    XQ_EQ_I64(XTextDocument_anchorCount(doc), 1);
    XQ_CHECK_MSG(XTextDocument_anchorPosition(doc, "app") >= 0,
                 "appendHtml 的 `<a name=\"app\">` 未登记");
    xta_buildHtml(html, sizeof(html),
                  "<p><a name=\"sec2\"></a>ANCHOR-TARGET</p>", NULL);
    XTextEdit_setHtml(te, html);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_CHECK_MSG(XTextDocument_anchorPosition(doc, "app") < 0,
                 "setHtml 应替换整篇并清掉旧锚点");
    XQ_EQ_I64(XTextDocument_anchorCount(doc), 1);

    XClassDelete((XClass*)host);
}

/** @brief ⑦ Markdown 标题不自动建锚点（Qt 6.8.0 探针口径）。 */
XQ_TEST(XTextAnchor, markdownHeadingsAreNotAnchors)
{
    XWidget* host = NULL;
    XScrollBar* vsb = NULL;
    XTextEdit* te;
    XTextDocument* doc;
    int lineH = 0;
    char md[2048];
    size_t o = 0;
    int i;
    te = xta_setup(&host, &vsb, &lineH);
    XQ_REQUIRE(te != NULL && host != NULL && vsb != NULL);
    XQ_REQUIRE(lineH > 0);
    o += (size_t)XSnprintf(md + o, sizeof(md) - o, "# Title\n\n");
    for (i = 0; i < 20; ++i)
        o += (size_t)XSnprintf(md + o, sizeof(md) - o,
                               "para %d lorem ipsum dolor sit amet\n\n", i);
    XTextEdit_setMarkdown(te, md);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    /* Qt 6.8.0 offscreen 探针：setMarkdown("# Title") 的 toHtml 无
     * `<a name`；标题不产生 AnchorName。 */
    XQ_EQ_I64(XTextDocument_anchorCount(doc), 0);
    XQ_EQ_I64(XTextDocument_anchorPosition(doc, "Title"), -1);

    XClassDelete((XClass*)host);
}

/** @brief ⑧ NULL / 空串 / 无锚点文档安全，且不改滚动值。 */
XQ_TEST(XTextAnchor, nullAndEmptyAnchorSafety)
{
    XWidget* host = NULL;
    XScrollBar* vsb = NULL;
    XTextEdit* te;
    XTextDocument* doc;
    char html[4096];
    int lineH = 0;
    int before;
    te = xta_setup(&host, &vsb, &lineH);
    XQ_REQUIRE(te != NULL && host != NULL && vsb != NULL);
    xta_buildHtml(html, sizeof(html),
                  "<p><a name=\"sec2\"></a>ANCHOR-TARGET</p>", NULL);
    XTextEdit_setHtml(te, html);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XTextEdit_setRichPreview(te, true);
    XQ_REQUIRE(XScrollBar_maximum(vsb) > XTA_ANCHOR_AT * lineH);

    XScrollBar_setValue(vsb, XTA_ANCHOR_AT * lineH);
    before = XScrollBar_value(vsb);
    /* Qt 早退（qtextedit.cpp:2376-2377 name.isEmpty() return）：空串/NULL
       锚点不改滚动。 */
    XTextEdit_scrollToAnchor(te, "");
    XQ_EQ_I64(XScrollBar_value(vsb), before);
    XTextEdit_scrollToAnchor(te, NULL);
    XQ_EQ_I64(XScrollBar_value(vsb), before);
    /* NULL 控件：无操作、不崩溃。 */
    XTextEdit_scrollToAnchor(NULL, "sec2");
    XTextEdit_scrollToAnchor(NULL, NULL);
    /* 文档查询侧 NULL/空串安全。 */
    XQ_EQ_I64(XTextDocument_anchorCount(NULL), 0);
    XQ_EQ_I64(XTextDocument_anchorPosition(NULL, "sec2"), -1);
    XQ_EQ_I64(XTextDocument_anchorPosition(doc, NULL), -1);
    XQ_EQ_I64(XTextDocument_anchorPosition(doc, ""), -1);

    XClassDelete((XClass*)host);
}

/** @brief ⑨ 不可见 ⇒ 挂起不滚，show 首帧消费（SCROLLANCHOR 2026-12-10）。
 *  @details Qt 6.8 实文：qtextedit.cpp:2379-2382 不可见时只把名字存进
 *           anchorToScrollToWhenVisible 就返回（不碰滚动条）；showEvent
 *           :1892-1903 已可见才 scrollToAnchor 并清空。旧行为（不判可见性
 *           立即 setValue）被第一段断言杀死：隐藏期间调用后滚动值必须
 *           保持 0（旧实现会立即跳到目标行）；旧行为「无挂起」被第二段
 *           断言杀死：重新 show 后滚动值必须等于目标行顶（旧实现 show
 *           不做任何补滚，值仍是 0）。第三段锁「消费后不重放」——挂起槽
 *           是一次性（Qt 清槽后无再消费点）。 */
XQ_TEST(XTextAnchor, hiddenAnchorPendsUntilShown)
{
    XWidget* host = NULL;
    XScrollBar* vsb = NULL;
    XTextEdit* te;
    char html[4096];
    int lineH = 0;
    int expected;
    te = xta_setup(&host, &vsb, &lineH);
    XQ_REQUIRE(te != NULL && host != NULL && vsb != NULL);
    XQ_REQUIRE(lineH > 0);
    xta_buildHtml(html, sizeof(html),
                  "<p><a name=\"sec2\"></a>ANCHOR-TARGET</p>", NULL);
    XTextEdit_setHtml(te, html);
    XTextEdit_setRichPreview(te, true);
    expected = XTA_ANCHOR_AT * lineH;
    XQ_CHECK_MSG(XScrollBar_maximum(vsb) > expected,
                 "滚动范围应盖过目标行（max=%d expected=%d）",
                 XScrollBar_maximum(vsb), expected);

    /* 基线：可见路径不受本批影响（调用即滚到目标行）。 */
    XScrollBar_setValue(vsb, 0);
    XTextEdit_scrollToAnchor(te, "sec2");
    XQ_EQ_I64(XScrollBar_value(vsb), expected);

    /* 隐藏期间调用：不得碰滚动条（旧行为立即 setValue(expected) ⇒ 红）。 */
    XWidget_hide((XWidget*)te);
    XScrollBar_setValue(vsb, 0);
    XTextEdit_scrollToAnchor(te, "sec2");
    XQ_EQ_I64(XScrollBar_value(vsb), 0);

    /* 重新 show：首帧消费挂起锚点，滚到目标行（旧行为无补滚 ⇒ 值仍 0 ⇒ 红）。 */
    XWidget_show((XWidget*)te);
    XQ_EQ_I64(XScrollBar_value(vsb), expected);

    /* 消费后不重放：槽已清，再走一次 hide/show 不再滚动。 */
    XScrollBar_setValue(vsb, 0);
    XWidget_hide((XWidget*)te);
    XWidget_show((XWidget*)te);
    XQ_EQ_I64(XScrollBar_value(vsb), 0);

    XClassDelete((XClass*)host);
}

/** @brief ⑩ 挂起槽单槽覆盖写：后调盖前调（qtextedit_p.h:99 单 QString）。
 *  @details Qt 挂起槽是一个 QString，隐藏期间连续两次 scrollToAnchor，
 *           show 时只滚**最后一次**的目标。两锚点分处第 5 / 25 块，
 *           隐藏期间先 "first" 后 "second"，show 后断言值 = 25×行高——
 *           旧行为（立即滚动、无挂起）会停在最后一次立即滚动的 25×行高
 *           值上却**早在隐藏期间就已生效**，故前置断言（隐藏期间值为 0）
 *           与消费断言（show 后 = 25×行高）合起来同时杀死新旧两种行为
 *           的错位：旧行为在第一段就红（值非 0），只挂起不消费的实现
 *           在第二段红（值非 25×行高）。 */
XQ_TEST(XTextAnchor, hiddenAnchorLastCallWins)
{
    XWidget* host = NULL;
    XScrollBar* vsb = NULL;
    XTextEdit* te;
    char html[4096];
    int lineH = 0;
    te = xta_setup(&host, &vsb, &lineH);
    XQ_REQUIRE(te != NULL && host != NULL && vsb != NULL);
    XQ_REQUIRE(lineH > 0);
    xta_buildHtml(html, sizeof(html),
                  "<p><a name=\"first\"></a>FIRST</p>",
                  "<p><a name=\"second\"></a>SECOND</p>");
    XTextEdit_setHtml(te, html);
    XTextEdit_setRichPreview(te, true);
    XQ_CHECK_MSG(XScrollBar_maximum(vsb) > XTA_DUP_AT * lineH,
                 "滚动范围应盖过第 25 块（max=%d）", XScrollBar_maximum(vsb));

    XWidget_hide((XWidget*)te);
    XScrollBar_setValue(vsb, 0);
    XTextEdit_scrollToAnchor(te, "first");
    XTextEdit_scrollToAnchor(te, "second");
    /* 隐藏期间两次调用都不碰滚动条（旧行为已滚到 25×行高 ⇒ 红）。 */
    XQ_EQ_I64(XScrollBar_value(vsb), 0);

    /* show 只消费最后一次：滚到 second 的块顶。
       〔2026-12-10 门禁订正〕本 HTML 先在块 5 前插入 first，多顶出一个
       段落块 ⇒ second 实际落块 XTA_DUP_AT+1（实测 598=26×23）；旧断言按
       25 算少一块（首跑 598 vs 575 红）。若 last-wins 失效滚到 first，
       值会是 5×行高=115，仍被本断言杀死。 */
    XWidget_show((XWidget*)te);
    XQ_EQ_I64(XScrollBar_value(vsb), (XTA_DUP_AT + 1) * lineH);

    XClassDelete((XClass*)host);
}

#endif /* XGUI_ON && XWIDGET_ON && XABSTRACTSCROLLAREA_ON &&
          XPLAINTEXTEDIT_ON && XTEXTEDIT_ON && XTEXTDOCUMENT_ON */
