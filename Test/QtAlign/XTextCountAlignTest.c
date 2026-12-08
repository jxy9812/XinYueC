/**
 * @file       XTextCountAlignTest.c
 * @brief      XTextDocument::characterCount（UTF-16 码元）× XTextBrowser
 *             历史查询（相对下标 + documentTitle）与 Qt 6.8 的对齐契约测试。
 * @details    对齐依据（Qt 6.8.3 原文 + 本机 Qt 6.8.0 offscreen 探针）：
 *             - `QTextDocument::characterCount()` 返回
 *               `QTextDocumentPrivate::length()`（qtextdocument.cpp:925-930、
 *               qtextdocument_p.h:190）⇒ 各块 `QTextBlock::length()` 之和，
 *               文本按 **UTF-16 码元**计（BMP 1、代理对 2），图片 = 1 个
 *               ObjectReplacementCharacter（U+FFFC），每块 +1 个块分隔符。
 *               探针逐值：空 1、"abc" 4、"a\nb" 4、"a\n" 3、"\n" 2、
 *               "a\n\nb" 5、"中文" 3、"a中文b" 5、"😀" 3、"a😀b" 5、
 *               "中文\n中文" 6、`a`+image+`b` 4、仅 image 2、
 *               characterAt(1)=U+FFFC。
 *             - 位置空间**未被本口径改变**：XTextCursor/区间编辑/
 *               contentsChange 仍用 UTF-8 字节 + 每块分隔符，由
 *               `XTextDocument_characterCountBytes` 承载（内部调用点已
 *               逐处切换；本文件以信号与 insertTextAt 锁定该分界）。
 *             - `QTextBrowser::historyUrl(i)`/`historyTitle(i)` 的 i 是
 *               **相对当前条目的偏移**，不是历史绝对下标：Qt 6.8
 *               qtextbrowser.cpp:69-81 的 QTextBrowserPrivate::history(i)
 *               （i<=0 取 stack[size+i-1]，i>0 取 forwardStack[size-i]）
 *               + :1220-1245 的公开入口。**任务书「0 为最早条目」的绝对
 *               索引表述与 Qt 6.8 实装/探针冲突，按 Qt 实现并在此登记**。
 *               探针（三个本地 HTML：OneTitle / 无 title / ThreeTitle）：
 *               第三次导航后 i=0/-1/-2 ⇒ 第三/第二/第一文件，i=1 与 i=-3
 *               为空；后退一步后 i=0/-1/+1 ⇒ 第二/第一/第三文件。
 *             - `historyTitle(i)` 返回 HistoryItem.title
 *               （qtextbrowser.cpp:1240-1245），条目标题在导航时取
 *               `documentTitle()`（qtextbrowser.cpp:832-836），即文档
 *               `<title>`（DocumentTitle meta，qtextdocumentfragment.cpp:
 *               519-525）；**无 title 返回空串、不回退 URL**（探针同值）。
 *             - 标题**离场刷新**：backward 先 createHistoryEntry 入 forward
 *               侧（:915-925）、forward 先刷新 stack.top（:934-947）、
 *               home = setSource(home)（:957-962，新导航压栈并清 forward）。
 *               探针 /tmp/qt_tc_probe/probe6：A→B 后改当前标题 TitleB2 ⇒
 *               backward 后 historyTitle(+1)=TitleB2、forward 后
 *               historyTitle(0)=TitleB2；A→B→C 后 home ⇒ back=3、fwd=0、
 *               url(-1)=C、url(+1) 空。本文件在
 *               historyRelativeIndexAndTitle 内逐项锁定。
 *             - `<title>` 是 DisplayNone 节点：只写 DocumentTitle、**不进
 *               正文**（探针 title-plain ⇒ plain "b"、count 2；title-only
 *               ⇒ plain ""、count 1）。
 * @note       C99；--leak-tolerance=0 由运行器统一执行，本文件所有
 *             XTextDocument/XTextBrowser 走 XClassDelete 释放，
 *             临时文件用 XDeviceFile 删除。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XTEXTDOCUMENT_ON

#include "XTextDocument.h"
#include "XTextEdit.h"
#include "XTextBrowser.h"
#include "XClass.h"
#include "XMemory.h"
#include "XString.h"
#include "XStringUtils.h"
#include "XImage.h"
#include "XObject.h"
#include "XVarList.h"
#if XDEVICE_ON && XDEVICE_FILE_ON
#include "XDeviceFile.h"
#include "XIODevice.h"
#endif

#include <stdio.h>
#include <string.h>

/* ==================== contentsChange 捕获（位置空间锁定） ==================== */

#define XTCC_EVENT_MAX 16
typedef struct XtccEvent
{
    int from;
    int removed;
    int added;
} XtccEvent;

static XtccEvent s_xtccEvents[XTCC_EVENT_MAX];
static int s_xtccEventN;

static void xtcc_resetEvents(void) { s_xtccEventN = 0; }

static void xtcc_slotCC(XObject* receiver, XVarList* args)
{
    XtccEvent* ev;
    (void)receiver;
    if (s_xtccEventN >= XTCC_EVENT_MAX) return;
    ev = &s_xtccEvents[s_xtccEventN++];
    XVarList_args_3(args, int, from, int, removed, int, added);
    ev->from = from;
    ev->removed = removed;
    ev->added = added;
}

static void xtcc_connect(XTextDocument* doc)
{
    xtcc_resetEvents();
    XObject_connect((XObject*)doc,
                    (size_t)XTextDocument_contentsChange_signal(doc, 0, 0, 0),
                    (XObject*)doc, xtcc_slotCC, XConnectionType_Direct);
}

/** @brief 堆 toPlainText 的借用副本（用完 XFree_System）。 */
static char* xtcc_plain(const XTextDocument* doc)
{
    return XTextDocument_toPlainText(doc);
}

/* ==================== ① ASCII / 块分隔符 / 空文档 ==================== */

XQ_TEST(XTextCount, characterCountAsciiAndBlocks)
{
    XTextDocument* doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);

    /* Qt 探针：空文档 = 1（只有一个块分隔符 U+2029）。 */
    XQ_EQ_I64(XTextDocument_characterCount(doc), 1);

    XTextDocument_setPlainText(doc, "abc");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 4); /* 3 + 1 */

    XTextDocument_setPlainText(doc, "a\nb");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 4); /* 2 块：1+2 文本 + 2 */

    XTextDocument_setPlainText(doc, "a\n");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    XQ_EQ_I64(XTextDocument_characterCount(doc), 3); /* 尾随空块仍占分隔符 */

    XTextDocument_setPlainText(doc, "\n");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 2); /* 两个空块 */

    XTextDocument_setPlainText(doc, "a\n\nb");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 3);
    XQ_EQ_I64(XTextDocument_characterCount(doc), 5); /* 2 + 1 + 2 */

    XTextDocument_setPlainText(doc, "");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 1);

    XClassDelete((XClass*)doc);
}

/* ==================== ② UTF-16 码元（中文 / 代理对） ==================== */

XQ_TEST(XTextCount, characterCountUtf16Units)
{
    XTextDocument* doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);

    /* BMP 中文：2 个码点 = 2 码元（**不是** UTF-8 的 6 字节）。 */
    XTextDocument_setPlainText(doc, "中文");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 3);      /* 2 + 1 */
    XQ_EQ_I64(XTextDocument_characterCountBytes(doc), 7); /* 6 + 1 */

    XTextDocument_setPlainText(doc, "a中文b");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 5);      /* 4 + 1 */
    XQ_EQ_I64(XTextDocument_characterCountBytes(doc), 9); /* 8 + 1 */

    /* U+1F600（4 字节 UTF-8）⇒ UTF-16 代理对 2 码元。探针 "😀" 3。 */
    XTextDocument_setPlainText(doc, "\xF0\x9F\x98\x80");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 3);      /* 2 + 1 */
    XQ_EQ_I64(XTextDocument_characterCountBytes(doc), 5); /* 4 + 1 */

    XTextDocument_setPlainText(doc, "a\xF0\x9F\x98\x80" "b");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 5);      /* 4 + 1 */
    XQ_EQ_I64(XTextDocument_characterCountBytes(doc), 7); /* 6 + 1 */

    XTextDocument_setPlainText(doc, "中文\n中文");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 6);      /* 2 块：2+1 + 2+1 */
    XQ_EQ_I64(XTextDocument_characterCountBytes(doc), 14);/* 2 块：6+1 + 6+1 */

    /* NULL 文档：0（与既有契约一致）。 */
    XQ_EQ_I64(XTextDocument_characterCount(NULL), 0);
    XQ_EQ_I64(XTextDocument_characterCountBytes(NULL), 0);

    XClassDelete((XClass*)doc);
}

/* ==================== ③ 图片占位符（U+FFFC = 1） ==================== */

XQ_TEST(XTextCount, characterCountImageObject)
{
    XTextDocument* doc = XTextDocument_create();
    XImage img;
    char* plain;
    XQ_REQUIRE(doc != NULL);

    XImage_init_ex(&img, 10, 10, XImageFormat_ARGB32);
    XImage_fill(&img, 0xFFFF0000u);

    /* `a` + image + `b`：探针 count=4（3 字符位 + 块分隔符）、
     * toPlainText="a\uFFFCb"。 */
    XQ_EQ_I64(XTextDocument_addFragment(doc, 0, "a", NULL), 0);
    XQ_CHECK(XTextDocument_insertImage(doc, &img) >= 0);
    XQ_CHECK(XTextDocument_addFragment(doc, 0, "b", NULL) >= 0);
    XQ_EQ_I64(XTextDocument_characterCount(doc), 4);
    /* 位置空间口径：图片 text 为空 ⇒ 不占字节位（2 文本字节 + 分隔符）。 */
    XQ_EQ_I64(XTextDocument_characterCountBytes(doc), 3);

    /* 图片片段在公开导出里占一个 U+FFFC（Qt 探针同值："a\uFFFCb"；
     * insertImage 写 QChar::ObjectReplacementCharacter，
     * qtextcursor.cpp:2301-2310）。位置空间不受影响：
     * characterCountBytes 仍按片段文本字节计（图片不占字节位）。 */
    plain = xtcc_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "a\xEF\xBF\xBC" "b");
    XFree_System(plain);

    /* 仅图片：探针 count=2（U+FFFC + 块分隔符）。 */
    XTextDocument_setPlainText(doc, "");
    XQ_CHECK(XTextDocument_insertImage(doc, &img) >= 0);
    XQ_EQ_I64(XTextDocument_characterCount(doc), 2);
    XQ_EQ_I64(XTextDocument_characterCountBytes(doc), 1);
    plain = xtcc_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "\xEF\xBF\xBC");
    XFree_System(plain);

    XClassDeinit((XClass*)&img);
    XClassDelete((XClass*)doc);
}

/* ==================== ④ 位置空间不被口径改变（字节 + 分隔符） ==================== */

XQ_TEST(XTextCount, positionSpaceStaysByteBased)
{
    XTextDocument* doc = XTextDocument_create();
    char* plain;
    XQ_REQUIRE(doc != NULL);
    xtcc_connect(doc);

    /* setPlainText("中文")：clear 段 (0, 旧字节长 1, 0) + 装入段
     * (0, 0, 新字节长 7)——contentsChange 区间仍是字节位置空间（Qt 的
     * 同一调用为 (0,1,0)+(0,0,3)；本库内部路径按任务边界保持不变）。 */
    XTextDocument_setPlainText(doc, "中文");
    XQ_EQ_I64(s_xtccEventN, 2);
    XQ_EQ_I64(s_xtccEvents[0].from, 0);
    XQ_EQ_I64(s_xtccEvents[0].removed, 1);
    XQ_EQ_I64(s_xtccEvents[0].added, 0);
    XQ_EQ_I64(s_xtccEvents[1].from, 0);
    XQ_EQ_I64(s_xtccEvents[1].removed, 0);
    XQ_EQ_I64(s_xtccEvents[1].added, 7); /* 6 字节 + 1 分隔符。 */

    /* insertTextAt 的位置是字节位置：6 = 单块 "中文" 的块尾（字节）。
     * 若误用 UTF-16 口径的 characterCount-1=2 会落在半个 UTF-8 序列里。 */
    xtcc_resetEvents();
    XQ_EQ_I64(XTextDocument_insertTextAt(doc, 6, "x"), 1);
    plain = xtcc_plain(doc);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "中文x");
    XFree_System(plain);

    /* 追加空块：精确区间 from = 旧字节长 - 1 = 7。 */
    xtcc_resetEvents();
    XTextDocument_appendBlock(doc, NULL);
    XQ_REQUIRE(s_xtccEventN >= 1);
    XQ_EQ_I64(s_xtccEvents[0].from, 7);
    XQ_EQ_I64(s_xtccEvents[0].removed, 0);
    XQ_EQ_I64(s_xtccEvents[0].added, 1);
    /* 公开计数：2 中文 + x = 3 码元 + 2 块分隔符 = 5。 */
    XQ_EQ_I64(XTextDocument_characterCount(doc), 5);

    XClassDelete((XClass*)doc);
}

/* ==================== ⑤ 文档标题解析（<title> → DocumentTitle） ==================== */

XQ_TEST(XTextCount, htmlTitleParsing)
{
    XTextDocument* doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);

    XTextDocument_setHtml(doc,
        "<html><head><title>OneTitle</title></head><body>b</body></html>");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle), "OneTitle");
    /* title 是 DisplayNone 节点：只进 meta、**不进正文**（Qt 探针同输入
     * ⇒ toPlainText "b"、characterCount 2；此前本层把 OneTitle 渲染成
     * 正文 ⇒ "OneTitleb"/10）。 */
    {
        char* plain = xtcc_plain(doc);
        XQ_REQUIRE(plain != NULL);
        XQ_EQ_STR(plain, "b");
        XFree_System(plain);
    }
    XQ_EQ_I64(XTextDocument_characterCount(doc), 2);

    /* 无 title ⇒ 空串（clear 已复位；探针同口径）。 */
    XTextDocument_setHtml(doc, "<html><head></head><body>b</body></html>");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle), "");

    /* 实体解码 + 空白原样保留（探针 "A &amp; B &lt;x&gt;" ⇒ "A & B <x>"，
     * "  One  Title  " 原样）。 */
    XTextDocument_setHtml(doc,
        "<html><head><title>A &amp; B &lt;x&gt;</title></head></html>");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle), "A & B <x>");
    XTextDocument_setHtml(doc,
        "<html><head><title>  One  Title  </title></head></html>");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle),
              "  One  Title  ");
    /* 只有 title 的文档：正文为空（单空块 ⇒ count 1；探针 title-spaces
     * count=1 plain=[]）。 */
    XQ_EQ_I64(XTextDocument_characterCount(doc), 1);
    /* NBSP 保留 U+00A0；十进制/十六进制数字引用展开（探针
     * "A&nbsp;B &#20013; &#x4E2D;" ⇒ U+0041 U+00A0 U+0042 U+0020
     * U+4E2D U+0020 U+4E2D）。 */
    XTextDocument_setHtml(doc,
        "<html><head><title>A&nbsp;B &#20013; &#x4E2D;</title></head></html>");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle),
              "A\xC2\xA0" "B \xE4\xB8\xAD \xE4\xB8\xAD");

    /* 大小写标签 + 属性 + 多个 title（最后一个生效，探针 "Second"）。 */
    XTextDocument_setHtml(doc,
        "<HTML><HEAD><TITLE CLASS=\"t\">Up</TITLE></HEAD></HTML>");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle), "Up");
    XTextDocument_setHtml(doc,
        "<html><head><title>First</title><title>Second</title></head></html>");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle), "Second");

    /* title 内嵌子标签 ⇒ 只取首个标签前的文本（探针 "a<b>c</b>" ⇒ "a"）。 */
    XTextDocument_setHtml(doc,
        "<html><head><title>a<b>c</b></title></head></html>");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle), "a");

    /* appendHtml 不修改目标文档标题（Qt 走 QTextDocumentFragment 路径）。 */
    XTextDocument_setHtml(doc,
        "<html><head><title>KeepMe</title></head></html>");
    XTextDocument_appendHtml(doc, "<title>Ignored</title>");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle), "KeepMe");

    XClassDelete((XClass*)doc);
}

/* ==================== ⑥ 浏览器历史：相对下标 + documentTitle ==================== */

#if XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON && XTEXTBROWSER_ON

#if XDEVICE_ON && XDEVICE_FILE_ON
/** @brief 写临时 HTML 文件（UTF-8 原样）；成功 true。 */
static bool xtcc_writeFile(const char* path, const char* text)
{
    XDeviceOpenOptions opts;
    XString* target;
    XFd fd;
    int err = 0;
    bool ok;
    if (!path || !text) return false;
    target = XString_create_utf8(path);
    if (!target) return false;
    XMemset(&opts, 0, sizeof(opts));
    opts.m_openMode = (uint32_t)(XIODevice_WriteOnly | XIODevice_Truncate);
    opts.m_target = target;
    fd = XDevice_open(XDeviceType_File, &opts, &err);
    XClassDelete((XClass*)target);
    if (fd == XFD_INVALID) return false;
    ok = XDevice_write(fd, text, (int64_t)XStrlen(text)) ==
         (int64_t)XStrlen(text);
    XDevice_close(fd);
    return ok;
}

static void xtcc_removeFile(const char* path)
{
    XString* target;
    if (!path) return;
    target = XString_create_utf8(path);
    if (!target) return;
    (void)XDeviceFile_removePermanent(target);
    XClassDelete((XClass*)target);
}
#endif /* XDEVICE_ON && XDEVICE_FILE_ON */

XQ_TEST(XTextCount, historyRelativeIndexAndTitle)
{
    XTextBrowser* b = XTextBrowser_create(NULL, 0);
    XQ_REQUIRE(b != NULL);

    /* 未加载源：无历史 ⇒ 两个查询都返回空串。 */
    XQ_EQ_STR(XTextBrowser_historyUrl(b, 0), "");
    XQ_EQ_STR(XTextBrowser_historyTitle(b, 0), "");

    /* setHtml 的标题同步到 documentTitle（QTextEdit 同名属性 = 文档 meta）。 */
    XTextBrowser_setHtml(b,
        "<html><head><title>DocT</title></head><body>x</body></html>");
    XQ_EQ_STR(XTextEdit_documentTitle((const XTextEdit*)b), "DocT");
    XTextBrowser_setHtml(b, "<html><head></head><body>x</body></html>");
    XQ_EQ_STR(XTextEdit_documentTitle((const XTextEdit*)b), "");

#if XDEVICE_ON && XDEVICE_FILE_ON
    {
        static const char* const kOne = "/tmp/xq_align_textcount_one.html";
        static const char* const kTwo = "/tmp/xq_align_textcount_two.html";
        static const char* const kThree = "/tmp/xq_align_textcount_three.html";
        static const char* const kRing[5] = {
            "/tmp/xq_align_textcount_ring0.html",
            "/tmp/xq_align_textcount_ring1.html",
            "/tmp/xq_align_textcount_ring2.html",
            "/tmp/xq_align_textcount_ring3.html",
            "/tmp/xq_align_textcount_ring4.html"
        };
        static const char* const kRingTitle[5] = {
            "RingT0", "RingT1", "RingT2", "RingT3", "RingT4"
        };
        static const char* const kOneBody =
            "<html><head><title>OneTitle</title></head><body>one</body></html>";
        static const char* const kTwoBody =
            "<html><head></head><body>two</body></html>";
        static const char* const kThreeBody =
            "<html><head><title>ThreeTitle</title></head><body>three</body></html>";
        bool ringWritten = true;
        char ringBody[160];
        int ri;
        for (ri = 0; ri < 5; ++ri) {
            snprintf(ringBody, sizeof(ringBody),
                     "<html><head><title>%s</title></head>"
                     "<body>r%d</body></html>",
                     kRingTitle[ri], ri);
            if (!xtcc_writeFile(kRing[ri], ringBody)) {
                ringWritten = false;
                break;
            }
        }
        if (!xtcc_writeFile(kOne, kOneBody) ||
            !xtcc_writeFile(kTwo, kTwoBody) ||
            !xtcc_writeFile(kThree, kThreeBody) || !ringWritten) {
            XQ_CHECK_MSG(false, "无法创建临时 HTML（环境限制）");
        } else {
            XTextBrowser_setSource(b, kOne);
            XTextBrowser_setSource(b, kTwo);
            XTextBrowser_setSource(b, kThree);

            /* 三条历史，当前 = 第三；相对下标 0/-1/-2 依次为第三/二/一。 */
            XQ_EQ_I64(XTextBrowser_backwardHistoryCount(b), 2);
            XQ_EQ_I64(XTextBrowser_forwardHistoryCount(b), 0);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, 0), kThree);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, -1), kTwo);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, -2), kOne);
            /* 越界（相对偏移超出 0..count-1 的窗口）⇒ 空串。 */
            XQ_EQ_STR(XTextBrowser_historyUrl(b, 1), "");
            XQ_EQ_STR(XTextBrowser_historyUrl(b, -3), "");
            XQ_EQ_STR(XTextBrowser_historyUrl(b, 99), "");

            /* 标题 = 各自文档 documentTitle()；无 title 的条目为空串
             * （Qt 探针同口径，不回退 URL）。 */
            XQ_EQ_STR(XTextBrowser_historyTitle(b, 0), "ThreeTitle");
            XQ_EQ_STR(XTextBrowser_historyTitle(b, -1), "");
            XQ_EQ_STR(XTextBrowser_historyTitle(b, -2), "OneTitle");
            XQ_EQ_STR(XTextBrowser_historyTitle(b, 1), "");
            XQ_EQ_STR(XTextBrowser_historyTitle(b, -3), "");

            /* 后退：index 语义仍是「相对当前」——0 跟随当前条目变，
             * 不是绝对下标（否则三处位移后应仍返回同一文件）。 */
            XTextBrowser_backward(b);
            XQ_EQ_STR(XTextBrowser_source(b), kTwo);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, 0), kTwo);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, -1), kOne);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, 1), kThree);
            XQ_EQ_STR(XTextBrowser_historyTitle(b, 0), "");
            XQ_EQ_STR(XTextBrowser_historyTitle(b, -1), "OneTitle");
            XQ_EQ_STR(XTextBrowser_historyTitle(b, 1), "ThreeTitle");

            XTextBrowser_forward(b);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, 0), kThree);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, -1), kTwo);
            XQ_EQ_STR(XTextBrowser_historyTitle(b, 0), "ThreeTitle");

            /* home 是**新导航**：Qt `home()` = `setSource(d->home)`
             * （qtextbrowser.cpp:957-962）——压入一条历史并清空 forward。
             * 探针（A→B→C 后 home）⇒ back=3、fwd=0、historyUrl(-1)=C、
             * historyUrl(+1) 为空。 */
            XTextBrowser_home(b);
            XQ_EQ_I64(XTextBrowser_backwardHistoryCount(b), 3);
            XQ_EQ_I64(XTextBrowser_forwardHistoryCount(b), 0);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, 0), kOne);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, -1), kThree);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, -2), kTwo);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, -3), kOne);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, 1), "");
            XQ_EQ_STR(XTextBrowser_historyTitle(b, 0), "OneTitle");
            XQ_EQ_STR(XTextBrowser_historyTitle(b, -1), "ThreeTitle");

            /* clearHistory：只保留当前条目（逻辑第 0 条）及其标题。 */
            XTextBrowser_clearHistory(b);
            XQ_EQ_I64(XTextBrowser_backwardHistoryCount(b), 0);
            XQ_EQ_I64(XTextBrowser_forwardHistoryCount(b), 0);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, 0), kOne);
            XQ_EQ_STR(XTextBrowser_historyTitle(b, 0), "OneTitle");
            XQ_EQ_STR(XTextBrowser_historyUrl(b, 1), "");

            /* 环形容量 50 的覆盖路径（URL/类型/标题三组同环）：清史后
             * 已有 1 条，再压 55 条（5 个文件循环，push i 取 kRing[i%5]）
             * ⇒ 总 56 条、最老 6 条被覆盖，保留 push6..push55。 */
            {
                int i;
                for (i = 1; i <= 55; ++i)
                    XTextBrowser_setSource(b, kRing[i % 5]);
            }
            XQ_EQ_I64(XTextBrowser_backwardHistoryCount(b), 49);
            XQ_EQ_I64(XTextBrowser_forwardHistoryCount(b), 0);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, 0), kRing[0]);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, -49), kRing[1]);
            XQ_EQ_STR(XTextBrowser_historyUrl(b, -50), "");
            /* 标题槽与 URL 槽同环：push i 的标题 = RingT(i%5)；保留段
             * push6..55 ⇒ 最老 = 6%5=1 ⇒ RingT1、当前 = 55%5=0 ⇒ RingT0。
             * 两处取值不同即证明标题环形槽没有与 URL 槽错位。 */
            XQ_EQ_STR(XTextBrowser_historyTitle(b, -49), kRingTitle[1]);
            XQ_EQ_STR(XTextBrowser_historyTitle(b, 0), kRingTitle[0]);
            XQ_EQ_STR(XTextBrowser_historyTitle(b, -50), "");
            /* 类型槽：无逐条公开查询，只能验当前条目（.html ⇒ Html）；
             * 类型与 URL/标题共用同一环形下标映射（见 xtb_history_*）。 */
            XQ_EQ_I64(XTextBrowser_sourceType(b), XTextBrowserSourceType_Html);

            /* 离场刷新：把当前文档标题改成 TwoTitle2 后 backward/forward，
             * 离开的条目按实时 documentTitle() 快照（Qt createHistoryEntry，
             * qtextbrowser.cpp:915-925 backward / :934-947 forward；
             * 探针：backward 后 historyTitle(+1)=TitleB2、forward 后
             * historyTitle(0)=TitleB2）。 */
            {
                XTextBrowser* b2 = XTextBrowser_create(NULL, 0);
                XQ_REQUIRE(b2 != NULL);
                XTextBrowser_setSource(b2, kOne);
                XTextBrowser_setSource(b2, kTwo);
                XQ_EQ_STR(XTextBrowser_historyTitle(b2, 0), "");
                XTextBrowser_setHtml(b2,
                    "<html><head><title>TwoTitle2</title></head>"
                    "<body>two2</body></html>");
                XQ_EQ_STR(XTextEdit_documentTitle((const XTextEdit*)b2),
                          "TwoTitle2");
                /* 文档标题变化不即时改历史条目（Qt 探针：setHtml 后
                 * historyTitle(0) 仍是旧标题，离场才刷新）。 */
                XQ_EQ_STR(XTextBrowser_historyTitle(b2, 0), "");
                XTextBrowser_backward(b2);
                XQ_EQ_STR(XTextBrowser_historyTitle(b2, 0), "OneTitle");
                XQ_EQ_STR(XTextBrowser_historyTitle(b2, 1), "TwoTitle2");
                XTextBrowser_forward(b2);
                XQ_EQ_STR(XTextBrowser_historyTitle(b2, 0), "TwoTitle2");
                XQ_EQ_STR(XTextBrowser_historyTitle(b2, -1), "OneTitle");
                XClassDelete((XClass*)b2);
            }
        }
        xtcc_removeFile(kOne);
        xtcc_removeFile(kTwo);
        xtcc_removeFile(kThree);
        xtcc_removeFile(kRing[0]);
        xtcc_removeFile(kRing[1]);
        xtcc_removeFile(kRing[2]);
        xtcc_removeFile(kRing[3]);
        xtcc_removeFile(kRing[4]);
    }
#endif /* XDEVICE_ON && XDEVICE_FILE_ON */

    XClassDelete((XClass*)b);
}

#endif /* XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON && XTEXTBROWSER_ON */

#endif /* XGUI_ON && XTEXTDOCUMENT_ON */
