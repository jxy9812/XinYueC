/**
 * @file       XTextFormatOverlayAlignTest.c
 * @brief      XTextEdit 编辑态逐片段格式（族/号覆盖段）× Qt 6.8 对齐契约测试
 *             （SP-02 2026-12-05）。
 * @details    对齐依据（Qt 6.8.3 原文）：
 *             - QTextEdit::setFontFamily/setFontPointSize（qtextedit.cpp:
 *               860-881）走 QWidgetTextControl::mergeCurrentCharFormat
 *               （qwidgettextcontrol.cpp:3082-3087）→ QTextCursor::
 *               mergeCharFormat 的空选区分支**只写 cursor.charFormat**
 *               （qtextcursor.cpp:1916-1929）⇒ 既有字符格式/渲染不动；
 *             - 后续 QTextCursor::insertText 全量取 cursor.charFormat()
 *               （qtextcursor.cpp:1385-1390）⇒ 键入字符带新族/号并按其
 *               渲染（逐行片段格式参与 QTextLayout 度量/绘制，qtextlayout
 *               .cpp 的 advance/绘制同源）。
 *             本库承载：编辑态可见文本由内嵌纯文本控制器绘制；SP-02 新增
 *             按文档绝对字节区间的族/号覆盖段（XTextControlFormatSpan），
 *             仅记录 xtc_editInsert 的当前插入格式，绘制/度量/命中按段切分
 *             字体；行高/折行不随段变（单行盒，有界子集——字号大于行盒时
 *             字形被行带裁剪，与 Qt 自动增高行盒不同）。
 *             本套用例锁五件事：
 *             ① 无选区 setFontFamily/setFontPointSize 后键入字符的片段
 *                （镜像文档 fragment）与编辑态格式段都带新格式，既有文本
 *                的度量/片段不变；
 *             ② 编辑区**离屏绘制**确实按新格式（键入字符墨迹右缘变宽）；
 *             ③ 撤销后格式段回退（文本与段一并撤销）；
 *             ④ 删除/替换时格式段随文本平移/裁剪（选区删首字节后剩余
 *                字符仍在段内、区间收缩）；
 *             ⑤ 既有段**之前/内部**插入时格式段平移/切分（xtc_rawInsert →
 *                xtc_formatSpansShiftInsert）：段前插基格式文本段整体后移；
 *                段内插基格式文本切为左右两段（新区不继承旧格式）；段表
 *                达容量后切分触发扩容（8 段 → 9 段，ASan 下锁越界写）。
 *             [B6 2026-12-07 属性面扩到全部可见字符属性] 追加锁六件事：
 *             ⑥ 设前景色/背景色后键入的字符按新色绘制（离屏像素：
 *                彩色墨迹 > 0 且基线与无段版为 0）；
 *             ⑦ 删除线/上划线按段绘制（空格无字形时仅线有墨；两线的
 *                墨行 y 可辨：上划线高于删除线）；
 *             ⑧ 撤销/重做与删除撤销两链路回退的段摘要**含新属性**
 *                （快照逐字段携带）；
 *             ⑨ 段表平移/切分/裁剪/合并对新属性同样处理（切分右半保留、
 *                段前插入后移保留、删段首收缩保留、相邻同格式合并；
 *                **合并判据逐字段**——前景值/前景 has 位/背景 has 位/
 *                背景值/删除线/上划线各一种「仅该字段不同」都不得合并）；
 *             ⑩ 前景/背景色段记录到格式段查询结果（has 位 + ARGB）；
 *             ⑪ 删除线/上划线记录的显式开三态与未设项不编造。
 *             C99；对象用完即释放（运行器 --leak-tolerance=0）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XTEXTDOCUMENT_ON

#include "XTextEdit.h"
#include "XTextDocument.h"
#include "XTextCursor.h"
#include "XTextFormat.h"
#include "XTextControl.h"
#include "XPlainTextEdit.h"
#include "XWidget.h"
#include "XFont.h"
#include "XImage.h"
#include "XPainter.h"
#include "XMemory.h"

#include <string.h>

/** @brief 内嵌控制器（用例唯一操作对象）。 */
static XTextControl* xfo_ctl(const XTextEdit* te)
{
    return (te && te->m_editor) ? te->m_editor->m_control : NULL;
}

/** @brief 控制器基字体的区间像素宽（既有文本"不受影响"的基线）。 */
static int xfo_baseWidth(XTextControl* ctl, const char* text, int from, int to)
{
    XFont font;
    int w;
    XTextControl_font(ctl, &font);
    w = XPainter_textWidthRange(&font, text, from, to);
    XClassDeinit((XClass*)&font);
    return w;
}

/** @brief 设置后续键入的插入格式（族/号；与壳 setter 同路径写入 spec）。 */
static void xfo_setInsertFormat(XTextEdit* te, const char* family, double ps)
{
    if (family && family[0]) XTextEdit_setFontFamily(te, family);
    if (ps > 0.0) XTextEdit_setFontPointSize(te, ps);
}

/** @brief 清空插入格式（后续键入回落基字体 ⇒ 不产生新覆盖段）。 */
static void xfo_clearInsertFormat(XTextEdit* te)
{
    XTextControl* ctl = xfo_ctl(te);
    if (ctl) XTextControl_setCurrentCharFormat(ctl, 0);
}

/**
 * @brief 直接合并控制器插入格式（不触碰编辑器基字体）。
 * @details italic/underline 传 -1 = 不设；0 = 显式关；1 = 显式开。
 *          与 XTextEdit 无选区 setter 同路径（mergeInsertCharFormatEx），
 *          用于隔离验证覆盖段本身的记录/绘制/度量。
 */
static void xfo_mergeInsertFormat(XTextControl* ctl, const char* family,
                                  double ps, int weight, int italic,
                                  int underline)
{
    XTextCharFormat fmt;
    if (!ctl) return;
    XMemset(&fmt, 0, sizeof(fmt));
    XTextFormat_init(&fmt, XTextFormatType_CharFormat);
    if (family && family[0]) XTextCharFormat_setFontFamily(&fmt, family);
    if (ps > 0.0) XTextCharFormat_setFontPointSize(&fmt, ps);
    if (weight > 0) XTextCharFormat_setFontWeight(&fmt, weight);
    if (italic >= 0) XTextCharFormat_setFontItalic(&fmt, italic != 0);
    if (underline >= 0)
        XTextCharFormat_setFontUnderline(&fmt, underline != 0);
    XTextControl_mergeInsertCharFormatEx(ctl, &fmt);
    XTextFormat_deinit(&fmt);
}

/**
 * @brief 直接合并控制器插入格式的**新属性面**（B6）。
 * @details strike/overline 传 -1 = 不设、0 = 显式关、1 = 显式开；
 *          fgSet/bgSet 非 0 才设对应颜色（颜色 0 也合法 = 透明黑）。
 *          与 xfo_mergeInsertFormat 同路径（mergeInsertCharFormatEx），
 *          隔离验证段表对新属性的记录/绘制/撤销。
 */
static void xfo_mergeInsertColors(XTextControl* ctl, int strike, int overline,
                                  int fgSet, uint32_t fg, int bgSet,
                                  uint32_t bg)
{
    XTextCharFormat fmt;
    if (!ctl) return;
    XMemset(&fmt, 0, sizeof(fmt));
    XTextFormat_init(&fmt, XTextFormatType_CharFormat);
    if (strike >= 0) XTextCharFormat_setFontStrikeOut(&fmt, strike != 0);
    if (overline >= 0) XTextCharFormat_setFontOverline(&fmt, overline != 0);
    if (fgSet) XTextCharFormat_setForeground(&fmt, fg);
    if (bgSet) XTextCharFormat_setBackground(&fmt, bg);
    XTextControl_mergeInsertCharFormatEx(ctl, &fmt);
    XTextFormat_deinit(&fmt);
}

/** @brief 把控制器绘制到 w×h 白底图像，返回 y 带 [y0,y1) 与 x 带
 *         [x0,x1) 内**有彩色**（R≠G 或 G≠B；灰度抗锯齿边不算）的像素数
 *         ——着色断言的观测量：纯黑正文与其灰度抗锯齿边全为 0，
 *         彩色前景/底色计。 */
static int xfo_colorInk(XTextControl* ctl, int w, int h, int x0, int x1,
                        int y0, int y1)
{
    XImage image;
    XPainter painter;
    int x;
    int y;
    int count = 0;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    XImage_init_ex(&image, w, h, XImageFormat_ARGB32);
    XImage_fill(&image, 0xFFFFFFFFu);
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, &image)) {
        XTextControl_draw(ctl, &painter, NULL);
        XPainter_end(&painter);
        for (y = y0; y < y1; ++y) {
            for (x = x0; x < x1; ++x) {
                uint32_t px = XImage_pixel(&image, x, y);
                uint32_t r = (px >> 16) & 0xFFu;
                uint32_t g = (px >> 8) & 0xFFu;
                uint32_t b = px & 0xFFu;
                if (r != g || g != b) ++count;
            }
        }
    }
    XPainter_deinit(&painter);
    XClassDeinit((XClass*)&image);
    return count;
}

/** @brief 把控制器绘制到 w×h 白底图像，返回 y 带 [y0,y1) 内**深色**
 *         （亮度低于 0x60）像素的行号区间探测量：返回最下一行「有墨」的
 *         y（无墨返回 -1）。删除线/上划线/下划线的**行位置**用它对
 *         同一字符三种线做区分（线的 y 与文字墨迹的 y 分布不同）。 */
static int xfo_inkRowMax(XTextControl* ctl, int w, int h, int y0, int y1)
{
    XImage image;
    XPainter painter;
    int x;
    int y;
    int maxY = -1;
    XImage_init_ex(&image, w, h, XImageFormat_ARGB32);
    XImage_fill(&image, 0xFFFFFFFFu);
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, &image)) {
        XTextControl_draw(ctl, &painter, NULL);
        XPainter_end(&painter);
        for (y = y0; y < y1 && y < h; ++y) {
            for (x = 0; x < w; ++x) {
                uint32_t px = XImage_pixel(&image, x, y);
                uint32_t lum = ((px >> 16) & 0xFFu) + ((px >> 8) & 0xFFu) +
                               (px & 0xFFu);
                if (lum < 0x60u * 3u) {
                    if (y > maxY) maxY = y;
                    break;
                }
            }
        }
    }
    XPainter_deinit(&painter);
    XClassDeinit((XClass*)&image);
    return maxY;
}

/** @brief 把控制器绘制到 w×h 白底图像，返回 [y0,y1) 带内最右非白像素 x。 */
static int xfo_inkRight(XTextControl* ctl, int w, int h, int y0, int y1)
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
        for (y = y0; y < y1 && y < h; ++y) {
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

/** @brief 把控制器绘制到 w×h 白底图像，返回整幅非白像素数（绘制断言）。 */
static int xfo_inkCount(XTextControl* ctl, int w, int h)
{
    XImage image;
    XPainter painter;
    int x;
    int y;
    int count = 0;
    XImage_init_ex(&image, w, h, XImageFormat_ARGB32);
    XImage_fill(&image, 0xFFFFFFFFu);
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, &image)) {
        XTextControl_draw(ctl, &painter, NULL);
        XPainter_end(&painter);
        for (y = 0; y < h; ++y)
            for (x = 0; x < w; ++x)
                if (XImage_pixel(&image, x, y) != 0xFFFFFFFFu) ++count;
    }
    XPainter_deinit(&painter);
    XClassDeinit((XClass*)&image);
    return count;
}

/* documentSizeChanged 信号捕获（SP-02B 复核：段派生后的真实尺寸）。 */
static int g_xfoDocSizeCount;
static XSize g_xfoDocSize;
static void xfo_docSizeSlot(XObject* receiver, XVarList* args)
{
    XVarList_args_1(args, XSize, size);
    g_xfoDocSize = size;
    ++g_xfoDocSizeCount;
    (void)receiver;
}

/** @brief 文档纯文本 UTF-8（堆拷贝，调用方 XFree_System 释放）。 */
static char* xfo_plainUtf8(XTextEdit* te)
{
    XString* s = XTextEdit_toPlainText(te);
    const char* u8;
    char* out = NULL;
    if (!s) return NULL;
    u8 = XString_toUtf8(s);
    if (u8) {
        size_t n = strlen(u8);
        out = (char*)XMalloc_System(n + 1);
        if (out) {
            XMemcpy(out, u8, n);
            out[n] = '\0';
        }
    }
    XClassDelete((XClass*)s);
    return out;
}

/* ==================== ① 片段 + 格式段 + 既有文本不变 ==================== */

XQ_TEST(XTextEdit, editingInsertFormatSpanRecorded)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextControl* ctl;
    XTextControlFormatSpanInfo info;
    XTextEdit* pu;
    int baseA;
    int baseB;
    int baseX;
    int x0;
    int x1;
    int x2;
    int x3;
    XQ_REQUIRE(te != NULL);
    ctl = xfo_ctl(te);
    XQ_REQUIRE(ctl != NULL);

    XTextEdit_setPlainText(te, "abcd");
    XTextControl_setTextWidth(ctl, 400);
    /* 既有文本基线度量（'a'/'b'/'X' 单字体 advance）。 */
    baseA = xfo_baseWidth(ctl, "a", 0, 1);
    baseB = xfo_baseWidth(ctl, "b", 0, 1);
    baseX = xfo_baseWidth(ctl, "X", 0, 1);
    XQ_CHECK(baseA > 0 && baseB > 0 && baseX > 0);

    /* 无选区：只改插入格式，既有文本不动（Qt qtextcursor.cpp:1916-1929）。 */
    XTextEdit_setFontFamily(te, "SimSun");
    XTextEdit_setFontPointSize(te, 24.0);
    XQ_EQ_I64(XTextControl_formatSpanCount(ctl), 0); /* 尚未键入：无段。 */

    XTextEdit_insertPlainText(te, "X"); /* 光标在 0（setPlainText 复位）。 */
    {
        char* plain = xfo_plainUtf8(te);
        XQ_REQUIRE(plain != NULL);
        XQ_EQ_STR(plain, "Xabcd");
        XFree_System(plain);
    }
    /* 片段格式（壳文档）已带族/号（既有 B7 行为，本批不改）。 */
    {
        XTDCharFormat f;
        XTextDocument* doc = XTextEdit_document(te);
        XMemset(&f, 0, sizeof(f));
        XQ_REQUIRE(doc != NULL);
        XTextCursor c;
        XTextCursor_init(&c, doc);
        XTextCursor_setPosition(&c, 1, XTextCursorMode_MoveAnchor);
        XTextCursor_charFormatInline(&c, &f);
        XQ_CHECK_MSG(f.fontPointSize == 24, "键入字符片段字号应为 24：%u",
                     (unsigned)f.fontPointSize);
        XQ_CHECK_MSG(f.fontFamily != NULL &&
                         strcmp(XString_toUtf8(f.fontFamily), "SimSun") == 0,
                     "键入字符片段族应为 SimSun");
        if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
        if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);
        XTextCursor_deinit(&c);
    }

    /* SP-02 编辑态格式段：仅键入字符所在 [0,1)。 */
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(XTextControl_formatSpanAt(ctl, 0, &info));
    XQ_EQ_I64(info.start, 0);
    XQ_EQ_I64(info.end, 1);
    XQ_CHECK_MSG(strcmp(info.family, "SimSun") == 0,
                 "格式段族应为 SimSun（实得 \"%s\"）", info.family);
    XQ_CHECK_MSG(info.pointSize == 24.0,
                 "格式段字号应为 24（实得 %f）", info.pointSize);
    XQ_CHECK(!XTextControl_formatSpanAt(ctl, 1, NULL));
    XQ_EQ_I64(XTextControl_formatSpanCount(ctl), 1);

    /* 几何（x/xEnd 同源度量）：键入字符宽 > 基字体 'X' 宽；既有 'a'/'b'
       advance 与基字体逐值相等（既有文本渲染不受影响）。 */
    x0 = XTextControl_cursorRectAt(ctl, 0).x;
    x1 = XTextControl_cursorRectAt(ctl, 1).x;
    x2 = XTextControl_cursorRectAt(ctl, 2).x;
    x3 = XTextControl_cursorRectAt(ctl, 3).x;
    XQ_CHECK_MSG(x1 - x0 > baseX,
                 "键入字符按新字号渲染：宽 %d 应 > 基字体 %d", x1 - x0, baseX);
    XQ_CHECK_MSG(x2 - x1 == baseA,
                 "既有 'a' 的 advance 不变：%d vs %d", x2 - x1, baseA);
    XQ_CHECK_MSG(x3 - x2 == baseB,
                 "既有 'b' 的 advance 不变：%d vs %d", x3 - x2, baseB);

    XClassDelete((XClass*)te);

    /* 对照（pu = plain/unformatted）：同一文本 "Xabcd" 的键入字符宽 = 基字体。 */
    pu = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(pu != NULL);
    XTextEdit_setPlainText(pu, "Xabcd");
    XTextControl_setTextWidth(xfo_ctl(pu), 400);
    XQ_CHECK(XTextControl_cursorRectAt(xfo_ctl(pu), 1).x -
                 XTextControl_cursorRectAt(xfo_ctl(pu), 0).x ==
             baseX);
    XClassDelete((XClass*)pu);
}

/* ==================== ①b 仅字号：段记录 + 度量按新字号 ==================== */

XQ_TEST(XTextEdit, editingInsertFormatSpanSizeOnly)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextControl* ctl;
    XTextControlFormatSpanInfo info;
    int baseX;
    int x0;
    int x1;
    XQ_REQUIRE(te != NULL);
    ctl = xfo_ctl(te);
    XQ_REQUIRE(ctl != NULL);

    XTextEdit_setPlainText(te, "abcd");
    XTextControl_setTextWidth(ctl, 400);
    baseX = xfo_baseWidth(ctl, "X", 0, 1);
    XTextEdit_setFontPointSize(te, 30.0); /* 仅字号，不设族。 */
    XTextEdit_insertPlainText(te, "X");
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(XTextControl_formatSpanAt(ctl, 0, &info));
    XQ_EQ_I64(info.start, 0);
    XQ_EQ_I64(info.end, 1);
    XQ_CHECK_MSG(info.family[0] == '\0', "仅字号路径不得编造族名（实得 %s）",
                 info.family);
    XQ_CHECK_MSG(info.pointSize == 30.0, "格式段字号应为 30（实得 %f）",
                 info.pointSize);
    x0 = XTextControl_cursorRectAt(ctl, 0).x;
    x1 = XTextControl_cursorRectAt(ctl, 1).x;
    XQ_CHECK_MSG(x1 - x0 > baseX, "仅字号也应加宽键入字符：%d vs %d", x1 - x0,
                 baseX);

    XClassDelete((XClass*)te);
}

/* ==================== ② 编辑区离屏绘制按新格式 ==================== */

XQ_TEST(XTextEdit, editingInsertFormatSpanDraws)
{
    XTextEdit* base = XTextEdit_create(NULL, 0);
    XTextEdit* over = XTextEdit_create(NULL, 0);
    XTextControl* cb;
    XTextControl* co;
    int plainRight;
    int formatRight;
    int h;
    XQ_REQUIRE(base != NULL && over != NULL);
    cb = xfo_ctl(base);
    co = xfo_ctl(over);
    XQ_REQUIRE(cb != NULL && co != NULL);

    /* 基线：同一文本 "abcdX"，无格式段（整篇基字体）。 */
    XTextEdit_setPlainText(base, "abcdX");
    XTextControl_setTextWidth(cb, 400);
    /* 覆盖：既有 "abcd" + 无选区设族/号 + 键入 'X'（光标移到文末）。 */
    XTextEdit_setPlainText(over, "abcd");
    XTextControl_setTextWidth(co, 400);
    XTextEdit_setFontFamily(over, "SimSun");
    XTextEdit_setFontPointSize(over, 24.0);
    XTextControl_setTextCursor(co, 4, 4, false);
    XTextEdit_insertPlainText(over, "X");
    {
        char* p = xfo_plainUtf8(over);
        XQ_REQUIRE(p != NULL);
        XQ_EQ_STR(p, "abcdX");
        XFree_System(p);
    }
    XQ_CHECK(XTextControl_formatSpanAt(co, 4, NULL)); /* 段落在文末 'X'。 */

    /* 行带 = 第一可视行（单行文档）；绘制右缘反映逐段字体。 */
    h = XTextControl_size(cb).height;
    if (h < 8) h = 24;
    plainRight = xfo_inkRight(cb, 120, h, 0, h);
    formatRight = xfo_inkRight(co, 120, h, 0, h);
    XQ_CHECK_MSG(plainRight > 0, "基线文本应绘出墨迹（right=%d）", plainRight);
    XQ_CHECK_MSG(formatRight > plainRight,
                 "键入字符按新字号绘制：右缘 %d 应 > 基线 %d", formatRight,
                 plainRight);

    XClassDelete((XClass*)base);
    XClassDelete((XClass*)over);
}

/* ==================== ③ 撤销后格式段回退 ==================== */

XQ_TEST(XTextEdit, editingInsertFormatSpanUndo)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextControl* ctl;
    char* plain;
    XQ_REQUIRE(te != NULL);
    ctl = xfo_ctl(te);
    XQ_REQUIRE(ctl != NULL);

    XTextEdit_setPlainText(te, "abcd");
    XTextControl_setTextWidth(ctl, 400);
    XTextEdit_setFontFamily(te, "SimSun");
    XTextEdit_setFontPointSize(te, 24.0);
    XTextEdit_insertPlainText(te, "X");
    XQ_CHECK(XTextControl_formatSpanAt(ctl, 0, NULL));
    XQ_CHECK(XTextEdit_canUndo(te));

    XTextEdit_undo(te);
    plain = xfo_plainUtf8(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "abcd");
    XFree_System(plain);
    XQ_EQ_I64(XTextControl_formatSpanCount(ctl), 0);
    XQ_CHECK(!XTextControl_formatSpanAt(ctl, 0, NULL));

    XClassDelete((XClass*)te);
}

/* ============ ④ 段前插入：格式段整体后移（xtc_formatSpansShiftInsert） ==== */

XQ_TEST(XTextEdit, editingInsertFormatSpanShiftOnInsert)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextControl* ctl;
    XTextControlFormatSpanInfo info;
    char* plain;
    int baseAB;
    int baseX;
    int x0;
    int x2;
    int x3;
    XQ_REQUIRE(te != NULL);
    ctl = xfo_ctl(te);
    XQ_REQUIRE(ctl != NULL);

    XTextEdit_setPlainText(te, "q"); /* 非空：setter 不下发编辑器字体 */
    XTextControl_setTextWidth(ctl, 400);
    /* 先设插入格式（非空文档 ⇒ 编辑器基字体保持原值），再清空内容
       （清内容/段但保留插入格式族/号）。 */
    xfo_setInsertFormat(te, "SimSun", 24.0);
    XTextEdit_setPlainText(te, "");
    baseX = xfo_baseWidth(ctl, "X", 0, 1);
    baseAB = xfo_baseWidth(ctl, "ab", 0, 2);

    /* 先键入带格式的 'X'（段 [0,1)），再清空插入格式，在**段前**插入基
       格式 "ab"：段必须整体后移到 [2,3)，基格式区不继承旧段。 */
    XTextEdit_insertPlainText(te, "X");
    xfo_clearInsertFormat(te);
    XTextControl_setTextCursor(ctl, 0, 0, false);
    XTextEdit_insertPlainText(te, "ab");
    plain = xfo_plainUtf8(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "abX");
    XFree_System(plain);

    XQ_EQ_I64(XTextControl_formatSpanCount(ctl), 1);
    XQ_CHECK_MSG(!XTextControl_formatSpanAt(ctl, 0, NULL),
                 "段前插入的 'a' 不得被旧段覆盖（平移失效）");
    XQ_CHECK_MSG(!XTextControl_formatSpanAt(ctl, 1, NULL),
                 "段前插入的 'b' 不得被旧段覆盖（平移失效）");
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 2, &info),
                 "原 'X' 的段应后移到 [2,3)");
    XQ_EQ_I64(info.start, 2);
    XQ_EQ_I64(info.end, 3);
    XQ_CHECK_MSG(strcmp(info.family, "SimSun") == 0 &&
                     info.pointSize == 24.0,
                 "后移后的段仍应保留族/号（实得 %s / %f）", info.family,
                 info.pointSize);

    /* 几何同源：前两字节按基字体（宽=baseAB），'X' 仍按段字体（> baseX）。 */
    x0 = XTextControl_cursorRectAt(ctl, 0).x;
    x2 = XTextControl_cursorRectAt(ctl, 2).x;
    x3 = XTextControl_cursorRectAt(ctl, 3).x;
    XQ_CHECK_MSG(x2 - x0 == baseAB, "段前基格式区度量不变：%d vs %d",
                 x2 - x0, baseAB);
    XQ_CHECK_MSG(x3 - x2 > baseX, "后移的 'X' 仍按段字体：%d vs %d", x3 - x2,
                 baseX);

    XClassDelete((XClass*)te);
}

/* ============ ⑤ 段内插入：切分为左右两段 + 段表扩容 ==================== */

XQ_TEST(XTextEdit, editingInsertFormatSpanSplitOnInsert)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextControl* ctl;
    XTextControlFormatSpanInfo info;
    char* plain;
    int baseB;
    int i;
    int x2;
    int x3;
    int x4;
    XQ_REQUIRE(te != NULL);
    ctl = xfo_ctl(te);
    XQ_REQUIRE(ctl != NULL);

    XTextEdit_setPlainText(te, "q"); /* 非空：setter 不下发编辑器字体 */
    XTextControl_setTextWidth(ctl, 420);
    xfo_setInsertFormat(te, "SimSun", 20.0);
    XTextEdit_setPlainText(te, ""); /* 清内容/段，保留插入格式族/号 */
    baseB = xfo_baseWidth(ctl, "b", 0, 1);

    /* 先造 8 段（初始容量 8）：首段 "OO"（留段内字节给切分），其后
       "bO"×7（b=基格式、O=族/号格式）。 */
    XTextEdit_insertPlainText(te, "OO");
    for (i = 0; i < 7; ++i) {
        xfo_clearInsertFormat(te);
        XTextEdit_insertPlainText(te, "b");
        xfo_setInsertFormat(te, "SimSun", 20.0);
        XTextEdit_insertPlainText(te, "O");
    }
    XQ_REQUIRE(XTextControl_formatSpanCount(ctl) == 8);
    plain = xfo_plainUtf8(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "OObObObObObObObO");
    XFree_System(plain);

    /* 清空插入格式后在首段内部（位置 1）插入基格式 'a'：
       [0,2) 切成 [0,1)+[2,3)，其余段整体后移；段数 8→9 触发扩容。 */
    xfo_clearInsertFormat(te);
    XTextControl_setTextCursor(ctl, 1, 1, false);
    XTextEdit_insertPlainText(te, "a");
    plain = xfo_plainUtf8(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "OaObObObObObObObO");
    XFree_System(plain);

    XQ_CHECK_MSG(XTextControl_formatSpanCount(ctl) == 9,
                 "段内切分应使段数 8→9（扩容路径）：实得 %d",
                 XTextControl_formatSpanCount(ctl));
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 0, &info),
                 "切分左半 [0,1) 应仍在段内");
    XQ_EQ_I64(info.start, 0);
    XQ_EQ_I64(info.end, 1);
    XQ_CHECK_MSG(!XTextControl_formatSpanAt(ctl, 1, NULL),
                 "段内插入的 'a' 不得继承旧段（切分失效）");
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 2, &info),
                 "切分右半应始于位置 2");
    XQ_EQ_I64(info.start, 2);
    XQ_EQ_I64(info.end, 3);
    XQ_CHECK(!XTextControl_formatSpanAt(ctl, 3, NULL)); /* 基格式 'b'。 */
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 16, &info),
                 "末段应后移到 [16,17)");
    XQ_EQ_I64(info.start, 16);
    XQ_EQ_I64(info.end, 17);

    /* 几何：位置 3 的 'b' 必须是基字体宽（若切分/平移错位，该位置会是
       段字体的 'O' ⇒ 宽度不等）。 */
    x2 = XTextControl_cursorRectAt(ctl, 2).x;
    x3 = XTextControl_cursorRectAt(ctl, 3).x;
    x4 = XTextControl_cursorRectAt(ctl, 4).x;
    XQ_CHECK_MSG(x4 - x3 == baseB, "切分后位置 3 的 'b' 按基字体：%d vs %d",
                 x4 - x3, baseB);
    XQ_CHECK_MSG(x3 > x2, "位置 2 的段首 'O' 应占宽：%d vs %d", x3, x2);

    XClassDelete((XClass*)te);
}

/* ==================== ⑥ 删除/替换：格式段平移/裁剪 ==================== */

XQ_TEST(XTextEdit, editingInsertFormatSpanTrimShift)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextControl* ctl;
    XTextControlFormatSpanInfo info;
    char* plain;
    XQ_REQUIRE(te != NULL);
    ctl = xfo_ctl(te);
    XQ_REQUIRE(ctl != NULL);

    XTextEdit_setPlainText(te, "");
    XTextControl_setTextWidth(ctl, 400);
    XTextEdit_setFontFamily(te, "SimSun");
    XTextEdit_setFontPointSize(te, 24.0);
    XTextEdit_insertPlainText(te, "XY");
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(XTextControl_formatSpanAt(ctl, 0, &info));
    XQ_EQ_I64(info.start, 0);
    XQ_EQ_I64(info.end, 2);

    /* 选中首字节 'X' 剪切（删选区路径）⇒ 段左边界不动、长度收缩到 'Y'。 */
    XTextControl_setTextInteractionFlags(
        ctl, (int)XTextControlInteraction_TextEditorInteraction |
                 (int)XTextControlInteraction_TextEditable);
    XTextControl_setTextCursor(ctl, 1, 0, false);
    XTextControl_cut(ctl);
    plain = xfo_plainUtf8(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "Y");
    XFree_System(plain);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 0, &info),
                 "删除后剩余 'Y' 仍应在格式段内");
    XQ_EQ_I64(info.start, 0);
    XQ_EQ_I64(info.end, 1);
    XQ_CHECK(!XTextControl_formatSpanAt(ctl, 1, NULL));

    XClassDelete((XClass*)te);
}

/* ============ ⑦ 行盒随覆盖段字号增高（SP-02B item ①） ================= */

XQ_TEST(XTextEdit, editingInsertFormatSpanLineHeight)
{
    XTextControl* base = XTextControl_create();
    XTextControl* big = XTextControl_create();
    XTextControlFormatSpanInfo info;
    int baseH;
    int bigH;
    int baseSizeH;
    int bigSizeH;
    XQ_REQUIRE(base != NULL && big != NULL);

    /* 基线：两行同基字体（行高恒 m_lineHeight）。 */
    XTextControl_setPlainText(base, "X\nY");
    XTextControl_setTextWidth(base, 400);
    baseH = XTextControl_cursorRectAt(base, 0).height;
    baseSizeH = XTextControl_size(base).height;
    XQ_CHECK_MSG(baseH > 0, "基线行高应 > 0（实得 %d）", baseH);
    XQ_CHECK_MSG(baseSizeH >= baseH * 2, "基线两行高度：%d vs %d", baseSizeH,
                 baseH);

    /* 覆盖：首行 'X' 带 30pt 段，次行基字体。 */
    XTextControl_setPlainText(big, "");
    XTextControl_setTextWidth(big, 400);
    xfo_mergeInsertFormat(big, NULL, 30.0, 0, -1, -1);
    XTextControl_insertPlainText(big, "X");
    XTextControl_setCurrentCharFormat(big, 0);
    XTextControl_insertPlainText(big, "\nY");
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(XTextControl_formatSpanAt(big, 0, &info));
    XQ_CHECK_MSG(info.pointSize == 30.0, "段字号应为 30（实得 %f）",
                 info.pointSize);
    bigH = XTextControl_cursorRectAt(big, 0).height;
    bigSizeH = XTextControl_size(big).height;
    XQ_CHECK_MSG(bigH > baseH,
                 "大字号段行盒应增高：%d 应 > 基线 %d", bigH, baseH);
    XQ_CHECK_MSG(XTextControl_cursorRectAt(big, 2).y >= bigH,
                 "第二行行顶应 >= 首行增高后的行高：%d vs %d",
                 XTextControl_cursorRectAt(big, 2).y, bigH);
    XQ_CHECK_MSG(bigSizeH > baseSizeH,
                 "文档高度应随行盒增高：%d 应 > 基线 %d", bigSizeH,
                 baseSizeH);
    /* y→行反查同源：首行增高后，y=baseH+1 仍应命中首行（位置 0）。 */
    if (bigH > baseH + 1) {
        XPoint pt;
        pt.x = 0;
        pt.y = baseH + 1;
        XQ_CHECK_MSG(XTextControl_hitTest(big, &pt,
                                          XTextControlHitTestAccuracy_FuzzyHit) ==
                         0,
                     "增高行盒内 y 反查应命中首行（位置 0）");
    }

    XClassDelete((XClass*)base);
    XClassDelete((XClass*)big);
}

/* ====== ⑧ 段字重/斜体/下划线：记录 + 绘制像素 + 度量（SP-02B item ②） = */

XQ_TEST(XTextEdit, editingInsertFormatSpanWeightUnderlineDraws)
{
    XTextControl* plain = XTextControl_create();
    XTextControl* bold = XTextControl_create();
    XTextControl* italic = XTextControl_create();
    XTextControl* under = XTextControl_create();
    XTextControl* plainSpace = XTextControl_create();
    XTextControlFormatSpanInfo info;
    int h;
    int plainInk;
    int boldInk;
    int underInk;
    XQ_REQUIRE(plain && bold && italic && under && plainSpace);

    XTextControl_setPlainText(plain, "B");
    XTextControl_setTextWidth(plain, 400);
    XTextControl_setPlainText(bold, "");
    XTextControl_setTextWidth(bold, 400);
    xfo_mergeInsertFormat(bold, NULL, 0, 700, -1, -1);
    XTextControl_insertPlainText(bold, "B");
    XTextControl_setPlainText(italic, "");
    XTextControl_setTextWidth(italic, 400);
    xfo_mergeInsertFormat(italic, NULL, 0, 0, 1, -1);
    XTextControl_insertPlainText(italic, "I");
    XTextControl_setPlainText(under, "");
    XTextControl_setTextWidth(under, 400);
    xfo_mergeInsertFormat(under, NULL, 0, 0, -1, 1);
    XTextControl_insertPlainText(under, " ");
    XTextControl_setPlainText(plainSpace, " ");
    XTextControl_setTextWidth(plainSpace, 400);

    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(bold, 0, &info),
                 "粗体段应记录");
    XQ_CHECK_MSG(info.weight == 700, "段字重应为 700（实得 %d）",
                 info.weight);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(italic, 0, &info),
                 "斜体段应记录");
    XQ_CHECK_MSG(info.italic == 2, "段斜体应为显式开（实得 %d）",
                 info.italic);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(under, 0, &info),
                 "下划线段应记录");
    XQ_CHECK_MSG(info.underline == 2,
                 "段下划线应为显式开（实得 %d）", info.underline);

    /* 度量同源：粗体段字符 advance 不小于基字体（粗体文件/合成加浓只能
       持平或加宽）。 */
    XQ_CHECK_MSG(XTextControl_cursorRectAt(bold, 1).x -
                         XTextControl_cursorRectAt(bold, 0).x >=
                     XTextControl_cursorRectAt(plain, 1).x -
                         XTextControl_cursorRectAt(plain, 0).x,
                 "粗体段字符宽不应小于基字体");

    /* 绘制像素：粗体墨迹覆盖多于常规；下划线空格有墨、无下划线空格无墨。 */
    h = XTextControl_cursorRectAt(plain, 0).height;
    if (h < 16) h = 16;
    plainInk = xfo_inkCount(plain, 160, h + 8);
    boldInk = xfo_inkCount(bold, 160, h + 8);
    underInk = xfo_inkCount(under, 160, h + 8);
    XQ_CHECK_MSG(plainInk > 0, "常规 'B' 应有墨迹（实得 %d）", plainInk);
    XQ_CHECK_MSG(boldInk > plainInk,
                 "粗体 'B' 墨迹应多于常规：%d vs %d", boldInk, plainInk);
    XQ_CHECK_MSG(underInk > 0,
                 "下划线空格应绘出下划线墨迹（实得 %d）", underInk);
    XQ_EQ_I64(xfo_inkCount(plainSpace, 160, h + 8), 0);

    XClassDelete((XClass*)plain);
    XClassDelete((XClass*)bold);
    XClassDelete((XClass*)italic);
    XClassDelete((XClass*)under);
    XClassDelete((XClass*)plainSpace);
}

/* ====== ⑨ 撤销/重做重放插入重建段（SP-02B item ③） ==================== */

XQ_TEST(XTextEdit, editingInsertFormatSpanRedoRestores)
{
    XTextControl* ctl = XTextControl_create();
    XTextControlFormatSpanInfo info;
    char* plain;
    XQ_REQUIRE(ctl != NULL);

    XTextControl_setPlainText(ctl, "");
    XTextControl_setTextWidth(ctl, 400);
    xfo_mergeInsertFormat(ctl, "SimSun", 24.0, 700, -1, -1);
    XTextControl_insertPlainText(ctl, "XY");
    XMemset(&info, 0, sizeof(info));
    XQ_REQUIRE(XTextControl_formatSpanAt(ctl, 0, &info));
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK(info.weight == 700);

    /* 撤销键入：文本与段一并消失。 */
    XTextControl_undo(ctl);
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "");
    XFree_System(plain);
    XQ_EQ_I64(XTextControl_formatSpanCount(ctl), 0);

    /* 重做重放插入：文本回来，段快照恢复（族/号/字重）。 */
    XTextControl_redo(ctl);
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "XY");
    XFree_System(plain);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 0, &info),
                 "重做后段应恢复（快照重放）");
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK_MSG(info.weight == 700, "重做后段字重应恢复（实得 %d）",
                 info.weight);
    XQ_CHECK_MSG(info.pointSize == 24.0 && info.family[0] &&
                     strcmp(info.family, "SimSun") == 0,
                 "重做后段族/号应恢复（实得 %s / %f）", info.family,
                 info.pointSize);

    /* 删除撤销：剪切首字符后撤销，被删区旧段也要恢复。 */
    XTextControl_setTextInteractionFlags(
        ctl, (int)XTextControlInteraction_TextEditorInteraction |
                 (int)XTextControlInteraction_TextEditable);
    XTextControl_setTextCursor(ctl, 1, 0, false);
    XTextControl_cut(ctl);
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "Y");
    XFree_System(plain);
    XTextControl_undo(ctl);
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "XY");
    XFree_System(plain);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 0, &info),
                 "删除撤销后段应恢复（被删区快照）");
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK_MSG(info.weight == 700, "删除撤销后段字重应恢复（实得 %d）",
                 info.weight);

    XClassDelete((XClass*)ctl);
}

/* ====== ⑩ setHtml/setDocument 既有文档片段按段渲染（SP-02B item ④） == */

XQ_TEST(XTextEdit, editingSetHtmlFormatSpansFromDocument)
{
    XTextControl* ctl = XTextControl_create();
    XTextControl* ctl2 = XTextControl_create();
    XTextDocument* doc = XTextDocument_create();
    XTextControlFormatSpanInfo info;
    char* plain;
    XQ_REQUIRE(ctl != NULL && ctl2 != NULL && doc != NULL);

    /* setHtml：<b>AB</b>CD ⇒ 编辑区段 [0,2) 字重 700，CD 无段。 */
    XTextControl_setTextWidth(ctl, 400);
    XTextControl_setHtml(ctl, "<b>AB</b>CD");
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strcmp(plain, "ABCD") == 0,
                 "setHtml 纯文本应为 ABCD（实得 \"%s\"）", plain);
    XFree_System(plain);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 0, &info),
                 "setHtml 后粗体段应存在（fragment 派生）");
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK_MSG(info.weight == 700, "粗体段字重应为 700（实得 %d）",
                 info.weight);
    XQ_CHECK_MSG(!XTextControl_formatSpanAt(ctl, 2, NULL),
                 "CD 不应落在粗体段内");

    /* setDocument：既有文档片段（斜体 ab）按段渲染，且不擦掉调用方文档。 */
    XTextDocument_setHtml(doc, "<i>ab</i>c");
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strcmp(plain, "abc") == 0,
                 "文档纯文本应为 abc（实得 \"%s\"）", plain);
    XFree_System(plain);
    XTextControl_setTextWidth(ctl2, 400);
    XTextControl_setDocument(ctl2, doc);
    plain = XTextControl_toPlainText(ctl2);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strcmp(plain, "abc") == 0,
                 "setDocument 编辑区纯文本应为 abc（实得 \"%s\"）", plain);
    XFree_System(plain);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl2, 0, &info),
                 "setDocument 后斜体段应存在（既有 fragment）");
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK_MSG(info.italic == 2, "斜体段应为显式开（实得 %d）",
                 info.italic);
    /* 外部文档内容/格式未被 setDocument 的纯文本镜像擦掉。 */
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strcmp(plain, "abc") == 0,
                 "setDocument 不得回铺纯文本擦掉外部文档（实得 \"%s\"）",
                 plain);
    XFree_System(plain);

    XClassDelete((XClass*)ctl);
    XClassDelete((XClass*)ctl2);
    XClassDelete((XClass*)doc);
}

/* ==== ⑪ 连续退格合并删除：undo 快照不得搬错格式（SP-02B 复核修复） ==== */

XQ_TEST(XTextEdit, editingInsertFormatSpanMergedBackspaceUndo)
{
    XTextControl* ctl = XTextControl_create();
    XTextControlFormatSpanInfo info;
    char* plain;
    XQ_REQUIRE(ctl != NULL);

    XTextControl_setPlainText(ctl, "");
    XTextControl_setTextWidth(ctl, 400);
    XTextControl_insertPlainText(ctl, "AB");
    xfo_mergeInsertFormat(ctl, NULL, 0, 700, -1, -1);
    XTextControl_insertPlainText(ctl, "CD");
    XTextControl_setCurrentCharFormat(ctl, 0);
    xfo_mergeInsertFormat(ctl, NULL, 30.0, 0, -1, -1);
    XTextControl_insertPlainText(ctl, "E");
    XTextControl_setCurrentCharFormat(ctl, 0);

    XMemset(&info, 0, sizeof(info));
    XQ_REQUIRE(XTextControl_formatSpanAt(ctl, 2, &info));
    XQ_EQ_I64(info.end, 4);
    XQ_CHECK(info.weight == 700);
    XMemset(&info, 0, sizeof(info));
    XQ_REQUIRE(XTextControl_formatSpanAt(ctl, 4, &info));
    XQ_EQ_I64(info.end, 5);
    XQ_CHECK(info.pointSize == 30.0);

    /* 连按两次退格：先删 E（pos4），再删 D（pos3）⇒ 撤销命令合并为
       "DE"@3。撤销必须恢复 D=bold、E=30pt，不能把 E 的 30pt 贴到 D。 */
    XTextControl_setTextInteractionFlags(
        ctl, (int)XTextControlInteraction_TextEditorInteraction |
                 (int)XTextControlInteraction_TextEditable);
    XTextControl_setTextCursor(ctl, 5, 4, false);
    XTextControl_cut(ctl);
    XTextControl_setTextCursor(ctl, 4, 3, false);
    XTextControl_cut(ctl);
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "ABC");
    XFree_System(plain);

    XTextControl_undo(ctl);
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "ABCDE");
    XFree_System(plain);

    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 2, &info),
                 "合并删除撤销后 C/D 粗体段应恢复");
    XQ_EQ_I64(info.end, 4);
    XQ_CHECK_MSG(info.weight == 700,
                 "D 应保持粗体（实得 weight=%d, ps=%f）", info.weight,
                 info.pointSize);
    XQ_CHECK_MSG(info.pointSize == 0.0,
                 "D 不得被套上 E 的 30pt（实得 %f）", info.pointSize);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 4, &info),
                 "E 的 30pt 段应恢复");
    XQ_EQ_I64(info.end, 5);
    XQ_CHECK_MSG(info.pointSize == 30.0 && info.weight == 0,
                 "E 应为 30pt 且非粗体（实得 ps=%f weight=%d）",
                 info.pointSize, info.weight);

    XClassDelete((XClass*)ctl);
}

/* ==== ⑫ toPlainText 归一（NBSP/U+2028）后的段位置对齐 ================= */

XQ_TEST(XTextEdit, editingDocumentFragmentSpanNormalizedPositions)
{
    XTextControl* ctl = XTextControl_create();
    XTextControl* ctl2 = XTextControl_create();
    XTextDocument* doc = XTextDocument_create();
    XTextControlFormatSpanInfo info;
    char* plain;
    XQ_REQUIRE(ctl && ctl2 && doc);

    /* setHtml：&nbsp; 归一为 1 字节空格，粗体段必须落在 B 上（[2,3)），
       而不是右移一格贴到 C。 */
    XTextControl_setTextWidth(ctl, 400);
    XTextControl_setHtml(ctl, "A&nbsp;<b>B</b>C");
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strcmp(plain, "A BC") == 0,
                 "&nbsp; 应归一为空格（实得 \"%s\"）", plain);
    XFree_System(plain);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 2, &info),
                 "粗体 B 应落在归一后的位置 2");
    XQ_EQ_I64(info.end, 3);
    XQ_CHECK_MSG(info.weight == 700, "B 应为粗体（实得 %d）", info.weight);
    XQ_CHECK_MSG(!XTextControl_formatSpanAt(ctl, 3, NULL),
                 "C 不得被右移的段覆盖");

    /* setHtml：粗体片段内含 &nbsp;（归一后缩短 1 字节）⇒ 段止于 C 前。 */
    XTextControl_setHtml(ctl, "<b>A&nbsp;B</b>C");
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 0, &info),
                 "粗体 A B 段应存在");
    XQ_EQ_I64(info.end, 3);
    XQ_CHECK_MSG(!XTextControl_formatSpanAt(ctl, 3, NULL),
                 "C 不得被含 &nbsp; 的粗体段包住");

    /* setDocument：片段含 U+2028（归一为 '\n'，3B→1B）⇒ 段 [0,3) 覆盖
       A/换行/B，C（位置 3）不在段内。 */
    XTextDocument_setHtml(doc, "<b>A\xE2\x80\xA8" "B</b>C");
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strcmp(plain, "A\nBC") == 0,
                 "U+2028 应归一为换行（实得 \"%s\"）", plain);
    XFree_System(plain);
    XTextControl_setTextWidth(ctl2, 400);
    XTextControl_setDocument(ctl2, doc);
    plain = XTextControl_toPlainText(ctl2);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strcmp(plain, "A\nBC") == 0,
                 "setDocument 纯文本应为 A\\nBC（实得 \"%s\"）", plain);
    XFree_System(plain);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl2, 0, &info),
                 "U+2028 文档的粗体段应存在");
    XQ_EQ_I64(info.end, 3);
    XQ_CHECK_MSG(info.weight == 700, "段应为粗体（实得 %d）", info.weight);
    XQ_CHECK_MSG(!XTextControl_formatSpanAt(ctl2, 3, NULL),
                 "C 不得被 U+2028 归一导致的错位段覆盖");

    XClassDelete((XClass*)ctl);
    XClassDelete((XClass*)ctl2);
    XClassDelete((XClass*)doc);
}

/* ==== ⑬ setHtml 派生段后的 documentSizeChanged 必须是真实尺寸 ========= */

XQ_TEST(XTextEdit, editingSetHtmlDocumentSizeSignal)
{
    XTextControl* base = XTextControl_create();
    XTextControl* ctl = XTextControl_create();
    int baseH;
    int realH;
    XQ_REQUIRE(base && ctl);

    XTextControl_setPlainText(base, "XY");
    XTextControl_setTextWidth(base, 400);
    baseH = XTextControl_size(base).height;
    XQ_CHECK(baseH > 0);

    XTextControl_setPlainText(ctl, "");
    XTextControl_setTextWidth(ctl, 400);
    g_xfoDocSizeCount = 0;
    XMemset(&g_xfoDocSize, 0, sizeof(g_xfoDocSize));
    XQ_REQUIRE(XObject_connect(
        (XObject*)ctl,
        (size_t)XTextControl_documentSizeChanged_signal(NULL, NULL),
        (XObject*)ctl, xfo_docSizeSlot, XConnectionType_Direct));

    XTextControl_setHtml(ctl,
                         "<span style=\"font-size:30pt\">X</span>Y");
    realH = XTextControl_size(ctl).height;
    XQ_CHECK_MSG(g_xfoDocSizeCount > 0,
                 "setHtml 应发 documentSizeChanged");
    XQ_CHECK_MSG(g_xfoDocSize.height == realH,
                 "信号里的高度应为派生段后的真实高度：%d vs %d",
                 g_xfoDocSize.height, realH);
    XQ_CHECK_MSG(realH > baseH,
                 "30pt 段应增高文档：%d 应 > 基线 %d", realH, baseH);

    XClassDelete((XClass*)base);
    XClassDelete((XClass*)ctl);
}

/* ==== ⑯ [B5 2026-12-08 ③] 跨块 <b>A<br>B</b>C：每块分别生成段 ==========
 * 台账 SP-02B 残差⑥（探针 P8：当时只生成 [0,1)）在本轮复核**不复现**：
 * B6（2026-12-07）归一化段位置（xtc_plainByteLenOf）落地后，块 1 的粗体
 * fragment 已按块分别派生。本用例把「两段都带 bold」钉成回归锁。 */
XQ_TEST(XTextEdit, editingSetHtmlCrossBlockSpanBothBold)
{
    XTextControl* ctl = XTextControl_create();
    XTextControl* ctl3 = XTextControl_create();
    XTextDocument* doc = XTextDocument_create();
    XTextControlFormatSpanInfo info;
    char* plain;
    XQ_REQUIRE(ctl && ctl3 && doc);

    /* setHtml 路径：<b>A<br>B</b>C ⇒ 纯文本 "A\nBC"（块间 '\n'），
       段 = [0,1) 粗体 + [2,3) 粗体（块 1 的 B 不得丢格式）。 */
    XTextControl_setTextWidth(ctl, 400);
    XTextControl_setHtml(ctl, "<b>A<br>B</b>C");
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strcmp(plain, "A\nBC") == 0,
                 "跨块纯文本应为 A\\nBC（实得 \"%s\"）", plain);
    XFree_System(plain);
    XQ_CHECK_MSG(XTextControl_formatSpanCount(ctl) == 2,
                 "跨块应生成两段（实得 %d）",
                 XTextControl_formatSpanCount(ctl));
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 0, &info),
                 "块 0 粗体段应存在");
    XQ_EQ_I64(info.end, 1);
    XQ_CHECK_MSG(info.weight == 700, "块 0 段应为粗体（实得 %d）",
                 info.weight);
    XQ_CHECK_MSG(!XTextControl_formatSpanAt(ctl, 1, NULL),
                 "块间 '\\n' 不应落在段内");
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 2, &info),
                 "块 1 的 B 粗体段应存在（跨块不得只留首块段）");
    XQ_EQ_I64(info.end, 3);
    XQ_CHECK_MSG(info.weight == 700, "块 1 段应为粗体（实得 %d）",
                 info.weight);
    XQ_CHECK_MSG(!XTextControl_formatSpanAt(ctl, 3, NULL),
                 "</b> 之后的 C 不应落在段内");

    /* setDocument 路径同口径：镜像文档 fragment → 段逐块派生。 */
    XTextDocument_setHtml(doc, "<b>A<br>B</b>C");
    XTextControl_setTextWidth(ctl3, 400);
    XTextControl_setDocument(ctl3, doc);
    XQ_CHECK_MSG(XTextControl_formatSpanCount(ctl3) == 2,
                 "setDocument 跨块同样应两段（实得 %d）",
                 XTextControl_formatSpanCount(ctl3));
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl3, 2, &info),
                 "setDocument 块 1 的 B 段应存在");
    XQ_CHECK_MSG(info.weight == 700, "setDocument 块 1 段应为粗体");

    XClassDelete((XClass*)ctl);
    XClassDelete((XClass*)ctl3);
    XClassDelete((XClass*)doc);
}

/* ==== ⑰ [B5 2026-12-08 ②] 行盒跟随段内最大字号 + 基行高下限 =========
 * Qt 6.8 qtextlayout.cpp:1886-1898（layout_helper 逐 item qMax）同构：
 * 行盒 ascent/descent = max(基字体, 行内各段字体)；下限 = 基字体行盒
 * （Qt 无此下限——本层光标/滚动以基行高为基准，有界差异已登记）。
 * 本用例锁三件事：小字号段不压行高（== 基行高）、大字号段行盒跟随
 * （> 基行高）、段撤销后行盒回落基行高（纯函数重算无残留——台账残差
 * ③「只增高不缩小」的动态残留不存在）。 */
XQ_TEST(XTextEdit, editingInsertFormatSpanRowHeightFollowsMaxFont)
{
    XTextControl* base = XTextControl_create();
    XTextControl* small = XTextControl_create();
    XTextControl* big = XTextControl_create();
    int baseH;
    int smallH;
    int bigH;
    int afterUndoH;
    XQ_REQUIRE(base && small && big);

    XTextControl_setPlainText(base, "XY");
    XTextControl_setTextWidth(base, 400);
    baseH = XTextControl_cursorRectAt(base, 0).height;
    XQ_CHECK_MSG(baseH > 0, "基线行高应 > 0（实得 %d）", baseH);

    /* 小字号段：行盒不跟随缩小（基行高下限保留）。 */
    XTextControl_setPlainText(small, "");
    XTextControl_setTextWidth(small, 400);
    xfo_mergeInsertFormat(small, NULL, 8.0, 0, -1, -1);
    XTextControl_insertPlainText(small, "x");
    smallH = XTextControl_cursorRectAt(small, 0).height;
    XQ_CHECK_MSG(smallH == baseH,
                 "8pt 段行高应 == 基行高（下限，实得 %d vs %d）",
                 smallH, baseH);

    /* 大字号段：行盒跟随段内最大字号。 */
    XTextControl_setPlainText(big, "");
    XTextControl_setTextWidth(big, 400);
    xfo_mergeInsertFormat(big, NULL, 30.0, 0, -1, -1);
    XTextControl_insertPlainText(big, "X");
    bigH = XTextControl_cursorRectAt(big, 0).height;
    XQ_CHECK_MSG(bigH > baseH,
                 "30pt 段行盒应跟随增高：%d 应 > %d", bigH, baseH);

    /* 段随文本撤销后行盒回落（无「只增高不缩小」残留）。 */
    XTextControl_setTextInteractionFlags(
        big, (int)XTextControlInteraction_TextEditorInteraction |
                 (int)XTextControlInteraction_TextEditable);
    XTextControl_undo(big);
    afterUndoH = XTextControl_cursorRectAt(big, 0).height;
    XQ_CHECK_MSG(afterUndoH == baseH,
                 "撤销 30pt 段后行高应回落基行高：%d vs %d",
                 afterUndoH, baseH);

    XClassDelete((XClass*)base);
    XClassDelete((XClass*)small);
    XClassDelete((XClass*)big);
}

/* ==== ⑱ [B5 2026-12-08 ①] 段派生 fail-closed 计数器（负断言） ========
 * xtc_formatSpansFromDocument 的文本口径 fail-closed（片段累计字节 !=
 * toPlainText 归一长度 ⇒ 清空段）触发时进程级计数 +1 并打诊断日志。
 * 真实触发需要「派生与归一口径漂移」才可达（派生端与 toPlainText 同源
 * 同链——XTextDocument_addFragment 经 XString_create_utf8 存内码缓冲，
 * 两条链逐 fragment 同源 ⇒ 公开 API 构造不出触发输入），故本用例锁
 * **负断言**：正常装载（setHtml/setDocument/setMarkdown）计数恒不递增
 * ——fail-closed 不得误报（误报 = 格式悄悄消失，正是本计数器要暴露的）。
 * 递增路径留待口径漂移回归自然触发（届时日志 + 计数同时可观测）。 */
XQ_TEST(XTextEdit, editingFormatSpanDeriveFailCounterNormalInputStaysZero)
{
    XTextControl* ctl = XTextControl_create();
    XTextDocument* doc = XTextDocument_create();
    int before;
    XQ_REQUIRE(ctl && doc);

    before = XTextControl_formatSpanDeriveFailedCount();
    XTextControl_setTextWidth(ctl, 400);
    XTextControl_setHtml(ctl, "<b>AB</b>CD");
    XTextControl_setHtml(ctl, "A&nbsp;<b>B</b>C");
    XTextControl_setHtml(ctl, "<b>A<br>B</b>C");
    XTextDocument_setHtml(doc, "<b>A\xE2\x80\xA8" "B</b>C");
    XTextControl_setDocument(ctl, doc);
    XTextControl_setMarkdown(ctl, "**bold** and *italic*");
    XTextControl_setPlainText(ctl, "plain");
    XQ_CHECK_MSG(XTextControl_formatSpanDeriveFailedCount() == before,
                 "正常装载不得触发 fail-closed（计数 %d → %d）",
                 before, XTextControl_formatSpanDeriveFailedCount());

    XClassDelete((XClass*)ctl);
    XClassDelete((XClass*)doc);
}

/* ==== ⑭ NoWrap 内容宽按段字体度量（横向滚动可达） ===================== */

XQ_TEST(XTextEdit, editingInsertFormatSpanNoWrapWidth)
{
    XTextControl* base = XTextControl_create();
    XTextControl* big = XTextControl_create();
    int baseW;
    int bigW;
    XQ_REQUIRE(base && big);

    XTextControl_setLineWrapMode(base, (int)XTextControlLineWrap_NoWrap);
    XTextControl_setTextWidth(base, -1);
    XTextControl_setPlainText(base, "WW");
    baseW = XTextControl_size(base).width;

    XTextControl_setLineWrapMode(big, (int)XTextControlLineWrap_NoWrap);
    XTextControl_setTextWidth(big, -1);
    XTextControl_setPlainText(big, "");
    xfo_mergeInsertFormat(big, NULL, 30.0, 0, -1, -1);
    XTextControl_insertPlainText(big, "WW");
    bigW = XTextControl_size(big).width;
    XQ_CHECK_MSG(baseW > 0, "基线内容宽应 > 0（实得 %d）", baseW);
    XQ_CHECK_MSG(bigW > baseW,
                 "NoWrap 内容宽应按 30pt 段加宽：%d 应 > 基线 %d", bigW,
                 baseW);

    XClassDelete((XClass*)base);
    XClassDelete((XClass*)big);
}

/* ==== ⑮ [B6 2026-12-07] 前景/背景色：段记录 + 键入字符按新色绘制 ==== */

XQ_TEST(XTextEdit, editingInsertFormatSpanForegroundBackgroundDraws)
{
    XTextControl* base = XTextControl_create();
    XTextControl* fg = XTextControl_create();
    XTextControl* bg = XTextControl_create();
    XTextControlFormatSpanInfo info;
    int h;
    int baseColorInk;
    int fgColorInk;
    int bgColorInk;
    XQ_REQUIRE(base && fg && bg);

    /* 基线：同文本同字体、无段格式（整篇纯黑正文）。 */
    XTextControl_setPlainText(base, "AB");
    XTextControl_setTextWidth(base, 400);
    /* 前景覆盖：红 0xFFFF0000 键入 "AB"。 */
    XTextControl_setPlainText(fg, "");
    XTextControl_setTextWidth(fg, 400);
    xfo_mergeInsertColors(fg, -1, -1, 1, 0xFFFF0000u, 0, 0u);
    XTextControl_insertPlainText(fg, "AB");
    /* 背景覆盖：黄底 0xFFFFFF00 键入 "AB"。 */
    XTextControl_setPlainText(bg, "");
    XTextControl_setTextWidth(bg, 400);
    xfo_mergeInsertColors(bg, -1, -1, 0, 0u, 1, 0xFFFFFF00u);
    XTextControl_insertPlainText(bg, "AB");

    /* 段记录：新属性随段外带（颜色 has 位 + ARGB）。 */
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(fg, 0, &info),
                 "设前景色后键入字符应记录覆盖段");
    XQ_CHECK_MSG(info.foregroundSet == 1,
                 "段前景色应带 has 位（实得 %d）", info.foregroundSet);
    XQ_CHECK_MSG(info.foreground == 0xFFFF0000u,
                 "段前景色应为 0xFFFF0000（实得 0x%08X）",
                 (unsigned)info.foreground);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(bg, 0, &info),
                 "设背景色后键入字符应记录覆盖段");
    XQ_CHECK_MSG(info.backgroundSet == 1,
                 "段背景色应带 has 位（实得 %d）", info.backgroundSet);
    XQ_CHECK_MSG(info.background == 0xFFFFFF00u,
                 "段背景色应为 0xFFFFFF00（实得 0x%08X）",
                 (unsigned)info.background);
    XQ_CHECK_MSG(info.foregroundSet == 0,
                 "未设前景色的段不得编造前景（实得 %d）",
                 info.foregroundSet);

    /* 绘制：彩色像素（非白非纯黑）数量——基线为 0，两覆盖版显著 > 0。 */
    h = XTextControl_cursorRectAt(base, 0).height;
    if (h < 16) h = 16;
    baseColorInk = xfo_colorInk(base, 160, h + 8, 0, 160, 0, h + 8);
    fgColorInk = xfo_colorInk(fg, 160, h + 8, 0, 160, 0, h + 8);
    bgColorInk = xfo_colorInk(bg, 160, h + 8, 0, 160, 0, h + 8);
    XQ_CHECK_MSG(baseColorInk == 0,
                 "基线纯黑正文不应产生彩色像素（实得 %d）", baseColorInk);
    XQ_CHECK_MSG(fgColorInk > 0,
                 "前景色段应绘出红色像素（实得 %d）", fgColorInk);
    XQ_CHECK_MSG(bgColorInk > 0,
                 "背景色段应铺出黄色底像素（实得 %d）", bgColorInk);

    /* 对照：同一文本 "AB" 无段格式时同样没有彩色像素（防止「任意
       文本都彩色」的假绿）。 */
    XQ_EQ_I64(xfo_colorInk(base, 160, h + 8, 0, 160, 0, h + 8), 0);

    /* 度量/命中/行盒逐段消费新属性的等价性：颜色不改变 advance
       （Qt：foreground/background 不参与 glyph advance，qtextlayout.cpp
       的度量链只走字体引擎），命中逆推与行盒亦不变。 */
    XQ_CHECK_MSG(XTextControl_cursorRectAt(fg, 1).x ==
                     XTextControl_cursorRectAt(base, 1).x,
                 "前景色不得改变 'A' 之后的 x（命中共源）：%d vs %d",
                 XTextControl_cursorRectAt(fg, 1).x,
                 XTextControl_cursorRectAt(base, 1).x);
    XQ_CHECK_MSG(XTextControl_cursorRectAt(bg, 2).x ==
                     XTextControl_cursorRectAt(base, 2).x,
                 "背景色不得改变 'B' 之后的 x：%d vs %d",
                 XTextControl_cursorRectAt(bg, 2).x,
                 XTextControl_cursorRectAt(base, 2).x);
    XQ_CHECK_MSG(XTextControl_cursorRectAt(fg, 0).height ==
                     XTextControl_cursorRectAt(base, 0).height,
                 "前景色不得改变行盒高度：%d vs %d",
                 XTextControl_cursorRectAt(fg, 0).height,
                 XTextControl_cursorRectAt(base, 0).height);
    {
        XPoint pt;
        pt.x = XTextControl_cursorRectAt(base, 2).x - 2;
        pt.y = XTextControl_cursorRectAt(base, 0).y + 2;
        XQ_CHECK_MSG(XTextControl_hitTest(fg, &pt,
                                          XTextControlHitTestAccuracy_FuzzyHit) ==
                         XTextControl_hitTest(base, &pt,
                                              XTextControlHitTestAccuracy_FuzzyHit),
                     "命中逆推不得因段颜色而改变（xtc_rowXToCol 逐段度量）");
    }

    XClassDelete((XClass*)base);
    XClassDelete((XClass*)fg);
    XClassDelete((XClass*)bg);
}

/* ==== ⑯ [B6] 删除线/上划线：段记录 + 逐段渲染位置可辨 ================ */

XQ_TEST(XTextEdit, editingInsertFormatSpanStrikeOverlineDraws)
{
    XTextControl* plain = XTextControl_create();
    XTextControl* strike = XTextControl_create();
    XTextControl* over = XTextControl_create();
    XTextControl* plainSpace = XTextControl_create();
    XTextControl* strikeSpace = XTextControl_create();
    XTextControl* overSpace = XTextControl_create();
    XTextControlFormatSpanInfo info;
    int h;
    int plainInk;
    int strikeInk;
    int overInk;
    int plainMaxY;
    int strikeMaxY;
    int overMaxY;
    XQ_REQUIRE(plain && strike && over && plainSpace && strikeSpace &&
               overSpace);

    /* 用空格做「只有线、没有字形墨迹」的隔离观测（与既有下划线用例
       同法：plainSpace 无墨 ⇔ 线来自段属性而非字形）。 */
    XTextControl_setPlainText(plain, " ");
    XTextControl_setTextWidth(plain, 400);
    XTextControl_setPlainText(plainSpace, " ");
    XTextControl_setTextWidth(plainSpace, 400);
    XTextControl_setPlainText(strikeSpace, "");
    XTextControl_setTextWidth(strikeSpace, 400);
    xfo_mergeInsertColors(strikeSpace, 1, -1, 0, 0u, 0, 0u);
    XTextControl_insertPlainText(strikeSpace, " ");
    XTextControl_setPlainText(overSpace, "");
    XTextControl_setTextWidth(overSpace, 400);
    xfo_mergeInsertColors(overSpace, -1, 1, 0, 0u, 0, 0u);
    XTextControl_insertPlainText(overSpace, " ");

    /* 段记录：删除线/上划线三态随段外带。 */
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(strikeSpace, 0, &info),
                 "删除线段应记录");
    XQ_CHECK_MSG(info.strikeOut == 2,
                 "段删除线应为显式开（实得 %d）", info.strikeOut);
    XQ_CHECK_MSG(info.overline == 0,
                 "未设上划线的段不得编造（实得 %d）", info.overline);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(overSpace, 0, &info),
                 "上划线段应记录");
    XQ_CHECK_MSG(info.overline == 2,
                 "段上划线应为显式开（实得 %d）", info.overline);
    XQ_CHECK_MSG(info.strikeOut == 0,
                 "未设删除线的段不得编造（实得 %d）", info.strikeOut);

    /* 逐段渲染：空格无字形的三版本——无段=零墨；删除线段=中线墨；
       上划线段=顶部墨。三者的「最下一行有墨 y」必须可辨：
       上划线 < 删除线 < 无（无墨 -1）。 */
    h = XTextControl_cursorRectAt(plain, 0).height;
    if (h < 16) h = 16;
    plainInk = xfo_inkCount(plainSpace, 160, h + 8);
    strikeInk = xfo_inkCount(strikeSpace, 160, h + 8);
    overInk = xfo_inkCount(overSpace, 160, h + 8);
    XQ_CHECK_MSG(plainInk == 0,
                 "无段格式的空格不应有墨（实得 %d）", plainInk);
    XQ_CHECK_MSG(strikeInk > 0,
                 "删除线段空格应绘出删除线墨迹（实得 %d）", strikeInk);
    XQ_CHECK_MSG(overInk > 0,
                 "上划线段空格应绘出上划线墨迹（实得 %d）", overInk);
    plainMaxY = xfo_inkRowMax(plainSpace, 160, h + 8, 0, h + 8);
    strikeMaxY = xfo_inkRowMax(strikeSpace, 160, h + 8, 0, h + 8);
    overMaxY = xfo_inkRowMax(overSpace, 160, h + 8, 0, h + 8);
    XQ_CHECK_MSG(plainMaxY < 0, "无段空格无墨行（实得 %d）", plainMaxY);
    XQ_CHECK_MSG(strikeMaxY > overMaxY,
                 "删除线的墨行应低于上划线：strike=%d over=%d", strikeMaxY,
                 overMaxY);

    /* 非空格字符同样按段画线（与字形墨迹共存时线仍可辨：删除线版
       的整幅墨量 > 无段版）。 */
    XTextControl_setPlainText(strike, "");
    XTextControl_setTextWidth(strike, 400);
    xfo_mergeInsertColors(strike, 1, -1, 0, 0u, 0, 0u);
    XTextControl_insertPlainText(strike, "B");
    XTextControl_setPlainText(over, "");
    XTextControl_setTextWidth(over, 400);
    xfo_mergeInsertColors(over, -1, 1, 0, 0u, 0, 0u);
    XTextControl_insertPlainText(over, "B");
    {
        int plainB = xfo_inkCount(plain, 160, h + 8);
        int strikeB = xfo_inkCount(strike, 160, h + 8);
        int overB = xfo_inkCount(over, 160, h + 8);
        /* 基线上 " " 与 "B" 的墨量不可直接比；改用「同字符两版对比」：
           strike "B" 与 over "B" 都必须比各自同位置的基线版多墨。 */
        XTextControl* baseB = XTextControl_create();
        int baseBInk;
        XQ_REQUIRE(baseB != NULL);
        XTextControl_setPlainText(baseB, "B");
        XTextControl_setTextWidth(baseB, 400);
        baseBInk = xfo_inkCount(baseB, 160, h + 8);
        XQ_CHECK_MSG(baseBInk > 0, "基线 'B' 应有字形墨迹（实得 %d）",
                     baseBInk);
        XQ_CHECK_MSG(strikeB > baseBInk,
                     "删除线段 'B' 墨量应多于基线：%d vs %d", strikeB,
                     baseBInk);
        XQ_CHECK_MSG(overB > baseBInk,
                     "上划线段 'B' 墨量应多于基线：%d vs %d", overB,
                     baseBInk);
        (void)plainB;
        XClassDelete((XClass*)baseB);
    }

    XClassDelete((XClass*)plain);
    XClassDelete((XClass*)strike);
    XClassDelete((XClass*)over);
    XClassDelete((XClass*)plainSpace);
    XClassDelete((XClass*)strikeSpace);
    XClassDelete((XClass*)overSpace);
}

/* ==== ⑰ [B6] 撤销后段回退含新属性（快照逐字段携带） ================== */

XQ_TEST(XTextEdit, editingInsertFormatSpanUndoRestoresNewAttributes)
{
    XTextControl* ctl = XTextControl_create();
    XTextControlFormatSpanInfo info;
    char* plain;
    XQ_REQUIRE(ctl != NULL);

    XTextControl_setPlainText(ctl, "");
    XTextControl_setTextWidth(ctl, 400);
    /* 键入带「绿色前景 + 青色背景 + 删除线 + 上划线」的 "XY"。 */
    xfo_mergeInsertColors(ctl, 1, 1, 1, 0xFF00FF00u, 1, 0xFF00FFFFu);
    XTextControl_insertPlainText(ctl, "XY");
    XMemset(&info, 0, sizeof(info));
    XQ_REQUIRE(XTextControl_formatSpanAt(ctl, 0, &info));
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK_MSG(info.foregroundSet == 1 && info.foreground == 0xFF00FF00u,
                 "键入段前景应为 0xFF00FF00（实得 set=%d 0x%08X）",
                 info.foregroundSet, (unsigned)info.foreground);
    XQ_CHECK_MSG(info.backgroundSet == 1 && info.background == 0xFF00FFFFu,
                 "键入段背景应为 0xFF00FFFF（实得 set=%d 0x%08X）",
                 info.backgroundSet, (unsigned)info.background);
    XQ_CHECK_MSG(info.strikeOut == 2 && info.overline == 2,
                 "键入段删除线/上划线应显式开（实得 %d/%d）", info.strikeOut,
                 info.overline);

    /* 撤销：文本与段一并消失。 */
    XTextControl_undo(ctl);
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "");
    XFree_System(plain);
    XQ_EQ_I64(XTextControl_formatSpanCount(ctl), 0);

    /* 重做重放插入：段摘要回退必须**含新属性**（快照逐字段携带，
       漏拷会让颜色/两线丢失）。 */
    XTextControl_redo(ctl);
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "XY");
    XFree_System(plain);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 0, &info),
                 "重做后段应恢复（快照重放）");
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK_MSG(info.foregroundSet == 1 && info.foreground == 0xFF00FF00u,
                 "重做后前景应回退（实得 set=%d 0x%08X）", info.foregroundSet,
                 (unsigned)info.foreground);
    XQ_CHECK_MSG(info.backgroundSet == 1 && info.background == 0xFF00FFFFu,
                 "重做后背景应回退（实得 set=%d 0x%08X）", info.backgroundSet,
                 (unsigned)info.background);
    XQ_CHECK_MSG(info.strikeOut == 2 && info.overline == 2,
                 "重做后删除线/上划线应回退（实得 %d/%d）", info.strikeOut,
                 info.overline);

    /* 删除+撤销的另一条链路：键入后删一个字符再撤销 ⇒ 被删区段快照
       恢复含新属性（xtc_commandCaptureRemovedSpans 的逐字段快照）。 */
    XTextControl_setCurrentCharFormat(ctl, 0);
    XTextControl_setTextInteractionFlags(
        ctl, (int)XTextControlInteraction_TextEditorInteraction |
                 (int)XTextControlInteraction_TextEditable);
    XTextControl_setTextCursor(ctl, 2, 1, false);
    XTextControl_cut(ctl);
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "X");
    XFree_System(plain);
    XTextControl_undo(ctl);
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "XY");
    XFree_System(plain);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 0, &info),
                 "删除撤销后段应恢复");
    XQ_CHECK_MSG(info.foregroundSet == 1 && info.foreground == 0xFF00FF00u &&
                     info.strikeOut == 2,
                 "删除撤销恢复的段应保留新属性（fg set=%d 0x%08X strike=%d）",
                 info.foregroundSet, (unsigned)info.foreground,
                 info.strikeOut);

    XClassDelete((XClass*)ctl);
}

/* ==== ⑱ [B6] 段表平移/切分/裁剪/合并均处理新属性 ====================== */

XQ_TEST(XTextEdit, editingInsertFormatSpanNewAttrsTableMaintenance)
{
    XTextControl* ctl = XTextControl_create();
    XTextControlFormatSpanInfo info;
    char* plain;
    XQ_REQUIRE(ctl != NULL);

    XTextControl_setPlainText(ctl, "");
    XTextControl_setTextWidth(ctl, 500);

    /* A) 切分（段内插入）：红色前景 + 删除线的 "OO" 段在位置 1 处插入
       基格式 'a' ⇒ 右半 [2,3) 必须仍带红色前景与删除线（
       xtc_formatSpansShiftInsert 的 right 逐字段复制）。 */
    xfo_mergeInsertColors(ctl, 1, -1, 1, 0xFFFF0000u, 0, 0u);
    XTextControl_insertPlainText(ctl, "OO");
    XTextControl_setCurrentCharFormat(ctl, 0);
    XTextControl_setTextCursor(ctl, 1, 1, false);
    XTextControl_insertPlainText(ctl, "a");
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "OaO");
    XFree_System(plain);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 0, &info),
                 "切分左半 [0,1) 应在段内");
    XQ_EQ_I64(info.end, 1);
    XQ_CHECK_MSG(info.foregroundSet == 1 && info.foreground == 0xFFFF0000u &&
                     info.strikeOut == 2,
                 "切分左半应保留新属性（fg set=%d 0x%08X strike=%d）",
                 info.foregroundSet, (unsigned)info.foreground,
                 info.strikeOut);
    XQ_CHECK_MSG(!XTextControl_formatSpanAt(ctl, 1, NULL),
                 "段内插入的 'a' 不得继承旧段");
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 2, &info),
                 "切分右半 [2,3) 应在段内");
    XQ_CHECK_MSG(info.foregroundSet == 1 && info.foreground == 0xFFFF0000u &&
                     info.strikeOut == 2,
                 "切分右半应保留新属性（fg set=%d 0x%08X strike=%d）",
                 info.foregroundSet, (unsigned)info.foreground,
                 info.strikeOut);

    /* B) 平移（段前插入）：段前插 "bb" ⇒ 段整体后移且属性不变。 */
    XTextControl_setTextCursor(ctl, 0, 0, false);
    XTextControl_insertPlainText(ctl, "bb");
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "bbOaO");
    XFree_System(plain);
    XQ_CHECK(!XTextControl_formatSpanAt(ctl, 1, NULL));
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 2, &info),
                 "原左半应后移到 [2,3)");
    XQ_CHECK_MSG(info.foreground == 0xFFFF0000u && info.strikeOut == 2,
                 "平移后的段应保留新属性（0x%08X strike=%d）",
                 (unsigned)info.foreground, info.strikeOut);

    /* C) 裁剪（删段首字符）：新文档 "XYZ" 整段带红前景+删除线，删掉
       段首 'X' ⇒ 段左界不动、长度 3→2，属性不变
       （xtc_formatSpansTrimRemove 按值保留段结构）。 */
    XTextControl_setPlainText(ctl, "");
    xfo_mergeInsertColors(ctl, 1, 0, 1, 0xFFFF0000u, 0, 0u);
    XTextControl_insertPlainText(ctl, "XYZ");
    XQ_REQUIRE(XTextControl_formatSpanCount(ctl) == 1);
    XTextControl_setCurrentCharFormat(ctl, 0);
    XTextControl_setTextInteractionFlags(
        ctl, (int)XTextControlInteraction_TextEditorInteraction |
                 (int)XTextControlInteraction_TextEditable);
    XTextControl_setTextCursor(ctl, 1, 0, false);
    XTextControl_cut(ctl);
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "YZ");
    XFree_System(plain);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 0, &info),
                 "裁剪后剩余 'YZ' 应仍在段内");
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK_MSG(info.foregroundSet == 1 && info.foreground == 0xFFFF0000u &&
                     info.strikeOut == 2,
                 "裁剪后的段应保留前景/删除线（set=%d 0x%08X strike=%d）",
                 info.foregroundSet, (unsigned)info.foreground,
                 info.strikeOut);

    /* D) 合并（相邻同格式段）：清空后键入两拍「同为红色前景」⇒ 归一
       合并为一段；再来一拍「红色前景 + 删除线」的 "Z" ⇒ 段数仍为 1
       （相接但删除线不同 ⇒ 不合并），且 Z 在段内、Y 位无删除线。
       反向：两拍同属性（红 + 删除线）⇒ 合并为一段（xtc_formatSpanSame
       逐字段含新属性是合并判据的一部分）。 */
    XTextControl_setPlainText(ctl, "");
    xfo_mergeInsertColors(ctl, 0, 0, 1, 0xFFFF0000u, 0, 0u);
    XTextControl_insertPlainText(ctl, "X");
    XTextControl_insertPlainText(ctl, "Y");
    XQ_CHECK_MSG(XTextControl_formatSpanCount(ctl) == 1,
                 "相邻同格式（同红前景）应合并为 1 段（实得 %d）",
                 XTextControl_formatSpanCount(ctl));
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(XTextControl_formatSpanAt(ctl, 1, &info));
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK_MSG(info.foregroundSet == 1 && info.foreground == 0xFFFF0000u,
                 "合并段应保留前景（set=%d 0x%08X）", info.foregroundSet,
                 (unsigned)info.foreground);

    xfo_mergeInsertColors(ctl, 1, 0, 1, 0xFFFF0000u, 0, 0u); /* +删除线 */
    XTextControl_insertPlainText(ctl, "Z");
    XQ_CHECK_MSG(XTextControl_formatSpanCount(ctl) == 2,
                 "删除线不同的相接段**不得**合并（实得 %d 段）",
                 XTextControl_formatSpanCount(ctl));
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(XTextControl_formatSpanAt(ctl, 2, &info));
    XQ_EQ_I64(info.end, 3);
    XQ_CHECK_MSG(info.strikeOut == 2 && info.foreground == 0xFFFF0000u,
                 "Z 段应为删除线 + 红前景（strike=%d 0x%08X）", info.strikeOut,
                 (unsigned)info.foreground);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(XTextControl_formatSpanAt(ctl, 0, &info));
    XQ_CHECK_MSG(info.strikeOut == 0,
                 "前段不得被并出删除线（实得 strike=%d）", info.strikeOut);

    /* 同属性两拍（红 + 删除线）⇒ 合并为 1 段。 */
    XTextControl_setPlainText(ctl, "");
    xfo_mergeInsertColors(ctl, 1, 0, 1, 0xFF00FF00u, 0, 0u);
    XTextControl_insertPlainText(ctl, "Q");
    XTextControl_insertPlainText(ctl, "R");
    XQ_CHECK_MSG(XTextControl_formatSpanCount(ctl) == 1,
                 "相邻同格式（同前景+删除线）应合并为 1 段（实得 %d）",
                 XTextControl_formatSpanCount(ctl));
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(XTextControl_formatSpanAt(ctl, 1, &info));
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK_MSG(info.foreground == 0xFF00FF00u && info.strikeOut == 2,
                 "合并段应保留新属性（0x%08X strike=%d）",
                 (unsigned)info.foreground, info.strikeOut);

    /* 不同背景色两拍 ⇒ **不得**合并（背景进同一合并判据）。 */
    XTextControl_setPlainText(ctl, "");
    xfo_mergeInsertColors(ctl, 0, 0, 0, 0u, 1, 0xFF102030u);
    XTextControl_insertPlainText(ctl, "U");
    xfo_mergeInsertColors(ctl, 0, 0, 0, 0u, 1, 0xFF405060u);
    XTextControl_insertPlainText(ctl, "V");
    XQ_CHECK_MSG(XTextControl_formatSpanCount(ctl) == 2,
                 "背景色不同的相接段**不得**合并（实得 %d 段）",
                 XTextControl_formatSpanCount(ctl));
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(XTextControl_formatSpanAt(ctl, 0, &info));
    XQ_CHECK_MSG(info.backgroundSet == 1 && info.background == 0xFF102030u,
                 "U 段背景应为 0xFF102030（实得 set=%d 0x%08X）",
                 info.backgroundSet, (unsigned)info.background);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(XTextControl_formatSpanAt(ctl, 1, &info));
    XQ_CHECK_MSG(info.backgroundSet == 1 && info.background == 0xFF405060u,
                 "V 段背景应为 0xFF405060（实得 set=%d 0x%08X）",
                 info.backgroundSet, (unsigned)info.background);

    /* E) 合并判据**逐字段**钉住（复核 2026-12-08）：xtc_formatSpanSame 的
       6 个新字段比较——foregroundSet 位、foreground 值、backgroundSet 位、
       background 值、strikeOut、overline——每一种「仅该字段不同」的相接
       两段都必须分成 2 段（任何一处比较被删，本小节对应用例即红）。
       D 段已覆盖 strikeOut 与 background 值，这里补其余四种。 */

    /* E1 前景**值**不同（红 vs 绿）：不得合并——若合并，后键入的绿色
       会被前段红色吞掉（xtc_formatSpanSame 注释警告的正是此形态）。
       每个 E 子用例先用 setCurrentCharFormat(ctl,0) 清空插入格式，
       保证两段**除被测字段外**逐字段相同（否则残留属性会掩盖该比较）。 */
    XTextControl_setPlainText(ctl, "");
    XTextControl_setCurrentCharFormat(ctl, 0);
    xfo_mergeInsertColors(ctl, -1, -1, 1, 0xFFFF0000u, 0, 0u);
    XTextControl_insertPlainText(ctl, "a");
    XTextControl_setCurrentCharFormat(ctl, 0);
    xfo_mergeInsertColors(ctl, -1, -1, 1, 0xFF00FF00u, 0, 0u);
    XTextControl_insertPlainText(ctl, "b");
    XQ_CHECK_MSG(XTextControl_formatSpanCount(ctl) == 2,
                 "前景值不同（红/绿）的相接段**不得**合并（实得 %d 段）",
                 XTextControl_formatSpanCount(ctl));
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(XTextControl_formatSpanAt(ctl, 0, &info));
    XQ_EQ_I64(info.end, 1);
    XQ_CHECK_MSG(info.foregroundSet == 1 && info.foreground == 0xFFFF0000u,
                 "a 段前景应为红（实得 set=%d 0x%08X）", info.foregroundSet,
                 (unsigned)info.foreground);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 1, &info),
                 "绿色 b 段应独立存在（不得被红段吞并）");
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK_MSG(info.foregroundSet == 1 && info.foreground == 0xFF00FF00u,
                 "b 段前景应为绿（实得 set=%d 0x%08X）", info.foregroundSet,
                 (unsigned)info.foreground);

    /* E2 前景 **has 位**不同：一段显式设透明黑（0x00000000 是合法 ARGB，
       has 位是唯一「设没设」判据，见结构体注释），另一段未设前景但
       同为下划线（保证两段都存在）⇒ has 位不同不得合并；删掉
       foregroundSet 位比较时两段颜色值同为 0 ⇒ 会被并成一段。 */
    XTextControl_setPlainText(ctl, "");
    XTextControl_setCurrentCharFormat(ctl, 0);
    xfo_mergeInsertColors(ctl, -1, -1, 1, 0x00000000u, 0, 0u);
    xfo_mergeInsertFormat(ctl, NULL, 0, 0, -1, 1); /* 下划线 */
    XTextControl_insertPlainText(ctl, "c");
    XTextControl_setCurrentCharFormat(ctl, 0);
    xfo_mergeInsertFormat(ctl, NULL, 0, 0, -1, 1); /* 仅下划线 */
    XTextControl_insertPlainText(ctl, "d");
    XQ_CHECK_MSG(XTextControl_formatSpanCount(ctl) == 2,
                 "前景 has 位不同的相接段**不得**合并（实得 %d 段）",
                 XTextControl_formatSpanCount(ctl));
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 0, &info),
                 "显式透明黑前景的 c 段应存在");
    XQ_EQ_I64(info.end, 1);
    XQ_CHECK_MSG(info.foregroundSet == 1 && info.foreground == 0x00000000u,
                 "c 段应带前景 has 位且色值为 0（实得 set=%d 0x%08X）",
                 info.foregroundSet, (unsigned)info.foreground);
    XQ_CHECK_MSG(info.underline == 2, "c 段下划线应显式开（实得 %d）",
                 info.underline);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 1, &info),
                 "仅下划线的 d 段应独立存在");
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK_MSG(info.foregroundSet == 0,
                 "d 段不得被并出前景 has 位（实得 %d）", info.foregroundSet);
    XQ_CHECK_MSG(info.underline == 2, "d 段下划线应显式开（实得 %d）",
                 info.underline);

    /* E3 背景 **has 位**不同（显式透明黑 vs 未设，其余同为下划线）：
       同上，不得合并。 */
    XTextControl_setPlainText(ctl, "");
    XTextControl_setCurrentCharFormat(ctl, 0);
    xfo_mergeInsertColors(ctl, -1, -1, 0, 0u, 1, 0x00000000u);
    xfo_mergeInsertFormat(ctl, NULL, 0, 0, -1, 1);
    XTextControl_insertPlainText(ctl, "e");
    XTextControl_setCurrentCharFormat(ctl, 0);
    xfo_mergeInsertFormat(ctl, NULL, 0, 0, -1, 1);
    XTextControl_insertPlainText(ctl, "f");
    XQ_CHECK_MSG(XTextControl_formatSpanCount(ctl) == 2,
                 "背景 has 位不同的相接段**不得**合并（实得 %d 段）",
                 XTextControl_formatSpanCount(ctl));
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 0, &info),
                 "显式透明黑背景的 e 段应存在");
    XQ_EQ_I64(info.end, 1);
    XQ_CHECK_MSG(info.backgroundSet == 1 && info.background == 0x00000000u,
                 "e 段应带背景 has 位且色值为 0（实得 set=%d 0x%08X）",
                 info.backgroundSet, (unsigned)info.background);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK_MSG(XTextControl_formatSpanAt(ctl, 1, &info),
                 "仅下划线的 f 段应独立存在");
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK_MSG(info.backgroundSet == 0,
                 "f 段不得被并出背景 has 位（实得 %d）", info.backgroundSet);

    /* E4 上划线三态不同（显式开 vs 未设，其余同为红前景）：
       不得合并。 */
    XTextControl_setPlainText(ctl, "");
    XTextControl_setCurrentCharFormat(ctl, 0);
    xfo_mergeInsertColors(ctl, -1, 1, 1, 0xFFFF0000u, 0, 0u);
    XTextControl_insertPlainText(ctl, "g");
    XTextControl_setCurrentCharFormat(ctl, 0);
    xfo_mergeInsertColors(ctl, -1, -1, 1, 0xFFFF0000u, 0, 0u);
    XTextControl_insertPlainText(ctl, "h");
    XQ_CHECK_MSG(XTextControl_formatSpanCount(ctl) == 2,
                 "上划线不同的相接段**不得**合并（实得 %d 段）",
                 XTextControl_formatSpanCount(ctl));
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(XTextControl_formatSpanAt(ctl, 0, &info));
    XQ_EQ_I64(info.end, 1);
    XQ_CHECK_MSG(info.overline == 2 && info.foreground == 0xFFFF0000u,
                 "g 段应为上划线+红前景（实得 overline=%d 0x%08X）",
                 info.overline, (unsigned)info.foreground);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(XTextControl_formatSpanAt(ctl, 1, &info));
    XQ_EQ_I64(info.end, 2);
    XQ_CHECK_MSG(info.overline == 0 && info.foreground == 0xFFFF0000u,
                 "h 段不得被并出上划线（实得 overline=%d 0x%08X）",
                 info.overline, (unsigned)info.foreground);

    XClassDelete((XClass*)ctl);
}

#endif /* XGUI_ON && XTEXTDOCUMENT_ON */
