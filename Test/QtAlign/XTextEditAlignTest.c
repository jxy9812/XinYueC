/**
 * @file       XTextEditAlignTest.c
 * @brief      XTextEdit 与 Qt 6.8 QTextEdit 的对齐契约测试。
 * @details    覆盖：
 *             - 构造默认值（QTextEditPrivate 构造：lineWrapMode
 *               WidgetWidth、wordWrapMode WordBoundaryOrAnywhere、
 *               acceptRichText true、autoFormatting 0、cursorWidth 1、
 *               tabStopDistance 80、只读 false、overwriteMode false、
 *               placeholder 空）；
 *             - setPlainText/toPlainText 往返与 append；
 *             - setHtml 的"文档真源 + 编辑缓冲剥离标签"两端状态，以及
 *               **setHtml→toHtml 往返保留格式**（Qt：文档即真源）与编辑器
 *               改动后的纯文本回落口径；
 *             - **currentCharFormat getter**（本轮补齐；qtextedit.h:122
 *               `QTextCharFormat currentCharFormat() const`）与
 *               setCurrentCharFormat/mergeCurrentCharFormat 同源；
 *             - 只读/换行/自动格式化/覆盖模式/制表位的 setter-getter 往返；
 *             - **文档所有权**：setDocument 接管的外部文档不随控件析构
 *               （qwidgettextcontrol.cpp:877-892 只在 `doc->parent() ==
 *               this` 时 delete 旧文档 ⇒ 外部文档归调用方）；
 *             - **字体属性真实下发**（P0-22/23/70/71/E2）：族/字重/斜体/
 *               下划线落内嵌编辑器字体，setBold/isBold 归一 m_fontWeight；
 *             - **外观覆盖下发**（P0-24/25）：文字色/文本底色下发控制器；
 *             - **块级对齐**（P0-26 / text-align 2026-11-29）：编辑态逐行
 *               兑现（壳侧逐行数组 + XTextControl 逐行 provider，绘制/
 *               光标/命中/选区几何按 row->line 同源消费；四块选三块居中
 *               的像素锁、键入拆行继承、getter 光标块口径、平铺重建后
 *               预览对齐保留）；控制器层 `XTextControl_setAlignment` 的
 *               整篇几何另有独立断言（appearanceDrawAndAlignGeometry）；
 *             - **append 的 AutoText 探测**（P0-27/E3）：富文本追加到
 *               文档尾、探测统一走 XTextDocument_mightBeRichText；
 *             - **setHtml 超长输入不截断**（P0-E1）；
 *             - **insertHtml 片段解析插入**（B17，2026-11-20）：消「只插
 *               纯文本」平铺降级——带格片段逐片段落格式、选区替换、块
 *               结构（p/h1/ul/li）经块边界合并、纯文本片段走文档缺省
 *               格式基线、空片段无操作（Qt 6.8.0 offscreen 探针真值）；
 *             - **inputMethodQuery 双参重载**（P3-05）：转发内嵌编辑器、
 *               argument 透传；
 *             - **定宽换行 lineWrapColumnOrWidth 真消费**（B21）：四种换行
 *               模式（NoWrap/WidgetWidth/FixedPixelWidth/FixedColumnWidth，
 *               数值与 Qt 6.8 QTextEdit::LineWrapMode 对齐）+ 换行宽度/
 *               列数下发控制器 ⇒ 折行宽度=给定像素、每行字符数=给定列数
 *               （Qt 6.8 原文：qtextedit.h:54-59 / qtextedit.cpp:1536-1544
 *               / qtextdocumentlayout.cpp:3507-3508 → QTextLine::
 *               setNumColumns，qtextlayout.cpp:1652-1659 以**字形数**为界、
 *               **不做**平均字符宽的像素折算；本机 Qt 6.8.0 offscreen
 *               探针：FixedColumnWidth(10) 每行恰好 10 字、列宽 0 时每行
 *               1 字、词界口径（WordWrap）每行 8 字）；
 *             - **XTextControl 文档所有权**（P0-28）与 **外开链接路由**
 *               （P0-12）：openExternalLinks 为真时只外开、无论成败都不发
 *               linkActivated（对标 qwidgettextcontrol.cpp:2956-2962，与
 *               XLabelAlignTest 同口径；旧「失败兜底发信号」已订正）；
 *             - **文档承载属性**（2026-11-22，qt-align 矩阵 :3405-3408/3454）：
 *               setDocumentTitle/documentTitle 走文档元信息
 *               （qtextedit.h:111-114）、setHtml 的 `<title>` 经
 *               documentTitle 可见、撤销重做开关以文档为权威
 *               （qtextedit.h:116-119 / qtextdocument_p.cpp:1132-1147）、
 *               paste 先取剪贴板 MIME 再走 insertFromMimeData
 *               （qtextedit.cpp:1038-1042 / qwidgettextcontrol.cpp:949-954）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XTextEdit.h"
#include "XPlainTextEdit.h"
#if XTEXTDOCUMENT_ON
#include "XTextDocument.h"
#include "XTextDocumentLayout.h" /* tabStopDistance 落文档选项的转推锁。 */
#include "XTextCursor.h" /* B16：charFormatInline 读片段格式取证。 */
#endif
#include "XWidget.h"
#include "XAbstractScrollArea.h" /* cursorRectAt 委托版滚动平移锁读内嵌编辑器滚动条。 */
#include "XScrollBar.h"
#include "XClass.h"
#include "XString.h"
#include "XStringUtils.h"
#include "XMenu.h"    /* createStandardContextMenuAt 灰化断言。 */
#include "XAction.h"
#include "XVector.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XPainter.h"
#include "XImage.h"
#include "XVarList.h"
#include "XVariant.h"      /* loadResource 虚槽回归：资源变体载体。 */
#include "XCoreApplication.h" /* [B21] 键事件经应用 notify 投递（事件过滤器参与）。 */
#if XMIMEDATA_ON && XCLIPBOARD_ON && XGUIAPPLICATION_ON
#include "XClipboard.h"      /* paste 回归：注入 HTML MIME 的剪贴板面。 */
#include "XGuiApplication.h" /* XGuiApplication_clipboard() 单例。 */
#endif
#if XTEXTCLIPBOARD_ON
#include "XTextClipboard.h" /* 无 GUI 应用时的纯文本剪贴板兜底面。 */
#endif
#if XINPUTMETHOD_ON
#include "XInputMethod.h"
#include "XVariant.h"
#endif

#include <stdio.h>
#include <string.h>
#include <stdint.h>

#if XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON && XTEXTEDIT_ON

/** @brief 取 toPlainText 堆结果的借用视图（用完 XFree_System）。
 *  @note  XString_toUtf8 对空串返回 NULL（XString.c 的空串早退），
 *         这里统一按 "" 处理——断言语义看内容而不是底层指针约定。 */
static char* xte_plain(const XTextEdit* te)
{
    XString* s = XTextEdit_toPlainText(te);
    const char* u8;
    char* out;
    size_t n;
    if (!s) return NULL;
    u8 = XString_toUtf8(s);
    if (!u8) u8 = "";
    n = XStrlen(u8);
    out = (char*)XMalloc_System(n + 1);
    if (out) {
        if (n) XMemcpy(out, u8, n);
        out[n] = '\0';
    }
    XClassDelete((XClass*)s);
    return out;
}

/* ==================== B21 定宽换行（lineWrapColumnOrWidth 真消费） ==== */

/**
 * @brief      取控制器可视行数组（借用控制器内部缓存，调用方不得释放）。
 * @details    触发一次布局重建（XTextControl_size → ensureLayout），返回
 *             当前的 (line,start,len,width) 可视行表；行宽与布局断行
 *             同源度量（XPainter_textWidthRange）。
 */
static const XTextControlVisualRow* xte_visualRows(XTextControl* ctl,
                                                    int* count)
{
    if (count) *count = 0;
    if (!ctl) return NULL;
    XTextControl_size(ctl); /* 触发布局重建（ensureLayout）。 */
    if (count) *count = ctl->m_visualCount;
    return ctl->m_visualRows;
}

/**
 * @brief      单个 ASCII 码点的像素宽（与布局同源度量）。
 */
static int xte_charWidth(XTextControl* ctl, const char* text, int off)
{
    if (!ctl || !text) return 0;
    return XPainter_textWidthRange(&ctl->m_font, text, off, off + 1);
}

/**
 * @brief      定宽换行：lineWrapColumnOrWidth 真消费（Qt 6.8 探针口径）。
 * @details    覆盖任务书五项：
 *             ① FixedPixelWidth(80)：折行宽度 = 给定像素（首行宽 <= 80，
 *                且再加一字即超 80 ⇒ 折行位置就是定宽像素）；
 *             ② FixedColumnWidth(10)：每行恰好 10 字（Qt 探针真值
 *                10/10/10/10；Qt 以**字形数**为界，不做像素折算——
 *                qtextlayout.cpp:1652-1659 setNumColumns）；
 *             ③ 缺省 WidgetWidth 路径逐像素不变（与 FixedPixelWidth
 *                取同一宽度时折行点逐行一致）；
 *             ④ setLineWrapColumnOrWidth 读回值与 Qt 同（int 原样保存）；
 *             ⑤ 模式/列宽切换后重排生效（可视行数随值变化）。
 */
XQ_TEST(XTextEdit, fixedWrapColumnOrWidth)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextControl* ctl;
    const XTextControlVisualRow* rows;
    int nrows = 0;
    int baseRowsN = 0;
    /* 缺省路径基线快照（布局重建会重分配可视行数组 ⇒ 必须拷值，
       不可留指针）。 */
    int baseStart[64];
    int baseLen[64];
    int baseWidth[64];
    int textW;
    int i;
    char text[64];
    XQ_REQUIRE(te != NULL);
    ctl = te->m_editor->m_control;
    XQ_REQUIRE(ctl != NULL);
    /* 40 个 'W'（无空白 ⇒ 断点只由宽度/列数决定，与 Qt 探针同构）。 */
    for (i = 0; i < 40; ++i) text[i] = 'W';
    text[40] = '\0';

    /* 视口放宽（列宽模式下页面宽仍是视口宽，须保证列宽约束是唯一的
       绑定约束）；内嵌编辑器的几何由壳的视口驱动，故改尺寸改壳
       （resize 事件同步派发 ⇒ 编辑器几何与折行宽随即刷新）。 */
    XWidget_resize((XWidget*)te, 1200, 400);
    XTextEdit_setPlainText(te, text);
    textW = XTextControl_textWidth(ctl);
    XQ_CHECK_MSG(textW > 0, "缺省 WidgetWidth 的折行宽应取视口文本区宽");
    XQ_CHECK_MSG(xte_charWidth(ctl, text, 0) > 0, "字体度量应可用（字宽>0）");

    /* ③ 缺省路径基线（WidgetWidth）：快照可视行表。 */
    XQ_EQ_I64(XTextEdit_lineWrapMode(te), XPlainTextEditMode_WidgetWidth);
    XQ_EQ_I64(XTextEdit_lineWrapColumnOrWidth(te), 0);
    rows = xte_visualRows(ctl, &baseRowsN);
    XQ_REQUIRE(rows != NULL);
    XQ_REQUIRE(baseRowsN > 0 && baseRowsN <= 64);
    for (i = 0; i < baseRowsN; ++i) {
        baseStart[i] = rows[i].start;
        baseLen[i] = rows[i].len;
        baseWidth[i] = rows[i].width;
    }

    /* ① FixedPixelWidth(80)：折行宽 = 80px（首行不超 80，再加一字超）。 */
    XTextEdit_setLineWrapMode(te, XPlainTextEditMode_FixedPixelWidth);
    XTextEdit_setLineWrapColumnOrWidth(te, 80);
    XQ_EQ_I64(XTextEdit_lineWrapMode(te), XPlainTextEditMode_FixedPixelWidth);
    XQ_EQ_I64(XTextEdit_lineWrapColumnOrWidth(te), 80);
    rows = xte_visualRows(ctl, &nrows);
    XQ_REQUIRE(rows != NULL);
    XQ_CHECK_MSG(nrows >= 2, "定宽 80px 应把 40 字长行折成多行");
    XQ_CHECK_MSG(rows[0].width <= 80, "首行宽不得超过定宽像素 80");
    XQ_CHECK_MSG(rows[0].width + xte_charWidth(ctl, text, rows[0].len) > 80,
                  "首行应折到 80px 边界（再加一字即超）");
    /* 页面宽同步为定宽像素（对标 Qt relayoutDocument：width =
       lineWrapColumnOrWidth，qtextedit.cpp:1539-1541）。 */
    XQ_EQ_I64(XTextControl_textWidth(ctl), 80);

    /* ③ 缺省路径逐像素回归：定宽像素取与缺省同一宽度时，折行点逐行
       一致（同一折行宽 ⇒ 同一断行结果）。 */
    XTextEdit_setLineWrapColumnOrWidth(te, textW);
    rows = xte_visualRows(ctl, &nrows);
    XQ_REQUIRE(rows != NULL);
    XQ_EQ_I64(nrows, baseRowsN);
    for (i = 0; i < nrows && i < baseRowsN; ++i) {
        XQ_EQ_I64(rows[i].start, baseStart[i]);
        XQ_EQ_I64(rows[i].len, baseLen[i]);
        XQ_EQ_I64(rows[i].width, baseWidth[i]);
    }
    /* 缺省模式回归：切回 WidgetWidth 后行表与基线完全一致。 */
    XTextEdit_setLineWrapMode(te, XPlainTextEditMode_WidgetWidth);
    rows = xte_visualRows(ctl, &nrows);
    XQ_REQUIRE(rows != NULL);
    XQ_EQ_I64(nrows, baseRowsN);
    for (i = 0; i < nrows && i < baseRowsN; ++i) {
        XQ_EQ_I64(rows[i].len, baseLen[i]);
        XQ_EQ_I64(rows[i].width, baseWidth[i]);
    }

    /* ② FixedColumnWidth(10)：每行恰好 10 字（Qt 6.8 探针 10/10/10/10）。 */
    XTextEdit_setLineWrapMode(te, XPlainTextEditMode_FixedColumnWidth);
    XTextEdit_setLineWrapColumnOrWidth(te, 10);
    XQ_EQ_I64(XTextEdit_lineWrapMode(te), XPlainTextEditMode_FixedColumnWidth);
    XQ_EQ_I64(XTextEdit_lineWrapColumnOrWidth(te), 10);
    rows = xte_visualRows(ctl, &nrows);
    XQ_REQUIRE(rows != NULL);
    XQ_EQ_I64(nrows, 4); /* 40 字 / 每行 10 字 = 4 行。 */
    for (i = 0; i < nrows - 1; ++i)
        XQ_EQ_I64(rows[i].len, 10); /* 每行恰好 10 字（ASCII：字节=字符）。 */
    XQ_EQ_I64(rows[nrows - 1].len, 10);
    /* 页面宽仍为视口宽（列数不折算成像素，对标 Qt：FixedColumnWidth
       的 relayoutDocument 走 width = viewport->width() 分支）。 */
    XQ_EQ_I64(XTextControl_textWidth(ctl), textW);

    /* ⑤ 列宽变更后重排生效（10 → 5 ⇒ 行数翻倍）。 */
    XTextEdit_setLineWrapColumnOrWidth(te, 5);
    rows = xte_visualRows(ctl, &nrows);
    XQ_REQUIRE(rows != NULL);
    XQ_EQ_I64(nrows, 8);
    for (i = 0; i < nrows; ++i) XQ_EQ_I64(rows[i].len, 5);

    /* ⑤ 模式切换后重排生效（列宽模式 → 定宽像素模式 ⇒ 行宽按像素折到
       80px 边界；判据用「行宽填满 80px 边界」，不用行数（行数与字体
       度量相关，不作口径）。 */
    XTextEdit_setLineWrapMode(te, XPlainTextEditMode_FixedPixelWidth);
    XTextEdit_setLineWrapColumnOrWidth(te, 80);
    rows = xte_visualRows(ctl, &nrows);
    XQ_REQUIRE(rows != NULL);
    XQ_CHECK_MSG(rows[0].width <= 80, "切回定宽像素后首行宽 <= 80");
    XQ_CHECK_MSG(rows[0].width + xte_charWidth(ctl, text, rows[0].len) > 80,
                  "模式切换后按像素折行（首行填到 80px 边界）");

    /* ④ 读回值与 Qt 同（int 原样保存，含负值）：Qt 6.8 原文
       qtextedit.cpp:2551-2557 —— setLineWrapColumnOrWidth 只做
       `d->lineWrapColumnOrWidth = w;`（int 原样保存，负值亦然）后
       relayoutDocument；getter（:2546-2549）原样返回。 */
    XQ_EQ_I64(XTextEdit_lineWrapColumnOrWidth(te), 80);
    XQ_EQ_I64(XPlainTextEdit_lineWrapColumnOrWidth(te->m_editor), 80);
    XQ_EQ_I64(XTextControl_lineWrapColumnOrWidth(ctl), 80);
    XTextEdit_setLineWrapColumnOrWidth(te, -7);
    XQ_EQ_I64(XTextEdit_lineWrapColumnOrWidth(te), -7);
    XQ_EQ_I64(XPlainTextEdit_lineWrapColumnOrWidth(te->m_editor), -7);
    XQ_EQ_I64(XTextControl_lineWrapColumnOrWidth(ctl), -7);

    /* NoWrap 回归：整行不拆（可视行数 = 逻辑行数 = 1）。 */
    XTextEdit_setLineWrapColumnOrWidth(te, 0);
    XTextEdit_setLineWrapMode(te, XPlainTextEditMode_NoWrap);
    rows = xte_visualRows(ctl, &nrows);
    XQ_REQUIRE(rows != NULL);
    XQ_EQ_I64(nrows, 1);

    XClassDelete((XClass*)te);
}

/**
 * @brief      定宽换行的**已知偏差**钉桩（对标 Qt 6.8 的提交点口径）。
 * @details    Qt 的列上限判定发生在**提交点**（词界提交 / 逐字提交），且
 *             判定用的字形数**不含**末词的行尾空格（qtextlayout.cpp:1772：
 *             提交点处 glyphCount > maxGlyphs 才拒收本次提交 ⇒ 该行可含
 *             「上限字形数 + 行尾空格」）；本框架按**可视行已收字符数**
 *             （含行尾空格）判定 ⇒ 边界差**一个词尾空格的归属**。
 *             本用例把当前偏差**钉住**（后续若按 Qt 提交点口径收紧，本
 *             用例会立刻变红 ⇒ 变更可见），**不是**认可该偏差。
 *             Qt 侧真值：本机 Qt 6.8.0 offscreen 探针（同文本同视口：
 *             10 个 "aaa" 共 39 字符、1200px 视口、按光标 y 切行计字）：
 *             词界 cap7 → [8,8,8,8,7]；cap11 → [12,12,12,3]；
 *             cap15 → [16,16,7]；逐字 cap9 → [9,9,10,9,2]；
 *             逐字 cap5 → [5,5,6,5,5,6,5,2]。
 */
XQ_TEST(XTextEdit, fixedWrapColumnBoundaryVsQt)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XPlainTextEdit* pte;
    XTextControl* ctl;
    const XTextControlVisualRow* rows;
    int nrows = 0;
    int i;
    static const char* kTxt = "aaa aaa aaa aaa aaa aaa aaa aaa aaa aaa";
    static const int kExpectWordWrap7[9] = {4, 4, 4, 4, 4, 4, 4, 4, 7};
    static const int kExpectWordWrap11[5] = {8, 8, 8, 8, 7};
    static const int kExpectWordWrap15[3] = {12, 12, 15};
    static const int kExpectAny9[5] = {9, 9, 9, 9, 3};
    static const int kExpectAny5[8] = {5, 5, 5, 5, 5, 5, 5, 4};
    XQ_REQUIRE(te != NULL);
    ctl = te->m_editor->m_control;

    /* 词界口径：XPlainTextEdit 缺省断行规则 = WordWrap（Qt
       QPlainTextEdit 默认 QTextOption::WordWrap）。 */
    pte = XPlainTextEdit_create(NULL, 0);
    XQ_REQUIRE(pte != NULL);
    XWidget_resize((XWidget*)pte, 1200, 400);
    XPlainTextEdit_setLineWrapMode(pte, XPlainTextEditMode_FixedColumnWidth);
    XPlainTextEdit_setLineWrapColumnOrWidth(pte, 7);
    XPlainTextEdit_setPlainText(pte, kTxt);
    rows = xte_visualRows(pte->m_control, &nrows);
    XQ_REQUIRE(rows != NULL);
    XQ_EQ_I64(nrows, 9); /* Qt 词界 cap7 = 8 字/行（见头注）。 */
    for (i = 0; i < nrows && i < 9; ++i)
        XQ_EQ_I64(rows[i].len, kExpectWordWrap7[i]);
    XPlainTextEdit_setLineWrapColumnOrWidth(pte, 11);
    XPlainTextEdit_setPlainText(pte, kTxt);
    rows = xte_visualRows(pte->m_control, &nrows);
    XQ_REQUIRE(rows != NULL);
    XQ_EQ_I64(nrows, 5); /* Qt 词界 cap11 = 12/12/12/3。 */
    for (i = 0; i < nrows && i < 5; ++i)
        XQ_EQ_I64(rows[i].len, kExpectWordWrap11[i]);
    XPlainTextEdit_setLineWrapColumnOrWidth(pte, 15);
    XPlainTextEdit_setPlainText(pte, kTxt);
    rows = xte_visualRows(pte->m_control, &nrows);
    XQ_REQUIRE(rows != NULL);
    XQ_EQ_I64(nrows, 3); /* Qt 词界 cap15 = 16/16/7。 */
    for (i = 0; i < nrows && i < 3; ++i)
        XQ_EQ_I64(rows[i].len, kExpectWordWrap15[i]);
    XClassDelete((XClass*)pte);

    /* 逐字口径：XTextEdit 缺省断行规则 = WordBoundaryOrAnywhere（Qt
       QTextEdit 默认）。 */
    XWidget_resize((XWidget*)te, 1200, 400);
    XTextEdit_setLineWrapMode(te, XPlainTextEditMode_FixedColumnWidth);
    XTextEdit_setLineWrapColumnOrWidth(te, 9);
    XTextEdit_setPlainText(te, kTxt);
    rows = xte_visualRows(ctl, &nrows);
    XQ_REQUIRE(rows != NULL);
    XQ_EQ_I64(nrows, 5); /* Qt 逐字 cap9 = 9/9/10/9/2（第 3 行溢出 1）。 */
    for (i = 0; i < nrows && i < 5; ++i)
        XQ_EQ_I64(rows[i].len, kExpectAny9[i]);
    XTextEdit_setLineWrapColumnOrWidth(te, 5);
    XTextEdit_setPlainText(te, kTxt);
    rows = xte_visualRows(ctl, &nrows);
    XQ_REQUIRE(rows != NULL);
    XQ_EQ_I64(nrows, 8); /* Qt 逐字 cap5 = 5/5/6/5/5/6/5/2（第 3/6 行溢出 1）。 */
    for (i = 0; i < nrows && i < 8; ++i)
        XQ_EQ_I64(rows[i].len, kExpectAny5[i]);

    XClassDelete((XClass*)te);
}

XQ_TEST(XTextEdit, defaultsAndPlainText)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    char* plain;
    XQ_REQUIRE(te != NULL);

    /* Qt 默认：readOnly false、acceptRichText true、autoFormatting 0、
       cursorWidth 1、tabStopDistance 80、centerOnScroll false（P2-24/25
       后由内嵌编辑器承载）、backgroundVisible true、overwriteMode false、
       lineWrap WidgetWidth。 */
    XQ_CHECK(!XTextEdit_isReadOnly(te));
    XQ_CHECK(XTextEdit_acceptRichText(te));
    XQ_EQ_I64(XTextEdit_autoFormatting(te), 0);
    XQ_EQ_I64(XTextEdit_cursorWidth(te), 1);
    XQ_CHECK(XTextEdit_tabStopDistance(te) == 80.0);
    XQ_CHECK(!XPlainTextEdit_centerOnScroll(te->m_editor));
    XQ_CHECK(XTextEdit_backgroundVisible(te));
    XQ_CHECK(!XTextEdit_overwriteMode(te));
    XQ_EQ_I64(XTextEdit_lineWrapMode(te), XPlainTextEditMode_WidgetWidth);
    XQ_EQ_I64(XTextEdit_lineWrapColumnOrWidth(te), 0);
    XQ_EQ_I64(XTextEdit_currentCharFormat(te), XTextEditCharFormat_None);

    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "");
    XFree_System(plain);

    XTextEdit_setPlainText(te, "a\nb");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "a\nb");
    XFree_System(plain);

    /* appendPlainText：文末新起一段（Qt QPlainTextEdit::appendPlainText）。 */
    XTextEdit_append(te, "c");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "a\nb\nc");
    XFree_System(plain);

    /* 属性往返（Qt 属性 WRITE/READ 成对）。 */
    XTextEdit_setReadOnly(te, true);
    XQ_CHECK(XTextEdit_isReadOnly(te));
    XTextEdit_setOverwriteMode(te, true);
    XQ_CHECK(XTextEdit_overwriteMode(te));
    XTextEdit_setAutoFormatting(te, 0x00000001);
    XQ_EQ_I64(XTextEdit_autoFormatting(te), 0x00000001);
    XTextEdit_setCursorWidth(te, 3);
    XQ_EQ_I64(XTextEdit_cursorWidth(te), 3);
    XTextEdit_setTabStopDistance(te, 40.0);
    XQ_CHECK(XTextEdit_tabStopDistance(te) == 40.0);
    XTextEdit_setLineWrapColumnOrWidth(te, 120);
    XQ_EQ_I64(XTextEdit_lineWrapColumnOrWidth(te), 120);
    XTextEdit_setLineWrapMode(te, XPlainTextEditMode_NoWrap);
    XQ_EQ_I64(XTextEdit_lineWrapMode(te), XPlainTextEditMode_NoWrap);

    XClassDelete((XClass*)te);
}

/* ==================== tabStopDistance → 本文档缺省选项落地（2026-11-21） === */

#if XTEXTDOCUMENT_ON
/**
 * @brief      XTextEdit::setTabStopDistance 必须写**本控件文档**的缺省选项。
 * @details    Qt QTextEdit::setTabStopDistance（qtextedit.cpp:2073-2081）
 *             写 document()->defaultTextOption（本机探针：setTabStopDistance(40)
 *             后 document()->defaultTextOption().tabStopDistance()==40，
 *             setPlainText 不复位）；制表位展开由 QTextLayout 读该选项兑现。
 *             旧实现只写壳字段 + 转发内嵌编辑器（旧编辑器也只存不落地）
 *             ⇒ 端到端无消费端、改了没反应（state-only 死属性）。
 *             回归锁：壳字段往返 + 本文档选项 + 布局器选项 + 内嵌编辑器
 *             文档选项三处同步跟随；负值忽略；setDocument 换文档后以新
 *             文档为准（与 Qt 同：选项随文档走）。
 */
XQ_TEST(XTextEdit, tabStopDistanceReachesOwnDocumentOption)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTextDocumentLayout* layout;
    XTextOption option;
    XQ_REQUIRE(te != NULL);

    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    layout = XTextDocument_documentLayout(doc);
    XQ_REQUIRE(layout != NULL);

    /* 初值 tab=80。 */
    option = XTextDocument_defaultTextOption(doc);
    XQ_CHECK(option.m_tabStopDistance == 80.0);

    /* 改壳属性 ⇒ 本文档选项 + 本文档布局器 + 内嵌编辑器文档三处同步。 */
    XTextEdit_setTabStopDistance(te, 36.0);
    XQ_CHECK(XTextEdit_tabStopDistance(te) == 36.0);
    option = XTextDocument_defaultTextOption(doc);
    XQ_CHECK_MSG(option.m_tabStopDistance == 36.0,
                 "本文档缺省选项的 tab 应随壳 setter 更新（实得 %f）",
                 (double)option.m_tabStopDistance);
    XTextDocumentLayout_textOption(layout, &option);
    XQ_CHECK_MSG(option.m_tabStopDistance == 36.0,
                 "本文档布局器选项的 tab 应随转推更新（实得 %f）",
                 (double)option.m_tabStopDistance);
    option = XTextDocument_defaultTextOption(XPlainTextEdit_document(te->m_editor));
    XQ_CHECK_MSG(option.m_tabStopDistance == 36.0,
                 "内嵌编辑器文档的 tab 应随转发更新（实得 %f）",
                 (double)option.m_tabStopDistance);

    /* 负值忽略：三处都不变。 */
    XTextEdit_setTabStopDistance(te, -1.0);
    XQ_CHECK(XTextEdit_tabStopDistance(te) == 36.0);
    option = XTextDocument_defaultTextOption(doc);
    XQ_CHECK(option.m_tabStopDistance == 36.0);

    XClassDelete((XClass*)te);
}
#endif /* XTEXTDOCUMENT_ON */

XQ_TEST(XTextEdit, charFormatAndHtml)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    char* plain;
    char* html;
    XQ_REQUIRE(te != NULL);

    /* currentCharFormat 与 setCurrentCharFormat 同源（本轮补齐的 getter）。 */
    XTextEdit_setCurrentCharFormat(te,
                                   XTextEditCharFormat_Bold |
                                       XTextEditCharFormat_Italic);
    XQ_EQ_I64(XTextEdit_currentCharFormat(te),
              XTextEditCharFormat_Bold | XTextEditCharFormat_Italic);
    XQ_CHECK(XTextEdit_isBold(te));
    XQ_CHECK(XTextEdit_isItalic(te));
    XQ_CHECK(!XTextEdit_isUnderline(te));

    /* mergeCurrentCharFormat 只置位不清除（Qt merge 语义）。 */
    XTextEdit_mergeCurrentCharFormat(te, XTextEditCharFormat_Underline);
    XQ_EQ_I64(XTextEdit_currentCharFormat(te),
              XTextEditCharFormat_Bold | XTextEditCharFormat_Italic |
                  XTextEditCharFormat_Underline);

    /* setCurrentCharFormat 整体替换。 */
    XTextEdit_setCurrentCharFormat(te, XTextEditCharFormat_None);
    XQ_EQ_I64(XTextEdit_currentCharFormat(te), XTextEditCharFormat_None);

    /* setHtml：文档收富文本、编辑缓冲剥离标签（所见即所存）。 */
    XTextEdit_setHtml(te, "<b>Hi</b>");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "Hi");
    XFree_System(plain);
#if XTEXTDOCUMENT_ON
    XQ_CHECK(XTextDocument_blockCount(XTextEdit_document(te)) >= 1);
#endif
    html = XTextEdit_toHtml(te);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "Hi") != NULL, "toHtml 含正文文本：%s", html);
    /* Qt 语义（qtextedit.cpp QTextEdit::toHtml -> document()->toHtml()）：
       文档即真源 ⇒ setHtml→toHtml 往返保留格式（旧实现以编辑器纯文本
       重建文档，丢 <b>）。 */
    XQ_CHECK_MSG(strstr(html, "<b>") != NULL,
                 "setHtml→toHtml 往返保留粗体标记：%s", html);
    XFree_System(html);

    /* 编辑器被改动后文档不再是真源：toHtml 回落纯文本导出（平铺模型
       无法把键入内容并入格式文档，见 gaps）。 */
    XTextEdit_setPlainText(te, "plain");
    html = XTextEdit_toHtml(te);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "plain") != NULL && strstr(html, "<b>") == NULL,
                 "编辑器改动后 toHtml 以编辑器纯文本为准：%s", html);
    XFree_System(html);

    XTextEdit_setMarkdown(te, "# Title");
    XQ_EQ_STR(XTextEdit_markdown(te), "# Title");
    /* W3-a 真解析落文档：toPlainText 读解析后纯文本。取证两层：Qt 源码
       QTextEdit::toPlainText 委托 document()->toPlainText（qtextedit.cpp），
       加本机 Qt 6.8.0 offscreen 探针 /tmp/qtprobe_w3a2.cpp 实测
       QTextEdit::setMarkdown("# Title\n\n**b** para") ⇒ toPlainText
       "Title\nb para"、document()->toPlainText 同值。旧断言「原文即纯文本」
       是平铺降级时代的锁，按 Qt 真语义与 qt-align 权威锁对齐。 */
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "Title");
    XFree_System(plain);

    XClassDelete((XClass*)te);
}

XQ_TEST(XTextEdit, documentOwnership)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(te != NULL);

#if XTEXTDOCUMENT_ON
    {
        XTextDocument* doc = XTextDocument_create();
        XQ_REQUIRE(doc != NULL);
        /* setDocument 接管显示但不获得所有权（Qt：外部文档归调用方）。 */
        XTextEdit_setDocument(te, doc);
        XQ_CHECK(XTextEdit_document(te) == doc);
        XTextDocument_setPlainText(doc, "external");
        /* 控件析构后外部文档仍可用（未被控件释放）。 */
        XClassDelete((XClass*)te);
        XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
        XQ_CHECK(!XTextDocument_isEmpty(doc));
        XClassDelete((XClass*)doc);
    }
    {
        /* setDocument(NULL) 建内部默认文档（Qt setDocument(nullptr) 同）。 */
        XTextEdit* te2 = XTextEdit_create(NULL, 0);
        XQ_REQUIRE(te2 != NULL);
        XTextEdit_setDocument(te2, NULL);
        XQ_CHECK(XTextEdit_document(te2) != NULL);
        XClassDelete((XClass*)te2);
    }
#else
    XClassDelete((XClass*)te);
#endif
}

/**
 * @brief      ① setDocumentTitle 写的是**文档元信息**（不是壳字段）。
 * @details    Qt 6.8.3 qtextedit.h:111-112 inline：
 *             `document()->setMetaInformation(QTextDocument::DocumentTitle,
 *              title)`；qtextedit.h:113-114 的 documentTitle() 同源读回。
 *             改前本层只写 m_documentTitle ⇒
 *             `document()->metaInformation(DocumentTitle)` 不可见
 *             （XTextBrowser 需反向同步 workaround）。本用例锁：
 *             setter 后文档元信息与 getter 三处同值；NULL 归一空串。
 */
XQ_TEST(XTextEdit, documentTitleIsDocumentMetaInformation)
{
#if XTEXTDOCUMENT_ON
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    /* 内部默认文档：初始标题为空串（Qt 新文档 documentTitle 默认 ""）。 */
    XQ_CHECK(XTextEdit_documentTitle(te) != NULL);
    XQ_EQ_STR(XTextEdit_documentTitle(te), "");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle), "");

    /* setter → 文档元信息可见；getter（读文档）与之一致。 */
    XTextEdit_setDocumentTitle(te, "DocTitleA");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle), "DocTitleA");
    XQ_EQ_STR(XTextEdit_documentTitle(te), "DocTitleA");

    /* 覆盖写：旧标题不残留。 */
    XTextEdit_setDocumentTitle(te, "DocTitleB");
    XQ_EQ_STR(XTextEdit_documentTitle(te), "DocTitleB");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle), "DocTitleB");

    /* NULL 等同空串（Qt QString() 语义）；getter 永不 NULL。 */
    XTextEdit_setDocumentTitle(te, NULL);
    XQ_CHECK(XTextEdit_documentTitle(te) != NULL);
    XQ_EQ_STR(XTextEdit_documentTitle(te), "");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle), "");

    /* setDocument 换文档后 getter 读新文档（标题不残留旧文档的值）。 */
    {
        XTextDocument* other = XTextDocument_create();
        XQ_REQUIRE(other != NULL);
        XTextEdit_setDocument(te, other);
        XQ_EQ_STR(XTextEdit_documentTitle(te), "");
        XTextEdit_setDocumentTitle(te, "Other");
        XQ_EQ_STR(XTextDocument_metaInformation(
                      other, (int)XTDMetaInformation_DocumentTitle), "Other");
        XQ_EQ_STR(XTextEdit_documentTitle(te), "Other");
        XClassDelete((XClass*)te); /* 外部文档不随控件释放。 */
        XClassDelete((XClass*)other);
        return;
    }
#else
    /* 无文档承载：壳字段兜底契约不变。 */
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(te != NULL);
    XTextEdit_setDocumentTitle(te, "Fallback");
    XQ_EQ_STR(XTextEdit_documentTitle(te), "Fallback");
    XClassDelete((XClass*)te);
#endif
}

/**
 * @brief      ② setHtml 的 `<title>` 经 documentTitle() 可见。
 * @details    XTextDocument_setHtml 解析 `<title>` 写
 *             DocumentTitle 元信息（XTextDocument.c:2330-2414，对标
 *             QTextDocumentFragment 的 importer 分支）；getter 读文档后
 *             该结果对控件 API 直接可见（Qt 同源）。无 `<title>` 的
 *             文档标题为空串（清掉上一篇残留）。
 */
XQ_TEST(XTextEdit, documentTitleReadsSetHtmlTitle)
{
#if XTEXTDOCUMENT_ON
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(te != NULL);

    XTextEdit_setHtml(te,
                      "<html><head><title>HtmlPageTitle</title></head>"
                      "<body><p>x</p></body></html>");
    XQ_EQ_STR(XTextEdit_documentTitle(te), "HtmlPageTitle");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  XTextEdit_document(te),
                  (int)XTDMetaInformation_DocumentTitle), "HtmlPageTitle");

    /* 无 `<title>` ⇒ 空串（清残留，Qt 探针同口径）。 */
    XTextEdit_setHtml(te, "<p>no title</p>");
    XQ_EQ_STR(XTextEdit_documentTitle(te), "");

    XClassDelete((XClass*)te);
#else
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(te != NULL);
    XTextEdit_setHtml(te, "<title>T</title><p>x</p>");
    XQ_EQ_STR(XTextEdit_documentTitle(te), ""); /* 无文档承载：不解析。 */
    XClassDelete((XClass*)te);
#endif
}

/**
 * @brief      ③ 撤销重做开关的权威状态在文档，getter 读文档。
 * @details    Qt 6.8.3 qtextedit.h:116-119：
 *             `isUndoRedoEnabled() { return document()->isUndoRedoEnabled(); }`
 *             `setUndoRedoEnabled(e) { document()->setUndoRedoEnabled(e); }`
 *             文档侧闸：QTextDocumentPrivate::enableUndoRedo
 *             （qtextdocument_p.cpp:1132-1147）`if (enable &&
 *             maximumBlockCount > 0) return;` ⇒ 块上限期间 set(true)
 *             被拒（XTextDocument.c:3007-3015 同口径）。
 */
XQ_TEST(XTextEdit, undoRedoEnabledDelegatesToDocument)
{
#if XTEXTDOCUMENT_ON
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    /* 默认两端皆 true（文档默认 undoRedoEnabled=true）。 */
    XQ_CHECK(XTextDocument_isUndoRedoEnabled(doc));
    XQ_CHECK(XTextEdit_isUndoRedoEnabled(te));

    /* 关闭：文档状态与 getter 同步为 false。 */
    XTextEdit_setUndoRedoEnabled(te, false);
    XQ_CHECK(!XTextDocument_isUndoRedoEnabled(doc));
    XQ_CHECK(!XTextEdit_isUndoRedoEnabled(te));

    /* 重新开启（无块上限）：文档侧恢复 true。 */
    XTextEdit_setUndoRedoEnabled(te, true);
    XQ_CHECK(XTextDocument_isUndoRedoEnabled(doc));
    XQ_CHECK(XTextEdit_isUndoRedoEnabled(te));

    /* 块数上限 >0 ⇒ setMaximumBlockCount 强制关撤销，且 set(true) 被拒。 */
    XTextDocument_setMaximumBlockCount(doc, 2);
    XQ_CHECK(!XTextDocument_isUndoRedoEnabled(doc));
    XTextEdit_setUndoRedoEnabled(te, true);
    XQ_CHECK_MSG(!XTextDocument_isUndoRedoEnabled(doc),
                 "maximumBlockCount>0 期间 setUndoRedoEnabled(true) 被拒");
    XQ_CHECK_MSG(!XTextEdit_isUndoRedoEnabled(te),
                 "getter 读文档：块上限期间仍为 false");

    XClassDelete((XClass*)te);
#else
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(te != NULL);
    XTextEdit_setUndoRedoEnabled(te, false);
    XQ_CHECK(!XTextEdit_isUndoRedoEnabled(te));
    XTextEdit_setUndoRedoEnabled(te, true);
    XQ_CHECK(XTextEdit_isUndoRedoEnabled(te));
    XClassDelete((XClass*)te);
#endif
}

/**
 * @brief      ④ paste() 先取剪贴板 MIME 再走 insertFromMimeData。
 * @details    Qt 6.8.3 QTextEdit::paste（qtextedit.cpp:1038-1042）→
 *             QWidgetTextControl::paste（qwidgettextcontrol.cpp:949-954）：
 *             `const QMimeData *md =
 *                QGuiApplication::clipboard()->mimeData(mode);
 *              if (md) insertFromMimeData(md);`
 *             ⇒ 剪贴板带 HTML 视图时按富文本插入。改前直接委托
 *             XPlainTextEdit_paste（纯文本通道）⇒ HTML 格式丢失。
 * @note       qt-align 宿主只建 XCoreApplication（xq_align_run.c），
 *             XGuiApplication_instance() 为 NULL ⇒ 进程内剪贴板单例
 *             不可用（XGuiApplication_clipboard() 返回 NULL）。该宿主下
 *             本用例锁「无 MIME ⇒ 回落旧纯文本通道」的安全性；
 *             MIME 注入分支仅在 GUI 应用宿主（XGuiApplication 已创建）
 *             执行，并保存/恢复原剪贴板文本。
 */
XQ_TEST(XTextEdit, pasteUsesClipboardMimeData)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    char* plain;
    XQ_REQUIRE(te != NULL);

#if XMIMEDATA_ON && XCLIPBOARD_ON && XGUIAPPLICATION_ON
    {
        XClipboard* clip = XGuiApplication_clipboard();
        if (clip) {
            XString* saved = XClipboard_text(clip, XClipboardMode_Clipboard);
            XMimeData* mime = XMimeData_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
            XString* html = XString_create_utf8("<b>PasteBold</b> tail");
            XString* text = XString_create_utf8("PasteBold tail");
            XQ_REQUIRE(mime != NULL && html != NULL && text != NULL);
            /* 同时带 text/plain 与 text/html（Qt 剪贴板同形）。 */
            XMimeData_setText(mime, text);
            XMimeData_setHtml(mime, html);
            XClassDelete((XClass*)text);
            XClassDelete((XClass*)html);
            XClipboard_setMimeData(clip, mime, XClipboardMode_Clipboard);

            XTextEdit_setPlainText(te, "");
            XTextEdit_setTextCursor(te, 0, 0);
            XTextEdit_paste(te);

            plain = xte_plain(te);
            XQ_REQUIRE(plain != NULL);
            XQ_EQ_STR(plain, "PasteBold tail");
            XFree_System(plain);

            /* HTML 分支生效：文档/导出保留粗体（纯文本通道会丢 <b>）。 */
            {
                char* out = XTextEdit_toHtml(te);
                XQ_REQUIRE(out != NULL);
                XQ_CHECK_MSG(strstr(out, "<b>") != NULL,
                             "paste 经 MIME HTML 分支保留粗体：%s", out);
                XFree_System(out);
            }

            /* 恢复原剪贴板文本（测试不污染宿主；富视图无法克隆，
               按 Qt 可观察文本面恢复）。 */
            XClipboard_setText(clip, saved, XClipboardMode_Clipboard);
            if (saved) XClassDelete((XClass*)saved);
        } else
#endif
        {
            /* 有 MIME/剪贴板子系统但无 GUI 应用（本宿主只建
               XCoreApplication）⇒ XGuiApplication_clipboard() 为 NULL ⇒
               Qt 的 `md == NULL` 分支：**paste 不动作**（不回落 legacy
               XTextClipboard 文本链，qwidgettextcontrol.cpp:949-954）。
               canPaste 的纯文本回退仍在（无 MIME 可判时的降级口径）。 */
#if XTEXTCLIPBOARD_ON
            XTextClipboard_setText("FallbackPaste");
            XTextEdit_setPlainText(te, "");
            XTextEdit_setTextCursor(te, 0, 0);
            XQ_CHECK_MSG(XTextEdit_canPaste(te),
                         "无 MIME 时 canPaste 回落控制器纯文本链（非空）");
            XTextEdit_paste(te);
            plain = xte_plain(te);
            XQ_REQUIRE(plain != NULL);
            XQ_EQ_STR(plain, ""); /* Qt md==NULL ⇒ no-op。 */
            XFree_System(plain);
            XTextClipboard_setText(""); /* 收回共享缓冲，避免污染后续用例。 */
            XQ_CHECK_MSG(!XTextEdit_canPaste(te),
                         "控制器纯文本链为空 ⇒ canPaste false");
#else
            /* 剪贴板子系统全裁剪：paste 不崩即通过（无数据源）。 */
            XTextEdit_setPlainText(te, "");
            XTextEdit_paste(te);
            plain = xte_plain(te);
            XQ_REQUIRE(plain != NULL);
            XQ_EQ_STR(plain, "");
            XFree_System(plain);
#endif
        }
#if XMIMEDATA_ON && XCLIPBOARD_ON && XGUIAPPLICATION_ON
    }
#endif
    XClassDelete((XClass*)te);
}

XQ_TEST(XTextEdit, canPasteUsesMimeAcceptance)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(te != NULL);
#if XMIMEDATA_ON
    {
        /* canPaste 的 Qt 判据（qwidgettextcontrol.cpp:2610-2619）是
         * `interactionFlags & TextEditable && md && canInsertFromMimeData(md)`
         * ——**仅 HTML 视图的剪贴板也算可粘贴**。本宿主无 XGuiApplication
         * ⇒ 进程剪贴板不可注入，这里直接锁谓词
         * XTextEdit_canInsertFromMimeData（canPaste 在 MIME 分支调用的同一
         * 事实源）；MIME 注入式的 canPaste=true 路径由 paste 用例的
         * clipboard 分支覆盖。 */
        XMimeData* htmlOnly = XMimeData_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        XMimeData* plain = XMimeData_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        XMimeData* empty = XMimeData_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        XString* html = XString_create_utf8("<b>x</b>");
        XString* text = XString_create_utf8("x");
        XQ_REQUIRE(htmlOnly != NULL && plain != NULL && empty != NULL);
        XQ_REQUIRE(html != NULL && text != NULL);
        XMimeData_setHtml(htmlOnly, html);
        XMimeData_setText(plain, text);
        XQ_CHECK_MSG(XTextEdit_canInsertFromMimeData(te, htmlOnly),
                     "acceptRichText 时仅 HTML 视图可粘（Qt true；改前 "
                     "canPaste 只问纯文本 ⇒ false）");
        XQ_CHECK(XTextEdit_canInsertFromMimeData(te, plain));
        XQ_CHECK_MSG(!XTextEdit_canInsertFromMimeData(te, empty),
                     "空 MIME 不可粘（Qt canInsertFromMimeData false）");
        /* acceptRichText=false：HTML-only 不可粘（Qt 同款），纯文本可粘。 */
        XTextEdit_setAcceptRichText(te, false);
        XQ_CHECK(!XTextEdit_canInsertFromMimeData(te, htmlOnly));
        XQ_CHECK(XTextEdit_canInsertFromMimeData(te, plain));
        XTextEdit_setAcceptRichText(te, true);
        /* GUI 应用宿主（xq_align_menu 在 XGuiApplication 下执行）可直接注入
         * 进程剪贴板：锁 canPaste 的 MIME 分支真值——**仅 HTML 视图的剪贴板
         * canPaste=true**（Qt qwidgettextcontrol.cpp:2610-2619；改前只问纯文本
         * ⇒ false）。无 GUI 应用宿主（--test qt-align 控制台宿主）跳过，谓词
         * 已在上方 canInsertFromMimeData 断言覆盖。 */
#if XMIMEDATA_ON && XCLIPBOARD_ON && XGUIAPPLICATION_ON
        {
            XClipboard* clip = XGuiApplication_clipboard();
            if (clip) {
                XString* saved =
                    XClipboard_text(clip, XClipboardMode_Clipboard);
                XMimeData* injected =
                    XMimeData_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
                XString* onlyHtml = XString_create_utf8("<b>only</b>");
                XQ_REQUIRE(injected != NULL && onlyHtml != NULL);
                XMimeData_setHtml(injected, onlyHtml);
                XClipboard_setMimeData(clip, injected,
                                       XClipboardMode_Clipboard);
                XQ_CHECK_MSG(XTextEdit_canPaste(te),
                             "仅 HTML 视图的剪贴板 canPaste=true（Qt 同款）");
                XTextEdit_setReadOnly(te, true);
                XQ_CHECK_MSG(!XTextEdit_canPaste(te),
                             "只读 ⇒ 即便 MIME 可粘 canPaste 仍 false");
                XTextEdit_setReadOnly(te, false);
                /* 恢复原剪贴板文本（不污染宿主；富视图无法克隆）。 */
                XClipboard_setText(clip, saved, XClipboardMode_Clipboard);
                if (saved) XClassDelete((XClass*)saved);
                XClassDelete((XClass*)onlyHtml);
            }
        }
#endif
        /* 只读 ⇒ canPaste 恒 false（TextEditable 位被剥）。先清共享剪贴板，
         * 避免其它用例留下的文本干扰 canPaste 回退分支。 */
#if XTEXTCLIPBOARD_ON
        XTextClipboard_setText("");
#endif
        XTextEdit_setReadOnly(te, true);
        XQ_CHECK_MSG(!XTextEdit_canPaste(te), "只读 ⇒ canPaste false");
        XTextEdit_setReadOnly(te, false);
        XClassDelete((XClass*)htmlOnly);
        XClassDelete((XClass*)plain);
        XClassDelete((XClass*)empty);
        XClassDelete((XClass*)html);
        XClassDelete((XClass*)text);
    }
#else
    /* MIME 子系统裁剪：canPaste 回落纯文本链（空 ⇒ false）。 */
    XQ_CHECK(!XTextEdit_canPaste(te));
#endif
    XClassDelete((XClass*)te);
}

/**
 * @brief 正则版 find（对标 QTextEdit::find(const QRegularExpression&)）：
 *        数字串正向连续命中、反向「起点 < 选区头」取最后一个、flags 覆盖
 *        pattern 大小写、FindWholeWords 两侧边界、非法 pattern 不命中。
 * @details Qt 6.8.3 原文：qtextdocument.cpp:1517-1560（正则 find）+
 *          1467-1505（findInBlock：indexOf/lastIndexOf + WholeWords 边界）+
 *          1521-1525（flags 覆盖 pattern 的 CaseInsensitiveOption）。
 */
XQ_TEST(XTextEdit, findRegexMatchesQtSemantics)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XPoint cur;
    XQ_REQUIRE(te != NULL);

    /* 数字串：正向连续两次；命中后选区 anchor=起点、position=末尾。 */
    XTextEdit_setPlainText(te, "abc 123 def 456");
    XTextEdit_setTextCursor(te, 0, 0);
    XQ_CHECK(XTextEdit_findRegex(te, "\\d+", 0));
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.x, 0);
    XQ_EQ_I64(cur.y, 7); /* "abc " + "123" */
    XQ_CHECK(XTextEdit_findRegex(te, "\\d+", 0));
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.y, 15); /* + " def " + "456" */
    /* 反向：自选区头（12=选区 anchor，原样传 selectionStart）取起点
     * 严格小于 12 的最后一个匹配 ⇒ 4..7（"123"）。 */
    XQ_CHECK(XTextEdit_findRegex(te, "\\d+",
                                 (int)XTDFindFlag_Backward));
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.y, 7);
    /* 再反向：起点 <4 无匹配 ⇒ false（选区保持）。 */
    XQ_CHECK(!XTextEdit_findRegex(te, "\\d+",
                                  (int)XTDFindFlag_Backward));

    /* flags 覆盖 pattern 大小写：默认不区分（"Hello" 命中），
     * FindCaseSensitively 只命中 "hello"。 */
    XTextEdit_setPlainText(te, "Hello hello");
    XTextEdit_setTextCursor(te, 0, 0);
    XQ_CHECK(XTextEdit_findRegex(te, "hello", 0));
    XQ_EQ_I64(XTextEdit_textCursor(te).y, 5);
    XTextEdit_setTextCursor(te, 0, 0);
    XQ_CHECK(XTextEdit_findRegex(te, "hello",
                                 (int)XTDFindFlag_CaseSensitively));
    XQ_EQ_I64(XTextEdit_textCursor(te).y, 11);

    /* 整词：第一个 "cat" 命中；第二个跳过 "scatter" 内部、命中末词。 */
    XTextEdit_setPlainText(te, "cat scatter cat");
    XTextEdit_setTextCursor(te, 0, 0);
    XQ_CHECK(XTextEdit_findRegex(te, "cat",
                                 (int)XTDFindFlag_WholeWords));
    XQ_EQ_I64(XTextEdit_textCursor(te).y, 3);
    XQ_CHECK(XTextEdit_findRegex(te, "cat",
                                 (int)XTDFindFlag_WholeWords));
    XQ_EQ_I64(XTextEdit_textCursor(te).y, 15);

    /* 非法 pattern / 空 pattern：恒不命中（Qt expr.isValid() 早退）。 */
    XTextEdit_setTextCursor(te, 0, 0);
    XQ_CHECK(!XTextEdit_findRegex(te, "(", 0));
    XQ_CHECK(!XTextEdit_findRegex(te, "", 0));
    XQ_CHECK(!XTextEdit_findRegex(NULL, "cat", 0));

    XClassDelete((XClass*)te);
}

XQ_TEST(XTextEdit, parentChild)
{
    XWidget* parent = XWidget_create(NULL, 0);
    XTextEdit* te;
    XQ_REQUIRE(parent != NULL);
    te = XTextEdit_create(parent, 0);
    XQ_REQUIRE(te != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)te) == parent);
    XQ_EQ_I64(XTextEdit_lineWrapMode(te), XPlainTextEditMode_WidgetWidth);
    XClassDelete((XClass*)parent);
}

#if XMIMEDATA_ON
XQ_TEST(XTextEdit, mimeSelectionAndInsert)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XMimeData* mime;
    XString* s;
    XMimeData* htmlMime;
    XString* htmlText;
    char* plain;
    XQ_REQUIRE(te != NULL);

    /* createMimeDataFromSelection：选区纯文本进 text/plain
       （qtextedit.cpp:2181-2185 -> QWidgetTextControl:2693-2698）。 */
    XTextEdit_setPlainText(te, "hello");
    XTextEdit_selectAll(te);
    mime = XTextEdit_createMimeDataFromSelection(te);
    XQ_REQUIRE(mime != NULL);
    XQ_CHECK(XMimeData_hasText(mime));
    s = XMimeData_text(mime);
    XQ_REQUIRE(s != NULL);
    XQ_EQ_STR(XString_toUtf8(s), "hello");
    XClassDelete((XClass*)s);
    XClassDelete((XClass*)mime);

    /* canInsertFromMimeData（qwidgettextcontrol.cpp:2700-2710）：
       非空纯文本可插；空 MIME 不可插。 */
    mime = XMimeData_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(mime != NULL);
    XQ_CHECK(!XTextEdit_canInsertFromMimeData(te, mime));
    s = XString_create_utf8("X");
    XQ_REQUIRE(s != NULL);
    XMimeData_setText(mime, s);
    XClassDelete((XClass*)s);
    XQ_CHECK(XTextEdit_canInsertFromMimeData(te, mime));

    /* insertFromMimeData：插入到当前光标处（qwidgettextcontrol.cpp:2712）。 */
    XTextEdit_setPlainText(te, "ab");
    XTextEdit_insertFromMimeData(te, mime);
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strstr(plain, "X") != NULL, "MIME 文本已插入：%s", plain);
    XFree_System(plain);

    /* 只读时 insertFromMimeData 无操作（TextEditable 门禁）。 */
    XTextEdit_setReadOnly(te, true);
    {
        char* before = xte_plain(te);
        XTextEdit_insertFromMimeData(te, mime);
        plain = xte_plain(te);
        XQ_REQUIRE(before != NULL && plain != NULL);
        XQ_EQ_STR(plain, before);
        XFree_System(before);
        XFree_System(plain);
    }
    XTextEdit_setReadOnly(te, false);
    XClassDelete((XClass*)mime);

    /* acceptRichText=false 时 HTML-only 数据不可插（qwidgettextcontrol.cpp:
       2703-2709 的 else 分支）。 */
    htmlMime = XMimeData_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(htmlMime != NULL);
    htmlText = XString_create_utf8("<b>x</b>");
    XQ_REQUIRE(htmlText != NULL);
    XMimeData_setHtml(htmlMime, htmlText);
    XClassDelete((XClass*)htmlText);
    XTextEdit_setAcceptRichText(te, true);
    XQ_CHECK(XTextEdit_canInsertFromMimeData(te, htmlMime));
    XTextEdit_setAcceptRichText(te, false);
    XQ_CHECK(!XTextEdit_canInsertFromMimeData(te, htmlMime));
    XClassDelete((XClass*)htmlMime);

    XClassDelete((XClass*)te);
}
#endif /* XMIMEDATA_ON */

/* ==================== 本批新增（P0-12/22/23/24/25/26/27/28/70/71/
 *                       E1/E2/E3、P3-05）的公共工具 ==================== */

/** @brief 取内嵌编辑器控制器（外观覆盖/文档所有权契约的承载对象）。 */
static XTextControl* xte_ctl(const XTextEdit* te)
{
    return (te && te->m_editor) ? te->m_editor->m_control : NULL;
}

/** @brief 渲染整控件到 w×h 白底图像，返回行带 [bandTop,bandBottom) 内
 *  最右非白像素 x（无墨迹返回 -1；图像用毕即释放，整图只渲染一次）。 */
static int xte_ctlRowInkRight(XTextControl* ctl, int w, int h, int bandTop,
                              int bandBottom)
{
    XImage image;
    XPainter painter;
    int x;
    int y;
    int right = -1;
    XImage_init_ex(&image, w, h, XImageFormat_ARGB32);
    XImage_fill(&image, 0xFFFFFFFFu);
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, &image)) {
        XTextControl_draw(ctl, &painter, NULL);
        XPainter_end(&painter);
        for (y = bandTop; y < bandBottom; ++y) {
            for (x = w - 1; x > right; --x) {
                if (XImage_pixel(&image, x, y) != 0xFFFFFFFFu) {
                    if (x > right) right = x;
                    break;
                }
            }
        }
    }
    XPainter_deinit(&painter);
    XClassDeinit((XClass*)&image);
    return right;
}

/** @brief 从已渲染 widget 图像取行带 [bandTop,bandBottom) 内最右非白
 *  像素 x，左右各内缩 inset 像素避开 1px 边框（无墨迹返回 -1；带钳制
 *  到图像内）。 */
static int xte_imgRowInkRight(const XImage* img, int bandTop, int bandBottom,
                              int inset)
{
    int x;
    int y;
    int right = -1;
    int w;
    int h;
    if (!img) return -1;
    w = XImage_width(img);
    h = XImage_height(img);
    if (bandTop < 0) bandTop = 0;
    if (bandBottom > h) bandBottom = h;
    for (y = bandTop; y < bandBottom; ++y) {
        for (x = w - 1 - inset; x >= inset && x > right; --x) {
            if (XImage_pixel(img, x, y) != 0xFFFFFFFFu) {
                if (x > right) right = x;
                break;
            }
        }
    }
    return right;
}

/** @brief 从已渲染 widget 图像取子区域 [x0,x1)×[y0,y1) 内最左非白像素 x
 *  （无墨迹返回 -1；区域钳制到图像内）。 */
/** @brief 两图在 band 内最左**差异**像素（基线 vs 有标记帧）。
 *
 *  [B2 2026-12-12] 比“与纯白比”稳健：边框/背景/光标在基线帧同样存在，
 *  差图只剩新增的列表标记；同尺寸要求或按最小宽高交集处理。返回 -1=无差异。 */
static int xte_imgDiffLeftInBand(const XImage* base, const XImage* img,
                                 int x0, int x1, int y0, int y1)
{
    int x;
    int y;
    int left = -1;
    int w;
    int h;
    if (!base || !img) return -1;
    w = XImage_width(base) < XImage_width(img) ? XImage_width(base)
                                                : XImage_width(img);
    h = XImage_height(base) < XImage_height(img) ? XImage_height(base)
                                                  : XImage_height(img);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    for (y = y0; y < y1; ++y) {
        for (x = x0; x < x1; ++x) {
            if (XImage_pixel(base, x, y) != XImage_pixel(img, x, y)) {
                if (left < 0 || x < left) left = x;
            }
        }
    }
    return left;
}

/** @brief 两幅同尺寸图像逐像素相等（不同尺寸/空指针返回 false）。 */
static bool xte_imgPixelEqual(const XImage* a, const XImage* b)
{
    int w;
    int h;
    int x;
    int y;
    if (!a || !b) return false;
    w = XImage_width(a);
    h = XImage_height(a);
    if (w != XImage_width(b) || h != XImage_height(b)) return false;
    for (y = 0; y < h; ++y)
        for (x = 0; x < w; ++x)
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y))
                return false;
    return true;
}

/** @brief 把控制器绘制到 w×h 白底图像并取样一点（XImage 用毕即释放）。 */
static uint32_t xte_ctlDrawPixel(XTextControl* ctl, int w, int h, int px,
                                 int py)
{
    XImage image;
    XPainter painter;
    uint32_t color;
    XImage_init_ex(&image, w, h, XImageFormat_ARGB32);
    XImage_fill(&image, 0xFFFFFFFFu);
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, &image)) {
        XPainter_deinit(&painter);
        XClassDeinit((XClass*)&image);
        return 0u;
    }
    XTextControl_draw(ctl, &painter, NULL);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
    color = XImage_pixel(&image, px, py);
    XClassDeinit((XClass*)&image);
    return color;
}

XQ_TEST(XTextEdit, fontPropertiesDeliverToEditor)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XFont font;
    XQ_REQUIRE(te != NULL);
    XQ_REQUIRE(te->m_editor != NULL);

    /* P0-22：setFontFamily 真实下发内嵌编辑器（旧行为只存族名）。 */
    XTextEdit_setFontFamily(te, "SimSun");
    font = XWidget_font((XWidget*)te->m_editor);
    XQ_EQ_STR(XFont_family(&font), "SimSun");
    XClassDeinit((XClass*)&font);

    /* P0-23/E2：setFontWeight 下发字重；setBold/isBold/currentFont 同源。 */
    XTextEdit_setFontWeight(te, 700);
    font = XWidget_font((XWidget*)te->m_editor);
    XQ_EQ_I64(XFont_weight(&font), 700);
    XClassDeinit((XClass*)&font);
    XQ_EQ_I64(XTextEdit_fontWeight(te), (int)XFont_Bold);
    XQ_CHECK(XTextEdit_isBold(te)); /* setBold/isBold 降为 weight 便捷入口 */
    {
        XFont cur = XTextEdit_currentFont(te);
        XQ_EQ_I64(XFont_weight(&cur), 700); /* currentFont 只读同源字段 */
        XClassDeinit((XClass*)&cur);
    }
    XTextEdit_setBold(te, false);
    XQ_EQ_I64(XTextEdit_fontWeight(te), (int)XFont_Normal);
    XQ_CHECK(!XTextEdit_isBold(te));
    XTextEdit_setBold(te, true);
    XQ_EQ_I64(XTextEdit_fontWeight(te), (int)XFont_Bold);
    XQ_CHECK(XTextEdit_isBold(te));

    /* P0-70/71：斜体/下划线（宏别名同路）真实下发编辑器字体。 */
    XTextEdit_setFontItalic(te, true);
    XTextEdit_setFontUnderline(te, true);
    font = XWidget_font((XWidget*)te->m_editor);
    XQ_CHECK(XFont_italic(&font));
    XQ_CHECK(XFont_underline(&font));
    XQ_CHECK(XTextEdit_fontItalic(te));
    XQ_CHECK(XTextEdit_fontUnderline(te));
    XClassDeinit((XClass*)&font);

    /* setPlainText 复位字符格式：粗体复位即字重复位（P0-E2）。 */
    XTextEdit_setPlainText(te, "reset");
    XQ_CHECK(!XTextEdit_isBold(te));
    XQ_CHECK(!XTextEdit_isItalic(te));
    XQ_CHECK(!XTextEdit_isUnderline(te));
    font = XWidget_font((XWidget*)te->m_editor);
    XQ_EQ_I64(XFont_weight(&font), (int)XFont_Normal);
    XQ_CHECK(!XFont_italic(&font));
    XQ_CHECK(!XFont_underline(&font));
    XClassDeinit((XClass*)&font);

    /* 族名 NULL/空串 = 回落当前字体（不改编辑器字体）。 */
    XTextEdit_setFontFamily(te, NULL);
    XQ_EQ_STR(XTextEdit_fontFamily(te), "");
    font = XWidget_font((XWidget*)te->m_editor);
    XQ_EQ_STR(XFont_family(&font), "SimSun");
    XClassDeinit((XClass*)&font);

    XClassDelete((XClass*)te);
}

XQ_TEST(XTextEdit, appearanceDeliverToControl)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextControl* ctl;
    XQ_REQUIRE(te != NULL);
    ctl = xte_ctl(te);
    XQ_REQUIRE(ctl != NULL);

    /* P0-24：文字色下发控制器覆盖（0 = 清除覆盖）。 */
    XTextEdit_setTextColor(te, 0xFF00FF00u);
    XQ_EQ_I64((long long)XTextControl_textColor(ctl), (long long)0xFF00FF00u);
    XTextEdit_setTextColor(te, 0u);
    XQ_EQ_I64((long long)XTextControl_textColor(ctl), 0);

    /* P0-25：文本底色下发控制器覆盖（0 = 无底色）。 */
    XTextEdit_setTextBackgroundColor(te, 0xFF102030u);
    XQ_EQ_I64((long long)XTextControl_textBackgroundColor(ctl),
              (long long)0xFF102030u);
    XTextEdit_setTextBackgroundColor(te, 0u);
    XQ_EQ_I64((long long)XTextControl_textBackgroundColor(ctl), 0);

    /* P0-26 / text-align：对齐是**块（行）级**属性
       （qtextedit.cpp:750-760 QTextEdit::setAlignment → mergeBlockFormat）
       ⇒ 逐行数组是编辑态真值，经 provider 进入控制器几何读点；
       **不再整篇下发控制器**（旧近似已删，XTextControl_alignment 保持
       缺省 Left）。 */
    XTextEdit_setAlignment(te, (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextControl_alignment(ctl), (int)XTextControlAlign_Left);
    XQ_EQ_I64(XTextControl_lineAlignment(ctl, 0),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextEdit_alignment(te), (int)XTextControlAlign_HCenter);
    XTextEdit_setAlignment(te, (int)XTextControlAlign_Left);
    XQ_EQ_I64(XTextControl_alignment(ctl), (int)XTextControlAlign_Left);
    XQ_EQ_I64(XTextControl_lineAlignment(ctl, 0),
              (int)XTextControlAlign_Left);

    XClassDelete((XClass*)te);
}

/* ==================== text-align：编辑态逐行对齐（2026-11-29） ========
 * Qt 依据：QTextEdit::setAlignment 是**块级**属性——QTextCursor::
 * mergeBlockFormat(fmt)（qtextedit.cpp:750-760），有选区作用于选区覆盖的
 * 全部块、无选区只作用于光标所在块；alignment() 读光标所在块
 * （qtextedit.cpp:766-770）。编辑态可见面此前是"控制器整篇对齐"近似 ⇒
 * 本轮改为壳侧逐行数组 + XTextControl 逐行 provider，四个几何读点
 * （行起笔/justify 判定/覆盖模式光标字胞及其全部消费方：绘制推进、光标
 * 矩形、命中、选区矩形）按 row->line 查询。
 */

/** @brief 取控制器行带 [bandTop,bandBottom) 内最右非白像素 x（见
 *         xte_ctlRowInkRight；此处仅语义别名，便于测试阅读）。 */
static int xte_alignInkAt(XTextControl* ctl, int w, int h, int row,
                          int lineH)
{
    return xte_ctlRowInkRight(ctl, w, h, row * lineH, (row + 1) * lineH);
}

XQ_TEST(XTextEdit, alignmentEditingPerLineGeometry)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextControl* ctl;
    XFont font;
    int wordW;
    int lineH;
    int textW;
    int ink[4];
    int r;
    XRect cur;
    int pos = 0;
    int anchor = 0;
    XQ_REQUIRE(te != NULL);
    ctl = xte_ctl(te);
    XQ_REQUIRE(ctl != NULL);

    XTextEdit_setPlainText(te, "MMMM\nMMMM\nMMMM\nMMMM");
    XTextControl_font(ctl, &font);
    wordW = XPainter_textWidthRange(&font, "MMMM", 0, 4);
    XClassDeinit((XClass*)&font);
    lineH = ctl->m_lineHeight > 0 ? ctl->m_lineHeight : 16;
    XQ_REQUIRE(wordW > 2 && wordW < 400);
    /* 折行宽 = 3 倍行宽：每行不软折（行宽 < 页面宽），余量 = 2 倍行宽。
       经壳属性下发（FixedPixelWidth）：WidgetWidth 模式下控制器 textWidth
       会随视口收敛（documentSizeChanged 槽），直接写控制器会被覆盖。 */
    textW = wordW * 3;
    XTextEdit_setLineWrapMode(te, (int)XPlainTextEditMode_FixedPixelWidth);
    XTextEdit_setLineWrapColumnOrWidth(te, textW);
    XQ_EQ_I64(ctl->m_textWidth, textW);

    /* 基线：全部左对齐（m_alignment 缺省 1；端到端像素）。 */
    for (r = 0; r < 4; ++r)
        ink[r] = xte_alignInkAt(ctl, textW, lineH * 4, r, lineH);
    for (r = 0; r < 4; ++r)
        XQ_CHECK_MSG(ink[r] > 0 && ink[r] < wordW + 2,
                     "左对齐行 %d 墨迹右缘应在行宽内（%d）", r, ink[r]);

    /* 四块选三块：选 pos 0..13 覆盖块 0/1/2 设居中 ⇒ 0/1/2 居中、3 左
       （Qt 探针：四块 "aa/bb/cc/dd" 选 0..6 设 HCenter ⇒ 块 0/1/2=4、
       块 3 保持 1）。 */
    XTextControl_setTextCursor(ctl, 13, 0, false);
    XTextEdit_setAlignment(te, (int)XTextControlAlign_HCenter);
    /* 收选区（对齐不改选区）：像素取样时不能有选区底色覆盖行带。 */
    XTextControl_setTextCursor(ctl, 13, 13, false);

    /* 整篇控制器对齐不得被改写（逐行兑现，非整篇近似）。 */
    XQ_EQ_I64(XTextControl_alignment(ctl),
              (int)XTextControlAlign_Left);
    XQ_EQ_I64(XTextControl_lineAlignment(ctl, 0),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextControl_lineAlignment(ctl, 1),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextControl_lineAlignment(ctl, 2),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextControl_lineAlignment(ctl, 3),
              (int)XTextControlAlign_Left);

    /* 像素锁：行 0/1/2 最右墨迹右移到居中位（居中偏移 wordW ⇒ 右缘约为
       2*wordW-1），行 3 仍在左对齐位（块外不变）。 */
    for (r = 0; r < 4; ++r)
        ink[r] = xte_alignInkAt(ctl, textW, lineH * 4, r, lineH);
    for (r = 0; r < 3; ++r)
        XQ_CHECK_MSG(ink[r] - ink[3] > wordW / 2,
                     "居中行 %d 最右墨迹应右移 > 半行宽：ink=%d 左对齐=%d",
                     r, ink[r], ink[3]);
    XQ_CHECK_MSG(ink[3] < wordW + 2,
                 "块外第 4 行保持左对齐（ink=%d，行宽=%d）", ink[3], wordW);

    /* 几何读点同源（非像素路径）：光标矩形按所在行对齐落位。 */
    cur = XTextControl_cursorRectAt(ctl, 0);
    XQ_CHECK_MSG(cur.x == (textW - wordW) / 2,
                 "行 0 光标 x=居中偏移 %d（got %d）",
                 (textW - wordW) / 2, cur.x);
    cur = XTextControl_cursorRectAt(ctl, 15); /* 第 4 行行首（块 3）。 */
    XQ_EQ_I64(cur.x, 0);

    /* getter=光标所在块口径（Qt alignment() = cursor.blockFormat()）。 */
    XTextControl_textCursor(ctl, &pos, &anchor);
    XQ_EQ_I64(pos, 13);
    XQ_EQ_I64(XTextEdit_alignment(te), (int)XTextControlAlign_HCenter);
    XTextControl_setTextCursor(ctl, 15, 15, false);
    XQ_EQ_I64(XTextEdit_alignment(te), (int)XTextControlAlign_Left);

    XClassDelete((XClass*)te);
}

XQ_TEST(XTextEdit, alignmentTypingSplitInherits)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextControl* ctl;
    XFont font;
    int wordW;
    int lineH;
    int textW;
    XRect cur;
    XQ_REQUIRE(te != NULL);
    ctl = xte_ctl(te);
    XQ_REQUIRE(ctl != NULL);

    XTextEdit_setPlainText(te, "MMMM\nMMMM\nMMMM");
    XTextControl_font(ctl, &font);
    wordW = XPainter_textWidthRange(&font, "MMMM", 0, 4);
    XClassDeinit((XClass*)&font);
    lineH = ctl->m_lineHeight > 0 ? ctl->m_lineHeight : 16;
    XQ_REQUIRE(wordW > 2 && wordW < 400);
    /* 固定像素折行宽（同上：直接写控制器 textWidth 会被视口收敛覆盖）。 */
    textW = wordW * 3;
    XTextEdit_setLineWrapMode(te, (int)XPlainTextEditMode_FixedPixelWidth);
    XTextEdit_setLineWrapColumnOrWidth(te, textW);
    XQ_EQ_I64(ctl->m_textWidth, textW);

    /* 只把行 0 设成居中（光标在行 0、无选区；块外不变）。 */
    XTextControl_setTextCursor(ctl, 0, 0, false);
    XTextEdit_setAlignment(te, (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextControl_lineAlignment(ctl, 0),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextControl_lineAlignment(ctl, 1),
              (int)XTextControlAlign_Left);

    /* 行 0 末尾键入回车（pos 4）⇒ 新空行**继承行 0 的居中**（Qt 拆块
       深拷贝块格式；XTextDocument.c xtd_blockSplitAt 同口径）。文本差量对
       "行尾回车/行首回车"同形 ⇒ 行号由光标落点反推。 */
    XTextControl_setTextCursor(ctl, 4, 4, false);
    XTextEdit_insertPlainText(te, "\n");
    {
        char* plain = xte_plain(te);
        XQ_REQUIRE(plain != NULL);
        XQ_EQ_STR(plain, "MMMM\n\nMMMM\nMMMM");
        XFree_System(plain);
    }
    XQ_EQ_I64(XTextControl_lineAlignment(ctl, 0),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextControl_lineAlignment(ctl, 1),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextControl_lineAlignment(ctl, 2),
              (int)XTextControlAlign_Left);
    XQ_EQ_I64(XTextControl_lineAlignment(ctl, 3),
              (int)XTextControlAlign_Left);

    /* 新空行几何按居中兑现：空行行宽 0 ⇒ 起笔 = 页面宽/2（不是 0）。 */
    cur = XTextControl_cursorRectAt(ctl, 5);
    XQ_CHECK_MSG(cur.x == textW / 2,
                 "拆出的新空行起笔应为居中位 %d（got %d）", textW / 2,
                 cur.x);
    /* getter 同口径：光标在拆出的新行 ⇒ HCenter。 */
    XQ_EQ_I64(XTextEdit_alignment(te), (int)XTextControlAlign_HCenter);

    /* 新行键入内容后像素仍居中（继承不是"只在数组里写了个 4"：
       行带最右墨迹必须按居中位落笔）。 */
    XTextEdit_insertPlainText(te, "MMMM");
    {
        char* plain = xte_plain(te);
        XQ_REQUIRE(plain != NULL);
        XQ_EQ_STR(plain, "MMMM\nMMMM\nMMMM\nMMMM");
        XFree_System(plain);
    }
    {
        int ink0 = xte_alignInkAt(ctl, textW, lineH * 4, 0, lineH);
        int ink1 = xte_alignInkAt(ctl, textW, lineH * 4, 1, lineH);
        int ink2 = xte_alignInkAt(ctl, textW, lineH * 4, 2, lineH);
        XQ_CHECK_MSG(ink0 - ink2 > wordW / 2,
                     "原行 0 仍居中（ink0=%d，未设行=%d）", ink0, ink2);
        XQ_CHECK_MSG(ink1 - ink2 > wordW / 2,
                     "拆行继承的行 1 居中（ink1=%d，未设行=%d）", ink1,
                     ink2);
    }

    XClassDelete((XClass*)te);
}

/* ==================== 同值 setAlignment 仍入一步撤销（Qt 空步口径） ==
 * Qt 依据：qtextedit.cpp:749-757 setAlignment **无条件**
 * mergeBlockFormat→setTextCursor→relayout；qtextdocument_p.cpp:751-797
 * setBlockFormat 逐块循环无 changed 比较、:778-786 无条件
 * QT_INIT_TEXTUNDOCOMMAND(BlockFormatChanged)+appendUndoItem；
 * endEditBlock :1157-1171 undoState>0 ⇒ 命令留栈 ⇒ 同值也入一步
 * （QTextCursor::mergeBlockFormat qtextcursor.cpp:1799-1802 MergeFormat）。
 * 壳层口径：captured 快照存在时同值压一步「同态空步」——undo 一步后
 * 文本/对齐/选区不变，再一步才回到上一操作；变值路径恰一步不双记。
 */

XQ_TEST(XTextEdit, alignmentSameValueStillEntersUndoStep)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTextControl* ctl;
    char* plain;
    int pos = 0;
    int anchor = 0;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    ctl = xte_ctl(te);
    XQ_REQUIRE(doc != NULL && ctl != NULL);

    XTextEdit_setPlainText(te, "aa\nbb");
    XTextControl_setTextCursor(ctl, 0, 0, false); /* 块 0，无选区。 */

    /* 变值一步：入栈（对照组）。 */
    XTextEdit_setAlignment(te, (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 0),
              (int)XTextControlAlign_HCenter);

    /* 同值一步：Qt 口径仍入一步（同态空步）。 */
    XTextEdit_setAlignment(te, (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 0),
              (int)XTextControlAlign_HCenter);
    plain = xte_plain(te); /* 同值不动文本。 */
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "aa\nbb");
    XFree_System(plain);
    XTextControl_textCursor(ctl, &pos, &anchor); /* 同值不动光标。 */
    XQ_EQ_I64(pos, 0);
    XQ_EQ_I64(anchor, 0);
    XQ_EQ_I64(XTextEdit_alignment(te), (int)XTextControlAlign_HCenter);

    /* undo 栈步数 +1 的直接可观测：第一步撤空步（同态复原），第二步才
       回到「未设」。 */
    XQ_CHECK(XTextEdit_canUndo(te));
    XTextEdit_undo(te);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 0),
              (int)XTextControlAlign_HCenter); /* 空步：同态。 */
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "aa\nbb"); /* 空步不动文本。 */
    XFree_System(plain);
    XTextControl_textCursor(ctl, &pos, &anchor);
    XQ_EQ_I64(pos, 0); /* 空步不动选区/光标。 */
    XQ_EQ_I64(anchor, 0);
    XTextEdit_undo(te);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 0), 0); /* 变值步前态。 */

    /* 恰两步：变值一步 + 同值空步一步（变值路径不双记的步数证明）。 */
    XQ_CHECK_MSG(!XTextEdit_canUndo(te),
                 "变值+同值恰好两步，撤销栈应已空（多记=双记）");
    XTextEdit_redo(te); /* 变值步重做。 */
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 0),
              (int)XTextControlAlign_HCenter);
    XTextEdit_redo(te); /* 空步重做（同态）。 */
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 0),
              (int)XTextControlAlign_HCenter);
    XQ_CHECK_MSG(!XTextEdit_canRedo(te),
                 "重做栈同样恰好两步（重做口径与撤销对称）");

    XClassDelete((XClass*)te);
}

#if XWINDOWEVENT_ON
XQ_TEST(XTextControl, appearanceDrawAndAlignGeometry)
{
    XTextControl* ctl = XTextControl_create();
    XFont font;
    int rowW;
    int lineH;
    XRect cursor;
    XPoint pt;
    XQ_REQUIRE(ctl != NULL);

    XTextControl_setPlainText(ctl, "MMMM");
    XTextControl_font(ctl, &font);
    rowW = XPainter_textWidthRange(&font, "MMMM", 0, 4);
    lineH = XPainter_textAscent(&font) + XPainter_textDescent(&font);
    if (lineH <= 0) lineH = 16;
    XClassDeinit((XClass*)&font);
    XQ_REQUIRE(rowW > 2 && rowW < 200);
    /* 折行宽 = 3 倍行宽：右/中对齐的余量按实测行宽推导（不写死像素）。 */
    XTextControl_setTextWidth(ctl, rowW * 3);

    /* P0-25：文本底色覆盖铺满行带（行宽 × 行高），行带外是宿主背景。 */
    XTextControl_setTextBackgroundColor(ctl, 0xFF112233u);
    XQ_CHECK_MSG(xte_ctlDrawPixel(ctl, rowW * 3, lineH, rowW - 1,
                                  lineH - 1) == 0xFF112233u,
                 "文本底色应铺满行带（取样点在字形下降部、非字形像素）");
    XQ_CHECK_MSG(xte_ctlDrawPixel(ctl, rowW * 3, lineH, rowW * 3 - 1,
                                  lineH - 1) == 0xFFFFFFFFu,
                 "行带之外保持宿主背景（底色只画到行宽）");
    XTextControl_setTextBackgroundColor(ctl, 0u);

    /* P0-24：正文色覆盖被 draw 消费——正文/组合下划线/光标共用同一
       取色变量（此处用光标 fillRect 取样，颜色必然精确）。 */
    XTextControl_setTextColor(ctl, 0xFF00FF00u);
    XTextControl_setFocus(ctl, true, XFocusReason_Mouse);
    XQ_CHECK_MSG(xte_ctlDrawPixel(ctl, rowW * 3, lineH, 0, lineH - 1) ==
                     0xFF00FF00u,
                 "左对齐时光标落在 x=0，取样点应为正文色覆盖（fillRect 精确）");
    XTextControl_setTextColor(ctl, 0u);
    XQ_CHECK_MSG(xte_ctlDrawPixel(ctl, rowW * 3, lineH, 0, lineH - 1) ==
                     0xFF000000u,
                 "清除覆盖后回落调色板 Text（缺省黑，不再是覆盖色）");
    XTextControl_setFocus(ctl, false, XFocusReason_Mouse);

    /* P0-26：对齐改行起笔 x；光标矩形、命中测试同源消费。 */
    XTextControl_setAlignment(ctl, (int)XTextControlAlign_Left);
    cursor = XTextControl_cursorRectAt(ctl, 0);
    XQ_EQ_I64(cursor.x, 0);
    pt.x = rowW * 3 - 2;
    pt.y = 2;
    XQ_CHECK_MSG(XTextControl_hitTest(ctl, &pt,
                 (int)XTextControlHitTestAccuracy_ExactHit) == -1,
                 "左对齐时文本区之外的点精确命中失败");

    XTextControl_setAlignment(ctl, (int)XTextControlAlign_Right);
    cursor = XTextControl_cursorRectAt(ctl, 0);
    XQ_CHECK_MSG(cursor.x == rowW * 2,
                 "右对齐光标 x = 3倍行宽 - 行宽 = 2倍行宽");
    XQ_CHECK_MSG(XTextControl_hitTest(ctl, &pt,
                 (int)XTextControlHitTestAccuracy_ExactHit) >= 0,
                 "右对齐后同一点落在文本区内（命中随对齐偏移）");

    XTextControl_setAlignment(ctl, (int)XTextControlAlign_HCenter);
    cursor = XTextControl_cursorRectAt(ctl, 0);
    XQ_CHECK_MSG(cursor.x == rowW, "居中光标 x = (3倍行宽 - 行宽)/2 = 行宽");

    XClassDelete((XClass*)ctl);
}

XQ_TEST(XTextControl, justifyStretchGeometry)
{
    XTextControl* ctl = XTextControl_create();
    XFont font;
    int wordW;  /* "MMMM" 实测宽（同字等宽，比例字体下仍成立）。 */
    int lineH;
    int textW;  /* 折行宽 = 3 倍词宽：三词一行必折成两行。 */
    int inkLeft;
    int inkJust;
    int inkLastLeft;
    int inkLastJust;
    int naturalX2;
    XRect cursor;
    XRect cursorAfter;
    XPoint pt;
    XPoint pos;
    XMouseEvent press;
    XQ_REQUIRE(ctl != NULL);

    /* P0-26 两端对齐（Qt 6.8 QTextEngine::justify 口径）：三词
       "MMMM MMMM MMMM" 折行后行 0 = "MMMM MMMM "（非末行 → 词距分摊
       撑满折行宽）、行 1 = "MMMM"（段落末行 → 不拉伸）。 */
    XTextControl_setPlainText(ctl, "MMMM MMMM MMMM");
    XTextControl_font(ctl, &font);
    wordW = XPainter_textWidthRange(&font, "MMMM", 0, 4);
    lineH = XPainter_textAscent(&font) + XPainter_textDescent(&font);
    if (lineH <= 0) lineH = 16;
    XClassDeinit((XClass*)&font);
    XQ_REQUIRE(wordW > 2 && wordW < 400);
    textW = wordW * 3;
    XTextControl_setTextWidth(ctl, textW);

    /* ① 非末行拉伸：justify 后行 0 最右墨迹明显右移（行宽-自然宽
       分摊进词间空隙；空格宽 ≤ 字宽 ⇒ 差 ≥ 词宽/2 > 词宽/4）。
       图像取两行高、扫描只取行 0 带——所有行带都完整落在面内。 */
    XTextControl_setAlignment(ctl, (int)XTextControlAlign_Left);
    inkLeft = xte_ctlRowInkRight(ctl, textW, lineH * 2, 0, lineH);
    XTextControl_setAlignment(ctl, (int)XTextControlAlign_Justify);
    inkJust = xte_ctlRowInkRight(ctl, textW, lineH * 2, 0, lineH);
    XQ_CHECK_MSG(inkJust > inkLeft + wordW / 4,
                 "justify 行 0 最右墨迹应明显右移：%d -> %d（词宽 %d）",
                 inkLeft, inkJust, wordW);

    /* ② 末行不拉伸：行 1（段落末行）两态最右墨迹一致
       （qtextengine.cpp:2450-2453 no justification at end of paragraph）。 */
    XTextControl_setAlignment(ctl, (int)XTextControlAlign_Left);
    inkLastLeft = xte_ctlRowInkRight(ctl, textW, lineH * 2, lineH,
                                     lineH * 2);
    XTextControl_setAlignment(ctl, (int)XTextControlAlign_Justify);
    inkLastJust = xte_ctlRowInkRight(ctl, textW, lineH * 2, lineH,
                                     lineH * 2);
    XQ_CHECK_MSG(inkLastJust == inkLastLeft,
                 "末行不拉伸：两态行 1 最右墨迹一致（%d vs %d）",
                 inkLastLeft, inkLastJust);

    /* ③ 撑宽区命中 + 光标矩形随分摊：justify 后第二词首（位置 5）
       光标 x 右移；点击其右 1px 命中 5；左对齐口径的自然位置已落进
       撑宽的词间空隙 → 命中空格位 4（命中与绘制同一分摊坐标）。 */
    XTextControl_setAlignment(ctl, (int)XTextControlAlign_Left);
    naturalX2 = XTextControl_cursorRectAt(ctl, 5).x;
    XTextControl_setAlignment(ctl, (int)XTextControlAlign_Justify);
    cursor = XTextControl_cursorRectAt(ctl, 5);
    XQ_CHECK_MSG(cursor.x > naturalX2,
                 "justify 后第二词首光标 x 应右移：%d -> %d",
                 naturalX2, cursor.x);
    pt.x = cursor.x + 1;
    pt.y = 2;
    XQ_CHECK_MSG(XTextControl_hitTest(ctl, &pt,
                 (int)XTextControlHitTestAccuracy_ExactHit) == 5,
                 "撑宽后第二词首右 1px 命中位置 5（got %d）",
                 XTextControl_hitTest(ctl, &pt,
                                      (int)XTextControlHitTestAccuracy_ExactHit));
    pt.x = naturalX2 + 1;
    XQ_CHECK_MSG(XTextControl_hitTest(ctl, &pt,
                 (int)XTextControlHitTestAccuracy_ExactHit) == 4,
                 "自然词首位置落在撑宽词间空隙 → 命中空格位 4");

    /* ④ 光标矩形与绘制一致：鼠标按压（FuzzyHit 同一逆推）把光标放
       到第二词首。cursorRect() 实测 x 应随分摊右移（justify 下第二
       词首 = 2 倍词宽，左对齐 = 词宽 + 空格宽）；取样像素只断「绘制
       确实落在 cursorRect 报告的 x 上」（该 x 同时是第二词首字形
       起笔，光标条与字形同色 ⇒ 单凭像素不区分二者——同源性由 ③ 的
       hitTest 命中与本断言联合锁定）。 */
    XTextControl_setFocus(ctl, true, XFocusReason_Mouse);
    XPoint_init(&pos, cursor.x + 1, 2);
    XMouseEvent_init(&press, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                     XMouseButton_LeftButton, 0, pos);
    XTextControl_processEvent(ctl, (XEvent*)&press);
    cursorAfter = XTextControl_cursorRect(ctl);
    XQ_CHECK_MSG(cursorAfter.x == cursor.x,
                 "按压后光标落在第二词首（x=%d，期望 %d）",
                 cursorAfter.x, cursor.x);
    XQ_CHECK_MSG(cursorAfter.x > naturalX2,
                 "justify 行光标矩形实测右移（%d > 左对齐 %d）",
                 cursorAfter.x, naturalX2);
    XTextControl_setTextColor(ctl, 0xFF00FF00u);
    XQ_CHECK_MSG(xte_ctlDrawPixel(ctl, textW, lineH * 2, cursorAfter.x,
                                  lineH - 1) != 0xFFFFFFFFu,
                 "绘制落在 cursorRect 报告的 x（justify 行取样点已落墨）");
    XTextControl_setTextColor(ctl, 0u);
    XTextControl_setFocus(ctl, false, XFocusReason_Mouse);

    XClassDelete((XClass*)ctl);
}
#endif /* XWINDOWEVENT_ON */

#if XTEXTDOCUMENT_ON
XQ_TEST(XTextEdit, richPreviewJustifyStretch)
{
    /* te 必须是**子控件**（同 XScrollBar pressedButtonDirection 的构造
       惯例）：XTextEdit_create(NULL, 0) 是顶层窗口，XWidget_grab 的
       同步重绘走 paintTree 全子树，窗口软件标题栏（装饰子控件）一起
       进图——其底色横带正好覆盖行 0 全带，justify/Left 两态的行 0
       文字墨迹根本量不到（恒量到标题栏浅灰）。挂到宿主下后 te 不是
       窗口、无标题栏装饰，快照只剩控件自身内容。 */
    XWidget* host = XWidget_create(NULL, 0);
    XTextEdit* te;
    XFont base;
    int wordW;
    int lineH;
    int viewW; /* 控件宽 = 内容盒 3 倍词宽 + 左右留白各 2（XTE_RICH_LEFT/
                  XTE_RICH_RIGHT）；高度两行有余 ⇒ AsNeeded 不出竖条。 */
    XImage* shotJust = NULL;
    XImage* shotLeft = NULL;
    int inkJust;
    int inkLeft;
    int inkLastJust;
    int inkLastLeft;
    XQ_REQUIRE(host != NULL);
    te = XTextEdit_create(host, 0);
    XQ_REQUIRE(te != NULL);

    /* 复核 ①：富文本预览链（xte_walkRich 段发射分摊，XTextEdit.c）
       与控制器链只共享公式、不共享代码，独立像素级断言；同时锁定
       复核 ②（预览态 setAlignment 逐块写入文档块对齐后渲染真实变化
       ——旧实现只写 m_alignment，预览界面无反应）。 */
    XTextEdit_setHtml(te, "MMMM MMMM MMMM");
    base = XWidget_font((const XWidget*)te);
    wordW = XPainter_textWidthRange(&base, "MMMM", 0, 4);
    lineH = XPainter_textHeight(&base);
    XClassDeinit((XClass*)&base);
    XQ_REQUIRE(wordW > 2 && wordW < 400 && lineH > 4);
    viewW = wordW * 3 + 4;
    XWidget_resize((XWidget*)te, viewW, lineH * 2 + 8);
    XWidget_show((XWidget*)te);
    XTextEdit_setRichPreview(te, true);
    XQ_CHECK(XTextEdit_isRichPreview(te));

    /* 内容盒宽 = viewW-4 = 3 倍词宽：三词折为行 0 = "MMMM MMMM"
       （两段一段间空隙，非末行 → 分摊撑满）、行 1 = "MMMM"（末行
       单段 → 不拉伸）。 */
    XTextEdit_setAlignment(te, (int)XTextControlAlign_Justify);
    shotJust = XWidget_grab((const XWidget*)te);
    XQ_REQUIRE(shotJust != NULL);
    XTextEdit_setAlignment(te, (int)XTextControlAlign_Left);
    shotLeft = XWidget_grab((const XWidget*)te);
    XQ_REQUIRE(shotLeft != NULL);

    inkJust = xte_imgRowInkRight(shotJust, 1, lineH, 1);
    inkLeft = xte_imgRowInkRight(shotLeft, 1, lineH, 1);
    XQ_CHECK_MSG(inkJust > inkLeft + wordW / 4,
                 "预览链 justify 行 0 最右墨迹应右移：%d -> %d（词宽 %d）",
                 inkLeft, inkJust, wordW);
    inkLastJust = xte_imgRowInkRight(shotJust, lineH, lineH * 2, 1);
    inkLastLeft = xte_imgRowInkRight(shotLeft, lineH, lineH * 2, 1);
    XQ_CHECK_MSG(inkLastJust == inkLastLeft,
                 "预览链末行不拉伸：两态行 1 最右墨迹一致（%d vs %d）",
                 inkLastLeft, inkLastJust);

    XClassDelete((XClass*)shotJust);
    XClassDelete((XClass*)shotLeft);
    XClassDelete((XClass*)host); /* 父子所有权：连带销毁 te。 */
}
#endif /* XTEXTDOCUMENT_ON */

#if XTEXTDOCUMENT_ON
XQ_TEST(XTextEdit, alignmentPreviewPreservedAfterFlattenRebuild)
{
    /* text-align 第 5 项锁：xte_syncDocFromEditor / toHtml 的"以编辑器纯
       文本平铺重建文档"会把块对齐复位（XTextDocument_setPlainText = clear
       + 装入）⇒ 重建后必须把壳侧逐行对齐数组回灌文档块，否则预览/导出
       丢对齐。Qt 语义：块格式是文档数据（QTextBlockFormat），任何"重建
       文档"都不得悄悄丢段落对齐（qtextedit.cpp:750-760/766-770）。
       te 必须是子控件（同 richPreviewJustifyStretch：顶层窗口的软件标题
       栏会盖住行 0 行带）。 */
    XWidget* host = XWidget_create(NULL, 0);
    XTextEdit* te;
    XTextDocument* doc;
    XFont base;
    int wordW;
    int lineH;
    int viewW;
    char* html;
    XImage* shot;
    int inkC0;
    int inkC2;
    int inkL;
    XQ_REQUIRE(host != NULL);
    te = XTextEdit_create(host, 0);
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    XTextEdit_setPlainText(te, "MMMM\nMMMM\nMMMM\nMMMM");
    base = XWidget_font((const XWidget*)te);
    wordW = XPainter_textWidthRange(&base, "MMMM", 0, 4);
    lineH = XPainter_textHeight(&base);
    XClassDeinit((XClass*)&base);
    XQ_REQUIRE(wordW > 2 && wordW < 400 && lineH > 4);
    viewW = wordW * 3 + 4; /* 内容盒 3 倍词宽（左右留白各 2）。 */
    XWidget_resize((XWidget*)te, viewW, lineH * 4 + 8);
    XWidget_show((XWidget*)te);

    /* 四块选三块：文档块 0/1/2=HCenter、3=0（未设）。 */
    XTextControl_setTextCursor(xte_ctl(te), 13, 0, false);
    XTextEdit_setAlignment(te, (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 0),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 1),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 2),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 3), 0);

    /* 让文档成为"过期镜像"（m_docRichSource 清位）但文本不变：直接对
       内嵌编辑器 setPlainText 同文 ⇒ textChanged 转发清真源位。 */
    XPlainTextEdit_setPlainText(te->m_editor, "MMMM\nMMMM\nMMMM\nMMMM");
    /* 导出路径触发平铺重建（m_docRichSource==0 ⇒ 以编辑器纯文本重建文档）
       ⇒ 回灌后块对齐必须保留。 */
    html = XTextEdit_toHtml(te);
    XQ_REQUIRE(html != NULL);
    XFree_System(html);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 0),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 1),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 2),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 3), 0);

    /* 预览像素：行 0/1/2 居中、行 3 左对齐（与编辑态同口径，重建不降级）。 */
    XTextEdit_setRichPreview(te, true);
    XQ_CHECK(XTextEdit_isRichPreview(te));
    shot = XWidget_grab((const XWidget*)te);
    XQ_REQUIRE(shot != NULL);
    inkC0 = xte_imgRowInkRight(shot, 1, lineH, 1);
    inkC2 = xte_imgRowInkRight(shot, lineH * 2, lineH * 3, 1);
    inkL = xte_imgRowInkRight(shot, lineH * 3, lineH * 4, 1);
    XQ_CHECK_MSG(inkC0 - inkL > wordW / 2,
                 "重建后预览行 0 仍居中：ink=%d 左对齐行=%d（词宽 %d）",
                 inkC0, inkL, wordW);
    XQ_CHECK_MSG(inkC2 - inkL > wordW / 2,
                 "重建后预览行 2 仍居中：ink=%d 左对齐行=%d", inkC2, inkL);

    XClassDelete((XClass*)shot);
    XClassDelete((XClass*)host); /* 父子所有权：连带销毁 te。 */
}
#endif /* XTEXTDOCUMENT_ON */

XQ_TEST(XTextEdit, appendAutoTextAndMightBeRichText)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    char* plain;
    XQ_REQUIRE(te != NULL);

#if XTEXTDOCUMENT_ON
    /* P0-27：append 富文本分支追加到文档尾（不是显示标签原文）。 */
    XTextEdit_setPlainText(te, "L1");
    XTextEdit_append(te, "<b>L2</b>");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "L1\nL2");
    XFree_System(plain);
    {
        char* html = XTextEdit_toHtml(te);
        XQ_REQUIRE(html != NULL);
        /* 真源位口径与 setHtml 一致：追加后 toHtml 直接导出文档（含粗体）；
           若 m_docRichSource 未置位会回落编辑器纯文本导出、丢 <b>。 */
        XQ_CHECK_MSG(strstr(html, "<b>") != NULL,
                     "append 富文本后 toHtml 保留追加段格式：%s", html);
        XFree_System(html);
    }
    /* 纯文本分支不回归：AutoText 判定非富文本仍走 appendPlainText。 */
    XTextEdit_append(te, "L3");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "L1\nL2\nL3");
    XFree_System(plain);

    /* P0-E3：探测统一走公共口 XTextDocument_mightBeRichText——"&lt;"
       实体判富文本（旧私有副本判纯文本）。 */
    XTextEdit_setText(te, "a &lt; b");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "a &lt; b"); /* 编辑缓冲剥离口径不变（实体不展开） */
    XFree_System(plain);
    {
        char* docPlain = XTextDocument_toPlainText(XTextEdit_document(te));
        XQ_REQUIRE(docPlain != NULL);
        /* 富分支：文档按 HTML 解析展开实体（旧私有副本会把整串当纯文本
           写文档，得到 "a &lt; b"）。 */
        XQ_EQ_STR(docPlain, "a < b");
        XFree_System(docPlain);
    }
#else
    XTextEdit_setPlainText(te, "L1");
    XTextEdit_append(te, "<b>L2</b>");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "L1\nL2");
    XFree_System(plain);
#endif

    XClassDelete((XClass*)te);
}

/* ==================== 探测元素名表 = Qt lookupElement 全表（59 名） ==
 * Qt 依据：Qt::mightBeRichText 末步 return QTextHtmlParser::
 * lookupElement(tag) != -1（qtextdocument.cpp:125）；元素表
 * qtexthtmlparser.cpp:354-414 机械提取 = **59 名**（无 article/section/
 * figure/video/nav/aside——HTML5 语义标签不在 Qt 表）。X 侧
 * xtd_htmlElementNames（XTextDocument.c）对齐同一 59 名集合：真实表差
 * = Qt-only {address, qt} / 旧 X-only {abbr, del, ins, q, strike}。
 * 双入口消费：XTextEdit_setText（:3740）与 XTextEdit_append（:3842）
 * 均经 xte_mightBeRichText 转公共口（qwidgettextcontrol.cpp:3252
 * append 同判）⇒ 一表两入口同口径。
 */

XQ_TEST(XTextEdit, autoTextElementTableMatchesQtLookup)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    char* plain;
    XQ_REQUIRE(te != NULL);

#if XTEXTDOCUMENT_ON
    /* 探测器直锁（=Qt lookupElement 集合）：Qt-only 两名判真。 */
    XQ_CHECK(XTextDocument_mightBeRichText("<address>x</address>"));
    XQ_CHECK(XTextDocument_mightBeRichText("<qt>x</qt>"));
    /* 旧 X-only 五名判假（Qt 表无 ⇒ 纯文本）。 */
    XQ_CHECK(!XTextDocument_mightBeRichText("<del>x</del>"));
    XQ_CHECK(!XTextDocument_mightBeRichText("<ins>x</ins>"));
    XQ_CHECK(!XTextDocument_mightBeRichText("<q>x</q>"));
    XQ_CHECK(!XTextDocument_mightBeRichText("<strike>x</strike>"));
    XQ_CHECK(!XTextDocument_mightBeRichText("<abbr>x</abbr>"));
    /* 行文本订正口径：article/section/figure/video 两侧都没有
       （Qt 6.8.3 表无此四名）⇒ 都判纯文本。 */
    XQ_CHECK(!XTextDocument_mightBeRichText("<article>x</article>"));
    XQ_CHECK(!XTextDocument_mightBeRichText("<section>x</section>"));
    XQ_CHECK(!XTextDocument_mightBeRichText("<figure>x</figure>"));
    XQ_CHECK(!XTextDocument_mightBeRichText("<video>x</video>"));
    /* 对照组：两表共有的名字照旧判真。 */
    XQ_CHECK(XTextDocument_mightBeRichText("<b>x</b>"));
    XQ_CHECK(XTextDocument_mightBeRichText("<p>x</p>"));
    XQ_CHECK(XTextDocument_mightBeRichText("<table><tr><td>x</td></tr></table>"));
    XQ_CHECK(!XTextDocument_mightBeRichText("<foo>x</foo>")); /* 表外未知名。 */

    /* setText 双向（Qt qtextedit.cpp:2670-2681 mightBeRichText ? setHtml
       : setPlainText）：真名走富文本（无原样标签）、假名走纯文本
       （标签原样可见）。 */
    XTextEdit_setText(te, "<address>x</address>");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "x");
    XFree_System(plain);
    XTextEdit_setText(te, "<del>x</del>");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "<del>x</del>");
    XFree_System(plain);

    /* append 同款对拍（qwidgettextcontrol.cpp:3252 append 亦经
       mightBeRichText）：真名追加剥标签、假名原样进缓冲。 */
    XTextEdit_setPlainText(te, "L1");
    XTextEdit_append(te, "<address>L2</address>");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "L1\nL2");
    XFree_System(plain);
    XTextEdit_append(te, "<del>L3</del>");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "L1\nL2\n<del>L3</del>");
    XFree_System(plain);
#endif

    XClassDelete((XClass*)te);
}

XQ_TEST(XTextEdit, setHtmlLongInputNotTruncated)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    const int kBodyLen = 5000; /* 旧实现 4096 栈缓冲：>4095 字节被截断。 */
    char* html;
    char* plain;
    int i;
    size_t off;
    XQ_REQUIRE(te != NULL);

    html = (char*)XMalloc_System((size_t)kBodyLen + 16);
    XQ_REQUIRE(html != NULL);
    off = 0;
    html[off++] = '<'; html[off++] = 'b'; html[off++] = '>';
    for (i = 0; i < kBodyLen; ++i) html[off++] = 'a';
    html[off++] = '<'; html[off++] = '/'; html[off++] = 'b'; html[off++] = '>';
    html[off] = '\0';

    /* 〔B2C/FIX-SETHTML 2026-12-08 订正〕旧断言 isBold 锁的是「HTML 行内
     * 格式终态写当前格式」旧口径——Qt 的 setHtml 不改 currentCharFormat
     * （setContent 抓 charFormatForInsertion 于 qwidgettextcontrol.cpp:410、
     * 恢复于 :488）。现改双断言：① 先 setBold(true) 再 setHtml ⇒ 当前格式
     * 跨 setHtml 保留（长度变化不得冲掉调用方格式）；② 文档口径：超长
     * <b> 正文的首字符片段仍粗体（解析正确性的真观测点）。 */
    XTextEdit_setBold(te, true);
    XTextEdit_setHtml(te, html);
    XFree_System(html);
    XQ_CHECK(XTextEdit_isBold(te)); /* 当前格式跨 setHtml 保留（FIX-SETHTML） */
#if XTEXTDOCUMENT_ON
    {
        XTDCharFormat f;
        XMemset(&f, 0, sizeof(f)); /* 栈值先清零（MSVC /RTC1）。 */
        XTextDocument_charFormatAt(XTextEdit_document(te), 0, &f);
        XQ_CHECK_MSG(f.bold != 0,
                     "超长 <b> 正文首字符片段应为粗体（文档口径）");
        if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
        if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);
    }
#endif

    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_SIZE(XStrlen(plain), (size_t)kBodyLen); /* P0-E1：不静默截断 */
    for (i = 0; i < kBodyLen; ++i) {
        if (plain[i] != 'a') break;
    }
    XQ_EQ_I64(i, kBodyLen);
    XFree_System(plain);

    XClassDelete((XClass*)te);
}

/* ==================== [B2C/FIX-SETHTML 2026-12-08] setHtml 保留当前格式 ==
 *
 * B2C 复核登记的 product-bug：旧实现 setHtml 后当前字符格式按**文档位置**
 * 派生（末尾 xte_deriveCurrentCharFormat 按文档首字符 + 控制器
 * xtc_updateCurrentCharFormat 按镜像文档），italic/颜色等属性不跨 setHtml
 * 保留。Qt 语义：setHtml 只换内容，currentCharFormat 保持不变——
 * QWidgetTextControlPrivate::setContent（qwidgettextcontrol.cpp:404-500）
 * 在替换文档**之前**抓 `charFormatForInsertion = cursor.charFormat()`
 * （:410），装载完 `cursor.setCharFormat(charFormatForInsertion)`（:488）；
 * 空选区 setCharFormat 直写 cursor 的 currentCharFormat
 * （qtextcursor.cpp:1898-1907）⇒ 末尾 updateCurrentCharFormat
 * （qwidgettextcontrol.cpp:289-298）读回的就是**调用前格式**。
 * 证据链：先红（未施工二进制本用例 4 处断言失败）→ 施工绿 → A/B
 * （XTextEdit_setHtml 还原旧口径复跑即红）。 */

#if XTEXTDOCUMENT_ON
/**
 * @brief      setItalic(true)/setTextColor(red) → setHtml("<p>x</p>")
 *             ⇒ currentCharFormat 仍是 italic+red（锁定一）。
 * @details    currentCharFormat 位集读壳字段（m_italic），前景色经
 *             XTextEdit_textColor（currentCharFormatChanged 载荷同源）；
 *             控制器插入格式（m_charFormatSpec，Qt cursor.charFormat()
 *             的显式承载）经 XPlainTextEdit_currentCharFormatEx 复核
 *             FontItalic 显式在案——它决定 setHtml 后键入字符的格式。
 */
XQ_TEST(XTextEdit, setHtmlKeepsCurrentCharFormat)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextControl* ctl;
    XTextCharFormat spec;
    XQ_REQUIRE(te != NULL);
    ctl = xte_ctl(te);
    XQ_REQUIRE(ctl != NULL);

    XTextEdit_setItalic(te, true);
    XTextEdit_setTextColor(te, 0xFFFF0000u);
    XQ_CHECK(XTextEdit_isItalic(te));
    XQ_EQ_I64((long long)XTextEdit_textColor(te), (long long)0xFFFF0000u);

    XTextEdit_setHtml(te, "<p>x</p>");

    /* ① 壳层当前格式：italic 位与前景色字段原样保留。 */
    XQ_CHECK_MSG(XTextEdit_isItalic(te),
                 "setHtml 后斜体位应保留（调用前已 setItalic(true)）");
    XQ_EQ_I64(XTextEdit_currentCharFormat(te) & (int)XTextEditCharFormat_Italic,
              (int)XTextEditCharFormat_Italic);
    XQ_EQ_I64((long long)XTextEdit_textColor(te), (long long)0xFFFF0000u);

    /* ② 控制器插入格式：FontItalic 显式在案（后续键入携带斜体的承载）。 */
    XTextCharFormat_init(&spec);
    XPlainTextEdit_currentCharFormatEx(te->m_editor, &spec);
    XQ_CHECK_MSG(XTextFormat_hasProperty(&spec, XTextFormatProperty_FontItalic),
                 "插入格式应显式携带 FontItalic（m_charFormatSpec 保留）");
    XQ_CHECK_MSG(XTextCharFormat_fontItalic(&spec),
                 "插入格式斜体值应为真");
    XTextFormat_deinit(&spec);

    XClassDelete((XClass*)te);
}

/**
 * @brief      setHtml 后键入的字符带 italic+red（锁定二）。
 * @details    键入路径 = xtc_editInsert 从 m_charFormatSpec 记录覆盖段
 *             （SP-02）：斜体经段 italic=2 观测；红色的键入承载是控制器
 *             **正文色覆盖**（XTextEdit_setTextColor 无选区路径只下发
 *             XTextControl_setTextColor，不写 ForegroundBrush——既有承载，
 *             见 XTextEdit.c setTextColor 注释），故红色经
 *             XTextControl_textColor 观测（绘制取该色）。
 */
XQ_TEST(XTextEdit, typingAfterSetHtmlCarriesCharFormat)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextControl* ctl;
    XTextControlFormatSpanInfo info;
    char* plain;
    XQ_REQUIRE(te != NULL);
    ctl = xte_ctl(te);
    XQ_REQUIRE(ctl != NULL);

    XTextEdit_setItalic(te, true);
    XTextEdit_setTextColor(te, 0xFFFF0000u);
    XTextEdit_setHtml(te, "<p>x</p>");

    /* 光标落 'x' 之后键入：<p> 剥标签后缓冲为 "\nx"（行 0 空、行 1 "x"），
     * 故取行 1 列 1。 */
    XTextEdit_setTextCursor(te, 1, 1);
    XTextEdit_insertPlainText(te, "y");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "\nxy");
    XFree_System(plain);

    /* 键入字符 'y'（文档字节位 2：'\n' + 'x' 之后）带斜体覆盖段。 */
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 2, &info),
                 "setHtml 后键入的字符应记录插入格式覆盖段");
    XQ_EQ_I64(info.italic, 2);
    /* 红色经正文色覆盖生效（绘制取该色）。 */
    XQ_EQ_I64((long long)XTextControl_textColor(ctl), (long long)0xFFFF0000u);

    XClassDelete((XClass*)te);
}
#endif /* XTEXTDOCUMENT_ON */

#if XTEXTDOCUMENT_ON
/**
 * @brief GAP-03/04-D：XTextEdit.setHtml 增强导入经「文档即真源」保留
 *        深层内联 / 表格 / CSS 到 toHtml（编辑缓冲仍是剥标签纯文本，
 *        但 toHtml 走 m_textDoc 故格式不丢）。
 */
XQ_TEST(XTextEdit, setHtmlRichRoundtrip)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    char* html;
    XQ_REQUIRE(te != NULL);

    /* 深层内联：setHtml→toHtml 保留全部标记。 */
    XTextEdit_setHtml(te, "<b><i><u><b><i>Deep</i></b></u></i></b>");
    html = XTextEdit_toHtml(te);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "<b>") != NULL && strstr(html, "<i>") != NULL &&
                 strstr(html, "<u>") != NULL && strstr(html, "Deep") != NULL,
                 "深层内联往返：%s", html); /* 1 */
    XFree_System(html);

    /* 表格：setHtml 后 document 有 1 张 2×2 表。 */
    XTextEdit_setHtml(
        te, "<table><tr><td>A1</td><td>A2</td></tr>"
            "<tr><td>B1</td><td>B2</td></tr></table>");
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1); /* 2：表格进文档。 */
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2); /* 3 */
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2); /* 4 */
    html = XTextEdit_toHtml(te);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "<table") != NULL && strstr(html, "A1") != NULL,
                 "表格往返：%s", html); /* 5 */
    XFree_System(html);

    /* CSS：setHtml→toHtml 保留 color/size。 */
    XTextEdit_setHtml(
        te, "<span style=\"color:#ff0000; font-size:20pt\">CSS</span>");
    html = XTextEdit_toHtml(te);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "#ff0000") != NULL && strstr(html, "size=\"20\"") != NULL,
                 "CSS 往返：%s", html); /* 6 */
    XFree_System(html);

    XClassDelete((XClass*)te);
}

/**
 * [SP-04 2026-12-05] setHtml 表格基础属性（矩阵 L4093；编辑层委派
 * XTextDocument_setHtml 的同一导入器，显式属性此前被静默丢弃）。
 * Qt 依据：qtexthtmlparser.cpp:1789-1834 + qtextdocumentfragment.cpp:
 * 990-1002/1044-1048；期望值经本机 Qt 6.8.0 offscreen 探针
 * （/tmp/qt68_html_probe）实测：border/cellspacing/cellpadding/align 落
 * 表格式，td bgcolor 落格格式，colspan=2 建合并格、覆盖位为 continued。
 */
XQ_TEST(XTextEdit, setHtmlTableBasicAttributes)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTDTableFormat tf;
    XTDCharFormat cf;
    char* txt;

    XQ_REQUIRE(te != NULL);
    XTextEdit_setHtml(
        te,
        "<table border=\"2\" cellspacing=\"3\" cellpadding=\"5\""
        " align=\"center\"><tr><td bgcolor=\"#00ff00\" colspan=\"2\">A"
        "</td></tr><tr><td>B</td><td>C</td></tr></table>");
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.border, 2);
    XQ_EQ_I64(tf.cellSpacing, 3);
    XQ_EQ_I64(tf.cellPadding, 5);
    XQ_EQ_I64(tf.alignment, (int)XTDAlignment_HCenter);
    /* HTML 导入 borderCollapse=false（Qt 探针 collapse=0）；缺省 true 会
     * 让渲染层丢弃 cellSpacing（XTextEdit.c 的 collapse 分支）。 */
    XQ_CHECK(!XTextDocument_tableBorderCollapse(doc, 0));
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 2);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 0, 1));
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 0, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0xFF00FF00u);
    txt = XTextDocument_tableCellText(doc, 0, 1, 0);
    XQ_CHECK(txt && XStrcmp(txt, "B") == 0);
    if (txt) XFree_System(txt);
    txt = XTextDocument_tableCellText(doc, 0, 1, 1);
    XQ_CHECK(txt && XStrcmp(txt, "C") == 0);
    if (txt) XFree_System(txt);
    XClassDelete((XClass*)te);
}

#endif /* XTEXTDOCUMENT_ON */

#if XTEXTDOCUMENT_ON
XQ_TEST(XTextControl, documentOwnershipExternal)
{
    XTextControl* ctl;
    XTextDocument* doc;
    XTextDocument* doc2;

    /* P0-28：setDocument 不接管所有权（Qt QWidgetTextControl 同口径）：
       控件析构后外部文档仍归调用方可用。 */
    ctl = XTextControl_create();
    doc = XTextDocument_create();
    XQ_REQUIRE(ctl != NULL && doc != NULL);
    XTextControl_setDocument(ctl, doc);
    XQ_CHECK(XTextControl_document(ctl) == doc);
    XClassDelete((XClass*)ctl);
    XTextDocument_setPlainText(doc, "x"); /* 未被控件释放 ⇒ 仍可写 */
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_CHECK(!XTextDocument_isEmpty(doc));
    XClassDelete((XClass*)doc);

    /* 连续 setDocument 也不误删外部文档。 */
    ctl = XTextControl_create();
    doc = XTextDocument_create();
    doc2 = XTextDocument_create();
    XQ_REQUIRE(ctl != NULL && doc != NULL && doc2 != NULL);
    XTextControl_setDocument(ctl, doc);
    XTextControl_setDocument(ctl, doc2);
    XQ_CHECK(XTextControl_document(ctl) == doc2);
    XClassDelete((XClass*)ctl);
    XTextDocument_setPlainText(doc, "y");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XTextDocument_setPlainText(doc2, "z");
    XQ_EQ_I64(XTextDocument_blockCount(doc2), 1);
    XClassDelete((XClass*)doc);
    XClassDelete((XClass*)doc2);

    /* setDocument(NULL) 重置为内部默认文档（控制器拥有并在析构释放）。 */
    ctl = XTextControl_create();
    XQ_REQUIRE(ctl != NULL);
    XTextControl_setDocument(ctl, NULL);
    XQ_CHECK(XTextControl_document(ctl) != NULL);
    XClassDelete((XClass*)ctl);
}
#endif /* XTEXTDOCUMENT_ON */

/* ---- P0-12：openExternalLinks 外开路由（开关为真只外开、不发
       linkActivated；与 XLabelAlignTest 同口径） ---- */

static int g_xqcLinkActivated;
static char g_xqcLastLink[64];

static void xqc_linkActivatedSlot(XObject* receiver, XVarList* args)
{
    XVarList_args_1(args, char*, link);
    (void)receiver;
    ++g_xqcLinkActivated;
    g_xqcLastLink[0] = '\0';
    if (link) {
        strncpy(g_xqcLastLink, link, sizeof(g_xqcLastLink) - 1u);
        g_xqcLastLink[sizeof(g_xqcLastLink) - 1u] = '\0';
    }
}

#if defined(__linux__) && !defined(__ANDROID__)
#include <stdlib.h>
#endif

/**
 * @brief      XTextControl 层 openExternalLinks 路由：开关为真时只外开、
 *             **无论成败都不发 linkActivated**；为假才发。
 * @details    对标 Qt 6.8 QWidgetTextControlPrivate::activateLinkUnderCursor
 *             （qwidgettextcontrol.cpp:2956-2962）：
 *             `if (openExternalLinks) QDesktopServices::openUrl(href); else
 *             emit linkActivated(href);` ——openUrl 的返回值被忽略，外开失败
 *             （无桌面后端）也照样不发信号；与 XLabelAlignTest 的
 *             openExternalLinksRouting 同口径。Qt 的 QT_NO_DESKTOPSERVICES
 *             编译口径把整段外开裁掉 ⇒ 恒发信号，对应 XPLATFORMINTEGRATION_ON==0。
 *             旧用例（linkOpenExternalFallback）在摘掉 DISPLAY 后断言「外开
 *             失败兜底发 linkActivated」，锁的是与 Qt 相反的旧行为，已订正：
 *             摘/挂 DISPLAY 两支都必须**不发**信号（摘掉那支专门杀死旧兜底）。
 * @note      本文件是 XTextControl 链接用例的实际承载文件；施工单指向的
 *             XTextFormatOverlayAlignTest.c 只覆盖格式覆盖段、无链接用例。
 */
XQ_TEST(XTextControl, linkOpenExternalRouting)
{
    XTextControl* ctl = XTextControl_create();
    XPoint pos;
    XMouseEvent press;
    XMouseEvent release;
    XQ_REQUIRE(ctl != NULL);

    XTextControl_setTextWidth(ctl, 200);
    XTextControl_setHtml(ctl, "<a href=\"xq://ctl\">CLICK</a>");
    XTextControl_setTextInteractionFlags(
        ctl, (int)XTextControlInteraction_TextBrowserInteraction);

    /* 开关往返（QLabel::setOpenExternalLinks 属性 WRITE/READ）。 */
    XQ_CHECK(!XTextControl_openExternalLinks(ctl));
    XTextControl_setOpenExternalLinks(ctl, true);
    XQ_CHECK(XTextControl_openExternalLinks(ctl));

    g_xqcLinkActivated = 0;
    g_xqcLastLink[0] = '\0';
    XObject_connect((XObject*)ctl,
                      (size_t)XTextControl_linkActivated_signal(NULL, NULL),
                      (XObject*)ctl, xqc_linkActivatedSlot,
                      XConnectionType_Direct);

    XPoint_init(&pos, 2, 2);
    XMouseEvent_init(&press, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                     XMouseButton_LeftButton, 0, pos);
    XMouseEvent_init(&release, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                     XMouseButton_LeftButton, 0, pos);

    /* ① 开关关 ⇒ 激活必发 linkActivated（契约反面锁，证明信号通路有效）。 */
    XTextControl_setOpenExternalLinks(ctl, false);
    g_xqcLinkActivated = 0;
    g_xqcLastLink[0] = '\0';
    XTextControl_processEvent(ctl, (XEvent*)&press);
    XTextControl_processEvent(ctl, (XEvent*)&release);
    XQ_EQ_I64(g_xqcLinkActivated, 1);
    XQ_EQ_STR(g_xqcLastLink, "xq://ctl");

    /* ② 开关开 ⇒ 只外开、无论成败都不发 linkActivated。 */
    XTextControl_setOpenExternalLinks(ctl, true);
    XQ_CHECK(XTextControl_openExternalLinks(ctl));

#if XPLATFORMINTEGRATION_ON
#if defined(__linux__) && !defined(__ANDROID__)
    {
        /* posix 后端可用性由 DISPLAY/WAYLAND_DISPLAY 决定：挂假 DISPLAY
           ⇒ 外开被受理；摘掉 ⇒ openUrlOnce 恒 false（外开失败）。Qt 忽略
           返回值 ⇒ 两支都不得发信号；摘掉那支专门杀死旧兜底行为。
           用毕恢复进程环境。 */
        const char* oldDisplay = getenv("DISPLAY");
        const char* oldWayland = getenv("WAYLAND_DISPLAY");
        char displayBuf[256];
        char waylandBuf[256];
        displayBuf[0] = '\0';
        waylandBuf[0] = '\0';
        if (oldDisplay) {
            strncpy(displayBuf, oldDisplay, sizeof(displayBuf) - 1u);
            displayBuf[sizeof(displayBuf) - 1u] = '\0';
        }
        if (oldWayland) {
            strncpy(waylandBuf, oldWayland, sizeof(waylandBuf) - 1u);
            waylandBuf[sizeof(waylandBuf) - 1u] = '\0';
        }

        setenv("DISPLAY", ":0", 1);
        unsetenv("WAYLAND_DISPLAY");
        g_xqcLinkActivated = 0;
        g_xqcLastLink[0] = '\0';
        XTextControl_processEvent(ctl, (XEvent*)&press);
        XTextControl_processEvent(ctl, (XEvent*)&release);
        XQ_EQ_I64(g_xqcLinkActivated, 0);
        XQ_EQ_STR(g_xqcLastLink, "");

        unsetenv("DISPLAY");
        unsetenv("WAYLAND_DISPLAY");
        g_xqcLinkActivated = 0;
        g_xqcLastLink[0] = '\0';
        XTextControl_processEvent(ctl, (XEvent*)&press);
        XTextControl_processEvent(ctl, (XEvent*)&release);
        XQ_EQ_I64(g_xqcLinkActivated, 0);
        XQ_EQ_STR(g_xqcLastLink, "");

        if (displayBuf[0] != '\0') setenv("DISPLAY", displayBuf, 1);
        else unsetenv("DISPLAY");
        if (waylandBuf[0] != '\0') setenv("WAYLAND_DISPLAY", waylandBuf, 1);
        else unsetenv("WAYLAND_DISPLAY");
    }
#else
    /* 非 Linux（Windows ShellExecute 会真开浏览器）：外开被受理，同样
       不得发 linkActivated（qwidgettextcontrol.cpp:2956-2962）。 */
    g_xqcLinkActivated = 0;
    g_xqcLastLink[0] = '\0';
    XTextControl_processEvent(ctl, (XEvent*)&press);
    XTextControl_processEvent(ctl, (XEvent*)&release);
    XQ_EQ_I64(g_xqcLinkActivated, 0);
    XQ_EQ_STR(g_xqcLastLink, "");
#endif /* defined(__linux__) && !defined(__ANDROID__) */
#else
    /* 无平台集成（⇔ QT_NO_DESKTOPSERVICES）：外开整段裁掉，恒发信号。 */
    g_xqcLinkActivated = 0;
    g_xqcLastLink[0] = '\0';
    XTextControl_processEvent(ctl, (XEvent*)&press);
    XTextControl_processEvent(ctl, (XEvent*)&release);
    XQ_EQ_I64(g_xqcLinkActivated, 1);
    XQ_EQ_STR(g_xqcLastLink, "xq://ctl");
#endif /* XPLATFORMINTEGRATION_ON */

    XClassDelete((XClass*)ctl);
}

#if XINPUTMETHOD_ON
XQ_TEST(XTextEdit, inputMethodQueryWithArgument)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XVariant* single;
    XVariant* dual;
    XVariant* arg;
    int32_t docPos = 3;
    XQ_REQUIRE(te != NULL);
    XTextEdit_setPlainText(te, "hello");

    /* P3-05：双参重载转发内嵌编辑器——与单参虚槽结果逐项一致。 */
    single = XWidget_inputMethodQuery_base(
        (const XWidget*)te, XInputMethodQuery_ImCursorRectangle);
    dual = XTextEdit_inputMethodQuery_2(
        te, (int)XInputMethodQuery_ImCursorRectangle, NULL);
    XQ_REQUIRE(single != NULL && dual != NULL);
    XQ_EQ_SIZE(XVariant_dataSize(single), XVariant_dataSize(dual));
    if (XVariant_dataSize(single) > 0) {
        XQ_CHECK(XMemcmp(XVariant_data(single), XVariant_data(dual),
                         XVariant_dataSize(single)) == 0);
    }
    XClassDelete((XClass*)single);
    XClassDelete((XClass*)dual);

    /* argument 透传：非消费查询携带 Int32（文档位置）结果不变。 */
    arg = XVariant_create(&docPos, sizeof(docPos), XVariantType_Int32);
    XQ_REQUIRE(arg != NULL);
    dual = XTextEdit_inputMethodQuery_2(
        te, (int)XInputMethodQuery_ImSurroundingText, arg);
    XQ_REQUIRE(dual != NULL);
    {
        const XString* text = XString_fromVariant_const(dual);
        XQ_REQUIRE(text != NULL);
        XQ_EQ_STR(XString_toUtf8(text), "hello");
    }
    XClassDelete((XClass*)dual);
    /* arg 保留存活：ImAbsolutePosition 消费查询还要透传同一个参数
       （借用语义，inputMethodQuery_2 不接管所有权），提前释放会变成
       悬垂指针 + 尾部双重删除。 */

    /* 消费查询：ImAbsolutePosition 带 Int32 = 文档绝对位置（透传到
       XTextControl_inputMethodQuery 的 argument）。 */
    dual = XTextEdit_inputMethodQuery_2(
        te, (int)XInputMethodQuery_ImAbsolutePosition, arg);
    XQ_REQUIRE(dual != NULL);
    XQ_EQ_I64(XVariant_toInt32(dual), 3);
    XClassDelete((XClass*)dual);
    XClassDelete((XClass*)arg);

    XClassDelete((XClass*)te);
}
#endif /* XINPUTMETHOD_ON */

/* A2（2026-11-17）：XTextControl 的 Markdown 入口**不是 X 独有 API**——Qt 6.8
   QWidgetTextControl 自带 setMarkdown/toMarkdown（qwidgettextcontrol_p.h:166/:95、
   qwidgettextcontrol.cpp:1193-1196/:3188-3190）。本机 Qt 6.8.0 offscreen 探针真值：
   setMarkdown("# Title\n\n**b** para\n\n- a\n- b") ⇒ toPlainText "Title\nb para\na\nb"、
   blockCount 4、文档 modified 0。 */
XQ_TEST(XTextControl, markdownLoadAndExport)
{
    static const char* kMd = "# Title\n\n**b** para\n\n- a\n- b";
    XTextControl* ctl = XTextControl_create();
    char* s;
    int pos = -1;
    int anchor = -1;
    XQ_REQUIRE(ctl != NULL);

    XTextControl_setMarkdown(ctl, kMd);
    s = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(s != NULL);
    XQ_EQ_STR(s, "Title\nb para\na\nb");
    XFree_System(s);

    /* Qt 真语义改判（qwidgettextcontrol.cpp:3188-3190 → qtextdocument.cpp:
       3683-3692 QTextMarkdownWriter）：toMarkdown 恒由文档重生成，不存在
       原文直出路径——旧断言锁的「setMarkdown 直存原文」是本框架旧降级
       口径。文档级序列化已与本机 Qt 6.8.0 offscreen 探针逐字节对拍
       （XTextDocumentApiAlignTest.c markdownRoundTrip；探针同输入 ⇒
       "# Title\n\n**b** para\n\n- a\n- b\n"，列表块尾单换行）。 */
    s = XTextControl_toMarkdown(ctl);
    XQ_REQUIRE(s != NULL);
    XQ_EQ_STR(s, "# Title\n\n**b** para\n\n- a\n- b\n");
    XFree_System(s);

    XQ_EQ_I64(XTextControl_isModified(ctl), 0);
    XTextControl_textCursor(ctl, &pos, &anchor);
    XQ_EQ_I64(pos, 0);
    XQ_EQ_I64(anchor, 0);

#if XTEXTDOCUMENT_ON
    {
        XTextDocument* doc = XTextControl_document(ctl);
        XQ_REQUIRE(doc != NULL);
        XQ_EQ_I64(XTextDocument_blockCount(doc), 4);
        XQ_EQ_I64(XTextDocument_isModified(doc), 0);
    }
#endif

    /* 编辑后文档镜像按纯文本重建（xtc_syncDocumentMirror ⇒ XTextDocument_
       setPlainText 普通块）：序列化退化为纯文本块形态——块间/尾部双换行
       （本机 Qt 6.8.0 offscreen 探针：QTextDocument::setPlainText 4 块 ⇒
       "Title\n\nb para\n\na\n\nb!\n\n"，qtextdocument.cpp:3683 同一
       writer 口径；旧断言「Title\nb para\na\nb!」是无尾换行的旧降级值）。 */
    XTextControl_setTextCursor(ctl, 17, 17, false);
    XTextControl_insertPlainText(ctl, "!");
    s = XTextControl_toMarkdown(ctl);
    XQ_REQUIRE(s != NULL);
    XQ_EQ_STR(s, "Title\n\nb para\n\na\n\nb!\n\n");
    XFree_System(s);

    /* 空 Markdown（Qt 探针：toPlainText/toMarkdown 均空、blockCount 1）。 */
    XTextControl_setMarkdown(ctl, "");
    s = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(s != NULL);
    XQ_EQ_STR(s, "");
    XFree_System(s);
    s = XTextControl_toMarkdown(ctl);
    XQ_REQUIRE(s != NULL);
    XQ_EQ_STR(s, "");
    XFree_System(s);

    /* NULL 入参 / NULL self（toMarkdown 空串兜底）。 */
    XTextControl_setMarkdown(ctl, NULL);
    s = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(s != NULL);
    XQ_EQ_STR(s, "");
    XFree_System(s);
    s = XTextControl_toMarkdown(NULL);
    XQ_REQUIRE(s != NULL);
    XQ_EQ_STR(s, "");
    XFree_System(s);

    XClassDelete((XClass*)ctl);
}

#if XTEXTDOCUMENT_ON

/* B16 项1（2026-11-20）：toMarkdown 真导出——富文本块/加粗/斜体/列表的
   输出与 XTextDocument_toMarkdown **同文档同输出**（Qt：qtextedit.cpp:
   1278-1284 → qwidgettextcontrol.cpp:3188-3190 → qtextdocument.cpp:
   3683-3692，toMarkdown 恒由文档重生成；XTextEdit_toMarkdown_2 把
   features 原样直通文档层）。序列化期望值取 Qt 6.8.0 offscreen 探针
   同构真值（探针：setMarkdown("# Title\n\n**b** para\n\n- a\n- b") ⇒
   "# Title\n\n**b** para\n\n- a\n- b\n"；setPlainText 普通块 ⇒
   块间/尾部双换行）。 */
XQ_TEST(XTextEdit, toMarkdownDelegatesToDocument)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    char* viaTe;
    char* viaDoc;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    /* ① 预览态（setMarkdown 真解析落文档）：标题 + 粗体/斜体混排段 +
       无序列表。XTextEdit 与同文档直调文档层逐字节一致，且与 Qt 探针
       同构真值一致（列表块尾单换行）。 */
    XTextEdit_setMarkdown(te, "# 标题\n\n普通 **粗体** 与 *斜体* 混排\n\n- 甲\n- 乙");
    viaTe = XTextEdit_toMarkdown(te);
    viaDoc = XTextDocument_toMarkdown(
        doc, (int)XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(viaTe != NULL);
    XQ_REQUIRE(viaDoc != NULL);
    XQ_EQ_STR(viaTe, viaDoc);
    XQ_EQ_STR(viaTe,
              "# 标题\n\n普通 **粗体** 与 *斜体* 混排\n\n- 甲\n- 乙\n");
    XFree_System(viaTe);
    XFree_System(viaDoc);

    /* ② 编辑态（编辑缓冲键入清 m_docRichSource 后）：消费点按编辑器纯
       文本新鲜化文档镜像再序列化——普通块间/尾部双换行（Qt 探针
       setPlainText 同口径）。 */
    XTextEdit_setPlainText(te, "纯文本\n两块");
    viaTe = XTextEdit_toMarkdown(te);
    viaDoc = XTextDocument_toMarkdown(
        doc, (int)XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(viaTe != NULL);
    XQ_REQUIRE(viaDoc != NULL);
    XQ_EQ_STR(viaTe, viaDoc);
    XQ_EQ_STR(viaTe, "纯文本\n\n两块\n\n");
    XFree_System(viaTe);
    XFree_System(viaDoc);

    /* ③ features 直通：toMarkdown_2 的档位参数原样传给文档层
       （CommonMark=0；登记的子集边界：文档级序列化恒按 GitHub 档输出
       形态，见 XTextDocument.h toMarkdown 注释）。 */
    viaTe = XTextEdit_toMarkdown_2(te, (int)XTextDocumentMarkdownFeature_DialectCommonMark);
    viaDoc = XTextDocument_toMarkdown(doc, (int)XTextDocumentMarkdownFeature_DialectCommonMark);
    XQ_REQUIRE(viaTe != NULL);
    XQ_REQUIRE(viaDoc != NULL);
    XQ_EQ_STR(viaTe, viaDoc);
    XFree_System(viaTe);
    XFree_System(viaDoc);

    /* NULL self：空串兜底（堆分配，与 XTextControl_toMarkdown 同口径）。 */
    viaTe = XTextEdit_toMarkdown(NULL);
    XQ_REQUIRE(viaTe != NULL);
    XQ_EQ_STR(viaTe, "");
    XFree_System(viaTe);

    XClassDelete((XClass*)te);
}

/* B16 项2（2026-11-20）：insertPlainText 携带当前字符格式——Qt 真语义
   （qtextedit.cpp:2341-2345 → qwidgettextcontrol.cpp:3102-3105 →
   QTextCursor::insertText(text) 无格式重载，qtextcursor.cpp:1385-1390
   取 cursor.charFormat()）。本机 Qt 6.8.0 offscreen 探针：setBold 后
   文末 insertPlainText("X") ⇒ toMarkdown "ab**X**\n\n"（新文本带粗体）。
   格式取证走文档片段（XTextCursor_charFormatInline，读 charIndex 处
   格式取 pos=charIndex+1，同 XTextFormatSelectionAlignTest 的
   xtef_fmtAt 口径）。 */
XQ_TEST(XTextEdit, insertPlainTextCarriesCharFormat)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTDCharFormat f;
    XTextCursor c;
    char* md;
    char* plain;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    /* 粗体：无选区（光标文末）设粗体 → 插入 "X" ⇒ 新片段带 bold 位。 */
    XTextEdit_setPlainText(te, "ab");
    XTextEdit_setTextCursor(te, 2, 2);
    XTextEdit_setBold(te, true);
    XTextEdit_insertPlainText(te, "X");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "abX"); /* 纯文本口径不变（"ab"+"X"）。 */
    XFree_System(plain);
    XTextCursor_init(&c, doc);
    XTextCursor_setPosition(&c, 3, (int)XTextCursorMode_MoveAnchor);
    XTextCursor_charFormatInline(&c, &f);
    XTextCursor_deinit(&c);
    XQ_CHECK_MSG(f.bold != 0, "插入文本片段应带 bold 位");
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);
    /* Qt 探针同款取证：粗体片段经 toMarkdown 序列化为 **X**。 */
    md = XTextEdit_toMarkdown(te);
    XQ_REQUIRE(md != NULL);
    XQ_EQ_STR(md, "ab**X**\n\n");
    XFree_System(md);

    /* 斜体 + 下划线：同口径携带（先复位粗体再设斜体/下划线）。 */
    XTextEdit_setPlainText(te, "ab");
    XTextEdit_setTextCursor(te, 2, 2);
    XTextEdit_setBold(te, false);
    XTextEdit_setItalic(te, true);
    XTextEdit_setUnderline(te, true);
    XTextEdit_insertPlainText(te, "iu");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "abiu");
    XFree_System(plain);
    XTextCursor_init(&c, doc);
    XTextCursor_setPosition(&c, 4, (int)XTextCursorMode_MoveAnchor);
    XTextCursor_charFormatInline(&c, &f);
    XTextCursor_deinit(&c);
    XQ_CHECK_MSG(f.bold == 0, "粗体复位后插入片段不应带 bold 位");
    XQ_CHECK_MSG(f.italic != 0, "插入文本片段应带 italic 位");
    XQ_CHECK_MSG(f.underline != 0, "插入文本片段应带 underline 位");
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);

    /* 有选区：Qt cursor.insertText 先删选区再插入（插入点在选区头，
       探针 P6："abcdef" 选 "bc" 粗体插 "XY" ⇒ "aXYdef"、toMarkdown
       "a**XY**def"）。壳层无精确 (pos,anchor) 选区接口，用 selectAll
       （选 [0,len) 全文）同构验证「删选区 + 选区头插入 + 携带格式」：
       全文选区被 "XY" 替换 ⇒ 剩 "XY"（带粗体）。 */
    XTextEdit_setPlainText(te, "abcdef");
    XTextEdit_selectAll(te);
    XTextEdit_setBold(te, true);
    XTextEdit_insertPlainText(te, "XY");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "XY");
    XFree_System(plain);
    md = XTextEdit_toMarkdown(te);
    XQ_REQUIRE(md != NULL);
    XQ_EQ_STR(md, "**XY**\n\n");
    XFree_System(md);

    XClassDelete((XClass*)te);
}

/* B17 项（2026-11-20）：insertHtml 片段解析插入——消「只插纯文本」的
   平铺降级。Qt 真语义：qtextedit.cpp:2361-2366 → qwidgettextcontrol.cpp
   :3109-3113 → QTextCursor::insertHtml = QTextDocumentFragment::fromHtml
   (html, doc) 后 insertFragment（qtextcursor.cpp:2245-2251；2217-2227 =
   beginEditBlock/remove 选区/copy/endEditBlock 单撤销步）。期望值取本机
   Qt 6.8.0 offscreen 探针真值（探针用例号随断言注明；探针源
   /tmp/probe_inserthtml.cpp A~G 与 /tmp/probe_h.cpp H~N，验后已删）。 */

/* ① 带格片段：内联格式逐片段落文档 + 当前格式位随片段尾走 + 光标落
   片段尾。探针 A：insertHtml("<b>X</b>普通") ⇒ toPlainText "X普通"、
   'X' bold=1、'普' bold=0、插入后 cursor.charFormat bold=0、cursor pos=
   片段尾（Qt 为 UTF-16 code unit 口径 "X普通"=3）、toMarkdown
   "**X**普通\n\n"。 */
XQ_TEST(XTextEdit, insertHtmlCarriesFragmentFormats)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTDCharFormat f;
    XTextCursor c;
    XPoint pt;
    char* plain;
    char* md;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    XTextEdit_setPlainText(te, "ab");
    XTextEdit_setTextCursor(te, 0, 2); /* 文末光标。 */
    XTextEdit_insertHtml(te, "<b>X</b>普通");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "abX普通"); /* 探针 A 同构（toPlainText）。 */
    XFree_System(plain);

    /* 光标落片段尾（探针 A：cursor pos=插入文本尾）：本库光标为
       (行, UTF-8 字节列) 口径，"ab"(2)+"X"(1)+"普通"(6) = 9 字节。 */
    pt = XTextEdit_textCursor(te);
    XQ_EQ_I64((int)pt.x, 0);
    XQ_EQ_I64((int)pt.y, 9);

    /* 'X'（字节位 2）带 bold 位；'普'（字节位 3）不带——粗体只落 X 段。 */
    XTextCursor_init(&c, doc);
    XTextCursor_setPosition(&c, 3, (int)XTextCursorMode_MoveAnchor);
    XTextCursor_charFormatInline(&c, &f);
    XQ_CHECK_MSG(f.bold != 0, "'X' 片段应带 bold 位（探针 A）");
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);
    XTextCursor_setPosition(&c, 4, (int)XTextCursorMode_MoveAnchor);
    XTextCursor_charFormatInline(&c, &f);
    XQ_CHECK_MSG(f.bold == 0, "'普' 片段不应带 bold 位（探针 A：粗体只落 X 段）");
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);
    XTextCursor_deinit(&c);

    /* 序列化取证（探针 A：toMarkdown "**X**普通\n\n"；+前缀 "ab"）。 */
    md = XTextEdit_toMarkdown(te);
    XQ_REQUIRE(md != NULL);
    XQ_EQ_STR(md, "ab**X**普通\n\n");
    XFree_System(md);

    /* 当前字符格式状态随片段尾字符格式走（探针 A：插入后
       cursor.charFormat bold=0——尾字符 '通' 非粗体，粗体位复位）。 */
    XQ_CHECK_MSG(!XTextEdit_isBold(te), "插入后当前粗体位应随片段尾复位");

    XClassDelete((XClass*)te);
}

/* ② 选区替换：Qt insertFragment 先删选区再插（插入点在选区头，
   qtextcursor.cpp:2220 的 d->remove()；探针 B："Hello" 选 "el" 插
   "<b>W</b>" ⇒ "HWlo"、'W' bold=1、插入后当前格式 bold=1）。壳层无精确
   (pos,anchor) 选区接口，用 selectAll（选 [0,len) 全文）同构验证「删
   选区 + 选区头插入」（B16 insertPlainText 选区路径同口径）。 */
XQ_TEST(XTextEdit, insertHtmlReplacesSelection)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTDCharFormat f;
    XTextCursor c;
    char* plain;
    char* md;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    XTextEdit_setPlainText(te, "abcdef");
    XTextEdit_selectAll(te);
    XTextEdit_insertHtml(te, "<b>W</b>");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "W"); /* 全文选区被片段替换（探针 B 同构）。 */
    XFree_System(plain);
    XTextCursor_init(&c, doc);
    XTextCursor_setPosition(&c, 1, (int)XTextCursorMode_MoveAnchor);
    XTextCursor_charFormatInline(&c, &f);
    XQ_CHECK_MSG(f.bold != 0, "替换后的 'W' 应带 bold 位（探针 B）");
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);
    XTextCursor_deinit(&c);
    md = XTextEdit_toMarkdown(te);
    XQ_REQUIRE(md != NULL);
    XQ_EQ_STR(md, "**W**\n\n");
    XFree_System(md);
    /* 探针 B：插入后 cursor.charFormat = 尾字符 'W' 格式（bold=1）。 */
    XQ_CHECK_MSG(XTextEdit_isBold(te), "片段尾字符粗体 ⇒ 当前粗体位置位");

    XClassDelete((XClass*)te);
}

/* ③ 块结构：p/h1/ul/li 经块边界合并（QTextCopyHelper 的块边界插入，
   qtextdocumentfragment.cpp:25-115）：
   - 文档 0 插入：目标首块整值继承源首块段属性（qtextdocumentfragment
     .cpp:81-90 `pos == 0 && insertPos == 0` 特例；探针 G/J）；
   - 块间边界落分隔符，分隔符后目标块携带源侧下一块段属性（探针 E/J）；
   - 片段首块并入插入点所在块（段属性不套用——探针 G2："前插" 块
     heading=0；探针 I："Ax1"/"x2B"；探针 H："taila"/"b"）。 */
XQ_TEST(XTextEdit, insertHtmlBlockStructure)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    char* plain;
    char* md;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    /* 位置 0 + 空文档：h1 首块生效 + 列表归属随分隔符携带（探针 G/J）。 */
    XTextEdit_setPlainText(te, "");
    XTextEdit_setTextCursor(te, 0, 0);
    XTextEdit_insertHtml(te, "<h1>标题</h1><p>段</p><ul><li>甲</li><li>乙</li></ul>");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "标题\n段\n甲\n乙"); /* 探针 E 同构（toPlainText）。 */
    XFree_System(plain);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 4);
    XQ_EQ_I64((int)doc->m_blocks[0].headingLevel, 1); /* 特例：首块继承 h1。 */
    XQ_EQ_I64((int)doc->m_blocks[1].headingLevel, 0);
    XQ_EQ_I64((int)doc->m_blocks[2].isListItem, 1); /* 列表块归属。 */
    XQ_EQ_I64((int)doc->m_blocks[3].isListItem, 1);
    md = XTextEdit_toMarkdown(te);
    XQ_REQUIRE(md != NULL);
    XQ_EQ_STR(md, "# 标题\n\n段\n\n- 甲\n- 乙\n");
    XFree_System(md);

    /* 片段首块并入插入点所在块，后段文本与被劈出的余文同块（探针 I：
       "AB" 光标位 1 插两段 ⇒ "Ax1"/"x2B"）。 */
    XTextEdit_setPlainText(te, "AB");
    XTextEdit_setTextCursor(te, 0, 1);
    XTextEdit_insertHtml(te, "<p>x1</p><p>x2</p>");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "Ax1\nx2B");
    XFree_System(plain);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    XQ_EQ_I64((int)doc->m_blocks[0].headingLevel, 0);
    XQ_EQ_I64((int)doc->m_blocks[1].headingLevel, 0);

    /* 文末插入：首段并入当前块、第二段另起（探针 H："taila"/"b"）。 */
    XTextEdit_setPlainText(te, "tail");
    XTextEdit_setTextCursor(te, 0, 4);
    XTextEdit_insertHtml(te, "<p>a</p><p>b</p>");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "taila\nb");
    XFree_System(plain);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);

    /* 文中块界插入 h1：首块并入不落标题（探针 G2："前插"/"后" 且块
       heading=0——Qt 的 h1 块格式只在 `pos==0 && insertPos==0` 特例与
       分隔符后块生效）。 */
    XTextEdit_setPlainText(te, "前\n后");
    XTextEdit_setTextCursor(te, 0, 3);
    XTextEdit_insertHtml(te, "<h1>插</h1>");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "前插\n后");
    XFree_System(plain);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    XQ_EQ_I64((int)doc->m_blocks[0].headingLevel, 0);
    XQ_EQ_I64((int)doc->m_blocks[1].headingLevel, 0);

    XClassDelete((XClass*)te);
}

/* ④ 纯文本片段不继承壳层当前格式（探针 C：bold 当前态下
   insertHtml("abc") ⇒ 'abc' bold=0、插入后 cursor.charFormat bold=0——
   HTML 导入走文档缺省格式基线，qtextcursor.cpp:2249 的片段自带格式
   forceCharFormat 仅 importedFromPlainText 路径启用；与 insertPlainText
   相反，B16 项2 同场景是 "ab**abc**\n\n"）+ 空片段无操作（探针 K/L：
   insertHtml("")/insertHtml("<b></b>") 文本与光标位均不动）。 */
XQ_TEST(XTextEdit, insertHtmlPlainTextFragmentBaseline)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTDCharFormat f;
    XTextCursor c;
    char* plain;
    char* md;
    XPoint pt;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    XTextEdit_setPlainText(te, "ab");
    XTextEdit_setTextCursor(te, 0, 2);
    XTextEdit_setBold(te, true);
    XTextEdit_insertHtml(te, "abc");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "ababc"); /* 探针 C 同构（"tailabc"）。 */
    XFree_System(plain);
    XTextCursor_init(&c, doc);
    XTextCursor_setPosition(&c, 3, (int)XTextCursorMode_MoveAnchor);
    XTextCursor_charFormatInline(&c, &f);
    XQ_CHECK_MSG(f.bold == 0, "纯文本片段不应带 bold 位（探针 C）");
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);
    XTextCursor_deinit(&c);
    md = XTextEdit_toMarkdown(te);
    XQ_REQUIRE(md != NULL);
    XQ_EQ_STR(md, "ababc\n\n"); /* 无粗体标记（insertPlainText 同场景有）。 */
    XFree_System(md);
    XQ_CHECK_MSG(!XTextEdit_isBold(te), "插入后当前粗体位随片段尾复位（探针 C）");

    /* 空片段/纯标签无操作（探针 K/L）；NULL 入参同口径。 */
    XTextEdit_setPlainText(te, "keep");
    XTextEdit_setTextCursor(te, 0, 1);
    XTextEdit_insertHtml(te, "");
    XTextEdit_insertHtml(te, "<b></b>");
    XTextEdit_insertHtml(te, NULL);
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "keep");
    XFree_System(plain);
    pt = XTextEdit_textCursor(te);
    XQ_EQ_I64((int)pt.x, 0);
    XQ_EQ_I64((int)pt.y, 1); /* 光标位不动。 */

    XClassDelete((XClass*)te);
}

/* [SP-04b 2026-12-05] insertHtml 片段表格容器复制（矩阵 L4104 leftover D）。
 *
 * Qt 真语义：insertHtml = QTextDocumentFragment::fromHtml(html, doc) 后
 * insertFragment（qtextcursor.cpp:2245-2251）；片段里的表格由
 * QTextCopyHelper::copy 的表格分支复制（qtextdocumentfragment.cpp:129-186：
 * cursor.insertTable → 逐格 cell.firstPosition()/appendFragments，末
 * appendFragment(end, end+1, objectIndex) → 目标文档拿到**真 QTextTable**）。
 * 期望值逐条取本机 Qt 6.8.0 offscreen 探针 /tmp/sp04b/probe17.cpp 实测
 * （base="AB" 光标 1 或 0/2）。
 *
 * 修复前：xte_mergeFragmentBlocks 只搬文本 + 字符格式，表格块退化段落
 * （tableCount=0、格内容并进普通段）。 */
XQ_TEST(XTextEdit, insertHtmlCopiesFragmentTable)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTDTableFormat tf;
    char* plain;
    char* txt;
    int ti;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    /* ① "AB" 光标 1 插 1x2 表：probe17 ⇒ 4 块 A / A / B / B、
     * 表 1x2、两格文本 A/B（表从自己的块开始、余文 B 落表尾块）。 */
    XTextEdit_setPlainText(te, "AB");
    XTextEdit_setTextCursor(te, 0, 1);
    XTextEdit_insertHtml(te,
                         "<table><tr><td>A</td><td>B</td></tr></table>");
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 1);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 4);
    XQ_CHECK_MSG(doc->m_blocks[1].isTable && doc->m_blocks[2].isTable,
                 "表格格块应带 isTable 镜像位（b1/b2）");
    XQ_CHECK_MSG(!doc->m_blocks[0].isTable && !doc->m_blocks[3].isTable,
                 "表外块（b0/b3）不得带 isTable 位");
    txt = XTextDocument_tableCellText(doc, 0, 0, 0);
    XQ_CHECK_MSG(txt && XStrcmp(txt, "A") == 0, "格(0,0)应为 A（实得 %s）",
                 txt ? txt : "(null)");
    if (txt) XFree_System(txt);
    txt = XTextDocument_tableCellText(doc, 0, 0, 1);
    XQ_CHECK_MSG(txt && XStrcmp(txt, "B") == 0, "格(0,1)应为 B（实得 %s）",
                 txt ? txt : "(null)");
    if (txt) XFree_System(txt);
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "A\nA\nB\nB"); /* probe17 同构（toPlainText）。 */
    XFree_System(plain);

    /* ② 表属性随片段带过去（border=2）——QTextCopyHelper 的
     * convertFormatIndex(tableFormat)（qtextdocumentfragment.cpp:132-133）。 */
    XTextEdit_setPlainText(te, "AB");
    XTextEdit_setTextCursor(te, 0, 1);
    XTextEdit_insertHtml(
        te,
        "<table border=\"2\" cellspacing=\"3\" cellpadding=\"5\">"
        "<tr><td colspan=\"2\">A</td></tr><tr><td>B</td><td>C</td></tr>"
        "</table>");
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.border, 2);
    XQ_EQ_I64(tf.cellSpacing, 3);
    XQ_EQ_I64(tf.cellPadding, 5);
    /* 跨度/continued 复制（Qt mergeCells，qtextdocumentfragment.cpp:1046-
     * 1049；探针 probe6 colspan 段：cell(0,0) cs=2、(0,1) 回主格）。 */
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 2);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 0, 1));
    txt = XTextDocument_tableCellText(doc, 0, 1, 1);
    XQ_CHECK_MSG(txt && XStrcmp(txt, "C") == 0, "格(1,1)应为 C（实得 %s）",
                 txt ? txt : "(null)");
    if (txt) XFree_System(txt);

    /* ③ 表格 + 前后段落：probe17「p x table p y」⇒
     * Ax / A / 空 / yB（四块；表前后各一段）。 */
    XTextEdit_setPlainText(te, "AB");
    XTextEdit_setTextCursor(te, 0, 1);
    XTextEdit_insertHtml(
        te,
        "<p>x</p><table><tr><td>A</td></tr></table><p>y</p>");
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 4);
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "Ax\nA\n\nyB");
    XFree_System(plain);

    /* ④ 表后行内文本：probe17「table tail」⇒ A / A / tailB（块 2 是
     * 表尾块，tail 写在余文 B 之前）。 */
    XTextEdit_setPlainText(te, "AB");
    XTextEdit_setTextCursor(te, 0, 1);
    XTextEdit_insertHtml(te,
                         "<table><tr><td>A</td></tr></table>tail");
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 3);
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "A\nA\ntailB");
    XFree_System(plain);
    txt = XTextDocument_tableCellText(doc, 0, 0, 0);
    XQ_CHECK_MSG(txt && XStrcmp(txt, "A") == 0,
                 "表后文本不得并进格（格(0,0)应为 A，实得 %s）",
                 txt ? txt : "(null)");
    if (txt) XFree_System(txt);

    XClassDelete((XClass*)te);
}

/* [复核 2026-12-06] insertHtml 片段表格失败路径的降级搬运（正文不丢）。
 *
 * xte_mergeFragmentTable 的 false 路径（目标块预算不足 / 插入位在目标
 * 表格内＝嵌套）此前在调用点只留注释不搬运 ⇒ 整表内容静默消失（与其
 * 契约注释「调用方降级为纯文本搬运，正文不丢」矛盾）。这里锁两条可达
 * 失败路径的降级行为；源表超块预算（n>XTD_MAX_BLOCKS）是防御闸，解析侧
 * xtd_tableAdd 同口径拒绝 ⇒ 经 insertHtml 不可达，降级函数同闸兜底。 */
XQ_TEST(XTextEdit, insertHtmlFragmentTableFallbackKeepsText)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    char* plain;
    char* dplain;
    char* txt;
    char big[2048];
    int i;
    int off = 0;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    /* ① 嵌套：光标在目标表格格内粘贴含表片段 ⇒ 降级为纯文本搬运，
     * 片段各格文本收进所在格（拆块被 isTable 闸拒绝 ⇒ 空格占位，与
     * 编辑器侧格间 '\n' 逐位对齐），目标表结构不动。
     * 前置表用 1x2 全网格（成功路径既有用例①口径）：短行表会留幽灵格
     * 行（文档比编辑器纯文本多一行的容忍口径）⇒ 下一次 insertHtml 的
     * xte_ensureDocText 会按编辑器平铺重建、目标表不复存在，嵌套路径
     * 就此不可达——故前置必须选文档与编辑器逐字节同账的表。 */
    XTextEdit_setPlainText(te, "AB");
    XTextEdit_setTextCursor(te, 0, 1);
    XTextEdit_insertHtml(te, "<table><tr><td>A</td><td>B</td></tr></table>");
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 1);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "A\nA\nB\nB"); /* 前置自检（既有用例①口径）。 */
    XFree_System(plain);
    /* 行1 列0 = 格(0,0) 文本起点（嵌套：插入位在目标表格内）。 */
    XTextEdit_setTextCursor(te, 1, 0);
    XTextEdit_insertHtml(te,
                         "<table><tr><td>X</td></tr>"
                         "<tr><td>Y</td><td>Z</td></tr></table>");
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1); /* 目标表完好。 */
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 1);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    txt = XTextDocument_tableCellText(doc, 0, 0, 0);
    XQ_CHECK_MSG(txt && XStrcmp(txt, "X Y ZA") == 0,
                 "格(0,0)应按纯文本收下片段 X/Y/Z（光标在格首，原文 A 殿后；"
                 "正文不丢，实得 %s）",
                 txt ? txt : "(null)");
    if (txt) XFree_System(txt);
    txt = XTextDocument_tableCellText(doc, 0, 0, 1);
    XQ_CHECK_MSG(txt && XStrcmp(txt, "B") == 0,
                 "格(0,1)不受降级影响（应为 B，实得 %s）",
                 txt ? txt : "(null)");
    if (txt) XFree_System(txt);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 4); /* 不留游离块。 */
    dplain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(dplain != NULL);
    XQ_EQ_STR(dplain, "A\nX Y ZA\nB\nB"); /* 空格占位逐位对齐。 */
    XFree_System(dplain);
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "A\n\nX\nY\nZ\nA\nB\nB"); /* 编辑器侧全量在。 */
    XFree_System(plain);

    /* ② 块预算：长文档（255 行）+ 片段表（255+1+1 > XTD_MAX_BLOCKS=256
     * ⇒ insertTableAt 拒绝）⇒ 降级为纯文本搬运，格文本并入当前块。 */
    for (i = 0; i < 255; ++i) {
        if (i > 0) {
            big[off] = '\n';
            off += 1;
        }
        off += snprintf(big + off, sizeof(big) - (size_t)off, "L%d", i);
    }
    big[off] = '\0';
    XTextEdit_setPlainText(te, big);
    XTextEdit_setTextCursor(te, 254, 4); /* 末行行尾（光标无选区）。 */
    XTextEdit_insertHtml(te, "<table><tr><td>P</td></tr></table>");
    XQ_EQ_I64(XTextDocument_tableCount(doc), 0); /* 预算拒绝：未建表。 */
    dplain = XTextDocument_toPlainText(doc);
    XQ_CHECK_MSG(dplain && strstr(dplain, "L254P") != NULL,
                 "预算路径正文不丢：片段格文本 P 应并入末块");
    if (dplain) XFree_System(dplain);
    plain = xte_plain(te);
    XQ_CHECK_MSG(plain && strstr(plain, "\nP\n") != NULL,
                 "编辑器侧片段文本 P 在（先于本轮已有口径）");
    if (plain) XFree_System(plain);

    XClassDelete((XClass*)te);
}

/* [复核 2026-12-06] 稠密路径短行表（行内 <td> 数少于网格宽且无 span ⇒
 * 幽灵空格）的段属性映射：目标侧 insertTableAt 逐格建块、tmp 侧无该格
 * 块 ⇒ 目标比源多块，旧映射 nb = baseIdx + bi + 1 把「表后源块的段属性
 * （标题级/列表）」写进幽灵/错位块。锁：表后标题/列表属性必须落在内容
 * 所在块，格块不被污染。幽灵格行（文档比编辑器纯文本多一行）是既有容忍
 * 口径（m_docRichSource=1，与 setHtml「剥标签降级」同类边界），一并钉住
 * 防漂移。 */
XQ_TEST(XTextEdit, insertHtmlShortRowTablePropsFollowContent)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    char* plain;
    char* dplain;
    char* txt;
    int bi;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    /* ① 表后 <h1>：标题级落 y 的内容块（表尾块劈开的右半），格块不动。
     * 短行表：行1 只有 1 格，网格 2x2 的 (0,1) 是幽灵空格。 */
    XTextEdit_setPlainText(te, "AB");
    XTextEdit_setTextCursor(te, 0, 1);
    XTextEdit_insertHtml(te,
                         "<table><tr><td>A</td></tr>"
                         "<tr><td>B</td><td>C</td></tr></table><h1>y</h1>");
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    txt = XTextDocument_tableCellText(doc, 0, 0, 0);
    XQ_CHECK_MSG(txt && XStrcmp(txt, "A") == 0, "格(0,0)应为 A（实得 %s）",
                 txt ? txt : "(null)");
    if (txt) XFree_System(txt);
    txt = XTextDocument_tableCellText(doc, 0, 0, 1);
    XQ_CHECK_MSG(txt && txt[0] == '\0', "幽灵格(0,1)应为空（实得 %s）",
                 txt ? txt : "(null)");
    if (txt) XFree_System(txt);
    txt = XTextDocument_tableCellText(doc, 0, 1, 0);
    XQ_CHECK_MSG(txt && XStrcmp(txt, "B") == 0, "格(1,0)应为 B（实得 %s）",
                 txt ? txt : "(null)");
    if (txt) XFree_System(txt);
    txt = XTextDocument_tableCellText(doc, 0, 1, 1);
    XQ_CHECK_MSG(txt && XStrcmp(txt, "C") == 0, "格(1,1)应为 C（实得 %s）",
                 txt ? txt : "(null)");
    if (txt) XFree_System(txt);
    bi = XTextDocument_tableCellBlockIndex(doc, 0, 1, 1);
    XQ_CHECK(bi >= 0);
    XQ_CHECK_MSG(bi < 0 || doc->m_blocks[bi].headingLevel == 0,
                 "格 C 的块不得被写进表后标题属性（旧映射错位口径）");
    bi = XTextDocument_blockCount(doc) - 1;
    XQ_CHECK_MSG(bi >= 0 && doc->m_blocks[bi].headingLevel == 1,
                 "表后 <h1> 的标题级应落在 y 的内容块上");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "A\nA\nB\nC\n\nyB"); /* 编辑器侧（无幽灵行）。 */
    XFree_System(plain);
    dplain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(dplain != NULL);
    XQ_EQ_STR(dplain, "A\nA\n\nB\nC\n\nyB"); /* 文档侧多一行幽灵行（容忍）。 */
    XFree_System(dplain);

    /* ② 表后 <ol><li>：列表归属同样落内容块，格块不带列表位。 */
    XTextEdit_setPlainText(te, "AB");
    XTextEdit_setTextCursor(te, 0, 1);
    XTextEdit_insertHtml(te,
                         "<table><tr><td>A</td></tr>"
                         "<tr><td>B</td><td>C</td></tr></table>"
                         "<ol><li>y</li></ol>");
    bi = XTextDocument_tableCellBlockIndex(doc, 0, 1, 1);
    XQ_CHECK(bi >= 0);
    XQ_CHECK_MSG(bi < 0 || !doc->m_blocks[bi].isListItem,
                 "格 C 的块不得被写进表后列表归属");
    bi = XTextDocument_blockCount(doc) - 1;
    XQ_CHECK_MSG(bi >= 0 && doc->m_blocks[bi].isListItem &&
                     doc->m_blocks[bi].isOrdered,
                 "表后 <ol><li> 的列表归属应落在 y 的内容块上");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "A\nA\nB\nC\n\nyB");
    XFree_System(plain);

    XClassDelete((XClass*)te);
}

/* [SP-04b 2026-12-05] insertHtml 片段图片片段 + 资源提供者（矩阵 L4104）。
 *
 * Qt：fromHtml(html, resourceProvider) 的第二参就是目标文档 ⇒ 片段里的
 * `<img src>` 从**目标文档**资源表取像素（qtextdocumentfragment.cpp:
 * 1284-1292；QTextEdit::insertHtml 传 cursor.document()）；图片以
 * ObjectReplacementCharacter 片段落盘（probe18：`x<img>y` ⇒
 * "x\uFFFCy" 单块、图片片段 name 保留）。 */
XQ_TEST(XTextEdit, insertHtmlCopiesFragmentImage)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XImage img;
    char* plain;
    int bi;
    int fi;
    bool found;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XImage_init_ex(&img, 4, 4, XImageFormat_ARGB32);
    XImage_fill(&img, 0xFFFF0000u);
    XTextDocument_addResource(doc, (int)XTDResourceType_ImageResource, "i.png",
                              &img);
    XClassDeinit((XClass*)&img); /* 资源表深拷贝持有；栈对象即时析构。 */

    /* ① 行内图片：probe18「img inline @1」⇒ 1 块 a / IMG / b。 */
    XTextEdit_setPlainText(te, "ab");
    XTextEdit_setTextCursor(te, 0, 1);
    XTextEdit_insertHtml(te, "<img src=\"i.png\" alt=\"AL\" title=\"TI\">");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    found = false;
    for (fi = 0; fi < doc->m_blocks[0].fragmentCount; ++fi) {
        const XTDFragment* f = &doc->m_blocks[0].fragments[fi];
        if (f->image) {
            found = true;
            XQ_CHECK_MSG(XStrcmp(XTextDocument_fragmentImageName(doc, 0, fi),
                                 "i.png") == 0,
                         "图片片段资源名应为 i.png");
            XQ_CHECK_MSG(XStrcmp(
                             XTextDocument_fragmentImageAltText(doc, 0, fi),
                             "AL") == 0,
                         "图片 alt 应带过去（实得 %s）",
                         XTextDocument_fragmentImageAltText(doc, 0, fi));
            XQ_CHECK_MSG(XStrcmp(
                             XTextDocument_fragmentImageTitle(doc, 0, fi),
                             "TI") == 0,
                         "图片 title 应带过去（实得 %s）",
                         XTextDocument_fragmentImageTitle(doc, 0, fi));
        }
    }
    XQ_CHECK_MSG(found, "insertHtml 的 <img> 应落图片片段（不得退化成 alt 文本）");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "a\xEF\xBF\xBC" "b"); /* U+FFFC，probe18 同值。 */
    XFree_System(plain);

    /* ② 单元格内图片：probe18「img in cell」⇒ 4 块 A / IMG / B / B。 */
    XTextEdit_setPlainText(te, "AB");
    XTextEdit_setTextCursor(te, 0, 1);
    XTextEdit_insertHtml(
        te, "<table><tr><td><img src=\"i.png\"></td><td>B</td></tr></table>");
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 4);
    bi = XTextDocument_tableCellBlockIndex(doc, 0, 0, 0);
    XQ_CHECK(bi >= 0);
    found = false;
    if (bi >= 0 && bi < XTextDocument_blockCount(doc)) {
        for (fi = 0; fi < doc->m_blocks[bi].fragmentCount; ++fi) {
            if (doc->m_blocks[bi].fragments[fi].image) found = true;
        }
    }
    XQ_CHECK_MSG(found, "格(0,0)应含图片片段");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "A\n\xEF\xBF\xBC" "\nB\nB");
    XFree_System(plain);

    XClassDelete((XClass*)te);
}

/* ==================== B21 自动项目符号（autoFormatting 真消费） ==========
 *
 * Qt 6.8 原文依据（/home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/widgets）：
 * - qtextedit.h:62-68：AutoFormattingFlag = { AutoBulletList = 0x00000001,
 *   AutoAll = 0xffffffff }（Qt 6 只剩 AutoBulletList 一项）。
 * - qtextedit.cpp:1390-1405：**触发点是块首键入 '-'/'*'**（不是回车）：
 *   cursor.atBlockStart() && (autoFormatting & AutoBulletList) &&
 *   text.size()==1 && (text[0]=='-' || text[0]=='*') && !cursor.currentList()
 *   ⇒ createAutoBulletList() 并 accept 事件（键入的字符**不进正文**）。
 * - qtextedit.cpp:105-119：createAutoBulletList ⇒ ListDisc、列表缩进 =
 *   块缩进+1、块自身缩进归零。
 * - qwidgettextcontrol.cpp:3194-3241：insertParagraphSeparator ⇒ 空块复位
 *   块格式（结束列表），且**格式变化时不插入新块**；非空列表项回车 ⇒
 *   新块继承块格式 ⇒ 续行（列表项序号递增）。
 * 本机 Qt 6.8.0 offscreen 探针（/tmp/qtprobe/probe2.cpp）逐条实测：
 *   A 键入 '-' ⇒ toPlainText()==""、toHtml() 含 `<ul … -qt-list-indent: 1;`
 *     ><li …>`（标记**不进纯文本**）；B 键入 "one" 后正文为 "one"；
 *   C 回车 ⇒ 块数 2、列表项数 2（续行）；E 回车 ⇒ 块数 3（空列表项）；
 *   F 空列表项上再回车 ⇒ 块数**仍为 3**、该块退出列表（列表结束）；
 *   H 普通段落回车 ⇒ 不建列表；J autoFormatting 关 ⇒ '-' 原样进正文。
 */

/** @brief 键事件注入 XTextEdit 的内嵌编辑器（走应用 notify 路径 ⇒ 事件
 *         过滤器参与，与真实聚焦输入同链路：XWidget.c 的按键投递经
 *         XWidget_sendEvent 先跑过滤器）。 */
static void xte_autoBulletKey(XTextEdit* te, int key)
{
    XKeyEvent ke;
    if (!te || !te->m_editor) return;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, key,
                   XKeyboardModifier_NoModifier);
    XCoreApplication_sendEvent((XObject*)te->m_editor, (XEvent*)&ke);
}

/** @brief 逐字符键入（ASCII）。 */
static void xte_autoBulletType(XTextEdit* te, const char* text)
{
    if (!te || !text) return;
    for (; *text; ++text) xte_autoBulletKey(te, (unsigned char)*text);
}

/** @brief 取文档块（借用；blockIndex 越界返回 NULL）。 */
static const XTDBlock* xte_autoBulletBlock(const XTextEdit* te, int bi)
{
    const XTextDocument* doc;
    if (!te || !te->m_textDoc) return NULL;
    doc = te->m_textDoc;
    if (bi < 0 || bi >= doc->m_blockCount) return NULL;
    return &doc->m_blocks[bi];
}

/**
 * @brief      ① 块首键入 '-'/'*' ⇒ 建列表项；键入字符不进正文。
 * @details    Qt 6.8 探针 A/B：键入 '-' 后正文为空、块 0 是列表项
 *             （ListDisc、缩进级 1）；键入 "one" 后正文为 "one" 且块 0
 *             仍是列表项（列表结构在键入中存活 ⇒ 增量镜像生效）。
 */
XQ_TEST(XTextEdit, autoBulletTriggerCreatesListItem)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    const XTDBlock* b;
    char* plain;
    XQ_REQUIRE(te != NULL);

    XTextEdit_setAutoFormatting(te, XTextEditAutoFormatting_AutoBulletList);
    XQ_EQ_I64(XTextEdit_autoFormatting(te),
              (int)XTextEditAutoFormatting_AutoBulletList);

    /* 块首键入 '-' ⇒ 建列表项（Qt：createAutoBulletList）。 */
    xte_autoBulletKey(te, '-');
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, ""); /* 键入的 '-' 被吞掉，不进正文（探针 A）。 */
    XFree_System(plain);

    b = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 1);
    XQ_EQ_I64((int)b->isOrdered, 0);       /* 无序（Qt ListDisc）。 */
    XQ_EQ_I64((int)b->indentLevel, 1);     /* 列表缩进 = 块缩进 + 1。 */
    XQ_EQ_I64(XTextDocument_blockListStyle(te->m_textDoc, 0),
              (int)XTDListStyle_Disc);     /* 实心圆点。 */

    /* 列表格式落到 HTML 导出（Qt 探针 A：`<ul …><li …>`）。 */
    {
        char* html = XTextEdit_toHtml(te);
        XQ_REQUIRE(html != NULL);
        XQ_CHECK_MSG(strstr(html, "<ul") != NULL,
                     "自动项目符号 ⇒ toHtml 含 <ul（Qt 探针 A）");
        XQ_CHECK_MSG(strstr(html, "<li") != NULL,
                     "自动项目符号 ⇒ toHtml 含 <li（Qt 探针 A）");
        XFree_System(html);
    }

    /* 键入正文后列表结构仍在（增量镜像保结构）。 */
    xte_autoBulletType(te, "one");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "one");               /* 探针 B 同值。 */
    XFree_System(plain);
    b = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 1);

    /* 非块首键入 '-' 不建列表（Qt：cursor.atBlockStart() 门）。 */
    XClassDelete((XClass*)te);
    te = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(te != NULL);
    XTextEdit_setAutoFormatting(te, XTextEditAutoFormatting_AutoBulletList);
    xte_autoBulletType(te, "ab");
    xte_autoBulletKey(te, '-');
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "ab-"); /* 原样进正文。 */
    XFree_System(plain);
    b = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 0);

    /* AutoAll（Qt 6.8 只剩 AutoBulletList 一项 ⇒ 与 AutoBulletList 同效）。 */
    XClassDelete((XClass*)te);
    te = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(te != NULL);
    XTextEdit_setAutoFormatting(te, XTextEditAutoFormatting_AutoAll);
    XQ_EQ_I64(XTextEdit_autoFormatting(te),
              (int)XTextEditAutoFormatting_AutoAll);
    xte_autoBulletKey(te, '*');
    b = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 1);      /* '*' 同样触发（Qt 同款）。 */
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "");                  /* 键入的 '*' 不进正文。 */
    XFree_System(plain);

    XClassDelete((XClass*)te);
}

/**
 * @brief      ② 列表项内回车 ⇒ 续行（下一块继承列表格式、序号递增）。
 * @details    Qt 6.8 探针 C/D：回车后块数 2、两个块都是同一列表的项；
 *             探针实测列表项数 1→2 递增（渲染层序号随之递增）。
 *             本层锁：块 1 是列表项、样式与块 0 同、且**不是**新列表
 *             首项（listFresh 清零 ⇒ 序号不回落，探针 E 的 1→2→3）。
 */
XQ_TEST(XTextEdit, autoBulletEnterContinuesList)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    const XTDBlock* b0;
    const XTDBlock* b1;
    char* plain;
    XQ_REQUIRE(te != NULL);

    XTextEdit_setAutoFormatting(te, XTextEditAutoFormatting_AutoBulletList);
    xte_autoBulletKey(te, '-');
    xte_autoBulletType(te, "one");
    xte_autoBulletKey(te, XKey_Return);   /* 列表项内回车 ⇒ 续行。 */
    xte_autoBulletType(te, "two");

    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "one\ntwo");         /* 探针 D 同值（标记不进纯文本）。 */
    XFree_System(plain);

    b0 = xte_autoBulletBlock(te, 0);
    b1 = xte_autoBulletBlock(te, 1);
    XQ_REQUIRE(b0 != NULL);
    XQ_REQUIRE(b1 != NULL);
    XQ_EQ_I64((int)b1->isListItem, 1);    /* 续行块仍是列表项。 */
    XQ_EQ_I64((int)b1->indentLevel, (int)b0->indentLevel);
    XQ_EQ_I64((int)b1->listStyleCode, (int)b0->listStyleCode);
    XQ_EQ_I64((int)b1->listFresh, 0);     /* 续行不是新列表 ⇒ 序号递增。 */
    XQ_EQ_I64((int)b0->listFresh, 1);     /* 首项是新列表首项（序号从 1 起）。 */

    XClassDelete((XClass*)te);
}

/**
 * @brief      ③ 空列表项回车 ⇒ 结束列表（该块退出列表且不插入新块）。
 * @details    Qt 6.8 探针 E/F：空列表项上回车 ⇒ 块数不变、该块不再是
 *             列表项（qwidgettextcontrol.cpp:3194-3241「空块复位块
 *             格式，格式变化则不插新块」）。
 */
XQ_TEST(XTextEdit, autoBulletEmptyLineEndsList)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    const XTDBlock* b;
    char* plain;
    XQ_REQUIRE(te != NULL);

    XTextEdit_setAutoFormatting(te, XTextEditAutoFormatting_AutoBulletList);
    xte_autoBulletKey(te, '-');
    xte_autoBulletType(te, "one");
    xte_autoBulletKey(te, XKey_Return);   /* 续行 ⇒ 块 1（空列表项）。 */
    XQ_EQ_I64(XTextDocument_blockCount(te->m_textDoc), 2);
    b = xte_autoBulletBlock(te, 1);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 1);

    xte_autoBulletKey(te, XKey_Return);   /* 空列表项回车 ⇒ 结束列表。 */
    XQ_EQ_I64(XTextDocument_blockCount(te->m_textDoc), 2); /* 不插新块。 */
    b = xte_autoBulletBlock(te, 1);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 0);     /* 退出列表。 */
    XQ_EQ_I64((int)b->indentLevel, 0);
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "one\n");            /* 正文未变（探针 E/F 同值）。 */
    XFree_System(plain);

    /* 列表结束后再回车 ⇒ 普通新段落（不再续列表）。 */
    xte_autoBulletKey(te, XKey_Return);
    XQ_EQ_I64(XTextDocument_blockCount(te->m_textDoc), 3);
    b = xte_autoBulletBlock(te, 2);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 0);

    XClassDelete((XClass*)te);
}

/**
 * @brief      ④ autoFormatting 关闭（缺省 0）⇒ 行为与改前逐字节一致。
 * @details    关：'-' 原样进正文、回车只插段落、文档无列表项；再开：
 *             同键序产生列表项（开关真消费）。
 */
XQ_TEST(XTextEdit, autoFormattingOffKeepsPlainBehavior)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    const XTDBlock* b;
    char* plain;
    XQ_REQUIRE(te != NULL);

    XQ_EQ_I64(XTextEdit_autoFormatting(te), 0); /* 缺省 0（Qt 同）。 */
    xte_autoBulletKey(te, '-');
    xte_autoBulletType(te, "one");
    xte_autoBulletKey(te, XKey_Return);
    xte_autoBulletType(te, "two");
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "-one\ntwo");        /* '-' 原样进正文。 */
    XFree_System(plain);
    b = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 0);     /* 无列表项。 */

    /* 开 ⇒ 同一键序产生列表项（开关真消费）。 */
    XTextEdit_setAutoFormatting(te, XTextEditAutoFormatting_AutoBulletList);
    XTextEdit_setPlainText(te, "");
    xte_autoBulletKey(te, '-');
    b = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 1);

    /* 关 ⇒ 回落普通行为（列表结构不再续行）。 */
    XTextEdit_setAutoFormatting(te, 0);
    XTextEdit_setPlainText(te, "");
    xte_autoBulletKey(te, '-');
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "-");
    XFree_System(plain);
    b = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 0);

    XClassDelete((XClass*)te);
}

/**
 * @brief      ⑤ Markdown 列表块回车 ⇒ 续行（复用同一列表族）。
 * @details    setMarkdown("- a\n- b") ⇒ 文档两块都是列表项（既有 B5
 *             列表族）、正文纯文本 "a\nb"（标记不进纯文本）；光标落在
 *             第 1 项末尾回车 ⇒ 新建续行块（块 1）继承列表格式 ⇒ 续行
 *             （列表结构在回车中存活 ⇒ 增量镜像保结构）。
 */
XQ_TEST(XTextEdit, autoBulletMarkdownListContinue)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    const XTDBlock* b0;
    const XTDBlock* b1;
    char* plain;
    XQ_REQUIRE(te != NULL);

    XTextEdit_setAutoFormatting(te, XTextEditAutoFormatting_AutoBulletList);
    XTextEdit_setMarkdown(te, "- a\n- b");
    XQ_EQ_I64(XTextDocument_blockCount(te->m_textDoc), 2);
    b0 = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b0 != NULL);
    XQ_EQ_I64((int)b0->isListItem, 1);    /* Markdown 列表项。 */

    /* 光标落到第 1 项末尾，回车 ⇒ 在其后新建续行块（块 1）。 */
    XTextEdit_setTextCursor(te, 0, 1);
    xte_autoBulletKey(te, XKey_Return);
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "a\n\nb");            /* 第 1 项末尾插入段落分隔符。 */
    XFree_System(plain);
    XQ_EQ_I64(XTextDocument_blockCount(te->m_textDoc), 3);
    b1 = xte_autoBulletBlock(te, 1);
    XQ_REQUIRE(b1 != NULL);
    XQ_EQ_I64((int)b1->isListItem, 1);    /* 续行块继承列表格式。 */
    XQ_EQ_I64((int)b1->indentLevel, (int)b0->indentLevel);
    XQ_EQ_I64((int)b1->listFresh, 0);     /* 续行不是新列表 ⇒ 序号递增。 */

    XClassDelete((XClass*)te);
}

/**
 * @brief      ⑥ 【复核 P1】开关本身**不得改写富文本文档**（Qt 纯位写）。
 * @details    Qt 6.8 qtextedit.cpp:2326-2331：`setAutoFormatting` 只有一行
 *             `d->autoFormatting = features;`——**从不碰文档**。
 *             本层改前（复核前）在此调 xte_ensureDocText ⇒ 文档与编辑
 *             缓冲不同文时（setHtml 的剥标签降级缓冲）触发全量重建 ⇒
 *             **列表/标题/粗体等富结构被抹掉**（实测：setHtml
 *             "<ul><li>a</li><li>b</li></ul>" ⇒ 仅调开关后块数 2→1、
 *             toHtml 变 "<p>ab</p>"）。
 *             本用例锁：开关前后文档块数、列表项标志、toHtml 导出**不变**。
 */
XQ_TEST(XTextEdit, autoFormattingSwitchKeepsRichDocument)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    const XTDBlock* b;
    char* html;
    XQ_REQUIRE(te != NULL);

    XTextEdit_setHtml(te, "<ul><li>a</li><li>b</li></ul>");
    XQ_EQ_I64(XTextDocument_blockCount(te->m_textDoc), 2);
    b = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 1);
    html = XTextEdit_toHtml(te);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "<ul") != NULL, "setHtml 后 toHtml 含 <ul");

    /* 仅打开自动项目符号开关 ⇒ 文档不得被改写（Qt：纯位写）。 */
    XTextEdit_setAutoFormatting(te, XTextEditAutoFormatting_AutoBulletList);
    XQ_EQ_I64(XTextDocument_blockCount(te->m_textDoc), 2); /* 块数不变。 */
    b = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 1);                     /* 列表项仍在。 */
    {
        char* html2 = XTextEdit_toHtml(te);
        XQ_REQUIRE(html2 != NULL);
        XQ_CHECK_MSG(strstr(html2, "<ul") != NULL,
                     "开关后 toHtml 仍含 <ul（富结构未被抹除）");
        XQ_CHECK_MSG(strstr(html2, "<li") != NULL,
                     "开关后 toHtml 仍含 <li（富结构未被抹除）");
        /* 开关前后导出**逐字节相同**（复核实测：改前 toHtml 由
           "<ul><li>a</li><li>b</li></ul>" 退化成 "<p>ab</p>"）。 */
        XQ_CHECK_MSG(XStrcmp(html, html2) == 0,
                     "开关前后 toHtml 逐字节相同（复核 P1：不得改写文档）");
        XFree_System(html2);
    }
    XFree_System(html);

    /* 关闭开关同样不得改写文档。 */
    XTextEdit_setAutoFormatting(te, 0);
    XQ_EQ_I64(XTextDocument_blockCount(te->m_textDoc), 2);
    b = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 1);

    XClassDelete((XClass*)te);
}

/**
 * @brief      ⑦ 【复核 P2】文档与缓冲不同文时：按键不得净丢失、文档块
 *             不得被误标。
 * @details    setHtml("<p>a</p><p>b</p>") ⇒ 编辑缓冲是「剥标签降级」文本
 *             （与文档正文不同文）⇒ 缓冲光标位**不是**文档绝对位置。
 *             复核前：键入 '-' 被自动项目符号吞掉（缓冲与文档文本中均
 *             查不到该键 ⇒ 净效果为零），且文档块 0（用户光标并不在的
 *             那一行）被误置为列表项。
 *             本用例锁：键入的 '-' 照常进正文；文档块标志不变。
 */
XQ_TEST(XTextEdit, autoBulletInertWhenBufferAndDocDiffer)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    const XTDBlock* b;
    char* plain;
    XQ_REQUIRE(te != NULL);

    XTextEdit_setAutoFormatting(te, XTextEditAutoFormatting_AutoBulletList);
    /* setHtml：文档正文 "a\nb"，编辑缓冲为剥标签降级文本（不同文）。 */
    XTextEdit_setHtml(te, "<p>a</p><p>b</p>");
    XQ_EQ_I64(XTextDocument_blockCount(te->m_textDoc), 2);

    /* 编辑缓冲首行（空行）键入 '-' ⇒ 不得被吞掉。 */
    xte_autoBulletKey(te, '-');
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strchr(plain, '-') != NULL,
                 "文档与缓冲不同文时 '-' 不得被吞掉（复核 P2）");
    XFree_System(plain);

    /* 文档块不得被误标（列表结构仍由既有富结构承载）。 */
    b = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 0);

    XClassDelete((XClass*)te);
}

/**
 * @brief      ⑧ 文档是编辑缓冲的**过期镜像**时，首次使用即按既有口径
 *             对齐 ⇒ 特性照常可用（不因「开关不动文档」而失效）。
 * @details    复核 P1 根修后，开关本身不再重建文档；此时文档可能仍是
 *             编辑缓冲的过期镜像（m_docRichSource==0，如先键入正文后
 *             才开开关）⇒ 首次使用（键入 '-'）时按既有懒重建口径对齐
 *             一次（导出/预览的可观察结果与懒重建逐字节相同）⇒ 自动
 *             项目符号照常建列表项。
 */
XQ_TEST(XTextEdit, autoBulletAfterPlainTyping)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    const XTDBlock* b;
    char* plain;
    XQ_REQUIRE(te != NULL);

    /* 先键入正文（此刻文档是编辑缓冲的过期镜像）。 */
    xte_autoBulletType(te, "ab");
    XTextEdit_setAutoFormatting(te, XTextEditAutoFormatting_AutoBulletList);
    /* 光标移到行首，键入 '-' ⇒ 建列表项。 */
    XTextEdit_setTextCursor(te, 0, 0);
    xte_autoBulletKey(te, '-');
    b = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 1);
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "ab"); /* '-' 被吞掉（Qt 口径）。 */
    XFree_System(plain);

    XClassDelete((XClass*)te);
}

/**
 * @brief      ⑨ 纯文本文档的编辑态像素不因块视觉 provider 漂移。
 * @details    [B2 2026-12-12] 编辑态块缩进/列表标记由 XTextControl 的
 *             blockVisual provider 提供（XTextEdit 装配，见 XTextEdit.c
 *             的 xte_editBlockVisual）。provider 只在「文档是富结构真源
 *             且行号==块号、该块是列表项」时返回非零；纯文本文档的
 *             provider 输出恒全 0 ⇒ 行起笔 x、折行宽、对齐余量、标记
 *             落笔全部与改前逐像素一致。
 *             锁法：同一纯文本控件在 indentWidth 40→100 前后各抓一幅图，
 *             要求逐像素相等（provider 若误把非列表块当缩进块，两幅图
 *             会因文本左移而不同）；另锁纯文本行首光标 x 仍为行左留白
 *             2px（XPlainTextEdit 的 XPE_TEXT_LEFT 口径）。
 */
XQ_TEST(XTextEdit, editPlainTextPixelsUnaffectedByBlockVisualProvider)
{
    XWidget* host = XWidget_create(NULL, 0);
    XTextEdit* te;
    XTextDocument* doc;
    XImage* before;
    XImage* after;
    XRect cr;
    XFont f;
    XQ_REQUIRE(host != NULL);
    te = XTextEdit_create(host, 0);
    XQ_REQUIRE(te != NULL);
    f = XWidget_font((XWidget*)te);
    XFont_setPixelSize(&f, 24);
    XWidget_setFont((XWidget*)te, &f);
    XClassDeinit((XClass*)&f);
    XWidget_resize((XWidget*)te, 320, 140);
    XWidget_show((XWidget*)te);
    XWidget_clearFocus((XWidget*)te->m_editor); /* 光标不闪，像素比较确定性。 */
    XTextEdit_setPlainText(te, "MMMM");
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    /* 纯文本行首光标 = 行左留白 2px（块缩进 0）。 */
    cr = XPlainTextEdit_cursorRectAt(te->m_editor, 0, 0);
    XQ_CHECK_MSG(cr.x == 2,
                 "纯文本行首光标应在行左留白 2px（实测 x=%d）", cr.x);

    before = XWidget_grab((const XWidget*)te);
    XQ_REQUIRE(before != NULL);
    /* 改 indentWidth：文档无列表项 ⇒ 编辑态不得有任何像素变化。 */
    XTextDocument_setIndentWidth(doc, 100.0);
    XQ_EQ_I64((int)(XTextDocument_indentWidth(doc) + 0.5), 100);
    after = XWidget_grab((const XWidget*)te);
    XQ_REQUIRE(after != NULL);
    XQ_CHECK_MSG(xte_imgPixelEqual(before, after),
                 "纯文本编辑态像素随 indentWidth 漂移（provider 误缩进）");
    XClassDelete((XClass*)after);
    XClassDelete((XClass*)before);

    /* 第二态：富结构真源 + **非列表块**（provider 已激活但输出必须全 0）。
       setHtml 后文档/缓冲同文（"MMMM"），行号==块号守卫通过、块
       isListItem=0 ⇒ 改 indentWidth 仍不得有任何像素变化。 */
    XTextEdit_setHtml(te, "<b>MMMM</b>");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    before = XWidget_grab((const XWidget*)te);
    XQ_REQUIRE(before != NULL);
    XTextDocument_setIndentWidth(doc, 40.0);
    after = XWidget_grab((const XWidget*)te);
    XQ_REQUIRE(after != NULL);
    XQ_CHECK_MSG(xte_imgPixelEqual(before, after),
                 "非列表富文本块像素随 indentWidth 漂移（provider 误缩进）");

    XClassDelete((XClass*)after);
    XClassDelete((XClass*)before);
    XClassDelete((XClass*)host); /* 父子所有权：连带销毁 te。 */
}

/**
 * @brief      ⑩ setIndentWidth 改变编辑态列表缩进像素（层级 × indentWidth）。
 * @details    [B2 2026-12-12] Qt blockIndent = indent 单位数 ×
 *             document->indentWidth()（qtextdocumentlayout.cpp:842-858），
 *             排版左界计入 totalLeftMargin（:3448-3450）。本框架编辑态
 *             由 XTextControl 的 blockVisual provider 兑现：行起笔 x =
 *             块缩进 + 对齐余量，光标/命中/选区同源。
 *             锁法：自动项目符号建层级 1 列表项后，行首光标 x 从
 *             「2 + 40」变到「2 + 100」（indentWidth 40→100）；同时抓图
 *             断言圆点标记整体右移 60px（物理像素按 dpr 折算）。
 */
XQ_TEST(XTextEdit, editListIndentFollowsIndentWidth)
{
    XWidget* host = XWidget_create(NULL, 0);
    XTextEdit* te;
    XTextDocument* doc;
    XImage* shot40;
    XImage* shot100;
    XImage* plainShot;
    XRect r40;
    XRect r100;
    const XTDBlock* b;
    int left40;
    int left100;
    int dpr = 1;
    int imgW;
    int w;
    XQ_REQUIRE(host != NULL);
    te = XTextEdit_create(host, 0);
    XQ_REQUIRE(te != NULL);
    {
        XFont f = XWidget_font((XWidget*)te);
        XFont_setPixelSize(&f, 24);
        XWidget_setFont((XWidget*)te, &f);
        XClassDeinit((XClass*)&f);
    }
    XWidget_resize((XWidget*)te, 400, 200);
    XWidget_show((XWidget*)te);
    XWidget_clearFocus((XWidget*)te->m_editor); /* 光标不闪，标记带只含圆点。 */
    /* [B2] 无列表基线帧：后续用差图定位标记，背景/边框/光标在基线中同样存在。 */
    plainShot = XWidget_grab((const XWidget*)te->m_editor);
    XQ_REQUIRE(plainShot != NULL);

    /* 自动项目符号建列表项（层级 1、ListDisc；空正文）。 */
    XTextEdit_setAutoFormatting(te, XTextEditAutoFormatting_AutoBulletList);
    xte_autoBulletKey(te, '-');
    b = xte_autoBulletBlock(te, 0);
    XQ_REQUIRE(b != NULL);
    XQ_EQ_I64((int)b->isListItem, 1);
    XQ_EQ_I64((int)b->indentLevel, 1);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64((int)(XTextDocument_indentWidth(doc) + 0.5), 40);

    /* 行首光标 = 2（行左留白）+ 1 × 40。 */
    r40 = XPlainTextEdit_cursorRectAt(te->m_editor, 0, 0);
    XQ_CHECK_MSG(r40.x == 2 + 40,
                 "层级 1 列表项行首光标应为 2+40（实测 x=%d）", r40.x);
    shot40 = XWidget_grab((const XWidget*)te->m_editor);
    XQ_REQUIRE(shot40 != NULL);
    w = XWidget_width((XWidget*)te->m_editor);
    imgW = XImage_width(shot40);
    if (w > 0 && imgW >= w) dpr = (imgW + w - 1) / w;
    /* 圆点画在正文左侧（正文为空 ⇒ 该带内只有标记）；带坐标按 dpr 折算。 */
    left40 = xte_imgDiffLeftInBand(plainShot, shot40, 0, r40.x * dpr,
                                   0, (r40.height + 1) * dpr);
    XQ_CHECK_MSG(left40 > 0, "层级 1 列表项应绘制圆点标记（left=%d）",
                 left40);

    /* indentWidth 40→100：光标与圆点都应右移 60px。 */
    XTextDocument_setIndentWidth(doc, 100.0);
    r100 = XPlainTextEdit_cursorRectAt(te->m_editor, 0, 0);
    XQ_CHECK_MSG(r100.x == 2 + 100,
                 "indentWidth 100 时行首光标应为 2+100（实测 x=%d）",
                 r100.x);
    shot100 = XWidget_grab((const XWidget*)te->m_editor);
    XQ_REQUIRE(shot100 != NULL);
    left100 = xte_imgDiffLeftInBand(plainShot, shot100, 0, r100.x * dpr,
                                    0, (r100.height + 1) * dpr);
    XQ_CHECK_MSG(left100 > 0, "改宽后圆点仍应绘制（left=%d）", left100);
    XQ_CHECK_MSG(left100 - left40 == 60 * dpr,
                 "列表缩进应随 indentWidth 位移 60px（实测 %d，dpr=%d）",
                 left100 - left40, dpr);

    XClassDelete((XClass*)plainShot);
    XClassDelete((XClass*)shot100);
    XClassDelete((XClass*)shot40);
    XClassDelete((XClass*)host);
}

/**
 * @brief      ⑪ AutoBulletList 键 '-' 后编辑态出现标记（空列表项回车消失）。
 * @details    [B2 2026-12-12] 锁「编辑态可见性」而不是只锁文档结构：
 *             - 空文档键入 '-' ⇒ 字符被吞（toPlainText()==""），文档块变
 *               ListDisc/层级 1（qtextedit.cpp:1390-1405 触发、
 *               :105-119 createAutoBulletList）；
 *             - 编辑态抓图在正文左侧出现圆点（Qt 编辑态由 drawListItem
 *               绘制，qtextdocumentlayout.cpp:2098-2235；本框架经
 *               XTextControl blockVisual provider 同拍兑现）；
 *             - 空列表项回车 ⇒ 块格式复位、不插新块
 *               （qwidgettextcontrol.cpp:3194-3241）⇒ 圆点在编辑态消失。
 *             纯文本层无标记（Qt 同：标记是绘制面不是字符），本用例的
 *             圆点像素与 toPlainText 空串同时成立才是「编辑态可见」。
 */
XQ_TEST(XTextEdit, editAutoBulletMarkerVisible)
{
    XWidget* host = XWidget_create(NULL, 0);
    XTextEdit* te;
    XImage* plainShot;
    XImage* bulletShot;
    XImage* endedShot;
    XRect cr;
    char* plain;
    int inkPlain;
    int inkBullet;
    int inkEnded;
    int dpr = 1;
    int imgW;
    int w;
    XQ_REQUIRE(host != NULL);
    te = XTextEdit_create(host, 0);
    XQ_REQUIRE(te != NULL);
    {
        XFont f = XWidget_font((XWidget*)te);
        XFont_setPixelSize(&f, 24);
        XWidget_setFont((XWidget*)te, &f);
        XClassDeinit((XClass*)&f);
    }
    XWidget_resize((XWidget*)te, 320, 140);
    XWidget_show((XWidget*)te);
    XWidget_clearFocus((XWidget*)te->m_editor); /* 光标不闪，基态无墨迹。 */
    XTextEdit_setAutoFormatting(te, XTextEditAutoFormatting_AutoBulletList);

    /* 基态：空文档、无标记、无正文。 */
    plainShot = XWidget_grab((const XWidget*)te->m_editor);
    XQ_REQUIRE(plainShot != NULL);
    w = XWidget_width((XWidget*)te->m_editor);
    imgW = XImage_width(plainShot);
    if (w > 0 && imgW >= w) dpr = (imgW + w - 1) / w;
    cr = XPlainTextEdit_cursorRectAt(te->m_editor, 0, 0);
    inkPlain = xte_imgDiffLeftInBand(plainShot, plainShot, 0, cr.x * dpr,
                                     0, (cr.height + 1) * dpr);
    XQ_CHECK_MSG(inkPlain < 0,
                 "空文档编辑态正文左侧不应有墨迹（left=%d）", inkPlain);

    /* 块首键入 '-' ⇒ 列表项 + 编辑态圆点（字符不进正文）。 */
    xte_autoBulletKey(te, '-');
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "");
    XFree_System(plain);
    bulletShot = XWidget_grab((const XWidget*)te->m_editor);
    XQ_REQUIRE(bulletShot != NULL);
    cr = XPlainTextEdit_cursorRectAt(te->m_editor, 0, 0);
    inkBullet = xte_imgDiffLeftInBand(plainShot, bulletShot, 0, cr.x * dpr,
                                      0, (cr.height + 1) * dpr);
    XQ_CHECK_MSG(inkBullet >= 2 * dpr && inkBullet < cr.x * dpr,
                 "列表项正文左侧应出现圆点标记（left=%d，正文起笔=%d，dpr=%d）",
                 inkBullet, cr.x, dpr);

    /* 空列表项回车 ⇒ 结束列表（不插块）⇒ 编辑态圆点随之消失。 */
    xte_autoBulletKey(te, XKey_Return);
    plain = xte_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "");
    XFree_System(plain);
    endedShot = XWidget_grab((const XWidget*)te->m_editor);
    XQ_REQUIRE(endedShot != NULL);
    cr = XPlainTextEdit_cursorRectAt(te->m_editor, 0, 0);
    inkEnded = xte_imgDiffLeftInBand(plainShot, endedShot, 0, cr.x * dpr,
                                     0, (cr.height + 1) * dpr);
    XQ_CHECK_MSG(inkEnded < 0,
                 "结束列表后编辑态圆点应消失（left=%d）", inkEnded);

    XClassDelete((XClass*)endedShot);
    XClassDelete((XClass*)bulletShot);
    XClassDelete((XClass*)plainShot);
    XClassDelete((XClass*)host);
}

/**
 * @brief      zoomIn/zoomOut 的零值/负值/越界口径（Qt 口径）。
 * @details    对标 Qt QTextEdit::zoomInF（qtextedit.cpp:2418-2428）：
 *             `if (range == 0) return; newSize = pointSizeF + range;
 *             if (newSize <= 0) return;` ⇒ ① range=0 **不动**；② 负值照加
 *             （zoomIn(-2) 是**缩小**）；③ 结果 ≤0 ⇒ **整体不动**。
 *             此前本库把 range≤0 一律当 1 ⇒ zoomIn(0) 反而放大 1pt、
 *             zoomIn(-5) 也放大（与 Qt 相反）。
 */
XQ_TEST(XTextEdit, zoomSemanticsMatchQt)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    double base;
    XQ_REQUIRE(te != NULL);
    base = XTextEdit_fontPointSize(te);
    if (base <= 0.0) base = 10.0;

    /* range=0 ⇒ 不动。 */
    XTextEdit_zoomIn(te, 0);
    XQ_CHECK(XTextEdit_fontPointSize(te) == base);

    /* 负值 ⇒ 缩小（Qt：pointSizeF + range）。 */
    XTextEdit_zoomIn(te, -2);
    XQ_CHECK(XTextEdit_fontPointSize(te) == base - 2.0);

    /* 正值 ⇒ 放大。 */
    XTextEdit_zoomIn(te, 3);
    XQ_CHECK(XTextEdit_fontPointSize(te) == base + 1.0);

    /* 减到 ≤0 ⇒ 整体不动（保持原值）。 */
    XTextEdit_zoomOut(te, 1000);
    XQ_CHECK(XTextEdit_fontPointSize(te) == base + 1.0);

    XClassDelete((XClass*)te);
}

/**
 * @brief      zoomIn/zoomOut 无上沿钳（Qt 口径）。
 * @details    对标 Qt QTextEdit::zoomInF（qtextedit.cpp:2418-2428）：全函数
 *             只有 `if (range == 0.f) return;` 与 `if (newSize <= 0) return;`
 *             两个出口，newSize 直落 `f.setPointSizeF(newSize); setFont(f);`
 *             ——**上沿无上限**；同文件 setFontPointSize（XTextEdit.c:4277）
 *             也只拒非正、不钳上沿。此前本库在 zoomIn/zoomOut 各挂
 *             「>100 钳 100」：setFontPointSize(150) 后 zoomOut(1) 得 100pt
 *             而 Qt 得 149pt（未登记分歧）。〔2026-12-10 审计订正〕删钳，
 *             本用例锁上沿语义（旧钳行为下两条上沿断言必红）。
 */
XQ_TEST(XTextEdit, zoomNoUpperClampMatchQt)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(te != NULL);

    /* 铺 150pt 基础（setFontPointSize 本身无上沿）。 */
    XTextEdit_setFontPointSize(te, 150.0);
    XQ_CHECK(XTextEdit_fontPointSize(te) == 150.0);

    /* 上沿：zoomOut(1) 必须 149pt（旧行为钳 100pt，此断言杀之）。 */
    XTextEdit_zoomOut(te, 1);
    XQ_CHECK(XTextEdit_fontPointSize(te) == 149.0);

    /* 同基点 zoomIn(1) 必须 151pt（旧行为钳 100pt，此断言杀之）。 */
    XTextEdit_setFontPointSize(te, 150.0);
    XTextEdit_zoomIn(te, 1);
    XQ_CHECK(XTextEdit_fontPointSize(te) == 151.0);

    /* 下沿语义不随本改动变化：减到 ≤0 整体不动（保持 151pt）。 */
    XTextEdit_zoomOut(te, 1000);
    XQ_CHECK(XTextEdit_fontPointSize(te) == 151.0);

    XClassDelete((XClass*)te);
}

#endif /* XTEXTDOCUMENT_ON */

/* ==================== loadResource 虚槽（2026-11-21 开放） ================ */

/* 派生富文本编辑器：重载 loadResource 虚槽（对标 Qt
 * `Q_INVOKABLE virtual QVariant loadResource(int, const QUrl&)`，
 * qtextedit.h:145）。〔2026-11-21 开放〕此前该入口是普通函数、不在虚表
 * ⇒ 派生编辑器无法提供自己的资源来源（矩阵 §2「能力面缺口」）。 */
XCLASS_DEFINE_BEGING(XQResourceTextEdit)
XCLASS_DEFINE_EXTEND_END(XQResourceTextEdit, XTextEdit)

typedef struct XQResourceTextEdit
{
    XTextEdit m_base;
} XQResourceTextEdit;

/** @brief 派生实现被调次数（证明分派真的落到派生实现）。 */
static int g_xqResCalls;
/** @brief 派生实现是否回落父类口径（true ⇒ 走 XClass_Parent）。 */
static bool g_xqResFallback;

static XVariant* xqResourceTextEdit_loadResource(XTextEdit* self, int type,
                                                  const char* name)
{
    (void)type;
    (void)name;
    ++g_xqResCalls;
    if (g_xqResFallback) {
        /* 父类回落：XClass_Parent 查**基类虚表槽**（不经对象虚表）。 */
        return XClass_Parent(XTextEdit, EXTextEdit_LoadResource,
                             XVariant* (*)(XTextEdit*, int, const char*))(
                                 self, type, name);
    }
    return XString_toVariant_utf8("xq-resource");
}

static void xqResourceTextEdit_deinit(XQResourceTextEdit* self)
{
    if (!self) return;
    XClass_Parent(XTextEdit, EXClass_Deinit,
                  void (*)(XTextEdit*))(&self->m_base);
}

/* 命名必须与 XClassSetVtable(XQResourceTextEdit) 展开的符号逐字一致。 */
static XVtable* XQResourceTextEdit_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQResourceTextEdit)
    XVTABLE_INHERIT_XCLASS(XTextEdit);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqResourceTextEdit_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXTextEdit_LoadResource,
                             xqResourceTextEdit_loadResource);
    return XVTABLE_DEFAULT;
}

static void xqResourceTextEdit_init(XQResourceTextEdit* self)
{
    if (!self) return;
    XTextEdit_init(&self->m_base, NULL, 0);
    XClassSetVtable(self, XQResourceTextEdit);
}

/**
 * @brief      loadResource 是**虚槽**（派生编辑器可覆写）且缺省口径不变。
 * @details    对标 Qt `virtual QVariant loadResource(int, const QUrl&)`
 *             （qtextedit.h:145；Qt 缺省恒返回无效 QVariant，
 *             qtextedit.cpp:1481-1487）：
 *             - 基类缺省：恒返回 NULL（等价无效 QVariant；平铺模型未建资源
 *               体系，资源不参与富文本布局）；
 *             - 派生覆写后经 `XTextEdit_loadResource` 分派**生效**（返回值
 *               与副作用可观测）。
 * @note       〔2026-11-21 开放〕本用例锁住「槽已注册 + 覆写生效 +
 *               父类回落可用 + 缺省不变」四件事。
 */
XQ_TEST(XTextEdit, loadResourceIsVirtual)
{
    XTextEdit* base = XTextEdit_create(NULL, 0);
    XQResourceTextEdit derived;
    XVariant* res;
    XQ_REQUIRE(base != NULL);

    /* ① 槽已注册（能力面：派生可覆写）。 */
    XQ_CHECK(XClassGetVirtualFunc(base, EXTextEdit_LoadResource,
                                  XVariant*) != NULL);
    /* ② 基类缺省口径不变：恒 NULL（等价 Qt 的无效 QVariant）。 */
    XQ_CHECK(XTextEdit_loadResource(base, 0, "res") == NULL);

    /* ③ 派生覆写经公开入口分派生效：返回自己的资源变体 + 计数递增。 */
    xqResourceTextEdit_init(&derived);
    g_xqResCalls = 0;
    g_xqResFallback = false;
    res = XTextEdit_loadResource(&derived.m_base, 0, "res");
    XQ_CHECK(res != NULL);
    XQ_EQ_I64(g_xqResCalls, 1);
    if (res) {
        const XString* text = XString_fromVariant_const(res);
        XQ_CHECK(text != NULL);
        if (text) XQ_EQ_STR(XString_toUtf8(text), "xq-resource");
        XClassDelete((XClass*)res);
    }

    /* ④ 父类回落可用：派生槽内 XClass_Parent 回到基类缺省（恒 NULL）。 */
    g_xqResFallback = true;
    res = XTextEdit_loadResource(&derived.m_base, 0, "res");
    XQ_EQ_I64(g_xqResCalls, 2);
    XQ_CHECK(res == NULL);
    if (res) XClassDelete((XClass*)res);
    XClassDeinit((XClass*)&derived);

    XClassDelete((XClass*)base);
}

/* ==================== 第七波 SHELL：控制器层精确命中/带位置菜单 ====================
 * Qt 依据：QPlainTextEdit::anchorAt 走 hitTest(ExactHit)（qplaintextedit.cpp:
 * 1377-1390）；QWidgetTextControl::createStandardContextMenu(pos) 用
 * anchorAt(pos) 决定位置敏感动作（qwidgettextcontrol.cpp:2314-2325）。 */

XQ_TEST(XTextControl, anchorAtExactVsFuzzy)
{
    XTextControl* ctl = XTextControl_create();
    XString* href;
    XRect r;
    XPoint pt;
    XQ_REQUIRE(ctl != NULL);

    XTextControl_setPlainText(ctl, "head");
    XTextControl_appendHtml(ctl, "<a href=\"http://example.com\">link</a>");
    r = XTextControl_cursorRectAt(ctl, 5); /* 锚点 [5,9) 起点。 */
    XQ_REQUIRE(r.height > 0);

    /* 落在首字形内：两口都返回 href。 */
    pt.x = r.x + 1;
    pt.y = r.y + r.height / 2;
    href = XTextControl_anchorAtExact(ctl, &pt);
    XQ_REQUIRE(href != NULL);
    XQ_EQ_STR(XString_toUtf8(href), "http://example.com");
    XClassDelete((XClass*)href);

    /* 文本左侧（x<0）：ExactHit 未命中 -> 空串；FuzzyHit 钳位到起点 ->
       href。这条杀死「ExactHit 只是转发 FuzzyHit」的假实现。 */
    pt.x = -1;
    href = XTextControl_anchorAtExact(ctl, &pt);
    XQ_REQUIRE(href != NULL);
    XQ_CHECK_MSG(XString_toUtf8(href) == NULL || XString_toUtf8(href)[0] == '\0',
                 "ExactHit 文本左侧应返回空串");
    XClassDelete((XClass*)href);
    href = XTextControl_anchorAt(ctl, &pt);
    XQ_REQUIRE(href != NULL);
    XQ_EQ_STR(XString_toUtf8(href), "http://example.com");
    XClassDelete((XClass*)href);

    /* NULL 入参两口都返回空串。 */
    href = XTextControl_anchorAtExact(ctl, NULL);
    XQ_REQUIRE(href != NULL);
    XQ_CHECK(XString_toUtf8(href) == NULL || XString_toUtf8(href)[0] == '\0');
    XClassDelete((XClass*)href);
    href = XTextControl_anchorAtExact(NULL, &pt);
    XQ_REQUIRE(href != NULL);
    XQ_CHECK(XString_toUtf8(href) == NULL || XString_toUtf8(href)[0] == '\0');
    XClassDelete((XClass*)href);

    XClassDelete((XClass*)ctl);
}

/* ==================== 第八波 TEXT 差距回归锁：XTextEdit 指定行列光标矩形 ====
 * Qt 原文：qtextedit.h:152 `QRect cursorRect(const QTextCursor &cursor) const`、
 *          qtextedit.cpp:1992-2005（NULL cursor -> 空矩形，按 cursor 取矩形
 *          再 translate(-horizontalOffset, -verticalOffset)）。
 * XTextEdit 原只有无参版 XTextEdit_cursorRect，无法查指定行列；本锁调用
 * XTextEdit_cursorRectAt，断言它按 (line,col) 取值而非当前光标、与"设当前
 * 光标到同一行列再读无参版"逐项一致、越界/NULL 返回零矩形、滚动平移同口径。 */

XQ_TEST(XTextEdit, cursorRectAtDelegatesPosition)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XPlainTextEdit* pte;
    XScrollBar* vsb;
    XRect rAt;
    XRect rCur;
    XRect z;
    int yBefore;
    XQ_REQUIRE(te != NULL);
    pte = te->m_editor;
    XQ_REQUIRE(pte != NULL);

    XTextEdit_setPlainText(te, "alpha\nbeta\ngamma");
    /* 当前光标停在 line 2：带位置版必须按 (line,col) 取值、不得读当前光标。 */
    XTextEdit_setTextCursor(te, 2, 0);
    rCur = XTextEdit_cursorRect(te);
    rAt = XTextEdit_cursorRectAt(te, 1, 2);
    XQ_CHECK_MSG(rAt.width > 0 && rAt.height > 0,
                 "指定位置光标矩形应有正宽高（w=%d h=%d）",
                 rAt.width, rAt.height);
    XQ_CHECK_MSG(!(rAt.x == rCur.x && rAt.y == rCur.y),
                 "带位置版不得返回当前光标矩形（(%d,%d) vs (%d,%d)）",
                 rAt.x, rAt.y, rCur.x, rCur.y);
    yBefore = rAt.y;

    /* 与「把当前光标设到同一 (line,col) 后读无参版」逐项一致（委托同一口径）。 */
    XTextEdit_setTextCursor(te, 1, 2);
    rCur = XTextEdit_cursorRect(te);
    XQ_EQ_I64(rAt.x, rCur.x);
    XQ_EQ_I64(rAt.y, rCur.y);
    XQ_EQ_I64(rAt.width, rCur.width);
    XQ_EQ_I64(rAt.height, rCur.height);

    /* 越界 / NULL 返回零矩形（不伪装成文首光标）。 */
    z = XTextEdit_cursorRectAt(te, -1, 0);
    XQ_CHECK(z.x == 0 && z.y == 0 && z.width == 0 && z.height == 0);
    z = XTextEdit_cursorRectAt(te, 99, 0);
    XQ_CHECK(z.x == 0 && z.y == 0 && z.width == 0 && z.height == 0);
    z = XTextEdit_cursorRectAt(NULL, 0, 0);
    XQ_CHECK(z.x == 0 && z.y == 0 && z.width == 0 && z.height == 0);

    /* 视口平移与无参版同口径：滚动值扣在输出 y 上（编辑器常驻 (0,0)，
       故读内嵌编辑器滚动条与读本层结果一致）。 */
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)pte);
    XQ_REQUIRE(vsb != NULL);
    XScrollBar_setRange(vsb, 0, 10000);
    XScrollBar_setValue(vsb, 40);
    rAt = XTextEdit_cursorRectAt(te, 1, 2);
    XQ_EQ_I64(rAt.y, yBefore - 40);
    XClassDelete((XClass*)te);
}

#if XMENU_ON
/** @brief 按文案子串定位菜单动作（XString_toUtf8 空串返回 NULL）。 */
static XAction* xq_ctlMenuAction(const XMenu* menu, const char* needle)
{
    const XVector* v;
    size_t i;
    size_t n;
    if (!menu) return NULL;
    v = XMenu_actions(menu);
    n = v ? XVector_size_base((const XContainer*)v) : 0;
    for (i = 0; i < n; ++i) {
        XAction* a = *(XAction**)XVector_at_base(v, (int64_t)i);
        const XString* s = a ? XAction_text_const(a) : NULL;
        const char* t = s ? XString_toUtf8(s) : NULL;
        if (t && strstr(t, needle)) return a;
    }
    return NULL;
}

XQ_TEST(XTextControl, createStandardContextMenuAtPosition)
{
    XTextControl* ctl = XTextControl_create();
    XTextControl* linkCtl = XTextControl_create();
    XMenu* menu;
    XAction* copy;
    XRect r;
    XPoint pt;
    XQ_REQUIRE(ctl != NULL && linkCtl != NULL);

    XTextControl_setPlainText(ctl, "alpha\nbeta\ngamma");
    XTextControl_setTextCursor(ctl, 10, 6, false); /* 选区 [6,10) = beta。 */

    /* 无参版：按全局选区，复制可用。 */
    menu = XTextControl_createStandardContextMenu(ctl);
    XQ_REQUIRE(menu != NULL);
    copy = xq_ctlMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK(XAction_isEnabled(copy));
    XClassDelete((XClass*)menu);

    /* 带位置：选区内 (9) -> 复制可用；选区外 (2) -> 复制灰化。
       后一条杀死「忽略 contentPos 直接建无参菜单」的旧行为。 */
    r = XTextControl_cursorRectAt(ctl, 9);
    pt.x = r.x + 1;
    pt.y = r.y + r.height / 2;
    menu = XTextControl_createStandardContextMenuAt(ctl, &pt);
    XQ_REQUIRE(menu != NULL);
    copy = xq_ctlMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK_MSG(XAction_isEnabled(copy), "选区内 -> 复制可用");
    XClassDelete((XClass*)menu);

    r = XTextControl_cursorRectAt(ctl, 2);
    pt.x = r.x + 1;
    pt.y = r.y + r.height / 2;
    menu = XTextControl_createStandardContextMenuAt(ctl, &pt);
    XQ_REQUIRE(menu != NULL);
    copy = xq_ctlMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK_MSG(!XAction_isEnabled(copy), "选区外 -> 复制灰化");
    XClassDelete((XClass*)menu);

    /* NULL 位置退回无参版语义。 */
    menu = XTextControl_createStandardContextMenuAt(ctl, NULL);
    XQ_REQUIRE(menu != NULL);
    copy = xq_ctlMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK(XAction_isEnabled(copy));
    XClassDelete((XClass*)menu);

    /* 无选区但位置命中锚点：映射 Qt 的「复制链接地址」-> 复制可用；
       无参版此刻复制灰化。这条锁定锚点状态参与位置敏感判定。 */
    XTextControl_setPlainText(linkCtl, "head");
    XTextControl_appendHtml(linkCtl, "<a href=\"http://example.com\">link</a>");
    r = XTextControl_cursorRectAt(linkCtl, 6); /* 锚点内第二个字形。 */
    pt.x = r.x + 1;
    pt.y = r.y + r.height / 2;
    menu = XTextControl_createStandardContextMenu(linkCtl);
    XQ_REQUIRE(menu != NULL);
    copy = xq_ctlMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK(!XAction_isEnabled(copy));
    XClassDelete((XClass*)menu);
    menu = XTextControl_createStandardContextMenuAt(linkCtl, &pt);
    XQ_REQUIRE(menu != NULL);
    copy = xq_ctlMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK_MSG(XAction_isEnabled(copy), "锚点处 -> 复制（链接）可用");
    XClassDelete((XClass*)menu);

    XQ_CHECK(XTextControl_createStandardContextMenuAt(NULL, &pt) == NULL);
    XClassDelete((XClass*)linkCtl);
    XClassDelete((XClass*)ctl);
}

/* ==================== 第八波 TEXT 差距回归锁：XTextEdit 带位置右键菜单 ====
 * Qt 原文：qtextedit.h:147-148（无参 / const QPoint& 两版）、
 *          qtextedit.cpp:1956-1976（无参版 QPointF() 不带位置；带位置版
 *          position 传 control，据点击处启用位置敏感动作）。
 * XTextEdit 原只有无参版 XTextEdit_createStandardContextMenu，无法按点击点
 * 灰化选区动作；本锁调用 XTextEdit_createStandardContextMenu_2，断言选区内
 * 复制可用、选区外复制灰化（杀死「忽略位置」旧行为），并验 NULL 退回无参版。 */

XQ_TEST(XTextEdit, standardContextMenuAtUsesClickPosition)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XMenu* menu;
    XAction* copy;
    XRect r;
    XPoint pt;
    XQ_REQUIRE(te != NULL);
    XQ_REQUIRE(te->m_editor != NULL);
    XQ_REQUIRE(te->m_editor->m_control != NULL);

    XTextEdit_setPlainText(te, "alpha\nbeta\ngamma");
    /* 选区 [6,10) = "beta"（控制器签名 (position, anchor, ...)）。 */
    XTextControl_setTextCursor(te->m_editor->m_control, 10, 6, false);

    /* 无参版：全局有选区 ⇒ 复制可用（旧路径保持不变）。 */
    menu = XTextEdit_createStandardContextMenu(te);
    XQ_REQUIRE(menu != NULL);
    copy = xq_ctlMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK(XAction_isEnabled(copy));
    XClassDelete((XClass*)menu);

    /* 带位置：点在选区内 (1,3) -> 绝对 9 ⇒ 复制可用。
       XTextEdit_cursorRectAt 的 x 含行左留白 2px，+1 落入该字形。 */
    r = XTextEdit_cursorRectAt(te, 1, 3);
    pt.x = r.x + 1;
    pt.y = r.y + r.height / 2;
    menu = XTextEdit_createStandardContextMenu_2(te, &pt);
    XQ_REQUIRE(menu != NULL);
    copy = xq_ctlMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK_MSG(XAction_isEnabled(copy), "选区内右键 -> 复制应可用");
    XClassDelete((XClass*)menu);

    /* 带位置：点在选区外 (0,2) -> 绝对 2 ⇒ 复制灰化。这条杀死「XTextEdit
       无带位置入口 / 忽略位置直接转发无参版」的旧行为（那时复制仍启用）。 */
    r = XTextEdit_cursorRectAt(te, 0, 2);
    pt.x = r.x + 1;
    pt.y = r.y + r.height / 2;
    menu = XTextEdit_createStandardContextMenu_2(te, &pt);
    XQ_REQUIRE(menu != NULL);
    copy = xq_ctlMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK_MSG(!XAction_isEnabled(copy), "选区外右键 -> 复制应灰化");
    XClassDelete((XClass*)menu);

    /* NULL 位置退回无参版语义（仍有选区 ⇒ 复制可用）；NULL 控件返回 NULL。 */
    menu = XTextEdit_createStandardContextMenu_2(te, NULL);
    XQ_REQUIRE(menu != NULL);
    copy = xq_ctlMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK(XAction_isEnabled(copy));
    XClassDelete((XClass*)menu);
    XQ_CHECK(XTextEdit_createStandardContextMenu_2(NULL, &pt) == NULL);
    XClassDelete((XClass*)te);
}
#endif /* XMENU_ON */

#endif /* XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON && XTEXTEDIT_ON */
