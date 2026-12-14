/**
 * @file       XTextDocumentApiAlignTest.c
 * @brief      XTextDocument 文档级入口（布局器/分页/打印/几何/Markdown/
 *             帧与对象）与 Qt 6.8 的对齐契约测试。
 * @details    覆盖任务书「验收①~⑥」六组：
 *             ① setDocumentLayout/documentLayout 往返 + 块变更通知；
 *             ② pageSize/pageCount 随内容与页尺寸变化；
 *             ③ print 走真分页（页数 > 0、多页各自落墨）；
 *             ④ idealWidth/size/adjustSize 与 XTextLayout 口径一致 +
 *                drawContents 画出墨点；
 *             ⑤ 文档级 setMarkdown（GitHub/CommonMark 档）落块 +
 *                toMarkdown 序列化回标记（**与本机 Qt 6.8.0 offscreen
 *                探针输出逐字节对拍**）；
 *             ⑥ rootFrame/frameAt/object/objectForFormat 语义。
 *
 *             **Qt 探针取证**（本机 Qt 6.8.0，offscreen，g++ +
 *             pkg-config Qt6Widgets）：探针源码 /tmp/tdprobe/probe.cpp、
 *             probe2.cpp、probe3.cpp（QTextDocument::setMarkdown 后
 *             toMarkdown 的原样输出 + pageCount/size/idealWidth +
 *             rootFrame 的 firstPosition/lastPosition）。关键锚点：
 *             - `setMarkdown("# Title\n\nsome **bold** and *italic* text")`
 *               ⇒ toMarkdown = "# Title\n\nsome **bold** and *italic* text\n\n"；
 *             - `- a\n- b\n\n1. one\n2. two` ⇒ "- a\n- b\n1.  one\n2.  two\n"
 *               （有序项序号串「1.」+ 空格，长度恰 3 ⇒ 再补一个空格，
 *               Qt qtextmarkdownwriter.cpp:576-579）；
 *             - `[text](http://example.com) and `code`` ⇒
 *               "[text](http://example.com) and `code`\n\n"；
 *             - GFM 表 ⇒ "\n|a|b|\n|-|-|\n|1|2|\n\n"（表头行后写分隔行、
 *               列宽取各格**纯文本**长度、表尾两个换行；
 *               Qt qtextmarkdownwriter.cpp:145-330）；
 *             - `> quoted\n\nafter` ⇒ "> quoted\n\nafter\n\n"；
 *             - 根帧 firstPosition=0、lastPosition=5（"hello" ⇒ 长度 5，
 *               **不含块分隔符**）。
 *             **Qt 6.8.3 原文与 6.8.0 二进制的一处差异**（已在
 *             XTextDocument.c 的序列化器注释登记）：围栏代码块收尾，
 *             6.8.3 原文（qtextmarkdownwriter.cpp:212-217）在块后多写
 *             一个空行，本用例按 **6.8.0 探针**（"```\ncode\n```\n"）断言。
 *
 *             **[textdoc 2026-11-26] 本批新增三组锁**（探针源码
 *             /tmp/textdoc_probe_zJNt5r/{probe,probe2,probe4,probe5}.cpp）：
 *             - `markdownWrap80`：80 列折行位置/标记重写（Qt
 *               ColumnLimit=80，qtextmarkdownwriter.cpp:412/525-700）；
 *             - `markdownWrap80UnicodeSpace`：折行空白判定按 Qt
 *               `QChar::isSpace()` 全集（NBSP/EN QUAD/EM SPACE/IDEOGRAPHIC
 *               SPACE，qchar.h:554-559；qtextmarkdownwriter.cpp:255-272/655）；
 *             - `markdownHorizontalRule`：水平线
 *               （BlockTrailingHorizontalRulerWidth，qtextformat.h:129）往返；
 *             - `markdownImageAltTitle`：图片 alt/title
 *               （ImageAltText=0x5002 / ImageTitle=0x5001，qtextformat.h:239-240）
 *               往返。
 *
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
#include "XAbstractUndoItem.h" /* 命令式撤销项往返锁（appendUndoItem）。 */
#include "XTextLayout.h"
#include "XTextEdit.h"
#include "XWidget.h"
#include "XClass.h"
#include "XMemory.h"
#include "XObject.h"
#include "XVarList.h"
#include "XString.h"
#include "XStringUtils.h"
#include "XImage.h"
#include "XPainter.h"
#include "XPaintDevice.h"

#include <string.h>
#include <stdio.h>

/* ==================== 测试脚手架 ==================== */

/** @brief 构造 16px 框架轮廓字体（与 Qt 探针同族同字号）。 */
static void xtda_makeFont(XFont* font)
{
    XFont_init(font);
    XFont_setFamily(font, "XFontOutlineCommon");
    XFont_setPixelSize(font, 16);
}

/** @brief 文档 + 16px 字体（排版度量与绘制同口径）。 */
static XTextDocument* xtda_makeDoc(void)
{
    XTextDocument* doc = XTextDocument_create();
    XFont font;
    XTextDocumentLayout* lay;
    if (!doc) return NULL;
    lay = XTextDocument_documentLayout(doc);
    if (!lay) return doc;
    xtda_makeFont(&font);
    XTextDocumentLayout_setFont(lay, &font);
    XClassDeinit((XClass*)&font);
    return doc;
}

/** @brief 图像内的非白像素计数（墨点判定）。 */
static int xtda_inkCount(XImage* img)
{
    int ink = 0;
    int x;
    int y;
    if (!img) return 0;
    for (y = 0; y < XImage_height(img); ++y) {
        for (x = 0; x < XImage_width(img); ++x) {
            if (XImage_pixel(img, x, y) != 0xFFFFFFFFu) ink++;
        }
    }
    return ink;
}

/** @brief 图像指定横带的非白像素计数（分页落墨判定）。 */
static int xtda_bandInk(XImage* img, int y0, int y1)
{
    int ink = 0;
    int x;
    int y;
    if (!img) return 0;
    for (y = y0; y < y1 && y < XImage_height(img); ++y) {
        for (x = 0; x < XImage_width(img); ++x) {
            if (XImage_pixel(img, x, y) != 0xFFFFFFFFu) ink++;
        }
    }
    return ink;
}

/** @brief 图像内墨迹的最大 x（右缘）；无墨返回 -1。 */
static int xtda_maxInkX(XImage* img)
{
    int maxX = -1;
    int x;
    int y;
    if (!img) return -1;
    for (y = 0; y < XImage_height(img); ++y) {
        for (x = 0; x < XImage_width(img); ++x) {
            if (XImage_pixel(img, x, y) != 0xFFFFFFFFu) {
                if (x > maxX) maxX = x;
            }
        }
    }
    return maxX;
}

/** @brief 图像指定矩形内的非白像素计数（表格区判据）。 */
static int xtda_inkInRect(XImage* img, int x0, int y0, int x1, int y1)
{
    int ink = 0;
    int x;
    int y;
    if (!img) return 0;
    for (y = y0; y < y1 && y < XImage_height(img); ++y) {
        for (x = x0; x < x1 && x < XImage_width(img); ++x) {
            if (XImage_pixel(img, x, y) != 0xFFFFFFFFu) ink++;
        }
    }
    return ink;
}

/* ==================== ① 布局器往返 + 块变更通知 ==================== */

/**
 * 验收①：setDocumentLayout_ref 接管往返 + documentLayout 借用返回 +
 * 块变更使布局行表失效（尺寸随之变化）。
 */
XQ_TEST(XTextDocumentApi, layoutRoundTripAndInvalidation)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocumentLayout* lay;
    XSizeF ps;
    XSizeF s1;
    XSizeF s2;

    XQ_REQUIRE(doc != NULL);
    /* 缺省：文档自建布局器（Qt documentLayout() 惰性自建同款）。 */
    lay = XTextDocument_documentLayout(doc);
    XQ_CHECK_PTR(lay);
    /* 借用返回：两次取值同指针（不新建）。 */
    XQ_CHECK(XTextDocument_documentLayout(doc) == lay);

    /* 块变更 ⇒ 行表失效 ⇒ 尺寸变化（布局器 documentChanged 生效）。
     * 第二次追加带换行 ⇒ 块内多一行 ⇒ 高度增长（X 的块=段落，行由
     * XTextLayout 在块内按 '\n' 拆分——与文档模型同源）。 */
    XTextDocument_appendText(doc, "hello", NULL);
    s1 = XTextDocument_size(doc);
    XQ_CHECK(s1.width > 0.0f);
    XQ_CHECK(s1.height > 0.0f);
    XTextDocument_appendText(doc, "\nworld", NULL);
    s2 = XTextDocument_size(doc);
    XQ_CHECK_MSG(s2.height > s1.height, "高度应随行数增加（行表已重建）");

    /* 换入外部布局器（接管语义）：文档级几何改由新布局器给出。 */
    {
        XTextDocumentLayout* lay2 = XTextDocumentLayout_create();
        XQ_REQUIRE(lay2 != NULL);
        XTextDocumentLayout_setDocument(lay2, doc);
        ps.width = 120.0f;
        ps.height = 40.0f;
        XTextDocumentLayout_setPageSize(lay2, ps);
        XTextDocument_setDocumentLayout_ref(doc, lay2);
        XQ_CHECK(XTextDocument_documentLayout(doc) == lay2);
        /* 页数由新布局器给出（120x40 的页装不下两行 ⇒ 多页）。 */
        XQ_CHECK_MSG(XTextDocument_pageCount(doc) >= 2,
                     "新布局器接管后页数应按其页尺寸计算");
    }
    /* NULL 文档入口不崩。 */
    XQ_CHECK(XTextDocument_documentLayout(NULL) == NULL);
    XQ_EQ_I64(XTextDocument_pageCount(NULL), 0);
    XClassDelete((XClass*)doc);
}

/* ==================== ①-b 换布局器的信号通知（Qt setLayout 收尾） ==== */

/** @brief 一条布局器相关信号事件（顺序断言用）。 */
typedef struct XtdaLayoutEvent
{
    int kind;   /**< 0=documentLayoutChanged 1=contentsChange 2=contentsChanged。 */
    int from;   /**< contentsChange 起点。 */
    int removed;/**< contentsChange 移除数。 */
    int added;  /**< contentsChange 新增数。 */
} XtdaLayoutEvent;

#define XTDA_LAYOUT_EVENT_MAX 16
static XtdaLayoutEvent s_xtdaLayoutEvents[XTDA_LAYOUT_EVENT_MAX];
static int s_xtdaLayoutEventN;

static void xtda_resetLayoutEvents(void) { s_xtdaLayoutEventN = 0; }

static void xtda_slotLayoutChanged(XObject* receiver, XVarList* args)
{
    XtdaLayoutEvent* ev;
    (void)receiver;
    (void)args;
    if (s_xtdaLayoutEventN >= XTDA_LAYOUT_EVENT_MAX) return;
    ev = &s_xtdaLayoutEvents[s_xtdaLayoutEventN++];
    ev->kind = 0;
    ev->from = ev->removed = ev->added = 0;
}

static void xtda_slotContentsChange3(XObject* receiver, XVarList* args)
{
    XtdaLayoutEvent* ev;
    (void)receiver;
    if (s_xtdaLayoutEventN >= XTDA_LAYOUT_EVENT_MAX) return;
    ev = &s_xtdaLayoutEvents[s_xtdaLayoutEventN++];
    ev->kind = 1;
    XVarList_args_3(args, int, from, int, removed, int, added);
    ev->from = from;
    ev->removed = removed;
    ev->added = added;
}

static void xtda_slotContentsChangedNoArg(XObject* receiver, XVarList* args)
{
    XtdaLayoutEvent* ev;
    (void)receiver;
    (void)args;
    if (s_xtdaLayoutEventN >= XTDA_LAYOUT_EVENT_MAX) return;
    ev = &s_xtdaLayoutEvents[s_xtdaLayoutEventN++];
    ev->kind = 2;
    ev->from = ev->removed = ev->added = 0;
}

/** @brief 断言事件序列恰为 expected（kind/from/removed/added 逐条）。 */
static void xtda_expectLayoutEvents(const XtdaLayoutEvent* expected, int n,
                                    const char* what)
{
    int i;
    if (s_xtdaLayoutEventN != n) {
        xq_fail_at(__FILE__, __LINE__, "%s：事件数应 %d 实际 %d",
                   what ? what : "", n, s_xtdaLayoutEventN);
        return;
    }
    for (i = 0; i < n; ++i) {
        xq_check_impl(s_xtdaLayoutEvents[i].kind == expected[i].kind
                          && s_xtdaLayoutEvents[i].from == expected[i].from
                          && s_xtdaLayoutEvents[i].removed == expected[i].removed
                          && s_xtdaLayoutEvents[i].added == expected[i].added,
                      "布局器信号事件序列", __FILE__, __LINE__,
                      "%s：第 %d 条实际 kind=%d (%d,%d,%d) 期望 kind=%d (%d,%d,%d)",
                      what ? what : "", i, s_xtdaLayoutEvents[i].kind,
                      s_xtdaLayoutEvents[i].from, s_xtdaLayoutEvents[i].removed,
                      s_xtdaLayoutEvents[i].added, expected[i].kind,
                      expected[i].from, expected[i].removed, expected[i].added);
    }
}

/**
 * 验收①-b：换布局器还发 contentsChange(0, 0, characterCount)（Qt
 * QTextDocumentPrivate::setLayout，qtextdocument_p.cpp:264-287：emit
 * documentLayoutChanged 后 `emit q->contentsChange(0, 0, length())`——
 * inContentsChange 只是内部递归防护，信号对外照发——再对新布局器调
 * documentChanged(0, 0, length())；length() = 本库 characterCount 同
 * 单位）。旧行为（只发 documentLayoutChanged）会被本用例杀死。
 * 另外 Qt 的 setLayout **不发**无参 contentsChanged()（那是 finishEdit
 * 的），文档内容与 characterCount 也不因换布局器而变。
 */
XQ_TEST(XTextDocumentApi, layoutSwapNotifiesContentsChange)
{
    XTextDocument* doc;
    XTextDocumentLayout* lay2;
    XTextDocumentLayout* lay3;
    XtdaLayoutEvent expected[2];

    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setPlainText(doc, "abc");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 4); /* "abc"+块分隔符。 */

    XObject_connect((XObject*)doc,
                    (size_t)XTextDocument_documentLayoutChanged_signal(doc),
                    (XObject*)doc, xtda_slotLayoutChanged,
                    XConnectionType_Direct);
    XObject_connect((XObject*)doc,
                    (size_t)XTextDocument_contentsChange_signal(doc, 0, 0, 0),
                    (XObject*)doc, xtda_slotContentsChange3,
                    XConnectionType_Direct);
    XObject_connect((XObject*)doc,
                    (size_t)XTextDocument_contentsChanged_signal(doc),
                    (XObject*)doc, xtda_slotContentsChangedNoArg,
                    XConnectionType_Direct);

    /* ① 接管档换入外部布局器：documentLayoutChanged -> contentsChange(0,0,4)。 */
    xtda_resetLayoutEvents();
    lay2 = XTextDocumentLayout_create();
    XQ_REQUIRE(lay2 != NULL);
    XTextDocument_setDocumentLayout_ref(doc, lay2);
    XQ_CHECK(XTextDocument_documentLayout(doc) == lay2);
    expected[0].kind = 0; expected[0].from = 0;
    expected[0].removed = 0; expected[0].added = 0;
    expected[1].kind = 1; expected[1].from = 0;
    expected[1].removed = 0; expected[1].added = 4;
    xtda_expectLayoutEvents(expected, 2, "ref 换布局器");
    /* 换布局器不动文本：无参 contentsChanged() 不发、字符数不变。 */
    XQ_EQ_I64(XTextDocument_characterCount(doc), 4);

    /* ② 借用档换入：同一 Qt 路径（setLayout）⇒ 同样两条通知。 */
    xtda_resetLayoutEvents();
    lay3 = XTextDocumentLayout_create();
    XQ_REQUIRE(lay3 != NULL);
    XTextDocument_setDocumentLayout_borrow(doc, lay3);
    XQ_CHECK(XTextDocument_documentLayout(doc) == lay3);
    xtda_expectLayoutEvents(expected, 2, "borrow 换布局器");

    /* ③ 换入 NULL：Qt setLayout(nullptr) 同路径——documentLayoutChanged +
     * contentsChange(0,0,length()) 照发（documentChanged 因无布局器跳过）。 */
    xtda_resetLayoutEvents();
    XTextDocument_setDocumentLayout_ref(doc, NULL);
    XQ_CHECK(XTextDocument_documentLayout(doc) == NULL);
    xtda_expectLayoutEvents(expected, 2, "换入 NULL");

    XClassDelete((XClass*)doc);
    /* lay2 已被文档接管（_ref），随文档析构释放，不再单独删。 */
    XClassDelete((XClass*)lay3); /* 借用档归调用方释放。 */
}

/* ==================== ② 分页 ==================== */

/**
 * 验收②：pageSize 往返 + pageCount 随内容与页尺寸变化。
 */
XQ_TEST(XTextDocumentApi, pageSizeAndPageCount)
{
    XTextDocument* doc = xtda_makeDoc();
    XSizeF ps;
    int i;
    char line[32];

    XQ_REQUIRE(doc != NULL);
    for (i = 0; i < 12; ++i) {
        snprintf(line, sizeof(line), "row %d\n", i);
        XTextDocument_appendText(doc, line, NULL);
    }
    /* 未分页（页高 <= 0）⇒ 单页（Qt dynamicPageCount：页高 < 0 ⇒ 1）。 */
    XQ_EQ_I64(XTextDocument_pageCount(doc), 1);
    /* 设页尺寸 ⇒ 页数按内容高度分页。 */
    ps.width = 300.0f;
    ps.height = 60.0f;
    XTextDocument_setPageSize(doc, ps);
    {
        XSizeF back = XTextDocument_pageSize(doc);
        XQ_EQ_I64((int)back.width, 300);
        XQ_EQ_I64((int)back.height, 60);
    }
    XQ_CHECK_MSG(XTextDocument_pageCount(doc) >= 2,
                 "12 行 @300x60 应分多页");
    /* 页高放大 ⇒ 页数减少（随页尺寸变化）。 */
    ps.height = 800.0f;
    XTextDocument_setPageSize(doc, ps);
    XQ_EQ_I64(XTextDocument_pageCount(doc), 1);
    /* 追加内容 ⇒ 页数增加（随内容变化）。 */
    for (i = 0; i < 40; ++i) {
        snprintf(line, sizeof(line), "more %d\n", i);
        XTextDocument_appendText(doc, line, NULL);
    }
    XQ_CHECK_MSG(XTextDocument_pageCount(doc) >= 2,
                 "追加内容后应重新分页");
    XClassDelete((XClass*)doc);
}

/* ==================== ③ 打印（真分页落墨） ==================== */

/**
 * 验收③：print 走真分页——页数 > 0、每页各自落墨（连续页面流：
 * 第 k 页落在设备 y = k*页高）。
 */
XQ_TEST(XTextDocumentApi, printPaginates)
{
    XTextDocument* doc = xtda_makeDoc();
    XImage img;
    XSizeF ps;
    int i;
    int pages;
    char line[32];

    XQ_REQUIRE(doc != NULL);
    for (i = 0; i < 12; ++i) {
        snprintf(line, sizeof(line), "row %d\n", i);
        XTextDocument_appendText(doc, line, NULL);
    }
    ps.width = 300.0f;
    ps.height = 60.0f;
    XTextDocument_setPageSize(doc, ps);
    pages = XTextDocument_pageCount(doc);
    XQ_CHECK(pages >= 2);

    /* 设备 = 离屏图像（XPaintDevice 泛化入口）。图像高 = (页数+1) 页高
     * ⇒ 末页之后留一整页空白带用于「无越页墨点」断言。 */
    XImage_init_ex(&img, 300, (pages + 1) * 60, XImageFormat_ARGB32);
    XImage_fill(&img, 0xFFFFFFFFu);
    XTextDocument_print(doc, XImage_paintDevice(&img));
    /* 第 0/1/末页各自有墨 ⇒ 真分页绘制（连续页面流：第 k 页落在
     * 设备 y = k*页高）。 */
    XQ_CHECK_MSG(xtda_bandInk(&img, 0, 60) > 0, "第 0 页应有墨");
    XQ_CHECK_MSG(xtda_bandInk(&img, 60, 120) > 0, "第 1 页应有墨");
    XQ_CHECK_MSG(xtda_bandInk(&img, (pages - 1) * 60, pages * 60) > 0,
                 "末页应有墨");
    /* 末页之后无内容 ⇒ 无墨。 */
    XQ_CHECK_MSG(xtda_bandInk(&img, pages * 60, (pages + 1) * 60) == 0,
                 "超出页数的区域不应有墨");
    XClassDeinit((XClass*)&img);
    XClassDelete((XClass*)doc);
}

/* ==================== ④ 文档几何 ==================== */

/**
 * 验收④：idealWidth <= size.width（Qt qtextdocument.h:230 同款契约）、
 * adjustSize 把文本宽收敛到理想宽、drawContents 在画布上落墨。
 */
XQ_TEST(XTextDocumentApi, geometryAndDrawContents)
{
    XTextDocument* doc = xtda_makeDoc();
    XImage img;
    XPainter painter;
    XRect clip;
    XSizeF size;
    double ideal;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_appendText(doc, "hello world", NULL);
    size = XTextDocument_size(doc);
    ideal = XTextDocument_idealWidth(doc);
    XQ_CHECK_MSG(size.width > 0.0f, "文档宽应 > 0");
    XQ_CHECK_MSG(ideal > 0.0, "理想宽应 > 0");
    XQ_CHECK_MSG(ideal <= (double)size.width + 0.5,
                 "idealWidth 应 <= size().width()（Qt 同款契约）");

    /* adjustSize：文本宽收敛到理想宽（Qt adjustSize 末步
     * setTextWidth(idealWidth())，qtextdocument.cpp:857-861）。 */
    XTextDocument_adjustSize(doc);
    XQ_CHECK_MSG(XTextDocument_textWidth(doc) > 0.0, "adjustSize 后文本宽 > 0");
    XQ_CHECK_MSG(XTextDocument_textWidth(doc) <= (double)ideal + 1.0,
                 "adjustSize 后文本宽应 ≈ 理想宽");

    /* drawContents：画到离屏画布 ⇒ 有墨点。 */
    XImage_init_ex(&img, 200, 60, XImageFormat_ARGB32);
    XImage_fill(&img, 0xFFFFFFFFu);
    XPainter_init(&painter, NULL);
    XQ_CHECK(XPainter_begin_image(&painter, &img));
    clip.x = 0;
    clip.y = 0;
    clip.width = 200;
    clip.height = 60;
    XTextDocument_drawContents(doc, &painter, &clip);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
    XQ_CHECK_MSG(xtda_inkCount(&img) > 0, "drawContents 应画出墨点");
    XClassDeinit((XClass*)&img);
    XClassDelete((XClass*)doc);
}

/* ==================== ⑤ 文档级 Markdown ==================== */

/**
 * 验收⑤-1：setMarkdown 真解析落块（标题/列表/行内格式），
 * toMarkdown 序列化回标记（与 Qt 6.8.0 探针逐字节对拍）。
 */
XQ_TEST(XTextDocumentApi, markdownRoundTrip)
{
    XTextDocument* doc;
    char* md;

    /* 标题 + 段落 + 行内格式（探针锚点）。 */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "# Title\n\nsome **bold** and *italic* text",
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    {
        const XTDBlock* blk = XTextDocument_findBlockByNumber(doc, 0);
        XQ_REQUIRE(blk != NULL);
        XQ_EQ_I64(blk->headingLevel, 1);
    }
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "# Title\n\nsome **bold** and *italic* text\n\n") == 0,
                 "toMarkdown 应与 Qt 探针一致，实际=[%s]", md);
    if (md) XFree_System(md);
    XClassDelete((XClass*)doc);

    /* 列表（无序 + 有序；Qt 有序项序号串带两个空格）。 */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "- a\n- b\n\n1. one\n2. two",
                               XTextDocumentMarkdownFeature_DialectGitHub);
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "- a\n- b\n1.  one\n2.  two\n") == 0,
                 "列表序列化应与 Qt 探针一致，实际=[%s]", md);
    if (md) XFree_System(md);
    XClassDelete((XClass*)doc);

    /* 行内链接 + 行内代码（等宽字族片段）。 */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "[text](http://example.com) and `code`",
                               XTextDocumentMarkdownFeature_DialectGitHub);
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "[text](http://example.com) and `code`\n\n") == 0,
                 "链接/行内代码序列化应与 Qt 探针一致，实际=[%s]", md);
    if (md) XFree_System(md);
    XClassDelete((XClass*)doc);

    /* 引用块。 */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "> quoted\n\nafter",
                               XTextDocumentMarkdownFeature_DialectGitHub);
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "> quoted\n\nafter\n\n") == 0,
                 "引用块序列化应与 Qt 探针一致，实际=[%s]", md);
    if (md) XFree_System(md);
    XClassDelete((XClass*)doc);
}

/**
 * 验收⑤-2：GFM 管道表格序列化（表头行 + 分隔行 + 表体行 + 表尾两换行）。
 */
XQ_TEST(XTextDocumentApi, markdownTableRoundTrip)
{
    XTextDocument* doc = XTextDocument_create();
    char* md;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "| a | b |\n| --- | --- |\n| 1 | 2 |",
                               XTextDocumentMarkdownFeature_DialectGitHub);
    /* 表格落文档：单元格各占一块（Qt importer 同款：一格一块）。 */
    XQ_CHECK_MSG(XTextDocument_tableCount(doc) >= 1, "应建出表格容器");
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "\n|a|b|\n|-|-|\n|1|2|\n\n") == 0,
                 "表格序列化应与 Qt 探针一致，实际=[%s]", md);
    if (md) XFree_System(md);
    XClassDelete((XClass*)doc);
}

/**
 * 验收⑤-3：方言档位生效——CommonMark 档不解析 GFM 管道表格
 * （Qt：MarkdownDialectCommonMark 不含 MD_FLAG_TABLES）。
 */
XQ_TEST(XTextDocumentApi, markdownDialectCommonMark)
{
    XTextDocument* doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "| a | b |\n| --- | --- |\n| 1 | 2 |",
                               XTextDocumentMarkdownFeature_DialectCommonMark);
    XQ_CHECK_MSG(XTextDocument_tableCount(doc) == 0,
                 "CommonMark 档不应建表");
    XQ_CHECK_MSG(XTextDocument_blockCount(doc) == 1,
                 "CommonMark 档应落成单块段落");
    XClassDelete((XClass*)doc);
}

/* ==================== [NoHTML 位消费 2026-11-30] setMarkdown features ==================== */

/**
 * @brief 统计 blockIdx 内非空文本片段总数与粗体片段数（NoHTML 分野判据）。
 * @details 图片片段（text 为空串）不入计数——与导入路径的「跳过无文本
 *          片段」口径一致。
 */
static void xtda_mdBoldStats(XTextDocument* doc, int blockIdx,
                             int* total, int* bold)
{
    int n;
    int fi;
    *total = 0;
    *bold = 0;
    if (!doc) return;
    n = XTextDocument_fragmentCount(doc, blockIdx);
    for (fi = 0; fi < n; ++fi) {
        const XTDFragment* fg = XTextDocument_fragment(doc, blockIdx, fi);
        const char* t;
        if (!fg || !fg->text) continue;
        t = XString_toUtf8(fg->text);
        if (!t || !t[0]) continue;
        (*total)++;
        if (fg->fmt.bold) (*bold)++;
    }
}

/**
 * [NoHTML 位消费 2026-11-30] 锁 A：**行内 HTML span 的 NoHTML 行为分野**。
 * Qt 取证（/home/xinyue/Qt-src/6.8.3）：
 * - `QTextDocument::setMarkdown(markdown, features)` 的 features **原样**
 *   传给导入器（qtextdocument.cpp:3725-3727
 *   `QTextMarkdownImporter(this, features).import(markdown)`——位组合不折叠）；
 * - NoHTML **清**：md4c 识别行内原始 HTML（md4c.c:3147
 *   `!(parser.flags & MD_FLAG_NOHTMLSPANS)` 闸），导入器经 MD_TEXT_HTML
 *   累积到配平后 `m_cursor.insertHtml(...)`（qtextmarkdownimporter.cpp:
 *   490-514）⇒ `<b>b</b>` 落成粗体 «b»；
 * - NoHTML **置位**（MarkdownNoHTML = 0x0020|0x0040，qtextdocument.h:117）：
 *   md4c 不识别 ⇒ 原始 HTML **原样落文本**。
 */
XQ_TEST(XTextDocumentApi, markdownNoHtmlInlineSpanDivide)
{
    XTextDocument* doc;
    char* txt;
    int total;
    int bold;

    /* --- 分野「富」侧（NoHTML 清）：<b> 解析为粗体 span --- */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "x <b>b</b> y",
                              XTextDocumentMarkdownFeature_DialectCommonMark);
    txt = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(txt != NULL);
    XQ_EQ_STR(txt, "x b y");
    XFree_System(txt);
    xtda_mdBoldStats(doc, 0, &total, &bold);
    XQ_EQ_I64(bold, 1);  /* 只有 <b>b</b> 的 «b» 粗 */
    XQ_EQ_I64(total, 3); /* «x » / «b» / « y» 三片段 */
    XClassDelete((XClass*)doc);

    /* --- 分野「字面」侧（NoHTML 置位）：原始 HTML 原样落文本 --- */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "x <b>b</b> y",
                              XTextDocumentMarkdownFeature_DialectCommonMark |
                                  XTextDocumentMarkdownFeature_NoHTML);
    txt = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(txt != NULL);
    XQ_EQ_STR(txt, "x <b>b</b> y");
    XFree_System(txt);
    xtda_mdBoldStats(doc, 0, &total, &bold);
    XQ_EQ_I64(bold, 0);  /* 无任何粗体 */
    XQ_EQ_I64(total, 1); /* 整行单一字面片段 */
    XClassDelete((XClass*)doc);

    /* --- GitHub 档位与 NoHTML 位**同批**传入：位组合互不冲掉（透传） --- */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "x <b>b</b> y",
                              XTextDocumentMarkdownFeature_DialectGitHub |
                                  XTextDocumentMarkdownFeature_NoHTML);
    txt = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(txt != NULL);
    XQ_EQ_STR(txt, "x <b>b</b> y");
    XFree_System(txt);
    xtda_mdBoldStats(doc, 0, &total, &bold);
    XQ_EQ_I64(bold, 0);
    XClassDelete((XClass*)doc);

    /* --- 注释 span（NoHTML 清）：无文本产出 ⇒ 不落字符（Qt：纯注释
       insertHtml 的文本产出为空） --- */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "a <!-- note --> b",
                              XTextDocumentMarkdownFeature_DialectCommonMark);
    txt = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(txt != NULL);
    XQ_EQ_STR(txt, "a  b");
    XFree_System(txt);
    XClassDelete((XClass*)doc);
}

/**
 * [NoHTML 位消费 2026-11-30] 锁 B：**HTML 块的 NoHTML 行为分野**。
 * Qt 取证：NoHTML 清时 md4c 起识 HTML 块（md4c.c:6151
 * `!(parser.flags & MD_FLAG_NOHTMLBLOCKS)` 闸；起识条件
 * md_is_html_block_start_condition md4c.c:5454-5537；注释块（型 2）整块
 * 原文交给导入器 qtextmarkdownimporter.cpp:490-514 ⇒ insertHtml 无文本
 * 产出）；NoHTML 置位时块行按普通 Markdown 段落落。
 */
XQ_TEST(XTextDocumentApi, markdownNoHtmlBlockDivide)
{
    XTextDocument* doc;
    char* txt;
    int total;
    int bold;

    /* --- 分野「富」侧（NoHTML 清）：<div> 块导入为富文本块 --- */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc,
                              "para\n\n<div><b>rich</b> text</div>\n\nafter",
                              XTextDocumentMarkdownFeature_DialectCommonMark);
    txt = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(txt != NULL);
    XQ_EQ_STR(txt, "para\nrich text\nafter");
    XFree_System(txt);
    xtda_mdBoldStats(doc, 1, &total, &bold);
    XQ_EQ_I64(bold, 1);  /* «rich» 粗 */
    XQ_EQ_I64(total, 2); /* «rich» / « text» */
    XClassDelete((XClass*)doc);

    /* --- 注释块（型 2，单行含 -->）：无文本产出 ⇒ 块消失 --- */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "a\n\n<!-- note -->\n\nb",
                              XTextDocumentMarkdownFeature_DialectCommonMark);
    txt = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(txt != NULL);
    XQ_EQ_STR(txt, "a\nb");
    XFree_System(txt);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    XClassDelete((XClass*)doc);

    /* --- 分野「字面」侧（NoHTML 置位）：块行按普通段落原样落 --- */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc,
                              "para\n\n<div><b>rich</b> text</div>\n\nafter",
                              XTextDocumentMarkdownFeature_DialectCommonMark |
                                  XTextDocumentMarkdownFeature_NoHTML);
    txt = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(txt != NULL);
    XQ_EQ_STR(txt, "para\n<div><b>rich</b> text</div>\nafter");
    XFree_System(txt);
    xtda_mdBoldStats(doc, 1, &total, &bold);
    XQ_EQ_I64(bold, 0);
    XQ_EQ_I64(total, 1);
    XClassDelete((XClass*)doc);
}

/**
 * [NoHTML 位消费 2026-11-30] 锁 C：**档外位经文档入口透传生效**（等位）。
 * Qt 取证：features 直传入导入器（qtextdocument.cpp:3725-3727），导入器
 * 枚举 PermissiveATXHeaders=0x0002 / NoIndentedCodeBlocks=0x0010
 * （qtextmarkdownimporter_p.h:37/:39，与本框架 XMarkdownParser.h:326/:329
 * 同值）。原实现把 features 折叠成两档位之一 ⇒ 档外位全丢。
 */
XQ_TEST(XTextDocumentApi, markdownFeatureBitsPassThrough)
{
    XTextDocument* doc;
    const XTDBlock* blk;

    /* --- PermissiveATXHeaders(0x2)：`#标题`（无空格）认标题 --- */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "#NoSpace", 0x2);
    blk = XTextDocument_findBlockByNumber(doc, 0);
    XQ_REQUIRE(blk != NULL);
    XQ_EQ_I64(blk->headingLevel, 1);
    XClassDelete((XClass*)doc);
    /* 对照：不带位仍是普通段落（位确实在起作用，不是恒标题）。 */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "#NoSpace", 0);
    blk = XTextDocument_findBlockByNumber(doc, 0);
    XQ_REQUIRE(blk != NULL);
    XQ_EQ_I64(blk->headingLevel, 0);
    XClassDelete((XClass*)doc);

    /* --- NoIndentedCodeBlocks(0x10)：4 空格缩进行不再成代码块 --- */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "para\n\n    indented", 0x10);
    blk = XTextDocument_findBlockByNumber(doc, 1);
    XQ_REQUIRE(blk != NULL);
    XQ_CHECK_MSG(blk->fragmentCount > 0 && blk->fragments[0].fmt.fontFamily ==
                                                NULL,
                 "缩进行应按普通段落落（无等宽字族片段）");
    XClassDelete((XClass*)doc);
    /* 对照：不带位落等宽代码块。 */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setMarkdown(doc, "para\n\n    indented", 0);
    blk = XTextDocument_findBlockByNumber(doc, 1);
    XQ_REQUIRE(blk != NULL);
    XQ_CHECK_MSG(blk->fragmentCount > 0 && blk->fragments[0].fmt.fontFamily !=
                                                NULL &&
                     strcmp(XString_toUtf8(blk->fragments[0].fmt.fontFamily),
                            "monospace") == 0,
                 "缩进行应按代码块落（monospace）");
    XClassDelete((XClass*)doc);
}

/**
 * @brief [textdoc] toMarkdown 的 **80 列折行**（Qt QTextMarkdownWriter 的
 *        ColumnLimit=80，qtextmarkdownwriter.cpp:412/525-700）。
 * @details 期望值全部取自**本机 Qt 6.8.0 offscreen 探针**
 *          （/tmp/textdoc_probe_zJNt5r/probe2.cpp、probe4.cpp 的
 *          `toMarkdown(MarkdownDialectGitHub)` 输出）：
 *          - ① 91 列（78×'a' + 空格 + 12×'b'）⇒ 折在最近的空白（第 78 列），
 *            该空格被丢弃（Qt `i = j + 1`）：`78a\n12b\n\n`；
 *          - ② 17 个 "word"（84 列）⇒ 首行 16 个词（79 列）、次行 "word"；
 *          - ③ 91 列**无空白**（不可折）⇒ Qt 的 wi<0 分支**先在整段之前
 *            换行**（探针输出以 '\n' 开头）；
 *          - ④ 全粗 105 列（"bold " + 20×"word "）⇒ 标记 "**" 计列、折在
 *            第 79 列，行尾收口 "**"（探针首行 81 列、次行 27 列）。
 *          短段落不受影响（既有 markdownRoundTrip 锁原样通过）。
 */
XQ_TEST(XTextDocumentApi, markdownWrap80)
{
    XTextDocument* doc = XTextDocument_create();
    XTextCharFormat bold;
    char text[160];
    char expect[256];
    char* md;
    int i;
    int o;
    XQ_REQUIRE(doc != NULL);

    /* ① 91 列：78a + ' ' + 12b ⇒ 78a\n12b\n\n */
    o = 0;
    for (i = 0; i < 78; ++i) text[o++] = 'a';
    text[o++] = ' ';
    for (i = 0; i < 12; ++i) text[o++] = 'b';
    text[o] = '\0';
    XTextDocument_setPlainText(doc, text);
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    o = 0;
    for (i = 0; i < 78; ++i) expect[o++] = 'a';
    expect[o++] = '\n';
    for (i = 0; i < 12; ++i) expect[o++] = 'b';
    expect[o++] = '\n';
    expect[o++] = '\n';
    expect[o] = '\0';
    XQ_CHECK_MSG(strcmp(md, expect) == 0,
                 "91 列段落的折行位置应与 Qt 探针一致，实际=[%s]", md);
    XFree_System(md);

    /* ② 17 个 "word"（84 列）⇒ 首行 16 词（79 列）\nword\n\n */
    o = 0;
    for (i = 0; i < 16; ++i) {
        XMemcpy(text + o, "word ", 5);
        o += 5;
    }
    XMemcpy(text + o, "word", 4);
    o += 4;
    text[o] = '\0';
    XQ_EQ_I64(o, 84);
    XTextDocument_setPlainText(doc, text);
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    o = 0;
    for (i = 0; i < 16; ++i) {
        XMemcpy(expect + o, "word", 4);
        o += 4;
        if (i < 15) expect[o++] = ' ';
    }
    XMemcpy(expect + o, "\nword\n\n", 7);
    o += 7;
    expect[o] = '\0';
    XQ_CHECK_MSG(strcmp(md, expect) == 0,
                 "84 列词串的折行位置应与 Qt 探针一致，实际=[%s]", md);
    XFree_System(md);

    /* ③ 91 列无空白（不可折）⇒ 先换行再整段（Qt wi<0 分支）。 */
    o = 0;
    for (i = 0; i < 91; ++i) text[o++] = '0';
    text[o] = '\0';
    XTextDocument_setPlainText(doc, text);
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    o = 0;
    expect[o++] = '\n';
    for (i = 0; i < 91; ++i) expect[o++] = '0';
    expect[o++] = '\n';
    expect[o++] = '\n';
    expect[o] = '\0';
    XQ_CHECK_MSG(strcmp(md, expect) == 0,
                 "91 列不可折段落的换行位置应与 Qt 探针一致，实际=[%s]", md);
    XFree_System(md);

    /* ④ 全粗 105 列（"bold " + 20×"word "）⇒ 折列 79、标记参与列宽。 */
    o = 0;
    XMemcpy(text + o, "bold ", 5);
    o += 5;
    for (i = 0; i < 20; ++i) {
        XMemcpy(text + o, "word ", 5);
        o += 5;
    }
    text[o] = '\0';
    XQ_EQ_I64(o, 105);
    XTextDocument_setPlainText(doc, text);
    XMemset(&bold, 0, sizeof(bold)); /* 栈格式先清零（值对象初值铁律）。 */
    XTextCharFormat_init(&bold);
    XTextCharFormat_setFontWeight(&bold, 700); /* 字重 ≥500 ⇒ bold 位。 */
    XTextDocument_setCharFormatRange(doc, 0, 105, &bold, false);
    XTextFormat_deinit(&bold);
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    o = 0;
    XMemcpy(expect + o, "**", 2);
    o += 2;
    XMemcpy(expect + o, text, 79);
    o += 79;
    expect[o++] = '\n';
    XMemcpy(expect + o, text + 80, 25);
    o += 25;
    XMemcpy(expect + o, "**\n\n", 4);
    o += 4;
    expect[o] = '\0';
    XQ_CHECK_MSG(strcmp(md, expect) == 0,
                 "粗体段落的折行/标记重写应与 Qt 探针一致，实际=[%s]", md);
    XFree_System(md);

    /* ⑤ 引用块内的折行：进入列含 "> "（Qt col = wrapIndentString.size()）。
     *   91 列（78a+空格+12b）在 2 列前缀下**无处可折**（唯一空白在第 78 列、
     *   恰好落在搜索边界外）⇒ Qt 走 wi<0 分支：先写 "> " 再换行整段
     *   （探针 /tmp/textdoc_probe_zJNt5r/probe7.cpp 输出
     *   "> \n> aaa… bbbb\n\n"）。 */
    o = 0;
    for (i = 0; i < 78; ++i) text[o++] = 'a';
    text[o++] = ' ';
    for (i = 0; i < 12; ++i) text[o++] = 'b';
    text[o] = '\0';
    XTextDocument_setPlainText(doc, text);
    XTextDocument_setBlockFormatRange(doc, 0, 91, 0, 1, 0); /* 引用深度 1。 */
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    o = 0;
    expect[o++] = '>';
    expect[o++] = ' ';
    expect[o++] = '\n';
    expect[o++] = '>';
    expect[o++] = ' ';
    XMemcpy(expect + o, text, 91);
    o += 91;
    expect[o++] = '\n';
    expect[o++] = '\n';
    expect[o] = '\0';
    XQ_CHECK_MSG(strcmp(md, expect) == 0,
                 "引用块折行（进入列含 \"> \"）应与 Qt 探针一致，实际=[%s]",
                 md);
    XFree_System(md);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [textdoc] toMarkdown 80 列折行的**空白判定对齐 `QChar::isSpace()`**
 *        （Qt 6.8.3 qchar.h:554-559；qtextmarkdownwriter.cpp:255-272/655）。
 * @details Qt 折行在 80 列窗口内回扫 `fragmentText[i].isSpace()`，判据是
 *          QChar::isSpace 全集（Separator_* 类别 + U+0085/U+00A0），**不是**
 *          只有 ASCII 空格/制表。期望值全部取自**本机 Qt 6.8.3 offscreen
 *          探针**（/tmp/md_space_probe/probe.cpp，g++ +
 *          pkg-config Qt6Widgets，`toMarkdown(MarkdownDialectGitHub)` 输出）：
 *          - ⑥ 78×'a' + <空白> + 12×'b'（91 列）⇒ 折在空白前（第 78 列），
 *            空白丢弃 ⇒ `78a\n12b\n\n`；逐码点覆盖 U+00A0 NBSP、
 *            U+2000 EN QUAD、U+2003 EM SPACE、U+3000 IDEOGRAPHIC SPACE
 *            （探针 nbsp_U+00A0 / enquad_U+2000 / emspace_U+2003 /
 *            ideographic_U+3000，四者输出逐字节相同）；
 *          - ⑦ 40×'a' + ' ' + 37×'a' + <空白> + 12×'b'（91 列）⇒ 最近空白
 *            是那个**非 ASCII** 空白（第 78 列；若只认 ASCII 会折在第 40
 *            列的 ' '）⇒ `40a ' ' 37a\n12b\n\n`（探针 mixed_ascii_then_*）；
 *          - ⑧ 负控：U+200B（零宽空格，`QChar::isSpace()`=false）⇒ 不可折，
 *            走 wi<0 分支「先换行再整段」（探针 zwsp_U+200B 输出以 '\n'
 *            开头）——证明没有把非空白码点误当空白。
 */
XQ_TEST(XTextDocumentApi, markdownWrap80UnicodeSpace)
{
    static const char* const kSpaces[4] = {
        "\xC2\xA0",         /* U+00A0 NBSP */
        "\xE2\x80\x80",     /* U+2000 EN QUAD */
        "\xE2\x80\x83",     /* U+2003 EM SPACE */
        "\xE3\x80\x80"      /* U+3000 IDEOGRAPHIC SPACE */
    };
    static const char* const kNames[4] = {
        "U+00A0 NBSP", "U+2000 EN QUAD", "U+2003 EM SPACE",
        "U+3000 IDEOGRAPHIC SPACE"
    };
    XTextDocument* doc = XTextDocument_create();
    char text[160];
    char expect[256];
    char* md;
    int i;
    int j;
    int o;
    XQ_REQUIRE(doc != NULL);

    for (i = 0; i < 4; ++i) {
        int sl = (int)strlen(kSpaces[i]);

        /* ⑥ 78a + <空白> + 12b（91 列）⇒ 78a\n12b\n\n（空白丢弃）。 */
        o = 0;
        for (j = 0; j < 78; ++j) text[o++] = 'a';
        XMemcpy(text + o, kSpaces[i], (size_t)sl);
        o += sl;
        for (j = 0; j < 12; ++j) text[o++] = 'b';
        text[o] = '\0';
        XTextDocument_setPlainText(doc, text);
        md = XTextDocument_toMarkdown(doc,
                                      XTextDocumentMarkdownFeature_DialectGitHub);
        XQ_REQUIRE(md != NULL);
        o = 0;
        for (j = 0; j < 78; ++j) expect[o++] = 'a';
        expect[o++] = '\n';
        for (j = 0; j < 12; ++j) expect[o++] = 'b';
        XMemcpy(expect + o, "\n\n", 3);
        o += 2;
        XQ_CHECK_MSG(strcmp(md, expect) == 0,
                     "%s 91 列段落的折行位置应与 Qt 探针一致（空白丢弃），"
                     "实际=[%s]", kNames[i], md);
        XFree_System(md);

        /* ⑦ 40a + ' ' + 37a + <空白> + 12b：最近空白必须是第 78 列的
         *   非 ASCII 空白（只认 ASCII 会折在第 40 列）。 */
        o = 0;
        for (j = 0; j < 40; ++j) text[o++] = 'a';
        text[o++] = ' ';
        for (j = 0; j < 37; ++j) text[o++] = 'a';
        XMemcpy(text + o, kSpaces[i], (size_t)sl);
        o += sl;
        for (j = 0; j < 12; ++j) text[o++] = 'b';
        text[o] = '\0';
        XTextDocument_setPlainText(doc, text);
        md = XTextDocument_toMarkdown(doc,
                                      XTextDocumentMarkdownFeature_DialectGitHub);
        XQ_REQUIRE(md != NULL);
        o = 0;
        for (j = 0; j < 40; ++j) expect[o++] = 'a';
        expect[o++] = ' ';
        for (j = 0; j < 37; ++j) expect[o++] = 'a';
        expect[o++] = '\n';
        for (j = 0; j < 12; ++j) expect[o++] = 'b';
        XMemcpy(expect + o, "\n\n", 3);
        o += 2;
        XQ_CHECK_MSG(strcmp(md, expect) == 0,
                     "%s 段落的最近空白应是该码点（第 78 列）并与 Qt 探针"
                     "一致，实际=[%s]", kNames[i], md);
        XFree_System(md);
    }

    /* ⑧ 负控：U+200B 零宽空格（QChar::isSpace=false）⇒ 不可折 ⇒ 整段前
     *    换行（Qt wi<0 分支；探针 zwsp_U+200B）。 */
    o = 0;
    for (j = 0; j < 78; ++j) text[o++] = 'a';
    XMemcpy(text + o, "\xE2\x80\x8B", 4);
    o += 3;
    for (j = 0; j < 12; ++j) text[o++] = 'b';
    text[o] = '\0';
    XTextDocument_setPlainText(doc, text);
    md = XTextDocument_toMarkdown(doc,
                                  XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    o = 0;
    expect[o++] = '\n';
    XMemcpy(expect + o, text, (size_t)strlen(text) + 1);
    o += (int)strlen(text);
    XMemcpy(expect + o, "\n\n", 3);
    o += 2;
    XQ_CHECK_MSG(strcmp(md, expect) == 0,
                 "U+200B 不是空白：整段不可折，应先换行再整段输出"
                 "（Qt 探针 zwsp_U+200B），实际=[%s]", md);
    XFree_System(md);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [textdoc] 水平线：模型侧 isHorizontalRule（Qt 的
 *        BlockTrailingHorizontalRulerWidth，qtextformat.h:129）的导入/导出。
 * @details Qt 语义（本机 Qt 6.8.0 offscreen 探针
 *          /tmp/textdoc_probe_zJNt5r/probe2.cpp）：
 *          - `before` / 水平线块 / `after` ⇒ `before\n\n- - -\nafter\n\n`
 *            （qtextmarkdownwriter.cpp:491-493 规范形态 "- - -"）；
 *          - **末块水平线不输出**（writeBlock 的 ignoreEmpty 分支：
 *            末块空文本整块跳过 ⇒ 探针 `before` + 末 HR = "before\n\n"）；
 *          - 导入：`***` / `___` / `- - -` 都落同一属性（qtextmarkdownimporter
 *            .cpp:297-302）。
 *          边界：Setext 下划线（`Title\n---` 是 h2）、前置元材料的 `---`、
 *          围栏代码内的 `---` 都**不得**判成水平线。
 */
XQ_TEST(XTextDocumentApi, markdownHorizontalRule)
{
    XTextDocument* doc = XTextDocument_create();
    char* md;
    const char* fm;
    int bi;
    bool anyHr;
    XQ_REQUIRE(doc != NULL);

    /* ① 中段水平线：导入置位 + 导出 "- - -"。 */
    XTextDocument_setMarkdown(doc, "before\n\n- - -\n\nafter\n",
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 3);
    XQ_CHECK(XTextDocument_blockIsHorizontalRule(doc, 1));
    XQ_CHECK(!XTextDocument_blockIsHorizontalRule(doc, 0));
    XQ_CHECK(!XTextDocument_blockIsHorizontalRule(doc, 2));
    XQ_EQ_I64(XTextDocument_fragmentCount(doc, 1), 0);
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "before\n\n- - -\nafter\n\n") == 0,
                 "水平线往返应与 Qt 探针一致，实际=[%s]", md);
    XFree_System(md);

    /* ② `***` / `___` 变体 ⇒ 一律规范导出 "- - -"。 */
    XTextDocument_setMarkdown(doc, "a\n\n***\n\nb", 
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 3);
    XQ_CHECK(XTextDocument_blockIsHorizontalRule(doc, 1));
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "a\n\n- - -\nb\n\n") == 0,
                 "*** 水平线应规范导出为 - - -，实际=[%s]", md);
    XFree_System(md);
    XTextDocument_setMarkdown(doc, "a\n\n___\n\nb", 
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_CHECK(XTextDocument_blockIsHorizontalRule(doc, 1));
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "a\n\n- - -\nb\n\n") == 0,
                 "___ 水平线应规范导出为 - - -，实际=[%s]", md);
    XFree_System(md);

    /* ③ 末块水平线不输出（Qt ignoreEmpty 分支；探针 hr-end）。 */
    XTextDocument_setMarkdown(doc, "a\n\n- - -", 
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    XQ_CHECK(XTextDocument_blockIsHorizontalRule(doc, 1));
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "a\n\n") == 0,
                 "末块水平线应被跳过（Qt 探针同判），实际=[%s]", md);
    XFree_System(md);

    /* ④ Setext 下划线不得误判成水平线（`Title\n---` = h2）。 */
    XTextDocument_setMarkdown(doc, "Title\n---\n", 
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    {
        const XTDBlock* b0 = XTextDocument_findBlockByNumber(doc, 0);
        XQ_REQUIRE(b0 != NULL);
        XQ_EQ_I64(b0->headingLevel, 2);
    }
    XQ_CHECK(!XTextDocument_blockIsHorizontalRule(doc, 0));

    /* ⑤ 前置元材料的 `---` 不得误判（YAML 仍被抽取）。 */
    XTextDocument_setMarkdown(doc, "---\ntitle: x\n---\n\nbody", 
                               XTextDocumentMarkdownFeature_DialectGitHub);
    fm = XTextDocument_metaInformation(doc,
                                       (int)XTDMetaInformation_FrontMatter);
    XQ_CHECK_MSG(fm != NULL && strstr(fm, "title: x") != NULL,
                 "前置元材料应被抽取，实际=[%s]", fm ? fm : "(null)");
    anyHr = false;
    for (bi = 0; bi < XTextDocument_blockCount(doc); ++bi)
        if (XTextDocument_blockIsHorizontalRule(doc, bi)) anyHr = true;
    XQ_CHECK_MSG(!anyHr, "前置元材料的 --- 不应落成水平线块");
    /* fm 是 Qt 的**持久位**：setMarkdown/clear 都不复位（frontMatter 仅在
       setMetaInformation 赋值，qtextdocument.cpp:1191；
       QTextDocumentPrivate::clear qtextdocument_p.cpp:201-249 只清 title；
       importer 仅在「有前置段」时写入，qtextmarkdownimporter.cpp:144-160）
       ⇒ 同一 doc 对象上后续 toMarkdown 会继续输出它（Qt 同）。
       〔L4310 2026-12-01：toMarkdown 已消费 FrontMatter 位〕后续子例的
       输出探针锚定在**无 fm 文档**上，这里显式复位保持探针同构口径。 */
    XTextDocument_setMetaInformation(doc,
                                     (int)XTDMetaInformation_FrontMatter, "");

    /* ⑥ 围栏代码内的 `---` 不得误判（代码块内容原样）。 */
    XTextDocument_setMarkdown(doc, "```\n---\n```\n", 
                               XTextDocumentMarkdownFeature_DialectGitHub);
    anyHr = false;
    for (bi = 0; bi < XTextDocument_blockCount(doc); ++bi)
        if (XTextDocument_blockIsHorizontalRule(doc, bi)) anyHr = true;
    XQ_CHECK_MSG(!anyHr, "围栏代码内的 --- 不应落成水平线块");
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strstr(md, "```\n---\n") != NULL,
                 "围栏代码内的 --- 应原样保留，实际=[%s]", md);
    XFree_System(md);

    /* ④b 水平线紧贴下一行（无空行）：仍独立成块，after 不被并进线段
     *     （输出同 Qt 的 hr-mid 探针字节）。 */
    XTextDocument_setMarkdown(doc, "a\n\n- - -\nafter", 
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 3);
    XQ_CHECK(XTextDocument_blockIsHorizontalRule(doc, 1));
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "a\n\n- - -\nafter\n\n") == 0,
                 "水平线后紧跟的段落应独立成块，实际=[%s]", md);
    XFree_System(md);

    /* ④c 文档仅一条水平线 ⇒ 末块不输出（Qt 探针 hr-only ⇒ ""）。 */
    XTextDocument_setMarkdown(doc, "---", 
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_CHECK(XTextDocument_blockIsHorizontalRule(doc, 0));
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "") == 0,
                 "仅一条水平线的文档应导出空串（Qt 探针同判），实际=[%s]", md);
    XFree_System(md);

    /* ④d 紧贴段落行的 `***` 也是水平线（Setext 下划线只有 = 与 -）。
     *    Qt 探针 "para\n***\nafter" ⇒ 3 块、输出 "para\n\n- - -\nafter\n\n"。 */
    XTextDocument_setMarkdown(doc, "para\n***\nafter\n", 
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 3);
    XQ_CHECK(XTextDocument_blockIsHorizontalRule(doc, 1));
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "para\n\n- - -\nafter\n\n") == 0,
                 "紧贴段落的 *** 应成水平线（Qt 探针同判），实际=[%s]", md);
    XFree_System(md);

    /* ④e 紧贴段落行的 `---` 是 Setext h2（不得误判成水平线）。
     *    Qt 探针 "para\n---\nafter" ⇒ "## para\n\nafter\n\n"。 */
    XTextDocument_setMarkdown(doc, "para\n---\nafter\n", 
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    {
        const XTDBlock* b0 = XTextDocument_findBlockByNumber(doc, 0);
        XQ_REQUIRE(b0 != NULL);
        XQ_EQ_I64(b0->headingLevel, 2);
    }
    XQ_CHECK(!XTextDocument_blockIsHorizontalRule(doc, 0));
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "## para\n\nafter\n\n") == 0,
                 "紧贴段落的 --- 应是 Setext h2（Qt 探针同判），实际=[%s]",
                 md);
    XFree_System(md);

    /* ⑦ 程序化置位/清除（对标 QTextBlockFormat 属性开关）。 */
    XTextDocument_setPlainText(doc, "x\ny");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    XTextDocument_setBlockHorizontalRule(doc, 0, true);
    XQ_CHECK(XTextDocument_blockIsHorizontalRule(doc, 0));
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "- - -\ny\n\n") == 0,
                 "程序化水平线应导出为 - - -，实际=[%s]", md);
    XFree_System(md);
    XTextDocument_setBlockHorizontalRule(doc, 0, false);
    XQ_CHECK(!XTextDocument_blockIsHorizontalRule(doc, 0));
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    /* 两段普通段落 = "x\n\ny\n\n"（Qt 探针 setPlainText("x\ny") ⇒ 同字节）。 */
    XQ_CHECK_MSG(strcmp(md, "x\n\ny\n\n") == 0,
                 "清除水平线标记后应还原段落，实际=[%s]", md);
    XFree_System(md);

    XClassDelete((XClass*)doc);
}

/** @brief [textdoc] 图片资源提供者（供图给 setMarkdown 的解析期）。
 *  @details 解析器入口走 `XTextDocument_clear`（公开 clear 会清
 *           addResource 登记表）⇒ 图片必须经 provider 提供，与既有
 *           图片导入用例同口径（XMarkdownImageTableAlignTest 的
 *           xmit_imageProvider）。 */
static const void* xtda_imageProvider(void* userData, int type,
                                      const char* url)
{
    if (type == (int)XTDResourceType_ImageResource && url &&
        XStrcmp(url, "cat.png") == 0)
        return userData;
    return NULL;
}

/**
 * @brief [textdoc] 图片 alt/title（Qt ImageAltText=0x5002 / ImageTitle=0x5001，
 *        qtextformat.h:239-240）的导入/导出。
 * @details Qt 语义（本机 Qt 6.8.0 offscreen 探针
 *          /tmp/textdoc_probe_zJNt5r/probe.cpp）：
 *          - alt+title ⇒ `![a cat](cat.png "Kitten")`；
 *          - 只有 alt ⇒ `![a cat](cat.png)`（title 非空才写，:570-572）；
 *          - alt 空 ⇒ `![image](cat.png)`（desc.isEmpty() ⇒ "image"，:565-568）。
 *          导入端按 URL 对齐（解析器只在资源命中时建片段），程序化入口
 *          XTextDocument_setFragmentImageText 对标 QTextImageFormat 的
 *          setProperty(ImageAltText/ImageTitle)。
 */
XQ_TEST(XTextDocumentApi, markdownImageAltTitle)
{
    XTextDocument* doc = XTextDocument_create();
    XImage img;
    XImage img2;
    char* md;
    int fi;
    int blockIndex;
    XQ_REQUIRE(doc != NULL);
    XImage_init_ex(&img, 4, 3, XImageFormat_ARGB32);
    XImage_fill(&img, 0xFF112233u);
    /* 公开 clear 会清登记表 ⇒ 供图走 provider（解析期一直有效）。 */
    XTextDocument_setResourceProvider(doc, xtda_imageProvider, &img);

    /* ① alt + title 往返。 */
    XTextDocument_setMarkdown(doc, "![a cat](cat.png \"Kitten\")\n",
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_EQ_I64(XTextDocument_fragmentCount(doc, 0), 1);
    XQ_EQ_STR(XTextDocument_fragmentImageName(doc, 0, 0), "cat.png");
    XQ_EQ_STR(XTextDocument_fragmentImageAltText(doc, 0, 0), "a cat");
    XQ_EQ_STR(XTextDocument_fragmentImageTitle(doc, 0, 0), "Kitten");
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "![a cat](cat.png \"Kitten\")\n\n") == 0,
                 "alt/title 往返应与 Qt 探针一致，实际=[%s]", md);
    XFree_System(md);

    /* ② 只有 alt（title 非空才写）。 */
    XTextDocument_setMarkdown(doc, "![a cat](cat.png)\n",
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_EQ_STR(XTextDocument_fragmentImageAltText(doc, 0, 0), "a cat");
    XQ_EQ_STR(XTextDocument_fragmentImageTitle(doc, 0, 0), "");
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "![a cat](cat.png)\n\n") == 0,
                 "仅 alt 的图片导出应与 Qt 探针一致，实际=[%s]", md);
    XFree_System(md);

    /* ③ alt 空 ⇒ 导出回落 "image"（Qt desc.isEmpty() 分支）。 */
    XTextDocument_setMarkdown(doc, "![](cat.png)\n",
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_EQ_STR(XTextDocument_fragmentImageAltText(doc, 0, 0), "");
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "![image](cat.png)\n\n") == 0,
                 "空 alt 应回落 image（Qt 同判），实际=[%s]", md);
    XFree_System(md);

    XClassDeinit((XClass*)&img); /* provider 已用完（解析期结束）。 */

    /* ④ 程序化入口 + 非图片片段拒绝 + clone 复制。 */
    XImage_init_ex(&img2, 2, 2, XImageFormat_ARGB32);
    XImage_fill(&img2, 0xFF445566u);
    XTextDocument_setPlainText(doc, "x");
    fi = XTextDocument_insertImageName(doc, "cat.png", &img2);
    XQ_CHECK(fi >= 0);
    blockIndex = XTextDocument_blockCount(doc) - 1;
    XQ_CHECK(XTextDocument_setFragmentImageText(doc, blockIndex, fi, "alt",
                                                "T"));
    XQ_EQ_STR(XTextDocument_fragmentImageAltText(doc, blockIndex, fi), "alt");
    XQ_EQ_STR(XTextDocument_fragmentImageTitle(doc, blockIndex, fi), "T");
    md = XTextDocument_toMarkdown(doc, XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK_MSG(strcmp(md, "x![alt](cat.png \"T\")\n\n") == 0,
                 "程序化 alt/title 导出应与 Qt 探针同形，实际=[%s]", md);
    XFree_System(md);
    /* 非图片片段（块首文本片段）拒绝。 */
    XQ_CHECK(!XTextDocument_setFragmentImageText(doc, 0, 0, "bad", "bad"));
    /* 越界下标拒绝。 */
    XQ_CHECK(!XTextDocument_setFragmentImageText(doc, 99, 0, "bad", "bad"));
    {
        XTextDocument* copy = XTextDocument_clone(doc);
        XQ_REQUIRE(copy != NULL);
        XQ_EQ_STR(XTextDocument_fragmentImageAltText(copy, blockIndex, fi),
                  "alt");
        XQ_EQ_STR(XTextDocument_fragmentImageTitle(copy, blockIndex, fi),
                  "T");
        XClassDelete((XClass*)copy);
    }
    XClassDeinit((XClass*)&img2);

    /* ⑤ 代码区里的同名伪规格不得抢 alt（围栏/行内/缩进代码里的
       ![x](cat.png) 不产生图片片段；md4c 按 verbatim 处理，Qt 只在
       MD_SPAN_IMG 时设 alt/title）。回填扫描器必须同视界跳过代码区。 */
    {
        XImage img3;
        const char* mdCode =
            "```\n![first](cat.png)\n```\n\n"
            "`![inline](cat.png)`\n\n"
            "    ![indent](cat.png)\n\n"
            "![second](cat.png)\n";
        int b;
        int f;
        int bi = -1;
        int fi2 = -1;
        XImage_init_ex(&img3, 2, 2, XImageFormat_ARGB32);
        XImage_fill(&img3, 0xFF778899u);
        XTextDocument_setResourceProvider(doc, xtda_imageProvider, &img3);
        XTextDocument_setMarkdown(doc, mdCode,
                                   XTextDocumentMarkdownFeature_DialectGitHub);
        for (b = 0; b < XTextDocument_blockCount(doc) && bi < 0; ++b) {
            int nf = XTextDocument_fragmentCount(doc, b);
            for (f = 0; f < nf; ++f) {
                if (strcmp(XTextDocument_fragmentImageName(doc, b, f),
                           "cat.png") == 0) {
                    bi = b;
                    fi2 = f;
                    break;
                }
            }
        }
        XQ_REQUIRE(bi >= 0);
        XQ_CHECK_MSG(strcmp(XTextDocument_fragmentImageAltText(doc, bi, fi2),
                            "second") == 0,
                     "代码区伪规格不得抢 alt（应=second，实得 %s）",
                     XTextDocument_fragmentImageAltText(doc, bi, fi2));
        XClassDeinit((XClass*)&img3);
    }

    XClassDelete((XClass*)doc);
}

/* ==================== ⑥ 帧与对象 ==================== */

/**
 * 验收⑥：rootFrame 覆盖全文；frameAt 按块位映射（表格块 ⇒ 表格帧，
 * 其余 ⇒ 根帧）；object/objectForFormat 定位图片对象。
 */
XQ_TEST(XTextDocumentApi, framesAndObjects)
{
    XTextDocument* doc = XTextDocument_create();
    XTextFrame frame;
    XTextObject obj;
    XTextFormat fmt;
    int objIndex;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_appendText(doc, "hello", NULL);

    /* 根帧：position=0、length=纯文本长（不含块分隔符；Qt 探针
     * "hello" ⇒ rootFrame lastPosition-firstPosition = 5）。 */
    XQ_CHECK(XTextDocument_rootFrame(doc, &frame));
    XQ_EQ_I64(frame.m_position, 0);
    XQ_EQ_I64(frame.m_length, 5);
    XQ_EQ_I64(frame.m_tableIndex, -1);

    /* 非表格块 ⇒ 根帧。 */
    XQ_CHECK(XTextDocument_frameAt(doc, 2, &frame));
    XQ_EQ_I64(frame.m_tableIndex, -1);
    XQ_EQ_I64(frame.m_length, 5);

    /* 表格块 ⇒ 表格帧。 */
    XTextDocument_setMarkdown(doc, "| a | b |\n| --- | --- |\n| 1 | 2 |",
                               XTextDocumentMarkdownFeature_DialectGitHub);
    XQ_CHECK(XTextDocument_tableCount(doc) >= 1);
    {
        int bi = -1;
        int i;
        for (i = 0; i < XTextDocument_blockCount(doc); ++i) {
            if (XTextDocument_blockIsTableItem(doc, i)) { bi = i; break; }
        }
        XQ_CHECK_MSG(bi >= 0, "应有表格单元格块");
        if (bi >= 0) {
            XQ_CHECK(XTextDocument_frameAt(doc, bi, &frame));
            XQ_CHECK_MSG(frame.m_tableIndex >= 0,
                         "表格块应映射到表格帧（而非根帧）");
        }
    }

    /* 图片对象：insertImage 落图片片段 ⇒ 对象枚举命中。表格单元格也
     * 是对象（type=3），且在文档顺序上**先于**图片 ⇒ 图片对象的索引
     * = 表格单元格数。 */
    {
        XImage img;
        int idx = -1;
        int k;
        XImage_init_ex(&img, 4, 3, XImageFormat_ARGB32);
        XImage_fill(&img, 0xFF00FF00u);
        XTextDocument_insertImage(doc, &img);
        XClassDeinit((XClass*)&img);
        for (k = 0; k < 16; ++k) {
            XTextObject cand;
            if (!XTextDocument_object(doc, k, &cand)) break;
            if (cand.m_type == 1) { idx = k; break; }
        }
        XQ_CHECK_MSG(idx >= 0, "应有图片对象（type=ImageObject）");
        if (idx >= 0) {
            XQ_CHECK(XTextDocument_object(doc, idx, &obj));
            XQ_EQ_I64(obj.m_type, 1);
            XQ_EQ_I64(obj.m_objectIndex, idx);
            /* objectForFormat 唯一判据：ObjectIndex 属性定位（Qt
             * QTextDocumentPrivate::objectForFormat：f.objectIndex()）。 */
            XTextFormat_init(&fmt, XTextFormatType_CharFormat);
            XTextFormat_setProperty_int(&fmt, XTextFormatProperty_ObjectIndex,
                                        idx);
            XQ_CHECK(XTextDocument_objectForFormat(doc, &fmt, &obj));
            XQ_EQ_I64(obj.m_objectIndex, idx);
            XTextFormat_deinit(&fmt);
            /* [Q68 对齐 2026-12-11] 只有 ObjectType=ImageObject(1)、
             * 无 ObjectIndex ⇒ Qt 侧 f.objectIndex()=-1 ⇒ nullptr；旧实现的
             * 「首个图片对象」回落必须已删除（旧行为此处返回 true ⇒ 本断言红）。 */
            XTextFormat_init(&fmt, XTextFormatType_CharFormat);
            XTextFormat_setProperty_int(&fmt, XTextFormatProperty_ObjectType,
                                        1);
            XQ_CHECK_MSG(!XTextDocument_objectForFormat(doc, &fmt, &obj),
                         "无 ObjectIndex 时 ObjectType 不得回落首个图片对象");
            /* 只有 ImageName ⇒ 同样未命中；旧实现的「同名/首个图片」
             * 回落必须已删除。 */
            XTextFormat_setProperty_string(&fmt,
                                           XTextFormatProperty_ImageName,
                                           "no-such-image.png");
            XQ_CHECK_MSG(!XTextDocument_objectForFormat(doc, &fmt, &obj),
                         "无 ObjectIndex 时 ImageName 不得回落图片对象");
            XTextFormat_deinit(&fmt);
        }
        /* 表格单元格对象（type=3，携带表格索引与行列）。 */
        {
            int cellIdx = -1;
            for (k = 0; k < 16; ++k) {
                XTextObject cand;
                if (!XTextDocument_object(doc, k, &cand)) break;
                if (cand.m_type == 3) { cellIdx = k; break; }
            }
            XQ_CHECK_MSG(cellIdx >= 0, "应有表格单元格对象");
            if (cellIdx >= 0) {
                XQ_CHECK(XTextDocument_object(doc, cellIdx, &obj));
                XQ_CHECK_MSG(obj.m_tableIndex >= 0, "单元格对象应带表格索引");
                XQ_CHECK_MSG(obj.m_row >= 0 && obj.m_col >= 0,
                             "单元格对象应带行列号");
                /* [Q68 对齐 2026-12-11] 只有 ObjectType=TableCellObject(3)、
                 * 无 ObjectIndex ⇒ 未命中（Qt objectIndex()=-1）；旧实现的
                 * 「首个单元格对象」回落必须已删除。 */
                XTextFormat_init(&fmt, XTextFormatType_CharFormat);
                XTextFormat_setProperty_int(&fmt,
                                            XTextFormatProperty_ObjectType, 3);
                XQ_CHECK_MSG(!XTextDocument_objectForFormat(doc, &fmt, &obj),
                             "无 ObjectIndex 时 ObjectType 不得回落单元格对象");
                XTextFormat_deinit(&fmt);
            }
        }
    }
    /* 越界索引不命中。 */
    XQ_CHECK(!XTextDocument_object(doc, 99, &obj));
    XQ_CHECK(!XTextDocument_rootFrame(NULL, &frame));
    XQ_CHECK(!XTextDocument_frameAt(NULL, 0, &frame));
    XQ_CHECK(!XTextDocument_object(NULL, 0, &obj));
    XQ_CHECK(!XTextDocument_objectForFormat(NULL, NULL, &obj));

    /* ==== [T1 2026-12-03] rootFrame 的 FrameFormat 回读/写入往返 ====
     * 对齐 Qt：rootFrame()->frameFormat() 是 QTextFrameFormat（type=5），
     * FrameMargin（0x4001）恒等于 documentMargin，且 setDocumentMargin 是
     * 唯一写入口（qtextdocument.cpp:782-785 单向镜像）。 */
    {
        XTextFormat rf;
        XTextFormat_init(&rf, XTextFormatType_CharFormat);
        XQ_CHECK(XTextDocument_rootFrameFormat(doc, &rf));
        XQ_EQ_I64(XTextFormat_type(&rf), (int)XTextFormatType_FrameFormat);
        XQ_CHECK(XTextFormat_hasProperty(
            &rf, (int)XTextDocumentFormatProperty_FrameMargin));
        /* 缺省 4.0 = documentMargin 缺省。 */
        {
            double d = XTextFormat_doubleProperty(
                &rf, (int)XTextDocumentFormatProperty_FrameMargin);
            XQ_CHECK(d > 3.999 && d < 4.001);
        }
        XTextFormat_deinit(&rf);
        /* 写入：setDocumentMargin 同拍把镜像写进根帧格式 + documentMargin。 */
        XTextDocument_setDocumentMargin(doc, 7.5);
        XQ_CHECK(XTextDocument_rootFrameFormat(doc, &rf));
        {
            double d = XTextFormat_doubleProperty(
                &rf, (int)XTextDocumentFormatProperty_FrameMargin);
            XQ_CHECK(d > 7.499 && d < 7.501);
        }
        XTextFormat_deinit(&rf);
        {
            double m = XTextDocument_documentMargin(doc);
            XQ_CHECK(m > 7.499 && m < 7.501);
        }
    }

    /* ==== [T1 2026-12-03] 多块根帧跨度 ====
     * 根帧覆盖全文纯文本长度（不含块分隔符）："aa\nbbb\nc" ⇒ 2+3+1=6。 */
    {
        XTextDocument* multi = XTextDocument_create();
        XQ_REQUIRE(multi != NULL);
        XTextDocument_setPlainText(multi, "aa\nbbb\nc");
        XQ_CHECK(XTextDocument_rootFrame(multi, &frame));
        XQ_EQ_I64(frame.m_position, 0);
        XQ_EQ_I64(frame.m_length, 6);
        XQ_EQ_I64(frame.m_tableIndex, -1);
        XClassDelete((XClass*)multi);
    }

    /* ==== [T1 2026-12-03] 对象索引缓存：命中 / 失效重建 ====
     * 对齐 Qt 的「对象注册表 + 变更即失效」机制：首次查询建缓存，重复查询
     * 命中（代数不变）；任何文本/格式变更令缓存失效（代数递增、条目数随
     * 内容变化），下一次查询重建且 objectForFormat 的 ObjectIndex 判据不退化。 */
    {
        XTextDocument* cdoc = XTextDocument_create();
        XImage img;
        int gen0;
        int gen1;
        int cnt0;
        XQ_REQUIRE(cdoc != NULL);
        XTextDocument_appendText(cdoc, "abc", NULL);
        XImage_init_ex(&img, 2, 2, XImageFormat_ARGB32);
        XImage_fill(&img, 0xFF112233u);
        /* 精确片段位置：图片插在块内 "abc" 之后 ⇒ m_position = 0+3 = 3
         * （旧口径记块起点 0；T1 改为片段真实偏移）。 */
        XTextDocument_insertImage(cdoc, &img);
        XClassDeinit((XClass*)&img);
        XQ_CHECK(XTextDocument_object(cdoc, 0, &obj)); /* 命中即建缓存 */
        XQ_EQ_I64(XTextDocument_objectCacheCount(cdoc), 1);
        XQ_EQ_I64(obj.m_type, 1);
        XQ_EQ_I64(obj.m_position, 3);
        gen0 = XTextDocument_objectCacheGeneration(cdoc);
        cnt0 = XTextDocument_objectCacheCount(cdoc);
        /* 重复查询 = 缓存命中：代数不变、条目数不变。 */
        XQ_CHECK(XTextDocument_object(cdoc, 0, &obj));
        XQ_EQ_I64(XTextDocument_objectCacheGeneration(cdoc), gen0);
        XQ_EQ_I64(XTextDocument_objectCacheCount(cdoc), cnt0);
        /* objectForFormat 的 ObjectIndex 判据在缓存命中态仍成立。 */
        XTextFormat_init(&fmt, XTextFormatType_CharFormat);
        XTextFormat_setProperty_int(&fmt, XTextFormatProperty_ObjectIndex, 0);
        XQ_CHECK(XTextDocument_objectForFormat(cdoc, &fmt, &obj));
        XQ_EQ_I64(obj.m_objectIndex, 0);
        XTextFormat_deinit(&fmt);
        /* 变更（追加一段文本）⇒ 缓存失效：代数递增；下一次查询重建。 */
        XTextDocument_appendText(cdoc, "XYZ", NULL);
        gen1 = XTextDocument_objectCacheGeneration(cdoc);
        XQ_CHECK_MSG(gen1 > gen0, "文本变更后对象缓存代数应递增（失效）");
        XQ_EQ_I64(XTextDocument_objectCacheCount(cdoc), 0); /* 已失效 */
        XQ_CHECK(XTextDocument_object(cdoc, 0, &obj));      /* 重建 */
        XQ_EQ_I64(XTextDocument_objectCacheGeneration(cdoc), gen1);
        XQ_EQ_I64(XTextDocument_objectCacheCount(cdoc), cnt0);
        /* 再插一张图 ⇒ 两张图片对象，重建后索引连续、位置精确。 */
        XImage_init_ex(&img, 2, 2, XImageFormat_ARGB32);
        XImage_fill(&img, 0xFF00FF00u);
        XTextDocument_insertImage(cdoc, &img);
        XClassDeinit((XClass*)&img);
        XQ_CHECK(XTextDocument_objectCacheCount(cdoc) == 0 ||
                 XTextDocument_objectCacheGeneration(cdoc) > gen1);
        XQ_CHECK(XTextDocument_object(cdoc, 1, &obj));
        XQ_EQ_I64(obj.m_objectIndex, 1);
        XQ_EQ_I64(obj.m_type, 1);
        XClassDelete((XClass*)cdoc);
    }
    XClassDelete((XClass*)doc);
}

/**
 * @brief [Q68 对齐 2026-12-11] objectForFormat 严格 = ObjectIndex 单判据。
 * @details Qt 6.8 原文：objectForFormat(f) = objectForIndex(f.objectIndex())
 *          （qtextdocument_p.cpp:1600-1603）；objectIndex() 无属性/非 int
 *          返回 -1（qtextformat.cpp:1277-1285），objectForIndex(-1)=nullptr
 *          （:1580-1583）。旧 X 实现的 ObjectType/ImageName 回落会给无
 *          ObjectIndex 的格式返回对象——与本用例断言相反，能杀死旧行为。
 */
XQ_TEST(XTextDocumentApi, objectForFormatOnlyObjectIndex)
{
    XTextDocument* doc = XTextDocument_create();
    XImage img;
    XTextObject obj;
    XTextFormat fmt;

    XQ_REQUIRE(doc != NULL);
    XImage_init_ex(&img, 2, 2, XImageFormat_ARGB32);
    XImage_fill(&img, 0xFF00FF00u);
    XQ_REQUIRE(XTextDocument_insertImageName(doc, "first.png", &img) >= 0);
    XQ_REQUIRE(XTextDocument_insertImageName(doc, "second.png", &img) >= 0);
    XClassDeinit((XClass*)&img);

    /* 两张图片 ⇒ 对象 0/1（均 type=ImageObject）。 */
    XQ_REQUIRE(XTextDocument_object(doc, 0, &obj));
    XQ_EQ_I64(obj.m_type, 1);
    XQ_REQUIRE(XTextDocument_object(doc, 1, &obj));
    XQ_EQ_I64(obj.m_type, 1);

    /* ① ImageName 指向**真实存在**的图片、无 ObjectIndex ⇒ 未命中
     *    （旧行为「同名优先」会返回图片 0 ⇒ 本断言红）。 */
    XTextFormat_init(&fmt, XTextFormatType_CharFormat);
    XTextFormat_setProperty_string(&fmt, XTextFormatProperty_ImageName,
                                   "first.png");
    XQ_CHECK_MSG(!XTextDocument_objectForFormat(doc, &fmt, &obj),
                 "仅 ImageName（即使同名）不得定位对象");
    XTextFormat_deinit(&fmt);

    /* ② ObjectType=ImageObject(1)、无 ObjectIndex ⇒ 未命中。 */
    XTextFormat_init(&fmt, XTextFormatType_CharFormat);
    XTextFormat_setProperty_int(&fmt, XTextFormatProperty_ObjectType, 1);
    XQ_CHECK_MSG(!XTextDocument_objectForFormat(doc, &fmt, &obj),
                 "仅 ObjectType 不得定位对象");
    XTextFormat_deinit(&fmt);

    /* ③ 负 ObjectIndex ⇒ 未命中（Qt objectForIndex(-1)=nullptr）。 */
    XTextFormat_init(&fmt, XTextFormatType_CharFormat);
    XTextFormat_setProperty_int(&fmt, XTextFormatProperty_ObjectIndex, -1);
    XQ_CHECK_MSG(!XTextDocument_objectForFormat(doc, &fmt, &obj),
                 "负 ObjectIndex 不得定位对象");
    XTextFormat_deinit(&fmt);

    /* ④ 越界 ObjectIndex ⇒ 未命中。 */
    XTextFormat_init(&fmt, XTextFormatType_CharFormat);
    XTextFormat_setProperty_int(&fmt, XTextFormatProperty_ObjectIndex, 99);
    XQ_CHECK_MSG(!XTextDocument_objectForFormat(doc, &fmt, &obj),
                 "越界 ObjectIndex 不得定位对象");
    XTextFormat_deinit(&fmt);

    /* ⑤ ObjectIndex=1 与 ObjectType/ImageName 同在 ⇒ 以 ObjectIndex 为准，
     *   返回对象 1（不是同名图片 0）；证明单判据未被回落干扰。 */
    XTextFormat_init(&fmt, XTextFormatType_CharFormat);
    XTextFormat_setProperty_int(&fmt, XTextFormatProperty_ObjectIndex, 1);
    XTextFormat_setProperty_int(&fmt, XTextFormatProperty_ObjectType, 1);
    XTextFormat_setProperty_string(&fmt, XTextFormatProperty_ImageName,
                                   "first.png");
    XQ_CHECK(XTextDocument_objectForFormat(doc, &fmt, &obj));
    XQ_EQ_I64(obj.m_objectIndex, 1);
    XTextFormat_deinit(&fmt);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [Q68 对齐 2026-12-11] findBlockByLineNumber 按**视觉行号**映射块。
 * @details Qt 6.8 qtextdocument.cpp:1687-1691 `findNode(line, 2)`（field 2 =
 *          每块视觉行数，qtextobject.cpp:1393-1410）；软折行时多行同块，
 *          越界/负 ⇒ 无效块。旧 X 实现把行号当块号，在本用例必然错位/越界。
 */
XQ_TEST(XTextDocumentApi, findBlockByLineNumberVisualRows)
{
    XTextDocument* doc = xtda_makeDoc();
    XTextDocumentLayout* lay;
    XTextDocLayoutRow row;
    XSizeF ps;
    const XTDBlock* b0;
    const XTDBlock* b1;
    int rows;
    int i;
    int b0Rows;

    XQ_REQUIRE(doc != NULL);
    lay = XTextDocument_documentLayout(doc);
    XQ_REQUIRE(lay != NULL);
    ps.width = 200.0f;
    ps.height = -1.0f; /* 不分页，行表顺序 = 文档顺序 */
    XTextDocument_setPageSize(doc, ps);

    /* 单块 8 词 @200px ⇒ 软折成多行（XTextPrint rowLevelPageBreak 同款口径）。 */
    for (i = 0; i < 8; ++i)
        XTextDocument_appendText(doc, i < 7 ? "ABCDEFGHIJ " : "ABCDEFGHIJ", NULL);
    XQ_REQUIRE(XTextDocument_blockCount(doc) == 1);
    rows = XTextDocumentLayout_rowCount(lay);
    XQ_CHECK_MSG(rows >= 3, "单块应软折成多行（实得 %d）", rows);
    for (i = 0; i < rows; ++i) {
        XQ_REQUIRE(XTextDocumentLayout_rowAt(lay, i, &row));
        XQ_EQ_I64(row.m_blockIndex, 0);
    }
    b0 = XTextDocument_findBlockByNumber(doc, 0);
    XQ_REQUIRE(b0 != NULL);
    /* 每个视觉行都映射回块 0：旧实现第 1 行起即取块 1 / NULL ⇒ 红。 */
    for (i = 0; i < rows; ++i)
        XQ_CHECK_MSG(XTextDocument_findBlockByLineNumber(doc, i) == b0,
                     "视觉行 %d 应属块 0（旧口径错取块 %d）", i, i);
    b0Rows = rows;

    /* 追加第 2 块（另 4 词）：行表继续，行号 b0Rows.. 属块 1。 */
    XTextDocument_appendBlock(doc, NULL);
    for (i = 0; i < 4; ++i)
        XTextDocument_appendText(doc, i < 3 ? "ABCDEFGHIJ " : "ABCDEFGHIJ", NULL);
    XQ_REQUIRE(XTextDocument_blockCount(doc) == 2);
    rows = XTextDocumentLayout_rowCount(lay);
    XQ_CHECK_MSG(rows > b0Rows, "追加块后总视觉行数应增加");
    b1 = XTextDocument_findBlockByNumber(doc, 1);
    XQ_REQUIRE(b1 != NULL);
    for (i = b0Rows; i < rows; ++i)
        XQ_CHECK_MSG(XTextDocument_findBlockByLineNumber(doc, i) == b1,
                     "视觉行 %d 应属块 1（旧口径错取块 %d）", i, i);

    /* 越界 / 负行号 ⇒ NULL（Qt findNode 返回 0 ⇒ 无效块）。 */
    XQ_CHECK_MSG(XTextDocument_findBlockByLineNumber(doc, rows) == NULL,
                 "等于总行数的行号应越界返回 NULL");
    XQ_CHECK_MSG(XTextDocument_findBlockByLineNumber(doc, -1) == NULL,
                 "负行号应返回 NULL");
    XQ_CHECK(XTextDocument_findBlockByLineNumber(NULL, 0) == NULL);
    XClassDelete((XClass*)doc);
}

/* ==================== ⑧ 借用档布局器：文档析构时解绑 ==================== */

/**
 * 验收⑧：借用档布局器（`_borrow`）在文档析构时**解绑**（布局器的文档
 * 指针清空）——否则布局器仍持有已释放文档的 m_document，之后任何
 * `XTextDocumentLayout_ensureLayout`（读 XTextDocument_revision(m_document)）
 * 即 UAF 读。判据：文档释放后布局器仍可安全查询（无文档 ⇒ 行表为空、
 * 页数 1），且 XTextDocumentLayout_document 返回 NULL。
 */
XQ_TEST(XTextDocumentApi, borrowedLayoutUnboundOnDocDestroy)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocumentLayout* lay = XTextDocumentLayout_create();
    XQ_REQUIRE(doc != NULL);
    XQ_REQUIRE(lay != NULL);
    XTextDocument_setDocumentLayout_borrow(doc, lay);
    XQ_CHECK(XTextDocument_documentLayout(doc) == lay);
    XQ_CHECK(XTextDocumentLayout_document(lay) == doc);
    /* 文档析构 ⇒ 借用布局器被解绑（不释放）。 */
    XClassDelete((XClass*)doc);
    XQ_CHECK_MSG(XTextDocumentLayout_document(lay) == NULL,
                 "借用档布局器应在文档析构时解绑（文档指针清空）");
    /* 解绑后仍可安全查询（无 UAF、不崩）。 */
    XQ_EQ_I64(XTextDocumentLayout_pageCount(lay), 1);
    XQ_CHECK(XTextDocumentLayout_ensureLayout(lay));
    XClassDelete((XClass*)lay);
}

/* ==================== ⑨ XTextEdit_print 打印编辑器当前内容 ==================== */

/**
 * 验收⑨：`XTextEdit_print` 必须打印**编辑器当前内容**（与 toHtml 同源：
 * 纯文本编辑档且用户已改动 ⇒ 打印前先用编辑器纯文本重建文档），
 * 而不是过期镜像。
 * 前置构造（公开 API）：`XTextEdit_append` 的**纯文本分支**只改编辑器
 * 缓冲（XTextEdit.c:2186-2195 不同步文档），编辑器的 textChanged 又会
 * 清 `m_docRichSource`（xte_fwdTextChanged:1644-1652）⇒ 文档成为过期
 * 镜像。判据：打印前文档内容 ≠ 编辑器内容；**打印后文档内容 == 编辑器
 * 内容**（打印侧已按编辑器重建文档）。
 */
XQ_TEST(XTextDocumentApi, textEditPrintUsesCurrentEditorText)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XImage img;
    char* docPlain;
    XString* edPlain;

    XQ_REQUIRE(te != NULL);
    XTextEdit_setPlainText(te, "aaa");
    XTextEdit_append(te, "bbb");
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    docPlain = XTextDocument_toPlainText(doc);
    edPlain = XTextEdit_toPlainText(te);
    XQ_REQUIRE(docPlain != NULL);
    XQ_REQUIRE(edPlain != NULL);
    /* 前置：文档是过期镜像（与编辑器当前内容不同）。 */
    XQ_CHECK_MSG(XStrcmp(docPlain, XString_toUtf8(edPlain)) != 0,
                 "前置：文档应是过期镜像（doc=[%s] 编辑器=[%s])",
                 docPlain, XString_toUtf8(edPlain));

    /* 打印 ⇒ 先按编辑器纯文本重建文档 ⇒ 打印的是编辑器当前内容。 */
    XImage_init_ex(&img, 400, 120, XImageFormat_ARGB32);
    XImage_fill(&img, 0xFFFFFFFFu);
    XTextEdit_print(te, XImage_paintDevice(&img));
    XQ_CHECK_MSG(xtda_inkCount(&img) > 0, "打印应落墨");
    XClassDeinit((XClass*)&img);

    {
        char* after = XTextDocument_toPlainText(doc);
        XString* edAfter = XTextEdit_toPlainText(te);
        XQ_REQUIRE(after != NULL);
        XQ_REQUIRE(edAfter != NULL);
        XQ_CHECK_MSG(XStrcmp(after, XString_toUtf8(edAfter)) == 0,
                     "打印后文档应与编辑器内容一致（doc=[%s] 编辑器=[%s])",
                     after, XString_toUtf8(edAfter));
        XFree_System(after);
        /* toPlainText 返回堆 XString（IsHeap）：必须 XClassDelete
         * （deinit + free 壳）；XClassDeinit 只析构容器载荷，堆壳泄漏
         * （LSan 实报 112 字节 ×2，2026-11-18 门禁第 3 轮）。 */
        XClassDelete((XClass*)edAfter);
    }
    XFree_System(docPlain);
    XClassDelete((XClass*)edPlain);
    XClassDelete((XClass*)te);
}

/* ==================== ⑦ 表格格式渲染接线（B3 遗留） ==================== */

/**
 * 验收⑦：表格级格式（cellPadding/cellSpacing/border）**真正生效于
 * 渲染**——B3 批遗留：渲染仍用 B2 硬编码常量（网格 0xFFB0B0B0、
 * 内边距 6/4），本轮改为读 XTDTableFormat。
 * 判据：把 cellPadding 从缺省 4 调到 24 ⇒ 单元格变宽 ⇒ 渲染结果的
 * 墨迹右缘右移（改前恒定，与新值无关）。
 */
XQ_TEST(XTextDocumentApi, tableFormatAffectsRendering)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTDTableFormat fmt;
    XImage* img;
    int inkDefault;
    int inkPadded;
    int inkZero;

    XQ_REQUIRE(te != NULL);
    {
        XFont f = XWidget_font((XWidget*)te);
        XFont_setPixelSize(&f, 20);
        XWidget_setFont((XWidget*)te, &f);
        XClassDeinit((XClass*)&f);
    }
    XWidget_resize((XWidget*)te, 900, 240);
    XTextEdit_setMarkdown(te, "| a | b |\n| --- | --- |\n| 1 | 2 |");
    XTextEdit_setRichPreview(te, true);

    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_CHECK(XTextDocument_tableCount(doc) >= 1);
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &fmt));
    XQ_EQ_I64(fmt.cellPadding, 4); /* 缺省（Qt QTextTableFormat 同值）。 */
    XQ_EQ_I64(fmt.border, 1);
    XQ_EQ_I64(fmt.cellSpacing, 0);

    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    inkDefault = xtda_inkInRect(img, 5, 5, 895, 235);
    XClassDelete((XClass*)img);

    /* 改内边距 ⇒ 单元格变大（网格线更长、行更高）⇒ 表格区墨迹增多。 */
    fmt.cellPadding = 0;
    XQ_CHECK(XTextDocument_setTableFormat(doc, 0, &fmt));
    XWidget_update((XWidget*)te);
    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    inkZero = xtda_inkInRect(img, 5, 5, 895, 235);
    XClassDelete((XClass*)img);

    fmt.cellPadding = 24;
    XQ_CHECK(XTextDocument_setTableFormat(doc, 0, &fmt));
    XWidget_update((XWidget*)te);
    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    inkPadded = xtda_inkInRect(img, 5, 5, 895, 235);
    XClassDelete((XClass*)img);

    XQ_CHECK_MSG(inkDefault > 0, "默认格式应有墨迹");
    XQ_CHECK_MSG(inkZero < inkDefault,
                 "cellPadding 归零后表格应变小：归零=%d 默认=%d",
                 inkZero, inkDefault);
    XQ_CHECK_MSG(inkPadded > inkDefault,
                 "cellPadding 变大后表格应变大（网格更长/行更高）："
                 "默认=%d 加宽=%d 归零=%d",
                 inkDefault, inkPadded, inkZero);
    XClassDelete((XClass*)te);
}

/* ==================== ⑧ [B9] 表格纯字段级语义回归 ==================== */

/**
 * @brief 图像指定矩形内**精确颜色**像素计数（cell 前景/背景渲染判据）。
 */
static int xtda_colorInRect(XImage* img, int x0, int y0, int x1, int y1,
                            uint32_t color)
{
    int n = 0;
    int x;
    int y;
    if (!img) return 0;
    for (y = y0; y < y1 && y < XImage_height(img); ++y) {
        for (x = x0; x < x1 && x < XImage_width(img); ++x) {
            if (XImage_pixel(img, x, y) == color) n++;
        }
    }
    return n;
}

/**
 * 验收⑧-a：cellAt 越界返回 NULL；insert/remove 行列后 cellAt 索引正确；
 * resize 顺序与 Qt 一致（先列后行，qtexttable.cpp:617-631）。
 * 只读勘察空白（任务书现状）明确指出这些结构操作此前**完全无测试**。
 */
XQ_TEST(XTextDocumentApi, tableCellAtAndStructureOps)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDTableCell* cell;
    int bi00;
    int bi11;
    char text[32];
    char* got;
    int i;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 2, 2) == 0);

    /* cellAt 越界：行列任一越界 ⇒ NULL；合法格非 NULL。 */
    XQ_CHECK(XTextDocument_tableCellAt(doc, 0, 0, 0) != NULL);
    XQ_CHECK(XTextDocument_tableCellAt(doc, 0, -1, 0) == NULL);
    XQ_CHECK(XTextDocument_tableCellAt(doc, 0, 0, -1) == NULL);
    XQ_CHECK(XTextDocument_tableCellAt(doc, 0, 2, 0) == NULL);
    XQ_CHECK(XTextDocument_tableCellAt(doc, 0, 0, 2) == NULL);
    XQ_CHECK(XTextDocument_tableCellAt(doc, 1, 0, 0) == NULL);
    XQ_CHECK(XTextDocument_tableCellAt(NULL, 0, 0, 0) == NULL);

    /* 写入 4 格可识别文本（addFragment 到承载块）。 */
    for (i = 0; i < 4; ++i) {
        int b = XTextDocument_tableCellBlockIndex(doc, 0, i / 2, i % 2);
        snprintf(text, sizeof(text), "c%d", i);
        XQ_REQUIRE(b >= 0);
        XQ_REQUIRE(XTextDocument_addFragment(doc, b, text, NULL) >= 0);
    }
    bi00 = XTextDocument_tableCellBlockIndex(doc, 0, 0, 0);
    bi11 = XTextDocument_tableCellBlockIndex(doc, 0, 1, 1);

    /* 插 1 行于 pos=1：旧第 1 行后移到第 2 行，新行在第 1 行。 */
    XQ_CHECK(XTextDocument_insertTableRows(doc, 0, 1, 1));
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 3);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    got = XTextDocument_tableCellText(doc, 0, 2, 0);
    XQ_CHECK(got && XStrcmp(got, "c2") == 0); /* 旧 r1c0 现 r2c0 */
    if (got) XFree_System(got);
    got = XTextDocument_tableCellText(doc, 0, 2, 1);
    XQ_CHECK(got && XStrcmp(got, "c3") == 0);
    if (got) XFree_System(got);
    got = XTextDocument_tableCellText(doc, 0, 1, 0);
    XQ_CHECK(got && got[0] == '\0'); /* 新行空 */
    if (got) XFree_System(got);

    /* 删刚插的行（pos=1）⇒ 回到 2 行，原格内容复原。 */
    XQ_CHECK(XTextDocument_removeTableRows(doc, 0, 1, 1));
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    got = XTextDocument_tableCellText(doc, 0, 1, 1);
    XQ_CHECK(got && XStrcmp(got, "c3") == 0);
    if (got) XFree_System(got);
    XQ_EQ_I64(XTextDocument_tableCellBlockIndex(doc, 0, 0, 0), bi00);
    XQ_EQ_I64(XTextDocument_tableCellBlockIndex(doc, 0, 1, 1), bi11);

    /* 插 1 列于 pos=1：旧第 1 列后移到第 2 列。 */
    XQ_CHECK(XTextDocument_insertTableColumns(doc, 0, 1, 1));
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 3);
    got = XTextDocument_tableCellText(doc, 0, 0, 2);
    XQ_CHECK(got && XStrcmp(got, "c1") == 0); /* 旧 r0c1 现 r0c2 */
    if (got) XFree_System(got);
    got = XTextDocument_tableCellText(doc, 0, 0, 1);
    XQ_CHECK(got && got[0] == '\0'); /* 新列空 */
    if (got) XFree_System(got);

    /* resize 先列后行：把 2×3 缩到 1×2 —— 先 removeColumns(2→1?)，
     * 实为 3→2 列、2→1 行；只断言终态行列与残格文本（Qt 顺序：先列后行）。 */
    XQ_CHECK(XTextDocument_resizeTable(doc, 0, 1, 2));
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 1);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    got = XTextDocument_tableCellText(doc, 0, 0, 0);
    XQ_CHECK(got && XStrcmp(got, "c0") == 0); /* 左上角保留 */
    if (got) XFree_System(got);

    /* resize 一步撤销：恢复 2×3。 */
    XTextDocument_undo(doc);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 3);
    XClassDelete((XClass*)doc);
}

/**
 * [SP-04 2026-12-05] HTML 表格基础属性（矩阵 L4311 XTextDocument_setHtml
 * 解析面；显式属性此前被静默丢弃）。
 *
 * Qt 依据：qtexthtmlparser.cpp:1789-1834（td/th bgcolor/rowspan/colspan、
 * tr bgcolor、table border/cellspacing/cellpadding）；表格式与合并落点
 * qtextdocumentfragment.cpp:990-1002（QTextTableFormat）/:1030（表背景）
 * /:1044-1048（mergeCells）。期望值由本机 Qt 6.8.0 offscreen 探针
 * （/tmp/qt68_html_probe，本批实测）逐项确定：
 *   - 无属性 `<table>` ⇒ border=0、cellSpacing=2、cellPadding=0、align=0
 *     （≠ API insertTable 缺省 1/0/4 —— HTML 导入口与 API 口径不同）；
 *   - border=2/cellspacing=3/cellpadding=5/align=center ⇒ 2/3/5/4；
 *   - td bgcolor ⇒ cell.format().background()；tr bgcolor 被子格继承、
 *     td 自身 bgcolor 覆盖行色；
 *   - colspan=2 rowspan=2 ⇒ 3×3 网格，主格 (0,0) rs=2/cs=2，
 *     (0,1)/(1,0)/(1,1) 为 continued，其余格文本原位。
 * 子集边界（登记，不伪记一致）：width/height/bordercolor/背景图/
 * `<table bgcolor>`/valign 在 XTDTable/XTDTableCell 无对应槽位。
 */
XQ_TEST(XTextDocumentApi, htmlTableBasicAttributes)
{
    XTextDocument* doc = XTextDocument_create();
    XTDTableFormat tf;
    XTDCharFormat cf;
    char* txt;

    XQ_REQUIRE(doc != NULL);

    /* ① 无属性：Qt 6.8 HTML 导入缺省（探针 plain 段）。 */
    XTextDocument_setHtml(doc,
                          "<table><tr><td>A</td><td>B</td></tr></table>");
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 1);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.border, 0);
    XQ_EQ_I64(tf.cellSpacing, 2);
    XQ_EQ_I64(tf.cellPadding, 0);
    XQ_EQ_I64(tf.alignment, 0);
    /* HTML 导入 borderCollapse：Qt 探针 collapse=0（node 缺省 false，
     * qtextdocumentfragment.cpp:1002 无条件落）——缺省 true 会吞掉
     * cellSpacing，故必须锁 false。 */
    XQ_CHECK(!XTextDocument_tableBorderCollapse(doc, 0));

    /* ② 表级属性 + td bgcolor（探针 attrs 段：2/3/5/4、#ff0000）。 */
    XTextDocument_setHtml(
        doc,
        "<table border=\"2\" cellspacing=\"3\" cellpadding=\"5\""
        " align=\"center\"><tr><td bgcolor=\"#ff0000\">A</td>"
        "<td>B</td></tr></table>");
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_CHECK(!XTextDocument_tableBorderCollapse(doc, 0));
    XQ_EQ_I64(tf.border, 2);
    XQ_EQ_I64(tf.cellSpacing, 3);
    XQ_EQ_I64(tf.cellPadding, 5);
    XQ_EQ_I64(tf.alignment, (int)XTDAlignment_HCenter);
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 0, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0xFFFF0000u);
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 1, &cf));
    XQ_EQ_I64((int)cf.bgColor, 0);

    /* ③ 行底色继承 + 格底色覆盖（探针 rowbg 段）。 */
    XTextDocument_setHtml(
        doc,
        "<table><tr bgcolor=\"#123456\"><td>A</td><td>B</td></tr>"
        "<tr><td bgcolor=\"#abcdef\">C</td><td>D</td></tr></table>");
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 0, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0xFF123456u);
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 1, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0xFF123456u);
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 1, 0, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0xFFABCDEFu);
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 1, 1, &cf));
    XQ_EQ_I64((int)cf.bgColor, 0);

    /* ④ colspan=2 rowspan=2：Qt 探针 span 段 3×3 网格与合并重定向。 */
    XTextDocument_setHtml(
        doc,
        "<table><tr><td colspan=\"2\" rowspan=\"2\">A</td><td>C</td></tr>"
        "<tr><td>D</td></tr>"
        "<tr><td>E</td><td>F</td><td>G</td></tr></table>");
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 3);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 3);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 2);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 0, 1));
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 1, 0));
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 1, 1));
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 2, 2));
    txt = XTextDocument_tableCellText(doc, 0, 0, 0);
    XQ_CHECK(txt && XStrcmp(txt, "A") == 0);
    if (txt) XFree_System(txt);
    txt = XTextDocument_tableCellText(doc, 0, 0, 2);
    XQ_CHECK(txt && XStrcmp(txt, "C") == 0);
    if (txt) XFree_System(txt);
    txt = XTextDocument_tableCellText(doc, 0, 1, 2);
    XQ_CHECK(txt && XStrcmp(txt, "D") == 0);
    if (txt) XFree_System(txt);
    txt = XTextDocument_tableCellText(doc, 0, 2, 0);
    XQ_CHECK(txt && XStrcmp(txt, "E") == 0);
    if (txt) XFree_System(txt);
    txt = XTextDocument_tableCellText(doc, 0, 2, 2);
    XQ_CHECK(txt && XStrcmp(txt, "G") == 0);
    if (txt) XFree_System(txt);

    /* ⑤ rowspan 越界按实际 <tr> 行数收口（Qt 6.8.0 探针 probe5：
     *   rowspan=5 单行 ⇒ rows=1/rs=1；rowspan=3 实 2 行 ⇒ rows=2/rs=2
     *   且次行格被挤到 col=1；主格在第 2 行、实 3 行 ⇒ rows=3/rs=2）。
     *   锁 rows 不回涨、rs 钳到 remaining rows，防渲染多出空行。 */
    XTextDocument_setHtml(
        doc, "<table><tr><td rowspan=\"5\">A</td></tr></table>");
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 1);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 1);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 1);

    XTextDocument_setHtml(
        doc,
        "<table><tr><td rowspan=\"3\">A</td></tr>"
        "<tr><td>B</td></tr></table>");
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    txt = XTextDocument_tableCellText(doc, 0, 1, 1);
    XQ_CHECK(txt && XStrcmp(txt, "B") == 0);
    if (txt) XFree_System(txt);

    XTextDocument_setHtml(
        doc,
        "<table><tr><td>A</td></tr><tr><td rowspan=\"3\">B</td></tr>"
        "<tr><td>C</td></tr></table>");
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 3);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 1, 0), 2);
    txt = XTextDocument_tableCellText(doc, 0, 2, 1);
    XQ_CHECK(txt && XStrcmp(txt, "C") == 0);
    if (txt) XFree_System(txt);

    XClassDelete((XClass*)doc);
}

/**
 * [SP-04 leftover C 2026-12-05 / B4D 2026-12-07 收口] toHtml 表格属性导出
 * 与 setHtml 往返：序列化读容器真实字段（border/cellSpacing/cellPadding/
 * borderCollapse）与单元格底色（td bgcolor），setHtml->toHtml->setHtml 后
 * 属性保持。
 * [B4D 用户拍板「按容器真实值」] 缺省族（insertTable/Markdown 的
 * 1/0/4/collapse）**不再走硬编码精确串**：`cellspacing="0"` 也如实输出
 * ——省略 0 会让回读按本层导入缺省 2 把 0 洗成 2（往返丢值）。
 *
 * Qt 依据：QTextHtmlExporter::emitTable qtextdocument.cpp:3410-3431
 * （border -> emitFrameStyle 的 border-collapse :3649 -> emitAlignment
 * :3421 -> cellspacing :3424-3425 -> cellpadding :3426-3427；颜色值
 * #rrggbb :3397）、单元格背景 :3477-3478；
 * 导入侧 border-collapse qtexthtmlparser.cpp:1246-1248
 * （qcssparser.cpp:1850-1856 只认单值 "collapse"）。
 */
XQ_TEST(XTextDocumentApi, htmlTableAttributesExportRoundTrip)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocument* back = XTextDocument_create();
    XTDTableFormat tf;
    XTDCharFormat cf;
    char* html;
    char* html2;

    XQ_REQUIRE(doc != NULL && back != NULL);

    /* ① 显式表属性 + 单元格底色：逐属性真实值导出（Qt 属性顺序），
     *    回读后 border/cellspacing/cellpadding/colspan/bgcolor 保持。 */
    XTextDocument_setHtml(
        doc,
        "<table border=\"2\" cellspacing=\"3\" cellpadding=\"5\">"
        "<tr><td bgcolor=\"#00ff00\">A</td><td>B</td></tr>"
        "<tr><td colspan=\"2\">C</td></tr></table>");
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "<table border=\"2\" cellspacing=\"3\""
                             " cellpadding=\"5\">") != NULL,
                 "显式表属性应逐项导出（border/cellspacing/cellpadding）：%s",
                 html);
    XQ_CHECK_MSG(strstr(html, "border-collapse") == NULL,
                 "collapse=false 不得写 border-collapse：%s", html);
    XQ_CHECK_MSG(strstr(html, "bgcolor=\"#00ff00\"") != NULL,
                 "单元格底色应导出 bgcolor：%s", html);
    XQ_CHECK_MSG(strstr(html, "colspan=\"2\"") != NULL,
                 "单元格跨度应保留：%s", html);

    XTextDocument_setHtml(back, html);
    XQ_CHECK(XTextDocument_tableFormat(back, 0, &tf));
    XQ_EQ_I64(tf.border, 2);
    XQ_EQ_I64(tf.cellSpacing, 3);
    XQ_EQ_I64(tf.cellPadding, 5);
    XQ_CHECK(!tf.borderCollapse);
    XQ_CHECK(XTextDocument_tableCellFormat(back, 0, 0, 0, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0xFF00FF00u);
    XQ_CHECK(XTextDocument_tableCellFormat(back, 0, 0, 1, &cf));
    XQ_EQ_I64((int)cf.bgColor, 0);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(back, 0, 1, 0), 2);
    /* 值已稳定 ⇒ 再导出一次应与首轮字节一致（幂等）。 */
    html2 = XTextDocument_toHtml(back);
    XQ_REQUIRE(html2 != NULL);
    XQ_CHECK_MSG(XStrcmp(html, html2) == 0,
                 "往返后 toHtml 应幂等：首轮=[%s] 次轮=[%s]", html, html2);
    /* [B4D] 加强往返锁：第二轮导出仍含三属性真实值（2/3/5 全保持）。 */
    XQ_CHECK_MSG(strstr(html2, "<table border=\"2\" cellspacing=\"3\""
                              " cellpadding=\"5\">") != NULL,
                 "往返后三属性应保持（2/3/5）：%s", html2);
    XFree_System(html2);
    XFree_System(html);

    /* ② borderCollapse 往返（true 方向）：缺省表 collapse=true
     *    （Qt 6.8 QTextTableFormat 缺省）按容器真实值导出（含
     *    `style=" border-collapse:collapse;"` 与 `cellspacing="0"`），
     *    回读仍 true/[1/0/4]。 */
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 1, 1) == 0);
    XQ_CHECK(XTextDocument_tableBorderCollapse(doc, 0));
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "<table border=\"1\""
                             " style=\" border-collapse:collapse;\""
                             " cellspacing=\"0\" cellpadding=\"4\">") != NULL,
                 "缺省表应按容器真实值导出（含 cellspacing=0）：%s", html);
    XTextDocument_setHtml(back, html);
    XQ_CHECK(XTextDocument_tableBorderCollapse(back, 0));
    XQ_CHECK(XTextDocument_tableFormat(back, 0, &tf));
    XQ_EQ_I64(tf.border, 1);
    XQ_EQ_I64(tf.cellSpacing, 0);
    XQ_EQ_I64(tf.cellPadding, 4);
    XFree_System(html);

    /* ③ borderCollapse 往返（false 方向）：无属性 HTML `<table>` 导入
     *    collapse=false（Qt node 缺省）⇒ 按容器真实值导出
     *    （border=0/cellspacing=2/cellpadding=0，Qt emitTable 同形）且不带
     *    border-collapse ⇒ 回读仍 false（不把 false 洗成 true）。 */
    XTextDocument_setHtml(doc, "<table><tr><td>z</td></tr></table>");
    XQ_CHECK(!XTextDocument_tableBorderCollapse(doc, 0));
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "<table border=\"0\" cellspacing=\"2\""
                             " cellpadding=\"0\">") != NULL,
                 "无属性表应按容器真实值导出：%s", html);
    XQ_CHECK_MSG(strstr(html, "border-collapse") == NULL,
                 "collapse=false 的表不得写 border-collapse：%s", html);
    XTextDocument_setHtml(back, html);
    XQ_CHECK(!XTextDocument_tableBorderCollapse(back, 0));
    XQ_CHECK(XTextDocument_tableFormat(back, 0, &tf));
    XQ_EQ_I64(tf.border, 0);
    XQ_EQ_I64(tf.cellSpacing, 2);
    XQ_EQ_I64(tf.cellPadding, 0);
    XFree_System(html);

    /* ④ collapse 显式 true 经 HTML 导入（style border-collapse:collapse）
     *    ⇒ 导出含 style ⇒ 回读仍 true（Qt QCss 口径）。 */
    XTextDocument_setHtml(
        doc,
        "<table style=\"border-collapse:collapse\"><tr><td>q</td></tr>"
        "</table>");
    XQ_CHECK(XTextDocument_tableBorderCollapse(doc, 0));
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "style=\" border-collapse:collapse;\"") != NULL,
                 "collapse=true 应导出 border-collapse：%s", html);
    XTextDocument_setHtml(back, html);
    XQ_CHECK(XTextDocument_tableBorderCollapse(back, 0));
    XFree_System(html);

    XClassDelete((XClass*)back);
    XClassDelete((XClass*)doc);
}

/**
 * [B4D 2026-12-07 用户拍板「按容器真实值」] 表格三属性**往返锁**：
 * ① setHtml(border=2 cellspacing=3 cellpadding=5) -> toHtml -> setHtml
 *    后三属性逐一保持（值 2/3/5，不回落到任何硬编码缺省）；
 * ② 无属性 `<table>`（HTML 导入缺省 border=0/cellSpacing=2/
 *    cellPadding=0，qtexthtmlparser.cpp:458）→ toHtml → setHtml 后
 *    仍是 0/2/0 元组——`cellspacing="0"` 必须显式写出，否则本层导入
 *    缺省 2 会把 0 洗成 2（此前缺省族分流只写 cellpadding，正是这个漏洞）。
 *
 * Qt 依据：QTextHtmlExporter::emitTable qtextdocument.cpp:3416-3427
 * （FrameBorder 有值即写 border；TableCellSpacing/CellPadding 有值即写；
 * 文本值用 QString::number 无小数位）；HTML 节点缺省
 * qtexthtmlparser.cpp:457-458（tableBorder=0、tableCellSpacing=2、
 * tableCellPadding=0）。
 */
XQ_TEST(XTextDocumentApi, htmlTableThreeAttributesRoundTripLock)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocument* back = XTextDocument_create();
    XTextDocument* third = XTextDocument_create();
    XTDTableFormat tf;
    char* html;
    char* html2;

    XQ_REQUIRE(doc != NULL && back != NULL && third != NULL);

    /* ① 显式 2/3/5：toHtml -> setHtml -> toHtml -> setHtml 三跳保持。 */
    XTextDocument_setHtml(
        doc,
        "<table border=\"2\" cellspacing=\"3\" cellpadding=\"5\">"
        "<tr><td>A</td></tr></table>");
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "<table border=\"2\" cellspacing=\"3\""
                             " cellpadding=\"5\">") != NULL,
                 "① 首轮导出应含 2/3/5 真值：%s", html);
    XTextDocument_setHtml(back, html);
    XQ_CHECK(XTextDocument_tableFormat(back, 0, &tf));
    XQ_CHECK_MSG(tf.border == 2 && tf.cellSpacing == 3 &&
                     tf.cellPadding == 5,
                 "① 第一跳回读三属性应为 2/3/5（实得 %d/%d/%d）", tf.border,
                 tf.cellSpacing, tf.cellPadding);
    html2 = XTextDocument_toHtml(back);
    XQ_REQUIRE(html2 != NULL);
    XQ_CHECK_MSG(strstr(html2, "<table border=\"2\" cellspacing=\"3\""
                              " cellpadding=\"5\">") != NULL,
                 "① 第二跳导出仍应含 2/3/5：%s", html2);
    XTextDocument_setHtml(third, html2);
    XQ_CHECK(XTextDocument_tableFormat(third, 0, &tf));
    XQ_CHECK_MSG(tf.border == 2 && tf.cellSpacing == 3 &&
                     tf.cellPadding == 5,
                 "① 第二跳回读三属性仍应为 2/3/5（实得 %d/%d/%d）", tf.border,
                 tf.cellSpacing, tf.cellPadding);
    XFree_System(html2);
    XFree_System(html);

    /* ② 无属性表：0/2/0 缺省元组往返（cellspacing="0" 显式写出）。 */
    XTextDocument_setHtml(doc, "<table><tr><td>z</td></tr></table>");
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "<table border=\"0\" cellspacing=\"2\""
                             " cellpadding=\"0\">") != NULL,
                 "② 无属性表应导出 0/2/0 元组：%s", html);
    XTextDocument_setHtml(back, html);
    XQ_CHECK(XTextDocument_tableFormat(back, 0, &tf));
    XQ_CHECK_MSG(tf.border == 0 && tf.cellSpacing == 2 &&
                     tf.cellPadding == 0,
                 "② 无属性表回读应为 0/2/0（实得 %d/%d/%d）", tf.border,
                 tf.cellSpacing, tf.cellPadding);
    XFree_System(html);

    /* ③ API 缺省族（insertTable：1/0/4/collapse）：0 元组不落成 2 ——
     *    若 toHtml 省略 cellspacing，回读会按导入缺省洗成 2。 */
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 1, 1) == 0);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "cellspacing=\"0\"") != NULL,
                 "③ API 缺省表必须写出 cellspacing=\"0\"：%s", html);
    XTextDocument_setHtml(back, html);
    XQ_CHECK(XTextDocument_tableFormat(back, 0, &tf));
    XQ_CHECK_MSG(tf.border == 1 && tf.cellSpacing == 0 &&
                     tf.cellPadding == 4,
                 "③ API 缺省表回读应为 1/0/4（实得 %d/%d/%d，cellSpacing "
                 "被洗成 2 即省略了 cellspacing=0）", tf.border,
                 tf.cellSpacing, tf.cellPadding);
    XFree_System(html);

    XClassDelete((XClass*)third);
    XClassDelete((XClass*)back);
    XClassDelete((XClass*)doc);
}

/**
 * [B4B 2026-12-07] 表格对齐导出往返：toHtml 的 `<table>` 开标签此前不写
 * align（容器 XTDTableFormat.alignment 有值但导出丢失）⇒ setHtml 读入的
 * align="center" 经 toHtml 再 setHtml 被洗掉。Qt 在 emitTable 里调
 * emitAlignment（qtextdocument.cpp:3421；实现 :2830-2840：AlignLeft /
 * 未设直接 return，Right/HCenter/Justify 写 align），位置在
 * border/style 之后、width/cellspacing 之前。
 * ① align=center：导出 `align="center"` 且 setHtml->toHtml->setHtml 后
 *    容器对齐保持（往返幂等）；
 * ② 未设 align（含 insertTable 的缺省 Left）：不写 align 属性，表属性
 *    按容器真实值导出（B4D：`<table border="1" style=
 *    " border-collapse:collapse;" cellspacing="0" cellpadding="4">`）。
 */
XQ_TEST(XTextDocumentApi, htmlTableAlignmentExportRoundTrip)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocument* back = XTextDocument_create();
    XTDTableFormat tf;
    char* html;
    char* html2;

    XQ_REQUIRE(doc != NULL && back != NULL);

    /* ① align=center 往返保持（导入侧已有 htmlTableAlign ->
     *    xtd_htmlTableApplyFormat，缺的是导出侧）。 */
    XTextDocument_setHtml(
        doc,
        "<table align=\"center\"><tr><td>A</td><td>B</td></tr></table>");
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.alignment, (int)XTDAlignment_HCenter);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "<table border=\"0\" align=\"center\""
                             " cellspacing=\"2\" cellpadding=\"0\">") != NULL,
                 "align=center 表应在 <table> 开标签导出 align：%s", html);
    XTextDocument_setHtml(back, html);
    XQ_CHECK(XTextDocument_tableFormat(back, 0, &tf));
    XQ_EQ_I64(tf.alignment, (int)XTDAlignment_HCenter);
    html2 = XTextDocument_toHtml(back);
    XQ_REQUIRE(html2 != NULL);
    XQ_CHECK_MSG(XStrcmp(html, html2) == 0,
                 "往返后 toHtml 应幂等：首轮=[%s] 次轮=[%s]", html, html2);
    XFree_System(html2);
    XFree_System(html);

    /* ② 未设 align：不写 align 属性，既有串逐字节保持。 */
    XTextDocument_setHtml(doc, "<table><tr><td>z</td></tr></table>");
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.alignment, 0);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "align=") == NULL,
                 "未设 align 的表不得写 align 属性：%s", html);
    XQ_CHECK_MSG(strstr(html, "<table border=\"0\" cellspacing=\"2\""
                             " cellpadding=\"0\">") != NULL,
                 "未设 align 的既有精确串应保持：%s", html);
    XTextDocument_setHtml(back, html);
    XQ_CHECK(XTextDocument_tableFormat(back, 0, &tf));
    XQ_EQ_I64(tf.alignment, 0);
    XFree_System(html);

    /* ③ insertTable 缺省（Qt QTextTableFormat 缺省 AlignLeft）按容器真实
     *    值导出（B4D：含 cellspacing="0"）、不带 align（防把缺省 Left 当
     *    显式值写出去）。 */
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 1, 1) == 0);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "<table border=\"1\""
                             " style=\" border-collapse:collapse;\""
                             " cellspacing=\"0\" cellpadding=\"4\">") != NULL,
                 "insertTable 缺省表应按容器真实值导出：%s", html);
    XQ_CHECK_MSG(strstr(html, "align=") == NULL,
                 "缺省 Left 不得写 align：%s", html);
    XFree_System(html);

    XClassDelete((XClass*)back);
    XClassDelete((XClass*)doc);
}

/** @brief 浮点近等（字距/词距值断言用；容差 1e-4）。 */
static bool xtda_near(double a, double b)
{
    double d = a - b;
    return d < 1e-4 && d > -1e-4;
}

/**
 * [B4C 2026-12-07] 字距/词距导出往返：toHtml 的片段序列化此前只写
 * bg/overline/caps/粗斜线等，容器里已解析的 letterSpacingSet/
 * wordSpacingSet 只进不出 ⇒ setHtml→toHtml→setHtml 后字距/词距丢失。
 * 解析侧 :2229-2231（letter-spacing/word-spacing -> XTDCharFormat，
 * px 绝对档 / em 百分比档 (v+1)*100）已就绪；导出按逆映射补上：
 * - 绝对档 `letter-spacing:<v>px;`、百分比档 `(v/100-1)em;`
 *   （Qt qtextdocument.cpp:2456-2465 的 value 映射）；
 * - `word-spacing:<v>px;`（Qt emitCharFormatStyle，:2747-2752）。
 * 仅「显式设置过」（*Set 位）的片段输出，未设不输出（Qt 属性面
 * hasProperty 语义；既有精确串不变）。
 * ① 字距往返（px + em 两档）；② 词距往返；③ 只设字距时词距不输出、
 *    只设词距时字距不输出、纯文本两者都不输出。
 */
XQ_TEST(XTextDocumentApi, htmlLetterAndWordSpacingExportRoundTrip)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocument* back = XTextDocument_create();
    const XTDFragment* f;
    char* html;
    char* html2;

    XQ_REQUIRE(doc != NULL && back != NULL);

    /* ① letter-spacing 往返：绝对 px 档 + 百分比 em 档。 */
    XTextDocument_setHtml(
        doc,
        "<p><span style=\"letter-spacing:2px\">a</span>"
        "<span style=\"letter-spacing:0.5em\">b</span></p>");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_EQ_I64(XTextDocument_fragmentCount(doc, 0), 2);
    f = XTextDocument_fragment(doc, 0, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.letterSpacingSet && f->fmt.letterSpacingAbsolute,
                 "letter-spacing:2px 应为绝对档（set=%d abs=%d）",
                 (int)f->fmt.letterSpacingSet,
                 (int)f->fmt.letterSpacingAbsolute);
    XQ_CHECK_MSG(xtda_near((double)f->fmt.letterSpacingValue, 2.0),
                 "absolute 字距应=2（实得 %f）",
                 (double)f->fmt.letterSpacingValue);
    f = XTextDocument_fragment(doc, 0, 1);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.letterSpacingSet && !f->fmt.letterSpacingAbsolute,
                 "letter-spacing:0.5em 应为百分比档（set=%d abs=%d）",
                 (int)f->fmt.letterSpacingSet,
                 (int)f->fmt.letterSpacingAbsolute);
    XQ_CHECK_MSG(xtda_near((double)f->fmt.letterSpacingValue, 150.0),
                 "0.5em 应折 150%%（实得 %f）",
                 (double)f->fmt.letterSpacingValue);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "letter-spacing:2px;") != NULL,
                 "绝对档字距应导出 letter-spacing:<v>px：%s", html);
    XQ_CHECK_MSG(strstr(html, "letter-spacing:0.5em;") != NULL,
                 "百分比档字距应导出 (v/100-1)em：%s", html);
    XQ_CHECK_MSG(strstr(html, "word-spacing") == NULL,
                 "未设词距的片段不得导出 word-spacing：%s", html);
    XTextDocument_setHtml(back, html);
    XQ_EQ_I64(XTextDocument_fragmentCount(back, 0), 2);
    /* 失败态不早退：保持用例自身零泄漏（html 尚待释放）。 */
    f = XTextDocument_fragment(back, 0, 0);
    XQ_CHECK(f != NULL);
    if (f)
        XQ_CHECK_MSG(f->fmt.letterSpacingSet && f->fmt.letterSpacingAbsolute &&
                         xtda_near((double)f->fmt.letterSpacingValue, 2.0),
                     "往返后绝对档字距应保持 2px（set=%d abs=%d v=%f）",
                     (int)f->fmt.letterSpacingSet,
                     (int)f->fmt.letterSpacingAbsolute,
                     (double)f->fmt.letterSpacingValue);
    f = XTextDocument_fragment(back, 0, 1);
    XQ_CHECK(f != NULL);
    if (f)
        XQ_CHECK_MSG(f->fmt.letterSpacingSet && !f->fmt.letterSpacingAbsolute &&
                         xtda_near((double)f->fmt.letterSpacingValue, 150.0),
                     "往返后百分比档字距应保持 150%%（set=%d abs=%d v=%f）",
                     (int)f->fmt.letterSpacingSet,
                     (int)f->fmt.letterSpacingAbsolute,
                     (double)f->fmt.letterSpacingValue);
    html2 = XTextDocument_toHtml(back);
    XQ_REQUIRE(html2 != NULL);
    XQ_CHECK_MSG(XStrcmp(html, html2) == 0,
                 "往返后 toHtml 应幂等：首轮=[%s] 次轮=[%s]", html, html2);
    XFree_System(html2);
    XFree_System(html);

    /* ② word-spacing 往返（Qt 只认 px）。 */
    XTextDocument_setHtml(
        doc, "<p><span style=\"word-spacing:3px\">a b</span></p>");
    XQ_EQ_I64(XTextDocument_fragmentCount(doc, 0), 1);
    f = XTextDocument_fragment(doc, 0, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.wordSpacingSet &&
                     xtda_near((double)f->fmt.wordSpacingValue, 3.0),
                 "word-spacing:3px 应落 set+值 3（set=%d v=%f）",
                 (int)f->fmt.wordSpacingSet,
                 (double)f->fmt.wordSpacingValue);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "word-spacing:3px;") != NULL,
                 "词距应导出 word-spacing:<v>px：%s", html);
    XQ_CHECK_MSG(strstr(html, "letter-spacing") == NULL,
                 "未设字距的片段不得导出 letter-spacing：%s", html);
    XTextDocument_setHtml(back, html);
    f = XTextDocument_fragment(back, 0, 0);
    XQ_CHECK(f != NULL);
    if (f)
        XQ_CHECK_MSG(f->fmt.wordSpacingSet &&
                         xtda_near((double)f->fmt.wordSpacingValue, 3.0),
                     "往返后词距应保持 3px（set=%d v=%f）",
                     (int)f->fmt.wordSpacingSet,
                     (double)f->fmt.wordSpacingValue);
    XFree_System(html);

    /* ③ 未设不输出：纯文本片段两个属性都不写（既有串不变）。 */
    XTextDocument_setPlainText(doc, "plain");
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "letter-spacing") == NULL,
                 "未设字距不得导出 letter-spacing：%s", html);
    XQ_CHECK_MSG(strstr(html, "word-spacing") == NULL,
                 "未设词距不得导出 word-spacing：%s", html);
    XFree_System(html);

    XClassDelete((XClass*)back);
    XClassDelete((XClass*)doc);
}

/**
 * [B4A 2026-12-07] 单元格底色 alpha 往返 + 不透明色导出格式锁：
 * ① alpha≠0xFF 的底色导出 `bgcolor="rgba(r,g,b,a)"`（Qt
 *    QTextHtmlExporter::colorValue，qtextdocument.cpp:2367-2390：alpha≠255
 *    写 rgba(...)、a 为 0..1 小数最多 6 位去尾零），setHtml→toHtml→setHtml
 *    后单元格底色**逐位保持**（修复前一律 `%06x` 丢 alpha ⇒ 回读 alpha=255
 *    或底色丢失）；
 * ② 不透明色仍输出 `#rrggbb`（防回退成一律 rgba 而破坏既有精确串断言，
 *    如本文件 htmlTableAttributesExportRoundTrip 的 `bgcolor="#00ff00"`）；
 * ③ rgba 的两种 alpha 写法（0..255 整数 / 0.0..1.0 小数）都能解析
 *    （Qt QCssParser::parseColorValue qcssparser.cpp:784-794 判据：
 *    值 ≤1 视为分数 ⇒ ×255）。
 * 期望 alpha 取值 128 -> 0.501961（本机 Qt 6.8.0 offscreen 探针实测：
 * 临时探针工程 /tmp/qtalpha_probe，实测后已清理；QColor(255,0,0,128)
 * 的 toHtml 写 `rgba(255,0,0,0.501961)`）。
 * 注：Qt 自己的 HTML **导入**面（td bgcolor 走 QColor::fromString，
 * qtexthtmlparser.cpp:1793）不认 rgba（fromString 只认 #hex 与具名色，
 * qcolor.cpp:978-992；探针回读 alpha=255 并告警 Unknown color name）；
 * 往返闭合由本层 xtd_parseRgba 提供，这也是本用例能锁住「逐位保持」
 * 的前提。
 */
XQ_TEST(XTextDocumentApi, htmlTableCellBackgroundAlphaRoundTrip)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocument* back = XTextDocument_create();
    XTDCharFormat cf;
    char* html;
    char* html2;

    XQ_REQUIRE(doc != NULL && back != NULL);

    /* ① alpha=0x80 的底色：导出 rgba、往返后底色逐位保持。 */
    XTextDocument_setHtml(
        doc,
        "<table><tr><td bgcolor=\"rgba(255,0,0,0.501961)\">A</td>"
        "<td>B</td></tr></table>");
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 0, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0x80FF0000u);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "bgcolor=\"rgba(255,0,0,0.501961)\"") != NULL,
                 "alpha≠0xFF 的底色应导出 rgba 形式：%s", html);
    XTextDocument_setHtml(back, html);
    XQ_CHECK(XTextDocument_tableCellFormat(back, 0, 0, 0, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0x80FF0000u);
    /* 幂等：回读后再导出字节一致。 */
    html2 = XTextDocument_toHtml(back);
    XQ_REQUIRE(html2 != NULL);
    XQ_CHECK_MSG(XStrcmp(html, html2) == 0,
                 "带 alpha 底色往返后 toHtml 应幂等：首轮=[%s] 次轮=[%s]",
                 html, html2);
    XFree_System(html2);
    XFree_System(html);

    /* ② 不透明色仍 `#rrggbb`（不得回退成 rgba(...)）：注意 bgcolor 字符串
     *    里不能含 "rgba(" 前缀，且必须逐字等于既有格式。 */
    XTextDocument_setHtml(
        doc, "<table><tr><td bgcolor=\"#00ff00\">C</td></tr></table>");
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 0, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0xFF00FF00u);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "bgcolor=\"#00ff00\"") != NULL,
                 "不透明底色应保持 #rrggbb：%s", html);
    XQ_CHECK_MSG(strstr(html, "bgcolor=\"rgba(") == NULL,
                 "不透明底色不得写成 rgba(...)：%s", html);
    XTextDocument_setHtml(back, html);
    XQ_CHECK(XTextDocument_tableCellFormat(back, 0, 0, 0, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0xFF00FF00u);
    XFree_System(html);

    /* ③ rgba 的两种 alpha 写法：整数 0..255 与小数 0.0..1.0 同口径
     *    （128/255 与 128 字节等价；0.5 与 0x7F/0x80 就近）。 */
    XTextDocument_setHtml(
        doc,
        "<table><tr><td bgcolor=\"rgba(1,2,3,128)\">D</td>"
        "<td bgcolor=\"rgba(4,5,6,0.5)\">E</td>"
        "<td bgcolor=\"rgba(7,8,9,1)\">F</td>"
        "<td bgcolor=\"rgba(10,11,12,0)\">G</td></tr></table>");
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 0, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0x80010203u);
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 1, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0x80040506u);
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 2, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0xFF070809u);
    /* rgba(...,0)：alpha=0、RGB 非零 ⇒ ARGB 保留 RGB（导出回
     * rgba(10,11,12,0) 可继续往返）；只有全 0 才与「0=无背景」重合。 */
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 3, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0x000A0B0Cu);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "bgcolor=\"rgba(10,11,12,0)\"") != NULL,
                 "alpha=0 的底色应导出 rgba(...,0)：%s", html);
    XTextDocument_setHtml(back, html);
    XQ_CHECK(XTextDocument_tableCellFormat(back, 0, 0, 3, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0x000A0B0Cu);
    XFree_System(html);

    /* ④ alpha 恰为有限位小数（51/255 = 0.2、102/255 = 0.4）：
     *    导出端不得把 0.2 写成整数 `rgba(...,200000)`（越界整数；
     *    解析侧只认 0..255 整数或 0.0..1.0 小数）⇒ 必须写
     *    `rgba(...,0.2)` 并往返回 51/102。 */
    XTextDocument_setHtml(
        doc,
        "<table><tr><td bgcolor=\"rgba(0,0,0,0.2)\">H</td>"
        "<td bgcolor=\"rgba(0,0,0,0.4)\">I</td></tr></table>");
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 0, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0x33000000u);
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 1, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0x66000000u);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "bgcolor=\"rgba(0,0,0,0.2)\"") != NULL,
                 "alpha=51 应导出 0.2 小数形式：%s", html);
    XQ_CHECK_MSG(strstr(html, "bgcolor=\"rgba(0,0,0,0.4)\"") != NULL,
                 "alpha=102 应导出 0.4 小数形式：%s", html);
    XQ_CHECK_MSG(strstr(html, "rgba(0,0,0,200000)") == NULL &&
                 strstr(html, "rgba(0,0,0,400000)") == NULL,
                 "alpha 小数不得被写成越界整数：%s", html);
    XTextDocument_setHtml(back, html);
    XQ_CHECK(XTextDocument_tableCellFormat(back, 0, 0, 0, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0x33000000u);
    XQ_CHECK(XTextDocument_tableCellFormat(back, 0, 0, 1, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0x66000000u);
    XFree_System(html);

    XClassDelete((XClass*)back);
    XClassDelete((XClass*)doc);
}

/**
 * [SP-04 leftover C 2026-12-05 复核] 单元格内**块级标签**不得另起非格块：
 * 一格一块模型下并入当前格块（<br>/<h1-6>/<pre>/<hr>/<li>/<p> 同族）。
 * 修复前 `<td>a<br>b</td>` 会把整表拆成每格一张表（tableCount=2）、
 * cell(0,0)="a"、父表 2/3/5 属性只留在第一张、toHtml 输出
 * `</table><p>b</p><table border="1" ...>`；标题/列表项同病（文本被移出格）。
 * Qt 依据：td 内块建在 cell 里（qtextdocumentfragment.cpp:1057 起）、
 * QTextHtmlImporter 对 Html_br 追加 LineSeparator（同段软换行）。
 */
XQ_TEST(XTextDocumentApi, htmlTableCellBlockLevelTagsKeepTable)
{
    static const char* const kHead =
        "<table border=\"2\" cellspacing=\"3\" cellpadding=\"5\">";
    XTextDocument* doc = XTextDocument_create();
    XTDTableFormat tf;
    char* html;
    char* txt;
    int tables;

    XQ_REQUIRE(doc != NULL);

    /* ① <br>：两格相邻、父表属性保持、a/b 都留在格 0，toHtml 只有 1 张表。 */
    XTextDocument_setHtml(
        doc, "<table border=\"2\" cellspacing=\"3\" cellpadding=\"5\">"
             "<tr><td>a<br>b</td><td>c</td></tr></table>");
    XQ_CHECK_MSG(XTextDocument_tableCount(doc) == 1,
                 "格内 <br>：表不得拆散（tableCount=%d）",
                 XTextDocument_tableCount(doc));
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_CHECK_MSG(tf.border == 2 && tf.cellSpacing == 3 && tf.cellPadding == 5,
                 "格内 <br>：父表属性应保持（%d/%d/%d）", tf.border,
                 tf.cellSpacing, tf.cellPadding);
    txt = XTextDocument_tableCellText(doc, 0, 0, 0);
    XQ_CHECK_MSG(txt && strstr(txt, "a") != NULL && strstr(txt, "b") != NULL,
                 "格内 <br>：a/b 都应留在格 0（实得 %s）", txt ? txt : "(null)");
    if (txt) XFree_System(txt);
    txt = XTextDocument_tableCellText(doc, 0, 0, 1);
    XQ_CHECK_MSG(txt && XStrcmp(txt, "c") == 0,
                 "格内 <br>：第二格应为 c（实得 %s）", txt ? txt : "(null)");
    if (txt) XFree_System(txt);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    tables = 0;
    {
        char* q = html;
        while ((q = strstr(q, "<table")) != NULL) { tables++; q += 6; }
    }
    XQ_CHECK_MSG(tables == 1, "格内 <br>：toHtml 应只有 1 张表（实得 %d）：%s",
                 tables, html);
    XQ_CHECK_MSG(strstr(html, "<table border=\"2\" cellspacing=\"3\""
                             " cellpadding=\"5\">") != NULL,
                 "格内 <br>：toHtml 应保留父表属性：%s", html);
    XFree_System(html);

    /* ② <h1>/<pre>/<hr>/<li>/<p>：同族块级标签全部并入格 0、表不拆散。 */
    {
        struct
        {
            const char* frag;
            const char* a;
            const char* b;
            const char* label;
        } cases[] = {
            { "<tr><td><h1>ha</h1></td></tr>", "ha", NULL, "h1" },
            { "<tr><td><pre>pa pb</pre></td></tr>", "pa", "pb", "pre" },
            { "<tr><td>ra<hr>rb</td></tr>", "ra", "rb", "hr" },
            { "<tr><td><ul><li>la</li><li>lb</li></ul></td></tr>", "la", "lb",
              "li" },
            { "<tr><td><p>qa</p><p>qb</p></td></tr>", "qa", "qb", "p*2" },
        };
        int ci;
        for (ci = 0; ci < (int)(sizeof(cases) / sizeof(cases[0])); ++ci) {
            char buf[512];
            XSnprintf(buf, sizeof(buf), "%s%s</table>", kHead,
                      cases[ci].frag);
            XTextDocument_setHtml(doc, buf);
            XQ_CHECK_MSG(XTextDocument_tableCount(doc) == 1,
                         "格内 <%s>：表不得拆散（tableCount=%d）",
                         cases[ci].label, XTextDocument_tableCount(doc));
            XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
            XQ_CHECK_MSG(tf.border == 2 && tf.cellSpacing == 3 &&
                         tf.cellPadding == 5,
                         "格内 <%s>：父表属性应保持（%d/%d/%d）",
                         cases[ci].label, tf.border, tf.cellSpacing,
                         tf.cellPadding);
            txt = XTextDocument_tableCellText(doc, 0, 0, 0);
            XQ_CHECK_MSG(txt && strstr(txt, cases[ci].a) != NULL,
                         "格内 <%s>：格 0 应有 [%s]（实得 %s）",
                         cases[ci].label, cases[ci].a,
                         txt ? txt : "(null)");
            if (cases[ci].b)
                XQ_CHECK_MSG(txt && strstr(txt, cases[ci].b) != NULL,
                             "格内 <%s>：格 0 应有 [%s]（实得 %s）",
                             cases[ci].label, cases[ci].b,
                             txt ? txt : "(null)");
            if (txt) XFree_System(txt);
        }
    }

    XClassDelete((XClass*)doc);
}

/**
 * 验收⑧-b：headerRowCount / borderCollapse / cell 字符格式的往返与
 * 一步撤销复原（任务书验收①③）。Qt 取证：qtextformat.cpp:3273/3291、
 * qtexttable.cpp:87/106；Qt 6.8 borderCollapse 缺省 true（:3161）。
 */
XQ_TEST(XTextDocumentApi, tableB9FieldsRoundTripAndUndo)
{
    XTextDocument* doc = XTextDocument_create();
    XTDTableFormat fmt;
    XTDCharFormat cf;
    XTDCharFormat back;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 3, 2) == 0);

    /* 缺省：headerRowCount=0、borderCollapse=true（Qt 6.8）。 */
    XQ_EQ_I64(XTextDocument_tableHeaderRowCount(doc, 0), 0);
    XQ_CHECK(XTextDocument_tableBorderCollapse(doc, 0));
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &fmt));
    XQ_EQ_I64(fmt.headerRowCount, 0);
    XQ_CHECK(fmt.borderCollapse);

    /* setTableFormat 把两个新字段一起写入（走 tableFormat 往返口径）。 */
    fmt.headerRowCount = 2;
    fmt.borderCollapse = false;
    XQ_CHECK(XTextDocument_setTableFormat(doc, 0, &fmt));
    XQ_EQ_I64(XTextDocument_tableHeaderRowCount(doc, 0), 2);
    XQ_CHECK(!XTextDocument_tableBorderCollapse(doc, 0));
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &fmt));
    XQ_EQ_I64(fmt.headerRowCount, 2);
    XQ_CHECK(!fmt.borderCollapse);

    /* 独立 setter（同值早退 / 越界钳位）。 */
    XQ_CHECK(XTextDocument_setTableHeaderRowCount(doc, 0, 99));
    XQ_EQ_I64(XTextDocument_tableHeaderRowCount(doc, 0), 3); /* 钳到 rows */
    XQ_CHECK(XTextDocument_setTableHeaderRowCount(doc, 0, 1));
    XQ_EQ_I64(XTextDocument_tableHeaderRowCount(doc, 0), 1);
    XQ_CHECK(XTextDocument_setTableBorderCollapse(doc, 0, true));
    XQ_CHECK(XTextDocument_tableBorderCollapse(doc, 0));
    XQ_EQ_I64(XTextDocument_tableHeaderRowCount(doc, 9), 0); /* 越界 */

    /* 单元格字符格式往返（纯值字段：前景/背景/粗体/字号）。 */
    XMemset(&cf, 0, sizeof(cf));
    cf.fgColor = 0xFFE01020u;
    cf.bgColor = 0xFF203040u;
    cf.bold = 1u;
    cf.fontPointSize = 18;
    XQ_CHECK(XTextDocument_setTableCellFormat(doc, 0, 1, 1, &cf));
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 1, 1, &back));
    XQ_EQ_I64((int)back.fgColor, (int)0xFFE01020u);
    XQ_EQ_I64((int)back.bgColor, (int)0xFF203040u);
    XQ_EQ_I64(back.bold, 1);
    XQ_EQ_I64(back.fontPointSize, 18);
    /* 未设置的格保持缺省零值（不串位到邻格）。 */
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 0, &back));
    XQ_EQ_I64((int)back.fgColor, 0);
    XQ_EQ_I64(back.bold, 0);
    XQ_CHECK(!XTextDocument_tableCellFormat(doc, 0, 9, 9, &back));

    /* 最后一步是 setTableCellFormat(1,1)：撤销一步 ⇒ 该格格式复原，
     * 其余字段（表头行数/边框合并）保持。 */
    XTextDocument_undo(doc);
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 1, 1, &back));
    XQ_EQ_I64((int)back.fgColor, 0); /* 撤销回无格式 */
    XQ_EQ_I64(XTextDocument_tableHeaderRowCount(doc, 0), 1);
    XQ_CHECK(XTextDocument_tableBorderCollapse(doc, 0));

    /* 表级字段的撤销：连续撤销回到缺省（每步一格格式 + 两次表格式变更）。 */
    XTextDocument_undo(doc); /* 撤销 setTableBorderCollapse(true) ⇒ false */
    XQ_CHECK(!XTextDocument_tableBorderCollapse(doc, 0));
    XTextDocument_undo(doc); /* 撤销 setTableHeaderRowCount(1) ⇒ 3? 见下 */
    XQ_EQ_I64(XTextDocument_tableHeaderRowCount(doc, 0), 3);
    XClassDelete((XClass*)doc);
}

/**
 * 验收⑧-c：headerRowCount/borderCollapse/cell format **绘制可见**
 * （任务书验收②，像素断言）。表头行底边加重 ⇒ 墨迹增加；borderCollapse
 * 从 false→true ⇒ 共享边不双线 ⇒ 表格区墨迹减少；给格设背景色 ⇒
 * 该颜色像素出现。
 */
XQ_TEST(XTextDocumentApi, tableB9RenderingConsumesFields)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTDTableFormat fmt;
    XTDCharFormat cf;
    XImage* img;
    int inkSeparate;
    int inkCollapsed;
    int inkHeaderBefore;
    int inkHeaderAfter;
    int bgPixels;

    XQ_REQUIRE(te != NULL);
    {
        XFont f = XWidget_font((XWidget*)te);
        XFont_setPixelSize(&f, 20);
        XWidget_setFont((XWidget*)te, &f);
        XClassDeinit((XClass*)&f);
    }
    XWidget_resize((XWidget*)te, 900, 240);
    XTextEdit_setMarkdown(te, "| a | b |\n| --- | --- |\n| 1 | 2 |");
    XTextEdit_setRichPreview(te, true);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_REQUIRE(XTextDocument_tableCount(doc) >= 1);

    /* borderCollapse=false + cellSpacing=6 ⇒ 格分离（双线 + 间距）。 */
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &fmt));
    fmt.borderCollapse = false;
    fmt.cellSpacing = 6;
    XQ_CHECK(XTextDocument_setTableFormat(doc, 0, &fmt));
    XWidget_update((XWidget*)te);
    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    inkSeparate = xtda_inkInRect(img, 5, 5, 895, 235);
    XClassDelete((XClass*)img);

    /* 打开合并 ⇒ cellSpacing 被忽略、共享边不双线 ⇒ 墨迹减少。 */
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &fmt));
    fmt.borderCollapse = true;
    XQ_CHECK(XTextDocument_setTableFormat(doc, 0, &fmt));
    XWidget_update((XWidget*)te);
    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    inkCollapsed = xtda_inkInRect(img, 5, 5, 895, 235);
    XClassDelete((XClass*)img);
    XQ_CHECK_MSG(inkCollapsed < inkSeparate,
                 "borderCollapse 合并后共享边不双线、间距被忽略："
                 "合并=%d 分离=%d", inkCollapsed, inkSeparate);

    /* headerRowCount 从 0→1 ⇒ 表头末行底边加重 ⇒ 墨迹增加或持平（非减少）。 */
    inkHeaderBefore = inkCollapsed;
    XQ_CHECK(XTextDocument_setTableHeaderRowCount(doc, 0, 1));
    XWidget_update((XWidget*)te);
    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    inkHeaderAfter = xtda_inkInRect(img, 5, 5, 895, 235);
    XClassDelete((XClass*)img);
    XQ_CHECK_MSG(inkHeaderAfter >= inkHeaderBefore,
                 "表头行底边加重后墨迹不应减少：表头=%d 无表头=%d",
                 inkHeaderAfter, inkHeaderBefore);

    /* 单元格背景色：给 (0,0) 设纯红背景 ⇒ 该颜色像素出现。 */
    XMemset(&cf, 0, sizeof(cf));
    cf.bgColor = 0xFF001122u;
    XQ_CHECK(XTextDocument_setTableCellFormat(doc, 0, 0, 0, &cf));
    XWidget_update((XWidget*)te);
    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    bgPixels = xtda_colorInRect(img, 5, 5, 895, 235, 0xFF001122u);
    XClassDelete((XClass*)img);
    XQ_CHECK_MSG(bgPixels > 0, "单元格背景色应在渲染中出现：像素=%d", bgPixels);

    XClassDelete((XClass*)te);
}

/* ==================== ⑪ [B11] 表格合并/跨度（mergeCells/splitCell） ==================== */

/**
 * @brief 图像指定矩形内**连续横向边框色线段**计数（合并格内部无边框线
 *        的像素判据：内部不应出现任何 ≥minRun 像素的水平 0xFFB0B0B0 线）。
 */
static int xtda_hBorderLines(XImage* img, int x0, int y0, int x1, int y1,
                             int minRun)
{
    int n = 0;
    int y;
    if (!img) return 0;
    for (y = y0; y < y1 && y < XImage_height(img); ++y) {
        int run = 0;
        int x;
        for (x = x0; x < x1 && x < XImage_width(img); ++x) {
            if (XImage_pixel(img, x, y) == 0xFFB0B0B0u) {
                run++;
                if (run >= minRun) { n++; break; }
            } else {
                run = 0;
            }
        }
    }
    return n;
}

/**
 * 验收①③：merge 后 rowSpan/columnSpan 读回、cellAt(被覆盖位置) 返回
 * 主格（Qt cellAt 走 grid 命中主格，qtexttable.cpp:548-563；探针 P0/P7）、
 * 内容以空格搬入主格（P0 实测，跨行本层统一空格——一格一块模型边界）、
 * undo 一步复原合并态。
 */
XQ_TEST(XTextDocumentApi, tableB11MergeSpanReadbackUndo)
{
    XTextDocument* doc = XTextDocument_create();
    char text[32];
    char* got;
    int i;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 2, 2) == 0);
    for (i = 0; i < 4; ++i) {
        int b = XTextDocument_tableCellBlockIndex(doc, 0, i / 2, i % 2);
        snprintf(text, sizeof(text), "c%d", i);
        XQ_REQUIRE(b >= 0);
        XQ_REQUIRE(XTextDocument_addFragment(doc, b, text, NULL) >= 0);
    }

    /* 缺省跨度 1（0=未设按 1 读）。 */
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 1, 1), 1);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 1, 1), 1);
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 1, 1));

    XQ_CHECK(XTextDocument_mergeTableCells(doc, 0, 0, 0, 2, 2));

    /* 主格跨度读回。 */
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 2);
    /* 被覆盖位置：cellAt 重定向主格（span 读主格值）；continued=true。 */
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 1), 2);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 1, 1), 2);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 1, 0));
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 1, 1));
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 0, 0));
    XQ_EQ_I64(XTextDocument_tableCellBlockIndex(doc, 0, 1, 1),
              XTextDocument_tableCellBlockIndex(doc, 0, 0, 0));
    /* 内容搬入主格（空格分隔；被覆盖格的承载块删除）。 */
    got = XTextDocument_tableCellText(doc, 0, 0, 0);
    XQ_CHECK_MSG(got && XStrcmp(got, "c0 c1 c2 c3") == 0,
                 "合并主格内容应为 c0 c1 c2 c3：'%s'", got ? got : "(null)");
    if (got) XFree_System(got);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);

    /* 验收③：undo 一步复原合并态（快照 serialize/restore 含跨度字段）。 */
    XTextDocument_undo(doc);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 1);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 1);
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 1, 1));
    got = XTextDocument_tableCellText(doc, 0, 1, 1);
    XQ_CHECK(got && XStrcmp(got, "c3") == 0);
    if (got) XFree_System(got);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);

    /* redo 回到合并态（载荷对称往返）。 */
    XTextDocument_redo(doc);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 0, 1));

    /* clone 深拷贝合并态。 */
    {
        XTextDocument* cp = XTextDocument_clone(doc);
        XQ_REQUIRE(cp != NULL);
        XQ_EQ_I64(XTextDocument_tableCellRowSpan(cp, 0, 0, 0), 2);
        XQ_CHECK(XTextDocument_tableCellContinued(cp, 0, 1, 0));
        XClassDelete((XClass*)cp);
    }
    XClassDelete((XClass*)doc);
}

/**
 * merge 的 Qt 拒绝/钳位链（qtexttable.cpp:972-999；探针 P9a/P9b/P9c/
 * P10）：锚点 continued no-op、越界钳位、小于当前跨度 no-op、边缘切割
 * 他格跨度拒绝。
 */
XQ_TEST(XTextDocumentApi, tableB11MergeRejectsAndClamp)
{
    XTextDocument* doc = XTextDocument_create();

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 4, 2) == 0);

    /* numRows/numCols < 1 拒绝；越界表格/行列拒绝。 */
    XQ_CHECK(!XTextDocument_mergeTableCells(doc, 0, 0, 0, 0, 1));
    XQ_CHECK(!XTextDocument_mergeTableCells(doc, 0, 0, 0, 1, 0));
    XQ_CHECK(!XTextDocument_mergeTableCells(doc, 5, 0, 0, 1, 1));
    XQ_CHECK(!XTextDocument_mergeTableCells(doc, 0, 99, 99, 1, 1));
    XQ_CHECK(!XTextDocument_mergeTableCells(NULL, 0, 0, 0, 1, 1));

    /* 探针 P9b：merge(0,0,99,99) 钳位全表 4x2。 */
    XQ_CHECK(XTextDocument_mergeTableCells(doc, 0, 0, 0, 99, 99));
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 4);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 2);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 3, 1));

    /* 探针 P9a：continued 锚点 no-op（false，文档不变）。 */
    XQ_CHECK(!XTextDocument_mergeTableCells(doc, 0, 2, 0, 1, 1));
    /* 探针 P9c：小于当前跨度 no-op。 */
    XQ_CHECK(!XTextDocument_mergeTableCells(doc, 0, 0, 0, 1, 1));
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 4);

    /* 探针 P10：边缘切割拒绝——竖向 merge(0,0,2,1) 后横向
     * merge(0,0,1,2) 的下缘切进竖跨格 ⇒ 拒绝且竖跨态不破。
     * （setPlainText 重置：clear 会连表格容器一起清。） */
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 2, 2) == 0);
    XQ_CHECK(XTextDocument_mergeTableCells(doc, 0, 0, 0, 2, 1));
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    XQ_CHECK(!XTextDocument_mergeTableCells(doc, 0, 0, 0, 1, 2));
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 1);
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 0, 1));
    XClassDelete((XClass*)doc);
}

/**
 * 验收②：split 复原。全拆（P5a）、continued 位置重定向主格（P5c）、
 * 半拆按 Qt 公式补新格（P5b/P11）；拆分目标大于当前跨度拒绝
 * （qtexttable.cpp:1168-1169）。
 */
XQ_TEST(XTextDocumentApi, tableB11SplitReadback)
{
    XTextDocument* doc = XTextDocument_create();
    char* got;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 2, 2) == 0);
    XQ_REQUIRE(XTextDocument_addFragment(
        doc, XTextDocument_tableCellBlockIndex(doc, 0, 0, 0), "a", NULL) >= 0);

    XQ_CHECK(XTextDocument_mergeTableCells(doc, 0, 0, 0, 2, 2));
    /* 拆分目标大于当前跨度拒绝；非 1 参数拒绝。 */
    XQ_CHECK(!XTextDocument_splitTableCell(doc, 0, 0, 0, 3, 1));
    XQ_CHECK(!XTextDocument_splitTableCell(doc, 0, 0, 0, 1, 3));
    XQ_CHECK(!XTextDocument_splitTableCell(doc, 0, 0, 0, 0, 0));
    XQ_CHECK(!XTextDocument_splitTableCell(doc, 0, 99, 99, 1, 1));

    /* 探针 P5c：continued 位置 (1,1) 重定向主格全拆。 */
    XQ_CHECK(XTextDocument_splitTableCell(doc, 0, 1, 1, 1, 1));
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 1);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 1);
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 0, 1));
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 1, 1));
    /* 主格内容保留（Qt split 不拆内容），新格空。 */
    got = XTextDocument_tableCellText(doc, 0, 0, 0);
    XQ_CHECK(got && XStrcmp(got, "a") == 0);
    if (got) XFree_System(got);
    got = XTextDocument_tableCellText(doc, 0, 1, 1);
    XQ_CHECK(got && got[0] == '\0');
    if (got) XFree_System(got);
    /* 2x2 表 4 格全活（3 个新空格块）。 */
    XQ_CHECK(XTextDocument_tableCellBlockIndex(doc, 0, 0, 1) >= 0);
    XQ_CHECK(XTextDocument_tableCellBlockIndex(doc, 0, 1, 0) >= 0);
    XQ_CHECK(XTextDocument_tableCellBlockIndex(doc, 0, 1, 1) >= 0);

    /* 验收②：undo 回合并态。 */
    XTextDocument_undo(doc);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 1, 1));

    /* 探针 P11：半拆 split(0,0,2,1) ⇒ 主格 2x1（(1,0) 仍 continued）、
     * 列 1 两个新格。 */
    XQ_CHECK(XTextDocument_splitTableCell(doc, 0, 0, 0, 2, 1));
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 1);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 1, 0));
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 0, 1));
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 1, 1));
    XClassDelete((XClass*)doc);
}

/**
 * 验收④：insertRows/insertColumns/removeRows/removeColumns 后合并区域
 * 完整性与 Qt 探针一致——插入点穿过跨度 ⇒ 主格 span+=num 且不插块
 * （P3a/P4a，qtexttable.cpp:656-677/748-786）；跨度底/右边界之外 ⇒
 * 正常插新格（P3b/P4b）；删行/列 ⇒ 主格 span 几何收缩（removeColumns
 * 与 Qt 完全一致 P8c；removeRows 本层几何自洽口径，见实现注释）；
 * resize/removeTable 全路径不破合并态。
 */
XQ_TEST(XTextDocumentApi, tableB11RowColRemapWithSpans)
{
    XTextDocument* doc = XTextDocument_create();
    int masterBi;
    int blockCountAfterMerge;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 4, 2) == 0);
    XQ_CHECK(XTextDocument_mergeTableCells(doc, 0, 0, 0, 2, 2));
    masterBi = XTextDocument_tableCellBlockIndex(doc, 0, 0, 0);
    blockCountAfterMerge = XTextDocument_blockCount(doc);

    /* P3a：insertRows(1,1) 穿过跨度 ⇒ 主格 rowSpan 2→3、无新块。 */
    XQ_CHECK(XTextDocument_insertTableRows(doc, 0, 1, 1));
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 3);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 2);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 5);
    XQ_EQ_I64(XTextDocument_blockCount(doc), blockCountAfterMerge);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 1, 0));
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 1, 1));
    /* undo 复原（快照带跨度）——回到 merge 后态：主格 2x2，(1,0) 仍
     * continued。 */
    XTextDocument_undo(doc);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 4);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 1, 0));

    /* P3b：insertRows(2,1) 在跨度底边之外 ⇒ 主格不变、新行 2 格活。 */
    XQ_CHECK(XTextDocument_insertTableRows(doc, 0, 2, 1));
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 5);
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 2, 0));
    XQ_CHECK(XTextDocument_tableCellBlockIndex(doc, 0, 2, 0) >= 0);
    XQ_CHECK(XTextDocument_tableCellBlockIndex(doc, 0, 2, 1) >= 0);
    XTextDocument_undo(doc);

    /* P4a：insertColumns(1,1) 穿过跨度 ⇒ 扩展行（0、1，主格横向跨度
     * 覆盖）不插块、主格 colSpan 2→3；非扩展行（2、3）各插 1 新格
     * （4x2 表只 merge 前两行——Qt extendedSpans 逐行判定口径）。 */
    XQ_CHECK(XTextDocument_insertTableColumns(doc, 0, 1, 1));
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 3);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 3);
    XQ_EQ_I64(XTextDocument_blockCount(doc), blockCountAfterMerge + 2);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 0, 1));
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 1, 1));
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 2, 1));
    XQ_CHECK(XTextDocument_tableCellBlockIndex(doc, 0, 2, 1) >= 0);
    XTextDocument_undo(doc);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 2);
    XQ_EQ_I64(XTextDocument_blockCount(doc), blockCountAfterMerge);

    /* P4b：insertColumns(3,1) 的 pos 越界钳成追加位（=cols，右边界
     * 之外）⇒ 不判扩展、主格不变、**每行**插 1 新格（4 行 ⇒ +4 块）。 */
    XQ_CHECK(XTextDocument_insertTableColumns(doc, 0, 3, 1));
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 2);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 3);
    XQ_EQ_I64(XTextDocument_blockCount(doc), blockCountAfterMerge + 4);
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 2, 1));
    XQ_CHECK(XTextDocument_tableCellBlockIndex(doc, 0, 2, 1) >= 0);
    XTextDocument_undo(doc);

    /* 删行穿过跨度（区间 [1,2) 交叠主格 [0,2) 的 1 行）⇒ 主格 span
     * 收缩 1（几何口径与 Qt removeRows 的 -1 一次一致）；colSpan 不变
     * ⇒ (0,1) 仍 continued。 */
    XQ_CHECK(XTextDocument_removeTableRows(doc, 0, 1, 1));
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 1);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 3);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 0, 1));
    XTextDocument_undo(doc);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);

    /* 删列穿过跨度（区间 [0,1)）⇒ 主格 colSpan 收缩（Qt P8c 同口径）。 */
    XQ_CHECK(XTextDocument_removeTableColumns(doc, 0, 0, 1));
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 1);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 1);
    XTextDocument_undo(doc);

    /* 删行吞掉整格（删行 0、1 = 主格整个跨度区间）⇒ 主格块删除、
     * 合并态消失、下方行上移，网格每行满占。 */
    XQ_CHECK(XTextDocument_removeTableRows(doc, 0, 0, 2));
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 0, 0));
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 0, 1));
    XQ_CHECK(XTextDocument_tableCellBlockIndex(doc, 0, 0, 0) >= 0);
    XTextDocument_undo(doc);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);

    /* removeTable 整删合并态表格（continued 格无块不碍事）。 */
    XQ_CHECK(XTextDocument_removeTable(doc, 0));
    XQ_EQ_I64(XTextDocument_tableCount(doc), 0);
    XTextDocument_undo(doc);
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    (void)masterBi;
    XClassDelete((XClass*)doc);
}

/**
 * 验收⑤：合并格绘制——主格铺跨度几何（背景色全格可见）、**合并区内部
 * 无边框线**（像素断言：内部矩形无横向 0xFFB0B0B0 线段；Qt P6 实测
 * 内部 dark=0）、外边界照画。
 */
XQ_TEST(XTextDocumentApi, tableB11RenderNoInnerBorder)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTDCharFormat cf;
    XImage* img;
    int bgPixels;
    int innerLines;
    int borderLinesAll;

    XQ_REQUIRE(te != NULL);
    {
        XFont f = XWidget_font((XWidget*)te);
        XFont_setPixelSize(&f, 20);
        XWidget_setFont((XWidget*)te, &f);
        XClassDeinit((XClass*)&f);
    }
    XWidget_resize((XWidget*)te, 400, 240);
    XTextEdit_setMarkdown(te, "| aa | bb |\n| --- | --- |\n| cc | dd |\n"
                              "| ee | ff |");
    XTextEdit_setRichPreview(te, true);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_REQUIRE(XTextDocument_tableCount(doc) >= 1);

    /* 主格背景色（铺跨度几何的可见证据）。 */
    XMemset(&cf, 0, sizeof(cf));
    cf.bgColor = 0xFF001122u;
    XQ_CHECK(XTextDocument_setTableCellFormat(doc, 0, 0, 0, &cf));
    XQ_CHECK(XTextDocument_mergeTableCells(doc, 0, 0, 0, 2, 2));

    XWidget_update((XWidget*)te);
    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    /* 主格背景铺满跨度区（若只画单格背景，像素会少一半——阈值 50）。 */
    bgPixels = xtda_colorInRect(img, 5, 5, 395, 235, 0xFF001122u);
    XQ_CHECK_MSG(bgPixels > 50, "主格背景应铺开：像素=%d", bgPixels);
    /* 合并区内部（行 0/1 跨度内，避开顶边框带与跨度底边）无边框线。 */
    innerLines = xtda_hBorderLines(img, 20, 40, 120, 95, 8);
    XQ_CHECK_MSG(innerLines == 0,
                 "合并区内部不应有横向边框线：内部线=%d", innerLines);
    /* 对照：全图存在边框线（外边界照画）。 */
    borderLinesAll = xtda_hBorderLines(img, 5, 5, 395, 235, 8);
    XQ_CHECK_MSG(borderLinesAll > 0,
                 "表格四周应有边框线：全图线=%d", borderLinesAll);
    XClassDelete((XClass*)img);

    /* undo 拆合并 ⇒ 内部格线恢复（对照证据）。 */
    XTextDocument_undo(doc);
    XWidget_update((XWidget*)te);
    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    innerLines = xtda_hBorderLines(img, 20, 40, 120, 95, 8);
    XQ_CHECK_MSG(innerLines > 0,
                 "拆合并后内部应出现格线：内部线=%d", innerLines);
    XClassDelete((XClass*)img);

    XClassDelete((XClass*)te);
}

/**
 * 复核修复回归：①全列扩展必须扩容网格（无关块镜像位不被越界写污染、
 * 越界槽 setter 拒绝）②同矩形重合并内容不膨胀（Qt qtexttable.cpp:
 * 1027-1039 grid 去重语义）③continued 位置 setTableCellFormat 落主格
 * ④删列/删行幸存主格保留**正交跨度**（不留孤儿 continued）⑤追加行在
 * 合并触底（末格 continued）时成功（Qt fragment_end 口径）。
 */
XQ_TEST(XTextDocumentApi, tableB11ReviewFixes)
{
    XTextDocument* doc = XTextDocument_create();
    XTDCharFormat cf;
    XTDCharFormat back;
    char* got;
    int masterBi;
    int i;
    char text[8];

    XQ_REQUIRE(doc != NULL);

    /* ① 全列扩展：2x1 表 merge 后文档首块是普通块（"hello"）；整行都在
     * 跨度内的 insertRows 不得把首块写成表格镜像位。 */
    XTextDocument_setPlainText(doc, "hello");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 2, 1) == 0);
    XQ_CHECK(XTextDocument_mergeTableCells(doc, 0, 0, 0, 2, 1));
    XQ_CHECK(!XTextDocument_blockIsTableItem(doc, 0));
    XQ_CHECK(XTextDocument_insertTableRows(doc, 0, 1, 1));
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 3);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 3);
    XQ_CHECK_MSG(!XTextDocument_blockIsTableItem(doc, 0),
                 "无关块（文档首块）被写成表格第 3 行第 0 列（越界写）");
    XQ_EQ_I64(XTextDocument_blockTableRow(doc, 0), -1);
    XQ_EQ_I64(XTextDocument_blockTableCol(doc, 0), -1);
    /* 新行整行 continued、无自有块（B11 语义：blockIndex 重定向主格，
     * 故与主格同值而非 -1）；越界位置 setter 拒绝（原实现越界写）。 */
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 1, 0));
    XQ_EQ_I64(XTextDocument_tableCellBlockIndex(doc, 0, 1, 0),
              XTextDocument_tableCellBlockIndex(doc, 0, 0, 0));
    XMemset(&cf, 0, sizeof(cf));
    cf.bold = 1;
    XQ_CHECK(!XTextDocument_setTableCellFormat(doc, 0, 3, 0, &cf));
    /* 全列扩展一步撤销：行数/跨度回旧值，网格同步不越界。 */
    XTextDocument_undo(doc);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    XQ_CHECK(!XTextDocument_blockIsTableItem(doc, 0));
    XTextDocument_redo(doc);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 3);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 3);

    /* ③ continued 位置 setTableCellFormat ⇒ 落主格（Qt cellAt 主格
     * 句柄语义）；主格与 continued 两侧读回同值。 */
    XQ_CHECK(XTextDocument_setTableCellFormat(doc, 0, 1, 0, &cf));
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 0, &back));
    XQ_EQ_I64(back.bold, 1);
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 1, 0, &back));
    XQ_EQ_I64(back.bold, 1);

    /* ② 同矩形重合并：内容不得重复搬入（Qt grid fragment 去重）。 */
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 2, 2) == 0);
    for (i = 0; i < 4; ++i) {
        int b = XTextDocument_tableCellBlockIndex(doc, 0, i / 2, i % 2);
        snprintf(text, sizeof(text), "c%d", i);
        XQ_REQUIRE(b >= 0);
        XQ_REQUIRE(XTextDocument_addFragment(doc, b, text, NULL) >= 0);
    }
    XQ_CHECK(XTextDocument_mergeTableCells(doc, 0, 0, 0, 2, 2));
    got = XTextDocument_tableCellText(doc, 0, 0, 0);
    XQ_CHECK(got && XStrcmp(got, "c0 c1 c2 c3") == 0);
    if (got) XFree_System(got);
    XQ_CHECK(XTextDocument_mergeTableCells(doc, 0, 0, 0, 2, 2));
    got = XTextDocument_tableCellText(doc, 0, 0, 0);
    XQ_CHECK_MSG(got && XStrcmp(got, "c0 c1 c2 c3") == 0,
                 "同矩形重合并内容被重复搬入：'%s'", got ? got : "(null)");
    if (got) XFree_System(got);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 2);

    /* ④ 删列：幸存主格保留 rowSpan（原实现留 0=按 1 读 ⇒ (1,0) 成孤儿
     * continued）。 */
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 2, 2) == 0);
    XQ_REQUIRE(XTextDocument_mergeTableCells(doc, 0, 0, 0, 2, 2));
    XQ_CHECK(XTextDocument_removeTableColumns(doc, 0, 0, 1));
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 1);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 1);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 1, 0));
    masterBi = XTextDocument_tableCellBlockIndex(doc, 0, 0, 0);
    XQ_CHECK(masterBi >= 0);
    /* continued 位置仍能重定向主格（有主格认领，不是孤儿）。 */
    XQ_EQ_I64(XTextDocument_tableCellBlockIndex(doc, 0, 1, 0), masterBi);
    XTextDocument_undo(doc);

    /* ④ 删行：幸存主格保留 columnSpan（原实现留 0 ⇒ (2,1) 成孤儿）。 */
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 4, 2) == 0);
    XQ_REQUIRE(XTextDocument_mergeTableCells(doc, 0, 2, 0, 2, 2));
    XQ_CHECK(XTextDocument_removeTableRows(doc, 0, 2, 1));
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 3);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 2, 0), 1);
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 2, 0), 2);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 2, 1));
    masterBi = XTextDocument_tableCellBlockIndex(doc, 0, 2, 0);
    XQ_CHECK(masterBi >= 0);
    XQ_EQ_I64(XTextDocument_tableCellBlockIndex(doc, 0, 2, 1), masterBi);
    XTextDocument_undo(doc);

    /* ⑤ 追加行（pos==rows）且末行整行 continued（合并触底）⇒ 成功追加
     * 新行（Qt fragment_end 口径；原实现锚点取末格 bi=-1 误拒）。 */
    XTextDocument_setPlainText(doc, "x");
    XQ_REQUIRE(XTextDocument_insertTable(doc, 2, 2) == 0);
    XQ_REQUIRE(XTextDocument_mergeTableCells(doc, 0, 0, 0, 2, 2));
    XQ_CHECK_MSG(XTextDocument_insertTableRows(doc, 0, 2, 1),
                 "合并触底时追加行被误拒");
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 3);
    XQ_EQ_I64(XTextDocument_tableCellRowSpan(doc, 0, 0, 0), 2);
    XQ_CHECK(!XTextDocument_tableCellContinued(doc, 0, 2, 0));
    XQ_CHECK(XTextDocument_tableCellBlockIndex(doc, 0, 2, 0) >= 0);
    XQ_CHECK(XTextDocument_tableCellBlockIndex(doc, 0, 2, 1) >= 0);

    XClassDelete((XClass*)doc);
}

/**
 * [B11 复核修复⑥] 合并后表宽不得翻倍：列宽扫描必须跳过 continued（主格
 * 内容宽只计入起点列），否则 spanW=ΣcolW 把主格宽度按每列各算一遍。
 * 判据：同内容 2x2 表，merge 前后墨迹右缘差 ≤ 一个内边距带。
 */
XQ_TEST(XTextDocumentApi, tableB11MergeKeepsTableWidth)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XImage* img;
    int beforeX;
    int afterX;

    XQ_REQUIRE(te != NULL);
    {
        XFont f = XWidget_font((XWidget*)te);
        XFont_setPixelSize(&f, 20);
        XWidget_setFont((XWidget*)te, &f);
        XClassDeinit((XClass*)&f);
    }
    XWidget_resize((XWidget*)te, 900, 240);
    /* 主格 20 个 W（宽内容）+ 其余 b：未合并两列均分内容宽。 */
    XTextEdit_setMarkdown(te,
                          "| WWWWWWWWWWWWWWWWWWWW | b |\n"
                          "| --- | --- |\n"
                          "| b | b |");
    XTextEdit_setRichPreview(te, true);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);
    XQ_REQUIRE(XTextDocument_tableCount(doc) >= 1);

    XWidget_update((XWidget*)te);
    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    beforeX = xtda_maxInkX(img);
    XClassDelete((XClass*)img);
    XQ_CHECK(beforeX > 50);

    XQ_REQUIRE(XTextDocument_mergeTableCells(doc, 0, 0, 0, 2, 2));
    XWidget_update((XWidget*)te);
    img = XWidget_grab((XWidget*)te);
    XQ_REQUIRE(img != NULL);
    afterX = xtda_maxInkX(img);
    XClassDelete((XClass*)img);
    XQ_CHECK_MSG(afterX <= beforeX + 40,
                 "合并后表宽不应翻倍（主格宽度被每列各算一遍）："
                 "前=%d 后=%d", beforeX, afterX);

    XClassDelete((XClass*)te);
}

/** @brief [B12] toHtml 合并态导出 rowspan/colspan、continued 格不输出 <td>。 */
XQ_TEST(XTextDocumentApi, tableToHtmlExportsSpans)
{
    XTextDocument* doc = XTextDocument_create();
    char* html;
    int tds;

    XQ_REQUIRE(doc != NULL);
    XQ_REQUIRE(XTextDocument_insertTable(doc, 2, 2) == 0);
    XQ_REQUIRE(XTextDocument_mergeTableCells(doc, 0, 0, 0, 2, 2));

    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "rowspan=\"2\"") != NULL,
                 "合并 2x2 后 toHtml 应含 rowspan=\"2\"：%s", html);
    XQ_CHECK_MSG(strstr(html, "colspan=\"2\"") != NULL,
                 "合并 2x2 后 toHtml 应含 colspan=\"2\"：%s", html);
    XQ_CHECK_MSG(strstr(html, "rowspan=\"2\" colspan=\"2\"") != NULL,
                 "同一 <td> 应同时带 rowspan+colspan：%s", html);
    /* continued 格无自有块、不发射 <td> ⇒ 全表只剩主格 1 个 <td>。 */
    tds = 0;
    {
        char* p = html;
        while ((p = strstr(p, "<td")) != NULL) { tds++; p += 3; }
    }
    XQ_CHECK_MSG(tds == 1,
                 "合并 2x2 后 toHtml 应只有 1 个 <td>（continued 不输出），实得 %d：%s",
                 tds, html);
    XFree_System(html);
    XClassDelete((XClass*)doc);
}

/* ==================== ⑫ toRawText/toPlainText 归一 + indentWidth 通知 ==================== */

/** @brief UTF-8 字面量：NBSP、段落分隔符 U+2029、行分隔符 U+2028。 */
#define XTDA_NBSP "\xC2\xA0"
#define XTDA_PARA "\xE2\x80\xA9"
#define XTDA_LSEP "\xE2\x80\xA8"

/**
 * @brief toRawText 保留块分隔符 U+2029/NBSP；toPlainText 归一回 '\n'/空格。
 *
 * Qt 6.8 原文（qtextdocument.cpp:1204-1219）：
 *   `QString QTextDocument::toRawText() const { return d->plainText(); }`
 * qtextdocument_p.cpp:1307-1321：内部文本块间是 U+2029、末尾 `chop(1)`
 * （去掉最后一个块分隔符）⇒ 末块之后不插分隔符。
 * qtextdocument.cpp:1230-1257（toPlainText）：NBSP(U+00A0)→' '、
 * U+2028/U+2029→'\n'（探针：raw 含 U+2029、toPlainText 变 U+000A）。
 *
 * X 落点：XTextDocument_toRawText 按块间 U+2029 拼接且不归一；
 *         XTextDocument_toPlainText 在同一拼接上做三字符归一。
 * 既有「块间 '\n'」断言不受影响（U+2029→'\n' 后仍相同）。
 */
XQ_TEST(XTextDocumentApi, rawTextKeepsSeparatorsAndPlainTextNormalizes)
{
    XTextDocument* doc = XTextDocument_create();
    char* raw;
    char* plain;

    XQ_REQUIRE(doc != NULL);
    /* 第一块内同时有字面 NBSP/U+2029/U+2028，第二块由 '\n' 拆出。
     * （不锁 blockCount：Qt insertText 会把 U+2029 也拆成块，本库
     * setPlainText 目前只按 '\n' 拆——块结构属已登记有界差异，导出字节
     * 两种口径下都相同。） */
    XTextDocument_setPlainText(doc,
        "a" XTDA_NBSP "b" XTDA_PARA "c" XTDA_LSEP "d\ne");

    raw = XTextDocument_toRawText(doc);
    XQ_REQUIRE(raw != NULL);
    XQ_CHECK_MSG(strcmp(raw,
        "a" XTDA_NBSP "b" XTDA_PARA "c" XTDA_LSEP "d" XTDA_PARA "e") == 0,
        "toRawText 应保留 NBSP/U+2029/U+2028 且块间写 U+2029（实测首字节 %02X）",
        (unsigned)(unsigned char)raw[0]);
    XFree_System(raw);

    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strcmp(plain, "a b\nc\nd\ne") == 0,
                 "toPlainText 应把 NBSP→空格、U+2028/U+2029→'\\n'（实得 %s）",
                 plain);
    XFree_System(plain);

    /* 空文档：raw/plain 都为空串（Qt：plainText 仅含一个块分隔符，
     * chop(1) 后为空）。 */
    XTextDocument_setPlainText(doc, "");
    raw = XTextDocument_toRawText(doc);
    XQ_CHECK_PTR(raw);
    XQ_EQ_STR(raw, "");
    XFree_System(raw);
    plain = XTextDocument_toPlainText(doc);
    XQ_CHECK_PTR(plain);
    XQ_EQ_STR(plain, "");
    XFree_System(plain);

    /* 两个空块（setPlainText("\n")）：raw 恰一个 U+2029、plain 一个 '\n'。 */
    XTextDocument_setPlainText(doc, "\n");
    XQ_REQUIRE(XTextDocument_blockCount(doc) == 2);
    raw = XTextDocument_toRawText(doc);
    XQ_CHECK_PTR(raw);
    XQ_EQ_STR(raw, XTDA_PARA);
    XFree_System(raw);
    plain = XTextDocument_toPlainText(doc);
    XQ_CHECK_PTR(plain);
    XQ_EQ_STR(plain, "\n");
    XFree_System(plain);

    /* 图片片段输出 U+FFFC 占位（UTF-8 EF BF BC）：Qt 的 insertImage 写
     * QChar::ObjectReplacementCharacter（qtextcursor.cpp:2301-2310），
     * toRawText/`plainText()` 与 toPlainText 都原样带出（qtextdocument.cpp:
     * 1204-1219/1230-1257）。改前两处都跳过图片 ⇒ 为空串。 */
    {
        XImage img;
        XImage_init_ex(&img, 3, 2, XImageFormat_ARGB32);
        XImage_fill(&img, 0xFF20C040u);
        XTextDocument_setPlainText(doc, "");
        XQ_CHECK(XTextDocument_insertImage(doc, &img) >= 0);
        raw = XTextDocument_toRawText(doc);
        XQ_REQUIRE(raw != NULL);
        XQ_EQ_STR(raw, "\xEF\xBF\xBC");
        XFree_System(raw);
        plain = XTextDocument_toPlainText(doc);
        XQ_REQUIRE(plain != NULL);
        XQ_EQ_STR(plain, "\xEF\xBF\xBC");
        XFree_System(plain);
        XClassDeinit((XClass*)&img);
    }

    /* NULL 入参安全。 */
    XQ_CHECK(XTextDocument_toRawText(NULL) == NULL);
    XQ_CHECK(XTextDocument_toPlainText(NULL) == NULL);
    XClassDelete((XClass*)doc);
}

/**
 * @brief setIndentWidth 同值早退；变值通知布局器（documentChanged）。
 *
 * Qt 6.8 原文（qtextdocument.cpp:819-827）：
 *   `if (d->indentWidth != width) { d->indentWidth = width;
 *    if (d->lout) d->lout->documentChanged(0, 0, d->length()); }`
 * ⇒ 同值不碰布局；变值置布局脏（下次查询重排）。
 *
 * X 落点：XTextDocument_setIndentWidth 补同值早退 + documentChanged。
 * 说明：[indent 2026-12-03] 起 XTextDocumentLayout 也消费 indentWidth
 * （块缩进进断行宽与行表平移，锁见 layoutConsumesIndentWidth）；本用例
 * 只锁「同值早退 / 变值通知布局器」这一信号面（m_dirty 是
 * XTextDocumentLayout.h 的公开字段）。
 */
XQ_TEST(XTextDocumentApi, indentWidthEarlyExitAndLayoutNotify)
{
    XTextDocument* doc = xtda_makeDoc();
    XTextDocumentLayout* lay;
    XSizeF s;
    double current;

    XQ_REQUIRE(doc != NULL);
    lay = XTextDocument_documentLayout(doc);
    XQ_REQUIRE(lay != NULL);

    /* 先排一遍把行表置净（m_dirty=false；XTextDocument_size 走
     * ensureLayout → xtdl_rebuild 成功后清脏）。 */
    XTextDocument_setPlainText(doc, "one\ntwo");
    s = XTextDocument_size(doc);
    XQ_CHECK(s.height > 0.0f);
    XQ_CHECK_MSG(lay->m_dirty == 0, "排版完成后布局应已置净");

    /* ① 同值 ⇒ 早退：不得置脏（Qt 同值早退的 X 可观测面）。 */
    current = XTextDocument_indentWidth(doc);
    XTextDocument_setIndentWidth(doc, current);
    XQ_CHECK_MSG(lay->m_dirty == 0,
                 "同值 setIndentWidth(%g) 应早退、不通知布局器", current);

    /* ② 变值 ⇒ 写入并通知布局器（m_dirty 置位）。 */
    XTextDocument_setIndentWidth(doc, 80.0);
    XQ_CHECK(XTextDocument_indentWidth(doc) == 80.0);
    XQ_CHECK_MSG(lay->m_dirty != 0,
                 "变值 setIndentWidth 应 documentChanged 置脏（触发重排）");

    /* ③ 再次同值（80→80）⇒ 仍早退（脏位清掉后不再被置起）。 */
    (void)XTextDocument_size(doc);
    XQ_CHECK_MSG(lay->m_dirty == 0, "重排后布局应已置净");
    XTextDocument_setIndentWidth(doc, 80.0);
    XQ_CHECK_MSG(lay->m_dirty == 0,
                 "重复设置同一 indentWidth 不应再次通知布局器");

    /* ④ 负值原样保存（Qt 探针 setIndentWidth(-1) 返回 -1）且算变值。 */
    XTextDocument_setIndentWidth(doc, -1.0);
    XQ_CHECK(XTextDocument_indentWidth(doc) == -1.0);
    XQ_CHECK_MSG(lay->m_dirty != 0,
                 "负值属变值，同样应通知布局器");

    /* NULL 入参安全。 */
    XTextDocument_setIndentWidth(NULL, 10.0);
    XQ_CHECK(XTextDocument_indentWidth(NULL) == 40.0); /* 缺省口径。 */
    XClassDelete((XClass*)doc);
}

/**
 * @brief XTextDocumentLayout 真消费 indentWidth：块缩进 = indentLevel ×
 *        indentWidth，行 x 右移、行宽扣减，且随 setIndentWidth 重排。
 *
 * Qt 6.8 依据：
 * - `QTextDocumentLayoutPrivate::blockIndent()`（qtextdocumentlayout.cpp:
 *   842-859）：`indent = blockFormat.indent()`（列表对象再叠加
 *   ListFormat.indent），`return indent * scale * document->indentWidth()`；
 * - `layoutBlock()`（:3448-3450）：`totalLeftMargin = leftMargin + indent`、
 *   `totalRightMargin = rightMargin + indent`（LTR），行排版区
 *   `left = layoutStruct->x_left + totalLeftMargin`、`right =
 *   layoutStruct->x_right - totalRightMargin` ⇒ **可用宽 = 原宽 - indent**
 *   （:3510 的 `line.setLineWidth((right - left).toReal())`）；
 * - `line.setPosition(QPointF(left - layoutStruct->x_left, …))`（:3575）
 *   ⇒ **行起笔 = 内容左缘 + indent**（对齐偏移在缩进后的可用区内计算）。
 * - `setIndentWidth` 变值即 `documentChanged(0, 0, length())`
 *   （qtextdocument.cpp:822-824）⇒ 下一次布局按新值重排。
 *
 * X 落点：XTextDocumentLayout.c 的 xtdl_rebuildBlockCtxs 把
 * `indentLevel × XTextDocument_indentWidth(doc)`（>=0，qRound）存进
 * 块上下文、断行宽扣减；xtdl_rebuild 登记行表时 m_line.m_x += indent、
 * m_line.m_width -= indent（>=0）。本锁用公开行表查询口
 * XTextDocumentLayout_rowAt 取证（XTextDocLayoutRow.m_line 是
 * XTextLayoutLine 值投影，m_x/m_width 公开）。
 */
XQ_TEST(XTextDocumentApi, layoutConsumesIndentWidth)
{
    XTextDocument* doc = xtda_makeDoc();
    XTextDocumentLayout* lay;
    XTextDocLayoutRow row0;
    XTextDocLayoutRow row1;
    XSizeF ps;
    int x0;
    int x1;
    int w1;
    double baseWidth;

    XQ_REQUIRE(doc != NULL);
    lay = XTextDocument_documentLayout(doc);
    XQ_REQUIRE(lay != NULL);

    /* 页宽 300（不软换行、行 x 可观测）；页高 -1 ⇒ 不分页（两行同页，
     * 行表顺序 = 块顺序）。 */
    ps.width = 300.0f;
    ps.height = -1.0f;
    XTextDocument_setPageSize(doc, ps);
    XTextDocument_setPlainText(doc, "abcdefghijklmnopqrst\nABCDEFGHIJKLMNOPQRST");
    XQ_REQUIRE(XTextDocument_blockCount(doc) == 2);

    /* 基线：两块 indentLevel 都 0 ⇒ 行 x 相同（左对齐起笔）、每块单行。 */
    XQ_REQUIRE(XTextDocumentLayout_rowCount(lay) == 2);
    XQ_REQUIRE(XTextDocumentLayout_rowAt(lay, 0, &row0));
    XQ_REQUIRE(XTextDocumentLayout_rowAt(lay, 1, &row1));
    x0 = row0.m_line.m_x;
    x1 = row1.m_line.m_x;
    w1 = row1.m_line.m_width;
    XQ_CHECK_MSG(x0 == x1,
                 "无缩进时两块行 x 应相同（block0=%d block1=%d）", x0, x1);
    XQ_CHECK_MSG(w1 > 40,
                 "第 2 块自然行宽应大于缺省 indentWidth 40（实得 %d）", w1);

    /* ① 第 2 块 indentLevel=1 ⇒ x 右移缺省 indentWidth(40)、行宽扣 40。 */
    baseWidth = XTextDocument_indentWidth(doc);
    XQ_CHECK_MSG(baseWidth == 40.0, "indentWidth 缺省应为 40（实得 %g）",
                 baseWidth);
    XTextDocument_setBlockIndentLevel(doc, 1, 1);
    XQ_CHECK(XTextDocument_blockIndentLevel(doc, 1) == 1);
    XQ_REQUIRE(XTextDocumentLayout_rowAt(lay, 0, &row0));
    XQ_REQUIRE(XTextDocumentLayout_rowAt(lay, 1, &row1));
    XQ_CHECK_MSG(row1.m_line.m_x == x1 + 40,
                 "indentLevel=1 的行 x 应右移 indentWidth 40（%d -> %d）",
                 x1, row1.m_line.m_x);
    XQ_CHECK_MSG(row0.m_line.m_x == x0,
                 "indentLevel=0 的块行 x 不得被缩进影响（%d -> %d）",
                 x0, row0.m_line.m_x);
    XQ_CHECK_MSG(row1.m_line.m_width == w1 - 40,
                 "缩进块行宽应扣减 40（%d -> %d）", w1,
                 row1.m_line.m_width);

    /* ② setIndentWidth(20) ⇒ 重排后同块行 x 差值变 20（Qt
     *    documentChanged 触发重排）。 */
    XTextDocument_setIndentWidth(doc, 20.0);
    XQ_REQUIRE(XTextDocumentLayout_rowAt(lay, 0, &row0));
    XQ_REQUIRE(XTextDocumentLayout_rowAt(lay, 1, &row1));
    XQ_CHECK_MSG(row1.m_line.m_x == x1 + 20,
                 "setIndentWidth(20) 后行 x 应右移 20（%d -> %d）", x1,
                 row1.m_line.m_x);
    XQ_CHECK_MSG(row1.m_line.m_width == w1 - 20,
                 "setIndentWidth(20) 后行宽应扣减 20（%d -> %d）", w1,
                 row1.m_line.m_width);

    /* ③ indentLevel=0 的块在两次缩进变更后 x 始终不变。 */
    XQ_CHECK_MSG(row0.m_line.m_x == x0,
                 "两次 indentWidth 变更后 indentLevel=0 块行 x 仍应=%d（实得 %d）",
                 x0, row0.m_line.m_x);

    XClassDelete((XClass*)doc);
}

/* ==================== ⑬ 资源表无上限 / 正则查找 / 命令撤销往返 ==================== */

/**
 * @brief 按名资源表无条数上限（对标 Qt `resources` 的 QMap，qtextdocument_p.h:
 *        337；X 用框架 XVector 承载 XTDResource 值）。
 * @details 改前是 16 条定长数组 + 「表满静默丢弃」（XTD_MAX_RESOURCES）⇒
 *          第 17 条起 resource() 返回 NULL。本锁：连续登记 20 条逐条命中、
 *          覆盖同名条目、NULL 载荷移除后其余条目仍在。
 */
XQ_TEST(XTextDocumentApi, resourceTableIsUnbounded)
{
    XTextDocument* doc = XTextDocument_create();
    char name[32];
    int i;
    XQ_REQUIRE(doc != NULL);
    for (i = 0; i < 20; ++i) {
        XSnprintf(name, sizeof(name), "res%02d", i);
        XTextDocument_addResource(doc, (int)XTDResourceType_HtmlResource, name,
                                  "body");
        XQ_EQ_STR((const char*)XTextDocument_resource(
                      doc, (int)XTDResourceType_HtmlResource, name),
                  "body");
    }
    XQ_CHECK_MSG(XTextDocument_resource(
                     doc, (int)XTDResourceType_HtmlResource, "res16") != NULL,
                 "第 17 条也应可查（改前 16 条定长表会静默丢弃）");
    XQ_CHECK_MSG(XTextDocument_resource(
                     doc, (int)XTDResourceType_HtmlResource, "res19") != NULL,
                 "第 20 条也应可查（无上限）");
    /* 同 type+name 覆盖（QMap 语义）。 */
    XTextDocument_addResource(doc, (int)XTDResourceType_HtmlResource, "res00",
                              "other");
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  doc, (int)XTDResourceType_HtmlResource, "res00"),
              "other");
    /* NULL 载荷移除：该条未命中，其余条目不受影响。 */
    XTextDocument_addResource(doc, (int)XTDResourceType_HtmlResource, "res00",
                              NULL);
    XQ_CHECK(XTextDocument_resource(
                 doc, (int)XTDResourceType_HtmlResource, "res00") == NULL);
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  doc, (int)XTDResourceType_HtmlResource, "res01"),
              "body");
    XClassDelete((XClass*)doc);
}

/* ---- addResource 的键只有 URL（type 忽略） ---- */

/** @brief 资源抓取回调桩（把固定字节交给 loadResource，用于给**加载缓存**
 *         造条目；返回值是调用期借用，静态串安全）。 */
static int s_xtdaFetchCalls;

static bool xtda_fetcher(void* userData, int type, const char* url,
                         const uint8_t** outData, int* outSize)
{
    static const char kBody[] = "fetched";
    (void)userData;
    (void)type;
    (void)url;
    ++s_xtdaFetchCalls;
    *outData = (const uint8_t*)kBody;
    *outSize = (int)sizeof(kBody) - 1;
    return true;
}

/**
 * @brief addResource/resource 的键**只有解析后的 URL**，`type` 形参被忽略
 *        （Qt Q_UNUSED(type)）。
 * @details Qt 6.8.3 原文：`void QTextDocument::addResource(int type, const
 *          QUrl &name, const QVariant &resource) { Q_UNUSED(type);
 *          d->resources.insert(name, resource); }`（qtextdocument.cpp:
 *          2189-2194），`resources` 的类型是 `QMap<QUrl, QVariant>`
 *          （qtextdocument_p.h:336）；`QTextDocument::resource` 查的是
 *          `d->resources.value(url)`（:2155）——**键只有 URL，没有 type**。
 *          所以同名不同 type 的两次登记是**同一条目、后写覆盖**，用任何
 *          type 查询都回后者。X 改前按 type+name 分键（同名不同 type 并
 *          存）⇒ 本条锁四处：覆盖、任一 type 回后者、载荷形态看载荷本身、
 *          移除与加载缓存的缓存步同样不分 type。**另锁两条 2026-11-26 对齐**：
 *          ④ NULL addResource **不清加载缓存**（Qt 存无效 QVariant ⇒
 *          resources 判无效后继续查 cachedResources，:2155-2157）；⑤ 登记键
 *          = name 原值 / 查询键 = baseUrl 解析值（addResource 存原值
 *          :2189-2194、resource 查解析值 :2154）⇒ 带 baseUrl 时相对名登记
 *          项查不到，清 baseUrl 后可查到。
 */
XQ_TEST(XTextDocumentApi, addResourceKeysByUrlAndIgnoresType)
{
    static const char* const kDup = "res://dup";
    static const char* const kCacheKey = "res://cache";
    XTextDocument* doc = XTextDocument_create();
    XImage img;
    const void* hit;
    XQ_REQUIRE(doc != NULL);

    /* ① 同名不同 type 的两次登记 ⇒ 同一条目（后者覆盖）。 */
    XTextDocument_addResource(doc, (int)XTDResourceType_HtmlResource, kDup,
                              "first");
    XTextDocument_addResource(doc, (int)XTDResourceType_UserResource, kDup,
                              "second");
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  doc, (int)XTDResourceType_HtmlResource, kDup),
              "second");
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  doc, (int)XTDResourceType_UserResource, kDup),
              "second");
    /* **查询任一 type 都回后者**（type 不参与匹配；Qt 只看 URL）。 */
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  doc, (int)XTDResourceType_MarkdownResource, kDup),
              "second");
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  doc, (int)XTDResourceType_StyleSheetResource, kDup),
              "second");
    /* 只移除一次就两 type 全空 ⇒ 证明表里只有**一条**（改前两条并存时，
       UserResource 的移除会留下 HtmlResource 的 "first"）。 */
    XTextDocument_addResource(doc, (int)XTDResourceType_UserResource, kDup,
                              NULL);
    XQ_CHECK_MSG(XTextDocument_resource(
                     doc, (int)XTDResourceType_HtmlResource, kDup) == NULL,
                 "同名不同 type 是同一条目（URL 键）⇒ 一次移除后不得残留旧 type 的旧值");

    /* ② type 只决定**载荷怎么存**，不参与键：先文本后图像（不同 type）
       ⇒ 仍是覆盖，任一 type 查询都回**图像**载荷（Qt 回 QVariant，形态看
       存进去的值，不看查询 type）。 */
    XImage_init_ex(&img, 2, 1, XImageFormat_ARGB32);
    XTextDocument_addResource(doc, (int)XTDResourceType_UserResource, kDup,
                              "text-first");
    XTextDocument_addResource(doc, (int)XTDResourceType_ImageResource, kDup,
                              &img);
    hit = XTextDocument_resource(doc, (int)XTDResourceType_HtmlResource, kDup);
    XQ_CHECK_MSG(hit != NULL, "文本登记被图像登记覆盖后应回图像载荷");
    if (hit) {
        XQ_EQ_I64(XImage_width((const XImage*)hit), 2);
        XQ_EQ_I64(XImage_height((const XImage*)hit), 1);
    }
    XClassDeinit((XClass*)&img); /* 表里是深拷贝，局部图像可立即释放。 */

    /* ③ 移除也按 URL 收口（不分 type）：图像登记用**另一 type** 的 NULL
       移除仍生效，任一 type 查询都为 NULL。 */
    XTextDocument_addResource(doc, (int)XTDResourceType_UserResource, kDup,
                              NULL);
    XQ_CHECK(XTextDocument_resource(
                 doc, (int)XTDResourceType_ImageResource, kDup) == NULL);
    XQ_CHECK(XTextDocument_resource(
                 doc, (int)XTDResourceType_UserResource, kDup) == NULL);

    /* ④ 加载缓存步同样忽略 type（Qt cachedResources 键只有 URL，
       qtextdocument_p.h:337；resource() 的缓存步 qtextdocument.cpp:2155-2157）：
       以 HtmlResource 抓取一次 ⇒ 任何 type 查询都读到同一载荷。
       另锁「NULL addResource 不移除缓存」：Qt 的 addResource 只是
       `resources.insert(name, QVariant())`，无效变体在
       `resources.value(url)` 判无效后**继续查 cachedResources**
       （qtextdocument.cpp:2155-2157）⇒ 旧载荷照旧可见；旧「移除联动清
       缓存」是 X 自加扩展（2026-11-26 已删，Qt 无此语义）。 */
    s_xtdaFetchCalls = 0;
    XTextDocument_setResourceFetcher(doc, xtda_fetcher, NULL);
    XQ_CHECK(XTextDocument_loadResource(doc, (int)XTDResourceType_HtmlResource,
                                        kCacheKey) != NULL);
    XQ_EQ_I64(s_xtdaFetchCalls, 1);
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 1);
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  doc, (int)XTDResourceType_HtmlResource, kCacheKey),
              "fetched");
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  doc, (int)XTDResourceType_ImageResource, kCacheKey),
              "fetched");
    XTextDocument_addResource(doc, (int)XTDResourceType_UserResource, kCacheKey,
                              NULL);
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 1); /* 不清缓存（Qt 口径）。 */
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  doc, (int)XTDResourceType_HtmlResource, kCacheKey),
              "fetched");
    /* 且再次 loadResource 命中缓存、不再抓取（缓存条目真的还在）。 */
    XQ_CHECK(XTextDocument_loadResource(doc, (int)XTDResourceType_HtmlResource,
                                        kCacheKey) != NULL);
    XQ_EQ_I64(s_xtdaFetchCalls, 1);
    XTextDocument_setResourceFetcher(doc, NULL, NULL);

    /* ⑤ 登记键 = **name 原值**、查询键 = **baseUrl 解析值**（Qt 6.8.3
       原文：`addResource` 是 `d->resources.insert(name, resource)` 存原值
       （qtextdocument.cpp:2189-2194），`resource()` 是
       `d->baseUrl.resolved(name)` 求键再查（:2154））⇒ 带 baseUrl 时登记
       相对名「登记了查不到」；清 baseUrl 后同一相对名可查到；绝对 URL
       登记项则被相对名查询（解析后相等）命中。 */
    XTextDocument_setBaseUrl(doc, "file:///tmp/xtdres/");
    XTextDocument_addResource(doc, (int)XTDResourceType_HtmlResource,
                              "rel.png", "rel-body");
    XQ_CHECK_MSG(XTextDocument_resource(
                     doc, (int)XTDResourceType_HtmlResource, "rel.png") == NULL,
                 "带 baseUrl 时相对名登记项查不到（Qt：登记原值 / 查询解析值）");
    /* 绝对 URL 登记 ⇒ 相对名查询解析成同一 URL ⇒ 命中（Qt 同）。 */
    XTextDocument_addResource(doc, (int)XTDResourceType_HtmlResource,
                              "file:///tmp/xtdres/rel.png", "abs-body");
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  doc, (int)XTDResourceType_HtmlResource, "rel.png"),
              "abs-body");
    /* 清 baseUrl ⇒ 相对名解析成自身 ⇒ 原值登记项可查到（两条并存）。 */
    XTextDocument_setBaseUrl(doc, "");
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  doc, (int)XTDResourceType_HtmlResource, "rel.png"),
              "rel-body");
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  doc, (int)XTDResourceType_HtmlResource,
                  "file:///tmp/xtdres/rel.png"),
              "abs-body");

    XClassDelete((XClass*)doc);
}

/**
 * @brief 正则查找的**第四入口**：find(const QRegularExpression&,
 *        const QTextCursor&, FindFlags)（qtextdocument.cpp:1586-1596）。
 * @details Qt 原文：`int pos = 0; if (!cursor.isNull()) { if (options &
 *          FindBackward) pos = cursor.selectionStart(); else pos =
 *          cursor.selectionEnd(); } return find(expr, pos, options);`
 *          （:1588-1595）⇒ ① 从游标**选区末端**起找下一处（正向）/起点
 *          （反向）；② 委托给同一 find ⇒ 大小写等 flags 语义完全一致
 *          （flags 覆盖 pattern 选项，:1542-1546）；③ null 游标 ⇒ from=0。
 *          本锁用「逐个传回上一结果」的方式钉住迭代口径：第一处 → 第二处
 *          → 第三处 → 未命中（-1/-1/false）。
 */
XQ_TEST(XTextDocumentApi, findRegexFromCursorOverload)
{
    XTextDocument* doc = XTextDocument_create();
    XTDTextCursor cur;
    XQ_REQUIRE(doc != NULL);

    /* "Hello World hello WORLD hello"（单字节）⇒ Hello@0..5、
       hello@12..17、WORLD@18..23（**不匹配 hello**）、hello@24..29 ——
       三处真命中 + 一个形近干扰项。 */
    XTextDocument_setPlainText(doc, "Hello World hello WORLD hello");

    /* 第一处：默认不区分大小写 ⇒ "Hello"@0，position=命中末尾 5。 */
    cur = XTextDocument_findCursorRegex(doc, "hello", 0, 0);
    XQ_EQ_I64(cur.anchor, 0);
    XQ_EQ_I64(cur.position, 5);
    XQ_CHECK(cur.hasSelection);

    /* 从游标（selectionEnd=5）起找**第二处** ⇒ "hello"@12。 */
    cur = XTextDocument_findRegexFromCursor(doc, "hello", &cur, 0);
    XQ_EQ_I64(cur.anchor, 12);
    XQ_EQ_I64(cur.position, 17);
    XQ_CHECK(cur.hasSelection);
    /* 结果再传回去 ⇒ 第三处 "hello"@24（中间的 "WORLD"@18 不是匹配 ⇒
       起点 17 起仍要越过它找到 24）。 */
    cur = XTextDocument_findRegexFromCursor(doc, "hello", &cur, 0);
    XQ_EQ_I64(cur.anchor, 24);
    XQ_EQ_I64(cur.position, 29);
    XQ_CHECK(cur.hasSelection);
    /* 第四处不存在 ⇒ null 游标（-1/-1/false）。 */
    cur = XTextDocument_findRegexFromCursor(doc, "hello", &cur, 0);
    XQ_EQ_I64(cur.anchor, -1);
    XQ_EQ_I64(cur.position, -1);
    XQ_CHECK(!cur.hasSelection);

    /* flags 经光标重载同样生效（大小写覆盖 pattern）：from=0 不区分大小写
       ⇒ 0（"Hello"）；区分大小写 ⇒ 12（小写 "hello"）。 */
    {
        XTDTextCursor at0;
        at0.position = 0;
        at0.anchor = 0;
        at0.hasSelection = false;
        XQ_EQ_I64(XTextDocument_findRegexFromCursor(doc, "hello", &at0, 0)
                      .anchor,
                  0);
        XQ_EQ_I64(XTextDocument_findRegexFromCursor(
                      doc, "hello", &at0, (int)XTDFindFlag_CaseSensitively)
                      .anchor,
                  12);
        /* 区分大小写 + 从 12..17（selectionEnd=17）起 ⇒ 跳过小写 "hello"@12
           本身、越过大写 "WORLD"@18 ⇒ 命中 "hello"@24（证明起点与 flags
           同时生效：不区分大小写时会先命中 0，区分时从 0 起是 12）。 */
        at0.anchor = 12;
        at0.position = 17;
        at0.hasSelection = true;
        XQ_EQ_I64(XTextDocument_findRegexFromCursor(
                      doc, "hello", &at0, (int)XTDFindFlag_CaseSensitively)
                      .anchor,
                  24);
        /* 区分大小写 + 从最后一处 24..29 起（selectionEnd=29）⇒ 后面没有
           小写 "hello" ⇒ null 游标（起点在文档尾时的收口）。 */
        at0.anchor = 24;
        at0.position = 29;
        {
            XTDTextCursor after = XTextDocument_findRegexFromCursor(
                doc, "hello", &at0, (int)XTDFindFlag_CaseSensitively);
            XQ_EQ_I64(after.anchor, -1);
            XQ_EQ_I64(after.position, -1);
            XQ_CHECK(!after.hasSelection);
        }
    }

    /* 反向：起点取 selectionStart（Qt `--pos` 后向前找最后一个，
       qtextdocument.cpp:1532-1536）。选区 12..17 ⇒ from=12 ⇒ 命中 "Hello"@0。 */
    {
        XTDTextCursor sel;
        sel.anchor = 12;
        sel.position = 17;
        sel.hasSelection = true;
        XQ_EQ_I64(XTextDocument_findRegexFromCursor(
                      doc, "hello", &sel, (int)XTDFindFlag_Backward)
                      .anchor,
                  0);
        /* 反向起点取**选区起点**（不是末端）：24..29 ⇒ from=24 ⇒ --pos=23
           ⇒ 起点 <= 23 的最后一个命中 = "hello"@12（证明反向用
           selectionStart；若误用 selectionEnd 会得 24 自身）。 */
        sel.anchor = 24;
        sel.position = 29;
        XQ_EQ_I64(XTextDocument_findRegexFromCursor(
                      doc, "hello", &sel, (int)XTDFindFlag_Backward)
                      .anchor,
                  12);
        /* 起点 0 ⇒ `--pos` 为负 ⇒ null 游标（Qt `if (pos < 0) return
           QTextCursor();`）。 */
        sel.anchor = 0;
        sel.position = 5;
        {
            XTDTextCursor none = XTextDocument_findRegexFromCursor(
                doc, "hello", &sel, (int)XTDFindFlag_Backward);
            XQ_EQ_I64(none.anchor, -1);
            XQ_EQ_I64(none.position, -1);
            XQ_CHECK(!none.hasSelection);
        }
    }

    /* NULL 游标（Qt null QTextCursor 分支）⇒ from=0；未命中游标的 -1/-1
       哨兵同样按 0（XTDTextCursor 的「未命中」值，与既有 findFromCursor
       同口径）。 */
    XQ_EQ_I64(
        XTextDocument_findRegexFromCursor(doc, "hello", NULL, 0).anchor, 0);
    {
        XTDTextCursor sentinel;
        sentinel.position = -1;
        sentinel.anchor = -1;
        sentinel.hasSelection = false;
        XQ_EQ_I64(XTextDocument_findRegexFromCursor(doc, "hello", &sentinel, 0)
                      .anchor,
                  0);
    }
    /* 非法 pattern ⇒ null 游标（Qt `if (!expr.isValid()) return
       QTextCursor();`，:1526-1527）；NULL 文档同。 */
    {
        XTDTextCursor bad =
            XTextDocument_findRegexFromCursor(doc, "(", NULL, 0);
        XQ_EQ_I64(bad.anchor, -1);
        XQ_CHECK(!bad.hasSelection);
    }
    XQ_EQ_I64(XTextDocument_findRegexFromCursor(NULL, "hello", NULL, 0).anchor,
              -1);
    XClassDelete((XClass*)doc);
}

/**
 * @brief 正则查找逐块执行 + cursor 形参重载（对标 QTextDocument::find 的
 *        QRegularExpression 重载与 const QTextCursor& 重载）。
 * @details Qt 6.8.3：正则 find 走 findInBlock（qtextdocument.cpp:1468-1500）
 *          ⇒ **不跨块**；反向入口先 `--pos`（:1532-1536），等价「起点严格
 *          小于 from 的最后一个」；cursor 重载 `from = FindBackward ?
 *          cursor.selectionStart() : cursor.selectionEnd()`（:1454-1465）。
 *          大小写 flags 覆盖 pattern 选项（:1542-1546）。
 */
XQ_TEST(XTextDocumentApi, findRegexBlockScopedAndCursorOverload)
{
    XTextDocument* doc = XTextDocument_create();
    XTDTextCursor cur;
    XQ_REQUIRE(doc != NULL);

    /* 两块："abc 123" / "def 456"；块 1 起点 = 7 + 1（块分隔符）= 8。 */
    XTextDocument_setPlainText(doc, "abc 123\ndef 456");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    XQ_EQ_I64(XTextDocument_findRegex(doc, "\\d+", 0, 0), 4);
    XQ_EQ_I64(XTextDocument_findRegex(doc, "\\d+", 8, 0), 12);
    /* 反向：起点严格小于 from 的最后一个（from=12 ⇒ 4；13 ⇒ 12）。 */
    XQ_EQ_I64(XTextDocument_findRegex(doc, "\\d+", 12,
                                      (int)XTDFindFlag_Backward),
              4);
    XQ_EQ_I64(XTextDocument_findRegex(doc, "\\d+", 13,
                                      (int)XTDFindFlag_Backward),
              12);
    /* 跨块不命中（块分隔符不属于块文本；Qt findInBlock 同口径）。 */
    XQ_CHECK_MSG(XTextDocument_findRegex(doc, "123\\s+def", 0, 0) == -1,
                 "正则不得跨块匹配（Qt findInBlock 逐块）");
    /* 整体命中区间：position=末尾、anchor=起点。 */
    cur = XTextDocument_findCursorRegex(doc, "\\d+", 0, 0);
    XQ_EQ_I64(cur.anchor, 4);
    XQ_EQ_I64(cur.position, 7);
    XQ_CHECK(cur.hasSelection);
    /* 非法/空 pattern ⇒ null 游标（Qt expr.isValid() 早退）。 */
    cur = XTextDocument_findCursorRegex(doc, "(", 0, 0);
    XQ_EQ_I64(cur.anchor, -1);
    XQ_EQ_I64(cur.position, -1);
    XQ_CHECK(!cur.hasSelection);
    cur = XTextDocument_findCursorRegex(doc, "", 0, 0);
    XQ_EQ_I64(cur.anchor, -1);

    /* flags 覆盖 pattern 大小写（默认不区分；FindCaseSensitively 只命中
     * 小写 "ab"）。 */
    XTextDocument_setPlainText(doc, "Ab ab");
    XQ_EQ_I64(XTextDocument_findRegex(doc, "ab", 0, 0), 0);
    XQ_EQ_I64(XTextDocument_findRegex(doc, "ab", 0,
                                      (int)XTDFindFlag_CaseSensitively),
              3);

    /* cursor 形参重载四态："Hello World hello" 的 "hello" 匹配在 0 与 12。 */
    XTextDocument_setPlainText(doc, "Hello World hello");
    cur.position = 11;
    cur.anchor = 6; /* 选区 "World"：selectionStart=6 / selectionEnd=11。 */
    cur.hasSelection = true;
    XQ_EQ_I64(XTextDocument_findFromCursor(doc, "hello", &cur,
                                           (int)XTDFindFlag_Backward)
                  .anchor,
              0);
    XQ_EQ_I64(XTextDocument_findFromCursor(doc, "hello", &cur, 0).anchor, 12);
    cur.position = 6; /* 无选区：position==anchor=6。 */
    cur.anchor = 6;
    cur.hasSelection = false;
    XQ_EQ_I64(XTextDocument_findFromCursor(doc, "hello", &cur,
                                           (int)XTDFindFlag_Backward)
                  .anchor,
              0);
    XQ_EQ_I64(XTextDocument_findFromCursor(doc, "hello", &cur, 0).anchor, 12);
    /* NULL 游标 ⇒ from=0（Qt null QTextCursor 分支）。 */
    XQ_EQ_I64(XTextDocument_findFromCursor(doc, "hello", NULL, 0).anchor, 0);
    XQ_EQ_I64(XTextDocument_findFromCursor(NULL, "hello", NULL, 0).anchor, -1);
    XClassDelete((XClass*)doc);
}

/* ---- 命令式撤销项：undo/redo 栈间往返（对标 Qt 单一命令栈） ---- */

static int s_xtdaUndoCalls;
static int s_xtdaRedoCalls;
static int s_xtdaUndoItemDestroyed;

typedef struct XtdaUndoItem
{
    XAbstractUndoItem m_base;
    int m_undoCalls;
    int m_redoCalls;
    int m_value;
} XtdaUndoItem;

static void xtda_undoItem_undo(XtdaUndoItem* self)
{
    if (!self) return;
    ++self->m_undoCalls;
    ++s_xtdaUndoCalls;
    --self->m_value;
}

static void xtda_undoItem_redo(XtdaUndoItem* self)
{
    if (!self) return;
    ++self->m_redoCalls;
    ++s_xtdaRedoCalls;
    ++self->m_value;
}

static void xtda_undoItem_deinit(XObject* self)
{
    ++s_xtdaUndoItemDestroyed;
    XClass_Parent(XAbstractUndoItem, EXClass_Deinit, void (*)(XObject*))(self);
}

XCLASS_DEFINE_BEGING(XtdaUndoItem)
XCLASS_DEFINE_EXTEND_END(XtdaUndoItem, XAbstractUndoItem)

static XVtable* XtdaUndoItem_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XtdaUndoItem)
    XVTABLE_INHERIT_XCLASS(XAbstractUndoItem);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractUndoItem_Undo, xtda_undoItem_undo);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractUndoItem_Redo, xtda_undoItem_redo);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xtda_undoItem_deinit);
    return XVTABLE_DEFAULT;
}

static XtdaUndoItem* xtda_undoItem_create(void)
{
    XtdaUndoItem* self = (XtdaUndoItem*)XMemory_malloc(
        sizeof(*self), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XtdaUndoItem);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, true);
    self->m_value = 100;
    return self;
}

/**
 * @brief 命令式撤销项随栈往返、文档拥有并释放、undo 禁用时 append 即删。
 * @details Qt 6.8.3：undo 只前移 undoState、命令保留在栈上，redo 反向重放
 *          （qtextdocument_p.cpp:959-965/977-978）；appendUndoItem 在 undo
 *          禁用时直接 `delete item`（qtextdocument_p.cpp:1009-1014）。
 *          X 侧自 2026-11-29 起是**单一命令栈**（命令条目与文本快照同栈同
 *          槽位，见 XTextDocument.h 的 m_undoKind/m_undoItem）：undo 把条目
 *          移到重做侧槽、redo 移回撤销侧槽，**不释放**；文档析构/clear 才
 *          释放。
 *          锁序：append → undo(1) → redo(1) → undo(2)（条目未被中间释放，
 *          字段可回读），文档释放后条目恰释放一次。
 */
XQ_TEST(XTextDocumentApi, appendUndoItemMovesBetweenStacks)
{
    XTextDocument* doc = XTextDocument_create();
    XtdaUndoItem* item;
    XQ_REQUIRE(doc != NULL);
    s_xtdaUndoCalls = 0;
    s_xtdaRedoCalls = 0;
    s_xtdaUndoItemDestroyed = 0;

    item = xtda_undoItem_create();
    XQ_REQUIRE(item != NULL);
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)item);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 1);

    XTextDocument_undo(doc);
    XQ_EQ_I64(s_xtdaUndoCalls, 1);
    XQ_EQ_I64(item->m_undoCalls, 1); /* 条目仍在（改前出队即释放）。 */
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 0);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 0);

    XTextDocument_redo(doc);
    XQ_EQ_I64(s_xtdaRedoCalls, 1);
    XQ_EQ_I64(item->m_redoCalls, 1);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 1); /* 压回撤销侧。 */
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 0);

    XTextDocument_undo(doc);
    XQ_EQ_I64(s_xtdaUndoCalls, 2);
    XQ_EQ_I64(item->m_undoCalls, 2);
    XQ_EQ_I64(item->m_value, 99); /* 100 -1 +1 -1。 */

    XClassDelete((XClass*)doc); /* 重做侧队列条目随文档释放。 */
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 1);

    /* undo 禁用 ⇒ appendUndoItem 直接 delete（Qt qtextdocument_p.cpp:
     * 1009-1014），不挂队列。 */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setUndoRedoEnabled(doc, false);
    item = xtda_undoItem_create();
    XQ_REQUIRE(item != NULL);
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)item);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 2);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 0);
    XClassDelete((XClass*)doc);

    /* 禁用路径查询回 0（p.h:182-186 的 enabled 门）：undo 两步（redoTop=2）
     * 后关闭撤销/重做，四个查询全回 0/false——availableRedoSteps 复刻
     * （qMax(size-undoState-1,0)）同样不越 enabled 门。 */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_appendText(doc, "a", NULL);
    item = xtda_undoItem_create();
    XQ_REQUIRE(item != NULL);
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)item);
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 2);
    XTextDocument_undo(doc);
    XTextDocument_undo(doc);
    XQ_EQ_I64(XTextDocument_isRedoAvailable(doc), 1); /* 前置：redoTop=2。 */
    XTextDocument_setUndoRedoEnabled(doc, false);
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 0);
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 0);
    XQ_CHECK(!XTextDocument_isUndoAvailable(doc));
    XQ_CHECK(!XTextDocument_isRedoAvailable(doc));
    XClassDelete((XClass*)doc);
}

/* ---- 可用性/清栈/重做失效：单栈槽位口径 ---- */

static int s_xtdaUndoAvailTrue;   /**< undoAvailable(true) 信号次数。 */
static int s_xtdaUndoAvailFalse;  /**< undoAvailable(false) 信号次数。 */
static int s_xtdaRedoAvailTrue;   /**< redoAvailable(true) 信号次数。 */
static int s_xtdaRedoAvailFalse;  /**< redoAvailable(false) 信号次数。 */

static void xtda_slotUndoAvail(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, bool, value);
    if (value) ++s_xtdaUndoAvailTrue;
    else ++s_xtdaUndoAvailFalse;
}
static void xtda_slotRedoAvail(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, bool, value);
    if (value) ++s_xtdaRedoAvailTrue;
    else ++s_xtdaRedoAvailFalse;
}

/**
 * @brief appendUndoItem 可用性 / 清栈 / 重做失效收口锁（Qt 6.8.3 对齐）。
 * @details Qt 单一命令栈：Custom 命令入栈即 emitUndoAvailable(true)
 *          （qtextdocument_p.cpp:1065-1070）、isUndoAvailable()==true、
 *          availableUndoSteps() 随 undoState 前进（p.h:182/185）；新命令令
 *          redo 失效含 Custom 条目（:1034-1035）；clearUndoRedoStacks 按位
 *          delete Custom 命令（:1077-1105）。X 侧 2026-11-29 单栈收口后
 *          命令条目与文本快照同栈同槽位，故可用性/步数/清栈/重做失效
 *          都走同一套槽位逻辑（本条锁钉住 Custom 槽在这些路径上的表现）。
 */
XQ_TEST(XTextDocumentApi, appendUndoItemAvailability)
{
    XTextDocument* doc;
    XtdaUndoItem* item;
    XTextDocument* doc2;
    XtdaUndoItem* item2;
    int destroyed;

    s_xtdaUndoCalls = 0;
    s_xtdaRedoCalls = 0;
    s_xtdaUndoItemDestroyed = 0;
    s_xtdaUndoAvailTrue = s_xtdaUndoAvailFalse = 0;
    s_xtdaRedoAvailTrue = s_xtdaRedoAvailFalse = 0;

    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XObject_connect((XObject*)doc,
                    (size_t)XTextDocument_undoAvailable_signal(doc, true),
                    (XObject*)doc, xtda_slotUndoAvail,
                    XConnectionType_Direct);
    XObject_connect((XObject*)doc,
                    (size_t)XTextDocument_redoAvailable_signal(doc, true),
                    (XObject*)doc, xtda_slotRedoAvail,
                    XConnectionType_Direct);

    /* 基线：空文档无撤销步。 */
    XQ_CHECK(!XTextDocument_isUndoAvailable(doc));
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 0);

    /* ① + ④：appendUndoItem ⇒ isUndoAvailable false→true、步数 1、
     *        undoAvailable(true) 恰发一次。 */
    item = xtda_undoItem_create();
    XQ_REQUIRE(item != NULL);
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)item);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 1);
    XQ_CHECK(XTextDocument_isUndoAvailable(doc));
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
    XQ_EQ_I64(s_xtdaUndoAvailTrue, 1);

    /* undo ⇒ item->undo() 一次、重做侧可用（边沿信号 redoAvailable(true)）。 */
    XTextDocument_undo(doc);
    XQ_EQ_I64(s_xtdaUndoCalls, 1);
    XQ_EQ_I64(item->m_undoCalls, 1);
    XQ_CHECK(XTextDocument_isRedoAvailable(doc));
    /* Qt 保守口径（qtextdocument_p.h:186 qMax(size-undoState-1,0)）：
     * undo 一步后恰为 0 而 isRedoAvailable()==true——Qt 同款怪癖（本机
     * Qt 6.8.0 探针实证），不按 X 侧 redoTop 真实槽数（=1）断言。 */
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 0);
    XQ_EQ_I64(s_xtdaRedoAvailTrue, 1);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 0); /* 条目随栈往返未释放。 */

    /* ③：随后任意编辑（快照入栈）⇒ 重做侧命令条目被释放一次。 */
    XTextDocument_appendText(doc, "x", NULL);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 1);
    XQ_CHECK(!XTextDocument_isRedoAvailable(doc));
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 0);
    XClassDelete((XClass*)doc); /* 编辑快照随文档释放；条目已释放不重复。 */
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 1);

    /* ②：clearUndoRedoStacks(UndoStack) ⇒ 撤销侧条目恰释放一次。 */
    doc2 = XTextDocument_create();
    XQ_REQUIRE(doc2 != NULL);
    item2 = xtda_undoItem_create();
    XQ_REQUIRE(item2 != NULL);
    XTextDocument_appendUndoItem(doc2, (XAbstractUndoItem*)item2);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc2), 1);
    XQ_CHECK(XTextDocument_isUndoAvailable(doc2));
    destroyed = s_xtdaUndoItemDestroyed;
    XTextDocument_clearUndoRedoStacks(doc2, XTDStacks_UndoStack);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, destroyed + 1);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc2), 0);
    XQ_CHECK(!XTextDocument_isUndoAvailable(doc2));
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc2), 0);

    /* ②（RedoStack 位）：undo 后条目在重做侧，按位清重做侧亦恰释放一次。 */
    item2 = xtda_undoItem_create();
    XQ_REQUIRE(item2 != NULL);
    XTextDocument_appendUndoItem(doc2, (XAbstractUndoItem*)item2);
    XTextDocument_undo(doc2);
    XQ_CHECK(XTextDocument_isRedoAvailable(doc2));
    destroyed = s_xtdaUndoItemDestroyed;
    XTextDocument_clearUndoRedoStacks(doc2, XTDStacks_RedoStack);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, destroyed + 1);
    XQ_CHECK(!XTextDocument_isRedoAvailable(doc2));
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc2), 0);

    XClassDelete((XClass*)doc2);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, destroyed + 1); /* 析构不二次释放。 */
}

/* ---- undoCommandAdded 计数（块级补发口径） ---- */

static int s_xtdaUndoCmdAdded;

static void xtda_slotUndoCmdAdded(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++s_xtdaUndoCmdAdded;
}

/** @brief 读当前纯文本（malloc 串由调用方 XFree_System）。 */
static char* xtda_plain(XTextDocument* doc)
{
    return XTextDocument_toPlainText(doc);
}

/**
 * @brief appendUndoItem 与文本编辑的**交错撤销序 = Qt 单一命令栈逆序**。
 * @details Qt 6.8.3：appendUndoItem(A) → 文本编辑 → appendUndoItem(B)
 *          的撤销序为 B → 文本 → A（qtextdocument_p.cpp:1030-1070 的
 *          undoStack 严格逆序），redo 序为 A → 文本 → B（本机 Qt 6.8.0
 *          探针 probe2 A 段的实测序列）。
 *          X 侧 2026-11-29 把「命令队列 + 快照栈」双通道**合并成 Qt 单一
 *          命令栈**（m_undoKind/m_undoItem 与快照槽位平行）⇒ 本锁由原先的
 *          现状锁（`appendUndoItemInterleaveQueueFirst`，钉住 B→A→文本 的
 *          差距）**升级为 Qt 语义锁**。矩阵行随之翻正。
 */
XQ_TEST(XTextDocumentApi, appendUndoItemInterleaveQtOrder)
{
    XTextDocument* doc;
    XtdaUndoItem* itemA;
    XtdaUndoItem* itemB;
    char* plain;

    s_xtdaUndoCalls = 0;
    s_xtdaRedoCalls = 0;
    s_xtdaUndoItemDestroyed = 0;

    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setUndoRedoEnabled(doc, true);

    itemA = xtda_undoItem_create();
    XQ_REQUIRE(itemA != NULL);
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)itemA);

    /* 文本编辑进快照槽；随后再压 Custom 命令 B。 */
    XTextDocument_appendText(doc, "x", NULL);
    itemB = xtda_undoItem_create();
    XQ_REQUIRE(itemB != NULL);
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)itemB);

    /* 三步 = Qt undoState=3（Custom 各占一条命令）。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 3);

    /* undo ①：栈顶是 B ⇒ 只调 B->undo()，文本不动。 */
    XTextDocument_undo(doc);
    XQ_EQ_I64(itemB->m_undoCalls, 1);
    XQ_EQ_I64(itemA->m_undoCalls, 0);
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "x");
    XFree_System(plain);

    /* undo ②：栈顶是文本快照 ⇒ 文本回到编辑前，A 还不动。 */
    XTextDocument_undo(doc);
    XQ_EQ_I64(itemA->m_undoCalls, 0);
    XQ_EQ_I64(itemB->m_undoCalls, 1);
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "");
    XFree_System(plain);

    /* undo ③：最后才轮到 A。 */
    XTextDocument_undo(doc);
    XQ_EQ_I64(itemA->m_undoCalls, 1);
    XQ_CHECK(!XTextDocument_isUndoAvailable(doc));
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 0);

    /* redo 序：A → 文本 → B（Qt 探针同序）。 */
    XTextDocument_redo(doc);
    XQ_EQ_I64(itemA->m_redoCalls, 1);
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "");
    XFree_System(plain);

    XTextDocument_redo(doc);
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "x");
    XFree_System(plain);

    XTextDocument_redo(doc);
    XQ_EQ_I64(itemB->m_redoCalls, 1);
    XQ_CHECK(!XTextDocument_isRedoAvailable(doc));

    XClassDelete((XClass*)doc);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 2); /* A/B 都归文档释放。 */
}

/**
 * @brief ① appendUndoItem 使既有重做历史失效（含快照槽 + 条目槽两路）。
 * @details Qt：`appendUndoItem(c)` 里
 *          `if (undoState < undoStack.size()) clearUndoRedoStacks(
 *           QTextDocument::RedoStack)`（qtextdocument_p.cpp:1034-1035）。
 *          本机 Qt 6.8.0 探针 probe2 B 段：文本编辑 → undo（redo 可用）
 *          → appendUndoItem ⇒ isRedoAvailable()==false。
 *          锁：文本编辑 → undo → appendUndoItem(B) ⇒ isRedoAvailable=false、
 *          redo 步数 0、B 自身可撤销；先前的文本快照重做串已释放（析构时
 *          不二次释放——由构建期 ASan/LSan 门禁兜底）。
 */
XQ_TEST(XTextDocumentApi, appendUndoItemClearsRedo)
{
    XTextDocument* doc;
    XtdaUndoItem* item;
    char* plain;

    s_xtdaUndoCalls = 0;
    s_xtdaRedoCalls = 0;
    s_xtdaUndoItemDestroyed = 0;

    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setUndoRedoEnabled(doc, true);
    XTextDocument_appendText(doc, "x", NULL);
    XQ_CHECK(XTextDocument_isUndoAvailable(doc));

    XTextDocument_undo(doc);
    XQ_CHECK_MSG(XTextDocument_isRedoAvailable(doc),
                 "undo 后应可重做（前置条件）");
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "");
    XFree_System(plain);

    item = xtda_undoItem_create();
    XQ_REQUIRE(item != NULL);
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)item);

    XQ_CHECK_MSG(!XTextDocument_isRedoAvailable(doc),
                 "appendUndoItem 必须清掉重做历史（qtextdocument_p.cpp:1034-1035）");
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 0);
    XQ_CHECK(XTextDocument_isUndoAvailable(doc));
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 1);

    /* redo 无可重做内容（no-op），文本保持空、条目未被驱动。 */
    XTextDocument_redo(doc);
    XQ_EQ_I64(item->m_redoCalls, 0);
    XQ_EQ_I64(item->m_undoCalls, 0);

    XTextDocument_undo(doc); /* 条目按单栈逆序被撤销。 */
    XQ_EQ_I64(item->m_undoCalls, 1);

    XClassDelete((XClass*)doc);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 1);
}

/**
 * @brief ⑥ 编辑块归步：块内 appendUndoItem 并入同一步、且区块级补发一次
 *        undoCommandAdded。
 * @details Qt 6.8.3：
 *          - `c.block_part = editBlock != 0`（qtextdocument_p.cpp:1018）；
 *          - undoRedo 的 inBlock 循环把同块命令**一次**消费完（:980-990）
 *            ⇒ 一次 undo() 同时撤销文本与条目；
 *          - `if (!c.block_part) emit undoCommandAdded()`（:1069-1070）⇒
 *            块内追加不发；endEditBlock 补发一次（:1164-1168）。
 *          本机 Qt 6.8.0 探针 probe2 C/D 段实测：块内 uca=0、endEditBlock
 *          后 uca=1、undo #1 同时调 item->undo() 且文本回退。
 */
XQ_TEST(XTextDocumentApi, appendUndoItemInEditBlock)
{
    XTextDocument* doc;
    XtdaUndoItem* item;
    char* plain;

    s_xtdaUndoCalls = 0;
    s_xtdaRedoCalls = 0;
    s_xtdaUndoItemDestroyed = 0;
    s_xtdaUndoCmdAdded = 0;

    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XObject_connect((XObject*)doc,
                    (size_t)XTextDocument_undoCommandAdded_signal(doc),
                    (XObject*)doc, xtda_slotUndoCmdAdded,
                    XConnectionType_Direct);
    XTextDocument_setUndoRedoEnabled(doc, true);

    item = xtda_undoItem_create();
    XQ_REQUIRE(item != NULL);
    XTextDocument_beginEditBlock(doc);
    XTextDocument_appendText(doc, "a", NULL);
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)item);
    XTextDocument_appendText(doc, "b", NULL);

    /* 块内追加：不另发 undoCommandAdded（Qt block_part 口径）。 */
    XQ_EQ_I64(s_xtdaUndoCmdAdded, 0);
    /* 槽数 = 文本快照 1 + 条目 1（Qt 的 undoState 也计两条命令）。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 2);

    XTextDocument_endEditBlock(doc);
    /* endEditBlock 补发恰一次（块内两条命令只补一次）。 */
    XQ_EQ_I64(s_xtdaUndoCmdAdded, 1);

    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "ab");
    XFree_System(plain);

    /* 归步：一次 undo() 同时撤销条目与块内文本（Qt inBlock 一次消费）。 */
    XTextDocument_undo(doc);
    XQ_EQ_I64(item->m_undoCalls, 1);
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "");
    XFree_System(plain);
    XQ_CHECK(!XTextDocument_isUndoAvailable(doc));

    /* 一次 redo() 同时重放文本与条目。 */
    XTextDocument_redo(doc);
    XQ_EQ_I64(item->m_redoCalls, 1);
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "ab");
    XFree_System(plain);

    XClassDelete((XClass*)doc);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 1); /* 恰释放一次（无重复释放）。 */
}

/**
 * @brief 〔2026-12-01 AC27 unbounded 收口〕栈深动态增长：压超旧上限（50）后
 *        最老 Custom 条目**不被提前释放**、步数随压栈增长（对标 Qt 无界
 *        undoStack）。取代旧 appendUndoItemStackShiftKeepsItem（那条锁的是
 *        「有界 50 栈满移位恰释放一次」——行为已随无界收口废除）。
 * @details Qt 6.8.3 的 undoStack 是 `QVector<QTextUndoCommand>` 只增、无深度
 *          上限（appendUndoItem → undoStack.append，
 *          qtextdocument_p.cpp:1018-1022）；栈上 Custom 条目
 *          （QAbstractUndoItem）只在 clearUndoRedoStacks/析构/禁用路径释放，
 *          **永不因栈满被挤掉**。X 侧同批把 XTD_MAX_UNDO_STEPS=50 定长槽表
 *          改为动态增长（XTextDocument.h 槽表指针 + m_undoCapacity/
 *          m_redoCapacity，倍增扩容）⇒ 旧「栈满 xtd_dropOldestUndoSlot 丢弃
 *          最老槽、Custom XClassDelete 提前释放」降级为**扩容失败（OOM）
 *          兜底**，正常路径不可达。
 *          锁（三点）：① 压 1 条 Custom + 60 步文本 ⇒ availableUndoSteps
 *          ==61（旧有界实现回 50 且 destroyed==1 ⇒ 红）；② 条目仍在撤销栈：
 *          undoItemCount==1、destroyed==0，连续 undo 61 步走到底时**栈底那条
 *          Custom 的 undo() 恰被驱动一次**（item->m_undoCalls==1——条目若被
 *          丢弃过这里必为 0）；③ redo 全程回放对称、析构恰释放一次。
 */
XQ_TEST(XTextDocumentApi, appendUndoItemUnboundedStackKeepsCustom)
{
    XTextDocument* doc;
    XtdaUndoItem* item;
    int i;

    s_xtdaUndoCalls = 0;
    s_xtdaRedoCalls = 0;
    s_xtdaUndoItemDestroyed = 0;

    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setUndoRedoEnabled(doc, true);
    item = xtda_undoItem_create();
    XQ_REQUIRE(item != NULL);
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)item);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 1);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 0);

    /* 60 步文本 ⇒ 总槽数 61 > 旧 XTD_MAX_UNDO_STEPS(50)：无界栈全保留。
     * 〔2026-12-02 AC30 构造适配〕原 60×appendText("x") 是**同位续接**
     * ——恰是 tryMerge（qtextdocument_p.cpp:111-118）的本职场景，落地后
     * 会并成 1 步使 :3551 断言红。锁意图（无界不提前释放 Custom、析构
     * 恰一次）与步数上限无关 ⇒ 构造改**每步移动插入位**（insertTextAt(0)
     * 互不衔接：每步 From=0，前步 From+Added=1≠0 ⇒ 三分支全不命中），
     * 60 步语义原样保留。 */
    for (i = 0; i < 60; ++i)
        XTextDocument_insertTextAt(doc, 0, "x");

    /* ① 步数随压栈增长（不封顶）——旧有界实现此处回 50 ⇒ 红。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 61);
    /* ② 栈满不再提前释放 Custom：条目仍在撤销栈上（未析构、未驱动）。 */
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 0);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 1);
    XQ_CHECK(XTextDocument_isUndoAvailable(doc));

    /* 连续 undo 61 步走到底：最老槽（栈底）正是那条 Custom ⇒ undo() 恰
     * 驱动一次（条目被丢弃过的话 undoCalls==0、destroyed==1）。 */
    for (i = 0; i < 61; ++i)
        XTextDocument_undo(doc);
    XQ_CHECK(!XTextDocument_isUndoAvailable(doc));
    XQ_EQ_I64(item->m_undoCalls, 1);
    XQ_EQ_I64(s_xtdaUndoCalls, 1);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 0); /* 撤销不释放条目。 */

    /* redo 全程回放：条目 redo() 恰一次、两侧步数守恒。 */
    for (i = 0; i < 61; ++i)
        XTextDocument_redo(doc);
    XQ_CHECK(!XTextDocument_isRedoAvailable(doc));
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 61);
    XQ_EQ_I64(item->m_redoCalls, 1);
    XQ_EQ_I64(s_xtdaRedoCalls, 1);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 0); /* 重做不释放条目。 */

    XClassDelete((XClass*)doc);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 1); /* 析构恰释放一次（无泄漏/重复）。 */
}

/**
 * @brief ⑦ 块外 appendUndoItem ⇒ undoCommandAdded **即时**发射恰一次。
 * @details Qt 6.8.3：条目入口 appendUndoItem(QAbstractUndoItem*) 把
 *          `c.block_part = editBlock != 0`（qtextdocument_p.cpp:1009-1014，
 *          块外即 0）；命令入栈尾部 `if (!c.block_part) emit
 *          document()->undoCommandAdded()`（:1069-1070）⇒ undoRedoEnabled
 *          且不在编辑块内时，**入栈当场**发一次（不经 endEditBlock）。
 *          本机 Qt 6.8.0 探针（/tmp/xtda_lock_probe/probe.cpp P3，
 *          2026-12-01 实测）：块外 1 条命令 uca=1。
 *          与 appendUndoItemInEditBlock 的分工：那条锁「块内不发 + 块级
 *          补发」，本条锁「块外即时发射」本身——块外发射被误挂到
 *          endEditBlock（或整段漏发）时，那条不红、本条红。
 */
XQ_TEST(XTextDocumentApi, appendUndoItemEmitsCommandAddedOutsideBlock)
{
    XTextDocument* doc;
    XtdaUndoItem* item;

    s_xtdaUndoCmdAdded = 0;
    s_xtdaUndoItemDestroyed = 0;

    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XObject_connect((XObject*)doc,
                    (size_t)XTextDocument_undoCommandAdded_signal(doc),
                    (XObject*)doc, xtda_slotUndoCmdAdded,
                    XConnectionType_Direct);
    XTextDocument_setUndoRedoEnabled(doc, true);

    item = xtda_undoItem_create();
    XQ_REQUIRE(item != NULL);
    /* 块外（无 beginEditBlock）追加：入栈当场发恰一次（:1069-1070）。 */
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)item);
    XQ_EQ_I64(s_xtdaUndoCmdAdded, 1);

    XClassDelete((XClass*)doc);
    XQ_EQ_I64(s_xtdaUndoCmdAdded, 1); /* 析构不补发。 */
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 1); /* 条目随文档恰释放一次。 */
}

/**
 * @brief ⑧ availableRedoSteps 的 Qt **保守公式**（qtextdocument_p.h:186）。
 * @details Qt：`undoEnabled ? qMax(undoStack.size()-undoState-1, 0) : 0`
 *          ——比朴素 size-undoState **多减 1**（保守 off-by-one）且负值
 *          夹 0。X 单栈映射 size↔m_undoTop+m_redoTop、undoState↔
 *          m_undoTop（搬运守恒）⇒ 必须同值。本机 Qt 6.8.0 探针
 *          （/tmp/xtda_lock_probe/probe.cpp P2，3 条互不衔接⇒不 tryMerge
 *          的块外命令，size=3）2026-12-01 实测：满栈 0 / undo#1 0
 *          （且 isRedoAvailable()==true——"可重做却 0 步"即保守点）/
 *          undo#2 1 / undo#3 2 / redo 满 0。实现若退化成朴素 m_redoTop
 *          （丢 -1）或丢夹 0，本锁即红。
 */
XQ_TEST(XTextDocumentApi, availableRedoStepsQtConservativeFormula)
{
    XTextDocument* doc;
    int i;

    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setUndoRedoEnabled(doc, true);

    /* 3 步块外文本编辑 = 3 个快照槽（Qt：size=3、undoState=3）。
     * 〔2026-12-02 AC30 构造适配〕注释原自述「3 条互不衔接⇒不 tryMerge」
     * 在 X 侧当年并不成立（appendText 是同位续接）；tryMerge 落地后必须
     * 名副其实——改 insertTextAt(0)（每步 From=0，前步 From+Added=1≠0 ⇒
     * 不续接不合并），3 步口径原样保留。 */
    for (i = 0; i < 3; ++i)
        XTextDocument_insertTextAt(doc, 0, "x");
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 3);
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 0); /* qMax(3-3-1,0) */

    XTextDocument_undo(doc); /* undoState 3→2（m_redoTop=1）。 */
    XQ_CHECK_MSG(XTextDocument_isRedoAvailable(doc),
                 "undo 一步后应可重做（isRedo==true 而 0 步 = Qt 保守点）");
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 0); /* qMax(3-2-1,0) */

    XTextDocument_undo(doc); /* undoState 2→1。 */
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 1); /* qMax(3-1-1,0) */

    XTextDocument_undo(doc); /* undoState 1→0。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 0);
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 2); /* qMax(3-0-1,0) */

    for (i = 0; i < 3; ++i) XTextDocument_redo(doc);
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 3);
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 0); /* qMax(-1,0) 夹 0 */

    XClassDelete((XClass*)doc);
}

/* ==================== 〔2026-12-02 AC30〕快照合并 + 字节预算 ====================
 * 设计依据（docs/Qt68对齐_整改台账_20261111.md AC29 段）：
 * - Qt 6.8.3 实读：tryMerge 三分支 qtextdocument_p.cpp:106-144、调用门
 *   :1050-1061（!undoStack.isEmpty() && modified；命中即 return ⇒
 *   undoState 不增、undoCommandAdded 不发 :1059 在 :1069 之前）；
 * - X 快照制等价合并 = 丢本步快照槽 + 前槽 meta 扩到合并区间外沿
 *   （undo 一步恢复到合并区间起点，与 Qt 合并后同构）；
 * - 字节预算 = X 独有扩展（Qt 无对应 API），缺省 0=不限=Qt 无界逐位等价；
 *   非 0 时超预算丢最老步（至少保 1 步；Custom 析构恰一次）。
 */

/**
 * @brief 合并触发锁：块外相邻同质续接并成一步（三分支逐一）。
 * @details ① 插入续接（Qt :111-118）：两次尾部追加 From 续接 ⇒ 1 步、
 *          undo 一步回空、redo 一步回全量；② 右删/Delete（:121-128）：
 *          同位删除两次 From 相同 ⇒ 并步、undo 一步回删除前；③ 左删/
 *          Backspace（:131-141 取新命令为基准）：向左删除两次 From 递减
 *          ⇒ 并步且合并后 From=更小者；④ 替换步（删除+插入）不同质
 *          不合并（Qt 命令异型同判）；⑤ Custom 挡板：条目槽打断续接
 *          （Qt :108-109 command 异型同判）。
 *          每步进断言前先验证步数——tryMerge 漏接线时 ①③ 会回 2/3 步
 *          （A/B 红侧），此处即红。
 */
XQ_TEST(XTextDocumentApi, undoTryMergeAdjacentHomogeneousSteps)
{
    XTextDocument* doc;
    char* plain;
    XtdaUndoItem* item;

    /* ① 插入续接：appendText ×2（同为 None 光标口径的块外步）。 */
    s_xtdaUndoItemDestroyed = 0;
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setUndoRedoEnabled(doc, true);
    XTextDocument_appendText(doc, "abc", NULL);
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
    XTextDocument_appendText(doc, "def", NULL);
    /* 合并命中 ⇒ 步数不涨（Qt undoState 不增，:1058-1059）。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "abcdef");
    XFree_System(plain);
    /* undo 一步恢复到合并区间起点之前（快照制：前槽快照=两步编辑前）。 */
    XTextDocument_undo(doc);
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "");
    XFree_System(plain);
    XQ_CHECK(!XTextDocument_isUndoAvailable(doc));
    /* redo 链自然成立：镜像=undo 时拍的「合并后」全文。 */
    XTextDocument_redo(doc);
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "abcdef");
    XFree_System(plain);
    XClassDelete((XClass*)doc);

    /* ② 右删/Delete 续接（Qt :121-128 pos 相同）：同位删两次并一步。 */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_appendText(doc, "abcdef", NULL);
    XTextDocument_removeRange(doc, 4, 1); /* 删 'e' ⇒ "abcdf"。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 2);
    XTextDocument_removeRange(doc, 4, 1); /* 删 'f' ⇒ "abcd"。 */
    /* 与前步同位（From==4）同质（纯删）⇒ 并入前步：2 步不再涨。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 2);
    /* undo 一步回两次删除之前。 */
    XTextDocument_undo(doc);
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "abcdef");
    XFree_System(plain);
    /* 再一步回到插入之前（前槽=插入步未被合并——插入/删除异型）。 */
    XTextDocument_undo(doc);
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "");
    XFree_System(plain);
    XClassDelete((XClass*)doc);

    /* ③ 左删/Backspace 续接（Qt :131-141 (*this)=other 取新命令基准）：
     * 向左连续删两次，合并后 From 取更小者（=新命令基准）。 */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_appendText(doc, "abcd", NULL);
    XTextDocument_removeRange(doc, 3, 1); /* 删 'd' ⇒ "abc"，From=3。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 2);
    XTextDocument_removeRange(doc, 2, 1); /* 删 'c' ⇒ "ab"，From=2。 */
    /* From+Removed == 前槽 From（2+1==3）⇒ Backspace 分支并步。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 2);
    XTextDocument_undo(doc);
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "abcd");
    XFree_System(plain);
    XClassDelete((XClass*)doc);

    /* ④ 替换步（先删后插，两段变更都 >0 的槽对）不同质：保持两步。
     * （Qt：Removed 命令后接 Inserted 命令，command 异型即拒 :108-109。） */
    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_appendText(doc, "abc", NULL);
    XTextDocument_removeRange(doc, 2, 1); /* "ab"（删除步）。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 2);
    XTextDocument_insertTextAt(doc, 2, "XY"); /* "abXY"（插入步）。 */
    /* 插入续接分支要求前槽 Removed==0——前槽是删除 ⇒ 不合并。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 3);
    /* ⑤ Custom 挡板：条目槽插在两次追加之间 ⇒ 续接被打断。 */
    {
        XTextDocument* doc5 = XTextDocument_create();
        XQ_REQUIRE(doc5 != NULL);
        item = xtda_undoItem_create();
        XQ_REQUIRE(item != NULL);
        XTextDocument_appendText(doc5, "a", NULL);
        XTextDocument_appendUndoItem(doc5, (XAbstractUndoItem*)item);
        XTextDocument_appendText(doc5, "b", NULL);
        /* 栈顶前槽是 Custom ⇒ 不合并：1 快照 + 1 条目 + 1 快照 = 3 步。 */
        XQ_EQ_I64(XTextDocument_availableUndoSteps(doc5), 3);
        XQ_EQ_I64(XTextDocument_undoItemCount(doc5), 1);
        XClassDelete((XClass*)doc5);
        XQ_EQ_I64(s_xtdaUndoItemDestroyed, 1);
    }

    XClassDelete((XClass*)doc);
}

/**
 * @brief 预算淘汰锁：超预算丢最老步（历史淘汰）、软上限至少保 1 步。
 * @details 构造互不衔接（insertTextAt(0)：每步 From=0、Added=1，三分支
 *          全不命中）⇒ 步数只受预算影响。字节口径 = 每槽快照 strlen+1
 *          （无表格载荷）：第 k 步的快照 = 前 k-1 个字符 ⇒ k 字节；预算
 *          40、压 10 步（合计 55 字节）⇒ 淘汰最老 5 步（1+..+5=15，剩
 *          6+..+10=40 ≤40）⇒ 收敛 5 步、最老可撤回到第 6 步前态（5 个
 *          字符）。软上限：预算 4 + 单步 10 字节文档 ⇒ 不丢光（1 步
 *          放行，超预算但可撤销）。预算 0（缺省）不淘汰走
 *          undoBudgetZeroKeepsQtUnbounded。
 */
XQ_TEST(XTextDocumentApi, undoBudgetEvictsOldest)
{
    XTextDocument* doc;
    XTextDocument* doc2;
    char* plain;
    int i;

    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setUndoRedoEnabled(doc, true);
    XQ_EQ_I64(XTextDocument_undoBudgetBytes(doc), 0); /* 缺省=不限。 */
    XTextDocument_setUndoBudgetBytes(doc, 40);
    XQ_EQ_I64(XTextDocument_undoBudgetBytes(doc), 40);
    /* 负值按 0（不限）钳制。 */
    XTextDocument_setUndoBudgetBytes(doc, -7);
    XQ_EQ_I64(XTextDocument_undoBudgetBytes(doc), 0);
    XTextDocument_setUndoBudgetBytes(doc, 40);

    /* 10 步互不衔接插入（每步快照比上一步多 1 字节）。 */
    for (i = 0; i < 10; ++i)
        XTextDocument_insertTextAt(doc, 0, "x");
    /* 55 字节 > 40 ⇒ 最老 5 步被淘汰（历史淘汰，不是拒绝本步）。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 5);
    /* 淘汰后的最老快照 = 第 6 步编辑前态（5 个字符）：undo 走到底核对。 */
    for (i = 0; i < 5; ++i) XTextDocument_undo(doc);
    XQ_CHECK(!XTextDocument_isUndoAvailable(doc));
    plain = xtda_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "xxxxx");
    XFree_System(plain);
    XClassDelete((XClass*)doc);

    /* 软上限：单步快照超预算放行（至少保 1 步，绝不丢光栈）。 */
    doc2 = XTextDocument_create();
    XQ_REQUIRE(doc2 != NULL);
    XTextDocument_setUndoBudgetBytes(doc2, 4);
    XTextDocument_appendText(doc2, "0123456789", NULL); /* 快照 11 字节 >4。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc2), 1);
    XQ_CHECK(XTextDocument_isUndoAvailable(doc2));
    XTextDocument_undo(doc2); /* 唯一一步仍可撤销。 */
    plain = xtda_plain(doc2);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "");
    XFree_System(plain);
    XClassDelete((XClass*)doc2);
}

/**
 * @brief 预算淘汰的 Custom 析构恰一次 + 条目不驱动（AC25 家族预算面）。
 * @details Custom 槽条目大小不可测（计 0 字节）但**会被淘汰**（预算淘汰
 *          的是「最老步」，不分 kind）；淘汰路径 = xtd_dropOldestUndoSlot
 *          的 XClassDelete——单侧持有守恒（appendUndoItem 入栈时 redo 侧
 *          刚清空；undo 后条目移 redo 侧且撤销侧槽置空）⇒ 恰一次。
 *          预算 16 + 10 步互不衔接插入（快照 55 字节）：先丢 Custom（0
 *          字节，计数不变）再丢 1..9 字节快照（55-45=10 ≤16）⇒ 收敛
 *          1 步：destroyed==1、undoCalls==0（条目被丢 ⇒ undo 不驱动）、
 *          析构不二次释放。摘掉预算检查（A/B 红侧）时 destroyed==0 ⇒ 红。
 */
XQ_TEST(XTextDocumentApi, undoBudgetKeepsCustomDestructOnce)
{
    XTextDocument* doc;
    XtdaUndoItem* item;
    int i;

    s_xtdaUndoCalls = 0;
    s_xtdaRedoCalls = 0;
    s_xtdaUndoItemDestroyed = 0;

    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setUndoRedoEnabled(doc, true);
    XTextDocument_setUndoBudgetBytes(doc, 16);

    item = xtda_undoItem_create();
    XQ_REQUIRE(item != NULL);
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)item);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 0);

    for (i = 0; i < 10; ++i)
        XTextDocument_insertTextAt(doc, 0, "x");

    /* 最老槽（Custom）已随淘汰析构**恰一次**；条目没被驱动过。
     * 注意：条目此刻已释放，不得读 item->m_undoCalls（ASan UAF）；
     * 「没被驱动过」由静态回调计数 s_xtdaUndoCalls 钉住（回调触发必自增）。 */
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 1);
    XQ_EQ_I64(s_xtdaUndoCalls, 0);
    /* 至少保 1 步：最老文本快照（9 字符态）仍可撤销。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
    XTextDocument_undo(doc);
    XQ_EQ_I64(s_xtdaUndoCalls, 0); /* 淘汰掉的条目不再出现在撤销序里。 */
    {
        char* plain = xtda_plain(doc);
        XQ_REQUIRE(plain != NULL);
        XQ_EQ_STR(plain, "xxxxxxxxx");
        XFree_System(plain);
    }
    XClassDelete((XClass*)doc);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 1); /* 析构恰一次（无二次释放）。 */
}

/**
 * @brief 预算 0（缺省）= Qt 无界逐位等价（AC27 语义原样）。
 * @details 缺省不设预算 ⇒ 压多少留多少（互不衔接构造下 1 条目 + 61 步
 *          全保留）；显式 setUndoBudgetBytes(0) 同口径。这是「预算不把
 *          撤销栈变回硬步数上限」的缺省面锁——矩阵 appendUndoItem 行
 *          「栈深口径（unbounded，AC27）」保持不变的行为证明。
 */
XQ_TEST(XTextDocumentApi, undoBudgetZeroKeepsQtUnbounded)
{
    XTextDocument* doc;
    XtdaUndoItem* item;
    int i;

    s_xtdaUndoCalls = 0;
    s_xtdaRedoCalls = 0;
    s_xtdaUndoItemDestroyed = 0;

    doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setUndoRedoEnabled(doc, true);
    /* 显式回 0 = 不限（与缺省同路径）。 */
    XTextDocument_setUndoBudgetBytes(doc, 40);
    XTextDocument_setUndoBudgetBytes(doc, 0);

    item = xtda_undoItem_create();
    XQ_REQUIRE(item != NULL);
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)item);
    for (i = 0; i < 61; ++i)
        XTextDocument_insertTextAt(doc, 0, "x");

    /* 无预算 ⇒ 62 槽全保留（1 条目 + 61 快照）；条目不提前释放。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 62);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 1);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 0);
    /* undo 62 步走到底：栈底 Custom 恰驱动一次。 */
    for (i = 0; i < 62; ++i) XTextDocument_undo(doc);
    XQ_CHECK(!XTextDocument_isUndoAvailable(doc));
    XQ_EQ_I64(item->m_undoCalls, 1);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 0);
    XClassDelete((XClass*)doc);
    XQ_EQ_I64(s_xtdaUndoItemDestroyed, 1);
}

#endif /* XGUI_ON */