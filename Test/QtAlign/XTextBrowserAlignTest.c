/**
 * @file       XTextBrowserAlignTest.c
 * @brief      XTextBrowser 与 Qt 6.8 QTextBrowser 的对齐契约测试。
 * @details    覆盖：
 *             - 构造默认值（qtextbrowser.cpp 的 QTextBrowserPrivate::init：
 *               只读浏览、撤销重做关闭、openLinks true、openExternalLinks
 *               false、导航历史空 ⇒ backward/forward 计数 0、
 *               sourceType 为 UnknownResource）；
 *             - setSource 的导航历史推进与 **相对下标历史查询**
 *               （Qt 6.8 qtextbrowser.cpp:1220-1244 的 historyTitle(i)/
 *               historyUrl(i)：i<0 后退历史、0 当前、i>0 前进历史）；
 *             - **sourceType 逐条记录 ResourceType**（扩展名推断 .md ⇒
 *               Markdown，其余 Html；setSource_2 显式类型；后退/前进恢复）
 *               与 loadResource 的绝对路径/searchPaths 文件读取；
 *             - **loadResource >4 MiB 大资源全量读取**（旧 4 MiB 上限偏差
 *               回归锁：4 MiB+4 KiB 文件，浏览器与文档级入口均读到完整
 *               字节；Qt QFile::readAll 无业务上限）；
 *             - backward/forward/clearHistory 与 available 信号状态；
 *             - setHtml 自动进入只读富文本预览（浏览器正文为富文本视图）；
 *             - openLinks/openExternalLinks/searchPaths 往返；
 *             - **append 的 AutoText 探测与超长 HTML 不截断**（P0-27/E1，
 *               与壳共用同一 setHtml/append 路径的浏览器侧回归）；
 *             - 父子析构。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XTextBrowser.h"
#include "XTextDocument.h"
#include "XGuiConfig.h"
#include "XTextEdit.h"
#include "XStringList.h"
#include "XWidget.h"
#include "XClass.h"
#include "XString.h"
#include "XStringUtils.h"
#include "XMemory.h"
#include "XVariant.h"
#include "XDeviceFile.h"
#include "XIODevice.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h> /* anchorClickedDecisionMatchesQt 外开分支摘 DISPLAY，避免真起 xdg-open。 */

#if XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON && XTEXTBROWSER_ON

/** @brief 取 toPlainText 堆结果的借用视图（用完 XFree_System）。 */
static char* xtb_plain(const XTextBrowser* b)
{
    XString* s = XTextEdit_toPlainText((const XTextEdit*)b);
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

/* ===== 导航/链接信号探针（同值导航、外链决策回归锁） ===== */
static int xtb_backwardSignalCalls = 0;
static int xtb_forwardSignalCalls = 0;
static int xtb_anchorSignalCalls = 0;
static char xtb_lastAnchor[256];

static void xtb_backwardSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++xtb_backwardSignalCalls;
}
static void xtb_forwardSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++xtb_forwardSignalCalls;
}
static void xtb_anchorSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    if (args) {
        XVarList_args_1(args, const char*, url);
        if (url) XStrncpy(xtb_lastAnchor, url, sizeof(xtb_lastAnchor) - 1u);
        else xtb_lastAnchor[0] = '\0';
    }
    ++xtb_anchorSignalCalls;
}

XQ_TEST(XTextBrowser, defaultsAndNavigation)
{
    XTextBrowser* b = XTextBrowser_create(NULL, 0);
    XQ_REQUIRE(b != NULL);

    /* 浏览器恒只读浏览（qtextbrowser.cpp:669 QTextBrowserPrivate::init）。 */
    XQ_CHECK(XTextEdit_isReadOnly((const XTextEdit*)b));
    XQ_CHECK(!XTextEdit_isUndoRedoEnabled((const XTextEdit*)b));
    XQ_EQ_STR(XTextBrowser_source(b), "");
    XQ_EQ_I64(XTextBrowser_sourceType(b), XTextBrowserSourceType_Unknown);
    XQ_CHECK(XTextBrowser_openLinks(b));
    XQ_CHECK(!XTextBrowser_openExternalLinks(b));
    XQ_EQ_I64(XTextBrowser_backwardHistoryCount(b), 0);
    XQ_EQ_I64(XTextBrowser_forwardHistoryCount(b), 0);
    XQ_CHECK(!XTextBrowser_isBackwardAvailable(b));
    XQ_CHECK(!XTextBrowser_isForwardAvailable(b));

    XTextBrowser_setSource(b, "a.html");
    XQ_EQ_STR(XTextBrowser_source(b), "a.html");
    /* sourceType 记录栈顶条目资源类型（Qt：setSource 按扩展名推断，
       非 .md/.mkd/.markdown 一律 HtmlResource，qtextbrowser.cpp:277-287）。 */
    XQ_EQ_I64(XTextBrowser_sourceType(b), XTextBrowserSourceType_Html);
    XQ_EQ_I64(XTextBrowser_backwardHistoryCount(b), 0);

    XTextBrowser_setSource(b, "b.html");
    XQ_EQ_STR(XTextBrowser_source(b), "b.html");
    XQ_EQ_I64(XTextBrowser_sourceType(b), XTextBrowserSourceType_Html);
    XQ_EQ_I64(XTextBrowser_backwardHistoryCount(b), 1);
    XQ_CHECK(XTextBrowser_isBackwardAvailable(b));
    XQ_EQ_I64(XTextBrowser_forwardHistoryCount(b), 0);

    /* 相对下标：0=当前、-1=上一条（Qt historyUrl 表格语义）。 */
    XQ_EQ_STR(XTextBrowser_historyUrl(b, 0), "b.html");
    XQ_EQ_STR(XTextBrowser_historyUrl(b, -1), "a.html");
    /* [B7] historyTitle = documentTitle()（qtextbrowser.cpp:832-836/
     * 1240-1245）：两个源都读不到文件 ⇒ 文档无 <title> ⇒ 空串
     * （本机 Qt 6.8.0 探针：无 title 文档 historyTitle(0)=""，不回退 URL）。 */
    XQ_EQ_STR(XTextBrowser_historyTitle(b, 0), "");

    XTextBrowser_backward(b);
    XQ_EQ_STR(XTextBrowser_source(b), "a.html");
    XQ_EQ_I64(XTextBrowser_backwardHistoryCount(b), 0);
    XQ_EQ_I64(XTextBrowser_forwardHistoryCount(b), 1);
    XQ_CHECK(XTextBrowser_isForwardAvailable(b));

    XTextBrowser_forward(b);
    XQ_EQ_STR(XTextBrowser_source(b), "b.html");
    XQ_EQ_I64(XTextBrowser_backwardHistoryCount(b), 1);

    XTextBrowser_clearHistory(b);
    XQ_EQ_I64(XTextBrowser_backwardHistoryCount(b), 0);
    XQ_EQ_I64(XTextBrowser_forwardHistoryCount(b), 0);
    XQ_CHECK(!XTextBrowser_isBackwardAvailable(b));
    XQ_CHECK(!XTextBrowser_isForwardAvailable(b));

    XClassDelete((XClass*)b);
}

XQ_TEST(XTextBrowser, htmlPreviewAndSwitches)
{
    XTextBrowser* b = XTextBrowser_create(NULL, 0);
    XStringList* paths;
    char* plain;
    XQ_REQUIRE(b != NULL);

    /* setHtml：文档收富文本、编辑缓冲剥离标签、自动进入只读预览。 */
    XTextBrowser_setHtml(b, "<b>x</b>");
    XQ_CHECK(XTextEdit_isRichPreview((const XTextEdit*)b));
    plain = xtb_plain(b);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "x");
    XFree_System(plain);
    XQ_CHECK(XTextEdit_isReadOnly((const XTextEdit*)b));

    /* 链接开关往返。 */
    XTextBrowser_setOpenLinks(b, false);
    XQ_CHECK(!XTextBrowser_openLinks(b));
    XTextBrowser_setOpenLinks(b, true);
    XQ_CHECK(XTextBrowser_openLinks(b));
    XTextBrowser_setOpenExternalLinks(b, true);
    XQ_CHECK(XTextBrowser_openExternalLinks(b));
    XTextBrowser_setOpenExternalLinks(b, false);
    XQ_CHECK(!XTextBrowser_openExternalLinks(b));

    /* searchPaths：set 深拷贝、get 深拷贝（调用方释放）。 */
    paths = XStringList_create();
    XQ_REQUIRE(paths != NULL);
    XStringList_push_back_utf8(paths, "/tmp");
    XTextBrowser_setSearchPaths(b, paths);
    XClassDelete((XClass*)paths);
    paths = XTextBrowser_searchPaths(b);
    XQ_REQUIRE(paths != NULL);
    XQ_EQ_SIZE(XStringList_size_base((const XContainer*)paths), 1);
    XClassDelete((XClass*)paths);

    XClassDelete((XClass*)b);
}

XQ_TEST(XTextBrowser, appendAutoTextAndLongHtml)
{
    XTextBrowser* b = XTextBrowser_create(NULL, 0);
    char* plain;
    XQ_REQUIRE(b != NULL);

    /* setHtml 自动进预览；append（AutoText 富分支）先退出预览再追加
       （P0-27：编辑类接口退出预览 + 内容追加到文档尾而非显示标签）。 */
    XTextBrowser_setHtml(b, "<b>H1</b>");
    XQ_CHECK(XTextEdit_isRichPreview((const XTextEdit*)b));
    XTextEdit_append((XTextEdit*)b, "<i>H2</i>");
    XQ_CHECK(!XTextEdit_isRichPreview((const XTextEdit*)b));
    plain = xtb_plain(b);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "H1\nH2");
    XFree_System(plain);
#if XTEXTDOCUMENT_ON
    {
        char* html = XTextEdit_toHtml((const XTextEdit*)b);
        XQ_REQUIRE(html != NULL);
        /* 真源位口径与 setHtml 一致：追加后 toHtml 直接导出文档。 */
        XQ_CHECK_MSG(strstr(html, "<b>") != NULL,
                     "append 富文本后 toHtml 保留既有段格式：%s", html);
        XFree_System(html);
    }
#endif

    /* P0-E1：超长 HTML 不截断（浏览器与壳共用同一 setHtml 剥离路径，
       旧实现 4096 栈缓冲对 >4095 字节静默截断）。 */
    {
        const int kBodyLen = 5000;
        char* longHtml = (char*)XMalloc_System((size_t)kBodyLen + 16);
        XString* s;
        const char* u8;
        int i;
        size_t off = 0;
        XQ_REQUIRE(longHtml != NULL);
        longHtml[off++] = '<'; longHtml[off++] = 'u'; longHtml[off++] = '>';
        for (i = 0; i < kBodyLen; ++i) longHtml[off++] = 'a';
        longHtml[off++] = '<'; longHtml[off++] = '/';
        longHtml[off++] = 'u'; longHtml[off++] = '>';
        longHtml[off] = '\0';
        XTextBrowser_setHtml(b, longHtml);
        XFree_System(longHtml);
        s = XTextEdit_toPlainText((const XTextEdit*)b);
        XQ_REQUIRE(s != NULL);
        u8 = XString_toUtf8(s);
        XQ_REQUIRE(u8 != NULL);
        XQ_EQ_SIZE(XStrlen(u8), (size_t)kBodyLen);
        for (i = 0; i < kBodyLen; ++i) {
            if (u8[i] != 'a') break;
        }
        XQ_EQ_I64(i, kBodyLen);
        XClassDelete((XClass*)s);
    }

    XClassDelete((XClass*)b);
}

XQ_TEST(XTextBrowser, sourceTypeAndLoadResource)
{
    XTextBrowser* b = XTextBrowser_create(NULL, 0);
    XQ_REQUIRE(b != NULL);

    /* setSource(const QUrl&, ResourceType)：显式类型原样记录。 */
    XTextBrowser_setSource_2(b, "notes.md", XTextBrowserSourceType_Markdown);
    XQ_EQ_I64(XTextBrowser_sourceType(b), XTextBrowserSourceType_Markdown);
    XTextBrowser_setSource_2(b, "page.html", XTextBrowserSourceType_Html);
    XQ_EQ_I64(XTextBrowser_sourceType(b), XTextBrowserSourceType_Html);

    /* 扩展名推断：.md ⇒ Markdown（qtextbrowser.cpp:277-287）。 */
    XTextBrowser_setSource(b, "readme.md");
    XQ_EQ_I64(XTextBrowser_sourceType(b), XTextBrowserSourceType_Markdown);
    XTextBrowser_setSource(b, "page.htm");
    XQ_EQ_I64(XTextBrowser_sourceType(b), XTextBrowserSourceType_Html);

    /* 导航后退/前进恢复各自条目的类型。 */
    XTextBrowser_backward(b);
    XQ_EQ_I64(XTextBrowser_sourceType(b), XTextBrowserSourceType_Markdown);
    XTextBrowser_forward(b);
    XQ_EQ_I64(XTextBrowser_sourceType(b), XTextBrowserSourceType_Html);

    /* loadResource：不可读名称返回 NULL（等价无效 QVariant）。 */
    XQ_CHECK(XTextBrowser_loadResource(
                 b, XTextBrowserSourceType_Html,
                 "/tmp/xq_align_textbrowser_missing.html") == NULL);

    XClassDelete((XClass*)b);
}

#if XDEVICE_ON && XDEVICE_FILE_ON
/** @brief 写一个临时文本文件（失败返回 false）。 */
static bool xtb_writeFile(const char* path, const char* text)
{
    XDeviceOpenOptions opts;
    XString* target;
    XFd fd;
    int err = 0;
    bool ok = false;
    if (!path || !text) return false;
    target = XString_create_utf8(path);
    if (!target) return false;
    XMemset(&opts, 0, sizeof(opts));
    opts.m_openMode =
        (uint32_t)(XIODevice_WriteOnly | XIODevice_Truncate);
    opts.m_target = target;
    fd = XDevice_open(XDeviceType_File, &opts, &err);
    XClassDelete((XClass*)target);
    if (fd == XFD_INVALID) return false;
    ok = XDevice_write(fd, text, (int64_t)XStrlen(text)) ==
         (int64_t)XStrlen(text);
    XDevice_close(fd);
    return ok;
}

XQ_TEST(XTextBrowser, loadResourceReadsFile)
{
    static const char* const kPath = "/tmp/xq_align_textbrowser_res.html";
    static const char* const kBody = "<b>res</b>";
    XTextBrowser* b = XTextBrowser_create(NULL, 0);
    XVariant* res;
    XQ_REQUIRE(b != NULL);

    if (!xtb_writeFile(kPath, kBody)) {
        /* 无写权限环境：跳过读文件断言（记录用 XQ_CHECK 明确是跳过原因）。 */
        XQ_CHECK_MSG(false, "无法创建临时文件 %s（环境限制）", kPath);
        XClassDelete((XClass*)b);
        return;
    }

    /* 绝对路径直接读取（Qt findFile 的 isAbsolute 分支）。 */
    res = XTextBrowser_loadResource(b, XTextBrowserSourceType_Html, kPath);
    XQ_REQUIRE(res != NULL);
    {
        const XString* text = XString_fromVariant_const(res);
        XQ_REQUIRE(text != NULL);
        XQ_EQ_STR(XString_toUtf8(text), kBody);
    }
    XClassDelete((XClass*)res);

    /* searchPaths 相对名解析（qtextbrowser.cpp:163-169：拼 path+"/"+name）。 */
    {
        XStringList* paths = XStringList_create();
        XQ_REQUIRE(paths != NULL);
        XStringList_push_back_utf8(paths, "/tmp");
        XTextBrowser_setSearchPaths(b, paths);
        XClassDelete((XClass*)paths);
    }
    res = XTextBrowser_loadResource(b, XTextBrowserSourceType_Html,
                                    "xq_align_textbrowser_res.html");
    XQ_REQUIRE(res != NULL);
    {
        const XString* text = XString_fromVariant_const(res);
        XQ_REQUIRE(text != NULL);
        XQ_EQ_STR(XString_toUtf8(text), kBody);
    }
    XClassDelete((XClass*)res);

    /* setSource 读取成功 ⇒ 正文按 HTML 呈现（浏览器只读富文本预览）。 */
    XTextBrowser_setSource(b, kPath);
    XQ_CHECK(XTextEdit_isRichPreview((const XTextEdit*)b));
    {
        char* plain = xtb_plain(b);
        XQ_REQUIRE(plain != NULL);
        XQ_EQ_STR(plain, "res");
        XFree_System(plain);
    }

    {
        XString* target = XString_create_utf8(kPath);
        XQ_REQUIRE(target != NULL);
        (void)XDeviceFile_removePermanent(target);
        XClassDelete((XClass*)target);
    }
    XClassDelete((XClass*)b);
}
#endif /* XDEVICE_ON && XDEVICE_FILE_ON */

/* ==================== loadResource 大资源（旧 4 MiB 上限回归锁） =========
 * 背景（矩阵偏差）：旧版 XTD_RESOURCE_MAX_BYTES / XTB_RESOURCE_MAX_BYTES
 * = 4 MiB，>4 MiB 的资源被直接拒绝；Qt 的 QFile::readAll 无业务上限
 * （qtextbrowser.cpp:1146 / qtextdocument.cpp:2328 / qiodevice.cpp:1226-1271，
 * 唯一 guard 是 QByteArray::maxSize()≈qsizetype max）。现上限提到 512 MiB，
 * 本用例构造一个「仅比旧 4 MiB 上限多 4 KiB」的文件，验证浏览器与文档级
 * 两个入口都能读到完整字节（旧实现会返回 NULL ⇒ 精确锁住该偏差）。
 * 取 4 MiB+4 KiB 而非更大：刚好越界、内存/耗时最小。 */
#if XDEVICE_ON && XDEVICE_FILE_ON
/** @brief 写 size 字节：前 size-1 个 'A'，末字节 'Z'（便于验尾）。 */
static bool xtb_writeLargeFile(const char* path, size_t size)
{
    XDeviceOpenOptions opts;
    XString* target;
    XFd fd;
    int err = 0;
    char chunk[8192];
    size_t left = size;
    bool ok = true;
    size_t i;
    if (!path || size == 0) return false;
    for (i = 0; i < sizeof(chunk); ++i) chunk[i] = 'A';
    target = XString_create_utf8(path);
    if (!target) return false;
    XMemset(&opts, 0, sizeof(opts));
    opts.m_openMode = (uint32_t)(XIODevice_WriteOnly | XIODevice_Truncate);
    opts.m_target = target;
    fd = XDevice_open(XDeviceType_File, &opts, &err);
    XClassDelete((XClass*)target);
    if (fd == XFD_INVALID) return false;
    while (left > 0) {
        int64_t n = (int64_t)(left < sizeof(chunk) ? left : sizeof(chunk));
        if ((size_t)n == left)
            chunk[n - 1] = 'Z'; /* 最后一段的末字节：免写模式 seek。 */
        if (XDevice_write(fd, chunk, n) != n) { ok = false; break; }
        left -= (size_t)n;
    }
    XDevice_close(fd);
    return ok;
}

XQ_TEST(XTextBrowser, loadResourceLargeResource)
{
    static const char* const kPath = "/tmp/xq_align_textbrowser_large.html";
    const size_t kSize = (size_t)(4u * 1024u * 1024u) + 4096u; /* 旧上限+4 KiB。 */
    XTextBrowser* b = XTextBrowser_create(NULL, 0);
    XVariant* res;
    XQ_REQUIRE(b != NULL);

    if (!xtb_writeLargeFile(kPath, kSize)) {
        XQ_CHECK_MSG(false, "无法创建大临时文件 %s（环境限制）", kPath);
        XClassDelete((XClass*)b);
        return;
    }

    /* 浏览器入口：>4 MiB 也能完整读到（旧实现在此返回 NULL）。 */
    res = XTextBrowser_loadResource(b, XTextBrowserSourceType_Html, kPath);
    XQ_REQUIRE(res != NULL);
    {
        const XString* text = XString_fromVariant_const(res);
        const char* u8;
        XQ_REQUIRE(text != NULL);
        u8 = XString_toUtf8(text);
        XQ_REQUIRE(u8 != NULL);
        XQ_EQ_SIZE(XString_toUtf8_length(text), kSize);   /* 全量字节数。 */
        XQ_EQ_I64((unsigned char)u8[kSize - 1], (unsigned char)'Z'); /* 尾字节。 */
    }
    XClassDelete((XClass*)res);

#if XTEXTDOCUMENT_ON
    /* 文档级入口：同样能读 >4 MiB（XTD_RESOURCE_MAX_BYTES 已随之上调）。 */
    {
        XTextDocument* doc = XTextDocument_create();
        const void* raw;
        XQ_REQUIRE(doc != NULL);
        raw = XTextDocument_loadResource(doc, XTDResourceType_HtmlResource,
                                         kPath);
        XQ_REQUIRE(raw != NULL);
        XQ_EQ_SIZE(XStrlen((const char*)raw), kSize);
        XQ_EQ_I64((unsigned char)((const char*)raw)[kSize - 1],
                  (unsigned char)'Z');
        XClassDelete((XClass*)doc);
    }
#endif /* XTEXTDOCUMENT_ON */

    {
        XString* target = XString_create_utf8(kPath);
        XQ_REQUIRE(target != NULL);
        (void)XDeviceFile_removePermanent(target);
        XClassDelete((XClass*)target);
    }
    XClassDelete((XClass*)b);
}
#endif /* XDEVICE_ON && XDEVICE_FILE_ON */

XQ_TEST(XTextBrowser, parentChild)
{
    XWidget* parent = XWidget_create(NULL, 0);
    XTextBrowser* b;
    XQ_REQUIRE(parent != NULL);
    b = XTextBrowser_create(parent, 0);
    XQ_REQUIRE(b != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)b) == parent);
    XQ_CHECK(XTextEdit_isReadOnly((const XTextEdit*)b));
    XClassDelete((XClass*)parent);
}

/* ==================== loadResource 虚槽（2026-11-21 开放） ================ */

/* 派生浏览器：重载 loadResource 虚槽（对标 Qt
 * `virtual QVariant loadResource(int, const QUrl &name) override`，
 * qtextbrowser.h:40）。〔2026-11-21 开放〕此前该入口是普通函数、不在虚表
 * ⇒ 派生浏览器无法自定义资源来源（矩阵 §2「能力面缺口」）。 */
XCLASS_DEFINE_BEGING(XQResourceTextBrowser)
XCLASS_DEFINE_EXTEND_END(XQResourceTextBrowser, XTextBrowser)

typedef struct XQResourceTextBrowser
{
    XTextBrowser m_base;
} XQResourceTextBrowser;

/** @brief 派生实现被调次数（证明分派真的落到派生实现）。 */
static int g_xqTbResCalls;
/** @brief 派生实现是否回落父类口径（true ⇒ 走 XClass_Parent）。 */
static bool g_xqTbResFallback;

static XVariant* xqResourceTextBrowser_loadResource(const XTextBrowser* self,
                                                     int type,
                                                     const char* name)
{
    (void)type;
    (void)name;
    ++g_xqTbResCalls;
    if (g_xqTbResFallback) {
        /* 父类回落：XClass_Parent 查**基类虚表槽**（不经对象虚表）。 */
        return XClass_Parent(
            XTextBrowser, EXTextBrowser_LoadResource,
            XVariant* (*)(const XTextBrowser*, int, const char*))(self, type,
                                                                 name);
    }
    return XString_toVariant_utf8("xq-resource");
}

static void xqResourceTextBrowser_deinit(XQResourceTextBrowser* self)
{
    if (!self) return;
    XClass_Parent(XTextBrowser, EXClass_Deinit,
                  void (*)(XTextBrowser*))(&self->m_base);
}

/* 命名必须与 XClassSetVtable(XQResourceTextBrowser) 展开的符号逐字一致。 */
static XVtable* XQResourceTextBrowser_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQResourceTextBrowser)
    XVTABLE_INHERIT_XCLASS(XTextBrowser);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqResourceTextBrowser_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXTextBrowser_LoadResource,
                             xqResourceTextBrowser_loadResource);
    return XVTABLE_DEFAULT;
}

static void xqResourceTextBrowser_init(XQResourceTextBrowser* self)
{
    if (!self) return;
    XTextBrowser_init(&self->m_base, NULL, 0);
    XClassSetVtable(self, XQResourceTextBrowser);
}

/**
 * @brief      loadResource 是**虚槽**（派生浏览器可覆写）且缺省口径不变。
 * @details    对标 Qt `virtual QVariant loadResource(int, const QUrl &name)
 *             override`（qtextbrowser.h:40；Qt 把 URL 解析成本地文件名后
 *             读出字节，读不到返回无效 QVariant，qtextbrowser.cpp:1138-1155）：
 *             - 基类缺省：findFile 次序 + 文档级入口读取/缓存（**单文件
 *               上限 512 MiB**；旧版 4 MiB 是 X 自加偏差，Qt 无业务上限）；
 *               不可读 ⇒ NULL；
 *             - 派生覆写后经 `XTextBrowser_loadResource` 分派**生效**
 *               （返回值与副作用可观测）。
 * @note       〔2026-11-21 开放〕本用例锁住「槽已注册 + 覆写生效 +
 *               父类回落可用 + 缺省不变」四件事。
 */
XQ_TEST(XTextBrowser, loadResourceIsVirtual)
{
    XTextBrowser* base = XTextBrowser_create(NULL, 0);
    XQResourceTextBrowser derived;
    XVariant* res;
    XQ_REQUIRE(base != NULL);

    /* ① 槽已注册（能力面：派生可覆写）。 */
    XQ_CHECK(XClassGetVirtualFunc(base, EXTextBrowser_LoadResource,
                                  XVariant*) != NULL);
    /* ② 基类缺省口径不变：不可读资源 ⇒ NULL（等价 Qt 的无效 QVariant）。 */
    XQ_CHECK(XTextBrowser_loadResource(
                 base, XTextBrowserSourceType_Html,
                 "/tmp/xq_align_textbrowser_virtual_missing.html") == NULL);

    /* ③ 派生覆写经公开入口分派生效：返回自己的资源变体 + 计数递增。 */
    xqResourceTextBrowser_init(&derived);
    g_xqTbResCalls = 0;
    g_xqTbResFallback = false;
    res = XTextBrowser_loadResource(&derived.m_base,
                                    XTextBrowserSourceType_Html, "res.html");
    XQ_CHECK(res != NULL);
    XQ_EQ_I64(g_xqTbResCalls, 1);
    if (res) {
        const XString* text = XString_fromVariant_const(res);
        XQ_CHECK(text != NULL);
        if (text) XQ_EQ_STR(XString_toUtf8(text), "xq-resource");
        XClassDelete((XClass*)res);
    }

    /* ④ 父类回落可用：派生槽内 XClass_Parent 回到基类缺省（不可读 ⇒
     *    NULL，且确实读了文件 ⇒ 与基类口径一致）。 */
    g_xqTbResFallback = true;
    res = XTextBrowser_loadResource(
        &derived.m_base, XTextBrowserSourceType_Html,
        "/tmp/xq_align_textbrowser_virtual_missing.html");
    XQ_EQ_I64(g_xqTbResCalls, 2);
    XQ_CHECK(res == NULL);
    if (res) XClassDelete((XClass*)res);
    XClassDeinit((XClass*)&derived);

    XClassDelete((XClass*)base);
}

/** @brief 同值导航也发 backwardAvailable/forwardAvailable。
 *  Qt 的 doSetSource/backward/forward/clear 里两信号均无条件 emit
 *  （qtextbrowser.cpp:840/844/847、925/926、948/949、1203/1204）；旧 X
 *  用 `back != m_backwardAvailable` / `forward != m_forwardAvailable` 闸
 *  抑制同值刷新，依赖每次导航刷新的槽会漏调用。本用例用 reload（同 URL
 *  早退分支只刷新导航状态、数值不变）连发两次，钉死旧闸。 */
XQ_TEST(XTextBrowser, navigationSignalsFireOnSameValue)
{
    XTextBrowser* b = XTextBrowser_create(NULL, 0);
    XQ_REQUIRE(b != NULL);

    XTextBrowser_setSource(b, "a.html");
    XTextBrowser_setSource(b, "b.html"); /* back=true / forward=false */
    XObject_connect((XObject*)b,
                    (size_t)XTextBrowser_backwardAvailable_signal(NULL, false),
                    (XObject*)b, xtb_backwardSlot, XConnectionType_Direct);
    XObject_connect((XObject*)b,
                    (size_t)XTextBrowser_forwardAvailable_signal(NULL, false),
                    (XObject*)b, xtb_forwardSlot, XConnectionType_Direct);
    xtb_backwardSignalCalls = 0;
    xtb_forwardSignalCalls = 0;

    XTextBrowser_reload(b); /* 同源早退：状态刷新但 back/fwd 值不变 */
    XQ_EQ_I64(xtb_backwardSignalCalls, 1);
    XQ_EQ_I64(xtb_forwardSignalCalls, 1);
    XQ_EQ_I64(XTextBrowser_backwardHistoryCount(b), 1);
    XQ_EQ_I64(XTextBrowser_forwardHistoryCount(b), 0);

    XTextBrowser_reload(b);
    XQ_EQ_I64(xtb_backwardSignalCalls, 2);
    XQ_EQ_I64(xtb_forwardSignalCalls, 2);

    XClassDelete((XClass*)b);
}

/** @brief anchorClicked 按 Qt activateAnchor 决策（qtextbrowser.cpp:199-238）。
 *  !openLinks 只发信号；openExternalLinks 只把外链交平台且**不发**信号；
 *  file/qrc 本地 scheme 即使开了外链开关仍内部导航并发信号；相对链接遇
 *  绝对 currentURL 走外开。旧实现恒先发信号 + 一律外开，四段各杀一条。 */
XQ_TEST(XTextBrowser, anchorClickedDecisionMatchesQt)
{
    XTextBrowser* b = XTextBrowser_create(NULL, 0);
#if defined(__linux__)
    const char* oldDisplay;
    const char* oldWayland;
    char displayBuf[256];
    char waylandBuf[256];
#endif
    XQ_REQUIRE(b != NULL);
#if defined(__linux__)
    /* 摘掉 DISPLAY/WAYLAND_DISPLAY ⇒ posix 平台后端 isAvailable()=false，
     * openUrlOnce 为空操作（不真起 xdg-open）；Qt 忽略外开成败，断言只看
     * 「不发 anchorClicked / 未当源导航」。用毕恢复进程环境。
     * （Windows 无 setenv，且与 XTextEditAlignTest 外开段同口径不摘环境。） */
    oldDisplay = getenv("DISPLAY");
    oldWayland = getenv("WAYLAND_DISPLAY");
    displayBuf[0] = '\0';
    waylandBuf[0] = '\0';
    if (oldDisplay) {
        XStrncpy(displayBuf, oldDisplay, sizeof(displayBuf) - 1u);
    }
    if (oldWayland) {
        XStrncpy(waylandBuf, oldWayland, sizeof(waylandBuf) - 1u);
    }
    unsetenv("DISPLAY");
    unsetenv("WAYLAND_DISPLAY");
#endif

    XObject_connect((XObject*)b,
                    (size_t)XTextBrowser_anchorClicked_signal(NULL, NULL),
                    (XObject*)b, xtb_anchorSlot, XConnectionType_Direct);

    /* ① !openLinks：只发 anchorClicked，不导航（Qt :211-214）。 */
    XTextBrowser_setOpenLinks(b, false);
    XTextBrowser_setSource(b, "start.html");
    xtb_anchorSignalCalls = 0;
    xtb_lastAnchor[0] = '\0';
    XTextEdit_linkActivated_signal((XTextEdit*)b, "next.html");
    XQ_EQ_I64(xtb_anchorSignalCalls, 1);
    XQ_EQ_STR(xtb_lastAnchor, "next.html");
    XQ_EQ_STR(XTextBrowser_source(b), "start.html");

    /* ② openLinks + openExternalLinks + http 外链：交平台外开且**不发**
     *    anchorClicked（Qt :225-229）；旧实现恒先发 ⇒ 红。 */
    XTextBrowser_setOpenLinks(b, true);
    XTextBrowser_setOpenExternalLinks(b, true);
    xtb_anchorSignalCalls = 0;
    XTextEdit_linkActivated_signal((XTextEdit*)b, "http://example.com/page.html");
    XQ_EQ_I64(xtb_anchorSignalCalls, 0);
    XQ_EQ_STR(XTextBrowser_source(b), "start.html"); /* 未被当源导航 */

    /* ③ 同样开外链开关，file/qrc 本地 scheme：仍内部导航 + 发信号
     *    （isFileScheme 判定；旧实现一律外开 ⇒ 红）。 */
    xtb_anchorSignalCalls = 0;
    xtb_lastAnchor[0] = '\0';
    XTextEdit_linkActivated_signal((XTextEdit*)b, "file:///tmp/xq_local.html");
    XQ_EQ_I64(xtb_anchorSignalCalls, 1);
    XQ_EQ_STR(xtb_lastAnchor, "file:///tmp/xq_local.html");
    XQ_EQ_STR(XTextBrowser_source(b), "file:///tmp/xq_local.html");

    xtb_anchorSignalCalls = 0;
    XTextEdit_linkActivated_signal((XTextEdit*)b, "qrc:/res/page.html");
    XQ_EQ_I64(xtb_anchorSignalCalls, 1);
    XQ_EQ_STR(XTextBrowser_source(b), "qrc:/res/page.html");

    /* ④ 相对链接 + currentURL 绝对（http）⇒ 外开、不发信号（Qt :226）。 */
    XTextBrowser_setOpenExternalLinks(b, false);
    XTextBrowser_setSource(b, "http://example.com/index.html");
    XTextBrowser_setOpenExternalLinks(b, true);
    xtb_anchorSignalCalls = 0;
    XTextEdit_linkActivated_signal((XTextEdit*)b, "other.html");
    XQ_EQ_I64(xtb_anchorSignalCalls, 0);
    XQ_EQ_STR(XTextBrowser_source(b), "http://example.com/index.html");

#if defined(__linux__)
    if (displayBuf[0]) setenv("DISPLAY", displayBuf, 1);
    else unsetenv("DISPLAY");
    if (waylandBuf[0]) setenv("WAYLAND_DISPLAY", waylandBuf, 1);
    else unsetenv("WAYLAND_DISPLAY");
#endif
    XClassDelete((XClass*)b);
}

#endif /* XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON && XTEXTBROWSER_ON */
