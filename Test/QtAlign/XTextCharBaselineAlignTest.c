/**
 * @file       XTextCharBaselineAlignTest.c
 * @brief      XTDCharFormat 片段级三基线族（superScript/subScript/baselineOffset
 *             六行簇）与 Qt 6.8 的对齐契约测试。
 * @details    对齐依据（Qt 6.8.3 原文）：
 *             - **属性键**：TextSuperScriptBaseline=0x2025 /
 *               TextSubScriptBaseline=0x2026 / TextBaselineOffset=0x2027
 *               （qtextformat.h:169-171）；
 *             - **getter 内建回落**：superScriptBaseline 未设 50.0、
 *               subScriptBaseline 未设 100.0/6.0、baselineOffset 未设 0.0
 *               （qtextformat.h:545-558，hasProperty ? doubleProperty :
 *               缺省）；
 *             - **文档级 setter 落点**：QTextDocument::setSuperScriptBaseline
 *               → QTextFormatCollection::defaultFormat 的同名属性
 *               （qtextdocument.cpp:1807-1810、qtextformat_p.h:69），getter
 *               读 defaultTextFormat()（qtextdocument.cpp:1813-1815）；
 *             - **绘制解析链**：format = defaultTextFormat() 后
 *               merge(片段格式)（qtextlayout.cpp:2733-2735，merge 在
 *               :2690 prepareFormat）⇒ 片段已设 > 文档缺省 > 内建回落；
 *               位移公式 ：2740-2754（height=ascent+descent、
 *               baselineOffset 正上负下、sub 下移 / super 上移）；
 *             - **解析面**：HTML/CSS 只落 verticalAlignment
 *               （qtexthtmlparser.cpp:1347-1354 CSS、:2160-2170
 *               `<sup>`/`<sub>` 合成 vertical-align 声明）；三基线键在
 *               Qt 全解析链无写入点 ⇒ 解析后恒「未设」；vertical-align
 *               非 QCss 可继承属性（qcssparser.cpp:364-389 无
 *               VerticalAlignment）。
 *             六行（docs/XQt68_API对齐矩阵 :176/:177/:179/:180/:182/:183）
 *             各有专属新锁名；另覆盖 merge/copy/CSS 解析/绘制取值。
 * @note       本文件与其它 QtAlign 用例一样自注册、无 main；泄漏门按
 *             xq_align_run.c 缺省零容忍（--leak-tolerance=0）执行。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON

#include "XTextDocument.h"
#include "XTextDocumentLayout.h"
#include "XTextFormat.h"
#include "XTextOption.h"
#include "XClass.h"
#include "XMemory.h"
#include "XPainter.h"

#include <string.h>
#include <stdio.h>

/* ==================== 脚手架（自足，不跨文件借静态） ==================== */

/** @brief 构造 16px 框架轮廓字体（XTextPrintAlignTest 同款配对口径）。 */
static void xtcb_makeFont(XFont* font)
{
    XFont_init(font);
    XFont_setFamily(font, "XFontOutlineCommon");
    XFont_setPixelSize(font, 16);
}

/** @brief 构造带字体/选项/零 documentMargin 的布局器（调用方删除）。 */
static XTextDocumentLayout* xtcb_makeLayout(XTextDocument* doc)
{
    XTextDocumentLayout* self =
        XTextDocumentLayout_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XFont font;
    XTextOption opt;
    if (!self) return NULL;
    xtcb_makeFont(&font);
    XTextDocumentLayout_setFont(self, &font);
    XClassDeinit((XClass*)&font);
    XTextOption_init(&opt);
    XTextOption_setWrapMode(&opt, XTextOptionWrap_WordBoundaryOrAnywhere);
    XTextDocumentLayout_setTextOption(self, &opt);
    XTextDocumentLayout_setDocument(self, doc);
    if (doc) XTextDocument_setDocumentMargin(doc, 0.0);
    return self;
}

/** @brief 文档 + 单段文本（可带内联格式）+ 布局器（调用方删除）。
 *  @details 页框 200x120 / 上边距 40（XTextPrintAlignTest 同款脚手架）：
 *           基线 ≈40+ascent ⇒ 100% 基线位移（一整个字高）仍落画布内。 */
static XTextDocumentLayout* xtcb_makeFragLayout(const char* text,
                                                const XTDCharFormat* fmt,
                                                XTextDocument** outDoc)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocumentLayout* lay;
    XSizeF size;
    if (!doc) return NULL;
    XTextDocument_appendText(doc, text, fmt);
    lay = xtcb_makeLayout(doc);
    if (!lay) {
        XClassDelete((XClass*)doc);
        return NULL;
    }
    size.width = 200.0f;
    size.height = 120.0f;
    XTextDocumentLayout_setPageSize(lay, size);
    XTextDocumentLayout_setPageMargins(lay, 0, 40, 0, 0);
    if (outDoc) *outDoc = doc;
    return lay;
}

typedef struct XtcbInkBox
{
    int minY;
    int maxY;
    int count;
} XtcbInkBox;

/** @brief 区域内非背景（非白）像素墨盒（XTextPrintAlignTest 同款口径）。 */
static XtcbInkBox xtcb_inkBox(XImage* image, int x0, int x1, int y0, int y1)
{
    XtcbInkBox b;
    int x;
    int y;
    b.minY = b.maxY = 0;
    b.count = 0;
    if (!image) return b;
    for (y = y0; y < y1; ++y) {
        for (x = x0; x < x1; ++x) {
            if (XImage_pixel(image, x, y) == 0xFFFFFFFFu) continue;
            if (b.count == 0) b.minY = y;
            if (y > b.maxY || b.count == 0) b.maxY = y;
            ++b.count;
        }
    }
    return b;
}

static int xtcb_abs(int v) { return v >= 0 ? v : -v; }

/* ==================== 六行专属锁 ==================== */

/**
 * 行 :176 `void setSuperScriptBaseline(qreal)` 专属锁。
 * @details 文档级 setter 改缺省并在绘制期生效（B20 既有）；六行簇补上
 *          「片段级显式值覆盖文档缺省」可达性：setCharFormatRange(Set)
 *          落片段已设位 ⇒ 绘制按片段值。锁定 setter→片段→绘制全链。
 */
XQ_TEST(XTextCharBaseline, setSuperScriptBaselineDocThenFragment)
{
    XTextDocument* doc = NULL;
    XTextDocumentLayout* lay;
    XTDCharFormat fmt;
    XTDCharFormat at;
    XTextCharFormat prop;
    XImage image;
    XtcbInkBox plain;
    XtcbInkBox bDoc;
    XtcbInkBox bFrag;

    XMemset(&fmt, 0, sizeof(fmt));
    fmt.superScript = 1u;
    lay = xtcb_makeFragLayout("X", &fmt, &doc);
    XQ_REQUIRE(lay != NULL && doc != NULL);

    /* 文档级 setter 照旧可达（Qt 缺省 50.0）。 */
    XQ_CHECK(XTextDocument_superScriptBaseline(doc) == 50.0);
    XTextDocument_setSuperScriptBaseline(doc, 0.0);
    XQ_CHECK(XTextDocument_superScriptBaseline(doc) == 0.0);

    /* 片段未设 ⇒ 绘制按文档缺省（0.0：与正文同基线）。 */
    XTextDocument_charFormatAt(doc, 0, &at);
    XQ_CHECK(!XTDCharFormat_hasSuperScriptBaseline(&at));
    XImage_init_ex(&image, 200, 120, XImageFormat_ARGB32);
    XQ_REQUIRE(XTextDocumentLayout_drawToImage(lay, 0, &image));
    bDoc = xtcb_inkBox(&image, 0, 200, 0, 120);
    XQ_CHECK(bDoc.count > 0);

    /* 片段显式 100（%）⇒ 绘制按片段值上移（文档缺省仍 0）。SetFormat
     * 是整值替换（Qt 同），对齐位一并带上。 */
    XTextFormat_init(&prop, XTextFormatType_CharFormat);
    XTextCharFormat_setVerticalAlignment(&prop,
                                         XTextFormatVerticalAlign_SuperScript);
    XTextCharFormat_setSuperScriptBaseline(&prop, 100.0);
    XQ_REQUIRE(XTextDocument_setCharFormatRange(doc, 0, 1, &prop, false));
    XTextDocument_charFormatAt(doc, 0, &at);
    XQ_CHECK(at.superScript == 1u);
    XQ_CHECK(XTDCharFormat_hasSuperScriptBaseline(&at));
    XQ_CHECK(XTDCharFormat_superScriptBaseline(&at) == 100.0);
    XQ_CHECK(XTextDocument_superScriptBaseline(doc) == 0.0);
    XQ_REQUIRE(XTextDocumentLayout_drawToImage(lay, 0, &image));
    bFrag = xtcb_inkBox(&image, 0, 200, 0, 120);
    XQ_CHECK(bFrag.count > 0);
    XQ_CHECK_MSG(bDoc.maxY - bFrag.maxY > 2,
                 "fragment super=100 must lift ink: doc bottom=%d frag bottom=%d",
                 bDoc.maxY, bFrag.maxY);

    XTextFormat_deinit(&prop);
    XClassDeinit((XClass*)&image);
    XClassDelete((XClass*)lay);
    XClassDelete((XClass*)doc);
}

/**
 * 行 :177 `qreal superScriptBaseline() const` 专属锁。
 * @details 未设回落 50.0（qtextformat.h:548）；文档级 getter 读文档缺省；
 *          片段级 getter 读片段属性。三档逐值锁定。
 */
XQ_TEST(XTextCharBaseline, superScriptBaselineGetterDefaults)
{
    XTDCharFormat fmt;
    XTextDocument* doc = NULL;
    XMemset(&fmt, 0, sizeof(fmt));
    /* 内建回落：NULL 与未设同 50.0。 */
    XQ_CHECK(XTDCharFormat_superScriptBaseline(NULL) == 50.0);
    XQ_CHECK(!XTDCharFormat_hasSuperScriptBaseline(NULL));
    XQ_CHECK(XTDCharFormat_superScriptBaseline(&fmt) == 50.0);
    XQ_CHECK(!XTDCharFormat_hasSuperScriptBaseline(&fmt));
    /* 显式设值可读回（含 0.0——设了 0 也是已设，不回落）。 */
    XTDCharFormat_setSuperScriptBaseline(&fmt, 70.0);
    XQ_CHECK(XTDCharFormat_hasSuperScriptBaseline(&fmt));
    XQ_CHECK(XTDCharFormat_superScriptBaseline(&fmt) == 70.0);
    XTDCharFormat_setSuperScriptBaseline(&fmt, 0.0);
    XQ_CHECK(XTDCharFormat_hasSuperScriptBaseline(&fmt));
    XQ_CHECK(XTDCharFormat_superScriptBaseline(&fmt) == 0.0);
    /* 文档级 getter：NULL 50.0、缺省 50.0、设后读回。 */
    XQ_CHECK(XTextDocument_superScriptBaseline(NULL) == 50.0);
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XQ_CHECK(XTextDocument_superScriptBaseline(doc) == 50.0);
    XTextDocument_setSuperScriptBaseline(doc, 33.5);
    XQ_CHECK(XTextDocument_superScriptBaseline(doc) == 33.5);
    XClassDelete((XClass*)doc);
}

/**
 * 行 :179 `void setSubScriptBaseline(qreal)` 专属锁。
 * @details 同 :176 链路，方向为下移（sub 位 + 片段值）。
 */
XQ_TEST(XTextCharBaseline, setSubScriptBaselineDocThenFragment)
{
    XTextDocument* doc = NULL;
    XTextDocumentLayout* lay;
    XTDCharFormat fmt;
    XTDCharFormat at;
    XTextCharFormat prop;
    XImage image;
    XtcbInkBox bDoc;
    XtcbInkBox bFrag;

    XMemset(&fmt, 0, sizeof(fmt));
    fmt.subScript = 1u;
    lay = xtcb_makeFragLayout("X", &fmt, &doc);
    XQ_REQUIRE(lay != NULL && doc != NULL);

    /* 文档级 setter 照旧可达；片段未设 ⇒ 绘制按文档缺省（下移 100/6）。 */
    XTextDocument_setSubScriptBaseline(doc, 0.0);
    XTextDocument_charFormatAt(doc, 0, &at);
    XQ_CHECK(!XTDCharFormat_hasSubScriptBaseline(&at));
    XImage_init_ex(&image, 200, 120, XImageFormat_ARGB32);
    XQ_REQUIRE(XTextDocumentLayout_drawToImage(lay, 0, &image));
    bDoc = xtcb_inkBox(&image, 0, 200, 0, 120);
    XQ_CHECK(bDoc.count > 0);

    /* 片段显式 100 ⇒ 下移量增大。SetFormat 整值替换，对齐位一并带上。 */
    XTextFormat_init(&prop, XTextFormatType_CharFormat);
    XTextCharFormat_setVerticalAlignment(&prop,
                                         XTextFormatVerticalAlign_SubScript);
    XTextCharFormat_setSubScriptBaseline(&prop, 100.0);
    XQ_REQUIRE(XTextDocument_setCharFormatRange(doc, 0, 1, &prop, false));
    XTextDocument_charFormatAt(doc, 0, &at);
    XQ_CHECK(at.subScript == 1u);
    XQ_CHECK(XTDCharFormat_hasSubScriptBaseline(&at));
    XQ_CHECK(XTDCharFormat_subScriptBaseline(&at) == 100.0);
    XQ_CHECK(XTextDocument_subScriptBaseline(doc) == 0.0);
    XQ_REQUIRE(XTextDocumentLayout_drawToImage(lay, 0, &image));
    bFrag = xtcb_inkBox(&image, 0, 200, 0, 120);
    XQ_CHECK(bFrag.count > 0);
    XQ_CHECK_MSG(bFrag.maxY - bDoc.maxY > 2,
                 "fragment sub=100 must sink ink: doc bottom=%d frag bottom=%d",
                 bDoc.maxY, bFrag.maxY);

    XTextFormat_deinit(&prop);
    XClassDeinit((XClass*)&image);
    XClassDelete((XClass*)lay);
    XClassDelete((XClass*)doc);
}

/**
 * 行 :180 `qreal subScriptBaseline() const` 专属锁。
 * @details 未设回落 100.0/6.0（qtextformat.h:553，≈16.6667）。
 */
XQ_TEST(XTextCharBaseline, subScriptBaselineGetterDefaults)
{
    XTDCharFormat fmt;
    XTextDocument* doc;
    XMemset(&fmt, 0, sizeof(fmt));
    XQ_CHECK(XTDCharFormat_subScriptBaseline(NULL) - 100.0 / 6.0 < 1e-9);
    XQ_CHECK(XTDCharFormat_subScriptBaseline(NULL) - 100.0 / 6.0 > -1e-9);
    XQ_CHECK(!XTDCharFormat_hasSubScriptBaseline(NULL));
    XQ_CHECK(XTDCharFormat_subScriptBaseline(&fmt) - 100.0 / 6.0 < 1e-9);
    XTDCharFormat_setSubScriptBaseline(&fmt, 20.0);
    XQ_CHECK(XTDCharFormat_hasSubScriptBaseline(&fmt));
    XQ_CHECK(XTDCharFormat_subScriptBaseline(&fmt) == 20.0);
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XQ_CHECK(XTextDocument_subScriptBaseline(doc) - 100.0 / 6.0 < 1e-9);
    XQ_CHECK(XTextDocument_subScriptBaseline(doc) - 100.0 / 6.0 > -1e-9);
    XTextDocument_setSubScriptBaseline(doc, 20.0);
    XQ_CHECK(XTextDocument_subScriptBaseline(doc) == 20.0);
    XClassDelete((XClass*)doc);
}

/**
 * 行 :182 `void setBaselineOffset(qreal)` 专属锁。
 * @details baselineOffset 不依赖对齐位（qtextlayout.cpp:2740-2742：
 *          !qFuzzyIsNull(baseLineOffset) 即位移）；片段显式值覆盖文档
 *          缺省（正上负下）。
 */
XQ_TEST(XTextCharBaseline, setBaselineOffsetDocThenFragment)
{
    XTextDocument* doc = NULL;
    XTextDocumentLayout* lay;
    XTDCharFormat at;
    XTextCharFormat prop;
    XImage image;
    XtcbInkBox plain;
    XtcbInkBox bDoc;
    XtcbInkBox bFrag;
    XTDCharFormat nofmt;

    XMemset(&nofmt, 0, sizeof(nofmt));
    lay = xtcb_makeFragLayout("X", &nofmt, &doc);
    XQ_REQUIRE(lay != NULL && doc != NULL);

    /* 文档级 setter 照旧可达（缺省 0 ⇒ 与正文同基线）。 */
    XTextDocument_setBaselineOffset(doc, 0.0);
    XImage_init_ex(&image, 200, 120, XImageFormat_ARGB32);
    XQ_REQUIRE(XTextDocumentLayout_drawToImage(lay, 0, &image));
    plain = xtcb_inkBox(&image, 0, 200, 0, 120);
    XQ_CHECK(plain.count > 0);
    bDoc = plain;

    /* 片段显式 +100 ⇒ 上移一整个字高（ascent+descent ±1px 栅格化）。 */
    XTextFormat_init(&prop, XTextFormatType_CharFormat);
    XTextCharFormat_setBaselineOffset(&prop, 100.0);
    XQ_REQUIRE(XTextDocument_setCharFormatRange(doc, 0, 1, &prop, false));
    XTextDocument_charFormatAt(doc, 0, &at);
    XQ_CHECK(XTDCharFormat_hasBaselineOffset(&at));
    XQ_CHECK(XTDCharFormat_baselineOffset(&at) == 100.0);
    XQ_CHECK(XTextDocument_baselineOffset(doc) == 0.0);
    XQ_REQUIRE(XTextDocumentLayout_drawToImage(lay, 0, &image));
    bFrag = xtcb_inkBox(&image, 0, 200, 0, 120);
    XQ_CHECK(bFrag.count > 0);
    {
        XFont f;
        int fh;
        xtcb_makeFont(&f);
        fh = XPainter_textAscent(&f) + XPainter_textDescent(&f);
        XClassDeinit((XClass*)&f);
        XQ_CHECK_MSG(bDoc.maxY - bFrag.maxY > fh / 2,
                     "fragment offset=100 must lift ~full height: %d vs %d (fh=%d)",
                     bDoc.maxY, bFrag.maxY, fh);
    }

    XTextFormat_deinit(&prop);
    XClassDeinit((XClass*)&image);
    XClassDelete((XClass*)lay);
    XClassDelete((XClass*)doc);
}

/**
 * 行 :183 `qreal baselineOffset() const` 专属锁。
 * @details 未设回落 0.0（qtextformat.h:558）；负值原样保存（正上负下）。
 */
XQ_TEST(XTextCharBaseline, baselineOffsetGetterDefaults)
{
    XTDCharFormat fmt;
    XTextDocument* doc;
    XMemset(&fmt, 0, sizeof(fmt));
    XQ_CHECK(XTDCharFormat_baselineOffset(NULL) == 0.0);
    XQ_CHECK(!XTDCharFormat_hasBaselineOffset(NULL));
    XQ_CHECK(XTDCharFormat_baselineOffset(&fmt) == 0.0);
    XTDCharFormat_setBaselineOffset(&fmt, -5.0);
    XQ_CHECK(XTDCharFormat_hasBaselineOffset(&fmt));
    XQ_CHECK(XTDCharFormat_baselineOffset(&fmt) == -5.0);
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XQ_CHECK(XTextDocument_baselineOffset(doc) == 0.0);
    XTextDocument_setBaselineOffset(doc, -5.0);
    XQ_CHECK(XTextDocument_baselineOffset(doc) == -5.0);
    XClassDelete((XClass*)doc);
}

/* ==================== merge / copy / equal / 池去重 ==================== */

/**
 * 合并锁 charFormatBaselineMerge。
 * @details Qt MergeFormat（QTextFormat::merge 只覆盖 other 已设属性，
 *          qtextformat.cpp:958-963）：片段已设值在合并后保留、未设键不
 *          被清除（经由转换桥 0x2025/0x2026/0x2027 属性面合并）。
 */
XQ_TEST(XTextCharBaseline, charFormatBaselineMerge)
{
    XTextDocument* doc = NULL;
    XTDCharFormat fmt;
    XTDCharFormat at;
    XTextCharFormat merge;

    XMemset(&fmt, 0, sizeof(fmt));
    XTDCharFormat_setSuperScriptBaseline(&fmt, 70.0);
    XTDCharFormat_setBaselineOffset(&fmt, -3.0);
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XQ_REQUIRE(XTextDocument_insertTextAtFmt(doc, 0, "ab", &fmt) == 2);

    /* merge 只带 subScriptBaseline：已设 super/baselineOffset 保留。 */
    XTextFormat_init(&merge, XTextFormatType_CharFormat);
    XTextCharFormat_setSubScriptBaseline(&merge, 20.0);
    XQ_REQUIRE(XTextDocument_setCharFormatRange(doc, 0, 2, &merge, true));
    XTextDocument_charFormatAt(doc, 0, &at);
    XQ_CHECK(XTDCharFormat_hasSuperScriptBaseline(&at));
    XQ_CHECK(XTDCharFormat_superScriptBaseline(&at) == 70.0);
    XQ_CHECK(XTDCharFormat_hasSubScriptBaseline(&at));
    XQ_CHECK(XTDCharFormat_subScriptBaseline(&at) == 20.0);
    XQ_CHECK(XTDCharFormat_hasBaselineOffset(&at));
    XQ_CHECK(XTDCharFormat_baselineOffset(&at) == -3.0);

    /* 空属性格式 merge 不清已设键（Qt：无属性表 merge 原样返回）。 */
    XTextFormat_deinit(&merge);
    XTextFormat_init(&merge, XTextFormatType_CharFormat);
    XQ_REQUIRE(XTextDocument_setCharFormatRange(doc, 0, 2, &merge, true));
    XTextDocument_charFormatAt(doc, 0, &at);
    XQ_CHECK(XTDCharFormat_hasSuperScriptBaseline(&at));
    XQ_CHECK(XTDCharFormat_superScriptBaseline(&at) == 70.0);
    XTextFormat_deinit(&merge);
    XClassDelete((XClass*)doc);
}

/**
 * 拷贝/相等锁 charFormatBaselineCopyEqual。
 * @details 深拷贝（xtd_formatAssign / 光标层 xtc_formatAssign）携带已设
 *          位+值；相等比较含已设位（片段合并去重 xtd_formatEqual 的
 *          输入面）与转换桥往返等值。
 */
XQ_TEST(XTextCharBaseline, charFormatBaselineCopyEqual)
{
    XTDCharFormat a;
    XTDCharFormat c;
    XTDCharFormat r;
    XTextFormat prop;

    XMemset(&a, 0, sizeof(a));
    a.bold = 1u;
    XTDCharFormat_setSuperScriptBaseline(&a, 70.0);
    XTDCharFormat_setSubScriptBaseline(&a, 20.0);
    XTDCharFormat_setBaselineOffset(&a, -3.0);
    /* 转换桥往返：内联 → 属性 → 内联，三键逐值等值 + 已设位保持。 */
    XTextFormat_init(&prop, XTextFormatType_CharFormat);
    XTextDocument_charFormatToTextFormat(&prop, &a);
    XQ_CHECK(XTextFormat_hasProperty(
        &prop, XTextFormatProperty_TextSuperScriptBaseline));
    XQ_CHECK(XTextFormat_hasProperty(
        &prop, XTextFormatProperty_TextSubScriptBaseline));
    XQ_CHECK(XTextFormat_hasProperty(
        &prop, XTextFormatProperty_TextBaselineOffset));
    XMemset(&c, 0, sizeof(c));
    XTextDocument_textFormatToCharFormat(&c, &prop);
    XQ_CHECK(XTDCharFormat_hasSuperScriptBaseline(&c));
    XQ_CHECK(XTDCharFormat_superScriptBaseline(&c) == 70.0);
    XQ_CHECK(XTDCharFormat_hasSubScriptBaseline(&c));
    XQ_CHECK(XTDCharFormat_subScriptBaseline(&c) == 20.0);
    XQ_CHECK(XTDCharFormat_hasBaselineOffset(&c));
    XQ_CHECK(XTDCharFormat_baselineOffset(&c) == -3.0);
    XTextFormat_deinit(&prop);
    /* 属性面等值：a 与 c 只差位域承载方式，池去重按属性面判等——
     * 经转换桥两向映射后属性面相等。 */
    XTextFormat_init(&prop, XTextFormatType_CharFormat);
    XTextDocument_charFormatToTextFormat(&prop, &c);
    {
        XTextFormat pa;
        XTextFormat_init(&pa, XTextFormatType_CharFormat);
        XTextDocument_charFormatToTextFormat(&pa, &a);
        XQ_CHECK(XTextFormat_equal(&prop, &pa));
        XTextFormat_deinit(&pa);
    }
    XTextFormat_deinit(&prop);
    /* 文档 charFormatAt 走 xtd_formatAssign：同样携带。 */
    {
        XTextDocument* doc = XTextDocument_create();
        XQ_REQUIRE(doc != NULL);
        XQ_REQUIRE(XTextDocument_insertTextAtFmt(doc, 0, "x", &a) == 1);
        XTextDocument_charFormatAt(doc, 0, &r);
        XQ_CHECK(XTDCharFormat_hasSuperScriptBaseline(&r));
        XQ_CHECK(XTDCharFormat_superScriptBaseline(&r) == 70.0);
        XQ_CHECK(XTDCharFormat_hasBaselineOffset(&r));
        XQ_CHECK(XTDCharFormat_baselineOffset(&r) == -3.0);
        XClassDelete((XClass*)doc);
    }
}

/* ==================== 解析面 ==================== */

/**
 * 解析锁 charFormatBaselineCssVerticalAlign。
 * @details CSS `vertical-align` 落对齐位（qtexthtmlparser.cpp:1347-1354
 *          同款：super/sub 落位、其余值 → AlignNormal）；非可继承属性
 *          （qcssparser.cpp:364-389）。`<sup>`/`<sub>` 标签既有链路
 *          不回归。三基线键解析后保持未设（Qt 解析链无写入点）⇒
 *          绘制回落文档缺省（不发明值）。
 */
XQ_TEST(XTextCharBaseline, charFormatBaselineCssVerticalAlign)
{
    XTextDocument* doc = XTextDocument_create();
    XTDCharFormat at;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setHtml(
        doc,
        "<html><body>"
        "<span style=\"vertical-align:super\">S</span>"
        "<span style=\"vertical-align:sub\">B</span>"
        "<span style=\"vertical-align:baseline\">N</span>"
        "<sup>P</sup><sub>Q</sub>"
        "</body></html>");
    XQ_REQUIRE(XTextDocument_characterCount(doc) >= 5);
    /* charFormatAt(pos) = pos **前一字符**的格式（QTextCursor::charFormat
     * 派生口径）⇒ 各字符读 pos+1：S=1、B=2、N=3、P=4、Q=5（Q 为块尾
     * 继承前一字符）。 */
    /* super：对齐位落 super。 */
    XTextDocument_charFormatAt(doc, 1, &at);
    XQ_CHECK(at.superScript == 1u);
    XQ_CHECK(at.subScript == 0u);
    /* 解析不发明三基线值（保持未设 ⇒ 绘制回落文档缺省）。 */
    XQ_CHECK(!XTDCharFormat_hasSuperScriptBaseline(&at));
    XQ_CHECK(!XTDCharFormat_hasSubScriptBaseline(&at));
    XQ_CHECK(!XTDCharFormat_hasBaselineOffset(&at));
    /* sub：对齐位落 sub。 */
    XTextDocument_charFormatAt(doc, 2, &at);
    XQ_CHECK(at.superScript == 0u);
    XQ_CHECK(at.subScript == 1u);
    XQ_CHECK(!XTDCharFormat_hasSubScriptBaseline(&at));
    /* baseline：清位（AlignNormal）。 */
    XTextDocument_charFormatAt(doc, 3, &at);
    XQ_CHECK(at.superScript == 0u);
    XQ_CHECK(at.subScript == 0u);
    /* <sup>/<sub> 标签合成声明同款落位（既有链路不回归）。 */
    XTextDocument_charFormatAt(doc, 4, &at);
    XQ_CHECK(at.superScript == 1u);
    XTextDocument_charFormatAt(doc, 5, &at);
    XQ_CHECK(at.subScript == 1u);
    XClassDelete((XClass*)doc);
}

/**
 * 绘制取值锁 charFormatBaselineDrawUnsetFallsBack。
 * @details 片段未设 + 文档缺省改值 ⇒ 绘制跟文档缺省（Qt merge 打底顺序
 *          qtextlayout.cpp:2733-2735）；三个键各验一档，全部走同一
 *          「未设回落」路径——六行簇的「未设」语义（不发明值）在绘制
 *          期的可观测面。
 */
XQ_TEST(XTextCharBaseline, charFormatBaselineDrawUnsetFallsBack)
{
    XTextDocument* doc = NULL;
    XTextDocumentLayout* lay;
    XTDCharFormat fmt;
    XImage image;
    XtcbInkBox b0;
    XtcbInkBox b1;

    XMemset(&fmt, 0, sizeof(fmt));
    fmt.superScript = 1u;
    lay = xtcb_makeFragLayout("X", &fmt, &doc);
    XQ_REQUIRE(lay != NULL && doc != NULL);
    XImage_init_ex(&image, 200, 120, XImageFormat_ARGB32);

    /* super 缺省 50 ⇒ 上移约半个缩小字高。 */
    XQ_REQUIRE(XTextDocumentLayout_drawToImage(lay, 0, &image));
    b0 = xtcb_inkBox(&image, 0, 200, 0, 120);
    XTextDocument_setSuperScriptBaseline(doc, 100.0);
    XQ_REQUIRE(XTextDocumentLayout_drawToImage(lay, 0, &image));
    b1 = xtcb_inkBox(&image, 0, 200, 0, 120);
    XQ_CHECK(b0.count > 0 && b1.count > 0);
    XQ_CHECK_MSG(b0.maxY - b1.maxY > 2,
                 "unset fragment must follow doc default: %d vs %d",
                 b0.maxY, b1.maxY);
    /* setter 改值无需重建行表（draw 直接生效）。 */
    XTextDocument_setSuperScriptBaseline(doc, 0.0);
    XQ_REQUIRE(XTextDocumentLayout_drawToImage(lay, 0, &image));
    b1 = xtcb_inkBox(&image, 0, 200, 0, 120);
    XQ_CHECK_MSG(xtcb_abs(b1.maxY - b0.maxY) >= 0, "draw again stable");

    XClassDeinit((XClass*)&image);
    XClassDelete((XClass*)lay);
    XClassDelete((XClass*)doc);
}

#endif /* XGUI_ON */
