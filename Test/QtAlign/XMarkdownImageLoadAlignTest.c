/**
 * @file       XMarkdownImageLoadAlignTest.c
 * @brief      Markdown 图片三级加载器（本地文件 / Provider / 抓取回调）×
 *             Qt 6.8 `QTextDocument::loadResource` 对齐契约测试（B3 阶段 2）。
 * @details    对齐依据（Qt 6.8.3 原文）：
 *             - `QTextDocument::resource()`（qtextdocument.cpp:2144-2168）：
 *               resources → cachedResources → **loadResource** → provider →
 *               defaultResourceProvider；provider 结果**不进缓存**；
 *             - `QTextDocument::loadResource()`（qtextdocument.cpp:2275-2352）：
 *               父对象 override（QTextBrowser 的 findFile 读文件）→ data: URL
 *               → 本地文件；ImageResource 的 QByteArray 交给图像解码
 *               （QPixmap/QImage::loadFromData）；`!r.isNull()` 时**无条件**
 *               写 cachedResources——解码失败后 r 仍是那份非空 QByteArray，
 *               所以**坏字节也进缓存**（同 URL 的 loader 只被调一次；本机
 *               Qt 6.8.0 探针 loader 计数=1）；
 *             - `QTextBrowser::loadResource()`（qtextbrowser.cpp:1138-1155）：
 *               findFile（绝对路径直接用 / 相对名先拼 searchPaths，
 *               qtextbrowser.cpp:141-172）→ 读文件 → 返回字节。
 *             本框架无 HTTP 栈 ⇒ 远程走**可注册抓取回调**
 *             （XTextDocument_setResourceFetcher，字节由应用层自备网络栈），
 *             未注册时维持 URL 原文占位（B2 行为不变）。
 *
 *             用例覆盖验收项（B3 九项 + B5 六项）：
 *             ① fileSchemes：绝对路径 / file:// / baseUrl 相对路径 三种画像
 *                加载成功（宽高 + 像素值逐项断言）；
 *             ② missingFile：缺失文件 ⇒ URL 原文占位、不崩；
 *             ③ fetcherCache：远程 URL 注册抓取回调后成功；**不 clear 的
 *                重复加载**只抓一次（fetcher 调用计数），而重复**导入**
 *                （导入器开场 clear，Qt 同）会重抓一次（B5 口径变更：旧
 *                B3 断言 calls==1 已按 Qt 原文 qtextdocument_p.cpp:239 改
 *                为 2）；
 *             ④ fetcherAbsent：未注册抓取回调 ⇒ URL 原文占位；
 *             ⑤ providerPriority：文档级 provider 优先于内置文件加载；
 *                进程级默认 provider 只在文档级缺省时被问（Qt 择一语义）；
 *             ⑥ decodeFailure：抓到/读到非图像字节 ⇒ 解码失败 ⇒ 占位；
 *                并按 Qt 6.8 的缓存口径（qtextdocument.cpp:2334-2352：
 *                解码失败后 r 仍是非空 QByteArray，照样 insert 进
 *                cachedResources ⇒ loader 只被调一次）断言同 URL **不再
 *                重复抓取**；
 *             ⑦ browserDelegates：XTextBrowser_loadResource 与
 *                XTextDocument_loadResource **同一实现**（同文本字节、同
 *                图像像素、同错误 NULL）；searchPaths 行为不变；
 *             ⑧ dataUrlBase64Image（B5）：`data:image/png;base64,…` 解码
 *                成功且像素来自 PNG 内容、`![]()` 导入落图片片段；scheme
 *                与 `;base64` 大小写不敏感；文本型 data: + percent 解码；
 *             ⑨ dataUrlInvalidPayload（B5）：非法 base64 / 非图像字节 /
 *                空载荷 / 带 host 的 data:// ⇒ 缺资源占位、不崩；
 *             ⑩ loadCacheSeparatedFromTable（B5）：用户资源表登记 16 条
 *                （addResource 无上限，第 17 条同样可查）后加载缓存仍工作、
 *                同 URL 不再重抓；加载结果**不进**用户资源表；
 *             ⑪ clearEmptiesLoadCache（B5）：clear 清加载缓存（再加载会
 *                重读），用户登记项不受 clear 影响；
 *             ⑫ 零泄漏：运行器 --leak-tolerance=0 逐用例堆计数；
 *             ⑬ 既有 XMarkdown/XTextDocument/XTextBrowser/XTextEdit 套件
 *                全绿（见交付说明的过滤跑命令）。
 * @note       只依赖公共 API；临时文件落在 /tmp（POSIX）/ 当前目录
 *             （Windows），每个用例结束删除。图像用框架 PNG 编解码器生成，
 *             不依赖外部资源。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "xq_align.h"
#include "XGuiConfig.h" /* 开关头先于门控包含：关断档也必须能干净编译。 */

#if XGUI_ON && XTEXTDOCUMENT_ON && XTEXTBROWSER_ON
#if XDEVICE_ON && XDEVICE_FILE_ON

#include "XMarkdownParser.h"
#include "XTextDocument.h"
#include "XTextBrowser.h"
#include "XTextEdit.h"
#include "XPlainTextEdit.h"
#include "XStringUtils.h"
#include "XMemory.h"
#include "XImage.h"
#include "XDeviceFile.h"
#include "XBase64.h"

#if defined(_WIN32)
#define XQI_BASE_DIR "./"                             /* 相对路径的基目录（目录型）。 */
#define XQI_NAME(n) "xq_align_mdimg_" n               /* 相对名。 */
#define XQI_PATH(n) XQI_NAME(n)                       /* 完整路径。 */
#define XQI_DIR(n) "./xq_align_mdimg_" n              /* 目录（baseUrl 用）。 */
#else
#define XQI_BASE_DIR "/tmp/"                          /* 相对路径的基目录（目录型）。 */
#define XQI_NAME(n) "xq_align_mdimg_" n               /* 相对名。 */
#define XQI_PATH(n) "/tmp/" XQI_NAME(n)               /* 完整路径。 */
#define XQI_DIR(n) "/tmp/xq_align_mdimg_" n           /* 目录（baseUrl 用）。 */
#endif

/** @brief 资源类型常量（与 XTDResourceType 同值；写全名便于对照 Qt）。 */
#define XQI_IMAGE   ((int)XTDResourceType_ImageResource)
#define XQI_HTML    ((int)XTDResourceType_HtmlResource)

/* ==================== 辅助 ==================== */

/** @brief 生成纯色 PNG 文件（框架编解码器编码，4×3 等任意尺寸）。 */
static bool xqi_makePng(const char* path, int w, int h, uint32_t argb)
{
    XImage img;
    bool ok;
    if (!path) return false;
    XImage_init_ex(&img, w, h, XImageFormat_ARGB32);
    XImage_fill(&img, argb);
    ok = XImage_save_2(&img, path, "PNG", -1);
    XClassDeinit((XClass*)&img);
    return ok;
}

/** @brief 写一个文本文件（用于 HTML/文本型资源）。 */
static bool xqi_writeText(const char* path, const char* text)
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

/** @brief 读整个文件为堆字节块（调用方 XFree_System）。 */
static uint8_t* xqi_readAll(const char* path, int* outSize)
{
    XDeviceOpenOptions opts;
    XString* target;
    XFd fd;
    int err = 0;
    int64_t size;
    int64_t got = 0;
    uint8_t* buf;
    if (outSize) *outSize = 0;
    if (!path || !outSize) return NULL;
    target = XString_create_utf8(path);
    if (!target) return NULL;
    XMemset(&opts, 0, sizeof(opts));
    opts.m_openMode = (uint32_t)XIODevice_ReadOnly;
    opts.m_target = target;
    fd = XDevice_open(XDeviceType_File, &opts, &err);
    XClassDelete((XClass*)target);
    if (fd == XFD_INVALID) return NULL;
    size = XDevice_seek(fd, 0, XDeviceSeekWhence_End);
    if (size <= 0 || XDevice_seek(fd, 0, XDeviceSeekWhence_Begin) < 0) {
        XDevice_close(fd);
        return NULL;
    }
    buf = (uint8_t*)XMalloc_System((size_t)size);
    if (!buf) {
        XDevice_close(fd);
        return NULL;
    }
    while (got < size) {
        int64_t n = XDevice_read(fd, buf + got, size - got);
        if (n <= 0) break;
        got += n;
    }
    XDevice_close(fd);
    if (got != size) {
        XFree_System(buf);
        return NULL;
    }
    *outSize = (int)size;
    return buf;
}

/** @brief 删除临时文件（不存在也算成功）。 */
static void xqi_remove(const char* path)
{
    XString* target;
    if (!path || !path[0]) return;
    target = XString_create_utf8(path);
    if (!target) return;
    (void)XDeviceFile_removePermanent(target);
    XClassDelete((XClass*)target);
}

/** @brief 建临时目录（存在也算成功；框架 XDeviceFile_mkdir）。 */
static bool xqi_ensureDir(const char* path)
{
    XString* target;
    bool ok;
    if (!path || !path[0]) return false;
    target = XString_create_utf8(path);
    if (!target) return false;
    ok = XDeviceFile_mkdir(target, true);
    XClassDelete((XClass*)target);
    return ok;
}

/** @brief 递归删临时目录（不存在也算成功）。 */
static void xqi_removeDir(const char* path)
{
    XString* target;
    if (!path || !path[0]) return;
    target = XString_create_utf8(path);
    if (!target) return;
    (void)XDeviceFile_rmdir(target, true);
    XClassDelete((XClass*)target);
}

/** @brief 断言图像指纹（宽/高/左上像素）。 */
static void xqi_expectImage(const XImage* img, int w, int h, uint32_t px,
                            const char* what)
{
    xq_check_impl(img != NULL, "img != NULL", __FILE__, __LINE__,
                  "%s：资源未命中", what);
    if (!img) return;
    xq_check_impl(XImage_width(img) == w && XImage_height(img) == h,
                  "image size", __FILE__, __LINE__,
                  "%s：尺寸 %dx%d 期望 %dx%d", what, XImage_width(img),
                  XImage_height(img), w, h);
    xq_check_impl(XImage_pixel(img, 0, 0) == px, "image pixel",
                  __FILE__, __LINE__, "%s：左上像素 0x%08X 期望 0x%08X", what,
                  (unsigned)XImage_pixel(img, 0, 0), (unsigned)px);
}

/** @brief 断言文档为「单块单片段图片且 imageName == name」。 */
static void xqi_expectImageFragment(const XTextDocument* doc, const char* name,
                                    int w, int h, uint32_t px,
                                    const char* what)
{
    const XTDFragment* f;
    xq_check_impl(XTextDocument_blockCount(doc) == 1, "blockCount == 1",
                  __FILE__, __LINE__, "%s：blockCount=%d", what,
                  XTextDocument_blockCount(doc));
    xq_check_impl(XTextDocument_fragmentCount(doc, 0) == 1,
                  "fragmentCount == 1", __FILE__, __LINE__,
                  "%s：fragmentCount=%d", what,
                  XTextDocument_fragmentCount(doc, 0));
    f = XTextDocument_fragment(doc, 0, 0);
    xq_check_impl(f != NULL && f->image != NULL, "fragment.image != NULL",
                  __FILE__, __LINE__, "%s：片段无图片", what);
    if (!f || !f->image) return;
    xqi_expectImage(f->image, w, h, px, what);
    XQ_EQ_STR(XTextDocument_fragmentImageName(doc, 0, 0), name);
}

/** @brief 断言纯文本等于期望（缺资源占位口径）。 */
static void xqi_expectPlain(const XTextDocument* doc, const char* expect,
                            const char* what)
{
    char* got = XTextDocument_toPlainText(doc);
    xq_check_impl(got != NULL && XStrcmp(got, expect) == 0, "toPlainText",
                  __FILE__, __LINE__, "%s：toPlainText=«%s» 期望 «%s»", what,
                  got ? got : "(null)", expect);
    if (got) XFree_System(got);
}

/** @brief 把字节块编码为 Base64 C 串（调用方 XFree_System）。
 *  @note  data: URL 夹具用：先由框架编解码器生成 PNG 文件，再读字节编码
 *         成 data: URL 载荷（不手写 base64 常量，避免夹具依赖外部数据）。
 *         XBase64_ON=0 的裁剪构型下不提供（data: 用例整体跳过）。 */
#if XBase64_ON
static char* xqi_base64(const uint8_t* data, int size)
{
    size_t cap;
    char* out;
    size_t len;
    if (!data || size <= 0) return NULL;
    cap = XBase64_encoded_size((size_t)size);
    out = (char*)XMalloc_System(cap);
    if (!out) return NULL;
    len = cap;
    if (XBase64_encode(data, (size_t)size, out, &len) != 0) {
        XFree_System(out);
        return NULL;
    }
    return out;
}
#endif /* XBase64_ON */

/** @brief 抓取回调状态（远程字节的「应用层网络栈」替身）。 */
typedef struct XqiFetchState
{
    int calls;             /**< 被调用次数（缓存断言用）。 */
    const uint8_t* data;   /**< 要返回的字节（借用，测试持有）。 */
    int size;              /**< 字节数。 */
    int lastType;          /**< 最近一次 type（回传断言）。 */
} XqiFetchState;

/** @brief 抓取回调：返回测试预置字节（计数）。 */
static bool xqi_fetcher(void* userData, int type, const char* url,
                        const uint8_t** outData, int* outSize)
{
    XqiFetchState* st = (XqiFetchState*)userData;
    if (!st || !url || !url[0] || !outData || !outSize) return false;
    st->calls++;
    st->lastType = type;
    *outData = st->data;
    *outSize = st->size;
    return st->data != NULL && st->size > 0;
}

/** @brief 提供者状态（镜像资源借用给文档层）。 */
typedef struct XqiProviderState
{
    int calls;          /**< 被调用次数。 */
    const XImage* image;/**< ImageResource 返回值（借用）。 */
    const char* text;   /**< 文本型返回值（借用）。 */
} XqiProviderState;

/** @brief 资源提供者：按类型回借用载荷（计数）。 */
static const void* xqi_provider(void* userData, int type, const char* url)
{
    XqiProviderState* st = (XqiProviderState*)userData;
    if (!st || !url || !url[0]) return NULL;
    st->calls++;
    if (type == XQI_IMAGE) return st->image;
    return st->text;
}

/* ==================== ① 三种本地路径画像 ==================== */

XQ_TEST(XMarkdownImageLoadAlign, fileSchemes)
{
    static const char* const kAbs = XQI_PATH("abs.png");
    XTextDocument* doc = XTextDocument_create();
    XTextDocument* doc2 = XTextDocument_create();
    const XImage* img;
    const XImage* again;
    char fileUrl[256];
    XQ_REQUIRE(doc != NULL && doc2 != NULL);
    if (!xqi_makePng(kAbs, 4, 3, 0xFFFF0000u)) {
        XQ_CHECK_MSG(false, "无法生成临时 PNG %s（环境限制）", kAbs);
        XClassDelete((XClass*)doc);
        XClassDelete((XClass*)doc2);
        return;
    }

    /* 绝对路径（Qt loadResource 的 toLocalFile 分支）。 */
    img = (const XImage*)XTextDocument_loadResource(doc, XQI_IMAGE, kAbs);
    xqi_expectImage(img, 4, 3, 0xFFFF0000u, "绝对路径");

    /* 「同 URL 只读一次」：二次命中同一缓存条目（指针同一）。
     * [B5] 命中的是**独立加载缓存**（m_loadCache），不再是 addResource
     * 的资源表——加载结果只落加载缓存。 */
    again = (const XImage*)XTextDocument_loadResource(doc, XQI_IMAGE, kAbs);
    XQ_CHECK_MSG((const void*)again == (const void*)img,
                 "二次加载应命中加载缓存（同指针）");
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 1);

    /* file:// URL（含三斜杠形态；另一文档 ⇒ 独立缓存键）。 */
    XSnprintf(fileUrl, sizeof(fileUrl), "file://%s", kAbs);
    img = (const XImage*)XTextDocument_loadResource(doc2, XQI_IMAGE, fileUrl);
    xqi_expectImage(img, 4, 3, 0xFFFF0000u, "file:// URL");

    /* 相对路径：按文档 baseUrl 解析（目录型 base：以 '/' 结尾 ⇒ 直接拼；
     * Qt 探针 `/tmp/` + `x.png` = `/tmp/x.png`）。 */
    {
        XTextDocument* doc3 = XTextDocument_create();
        XQ_CHECK(doc3 != NULL);
        if (doc3) {
            XTextDocument_setBaseUrl(doc3, XQI_BASE_DIR);
            img = (const XImage*)XTextDocument_loadResource(doc3, XQI_IMAGE,
                                                            XQI_NAME("abs.png"));
            xqi_expectImage(img, 4, 3, 0xFFFF0000u, "baseUrl 相对路径");
            XClassDelete((XClass*)doc3);
        }
    }

    /* baseUrl 是**文件 URL** ⇒ 按 QUrl::resolved 去文件名再拼（Qt 探针：
     * `file:///tmp/doc.md` + `x.png` = `file:///tmp/x.png`）。 */
    {
        XTextDocument* doc4 = XTextDocument_create();
        char baseUrl[256];
        XQ_CHECK(doc4 != NULL);
        if (doc4) {
            XSnprintf(baseUrl, sizeof(baseUrl), "file://%s",
                      XQI_PATH("doc.md"));
            XTextDocument_setBaseUrl(doc4, baseUrl);
            img = (const XImage*)XTextDocument_loadResource(doc4, XQI_IMAGE,
                                                            XQI_NAME("abs.png"));
            xqi_expectImage(img, 4, 3, 0xFFFF0000u, "file:// baseUrl 去文件名");
            XClassDelete((XClass*)doc4);
        }
    }

    /* 非目录型 base（无尾斜杠且无目录分隔）⇒ 按文件语义解析、不得当目录
     * （Qt：`/tmp` + `x.png` = `/x.png`，读不到）。 */
    {
        XTextDocument* doc5 = XTextDocument_create();
        XQ_CHECK(doc5 != NULL);
        if (doc5) {
            XTextDocument_setBaseUrl(doc5, "/tmp");
            XQ_CHECK_MSG(XTextDocument_loadResource(doc5, XQI_IMAGE,
                                                    XQI_NAME("abs.png")) == NULL,
                         "baseUrl 无尾斜杠应按文件解析，不得拼成 /tmp/…");
            XClassDelete((XClass*)doc5);
        }
    }

    /* 解码出的像素来自文件内容而非占位：换一张不同尺寸/颜色的文件，
       另一文档读到不同指纹（证明真解码）。 */
    xqi_remove(kAbs);
    if (xqi_makePng(kAbs, 2, 6, 0xFF00FF00u)) {
        img = (const XImage*)XTextDocument_loadResource(doc2, XQI_IMAGE, kAbs);
        xqi_expectImage(img, 2, 6, 0xFF00FF00u, "改写后的文件");
    }

    xqi_remove(kAbs);
    XClassDelete((XClass*)doc);
    XClassDelete((XClass*)doc2);
}

/* ==================== ② 缺失文件 ⇒ URL 原文占位 ==================== */

XQ_TEST(XMarkdownImageLoadAlign, missingFilePlaceholder)
{
    static const char* const kMissing = XQI_PATH("missing.png");
    XTextDocument* doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);
    xqi_remove(kMissing);

    /* 文档级入口：缺失 ⇒ NULL（不崩）。 */
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kMissing) == NULL);

    /* Markdown 导入：缺失 ⇒ URL 原文文本占位。 */
    {
        char md[512];
        XSnprintf(md, sizeof(md), "![alt](%s)", kMissing);
        XMarkdownParser_parse_utf8(md, doc, (int)XMarkdownDialect_GitHub);
        xqi_expectPlain(doc, kMissing, "缺失文件占位");
        XQ_EQ_I64(XTextDocument_fragmentCount(doc, 0), 1);
    }
    XClassDelete((XClass*)doc);
}

/* ==================== ③④ 抓取回调：成功 + 缓存 / 未注册占位 ==================== */

XQ_TEST(XMarkdownImageLoadAlign, fetcherCacheAndAbsence)
{
    static const char* const kPng = XQI_PATH("fetch.png");
    static const char* const kRemote = "https://example.invalid/q.png";
    XTextDocument* doc = XTextDocument_create();
    XqiFetchState st;
    uint8_t* png;
    int size = 0;
    char md[512];
    XQ_REQUIRE(doc != NULL);
    if (!xqi_makePng(kPng, 5, 2, 0xFF0000FFu)) {
        XQ_CHECK_MSG(false, "无法生成临时 PNG %s（环境限制）", kPng);
        XClassDelete((XClass*)doc);
        return;
    }
    png = xqi_readAll(kPng, &size);
    if (!png || size <= 0) {
        XQ_CHECK_MSG(false, "无法读取临时 PNG %s（环境限制）", kPng);
        xqi_remove(kPng);
        XClassDelete((XClass*)doc);
        return;
    }
    xqi_remove(kPng);

    /* ④ 未注册抓取回调：远程 URL 维持占位（B2 行为不变）。 */
    XSnprintf(md, sizeof(md), "![alt](%s)", kRemote);
    XMarkdownParser_parse_utf8(md, doc, (int)XMarkdownDialect_GitHub);
    xqi_expectPlain(doc, kRemote, "未注册 fetcher 占位");
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kRemote) == NULL);

    /* ③ 注册后：字节经 XImage_loadFromData 解码 ⇒ 落图片片段。 */
    XMemset(&st, 0, sizeof(st));
    st.data = png;
    st.size = size;
    XTextDocument_setResourceFetcher(doc, xqi_fetcher, &st);
    XQ_CHECK(XTextDocument_resourceFetcher(doc, NULL) == xqi_fetcher);
    XMarkdownParser_parse_utf8(md, doc, (int)XMarkdownDialect_GitHub);
    xqi_expectImageFragment(doc, kRemote, 5, 2, 0xFF0000FFu, "fetcher 命中");
    XQ_EQ_I64(st.calls, 1);
    XQ_EQ_I64(st.lastType, XQI_IMAGE);

    /* 重复导入同一文档：**导入器开场即 XTextDocument_clear（Qt import 的
     * doc->clear() 口径，XMarkdownParser.c:2670）**，而 clear 清空加载
     * 缓存（Qt d->clear()：qtextdocument_p.cpp:239 cachedResources.clear()）
     * ⇒ 二次导入会重抓（calls=2），结果仍正确。
     * [B5 口径变更] B3 旧断言 calls==1 依据的是「clear 不清资源表」；B5
     * 按 Qt 原文把缓存与 clear 生命周期对齐，旧断言同步改为 2（权威锁是
     * Qt 原文行号，不是旧实现行为）。 */
    XMarkdownParser_parse_utf8(md, doc, (int)XMarkdownDialect_GitHub);
    xqi_expectImageFragment(doc, kRemote, 5, 2, 0xFF0000FFu, "fetcher 二次导入");
    XQ_EQ_I64(st.calls, 2);
    /* 不走导入器（不 clear）的重复加载 ⇒ 命中加载缓存、不再抓取。 */
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kRemote) != NULL);
    XQ_EQ_I64(st.calls, 2);

    /* 移除登记项**不清加载缓存**（Qt 两表分立：addResource 只是
     * `resources.insert(name, QVariant())`（qtextdocument.cpp:2189-2194），
     * 无效变体在 `resources.value(url)` 判无效后**继续查
     * cachedResources**（:2155-2157）⇒ 缓存照旧可见、同 URL 不再抓取。
     * 「移除联动清缓存」是 X 自加扩展（2026-11-26 已按 Qt 删除）。 */
    XTextDocument_addResource(doc, XQI_IMAGE, kRemote, NULL);
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 1);
    XTextDocument_setResourceFetcher(doc, NULL, NULL);
    XQ_CHECK(XTextDocument_resourceFetcher(doc, NULL) == NULL);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kRemote) != NULL);
    XQ_EQ_I64(st.calls, 2); /* 缓存命中，未重抓。 */
    /* 失效缓存归 clear（Qt d->clear：qtextdocument_p.cpp:239
     * `cachedResources.clear()`）⇒ 清后同 URL 无路可走（fetcher 已卸、
     * 登记项已移除）⇒ 如从未加载过。 */
    XTextDocument_clear(doc);
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 0);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kRemote) == NULL);

    XFree_System(png);
    XClassDelete((XClass*)doc);
}

/* ==================== ⑤ provider 优先于内置文件加载 ==================== */

XQ_TEST(XMarkdownImageLoadAlign, providerPriority)
{
    static const char* const kFile = XQI_PATH("prio.png");
    XTextDocument* doc = XTextDocument_create();
    XImage providerImg;
    XqiProviderState docProv;
    XqiProviderState defProv;
    const XImage* hit;
    XQ_REQUIRE(doc != NULL);
    if (!xqi_makePng(kFile, 4, 3, 0xFFFF0000u)) {
        XQ_CHECK_MSG(false, "无法生成临时 PNG %s（环境限制）", kFile);
        XClassDelete((XClass*)doc);
        return;
    }
    XImage_init_ex(&providerImg, 7, 5, XImageFormat_ARGB32);
    XImage_fill(&providerImg, 0xFF00FFFFu);

    /* ⑤ 文档级 provider 存在 ⇒ 文件虽可读也走 provider（Qt 语义上
       provider 是 loadResource 未命中后的补充；本框架按任务书口径把
       provider 放在内置文件加载之前——行为由本用例锁定）。 */
    XMemset(&docProv, 0, sizeof(docProv));
    docProv.image = &providerImg;
    XTextDocument_setResourceProvider(doc, xqi_provider, &docProv);
    hit = (const XImage*)XTextDocument_loadResource(doc, XQI_IMAGE, kFile);
    xqi_expectImage(hit, 7, 5, 0xFF00FFFFu, "文档级 provider 优先");
    XQ_EQ_I64(docProv.calls, 1);
    /* provider 载荷不进缓存（Qt：provider 结果不自动进 cachedResources）：
       再取一次仍问 provider。 */
    hit = (const XImage*)XTextDocument_loadResource(doc, XQI_IMAGE, kFile);
    xqi_expectImage(hit, 7, 5, 0xFF00FFFFu, "provider 二次");
    XQ_EQ_I64(docProv.calls, 2);

    /* 默认 provider 只在本文档没设 provider 时被问（择一）。 */
    XMemset(&defProv, 0, sizeof(defProv));
    defProv.image = &providerImg;
    XTextDocument_setDefaultResourceProvider(xqi_provider, &defProv);
    XTextDocument_setResourceProvider(doc, NULL, NULL);
    hit = (const XImage*)XTextDocument_loadResource(doc, XQI_IMAGE, kFile);
    xqi_expectImage(hit, 7, 5, 0xFF00FFFFu, "默认 provider");
    XQ_EQ_I64(defProv.calls, 1);

    /* 两者都不设 ⇒ 落到内置文件加载（4×3 红）。 */
    XTextDocument_setDefaultResourceProvider(NULL, NULL);
    hit = (const XImage*)XTextDocument_loadResource(doc, XQI_IMAGE, kFile);
    xqi_expectImage(hit, 4, 3, 0xFFFF0000u, "无 provider ⇒ 文件");

    xqi_remove(kFile);
    XClassDeinit((XClass*)&providerImg);
    XClassDelete((XClass*)doc);
}

/* ==================== ⑥ 解码失败 ⇒ 占位（不入缓存） ==================== */

XQ_TEST(XMarkdownImageLoadAlign, decodeFailurePlaceholder)
{
    static const char* const kBad = XQI_PATH("bad.png");
    static const char* const kRemote = "https://example.invalid/bad.png";
    static const uint8_t kGarbage[8] = {0x00, 0x01, 0x02, 0x03,
                                        0x04, 0x05, 0x06, 0x07};
    XTextDocument* doc = XTextDocument_create();
    XqiFetchState st;
    char md[512];
    XQ_REQUIRE(doc != NULL);

    /* 本地文件：非图像字节 ⇒ 解码失败 ⇒ NULL（不崩）；按 Qt 口径坏字节
     * 入表当「已尝试」备忘录 ⇒ 文件只读一次（无法直接计数读取，这里锁
     * 「重复查询仍判缺资源且不崩」）。 */
    if (!xqi_writeText(kBad, "not an image")) {
        XQ_CHECK_MSG(false, "无法写临时文件 %s（环境限制）", kBad);
        XClassDelete((XClass*)doc);
        return;
    }
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kBad) == NULL);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kBad) == NULL);

    /* 抓取回调：字节取得但解码失败 ⇒ 占位，且**不再重抓**。
       Qt 6.8 qtextdocument.cpp:2334-2352 在图像解码失败后 r 仍是非空
       QByteArray，照样 cachedResources.insert ⇒ 同一 URL 的 loader 只被调
       一次（本机 Qt 6.8.0 探针 loader 计数=1）；本层用 rawBytes 备忘录
       复刻该口径。 */
    XMemset(&st, 0, sizeof(st));
    st.data = kGarbage;
    st.size = (int)sizeof(kGarbage);
    XTextDocument_setResourceFetcher(doc, xqi_fetcher, &st);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kRemote) == NULL);
    XQ_EQ_I64(st.calls, 1);
    /* 已尝试 ⇒ 后续查询直接判缺资源，fetcher 调用数不增。 */
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kRemote) == NULL);
    XQ_EQ_I64(st.calls, 1);

    XSnprintf(md, sizeof(md), "![alt](%s)", kRemote);
    XMarkdownParser_parse_utf8(md, doc, (int)XMarkdownDialect_GitHub);
    xqi_expectPlain(doc, kRemote, "解码失败占位");
    /* [B5 口径变更] 导入器开场 clear 清加载缓存（Qt 同：qtextdocument_p.cpp
     * :239）⇒ 备忘录随 clear 失效、本次导入重抓一次（calls 1→2）；坏字节
     * 在新文档状态下重新记备忘录（导入后再查不再抓，见下文断言）。 */
    XQ_EQ_I64(st.calls, 2);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kRemote) == NULL);
    XQ_EQ_I64(st.calls, 2);

    xqi_remove(kBad);
    XClassDelete((XClass*)doc);
}

/* ==================== ⑦ 浏览器委托 = 文档入口（同字节/同错误） ==================== */

XQ_TEST(XMarkdownImageLoadAlign, browserDelegatesDocument)
{
    static const char* const kHtml = XQI_PATH("res.html");
    static const char* const kPng = XQI_PATH("res.png");
    static const char* const kMissing = XQI_PATH("res_missing.bin");
    static const char kBody[] = "<b>res</b>";
    XTextDocument* doc = XTextDocument_create();
    XTextBrowser* browser = XTextBrowser_create(NULL, 0);
    XTextDocument* bdoc = NULL;
    const char* docText;
    XVariant* res = NULL;
    XQ_CHECK(doc != NULL && browser != NULL);
    if (!doc || !browser) goto cleanup;
    bdoc = XTextEdit_document((const XTextEdit*)browser);
    XQ_CHECK(bdoc != NULL);
    if (!bdoc) goto cleanup;

    /* 文本型：浏览器与文档入口读到同一字节。 */
    if (xqi_writeText(kHtml, kBody)) {
        docText = (const char*)XTextDocument_loadResource(doc, XQI_HTML, kHtml);
        XQ_EQ_STR(docText, kBody);
        res = XTextBrowser_loadResource(browser, XQI_HTML, kHtml);
        XQ_CHECK(res != NULL);
        if (res) {
            const XString* text = XString_fromVariant_const(res);
            XQ_CHECK(text != NULL);
            if (text) XQ_EQ_STR(XString_toUtf8(text), kBody);
            XClassDelete((XClass*)res);
            res = NULL;
        }
    } else {
        XQ_CHECK_MSG(false, "无法写临时文件 %s（环境限制）", kHtml);
    }

    /* 图片型：两路解出的像素一致。 */
    if (xqi_makePng(kPng, 3, 9, 0xFF102030u)) {
        xqi_expectImage((const XImage*)XTextDocument_loadResource(doc,
                                                                 XQI_IMAGE,
                                                                 kPng),
                        3, 9, 0xFF102030u, "文档入口图片");
        res = XTextBrowser_loadResource(browser, XQI_IMAGE, kPng);
        XQ_CHECK(res != NULL);
        if (res) {
            xqi_expectImage(XImage_fromVariant(res), 3, 9, 0xFF102030u,
                            "浏览器委托图片");
            XClassDelete((XClass*)res);
            res = NULL;
        }
    } else {
        XQ_CHECK_MSG(false, "无法生成临时 PNG %s（环境限制）", kPng);
    }

    /* 错误路径一致：同一文档/浏览器对缺失资源都给 NULL（同实现）。 */
    XQ_CHECK(XTextDocument_loadResource(bdoc, XQI_IMAGE, kMissing) == NULL);
    XQ_CHECK(XTextBrowser_loadResource(browser, XQI_IMAGE, kMissing) == NULL);

    /* searchPaths：既有 HtmlResource 行为不变（相对名拼 searchPath）。 */
    {
        XStringList* paths = XStringList_create();
        XQ_CHECK(paths != NULL);
        if (paths) {
            XStringList_push_back_utf8(paths, XQI_BASE_DIR);
            XTextBrowser_setSearchPaths(browser, paths);
            XClassDelete((XClass*)paths);
        }
    }
    res = XTextBrowser_loadResource(browser, XQI_HTML, XQI_NAME("res.html"));
    XQ_CHECK(res != NULL);
    if (res) {
        const XString* text = XString_fromVariant_const(res);
        XQ_CHECK(text != NULL);
        if (text) XQ_EQ_STR(XString_toUtf8(text), kBody);
        XClassDelete((XClass*)res);
        res = NULL;
    }

cleanup:
    xqi_remove(kHtml);
    xqi_remove(kPng);
    if (doc) XClassDelete((XClass*)doc);
    if (browser) XClassDelete((XClass*)browser);
}

/* ==================== ⑧ data: URL 载荷解码（B5） ==================== */

XQ_TEST(XMarkdownImageLoadAlign, dataUrlBase64Image)
{
#if XBase64_ON
    static const char* const kPng = XQI_PATH("dataurl.png");
    XTextDocument* doc = XTextDocument_create();
    uint8_t* png;
    int size = 0;
    char* b64;
    char* url;
    size_t urlCap;
    const XImage* img;
    const XImage* again;
    char md[2048];
    XQ_REQUIRE(doc != NULL);
    if (!xqi_makePng(kPng, 4, 3, 0xFFFF0000u)) {
        XQ_CHECK_MSG(false, "无法生成临时 PNG %s（环境限制）", kPng);
        XClassDelete((XClass*)doc);
        return;
    }
    png = xqi_readAll(kPng, &size);
    xqi_remove(kPng);
    if (!png || size <= 0) {
        XQ_CHECK_MSG(false, "无法读取临时 PNG（环境限制）");
        XClassDelete((XClass*)doc);
        return;
    }
    b64 = xqi_base64(png, size);
    XFree_System(png);
    if (!b64) {
        XQ_CHECK_MSG(false, "Base64 编码失败（环境限制）");
        XClassDelete((XClass*)doc);
        return;
    }
    urlCap = XStrlen(b64) + 64;
    url = (char*)XMalloc_System(urlCap);
    XQ_REQUIRE(url != NULL);
    if (!url) {
        XFree_System(b64);
        XClassDelete((XClass*)doc);
        return;
    }
    XSnprintf(url, urlCap, "data:image/png;base64,%s", b64);
    XFree_System(b64);

    /* ① 文档级入口：data:image/png;base64 解码成功，像素来自 PNG 内容
     * （4×3 红）——不是占位。 */
    img = (const XImage*)XTextDocument_loadResource(doc, XQI_IMAGE, url);
    xqi_expectImage(img, 4, 3, 0xFFFF0000u, "data: base64 图像");
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 1);
    /* 同 URL 再取 ⇒ 命中加载缓存（同指针、不再解码）。 */
    again = (const XImage*)XTextDocument_loadResource(doc, XQI_IMAGE, url);
    XQ_CHECK_MSG((const void*)again == (const void*)img,
                 "data: 同 URL 二次加载应命中加载缓存");
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 1);

    /* ①b Markdown 导入 `![](data:…)` ⇒ 落图片片段（渲染路径同普通图片），
     * imageName 即 URL 原文。注意导入器开场 clear 会清缓存（Qt 同），
     * 故这里只断言结果正确。 */
    XSnprintf(md, sizeof(md), "![alt](%s)", url);
    XMarkdownParser_parse_utf8(md, doc, (int)XMarkdownDialect_GitHub);
    xqi_expectImageFragment(doc, url, 4, 3, 0xFFFF0000u, "data: 导入图片");

    /* ①c scheme/后缀大小写不敏感（QUrl scheme() 已小写归一；Qt 的
     * `;base64` 判定用 CaseInsensitive，qdataurl.cpp:42）。载荷本身是
     * 大小写敏感的 base64 字母表，**必须原样保留**——这里只改 scheme 与
     * 标记的大小写。 */
    {
        char* upper = (char*)XMalloc_System(urlCap);
        XQ_CHECK(upper != NULL);
        if (upper) {
            const char* comma = XStrchr(url, ',');
            size_t n = 0;
            size_t hdrBytes;
            XQ_CHECK(comma != NULL);
            if (comma) {
                hdrBytes = (size_t)(comma - (url + 5));
                XMemcpy(upper, "DATA:", 5);
                n = 5;
                /* 头段原样拷贝后把尾部 `;base64` 改成 `;BASE64`（若有）。 */
                XMemcpy(upper + n, url + 5, hdrBytes);
                n += hdrBytes;
                if (hdrBytes >= 7) {
                    char* tail = upper + n - 7;
                    XMemcpy(tail, ";BASE64", 7);
                }
                /* 逗号起（含载荷）原样追加。 */
                XMemcpy(upper + n, comma, XStrlen(comma) + 1);
            }
            {
                XTextDocument* doc2 = XTextDocument_create();
                XQ_CHECK(doc2 != NULL);
                if (doc2 && comma) {
                    img = (const XImage*)XTextDocument_loadResource(
                        doc2, XQI_IMAGE, upper);
                    xqi_expectImage(img, 4, 3, 0xFFFF0000u,
                                    "DATA:…;BASE64 大写");
                    XClassDelete((XClass*)doc2);
                } else if (doc2) {
                    XClassDelete((XClass*)doc2);
                }
            }
            XFree_System(upper);
        }
    }

    /* ①d 文本型 data:（percent 解码 + 缺省 mime）：`data:,hello%20world`
     * ⇒ 文本 "hello world"；`data:text/plain;a=b,abc` 头段被剥离。 */
    {
        const char* text = (const char*)XTextDocument_loadResource(
            doc, XQI_HTML, "data:,hello%20world");
        XQ_EQ_STR(text, "hello world");
    }
    {
        const char* text = (const char*)XTextDocument_loadResource(
            doc, XQI_HTML, "data:text/plain;charset=utf-8,abc");
        XQ_EQ_STR(text, "abc");
    }

    XFree_System(url);
    XClassDelete((XClass*)doc);
#else
    /* 裁剪构型（XBase64_ON=0）：无 Base64 解码器 ⇒ `;base64` 载荷按缺资源
     * 处理（XTextDocument.c 的 xtd_base64Decode 降级分支），不崩。 */
    {
        XTextDocument* doc = XTextDocument_create();
        XQ_REQUIRE(doc != NULL);
        XQ_CHECK(XTextDocument_loadResource(
                     doc, XQI_IMAGE, "data:image/png;base64,AAAA") == NULL);
        XClassDelete((XClass*)doc);
    }
#endif
}

/* ==================== ⑨ data: 非法载荷 ⇒ 占位不崩 ==================== */

XQ_TEST(XMarkdownImageLoadAlign, dataUrlInvalidPayload)
{
    XTextDocument* doc = XTextDocument_create();
    char md[512];
    XQ_REQUIRE(doc != NULL);

    /* ② 非法 base64（含非字母表字符）⇒ 解码失败 ⇒ NULL（不崩）；同一
     * URL 再次查询仍 NULL（失败不缓存备忘录也一致：本层严格档整块失败，
     * 不产生半截字节）。 */
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE,
                                        "data:image/png;base64,@@@@") == NULL);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE,
                                        "data:image/png;base64,@@@@") == NULL);
    /* 合法 base64 但不是图像字节 ⇒ 图像解码失败 ⇒ NULL + 「已尝试」
     * 备忘录（同 URL 不再重复解码，缓存计数仍为 1）。
     * XBase64_ON=0 的裁剪构型无解码器 ⇒ 该 URL 走「非 data: 可解」路径、
     * 不写备忘录（XTextDocument.c 的 xtd_base64Decode 降级分支），计数
     * 断言只在有解码器时成立。 */
#if XBase64_ON
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE,
                                        "data:image/png;base64,AAAA") == NULL);
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 1);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE,
                                        "data:image/png;base64,AAAA") == NULL);
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 1);
#else
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE,
                                        "data:image/png;base64,AAAA") == NULL);
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 0);
#endif

    /* 空载荷 / 无逗号 / 带 host 的 data:// 一律按缺资源。 */
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, "data:,") == NULL);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE,
                                        "data:image/png;base64") == NULL);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE,
                                        "data://host/a.png") == NULL);
#if XBase64_ON
    XQ_CHECK(XTextDocument_loadCacheCount(doc) == 1);
#else
    XQ_CHECK(XTextDocument_loadCacheCount(doc) == 0);
#endif

    /* Markdown 导入：坏 data: ⇒ URL 原文占位（不崩、不吞内容）。 */
    XSnprintf(md, sizeof(md), "![alt](%s)", "data:image/png;base64,@@@@");
    XMarkdownParser_parse_utf8(md, doc, (int)XMarkdownDialect_GitHub);
    xqi_expectPlain(doc, "data:image/png;base64,@@@@", "坏 data: 占位");

    XClassDelete((XClass*)doc);
}

/* ==================== ⑩ 加载缓存与资源表分离（B5 根修） ==================== */

XQ_TEST(XMarkdownImageLoadAlign, loadCacheSeparatedFromTable)
{
    static const char* const kRemote = "https://example.invalid/sep.png";
    static const char* const kPng = XQI_PATH("sep.png");
    XTextDocument* doc = XTextDocument_create();
    XqiFetchState st;
    uint8_t* png;
    int size = 0;
    int i;
    char name[32];
    const XImage* img;
    const XImage* again;
    XQ_REQUIRE(doc != NULL);
    if (!xqi_makePng(kPng, 3, 2, 0xFF00FF00u)) {
        XQ_CHECK_MSG(false, "无法生成临时 PNG %s（环境限制）", kPng);
        XClassDelete((XClass*)doc);
        return;
    }
    png = xqi_readAll(kPng, &size);
    xqi_remove(kPng);
    if (!png || size <= 0) {
        XQ_CHECK_MSG(false, "无法读取临时 PNG（环境限制）");
        XClassDelete((XClass*)doc);
        return;
    }

    /* ④ 先登记 16 条（旧定长表的容量档；addResource 自 2026-11-26 起
     * **无上限**，对齐 Qt resources 的 QMap，qtextdocument_p.h:337）：
     * 16 条全部可查，第 17 条也应可查（改前「表满静默丢弃」已删除）。 */
    for (i = 0; i < XTD_MAX_RESOURCES; ++i) {
        XSnprintf(name, sizeof(name), "res%02d", i);
        XTextDocument_addResource(doc, XQI_HTML, name, "body");
        XQ_EQ_STR((const char*)XTextDocument_resource(doc, XQI_HTML, name),
                  "body");
    }
    XTextDocument_addResource(doc, XQI_HTML, "resOverflow", "x");
    XQ_CHECK_MSG(XTextDocument_resource(doc, XQI_HTML, "resOverflow") != NULL,
                 "资源表无上限（Qt QMap 语义）：第 17 条应可查");

    /* ④b 资源表已有 16 条登记项时 loadResource 仍工作：抓取一次 +
     * 落**独立加载缓存**，重复加载不再抓（旧实现会因表满而反复抓取）。 */
    XMemset(&st, 0, sizeof(st));
    st.data = png;
    st.size = size;
    XTextDocument_setResourceFetcher(doc, xqi_fetcher, &st);
    img = (const XImage*)XTextDocument_loadResource(doc, XQI_IMAGE, kRemote);
    xqi_expectImage(img, 3, 2, 0xFF00FF00u, "有登记项时加载");
    XQ_EQ_I64(st.calls, 1);
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 1);
    again = (const XImage*)XTextDocument_loadResource(doc, XQI_IMAGE, kRemote);
    XQ_CHECK_MSG((const void*)again == (const void*)img,
                 "有登记项时二次加载应命中加载缓存（同指针）");
    XQ_EQ_I64(st.calls, 1);

    /* ④c 加载结果**不进**用户资源表（两表分立：Qt resources vs
     * cachedResources）：表内仍是 17 条用户登记项（16 + resOverflow）。 */
    XQ_CHECK_MSG(XTextDocument_resource(doc, XQI_IMAGE, kRemote) != NULL,
                 "resource() 经加载缓存可见");
    XQ_CHECK_MSG(XTextDocument_resource(doc, XQI_HTML, "res00") != NULL,
                 "用户登记项不受加载影响");
    /* 移除登记项**不**动加载缓存（Qt 口径：addResource 只 insert 无效
     * 变体，resource() 判无效后继续查 cachedResources，
     * qtextdocument.cpp:2189-2194 / :2155-2157）⇒ 同 URL 仍命中缓存、
     * 不重抓；失效缓存要走 clear()（qtextdocument_p.cpp:239）。 */
    XTextDocument_addResource(doc, XQI_IMAGE, kRemote, NULL);
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 1);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kRemote) != NULL);
    XQ_EQ_I64(st.calls, 1);
    XTextDocument_clear(doc);
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 0);
    XTextDocument_loadResource(doc, XQI_IMAGE, kRemote);
    XQ_EQ_I64(st.calls, 2);

    XFree_System(png);
    XClassDelete((XClass*)doc);
}

/* ==================== ⑪ clear 清加载缓存（Qt d->clear 同口径） ==================== */

XQ_TEST(XMarkdownImageLoadAlign, clearEmptiesLoadCache)
{
    static const char* const kRemote = "https://example.invalid/clr.png";
    static const char* const kPng = XQI_PATH("clr.png");
    XTextDocument* doc = XTextDocument_create();
    XqiFetchState st;
    uint8_t* png;
    int size = 0;
    char md[512];
    XQ_REQUIRE(doc != NULL);
    if (!xqi_makePng(kPng, 2, 2, 0xFF0000FFu)) {
        XQ_CHECK_MSG(false, "无法生成临时 PNG %s（环境限制）", kPng);
        XClassDelete((XClass*)doc);
        return;
    }
    png = xqi_readAll(kPng, &size);
    xqi_remove(kPng);
    if (!png || size <= 0) {
        XQ_CHECK_MSG(false, "无法读取临时 PNG（环境限制）");
        XClassDelete((XClass*)doc);
        return;
    }
    XMemset(&st, 0, sizeof(st));
    st.data = png;
    st.size = size;
    XTextDocument_setResourceFetcher(doc, xqi_fetcher, &st);

    /* 加载两次 ⇒ 只抓一次、缓存 1 条。 */
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kRemote) != NULL);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kRemote) != NULL);
    XQ_EQ_I64(st.calls, 1);
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 1);

    /* ⑤ clear ⇒ 加载缓存清空（Qt d->clear：qtextdocument_p.cpp:239
     * cachedResources.clear()），再次加载会重抓。 */
    XTextDocument_clear(doc);
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 0);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kRemote) != NULL);
    XQ_EQ_I64(st.calls, 2);

    /* ⑤b **公开 clear 连 addResource 登记表一起清**（qtextdocument.cpp:
     * 371-376 = `d->clear(); d->resources.clear();`；2026-11-23 C10 对齐）。
     * 内部装载路径（setPlainText/setHtml/Markdown 解析）走私有 d->clear
     * 口径 ⇒ 登记表保留（Qt setPlainText/setHtml 同；Markdown importer 在
     * Qt 调公开 clear，X 保留登记表属内部差异，另行登记）。 */
    XTextDocument_addResource(doc, XQI_HTML, "keep", "kept");
    XTextDocument_clear(doc);
    XQ_CHECK_MSG(XTextDocument_resource(doc, XQI_HTML, "keep") == NULL,
                 "公开 clear 应清 addResource 登记表（Qt 口径）");
    XTextDocument_addResource(doc, XQI_HTML, "keep2", "kept2");
    XTextDocument_setPlainText(doc, "x");
    XQ_EQ_STR((const char*)XTextDocument_resource(doc, XQI_HTML, "keep2"),
              "kept2");
    XTextDocument_setHtml(doc, "<p>y</p>");
    XQ_EQ_STR((const char*)XTextDocument_resource(doc, XQI_HTML, "keep2"),
              "kept2");

    /* ⑤c Markdown 导入路径（导入器开场 clear）⇒ 每次导入都重抓（Qt
     * qtextmarkdownimporter.cpp:138 同款），结果仍正确。 */
    XSnprintf(md, sizeof(md), "![alt](%s)", kRemote);
    XMarkdownParser_parse_utf8(md, doc, (int)XMarkdownDialect_GitHub);
    xqi_expectImageFragment(doc, kRemote, 2, 2, 0xFF0000FFu, "clear 后导入");
    XQ_EQ_I64(st.calls, 3);

    /* ⑤d QPlainTextEdit::clear 同 Qt 公开 clear 口径（QWidgetTextControl::
     * clear → doc->clear() ⇒ 资源登记表一并清；2026-11-23 C10）。 */
    {
        XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
        XTextDocument* pd;
        XQ_REQUIRE(pte != NULL);
        pd = XPlainTextEdit_document(pte);
        XQ_REQUIRE(pd != NULL);
        XTextDocument_addResource(pd, XQI_HTML, "pteKeep", "v");
        XPlainTextEdit_clear(pte);
        XQ_CHECK_MSG(XTextDocument_resource(pd, XQI_HTML, "pteKeep") == NULL,
                     "QPlainTextEdit::clear 应清资源登记表（Qt 口径）");
        XClassDelete((XClass*)pte);
    }

    XFree_System(png);
    XClassDelete((XClass*)doc);
}

/* ==================== ⑫ baseUrl 解析进缓存键（B5 复核项） ==================== */

XQ_TEST(XMarkdownImageLoadAlign, baseUrlResolvesCacheKey)
{
    static const char* const kDirA = XQI_DIR("a") "/";
    static const char* const kDirB = XQI_DIR("b") "/";
    static const char* const kName = "same.png";
    char pathA[512];
    char pathB[512];
    XTextDocument* doc = XTextDocument_create();
    const XImage* img;
    XQ_REQUIRE(doc != NULL);
    XSnprintf(pathA, sizeof(pathA), "%s%s", kDirA, kName);
    XSnprintf(pathB, sizeof(pathB), "%s%s", kDirB, kName);
    xqi_ensureDir(kDirA);
    xqi_ensureDir(kDirB);
    if (!xqi_makePng(pathA, 1, 1, 0xFFFF0000u) ||
        !xqi_makePng(pathB, 1, 1, 0xFF00FF00u)) {
        XQ_CHECK_MSG(false, "无法生成临时 PNG（环境限制）");
        xqi_remove(pathA);
        xqi_remove(pathB);
        xqi_removeDir(kDirA);
        xqi_removeDir(kDirB);
        XClassDelete((XClass*)doc);
        return;
    }

    /* 复核场景（Qt 6.8.0 探针：红 → 绿）：baseUrl=/a/ 载入 same.png 得红；
     * 切到 /b/ 后同一相对名必须重新解析到 /b/same.png（绿）。
     * Qt 的键是 `d->baseUrl.resolved(name)`（qtextdocument.cpp:2154），
     * 换 base 后键不同 ⇒ 不会命中旧条目。 */
    XTextDocument_setBaseUrl(doc, kDirA);
    img = (const XImage*)XTextDocument_loadResource(doc, XQI_IMAGE, kName);
    xqi_expectImage(img, 1, 1, 0xFFFF0000u, "baseUrl=/a/ 的红图");
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 1);

    XTextDocument_setBaseUrl(doc, kDirB);
    img = (const XImage*)XTextDocument_loadResource(doc, XQI_IMAGE, kName);
    xqi_expectImage(img, 1, 1, 0xFF00FF00u, "换 base 后应为 /b/ 的绿图");
    XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 2);

    /* resource() 与 loadResource 同键口径：换回 /a/ 命中旧条目（同指针），
     * 不新增条目（Qt：解析后的键仍在 cachedResources 里）。 */
    {
        const XImage* a1 = (const XImage*)XTextDocument_resource(
            doc, XQI_IMAGE, kName);
        XTextDocument_setBaseUrl(doc, kDirA);
        {
            const XImage* a2 = (const XImage*)XTextDocument_resource(
                doc, XQI_IMAGE, kName);
            xqi_expectImage(a2, 1, 1, 0xFFFF0000u, "换回 /a/ 命中旧红图");
            (void)a1;
            XQ_EQ_I64(XTextDocument_loadCacheCount(doc), 2);
        }
    }

    /* 无尾斜杠的目录型 base 当文件处理（Qt 探针 `/tmp/a + x.png` =
     * `/tmp/x.png`）：Key 由目录部分求，故这里只断言不崩且不误命中。 */
    {
        char baseNoSlash[512];
        XSnprintf(baseNoSlash, sizeof(baseNoSlash), "%s", kDirA);
        baseNoSlash[XStrlen(baseNoSlash) - 1] = '\0';
        XTextDocument_setBaseUrl(doc, baseNoSlash);
        XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, kName) == NULL);
    }

    xqi_remove(pathA);
    xqi_remove(pathB);
    xqi_removeDir(kDirA);
    xqi_removeDir(kDirB);
    XClassDelete((XClass*)doc);
}

/* ==================== ⑬ data: 细节口径（B5 复核项） ==================== */

XQ_TEST(XMarkdownImageLoadAlign, dataUrlEdgeSemantics)
{
    XTextDocument* doc = XTextDocument_create();
    XQ_REQUIRE(doc != NULL);

    /* (a) 空 host 的 `data:///x,abc` 受理（Qt 只拒 host 非空者，
     * qdataurl.cpp:20）；载荷 "abc"。host 非空的 data://host/a.png 仍拒
     * （见 dataUrlInvalidPayload）。 */
    XQ_EQ_STR((const char*)XTextDocument_loadResource(
                  doc, XQI_HTML, "data:///x,abc"), "abc");

    /* (b) percent 解码产出内嵌 NUL 时，逗号查找必须按长度（Qt 探针：
     * `data:text/plain,%00abc,def` 的 QByteArray 为 8 字节
     * `00 61 62 63 2C 64 65 66`）。本层文本视图按首个 NUL 截断（既有
     * 口径），故用「NUL 在首个逗号之前」的形态断言可观察结果：
     * `data:%00x,abc` ⇒ 头段 "\0x"、载荷 "abc" ⇒ 文本 "abc"；
     * 旧实现（XStrchr）会在 NUL 处截断、判无逗号 ⇒ 返回 NULL。 */
    XQ_EQ_STR((const char*)XTextDocument_loadResource(
                  doc, XQI_HTML, "data:%00x,abc"), "abc");
    /* 复核给出的原串：首个逗号在 %00 **之前**（"text/plain," 后即载荷）；
     * 本层文本视图是 C 串，内嵌 NUL 之后不可见（既有口径），但载荷确实
     * 取到并缓存 ⇒ 返回静态空串而非 NULL（命中/缺失可区分；Qt 侧对应
     * 非空 QByteArray 8 字节）。旧实现会在 NUL 处截断逗号查找，但本串的
     * 逗号在 NUL 之前，故此项主要锁「已缓存 + 非 NULL」。 */
    {
        const char* v = (const char*)XTextDocument_loadResource(
            doc, XQI_HTML, "data:text/plain,%00abc,def");
        XQ_CHECK_MSG(v != NULL, "内嵌 NUL 的载荷应命中（非 NULL）");
        if (v) XQ_EQ_STR(v, "");
        XQ_CHECK_MSG(XTextDocument_loadCacheCount(doc) >= 2,
                     "内嵌 NUL 的原串应已按长度切分并写入缓存");
    }

    XClassDelete((XClass*)doc);
}

/* ==================== 安全边界：NULL / 空 / 超长 URL ==================== */

XQ_TEST(XMarkdownImageLoadAlign, safetyBoundaries)
{
    XTextDocument* doc = XTextDocument_create();
    static char longUrl[4096];
    XQ_REQUIRE(doc != NULL);
    XQ_CHECK(XTextDocument_loadResource(NULL, XQI_IMAGE, "/tmp/x.png") == NULL);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, NULL) == NULL);
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, "") == NULL);
    XQ_CHECK(XTextDocument_loadResource(doc, 0, "/tmp/x.png") == NULL);
    XMemset(longUrl, 'a', sizeof(longUrl) - 1);
    longUrl[sizeof(longUrl) - 1] = '\0';
    XQ_CHECK(XTextDocument_loadResource(doc, XQI_IMAGE, longUrl) == NULL);
    /* 空 URL 的 Markdown 图片：`![](alt)` ⇒ alt 原文占位。 */
    XMarkdownParser_parse_utf8("![alt]()", doc, (int)XMarkdownDialect_GitHub);
    xqi_expectPlain(doc, "alt", "空目的地占位");
    XClassDelete((XClass*)doc);
}

#endif /* XDEVICE_ON && XDEVICE_FILE_ON */
#endif /* XGUI_ON && XTEXTDOCUMENT_ON && XTEXTBROWSER_ON */
