/**
 * @file       XTextDocumentAlignTest.c
 * @brief      XTextDocument 与 Qt 6.8 QTextDocument 的对齐契约测试。
 * @details    覆盖：
 *             - 构造默认值（Qt 6.8 探针：空文档 blockCount=1、
 *               characterCount=1、lineCount=1、isEmpty=true、revision=0、
 *               modified=false、undoRedoEnabled=true、maximumBlockCount=0）；
 *             - **characterCount 的块分隔符语义**（本轮对齐：Qt 的
 *               `QTextDocument::characterCount()` 是各块 `QTextBlock::length()`
 *               之和，每块含 1 个分隔符 ⇒ "abc" 为 4、"a\nb" 为 4；
 *               文本部分本库按 UTF-8 字节计，见头文件 @note）；
 *             - setPlainText/toPlainText/toHtml 往返与 blockCount/lineCount；
 *             - find/find_ex 的大小写与起点口径 + **findCursor 的 QTextCursor
 *               语义**（position 落在匹配末尾、anchor 为起点、反向取起点
 *               严格小于 from 的最后一个匹配）；
 *             - modified 属性 + modificationChanged 信号（Qt 6.8.0 实测：
 *               setPlainText 之后 isModified()==true——装载经 insertText
 *               落文档、modified 不复位；只有 QTextEdit 的 setPlainText
 *               才由控件路径复位）、setMaximumBlockCount
 *               的裁剪与"同时关闭撤销重做"（qtextdocument.cpp:518-524）；
 *             - clone 的独立性与 undo/redo 快照栈；
 *             - baseUrl/metaInformation 往返与 baseUrlChanged 信号；
 *             - **documentMargin 的根帧格式承载**（[textdoc 2026-11-26]
 *               Qt 的根帧 FrameFormat 带 FrameMargin=0x4001：缺省 4.0、
 *               setDocumentMargin 同拍双写、toHtml 不随 margin 变化、
 *               clone 复制；qtextdocument.cpp:776-790 /
 *               qtextdocument_p.cpp:1416-1421）；
 *             - Qt 独有、本库未建的 API 项见批次 gaps（不在此断言）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XTextDocument.h"
#include "XAbstractUndoItem.h"
#include "XMemory.h"
#include "XObject.h"
#include "XClass.h"
#include "XString.h"
#include "XStringUtils.h"
#include "XVarList.h"
#include "XMemory.h"

#include <stdio.h>
#include <string.h>

#if XTEXTDOCUMENT_ON

/* ==================== 信号计数槽 ==================== */

static int s_modified;  /**< modificationChanged 次数。 */
static int s_baseUrl;   /**< baseUrlChanged 次数。 */

static void xtd_slotModified(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++s_modified;
}

static void xtd_slotBaseUrl(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++s_baseUrl;
}

/** @brief 取 toPlainText 堆结果的借用视图（用完 XFree_System）。 */
static char* xtd_plain(const XTextDocument* doc)
{
    char* raw = XTextDocument_toPlainText(doc);
    return raw; /* toPlainText 已返回堆拷贝（调用方 XFree_System）。 */
}

/* ==================== contentsChange 精确区间记录器 ==================== */

/** @brief 一条信号事件（顺序/取值断言用）。 */
typedef struct XTDChangeEvent
{
    int kind;   /**< 0=contentsChange 1=contentsChanged 2=blockCountChanged */
    int from;   /**< contentsChange 起点。 */
    int removed;/**< contentsChange 移除数。 */
    int added;  /**< contentsChange 新增数。 */
    int count;  /**< blockCountChanged 新块数。 */
} XTDChangeEvent;

#define XTD_EVENT_MAX 32
static XTDChangeEvent s_events[XTD_EVENT_MAX];
static int s_eventN;

static void xtd_resetEvents(void) { s_eventN = 0; }

static void xtd_slotContentsChange(XObject* receiver, XVarList* args)
{
    XTDChangeEvent* ev;
    (void)receiver;
    if (s_eventN >= XTD_EVENT_MAX) return;
    ev = &s_events[s_eventN++];
    ev->kind = 0;
    ev->count = 0;
    XVarList_args_3(args, int, from, int, removed, int, added);
    ev->from = from;
    ev->removed = removed;
    ev->added = added;
}

static void xtd_slotContentsChanged(XObject* receiver, XVarList* args)
{
    XTDChangeEvent* ev;
    (void)receiver;
    (void)args;
    if (s_eventN >= XTD_EVENT_MAX) return;
    ev = &s_events[s_eventN++];
    ev->kind = 1;
    ev->from = ev->removed = ev->added = ev->count = 0;
}

static void xtd_slotBlockCountChanged(XObject* receiver, XVarList* args)
{
    XTDChangeEvent* ev;
    (void)receiver;
    if (s_eventN >= XTD_EVENT_MAX) return;
    ev = &s_events[s_eventN++];
    ev->kind = 2;
    ev->from = ev->removed = ev->added = 0;
    XVarList_args_1(args, int, count);
    ev->count = count;
}

/** @brief 挂接三个内容信号（receiver 取文档自身，槽不解引用载荷指针）。 */
static void xtd_connectContentSignals(XTextDocument* doc)
{
    xtd_resetEvents();
    XObject_connect((XObject*)doc,
                      (size_t)XTextDocument_contentsChange_signal(doc, 0, 0, 0),
                      (XObject*)doc, xtd_slotContentsChange,
                      XConnectionType_Direct);
    XObject_connect((XObject*)doc,
                      (size_t)XTextDocument_contentsChanged_signal(doc),
                      (XObject*)doc, xtd_slotContentsChanged,
                      XConnectionType_Direct);
    XObject_connect((XObject*)doc,
                      (size_t)XTextDocument_blockCountChanged_signal(doc, 0),
                      (XObject*)doc, xtd_slotBlockCountChanged,
                      XConnectionType_Direct);
}

/** @brief 断言第 i 条事件是 contentsChange(from,removed,added)。 */
static void xtd_expectCC(int i, int from, int removed, int added,
                         const char* what)
{
    if (i >= s_eventN) {
        xq_fail_at(__FILE__, __LINE__, "%s：缺少第 %d 条事件（共 %d 条）",
                   what ? what : "", i, s_eventN);
        return;
    }
    xq_check_impl(s_events[i].kind == 0 && s_events[i].from == from
                      && s_events[i].removed == removed
                      && s_events[i].added == added,
                  "contentsChange(from,removed,added)", __FILE__, __LINE__,
                  "%s：第 %d 条实际 kind=%d (%d,%d,%d)",
                  what ? what : "", i, s_events[i].kind, s_events[i].from,
                  s_events[i].removed, s_events[i].added);
}


XQ_TEST(XTextDocument, defaultsAndCharacterCount)
{
    XTextDocument* doc = XTextDocument_create();
    char* text;
    XQ_REQUIRE(doc != NULL);

    /* Qt 6.8 探针：空文档 = 1 块 + 1 个分隔符 ⇒ characterCount 1。 */
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_EQ_I64(XTextDocument_characterCount(doc), 1);
    XQ_EQ_I64(XTextDocument_lineCount(doc), 1);
    XQ_CHECK(XTextDocument_isEmpty(doc));
    XQ_EQ_I64(XTextDocument_revision(doc), 0);
    XQ_CHECK(!XTextDocument_isModified(doc));
    XQ_CHECK(XTextDocument_isUndoRedoEnabled(doc));
    XQ_EQ_I64(XTextDocument_maximumBlockCount(doc), 0);
    XQ_EQ_STR(XTextDocument_baseUrl(doc), "");
    XQ_EQ_STR(XTextDocument_metaInformation(doc,
                                            XTDMetaInformation_DocumentTitle),
              "");

    /* "abc"：1 块（3 字节）+ 1 分隔符 = 4（Qt 探针同为 4）。 */
    XTextDocument_setPlainText(doc, "abc");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_EQ_I64(XTextDocument_characterCount(doc), 4);
    XQ_CHECK(!XTextDocument_isEmpty(doc));
    text = xtd_plain(doc);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "abc");
    XFree_System(text);

    /* "a\nb"：2 块（2 字节）+ 2 分隔符 = 4（Qt 探针同为 4）。 */
    XTextDocument_setPlainText(doc, "a\nb");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    XQ_EQ_I64(XTextDocument_characterCount(doc), 4);
    XQ_EQ_I64(XTextDocument_lineCount(doc), 2);

    /* Qt 口径（UTF-16 码元）：两字中文 2 码元 + 1 分隔符 = 3
     * （与 Qt 6.8 探针一致；字节口径另经 characterCountBytes 暴露）。 */
    XTextDocument_setPlainText(doc, "中文");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 3);
    XQ_EQ_I64(XTextDocument_characterCountBytes(doc), 7);

    /* 空文本：回到 1 空块 + 1 分隔符。 */
    XTextDocument_setPlainText(doc, "");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_EQ_I64(XTextDocument_characterCount(doc), 1);
    XQ_CHECK(XTextDocument_isEmpty(doc));

    XClassDelete((XClass*)doc);
}

/**
 * @brief characterAt 返回 **UTF-16 码元**（Qt QChar），位置空间与
 *        characterCount 完全同一。
 * @details Qt 6.8.3 原文（qtextdocument.cpp:939-947）：
 *          `QChar QTextDocument::characterAt(int pos) const {
 *             if (pos < 0 || pos >= d->length()) return QChar();
 *             QTextDocumentPrivate::FragmentIterator fragIt = d->find(pos);
 *             const QTextFragmentData * const frag = fragIt.value();
 *             const int offsetInFragment = qMax(0, pos - fragIt.position());
 *             return d->text.at(frag->stringPosition + offsetInFragment); }`
 *          ⇒ ① 返回 QChar（16 位 UTF-16 码元，C 侧 XChar/uint16_t）；
 *          ② 位置空间 = `d->length()`（= characterCount 的同一空间）：
 *          文本按 UTF-16 码元（BMP 1、代理对 2）、每块 1 个块分隔符
 *          U+2029（含末块）、图片 1 位 U+FFFC；③ 越界回 `QChar()`（0）。
 *          改前本库按 **UTF-8 字节**位置返回 `char`（多字节字符只给首
 *          字节，如 "中文" 的 0 位给 0xE4），与 characterCount 不同族。
 *          本锁按 Qt 探针口径逐位断言（探针：insertText("a")+insertImage+
 *          insertText("b") ⇒ count=4、characterAt(1)=U+FFFC）。
 */
XQ_TEST(XTextDocument, characterAtUtf16PositionSpace)
{
    XTextDocument* doc = XTextDocument_create();
    int i;
    int n;
    XQ_REQUIRE(doc != NULL);

    /* 空文档：只有 1 个块分隔符 ⇒ count=1、characterAt(0)=U+2029、
       characterAt(1) 越界回 0。 */
    XQ_EQ_I64(XTextDocument_characterCount(doc), 1);
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 0), 0x2029);
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 1), 0);

    /* "中文"：UTF-16 码元空间 ⇒ 0 位 U+4E2D、1 位 U+6587、2 位块分隔符
       U+2029、3 位（== characterCount）越界 0。改前按字节给 0xE4/0xB8…。 */
    XTextDocument_setPlainText(doc, "中文");
    n = XTextDocument_characterCount(doc);
    XQ_EQ_I64(n, 3); /* 2 码元 + 1 分隔符（与 characterCount 同空间）。 */
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 0), 0x4E2D);
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 1), 0x6587);
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 2), 0x2029);
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, n), 0);
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, -1), 0);

    /* "a\nb"：块分隔符占位（Qt 的 QChar::ParagraphSeparator）⇒
       0='a'、1=U+2029、2='b'、3=U+2029（末块）、4 越界。 */
    XTextDocument_setPlainText(doc, "a\nb");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 4);
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 0), 'a');
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 1), 0x2029);
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 2), 'b');
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 3), 0x2029);
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 4), 0);

    /* 代理对 "😀"（U+1F600 ⇒ 0xD83D 0xDE00 两码元）：0/1 位是两个**码元**
       （不是码点、也不是 UTF-8 字节）。 */
    XTextDocument_setPlainText(doc, "\xF0\x9F\x98\x80");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 3);
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 0), 0xD83D);
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 1), 0xDE00);
    XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 2), 0x2029);

    /* a + image + b：图片片段的字符是 U+FFFC（Qt insertImage 写
       QChar::ObjectReplacementCharacter）⇒ 0='a'、1=U+FFFC、2='b'、
       3=U+2029（探针 count=4）。 */
    {
        XImage img;
        XTextDocument_setPlainText(doc, "");
        XQ_CHECK(XTextDocument_addFragment(doc, 0, "a", NULL) >= 0);
        XImage_init_ex(&img, 3, 2, XImageFormat_ARGB32);
        XImage_fill(&img, 0xFF00FF00u);
        XQ_CHECK(XTextDocument_insertImage(doc, &img) >= 0);
        XQ_CHECK(XTextDocument_addFragment(doc, 0, "b", NULL) >= 0);
        XQ_EQ_I64(XTextDocument_characterCount(doc), 4);
        XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 0), 'a');
        XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 1), 0xFFFC);
        XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 2), 'b');
        XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 3), 0x2029);
        XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 4), 0);

        /* **与 characterCount 同空间**：多块 + 中文 + 代理对 + 图片混排时
           [0, count) 每个位置都给非零码元（改前字节空间会与 count 错位：
           同一文档 count 比 UTF-8 字节长多出块分隔符/图片位），且 count
           位越界回 0。Qt 6.8.0 探针同形（insertText("中")+insertBlock()+
           insertText("文😀")+insertImage）：count=7、
           0=U+4E2D 1=U+2029 2=U+6587 3=U+D83D 4=U+DE00 5=U+FFFC
           6=U+2029 7=0。 */
        XTextDocument_setPlainText(doc, "中\n文\xF0\x9F\x98\x80");
        XQ_CHECK(XTextDocument_insertImage(doc, &img) >= 0); /* 末块追加。 */
        XClassDeinit((XClass*)&img);
        n = XTextDocument_characterCount(doc);
        XQ_EQ_I64(n, 7);
        XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 2), 0x6587);
        XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 3), 0xD83D);
        XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 4), 0xDE00);
        XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 5), 0xFFFC);
        XQ_EQ_I64((long long)XTextDocument_characterAt(doc, 6), 0x2029);
        for (i = 0; i < n; ++i)
            XQ_CHECK_MSG(XTextDocument_characterAt(doc, i) != 0,
                         "position %d 应落在 characterCount 空间内", i);
        XQ_EQ_I64((long long)XTextDocument_characterAt(doc, n), 0);
    }

    /* NULL 文档安全。 */
    XQ_EQ_I64((long long)XTextDocument_characterAt(NULL, 0), 0);

    XClassDelete((XClass*)doc);
}

XQ_TEST(XTextDocument, findAndModifiedSignal)
{
    XTextDocument* doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);

    XTextDocument_setPlainText(doc, "Hello World hello");
    /* 默认大小写不敏感（QTextDocument::find 默认 FindFlags() 无
       FindCaseSensitively）；find/find_ex 返回匹配**起始**字符位置
       （便利口径），QTextCursor 语义见 findCursor（下方断言）。 */
    XQ_EQ_I64(XTextDocument_find(doc, "hello"), 0);
    XQ_EQ_I64(XTextDocument_find_ex(doc, "hello", 0,
                                    XTDFindFlag_CaseSensitively),
              12);
    XQ_EQ_I64(XTextDocument_find(doc, "zzz"), -1);
    XQ_EQ_I64(XTextDocument_find(doc, ""), -1);

    /* findCursor：Qt QTextCursor 语义（本机 Qt 6.8 探针：首个匹配
       "Hello" ⇒ position=5（末尾）、anchor=0、hasSelection=true；
       自 position 5 继续 ⇒ position=17/anchor=12；未命中 ⇒ null 游标
       position/anchor 均 -1）。 */
    {
        XTDTextCursor cur = XTextDocument_findCursor(doc, "hello", 0, 0);
        XQ_EQ_I64(cur.anchor, 0);
        XQ_EQ_I64(cur.position, 5);
        XQ_CHECK(cur.hasSelection);
        cur = XTextDocument_findCursor(doc, "hello", cur.position, 0);
        XQ_EQ_I64(cur.anchor, 12);
        XQ_EQ_I64(cur.position, 17);
        XQ_CHECK(cur.hasSelection);
        cur = XTextDocument_findCursor(doc, "zzz", 0, 0);
        XQ_EQ_I64(cur.anchor, -1);
        XQ_EQ_I64(cur.position, -1);
        XQ_CHECK(!cur.hasSelection);
    }

    /* 反向查找：Qt 口径「起点严格小于 from 的最后一个匹配」
       （本机探针 from=12 ⇒ 0..5、from=13 ⇒ 12..17）。 */
    {
        XTDTextCursor cur = XTextDocument_findCursor(
            doc, "hello", 12, (int)XTDFindFlag_Backward);
        XQ_EQ_I64(cur.anchor, 0);
        XQ_EQ_I64(cur.position, 5);
        cur = XTextDocument_findCursor(doc, "hello", 13,
                                       (int)XTDFindFlag_Backward);
        XQ_EQ_I64(cur.anchor, 12);
        XQ_EQ_I64(cur.position, 17);
    }

    /* Qt 6.8.0 实测：QTextDocument::setPlainText 之后 isModified()==true
     * （装载经 insertText 落文档，modified 不复位；只有 QTextEdit 的
     * setPlainText 才由控件路径把 modified 置回 false）。因此先断言该
     * 初始态，再把 modified 清零建立「变化才发信号」的基线。 */
    XQ_CHECK(XTextDocument_isModified(doc));
    s_modified = 0;
    XObject_connect((XObject*)doc,
                      (size_t)XTextDocument_modificationChanged_signal(doc,
                                                                      false),
                      (XObject*)doc, xtd_slotModified,
                      XConnectionType_Direct);
    XTextDocument_setModified(doc, false); /* true→false：发一次。 */
    XQ_CHECK(!XTextDocument_isModified(doc));
    XQ_EQ_I64(s_modified, 1);
    XTextDocument_setModified(doc, true); /* false→true：再发一次。 */
    XQ_CHECK(XTextDocument_isModified(doc));
    XQ_EQ_I64(s_modified, 2);
    /* 同值重复设置不再发信号（Qt setModified 的 m == modified 早退）。 */
    XTextDocument_setModified(doc, true);
    XQ_EQ_I64(s_modified, 2);

    /* baseUrl 往返 + baseUrlChanged（Qt baseUrl 属性 NOTIFY）。 */
    s_baseUrl = 0;
    XObject_connect((XObject*)doc,
                      (size_t)XTextDocument_baseUrlChanged_signal(doc),
                      (XObject*)doc, xtd_slotBaseUrl,
                      XConnectionType_Direct);
    XTextDocument_setBaseUrl(doc, "file:///tmp");
    XQ_EQ_STR(XTextDocument_baseUrl(doc), "file:///tmp");
    XQ_EQ_I64(s_baseUrl, 1);

    /* metaInformation 四类往返。 */
    XTextDocument_setMetaInformation(doc, XTDMetaInformation_DocumentTitle,
                                     "标题");
    XQ_EQ_STR(XTextDocument_metaInformation(doc,
                                            XTDMetaInformation_DocumentTitle),
              "标题");

    XClassDelete((XClass*)doc);
}

XQ_TEST(XTextDocument, maxBlockCountUndoAndClone)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocument* copy;
    char* text;
    XQ_REQUIRE(doc != NULL);

    /* Qt qtextdocument.cpp:518-524：设置上限会先裁剪、再关闭撤销重做。 */
    XTextDocument_setPlainText(doc, "1\n2\n3");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 3);
    XTextDocument_setMaximumBlockCount(doc, 2);
    XQ_EQ_I64(XTextDocument_maximumBlockCount(doc), 2);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    XQ_CHECK(!XTextDocument_isUndoRedoEnabled(doc));
    text = xtd_plain(doc);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "2\n3");
    XFree_System(text);

    /* Qt 探针：负值原样保存（setMaximumBlockCount(-4) 后返回 -4）且撤销/
       重做同样关闭；负值表示不限 ⇒ 现有块不裁剪。 */
    XTextDocument_setUndoRedoEnabled(doc, true);
    XTextDocument_setMaximumBlockCount(doc, -4);
    XQ_EQ_I64(XTextDocument_maximumBlockCount(doc), -4);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    XQ_CHECK(!XTextDocument_isUndoRedoEnabled(doc));

    /* 撤销/重做快照栈：setPlainText 清史，addFragment 记一步。 */
    XTextDocument_setMaximumBlockCount(doc, 0);
    XTextDocument_setUndoRedoEnabled(doc, true);
    XTextDocument_setPlainText(doc, "abc");
    XQ_CHECK(!XTextDocument_isUndoAvailable(doc));
    XTextDocument_appendText(doc, "d", NULL);
    XQ_EQ_I64(XTextDocument_fragmentCount(doc, 0), 2);
    XQ_CHECK(XTextDocument_isUndoAvailable(doc));
    XTextDocument_undo(doc);
    text = xtd_plain(doc);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "abc");
    XFree_System(text);
    XQ_CHECK(XTextDocument_isRedoAvailable(doc));
    XTextDocument_redo(doc);
    text = xtd_plain(doc);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "abcd");
    XFree_System(text);

    /* clone：内容独立（修改副本不影响源）。 */
    copy = XTextDocument_clone(doc);
    XQ_REQUIRE(copy != NULL);
    XQ_EQ_I64(XTextDocument_blockCount(copy), XTextDocument_blockCount(doc));
    XQ_EQ_I64(XTextDocument_characterCount(copy),
              XTextDocument_characterCount(doc));
    XTextDocument_setPlainText(copy, "other");
    text = xtd_plain(doc);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "abcd");
    XFree_System(text);
    XClassDelete((XClass*)copy);

    /* clear：清内容 + 复位 modified/revision（Qt QTextDocument::clear）。 */
    XTextDocument_setModified(doc, true);
    XTextDocument_clear(doc);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_EQ_I64(XTextDocument_characterCount(doc), 1);
    XQ_CHECK(XTextDocument_isEmpty(doc));
    XQ_CHECK(!XTextDocument_isModified(doc));
    XQ_EQ_I64(XTextDocument_revision(doc), 0);

    XClassDelete((XClass*)doc);
}

XQ_TEST(XTextDocument, htmlAndParent)
{
    XTextDocument* doc = XTextDocument_create();
    XObject* parent;
    XTextDocument* child;
    char* html;
    char* plain;
    XQ_REQUIRE(doc != NULL);

    XTextDocument_setHtml(doc, "<b>Hi</b>");
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "Hi");
    XFree_System(plain);
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "Hi") != NULL, "toHtml 含正文：%s", html);
    XFree_System(html);

    /* 父子：文档归父对象（Qt QTextDocument(parent)），父析构带走。 */
    parent = XObject_create();
    XQ_REQUIRE(parent != NULL);
    child = XTextDocument_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(child != NULL);
    XObject_setParent((XObject*)child, parent);
    XQ_CHECK(XObject_parent((XObject*)child) == parent);
    XClassDelete((XClass*)parent);

    XClassDelete((XClass*)doc);
}

XQ_TEST(XTextDocument, scalarProperties)
{
    XTextDocument* doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);

    /* Qt 6.8 探针（qtextdocument.h:231-268）：documentMargin 4.0、
       indentWidth 40.0、textWidth -1.0、useDesignMetrics false、
       isLayoutEnabled true、defaultStyleSheet 空串、
       defaultCursorMoveStyle LogicalMoveStyle=0。 */
    XQ_CHECK(XTextDocument_documentMargin(doc) == 4.0);
    XQ_CHECK(XTextDocument_indentWidth(doc) == 40.0);
    XQ_CHECK(XTextDocument_textWidth(doc) == -1.0);
    XQ_CHECK(!XTextDocument_useDesignMetrics(doc));
    XQ_CHECK(XTextDocument_isLayoutEnabled(doc));
    XQ_EQ_STR(XTextDocument_defaultStyleSheet(doc), "");
    XQ_EQ_I64(XTextDocument_defaultCursorMoveStyle(doc), 0);

    /* 属性往返；documentMargin/indentWidth 原样保存负值（探针 -3 / -1）。 */
    XTextDocument_setDocumentMargin(doc, 10.5);
    XQ_CHECK(XTextDocument_documentMargin(doc) == 10.5);
    XTextDocument_setDocumentMargin(doc, -3.0);
    XQ_CHECK(XTextDocument_documentMargin(doc) == -3.0);
    XTextDocument_setIndentWidth(doc, 12.5);
    XQ_CHECK(XTextDocument_indentWidth(doc) == 12.5);
    XTextDocument_setIndentWidth(doc, -1.0);
    XQ_CHECK(XTextDocument_indentWidth(doc) == -1.0);
    XTextDocument_setTextWidth(doc, 320.0);
    XQ_CHECK(XTextDocument_textWidth(doc) == 320.0);
    XTextDocument_setUseDesignMetrics(doc, true);
    XQ_CHECK(XTextDocument_useDesignMetrics(doc));
    XTextDocument_setLayoutEnabled(doc, false);
    XQ_CHECK(!XTextDocument_isLayoutEnabled(doc));
    XTextDocument_setDefaultStyleSheet(doc, "b{color:red}");
    XQ_EQ_STR(XTextDocument_defaultStyleSheet(doc), "b{color:red}");
    XTextDocument_setDefaultCursorMoveStyle(doc, 1);
    XQ_EQ_I64(XTextDocument_defaultCursorMoveStyle(doc), 1);

    /* clone 复制文档属性（Qt clone 同口径）。 */
    {
        XTextDocument* copy = XTextDocument_clone(doc);
        XQ_REQUIRE(copy != NULL);
        XQ_CHECK(XTextDocument_documentMargin(copy) == -3.0);
        XQ_CHECK(XTextDocument_indentWidth(copy) == -1.0);
        XQ_CHECK(XTextDocument_textWidth(copy) == 320.0);
        XQ_CHECK(XTextDocument_useDesignMetrics(copy));
        XQ_CHECK(!XTextDocument_isLayoutEnabled(copy));
        XQ_EQ_STR(XTextDocument_defaultStyleSheet(copy), "b{color:red}");
        XQ_EQ_I64(XTextDocument_defaultCursorMoveStyle(copy), 1);
        XClassDelete((XClass*)copy);
    }

    XClassDelete((XClass*)doc);
}

/**
 * @brief [textdoc] documentMargin 由**根帧格式的 FrameMargin** 承载
 *        （Qt 6.8 qtextdocument.cpp:776-790 / qtextdocument_p.cpp:1416-1421）。
 * @details Qt 语义（本机 Qt 6.8.0 offscreen 探针逐项实测）：
 *          - 根帧格式 `type == FrameFormat(5)`、`hasProperty(FrameMargin)`
 *            （0x4001）为真、`margin() == documentMargin`。**缺省值 4.0 是
 *            实际写入的属性**（qsizetype 探针输出 `frameType=5
 *            hasFrameMargin=1 frameMargin=4`），不是读缺省；
 *          - `setDocumentMargin(7.5)` ⇒ documentMargin()=7.5 **且**根帧格式
 *            margin()=7.5（同一值同拍双写，`format.setMargin(margin);
 *            root->setFrameFormat(format)`）；
 *          - `setDocumentMargin(-3)` ⇒ 两者都是 -3（Qt 不钳负值）；
 *          - `toHtml()` 在 margin 4 与 7.5 下**字节相同**且不含
 *            `-qt-table-type`：Qt 的根帧分支把
 *            `defaultFmt.setMargin(documentMargin)` 与根帧格式比较
 *            （qtextdocument.cpp:2506-2513），二者始终同步 ⇒ 恒走
 *            emitFrame（无根帧包裹）⇒ **documentMargin 不改变 HTML 输出**；
 *          - `clone()` 复制根帧格式（qtextdocument.cpp:338）。
 */
XQ_TEST(XTextDocument, documentMarginRootFrame)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocument* plain = XTextDocument_create();
    XTextFormat fmt;
    char* html75;
    char* html4;
    XQ_REQUIRE(doc != NULL);
    XQ_REQUIRE(plain != NULL);
    XMemset(&fmt, 0, sizeof(fmt)); /* 栈格式先清零（值对象初值铁律）。 */
    XTextFormat_init(&fmt, (int)XTextFormatType_InvalidFormat);

    /* ① 缺省：4.0，且根帧格式已带 FrameMargin=4.0。 */
    XQ_CHECK(XTextDocument_documentMargin(doc) == 4.0);
    XQ_CHECK(XTextDocument_rootFrameFormat(doc, &fmt));
    XQ_EQ_I64(XTextFormat_type(&fmt), (int)XTextFormatType_FrameFormat);
    XQ_CHECK(XTextFormat_hasProperty(
        &fmt, (int)XTextDocumentFormatProperty_FrameMargin));
    XQ_CHECK(XTextFormat_doubleProperty(
                 &fmt, (int)XTextDocumentFormatProperty_FrameMargin) == 4.0);

    /* ② setDocumentMargin(7.5)：读数与根帧属性同拍更新。 */
    XTextDocument_setDocumentMargin(doc, 7.5);
    XQ_CHECK(XTextDocument_documentMargin(doc) == 7.5);
    XQ_CHECK(XTextDocument_rootFrameFormat(doc, &fmt));
    XQ_CHECK(XTextFormat_doubleProperty(
                 &fmt, (int)XTextDocumentFormatProperty_FrameMargin) == 7.5);

    /* ③ toHtml 不随 documentMargin 变化（Qt 的「根帧 == 缺省帧」分支）。 */
    XTextDocument_setPlainText(doc, "Hi");
    XTextDocument_setPlainText(plain, "Hi");
    html75 = XTextDocument_toHtml(doc);
    html4 = XTextDocument_toHtml(plain);
    XQ_REQUIRE(html75 != NULL);
    XQ_REQUIRE(html4 != NULL);
    XQ_CHECK_MSG(strcmp(html75, html4) == 0,
                 "setDocumentMargin 不应改变 toHtml：7.5=[%s] 4=[%s]",
                 html75, html4);
    XQ_CHECK_MSG(strstr(html75, "-qt-table-type") == NULL,
                 "缺省根帧（margin==documentMargin）不应发射根帧包裹：%s",
                 html75);
    XFree_System(html75);
    XFree_System(html4);

    /* ④ 负值原样保存（既有锁不回归）：读数 + 根帧属性都是 -3。 */
    XTextDocument_setDocumentMargin(doc, -3.0);
    XQ_CHECK(XTextDocument_documentMargin(doc) == -3.0);
    XQ_CHECK(XTextDocument_rootFrameFormat(doc, &fmt));
    XQ_CHECK(XTextFormat_doubleProperty(
                 &fmt, (int)XTextDocumentFormatProperty_FrameMargin) == -3.0);

    /* ⑤ clone 复制根帧格式（documentMargin 与属性同值）。 */
    {
        XTextDocument* copy = XTextDocument_clone(doc);
        XQ_REQUIRE(copy != NULL);
        XQ_CHECK(XTextDocument_documentMargin(copy) == -3.0);
        XQ_CHECK(XTextDocument_rootFrameFormat(copy, &fmt));
        XQ_EQ_I64(XTextFormat_type(&fmt), (int)XTextFormatType_FrameFormat);
        XQ_CHECK(XTextFormat_doubleProperty(
                     &fmt, (int)XTextDocumentFormatProperty_FrameMargin) ==
                 -3.0);
        XClassDelete((XClass*)copy);
    }

    XTextFormat_deinit(&fmt);
    XClassDelete((XClass*)doc);
    XClassDelete((XClass*)plain);
}

/* ==================== contentsChange 精确区间（块数上限裁剪） ==================== */

/**
 * @brief 块数上限裁剪的 contentsChange 精确区间 + Qt 的发射顺序。
 * @details 参考实现与探针（QXTextDocument，本机 Qt 6.8 offscreen，
 *          文档挂 layout 才有 contentsChange——Qt 的 finishEdit 判
 *          `if (lout && docChangeFrom >= 0)`，qtextdocument_p.cpp:1180）：
 *          - `setPlainText("1\n2\n3")` 于空文档 ⇒
 *            contentsChange(0,1,0) [私有 clear] + contentsChange(0,0,6)
 *            [装入] + contentsChanged + blockCountChanged(3)；
 *          - `setMaximumBlockCount(2)`（3 块裁 1 块）⇒
 *            contentsChange(0,2,0) + contentsChanged + blockCountChanged(2)
 *            （ensureMaximumBlockCount 的 selectionEnd-selectionStart 口径，
 *            qtextdocument_p.cpp:1696-1700）；
 *          - 未超限的 `setMaximumBlockCount(5)` ⇒ **零信号**；
 *          - `appendBlock` ⇒ contentsChange(旧字符数-1, 0, 1)（探针 "ab"
 *            后 insertBlock ⇒ (2,0,1)）；块尾插入文本 ⇒ (块文本尾, 0, 长度)
 *            （探针 (3,0,2)）；
 *          - 2 块文档被 `setPlainText("q")` 整体替换 ⇒ (0,4,0)+(0,0,2) +
 *            contentsChanged + blockCountChanged(1)（Qt 同形）。
 *          修复前本库只有一条全量汇总 (0, 上次字符数, 本次字符数)，且
 *          blockCountChanged 先于 contentsChange（与 Qt 相反）。
 */
XQ_TEST(XTextDocument, maxBlockCountPreciseContentsChange)
{
    XTextDocument* doc = XTextDocument_create();
    char* text;
    XQ_REQUIRE(doc != NULL);
    xtd_connectContentSignals(doc);

    /* ① 空文档 setPlainText("1\n2\n3")：clear 一条 + 装入一条 + changed + BCC。 */
    XTextDocument_setPlainText(doc, "1\n2\n3");
    XQ_EQ_I64(s_eventN, 4);
    xtd_expectCC(0, 0, 1, 0, "setPlainText 的 clear 段");
    xtd_expectCC(1, 0, 0, 6, "setPlainText 的装入段");
    XQ_CHECK_MSG(s_eventN > 2 && s_events[2].kind == 1,
                 "第三条应是 contentsChanged（Qt finishEdit 顺序）");
    XQ_CHECK_MSG(s_eventN > 3 && s_events[3].kind == 2 && s_events[3].count == 3,
                 "第四条应是 blockCountChanged(3)（Qt finishEdit 顺序）");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 3);
    XQ_EQ_I64(XTextDocument_characterCount(doc), 6);

    /* ② 块数上限裁剪：精确区间 (0, 被裁字符数, 0) = (0,"1"+分隔符,0)。 */
    xtd_resetEvents();
    XTextDocument_setMaximumBlockCount(doc, 2);
    XQ_EQ_I64(s_eventN, 3);
    xtd_expectCC(0, 0, 2, 0, "块数上限裁剪");
    XQ_CHECK_MSG(s_events[1].kind == 1, "裁剪后应发 contentsChanged");
    XQ_CHECK_MSG(s_events[2].kind == 2 && s_events[2].count == 2,
                 "裁剪后 blockCountChanged 取裁剪后的块数 2");
    text = xtd_plain(doc);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "2\n3");
    XFree_System(text);

    /* ③ 未超限的设置上限：Qt 零信号（探针：max 未触发裁剪时无任何内容信号）。 */
    xtd_resetEvents();
    XTextDocument_setMaximumBlockCount(doc, 5);
    XQ_EQ_I64(s_eventN, 0);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);

    /* ④ 整体替换：清空段 + 装入段 + changed + blockCountChanged(1)。
     *    （④之后 max=5 仍生效，无裁剪介入） */
    xtd_resetEvents();
    XTextDocument_setPlainText(doc, "q");
    XQ_EQ_I64(s_eventN, 4);
    xtd_expectCC(0, 0, 4, 0, "替换前 2 块共 4 字符");
    xtd_expectCC(1, 0, 0, 2, "装入 \"q\"：1 文本 + 1 分隔符");
    XQ_CHECK_MSG(s_events[2].kind == 1, "替换后 contentsChanged");
    XQ_CHECK_MSG(s_events[3].kind == 2 && s_events[3].count == 1,
                 "替换后 blockCountChanged(1)（Qt 只沿替换前后发一次）");

    /* ⑤ appendBlock：在文档尾插入一个块分隔符 ⇒ (旧字符数-1, 0, 1)。 */
    xtd_resetEvents();
    XTextDocument_appendBlock(doc, NULL);   /* "q" 2 字符 ⇒ (1,0,1) */
    XQ_EQ_I64(s_eventN, 3);
    xtd_expectCC(0, 1, 0, 1, "appendBlock");
    XQ_CHECK_MSG(s_events[2].kind == 2 && s_events[2].count == 2,
                 "appendBlock 后 blockCountChanged(2)");

    /* ⑥ 块尾追加文本：块 1 的文本尾 = len("q")+1 = 2 ⇒ (2,0,2)。 */
    xtd_resetEvents();
    XTextDocument_appendText(doc, "cd", NULL);
    XQ_EQ_I64(s_eventN, 2);
    xtd_expectCC(0, 2, 0, 2, "appendText");
    XQ_CHECK_MSG(s_events[1].kind == 1, "appendText 后 contentsChanged");
    text = xtd_plain(doc);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "q\ncd");
    XFree_System(text);

    /* ⑦ 裁剪后再整体替换：裁剪挪动块数组不得留下重复/悬垂块指针
     *    （修复前这里会二次释放：clear 只释放活块、填充复用尾部残留槽位）。 */
    xtd_resetEvents();
    XTextDocument_setMaximumBlockCount(doc, 1);  /* 裁掉 "q" 块 */
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XTextDocument_setMaximumBlockCount(doc, 0);  /* 回到不限，供下一步整体替换 */
    XTextDocument_setPlainText(doc, "x\ny");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    text = xtd_plain(doc);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "x\ny");
    XFree_System(text);

    XClassDelete((XClass*)doc);
}

/* ==================== begin/end 迭代协议与资源提供者（P3-07/08/09） ==================== */

/** @brief 资源提供者探针：记录收到的 userData，按 URL 返回借用载荷。 */
static void* g_xtdProvUser;      /**< 最近一次回调收到的 userData。 */
static int g_xtdProvCalls;       /**< 回调次数。 */
static XImage g_xtdProvImage;    /**< 提供者返回的借用镜像。 */

static const void* xtd_resProvider(void* userData, int type, const char* url)
{
    g_xtdProvUser = userData;
    ++g_xtdProvCalls;
    if (!url) return NULL;
    if (type == (int)XTDResourceType_ImageResource &&
        XStrcmp(url, "probe://img") == 0)
        return &g_xtdProvImage;
    if (type == (int)XTDResourceType_UserResource) {
        if (XStrcmp(url, "probe://doc") == 0) return "doc-value";
        if (XStrcmp(url, "probe://fallback") == 0) return "fallback-value";
    }
    return NULL;
}

/** @brief 回 NULL 的空提供者：验证「文档级提供者存在时不再问默认提供者」
 *         ——xtd_resProvider 对 probe://fallback 恒回 fallback-value，
 *         不能充当"回 NULL 的文档级提供者"这一角色。 */
static const void* xtd_resProviderEmpty(void* userData, int type, const char* url)
{
    (void)type;
    (void)url;
    g_xtdProvUser = userData;
    ++g_xtdProvCalls;
    return NULL;
}

/** @brief begin()/end() 的块迭代协议与 resourceProvider 的回落链。 */
XQ_TEST(XTextDocument, beginEndAndResourceProvider)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocument* other = XTextDocument_create();
    const XTDBlock* first;
    const XTDBlock* last;
    void* user = NULL;
    int docTag = 0;
    int defTag = 0;
    XQ_REQUIRE(doc != NULL && other != NULL);

    /* ---- begin()：首块借用指针，与 firstBlock 同值 ---- */
    XTextDocument_setPlainText(doc, "a\nb");
    first = XTextDocument_begin(doc);
    last = XTextDocument_lastBlock(doc);
    XQ_CHECK_PTR(first);
    XQ_CHECK(first == XTextDocument_firstBlock(doc));
    XQ_CHECK(last != NULL && last != first);

    /* ---- end()：过尾哨兵恒 NULL（Qt 的 isValid()==false 块） ---- */
    XQ_CHECK(XTextDocument_end(doc) == NULL);
    XQ_CHECK(XTextDocument_end(NULL) == NULL);
    /* 遍历契约：begin/末块都不等于过尾哨兵。 */
    XQ_CHECK(first != XTextDocument_end(doc));
    XQ_CHECK(last != XTextDocument_end(doc));
    /* 空文档（1 空块）同样有 begin，且末块 == 首块。 */
    XTextDocument_setPlainText(doc, "");
    XQ_CHECK(XTextDocument_begin(doc) != NULL);
    XQ_CHECK(XTextDocument_begin(doc) == XTextDocument_lastBlock(doc));
    /* NULL 文档：begin 返回 NULL（无效块，等价 Qt 无效 QTextBlock）。 */
    XQ_CHECK(XTextDocument_begin(NULL) == NULL);

    /* ---- 资源表未命中且无提供者 ⇒ NULL ---- */
    XQ_CHECK(XTextDocument_resource(doc, XTDResourceType_UserResource,
                                    "probe://doc") == NULL);
    XQ_CHECK(XTextDocument_resourceProvider(doc, &user) == NULL);
    XQ_CHECK(user == NULL);

    /* ---- 文档级提供者 ---- */
    g_xtdProvCalls = 0;
    g_xtdProvUser = NULL;
    XTextDocument_setResourceProvider(doc, xtd_resProvider, &docTag);
    XQ_CHECK(XTextDocument_resourceProvider(doc, &user) == xtd_resProvider);
    XQ_CHECK(user == &docTag);
    {
        const void* v = XTextDocument_resource(
            doc, XTDResourceType_UserResource, "probe://doc");
        XQ_EQ_STR((const char*)v, "doc-value");
        XQ_CHECK(g_xtdProvUser == &docTag); /* userData 原样回传 */
    }
    /* 表内命中优先于提供者（Qt：resource 先查资源表）。 */
    XTextDocument_addResource(doc, XTDResourceType_UserResource,
                              "probe://doc", "table-value");
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  doc, XTDResourceType_UserResource, "probe://doc"),
              "table-value");

    /* 提供者返回的镜像/文本**不入表**：同一 URL 第二次查询仍走提供者，
       且返回值就是提供者给的那个借用指针。 */
    {
        const void* img;
        XImage_init_ex(&g_xtdProvImage, 4, 3, XImageFormat_ARGB32);
        img = XTextDocument_resource(doc, XTDResourceType_ImageResource,
                                     "probe://img");
        XQ_CHECK(img == (const void*)&g_xtdProvImage);
        img = XTextDocument_resource(doc, XTDResourceType_ImageResource,
                                     "probe://img");
        XQ_CHECK(img == (const void*)&g_xtdProvImage);
        XClassDeinit((XClass*)&g_xtdProvImage);
    }

    /* ---- 进程级默认提供者：未设文档级提供者的文档才用它 ---- */
    XTextDocument_setDefaultResourceProvider(xtd_resProvider, &defTag);
    XQ_CHECK(XTextDocument_defaultResourceProvider(&user) == xtd_resProvider);
    XQ_CHECK(user == &defTag);
    XQ_EQ_STR((const char*)XTextDocument_resource(
                  other, XTDResourceType_UserResource, "probe://fallback"),
              "fallback-value");
    XQ_CHECK(g_xtdProvUser == &defTag);
    /* 文档级提供者存在时**不再问**默认提供者（Qt 同，qtextdocument.cpp
       resource(): `if (d->resourceProvider) … else if (default…)`）：
       doc 换上对该 URL 回 NULL 的空提供者 ⇒ 结果 NULL，而不是落到
       默认提供者的值。 */
    XTextDocument_setResourceProvider(doc, xtd_resProviderEmpty, &docTag);
    XQ_CHECK(XTextDocument_resource(doc, XTDResourceType_UserResource,
                                    "probe://fallback") == NULL);
    XQ_CHECK(g_xtdProvUser == &docTag);

    /* ---- 清除：文档级与进程级各自恢复「无提供者」 ---- */
    XTextDocument_setResourceProvider(doc, NULL, NULL);
    XQ_CHECK(XTextDocument_resourceProvider(doc, &user) == NULL);
    XQ_CHECK(user == NULL);
    XTextDocument_setDefaultResourceProvider(NULL, NULL);
    XQ_CHECK(XTextDocument_defaultResourceProvider(&user) == NULL);
    XQ_CHECK(XTextDocument_resource(other, XTDResourceType_UserResource,
                                    "probe://fallback") == NULL);

    XClassDelete((XClass*)other);
    XClassDelete((XClass*)doc);
}


/* ==================== 命令式撤销项（2026-11-29 单栈收口后） ==================== */

/* 全局可观测计数（条目归文档所有；本文件锁「调用发生过」与「文档拥有」）。 */
static int g_xqUndoItemUndoCalls;
static int g_xqUndoItemRedoCalls;

/* 派生条目：两个虚槽真实调用 → 计数器可观测（证明不是空壳）。 */
typedef struct XQTestUndoItem
{
    XAbstractUndoItem m_base;
    int m_undoCalls;
    int m_redoCalls;
    int m_value;
} XQTestUndoItem;

static void xq_undoItem_undo(XQTestUndoItem* self)
{
    if (!self) return;
    ++self->m_undoCalls;
    ++g_xqUndoItemUndoCalls;
    --self->m_value;
}

static void xq_undoItem_redo(XQTestUndoItem* self)
{
    if (!self) return;
    ++self->m_redoCalls;
    ++g_xqUndoItemRedoCalls;
    ++self->m_value;
}

XCLASS_DEFINE_BEGING(XQTestUndoItem)
XCLASS_DEFINE_EXTEND_END(XQTestUndoItem, XAbstractUndoItem)

/* 不覆写 deinit：XVTABLE_INHERIT_XCLASS 经 XVtable_append_vtable 追加父表
 * 全部槽位值 ⇒ 直接继承 XAbstractUndoItem → XObject 的 deinit 链
 * （验证设计口径：子类没重写 deinit 就用父类的）。 */
static XVtable* XQTestUndoItem_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQTestUndoItem)
    XVTABLE_INHERIT_XCLASS(XAbstractUndoItem);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractUndoItem_Undo, xq_undoItem_undo);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractUndoItem_Redo, xq_undoItem_redo);
    return XVTABLE_DEFAULT;
}

static XQTestUndoItem* xq_undoItem_create(void)
{
    XQTestUndoItem* self = (XQTestUndoItem*)XMemory_malloc(sizeof(*self),
                                                         XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XQTestUndoItem);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, true);
    self->m_value = 100;
    return self;
}

XQ_TEST(XTextDocument, appendUndoItemCommandChannel)
{
    XTextDocument* doc = XTextDocument_create();
    XQTestUndoItem* item;
    XQTestUndoItem* abstr;
    XQ_REQUIRE(doc != NULL);

    g_xqUndoItemUndoCalls = 0;
    g_xqUndoItemRedoCalls = 0;
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 0);

    item = xq_undoItem_create();
    XQ_REQUIRE(item != NULL);
    XQ_CHECK(!XAbstractUndoItem_isAbstract((XAbstractUndoItem*)item));
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)item);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 1);

    g_xqUndoItemUndoCalls = 0;
    XTextDocument_undo(doc);
    XQ_EQ_I64(g_xqUndoItemUndoCalls, 1);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 0);

    item = xq_undoItem_create();
    XQ_REQUIRE(item != NULL);
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)item);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 1);
    XTextDocument_clear(doc);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 0);

    XClassDelete((XClass*)doc);
}

/* ---------------------------------------------------------------------
 * 递归闸用的「在 undo()/redo() 里改文档」条目。
 * 编辑走 XTextDocument_appendText（内部 xtd_editBeforeChange ⇒ 撤销快照
 * 路径），与真实产品里自定义条目回写文档同一条路；条目持有**借用**的
 * 文档指针（所有权在文档撤销栈，文档析构即释放条目）。
 * --------------------------------------------------------------------- */
typedef struct XQDocEditUndoItem
{
    XAbstractUndoItem m_base;
    XTextDocument* m_doc;
    int m_undoCalls;
    int m_redoCalls;
} XQDocEditUndoItem;

static void xq_docEditItem_undo(XQDocEditUndoItem* self)
{
    if (!self) return;
    ++self->m_undoCalls;
    if (self->m_doc)
        XTextDocument_appendText(self->m_doc, "U", NULL);
}

static void xq_docEditItem_redo(XQDocEditUndoItem* self)
{
    if (!self) return;
    ++self->m_redoCalls;
    if (self->m_doc)
        XTextDocument_appendText(self->m_doc, "R", NULL);
}

XCLASS_DEFINE_BEGING(XQDocEditUndoItem)
XCLASS_DEFINE_EXTEND_END(XQDocEditUndoItem, XAbstractUndoItem)

static XVtable* XQDocEditUndoItem_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQDocEditUndoItem)
    XVTABLE_INHERIT_XCLASS(XAbstractUndoItem);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractUndoItem_Undo, xq_docEditItem_undo);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractUndoItem_Redo, xq_docEditItem_redo);
    return XVTABLE_DEFAULT;
}

static XQDocEditUndoItem* xq_docEditItem_create(XTextDocument* doc)
{
    XQDocEditUndoItem* self = (XQDocEditUndoItem*)XMemory_malloc(
        sizeof(*self), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XQDocEditUndoItem);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, true);
    self->m_doc = doc;
    return self;
}

/**
 * @brief [undo 递归闸] 自定义条目在 undo()/redo() 里改文档：循环期间
 *        撤销记录必须关闭（Qt qtextdocument_p.cpp:852-856
 *        `undoEnabled = false;` … 末 `undoEnabled = true;`）。
 * @details 不设闸的两种真故障：
 *          ① undo 侧：条目 undo() 的编辑再压一层快照（循环结束后
 *             m_undoTop 被强制回 first ⇒ 该快照字符串泄漏，且重做侧被
 *             嵌套 xtd_clearRedoStacks 清空后条目又被重新压回 ⇒ 两侧
 *             状态不自洽）；
 *          ② redo 侧：条目 redo() 的编辑触发 xtd_saveSnapshot →
 *             xtd_clearRedoStacks **释放仍在 redo() 执行帧内的条目**
 *             （UAF），随后 xtd_redoApplySlot 又把悬垂指针压回撤销栈。
 *          设闸后：嵌套编辑不压栈/不清栈，条目仍在重做槽上安全执行，
 *          redo 完成后撤销侧只回到 2 槽（base 快照 + 条目），redo 清空。
 *          Qt 探针：同结构下 entry undo() 里 insertText 不产生新 undo
 *          步、redo 后 availableUndoSteps 为 2。
 */
XQ_TEST(XTextDocument, undoRedoGateBlocksNestedItemEdits)
{
    XTextDocument* doc = XTextDocument_create();
    XQDocEditUndoItem* item;
    char* plain;

    XQ_REQUIRE(doc != NULL);
    /* setPlainText 会按 Qt 语义复位撤销历史 ⇒ 用「空文档 + 首编辑」造
     * 基线快照（appendText 的 EditBeforeChange 压 1 步）。 */
    XTextDocument_setPlainText(doc, "");
    XTextDocument_appendText(doc, "base", NULL);
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);

    item = xq_docEditItem_create(doc);
    XQ_REQUIRE(item != NULL);
    XTextDocument_appendUndoItem(doc, (XAbstractUndoItem*)item);
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 2);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 1);

    /* ---- undo：条目 undo() 内 appendText("U") 改文档 ---- */
    XTextDocument_undo(doc);
    XQ_EQ_I64(item->m_undoCalls, 1);
    /* 嵌套编辑不得压新快照（只剩 base 快照那 1 槽）。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
    /* 条目安全落到重做侧（未被执行帧内的清重做释放）；步数按 Qt 保守
     * 口径 qMax(size-undoState-1,0)（qtextdocument_p.h:186）——undo 一步
     * 后恰为 0，isRedoAvailable() 仍 true（Qt 同款怪癖）。 */
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 0);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 0);
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strstr(plain, "baseU") != NULL,
                 "条目 undo() 内编辑应生效（实得 [%s]）", plain);
    XFree_System(plain);

    /* ---- redo：条目 redo() 内 appendText("R") 再改文档 ---- */
    XTextDocument_redo(doc);
    XQ_EQ_I64(item->m_redoCalls, 1);
    /* 撤销侧 2 槽（base 快照 + 回压的条目）；嵌套编辑不得长出第 3 槽。 */
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 2);
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 0);
    XQ_EQ_I64(XTextDocument_undoItemCount(doc), 1);
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_CHECK_MSG(strstr(plain, "baseUR") != NULL,
                 "条目 redo() 内编辑应生效（实得 [%s]）", plain);
    XFree_System(plain);

    XClassDelete((XClass*)doc);
}

/* ==================== [text-document 2026-11-29] setHtml 子项 / 信号形状 ==================== */

/** @brief 首块第 fi 个片段（越界返回 NULL）。 */
static const XTDFragment* xtd_frag(XTextDocument* doc, int bi, int fi)
{
    const XTDBlock* blk = XTextDocument_findBlockByNumber(doc, bi);
    if (!blk || fi < 0 || fi >= (int)blk->fragmentCount) return NULL;
    return &blk->fragments[fi];
}

/** @brief 新建 w×h 的 ARGB32 画布并填底色（图片资源锁用）。 */
static XImage* xtd_testCanvas(int w, int h, uint32_t fill)
{
    XImage* img = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!img) return NULL;
    if (!XImage_reinit_ex(img, w, h, XImageFormat_ARGB32_Premultiplied)) {
        XClassDelete((XClass*)img);
        return NULL;
    }
    XImage_fill(img, fill);
    return img;
}

/**
 * @brief [W5-②] `<img src alt title>`：src 查资源表建**图片片段**，alt/title
 *        落到片段，正文占 U+FFFC。
 * @details Qt：`QTextHtmlImporter` 的 Html_img 分支建 image 片段
 *          （name=src、ImageAltText/ImageTitle，qtextdocumentfragment.cpp:
 *          1070-1092）；像素在**布局期**由 resource provider 解析
 *          （本机 Qt 6.8.0 探针：未 addResource 时 resource() 为空但片段
 *          name 仍是 src）。本层在导入期查 `XTextDocument_resource`
 *          （Markdown 导入同款），命中即有像素片段。
 *          锁：注册 10×20 图片 → setHtml `<img src="pic.png" alt="AL"
 *          title="TI">` ⇒ 片段是图片、imageName="pic.png"、alt="AL"、
 *          title="TI"、characterCount==4（a + 图片 + b + 块分隔符）。
 */
XQ_TEST(XTextDocument, htmlImageFragment)
{
    XTextDocument* doc = XTextDocument_create();
    XImage* img;
    const XTDFragment* f;
    char* plain;

    XQ_REQUIRE(doc != NULL);
    img = xtd_testCanvas(10, 20, 0xFFFF0000u);
    XQ_REQUIRE(img != NULL);
    XTextDocument_addResource(doc, (int)XTDResourceType_ImageResource,
                              "pic.png", img);
    XClassDelete((XClass*)img);

    XTextDocument_setHtml(
        doc, "<p>a<img src=\"pic.png\" alt=\"AL\" title=\"TI\">b</p>");
    f = xtd_frag(doc, 0, 1);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->image != NULL, "img 应建图片片段");
    XQ_EQ_STR(XTextDocument_fragmentImageName(doc, 0, 1), "pic.png");
    XQ_EQ_STR(XTextDocument_fragmentImageAltText(doc, 0, 1), "AL");
    XQ_EQ_STR(XTextDocument_fragmentImageTitle(doc, 0, 1), "TI");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 4); /* a + 图片 + b + 分隔符 */

    /* 无像素资源 ⇒ 不建图片片段（alt 文本占位，Qt 的 name-only 片段本层
     * 承载不了——XTDFragment.image==NULL 即非图片片段，登记为子集边界）。 */
    XTextDocument_setHtml(doc, "<img src=\"missing.png\" alt=\"MX\">");
    f = xtd_frag(doc, 0, 0);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->image == NULL, "无像素资源不得造图片片段");
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "MX");
    XFree_System(plain);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [W5-②] `<hr>`：独立空块 + 水平线块位；块数与纯文本口径同 Qt。
 * @details 本机 Qt 6.8.0 探针 probe1：`<p>a</p><hr><p>b</p>` ⇒ 3 块
 *          （a / 空 / b）、块格式 BlockTrailingHorizontalRulerWidth=true、
 *          toPlainText "a\n\nb"。本层以 XTDBlock.isHorizontalRule 承载。
 *          **残余**：布局画线在 XTextDocumentLayout.c（非本波文件）。
 */
XQ_TEST(XTextDocument, htmlHorizontalRule)
{
    XTextDocument* doc = XTextDocument_create();
    char* plain;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setHtml(doc, "<p>a</p><hr><p>b</p>");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 3);
    XQ_CHECK_MSG(XTextDocument_blockIsHorizontalRule(doc, 1),
                 "中间块应是水平线块");
    XQ_CHECK(!XTextDocument_blockIsHorizontalRule(doc, 0));
    XQ_CHECK(!XTextDocument_blockIsHorizontalRule(doc, 2));
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "a\n\nb");
    XFree_System(plain);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [W5-②] `<script>`/`<style>` 整段跳过（正文不含其内容）。
 * @details Qt：两者 displayMode=DisplayNone（qtexthtmlparser.cpp:395-399），
 *          本机 Qt 6.8.0 探针 probe1 SCRIPT_STYLE_PLAIN ⇒ "ok"、1 块。
 *          **残余登记**：Qt 还把 `<style>` 内容当 author 样式表参与级联
 *          （:632-639），本层不做（样式表内容不参与级联）。
 */
XQ_TEST(XTextDocument, htmlScriptStyleSkipped)
{
    XTextDocument* doc = XTextDocument_create();
    char* plain;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setHtml(
        doc,
        "<style>p{color:red}</style><script>var x=1;</script><p>ok</p>");
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "ok");
    XFree_System(plain);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [SP-04b 2026-12-05] `<style>` 块当 author 样式表参与级联
 *        （矩阵 L4093/L4311 leftover G）。
 * @details Qt：`</style>` 处把整块文本交给 QCss::Parser、`origin =
 *          StyleSheetOrigin_Author` 后追加进 `inlineStyleSheets`
 *          （qtexthtmlparser.cpp:632-639），`declarationsForNode` 把它与
 *          defaultStyleSheet（UserAgent）一起交给选择器
 *          （:2228-2241）；权重 `origin*0x100000 + specificity*0x100 +
 *          rule.order`（qcssparser.cpp:2177-2179）⇒ **作者样式压过缺省
 *          样式表**（即使后者特异性更高）、**内联 style 又压过作者样式**。
 *          期望值逐条取本机 Qt 6.8.0 offscreen 探针（/tmp/sp04b/probe12.cpp
 *          /probe13.cpp/probe8.cpp）。
 */
XQ_TEST(XTextDocument, htmlStyleBlockAuthorSheet)
{
    XTextDocument* doc = XTextDocument_create();
    XTDCharFormat f;
    XQ_REQUIRE(doc != NULL);

    /* ① 单块命中 tag 选择器。 */
    XTextDocument_setHtml(doc, "<style>p{color:#ff0000}</style><p>ok</p>");
    XMemset(&f, 0, sizeof(f));
    XTextDocument_charFormatAt(doc, 0, &f);
    XQ_CHECK_MSG(f.fgColor == 0xFFFF0000u,
                 "<style>p{color:red} 应命中 <p>（实得 0x%08X）", f.fgColor);
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);

    /* ② 只对其后的元素生效（probe13：`<p>x</p><style>…</style><p>y</p>`
     * ⇒ x 黑、y 红）。 */
    XTextDocument_setHtml(
        doc, "<p>x</p><style>p{color:#ff0000}</style><p>y</p>");
    XTextDocument_charFormatAt(doc, 0, &f);
    XQ_CHECK_MSG(f.fgColor != 0xFFFF0000u,
                 "style 之前的 <p> 不得被命中（实得 0x%08X）", f.fgColor);
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);
    XTextDocument_charFormatAt(doc, 2, &f);
    XQ_CHECK_MSG(f.fgColor == 0xFFFF0000u,
                 "style 之后的 <p> 应命中（实得 0x%08X）", f.fgColor);
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);

    /* ③ class 选择器。 */
    XTextDocument_setHtml(
        doc, "<style>.c{color:#0000ff}</style><p class=\"c\">q</p><p>z</p>");
    XTextDocument_charFormatAt(doc, 0, &f);
    XQ_CHECK_MSG(f.fgColor == 0xFF0000FFu,
                 ".c 应命中 class=c 的 <p>（实得 0x%08X）", f.fgColor);
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);

    /* ④ 作者样式压过缺省样式表（probe12「default id vs author tag」：
     * 即使缺省样式表是 #id（特异性更高），author 的 p 仍胜）。 */
    XTextDocument_setDefaultStyleSheet(doc, "#i{color:#00ff00}");
    XTextDocument_setHtml(
        doc, "<style>p{color:#ff0000}</style><p id=\"i\">x</p>");
    XTextDocument_charFormatAt(doc, 0, &f);
    XQ_CHECK_MSG(f.fgColor == 0xFFFF0000u,
                 "作者样式应压过缺省样式表（实得 0x%08X）", f.fgColor);
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);

    /* ⑤ 内联 style 压过作者样式（probe12「inline vs author」）。 */
    XTextDocument_setDefaultStyleSheet(doc, "");
    XTextDocument_setHtml(
        doc, "<style>p{color:#ff0000}</style><p style=\"color:#0000ff\">x</p>");
    XTextDocument_charFormatAt(doc, 0, &f);
    XQ_CHECK_MSG(f.fgColor == 0xFF0000FFu,
                 "内联 style 应压过作者样式（实得 0x%08X）", f.fgColor);
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);

    /* ⑥ 同来源同特异性后者胜（probe8「1 sheet two rules」⇒ 绿）。 */
    XTextDocument_setHtml(
        doc,
        "<style>p{color:#ff0000}p{color:#00ff00}</style><p>x</p>");
    XTextDocument_charFormatAt(doc, 0, &f);
    XQ_CHECK_MSG(f.fgColor == 0xFF00FF00u,
                 "同块后者胜（实得 0x%08X）", f.fgColor);
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);

    /* ⑦ 两个 <style> 块同权重：**靠前的块胜**（probe12「2 sheets red,
     * green ⇒ 红」——Qt QMultiMap 同键反向遍历 ⇒ 先入者最后应用）。 */
    XTextDocument_setHtml(
        doc,
        "<style>p{color:#ff0000}</style><style>p{color:#00ff00}</style>"
        "<p>x</p>");
    XTextDocument_charFormatAt(doc, 0, &f);
    XQ_CHECK_MSG(f.fgColor == 0xFFFF0000u,
                 "同权重两块时靠前块胜（实得 0x%08X）", f.fgColor);
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);

    /* ⑧ 块级对齐与可继承属性同路（probe12「align」/「class bold」）。 */
    XTextDocument_setHtml(
        doc, "<style>p{text-align:center} .c{font-weight:bold}</style>"
             "<p class=\"c\">x</p>");
    XQ_CHECK_MSG((doc->m_blocks[0].alignment & (int)XTDAlignment_HCenter) != 0,
                 "style text-align:center 应落块对齐（实得 %d）",
                 doc->m_blocks[0].alignment);
    XTextDocument_charFormatAt(doc, 0, &f);
    XQ_CHECK_MSG(f.bold != 0, ".c{font-weight:bold} 应命中 class=c");
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);

    /* ⑨ script 仍整段丢弃（不进级联、不进正文）。 */
    XTextDocument_setHtml(
        doc, "<script>p{color:#ff0000}</script><p>ok</p>");
    XTextDocument_charFormatAt(doc, 0, &f);
    XQ_CHECK_MSG(f.fgColor != 0xFFFF0000u,
                 "<script> 内容不得参与级联（实得 0x%08X）", f.fgColor);
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);

    /* ⑩ [复核 2026-12-06 根修] 空 `<style></style>` 不占来源/缓冲槽：
     * 12 个空块 + 1 个有效块曾被写成 styleBufs[8+] 栈越界、收尾
     * `free(): invalid pointer`（probe selfcheck2 abort）。空块与有效块
     * 索引必须对齐——本例首块有效色红应胜。 */
    XTextDocument_setHtml(
        doc,
        "<style></style><style></style><style></style><style></style>"
        "<style></style><style></style><style></style><style></style>"
        "<style></style><style></style><style></style><style></style>"
        "<style>p{color:#ff0000}</style><p>x</p>");
    XTextDocument_charFormatAt(doc, 0, &f);
    XQ_CHECK_MSG(f.fgColor == 0xFFFF0000u,
                 "12 个空 style 块后有效块仍应命中（实得 0x%08X）",
                 f.fgColor);
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);

    /* ⑪ 来源数上限 8：第 9 个非空块整块忽略（记日志），不得越界、
     * 也不得覆盖前面来源；首块红仍胜。 */
    XTextDocument_setHtml(
        doc,
        "<style>p{color:#ff0000}</style><style>p{color:#00ff00}</style>"
        "<style>p{color:#ff0000}</style><style>p{color:#00ff00}</style>"
        "<style>p{color:#ff0000}</style><style>p{color:#00ff00}</style>"
        "<style>p{color:#ff0000}</style><style>p{color:#00ff00}</style>"
        "<style>p{color:#0000ff}</style><p>x</p>");
    XTextDocument_charFormatAt(doc, 0, &f);
    XQ_CHECK_MSG(f.fgColor == 0xFFFF0000u,
                 "第 9 个 style 块应被忽略（实得 0x%08X）", f.fgColor);
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [W5-②] 实体表 = Qt 6.8.3 全表（250 条）+ 任意码点数字引用 +
 *        注释 `<!-- … -->` 整段跳过。
 * @details Qt 表 qtexthtmlparser.cpp:28-289；数字引用 `QChar::fromUcs4`
 *          （:768-793，含 0x80..0x9F 的 windows-1252 映射）。本机 Qt 6.8.0
 *          探针 probe1 ENT 实测：`A&#20013;B&#x4E2D;C&hearts;D&mdash;E`
 *          ⇒ "A中B中C♥D—E"。
 */
XQ_TEST(XTextDocument, htmlEntitiesAndComments)
{
    XTextDocument* doc = XTextDocument_create();
    char* plain;

    XQ_REQUIRE(doc != NULL);
    XTextDocument_setHtml(doc,
                          "A&#20013;B&#x4E2D;C&hearts;D&mdash;E&unknown;F"
                          "<!-- c<o>m -->G");
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "A中B中C♥D—E&unknown;FG");
    XFree_System(plain);

    /* XML 五预定义 + nbsp（**大小写各一份**）：Qt 表里
     * `AMP/LT/GT/QUOT` 与小写四兄弟是**十进制码点**项（258 条表的 8 条），
     * 漏收时 `&lt;`/`&amp;` 会整串透传（XTextEdit 的 setText 富分支
     * 即在此翻红）；本锁钉住 8 条全覆盖 + 大小写敏感。 */
    XTextDocument_setHtml(doc, "x&lt;y&gt;z&amp;w&quot;q&apos;r&nbsp;s");
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "x<y>z&w\"q'r s");
    XFree_System(plain);
    XTextDocument_setHtml(doc, "&LT;&GT;&AMP;&QUOT;");
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "<>&\"");
    XFree_System(plain);
    /* 大小写敏感：`&Lt;` 不在表里 ⇒ 字面透传（Qt 同：实体名查表精确匹配）。 */
    XTextDocument_setHtml(doc, "&Lt;");
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "&Lt;");
    XFree_System(plain);

    /* 注释里的 `<`/`>` 不得提前结束（跳到 `-->`）：正文只剩 "ab"。 */
    XTextDocument_setHtml(doc, "a<!-- <p>x</p> -->b");
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "ab");
    XFree_System(plain);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [W5-②] 内联标签补齐：code/tt/kbd/samp 等宽、var/cite 斜体、
 *        big/small 相对字号、q/nobr 无格式。
 * @details 本机 Qt 6.8.0 探针 probe1 INLINE 段（9pt 基线）：
 *          code/tt/kbd/samp ⇒ family="monospace"；var/cite ⇒ italic；
 *          big ⇒ 10.8pt（×1.2）、small ⇒ 7.2pt（×0.8）；q/nobr ⇒ 无变化。
 */
XQ_TEST(XTextDocument, htmlInlineSemanticTags)
{
    XTextDocument* doc = XTextDocument_create();
    const XTDFragment* f;
    int basePt;
    int bigPt;
    char* plain;

    XQ_REQUIRE(doc != NULL);
    /* code ⇒ monospace 字族。 */
    XTextDocument_setHtml(doc, "<p>x<code>y</code>z</p>");
    f = xtd_frag(doc, 0, 1);
    XQ_REQUIRE(f != NULL);
    XQ_REQUIRE(f->fmt.fontFamily != NULL);
    XQ_EQ_STR(XString_toUtf8(f->fmt.fontFamily), "monospace");
    /* 闭合回收：z 回到无字族。 */
    f = xtd_frag(doc, 0, 2);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.fontFamily == NULL, "code 的字族应随闭合回收");

    /* var/cite ⇒ 斜体。两段**同为斜体且相邻 ⇒ 合并成一个片段**（片段按
     * 字符格式归并，与 Qt QTextDocumentPrivate 的 fragment 合并同口径）：
     * 块内共 2 个片段（"x" 常规 + "yz" 斜体）。 */
    XTextDocument_setHtml(doc, "<p>x<var>y</var><cite>z</cite></p>");
    f = xtd_frag(doc, 0, 1);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG(f->fmt.italic, "var 应是斜体");
    XQ_EQ_STR(XString_toUtf8(f->text), "yz"); /* var+cite 合并成一段。 */
    XQ_CHECK_MSG(xtd_frag(doc, 0, 2) == NULL,
                 "var/cite 同为斜体应合并为单片段（不应有第 3 段）");

    /* big/small 相对字号（缺省 10pt 基线 ⇒ big > base > small）。 */
    XTextDocument_setHtml(doc, "<p>a<big>B</big><small>c</small></p>");
    f = xtd_frag(doc, 0, 0);
    XQ_REQUIRE(f != NULL);
    basePt = (int)f->fmt.fontPointSize;
    f = xtd_frag(doc, 0, 1);
    XQ_REQUIRE(f != NULL);
    bigPt = (int)f->fmt.fontPointSize;
    XQ_CHECK_MSG(bigPt > 0, "big 应落具体字号（实得 %d）", bigPt);
    f = xtd_frag(doc, 0, 2);
    XQ_REQUIRE(f != NULL);
    XQ_CHECK_MSG((int)f->fmt.fontPointSize > 0 &&
                     (int)f->fmt.fontPointSize < bigPt,
                 "small 应小于 big（big=%d small=%d）", bigPt,
                 (int)f->fmt.fontPointSize);
    if (basePt > 0) XQ_CHECK(bigPt > basePt);

    /* q/nobr：无格式（Qt 探针同：q 不加引号、nobr 只改空白模式）。 */
    XTextDocument_setHtml(doc, "<p>x<q>y</q><nobr>z</nobr></p>");
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "xyz");
    XFree_System(plain);

    XClassDelete((XClass*)doc);
}

/**
 * @brief [W5-③] setHtml 内部装载路径的信号形状：**单条**
 *        `contentsChange(0, 旧字符数, 新字符数)`；`blockCountChanged` 只在
 *        块数真变化时发（Qt finishEdit 同口径，qtextdocument_p.cpp:1210-1216）。
 * @details 任务书口径（本波定案）：内部装载合并成一条。Qt 原生发两条
 *          （clear 的 (0,旧,0) + 导入编辑块的 (0,0,新)，本机 Qt 6.8.0
 *          探针 probe1 SETHTML_CC 实测）——合并后区间覆盖同一范围，
 *          消费端（XTextEdit/XPlainTextEdit 只做重排/脏标记）不受影响。
 *          **块数不变时没有 blockCountChanged**（Qt 的发射点用
 *          `if (blocks.count() != lastBlockCount)` 门控）⇒ 本锁分两段：
 *          ① 1 块 → 1 块：2 条事件（cc + contentsChanged）；
 *          ② 1 块 → 2 块：3 条事件（cc + contentsChanged + BCC(2)）。
 */
XQ_TEST(XTextDocument, htmlSingleContentsChange)
{
    XTextDocument* doc = XTextDocument_create();
    char* plain;

    XQ_REQUIRE(doc != NULL);
    xtd_connectContentSignals(doc);

    /* ① 旧内容 6 字符（"hello"+分隔符）⇒ 新内容 3 字符（"ab"+分隔符），
     *    块数 1→1 ⇒ **不发 blockCountChanged**。 */
    XTextDocument_setPlainText(doc, "hello");
    xtd_resetEvents();
    XTextDocument_setHtml(doc, "<p>ab</p>");
    XQ_EQ_I64(s_eventN, 2); /* contentsChange + contentsChanged */
    xtd_expectCC(0, 0, 6, 3, "setHtml 合并单条 contentsChange");
    XQ_CHECK_MSG(s_events[1].kind == 1, "第 2 条应是 contentsChanged");

    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "ab");
    XFree_System(plain);

    /* ② 3 字符（"ab"+分隔符）⇒ 6 字符（"ab"+"cd"+2 分隔符），块数 1→2
     *    ⇒ 一条 cc(0,3,6) + contentsChanged + blockCountChanged(2)。 */
    xtd_resetEvents();
    XTextDocument_setHtml(doc, "<p>ab</p><p>cd</p>");
    XQ_EQ_I64(s_eventN, 3);
    xtd_expectCC(0, 0, 3, 6, "setHtml 块数变化时的合并 contentsChange");
    XQ_CHECK_MSG(s_events[1].kind == 1, "第 2 条应是 contentsChanged");
    XQ_CHECK_MSG(s_events[2].kind == 2 && s_events[2].count == 2,
                 "第 3 条应是 blockCountChanged(2)（实得 kind=%d count=%d）",
                 s_events[2].kind, s_events[2].count);
    plain = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "ab\ncd");
    XFree_System(plain);

    XClassDelete((XClass*)doc);
}

#endif /* XTEXTDOCUMENT_ON */
