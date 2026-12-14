/**
 * @file       XMessageHandlerAlignTest.c
 * @brief      XMessageHandler × Qt 6.8 qInstallMessageHandler 对齐契约测试
 *             （含 XErrorMessage::qtHandler 移植项）。
 * @details    对齐依据：
 *             - Qt 6.8 `qlogging.h`：
 *               `typedef void (*QtMessageHandler)(QtMsgType,
 *                const QMessageLogContext &, const QString &)`；
 *               `QtMessageHandler qInstallMessageHandler(QtMessageHandler)`。
 *               `QtMsgType` 本机 Qt 6.8.0 C++ 探针实测值为
 *               Debug=0 / Warning=1 / Critical=2 / Fatal=3 / Info=4
 *               （Qt 6.x 把 Info 排在 Fatal 之后）。
 *             - Qt 6.8 `qlogging.cpp:2338-2345`：`qInstallMessageHandler`
 *               原子换手并**返回旧处理器**；装 NULL 恢复默认。
 *             - Qt 6.8 `qlogging.cpp:2077-2100`：`qt_message_print` 用
 *               grab/ungrab 防处理器重入——处理器内再写日志不得递归。
 *             - Qt 6.8 `qerrormessage.cpp:329-338`：`QErrorMessage::qtHandler`
 *               惰性创建单例、`qInstallMessageHandler(jump)` 并保存原处理器。
 *             - Qt 6.8 `qerrormessage.cpp:190-221`（jump）：非 default 类别
 *               不显示、`metFatal` 卡子、显示后经 qScopeGuard 转发原处理器。
 *
 *             本文件锁五件事（对应任务书验收 ①~⑤；另附 qtHandler 类别/
 *             标题/非主线程/转发顺序分支）：
 *             ① install 返回旧处理器、卸载恢复安装前状态；
 *             ② dispatch 三型（Debug/Warning/Critical）回调的 type/message/
 *                context/userData 正确（另含 Info 上下文与重入闸）；
 *             ③ 不装处理器时默认输出逐字不变（捕捉 stdout——本框架的
 *                XPrintf 写 stdout，不是 stderr；装了处理器后原输出**仍然
 *                保留**，这是本库「处理器=旁路观察者」的既定口径）；
 *             ④ qtHandler 惰性单例（两次调用同指针）、记录最近 N 条、超过
 *                容量环形淘汰最旧；
 *             ⑤ Fatal 语义：Qt 会 abort，本库有意不 abort（断言调用返回、
 *                进程继续）、Fatal 卡子、转发安装前的处理器。
 *
 *             **未使用 `--leak-tolerance` 宽松值**：每个用例结束都调用
 *             XErrorMessage_qtHandlerCleanup / 还原处理器，堆计数回基线，
 *             故可直接跑 `--leak-tolerance=0`。
 * @note       本机 Qt 6.8.0 的 `QtMsgType` 数值由独立 C++ 探针取得（本文件
 *             不能链接 Qt）；Qt 侧 `--leak-tolerance=0` 的等价物是下面用例
 *             里的显式清理，不依赖测试运行器的宽松参数。
 * @author     XinYueC 团队
 */
#include "xq_align.h"
#include "XMemory.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XDIALOG_ON && XERRORMESSAGE_ON

#include "XMessageHandler.h"
#include "XErrorMessage.h"
#include "XPrintf.h"
#include "XString.h"
#include "XWidget.h"
#include "XCoreApplication.h" /* 窗口标题取应用名（qtHandler 对标项）。 */
#include "XThread.h"          /* 非主线程分支（XThread_isMainThread 的负例）。 */

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <io.h>
#define XMH_TEST_DUP _dup
#define XMH_TEST_DUP2 _dup2
#define XMH_TEST_FILENO _fileno
#define XMH_TEST_CLOSE _close
#else
#include <unistd.h>
#define XMH_TEST_DUP dup
#define XMH_TEST_DUP2 dup2
#define XMH_TEST_FILENO fileno
#define XMH_TEST_CLOSE close
#endif

/* ==================== 处理器捕获器 ==================== */

#define XMH_TEST_MESSAGE_MAX 256

/** @brief 回调捕获：类型/上下文/消息/userData + 重入/显示顺序试探开关。 */
typedef struct XMessageHandlerCapture
{
    int count;                            /**< 回调次数。 */
    XMessageHandlerType lastType;         /**< 最近一条类型。 */
    int lastLine;                         /**< 最近一条行号。 */
    char lastFile[128];                   /**< 最近一条文件名。 */
    char lastFunction[128];               /**< 最近一条函数名。 */
    char lastCategory[64];                /**< 最近一条类别。 */
    char lastMessage[XMH_TEST_MESSAGE_MAX];/**< 最近一条消息。 */
    void* seenUserData;                   /**< 回调内读到的 userData。 */
    bool hasContext;                      /**< 最近一条是否带上下文。 */
    bool reenter;                         /**< true=回调内再 dispatch 一次。 */
    int nestedCount;                      /**< 重入试探执行次数。 */
    XErrorMessage* handler;               /**< 非 NULL 时在回调里检查单例横幅。 */
    int displayedBeforeForward;           /**< 1=回调时横幅已含本条（显示先于转发）。 */
} XMessageHandlerCapture;

/** @brief 清零捕获器。 */
static void xmh_resetCapture(XMessageHandlerCapture* capture)
{
    XMemset(capture, 0, sizeof(*capture));
}

/** @brief 文本拷贝（截断保护）。 */
static void xmh_copyText(char* dst, size_t capacity, const char* src)
{
    if (!dst || capacity == 0) return;
    snprintf(dst, capacity, "%s", src ? src : "");
}

/** @brief 捕获型处理器；userData 经 XMessageHandler_userData() 取回。 */
static void xmh_captureHandler(XMessageHandlerType type,
                               const XMessageHandlerContext* context,
                               const char* message)
{
    XMessageHandlerCapture* capture =
        (XMessageHandlerCapture*)XMessageHandler_userData();
    if (!capture) return;
    ++capture->count;
    capture->lastType = type;
    capture->seenUserData = XMessageHandler_userData();
    capture->hasContext = (context != NULL);
    if (context) {
        capture->lastLine = context->m_line;
        xmh_copyText(capture->lastFile, sizeof(capture->lastFile),
                     context->m_file);
        xmh_copyText(capture->lastFunction, sizeof(capture->lastFunction),
                     context->m_function);
        xmh_copyText(capture->lastCategory, sizeof(capture->lastCategory),
                     context->m_category);
    }
    xmh_copyText(capture->lastMessage, sizeof(capture->lastMessage), message);
    /* 转发发生在显示之后（对标 qerrormessage.cpp jump：showMessage 先于
     * qScopeGuard 转发）：回调执行时单例横幅应已含本条消息。按**每条**
     * 记录，供类别过滤/非主线程分支断言「未显示」。 */
    if (capture->handler) {
        const char* current = XErrorMessage_currentMessage(capture->handler);
        capture->displayedBeforeForward =
            (current && strstr(current, message) != NULL) ? 1 : 0;
    } else {
        capture->displayedBeforeForward = 0;
    }
    if (capture->reenter && capture->nestedCount == 0) {
        ++capture->nestedCount;
        /* 处理器内再写日志：应被 XMessageHandler 的 TLS 重入闸拦下，
         * 不再进入本回调（对标 qt_message_print 的 grabMessageHandler）。 */
        XMessageHandler_dispatch(XMessageHandlerType_Warning, "mh-nested");
    }
}

/** @brief 工作线程里派发一条消息（验 qtHandler 的「非主线程只记录不弹窗」）。 */
static void xmh_workerDispatch(XThread* thread, XVarList* args)
{
    (void)thread;
    (void)args;
    XMessageHandler_dispatchText(XMessageHandlerType_Debug, NULL,
                                 "mh-worker-thread");
}

/* ==================== stdout 捕捉（默认输出零变化） ==================== */

/** @brief 开始捕捉 stdout（框架 XPrintf 写 stdout；不是 stderr）。 */
static FILE* xmh_captureBegin(int* savedFd)
{
    FILE* file;
    fflush(stdout);
    file = tmpfile();
    if (!file) return NULL;
    *savedFd = XMH_TEST_DUP(1);
    if (*savedFd < 0) {
        fclose(file);
        return NULL;
    }
    if (XMH_TEST_DUP2(XMH_TEST_FILENO(file), 1) < 0) {
        XMH_TEST_CLOSE(*savedFd);
        *savedFd = -1;
        fclose(file);
        return NULL;
    }
    return file;
}

/** @brief 结束捕捉并读回文本（含 NUL）。 */
static void xmh_captureEnd(FILE* file, int savedFd, char* out, size_t capacity)
{
    size_t readBytes;
    if (!out || capacity == 0) return;
    out[0] = '\0';
    fflush(stdout);
    if (savedFd >= 0) {
        XMH_TEST_DUP2(savedFd, 1);
        XMH_TEST_CLOSE(savedFd);
    }
    if (!file) return;
    fseek(file, 0, SEEK_SET);
    readBytes = fread(out, 1, capacity - 1, file);
    out[readBytes] = '\0';
    fclose(file);
}

/* ==================== 用例 ==================== */

/** @brief ① install 返回旧处理器；卸载恢复安装前状态。 */
XQ_TEST(XMessageHandler, installReturnsPreviousAndUninstall)
{
    XMessageHandlerFn savedHandler = XMessageHandler_handler();
    void* savedUserData = XMessageHandler_userData();
    XMessageHandlerCapture captureA;
    XMessageHandlerCapture captureB;

    xmh_resetCapture(&captureA);
    xmh_resetCapture(&captureB);

    /* 首次安装返回安装前的处理器。从未安装时本库返回 NULL（Qt 返回
     * qDefaultMessageHandler；文件头差异⑥登记：默认行为由 XPrintf 原路径
     * 承担，NULL 即「无处理器」）。 */
    XQ_CHECK(XMessageHandler_install(xmh_captureHandler, &captureA) ==
             savedHandler);
    XQ_CHECK(XMessageHandler_handler() == xmh_captureHandler);
    XQ_CHECK(XMessageHandler_userData() == &captureA);

    /* 二次安装返回上一次安装的处理器（原子换手语义）。 */
    XQ_CHECK(XMessageHandler_install(xmh_captureHandler, &captureB) ==
             xmh_captureHandler);
    XQ_CHECK(XMessageHandler_userData() == &captureB);

    /* install_2 成对回填：返回旧处理器，并在同一临界区写出旧 userData。 */
    {
        void* previousUserData = NULL;
        XMessageHandlerFn previous =
            XMessageHandler_install_2(xmh_captureHandler, &captureA,
                                      &previousUserData);
        XQ_CHECK(previous == xmh_captureHandler);
        XQ_CHECK(previousUserData == &captureB);
        XQ_CHECK(XMessageHandler_userData() == &captureA);
        /* 不接收旧上下文时行为与 install 一致。 */
        XQ_CHECK(XMessageHandler_install_2(xmh_captureHandler, &captureB,
                                           NULL) == xmh_captureHandler);
        XQ_CHECK(XMessageHandler_userData() == &captureB);
    }

    /* 装 NULL = 卸载：返回旧处理器，当前回到安装前。 */
    XQ_CHECK(XMessageHandler_install(NULL, NULL) == xmh_captureHandler);
    XQ_CHECK(XMessageHandler_handler() == savedHandler);
    XQ_CHECK(XMessageHandler_userData() == savedUserData);

    /* 还原（本用例不污染后续用例）。 */
    if (savedHandler)
        (void)XMessageHandler_install(savedHandler, savedUserData);
}

/** @brief ② dispatch 三型 type/message 正确；context/userData 正确；
 *         重入闸生效；卸载后 notify 为 no-op。 */
XQ_TEST(XMessageHandler, dispatchDeliversTypeContextAndUserData)
{
    XMessageHandlerFn savedHandler = XMessageHandler_handler();
    void* savedUserData = XMessageHandler_userData();
    XMessageHandlerCapture capture;
    XMessageHandlerContext context;

    xmh_resetCapture(&capture);
    (void)XMessageHandler_install(xmh_captureHandler, &capture);

    /* Debug / Warning / Critical 三型。 */
    XMessageHandler_dispatchText(XMessageHandlerType_Debug, NULL, "mh-debug");
    XQ_EQ_I64(capture.count, 1);
    XQ_EQ_I64((int)capture.lastType, (int)XMessageHandlerType_Debug);
    XQ_EQ_STR(capture.lastMessage, "mh-debug");
    XQ_CHECK(!capture.hasContext);

    XMessageHandler_dispatchText(XMessageHandlerType_Warning, NULL,
                                 "mh-warning");
    XQ_EQ_I64(capture.count, 2);
    XQ_EQ_I64((int)capture.lastType, (int)XMessageHandlerType_Warning);
    XQ_EQ_STR(capture.lastMessage, "mh-warning");

    XMessageHandler_dispatch(XMessageHandlerType_Critical, "mh-critical-%d", 7);
    XQ_EQ_I64(capture.count, 3);
    XQ_EQ_I64((int)capture.lastType, (int)XMessageHandlerType_Critical);
    XQ_EQ_STR(capture.lastMessage, "mh-critical-7");

    /* 上下文逐字段送达（对齐 QMessageLogContext 的取值子集）。 */
    XMessageHandlerContext_init(&context, "mh_file.c", 42, "mh_func", "default");
    XMessageHandler_dispatchText(XMessageHandlerType_Info, &context, "mh-info");
    XQ_EQ_I64(capture.count, 4);
    XQ_EQ_I64((int)capture.lastType, (int)XMessageHandlerType_Info);
    XQ_CHECK(capture.hasContext);
    XQ_EQ_I64(capture.lastLine, 42);
    XQ_EQ_STR(capture.lastFile, "mh_file.c");
    XQ_EQ_STR(capture.lastFunction, "mh_func");
    XQ_EQ_STR(capture.lastCategory, "default");

    /* 处理器内 userData 就是安装时登记的那份。 */
    XQ_CHECK(capture.seenUserData == &capture);

    /* QtMsgType 数值对齐（Qt 6.8.0 探针：Debug=0 Warning=1 Critical=2
     * Fatal=3 Info=4）。 */
    XQ_EQ_I64((int)XMessageHandlerType_Debug, 0);
    XQ_EQ_I64((int)XMessageHandlerType_Warning, 1);
    XQ_EQ_I64((int)XMessageHandlerType_Critical, 2);
    XQ_EQ_I64((int)XMessageHandlerType_Fatal, 3);
    XQ_EQ_I64((int)XMessageHandlerType_Info, 4);
    XQ_EQ_STR(XMessageHandlerType_name(XMessageHandlerType_Critical),
              "critical");

    /* 重入闸：处理器里再 dispatch 不得二次进入处理器。 */
    xmh_resetCapture(&capture);
    capture.reenter = true;
    XMessageHandler_dispatchText(XMessageHandlerType_Debug, NULL, "mh-outer");
    XQ_EQ_I64(capture.count, 1);
    XQ_EQ_I64(capture.nestedCount, 1);

    /* 卸载后 notify 是 no-op（既有日志出口不因无处理器而产生额外输出）。 */
    (void)XMessageHandler_install(NULL, NULL);
    XMessageHandler_notify(XMessageHandlerType_Debug, NULL, "mh-uninstalled");
    XQ_EQ_I64(capture.count, 1);

    if (savedHandler)
        (void)XMessageHandler_install(savedHandler, savedUserData);
}

/** @brief ③ 不装处理器时默认输出**整段逐字**不变；装了处理器后原输出保留
 *         且处理器只收到一份（不重复输出）。 */
XQ_TEST(XMessageHandler, defaultOutputUnchanged)
{
    XMessageHandlerFn savedHandler = XMessageHandler_handler();
    void* savedUserData = XMessageHandler_userData();
    XMessageHandlerCapture capture;
    FILE* file;
    int savedFd = -1;
    int errLine;
    char captured[2048];
    char expected[2048];

    /* 干净起点：不装处理器。 */
    if (savedHandler) (void)XMessageHandler_install(NULL, NULL);

    /* ① XPrintf 默认输出：整段字符串相等（不是子串判断）。 */
    file = xmh_captureBegin(&savedFd);
    XQ_REQUIRE(file != NULL);
    XPrintf("mh-default-%d\n", 42);
    xmh_captureEnd(file, savedFd, captured, sizeof(captured));
    XQ_EQ_STR(captured, "mh-default-42\n");

    /* ② XERROR_PRINTF 默认输出：整段字符串相等。装饰行里的
     *    __FILE__/__FUNCTION__/__LINE__ 是宏调用点的值，故先取行号再在
     *    下一行调用宏（两者必须相邻）。 */
    file = xmh_captureBegin(&savedFd);
    XQ_REQUIRE(file != NULL);
    errLine = __LINE__ + 1;
    XERROR_PRINTF("mh-err");
    xmh_captureEnd(file, savedFd, captured, sizeof(captured));
    snprintf(expected, sizeof(expected),
             "XError [FILE:%s][FUNC:%s][LINE:%d]\n->mh-err\n", __FILE__,
             __FUNCTION__, errLine);
    XQ_EQ_STR(captured, expected);

    /* 安装处理器后：原输出**仍逐字保留**（本库口径），处理器收到同一批
     * 消息且只收一份（无重复输出）。 */
    xmh_resetCapture(&capture);
    (void)XMessageHandler_install(xmh_captureHandler, &capture);

    file = xmh_captureBegin(&savedFd);
    XQ_REQUIRE(file != NULL);
    XPrintf("mh-mirrored-%d\n", 5);
    xmh_captureEnd(file, savedFd, captured, sizeof(captured));
    XQ_EQ_STR(captured, "mh-mirrored-5\n");
    XQ_EQ_I64(capture.count, 1);
    XQ_EQ_I64((int)capture.lastType, (int)XMessageHandlerType_Debug);
    /* 普通 XPrintf 的镜像保留原文（含尾换行；文件头差异⑦已登记）。 */
    XQ_EQ_STR(capture.lastMessage, "mh-mirrored-5\n");

    file = xmh_captureBegin(&savedFd);
    XQ_REQUIRE(file != NULL);
    errLine = __LINE__ + 1;
    XERROR_PRINTF("mh-err2");
    xmh_captureEnd(file, savedFd, captured, sizeof(captured));
    snprintf(expected, sizeof(expected),
             "XError [FILE:%s][FUNC:%s][LINE:%d]\n->mh-err2\n", __FILE__,
             __FUNCTION__, errLine);
    XQ_EQ_STR(captured, expected);

    /* XERROR_PRINTF ⇒ Critical（标签 "XError" 映射），镜像的是正文（无装饰、
     * 无尾换行），且带 file/function/line 上下文（QMessageLogContext 口径）。 */
    XQ_EQ_I64(capture.count, 2);
    XQ_EQ_I64((int)capture.lastType, (int)XMessageHandlerType_Critical);
    XQ_EQ_STR(capture.lastMessage, "mh-err2");
    XQ_CHECK(capture.hasContext);
    XQ_EQ_STR(capture.lastFile, __FILE__);
    XQ_EQ_STR(capture.lastFunction, __FUNCTION__);
    XQ_EQ_I64(capture.lastLine, errLine);
    XQ_EQ_STR(capture.lastCategory, "default");

    (void)XMessageHandler_install(NULL, NULL);
    if (savedHandler)
        (void)XMessageHandler_install(savedHandler, savedUserData);
}

/** @brief ④ qtHandler 惰性单例 + 最近 N 条记录 + 环形淘汰。 */
XQ_TEST(XErrorMessage, qtHandlerLazySingletonAndHistory)
{
    XMessageHandlerFn savedHandler = XMessageHandler_handler();
    void* savedUserData = XMessageHandler_userData();
    XErrorMessage* first;
    XErrorMessage* second;
    XMessageHandlerType type = XMessageHandlerType_Info;
    const char* text = NULL;
    int index;

    /* 干净起点：qtHandler 的「安装前处理器」应可判定。 */
    if (savedHandler) (void)XMessageHandler_install(NULL, NULL);

    first = XErrorMessage_qtHandler();
    XQ_REQUIRE(first != NULL);
    second = XErrorMessage_qtHandler();
    XQ_CHECK(second == first);                 /* 惰性单例：同指针 */
    XQ_CHECK(XMessageHandler_handler() != NULL);/* 已安装处理器 */

    /* 公开容量契约 = 100（真实环形行为由下方 100/101/105 条断言实测）。 */
    XQ_EQ_SIZE(XErrorMessage_messageHistoryCapacity(), 100);
    XQ_EQ_SIZE(XErrorMessage_messageHistorySize(), 0);
    XQ_EQ_I64(XErrorMessage_messageCount(), 0);

    /* 处理器把消息记入历史，并按 Qt 的富文本格式显示到单例。 */
    XMessageHandler_dispatchText(XMessageHandlerType_Debug, NULL, "mh-msg-1");
    XQ_EQ_SIZE(XErrorMessage_messageHistorySize(), 1);
    XQ_EQ_I64(XErrorMessage_messageCount(), 1);
    XQ_CHECK(XErrorMessage_messageHistoryAt(0, &type, &text));
    XQ_EQ_I64((int)type, (int)XMessageHandlerType_Debug);
    XQ_EQ_STR(text, "mh-msg-1");
    XQ_CHECK(XWidget_isVisible((XWidget*)first));
    {
        const char* current = XErrorMessage_currentMessage(first);
        size_t length;
        XQ_CHECK(current != NULL);
        XQ_CHECK(strstr(current, "mh-msg-1") != NULL);
        /* Qt jump 的富文本形态：`<p><b>类型</b></p>` + 正文；并且
         * qerrormessage.cpp:207-209 会把尾部 `</p>` 裁掉（否则 XLabel 把
         * `</p>` 当换行 ⇒ 横幅多一个尾部空行）。 */
        XQ_CHECK(strncmp(current, "<p><b>", 6) == 0);
        length = current ? strlen(current) : 0;
        XQ_CHECK(length >= 4 &&
                 strcmp(current + length - 4, "</p>") != 0);
    }

    /* 容量 100：先补满到 100 条（#2..#100），满容量仍保留最旧 #1。 */
    for (index = 2; index <= 100; ++index) {
        char payload[32];
        snprintf(payload, sizeof(payload), "mh-bulk-%d", index);
        XMessageHandler_dispatchText(XMessageHandlerType_Info, NULL, payload);
    }
    XQ_EQ_SIZE(XErrorMessage_messageHistorySize(), 100);
    XQ_EQ_I64(XErrorMessage_messageCount(), 100);
    XQ_CHECK(XErrorMessage_messageHistoryAt(0, &type, &text));
    XQ_EQ_STR(text, "mh-msg-1");

    /* 第 101 条淘汰最旧（#1），大小保持 100；第 102~105 条继续淘汰。 */
    XMessageHandler_dispatchText(XMessageHandlerType_Info, NULL, "mh-bulk-101");
    XQ_EQ_SIZE(XErrorMessage_messageHistorySize(), 100);
    XQ_CHECK(XErrorMessage_messageHistoryAt(0, &type, &text));
    XQ_EQ_STR(text, "mh-bulk-2");
    for (index = 102; index <= 105; ++index) {
        char payload[32];
        snprintf(payload, sizeof(payload), "mh-bulk-%d", index);
        XMessageHandler_dispatchText(XMessageHandlerType_Info, NULL, payload);
    }
    XQ_EQ_SIZE(XErrorMessage_messageHistorySize(), 100);
    XQ_EQ_I64(XErrorMessage_messageCount(), 105);
    XQ_CHECK(XErrorMessage_messageHistoryAt(0, &type, &text));
    XQ_EQ_STR(text, "mh-bulk-6");
    XQ_EQ_I64((int)type, (int)XMessageHandlerType_Info);
    XQ_CHECK(XErrorMessage_messageHistoryAt(99, &type, &text));
    XQ_EQ_STR(text, "mh-bulk-105");
    XQ_CHECK(!XErrorMessage_messageHistoryAt(100, &type, &text));

    /* 清空历史不动单例与处理器。 */
    XErrorMessage_clearMessageHistory();
    XQ_EQ_SIZE(XErrorMessage_messageHistorySize(), 0);
    XQ_EQ_I64(XErrorMessage_messageCount(), 0);
    XQ_CHECK(XMessageHandler_handler() != NULL);

    XErrorMessage_qtHandlerCleanup();
    /* Cleanup 恢复安装 jump 前的处理器（本例开头已卸载 ⇒ NULL）。 */
    XQ_CHECK(XMessageHandler_handler() == NULL);
    /* 幂等。 */
    XErrorMessage_qtHandlerCleanup();

    if (savedHandler)
        (void)XMessageHandler_install(savedHandler, savedUserData);
}

/** @brief ⑤ Fatal 不 abort（有意差异）+ metFatal 卡子 + 转发安装前处理器。 */
XQ_TEST(XErrorMessage, qtHandlerFatalForwardAndFatalLatch)
{
    XMessageHandlerFn savedHandler = XMessageHandler_handler();
    void* savedUserData = XMessageHandler_userData();
    XMessageHandlerCapture capture;
    XErrorMessage* handler;
    char fatalText[512];

    if (savedHandler) (void)XMessageHandler_install(NULL, NULL);

    /* 先装自定义处理器：qtHandler 必须保存它并在每条消息后转发。 */
    xmh_resetCapture(&capture);
    (void)XMessageHandler_install(xmh_captureHandler, &capture);
    handler = XErrorMessage_qtHandler();
    XQ_REQUIRE(handler != NULL);
    XQ_CHECK(XMessageHandler_handler() != NULL);
    XQ_CHECK(XMessageHandler_handler() != xmh_captureHandler);
    capture.handler = handler;

    /* Fatal：Qt 的 qt_message_output 会 qAbort()，本库有意不 abort
     * （XMessageHandler.h 文件头差异③）；这里断言调用返回、进程继续。 */
    XMessageHandler_dispatch(XMessageHandlerType_Fatal, "mh-fatal-%d", 9);

    /* 转发链：消息继续交给安装前的自定义处理器（jump 的 qScopeGuard
     * 等价位），且其 userData 在回调内仍解析为它自己的上下文；
     * displayedBeforeForward==1 证明「先显示后转发」。 */
    XQ_EQ_I64(capture.count, 1);
    XQ_EQ_I64((int)capture.lastType, (int)XMessageHandlerType_Fatal);
    XQ_EQ_STR(capture.lastMessage, "mh-fatal-9");
    XQ_CHECK(capture.seenUserData == &capture);
    XQ_EQ_I64(capture.displayedBeforeForward, 1);

    /* 历史记录（含 Fatal）。 */
    XQ_EQ_I64(XErrorMessage_messageCount(), 1);
    {
        XMessageHandlerType type = XMessageHandlerType_Info;
        const char* text = NULL;
        XQ_CHECK(XErrorMessage_messageHistoryAt(0, &type, &text));
        XQ_EQ_I64((int)type, (int)XMessageHandlerType_Fatal);
        XQ_EQ_STR(text, "mh-fatal-9");
    }

    /* Fatal 卡子（对标 metFatal）：之后的消息只记录/转发，不换横幅。 */
    XQ_CHECK(XWidget_isVisible((XWidget*)handler));
    snprintf(fatalText, sizeof(fatalText), "%s",
             XErrorMessage_currentMessage(handler));
    XQ_CHECK(strstr(fatalText, "mh-fatal-9") != NULL);
    XMessageHandler_dispatchText(XMessageHandlerType_Warning, NULL,
                                 "mh-after-fatal");
    XQ_EQ_I64(XErrorMessage_messageCount(), 2);
    XQ_EQ_STR(XErrorMessage_currentMessage(handler), fatalText);
    XQ_EQ_I64(capture.count, 2);
    XQ_EQ_STR(capture.lastMessage, "mh-after-fatal");

    XErrorMessage_qtHandlerCleanup();
    /* Cleanup 只在当前处理器仍是 jump 时回滚 ⇒ 恢复自定义处理器。 */
    XQ_CHECK(XMessageHandler_handler() == xmh_captureHandler);
    XQ_CHECK(XMessageHandler_userData() == &capture);

    (void)XMessageHandler_install(NULL, NULL);
    if (savedHandler)
        (void)XMessageHandler_install(savedHandler, savedUserData);
}

/** @brief qtHandler 其余实现分支：窗口标题取应用名、非 default 类别不弹窗、
 *         非主线程只记录、转发在显示之后。 */
XQ_TEST(XErrorMessage, qtHandlerCategoryTitleThreadAndForwardOrder)
{
    XMessageHandlerFn savedHandler = XMessageHandler_handler();
    void* savedUserData = XMessageHandler_userData();
    const XString* previousAppName;
    XString* savedAppName = NULL;
    XString* probeAppName = NULL;
    XMessageHandlerCapture capture;
    XMessageHandlerContext customContext;
    XErrorMessage* handler;
    XThread* worker = NULL;
    const char* current;

    if (savedHandler) (void)XMessageHandler_install(NULL, NULL);

    /* ① 窗口标题取应用名（qerrormessage.cpp:333
     *    setWindowTitle(QCoreApplication::applicationName())）。 */
    previousAppName = XCoreApplication_applicationName();
    if (previousAppName)
        savedAppName = XString_create_copy(previousAppName);
    probeAppName = XString_create_utf8("MsgHandlerTitleProbe");
    XQ_REQUIRE(probeAppName != NULL);
    XCoreApplication_setApplicationName(probeAppName);

    xmh_resetCapture(&capture);
    (void)XMessageHandler_install(xmh_captureHandler, &capture);
    handler = XErrorMessage_qtHandler();
    XQ_REQUIRE(handler != NULL);
    capture.handler = handler;
    {
        const XString* title = XWidget_windowTitle((XWidget*)handler);
        const char* utf8 = title ? XString_toUtf8(title) : NULL;
        XQ_EQ_STR(utf8, "MsgHandlerTitleProbe");
    }

    /* ② 非 default 类别：只记录 + 转发，不弹窗（qerrormessage.cpp:198-203）。 */
    XMessageHandlerContext_init(&customContext, "mh_file.c", 5, "mh_fn",
                                "custom-category");
    XMessageHandler_dispatchText(XMessageHandlerType_Warning, &customContext,
                                 "mh-custom-cat");
    XQ_EQ_I64(XErrorMessage_messageCount(), 1);
    XQ_EQ_STR(XErrorMessage_currentMessage(handler), "");
    XQ_EQ_I64(capture.count, 1);
    XQ_EQ_STR(capture.lastMessage, "mh-custom-cat");
    XQ_EQ_STR(capture.lastCategory, "custom-category");
    XQ_EQ_I64(capture.displayedBeforeForward, 0);

    /* ③ default 类别：先显示、后转发（回调里横幅已含本条）。 */
    XMessageHandler_dispatchText(XMessageHandlerType_Warning, NULL,
                                 "mh-default-cat");
    XQ_EQ_I64(XErrorMessage_messageCount(), 2);
    current = XErrorMessage_currentMessage(handler);
    XQ_CHECK(current != NULL && strstr(current, "mh-default-cat") != NULL);
    XQ_EQ_I64(capture.count, 2);
    XQ_EQ_I64(capture.displayedBeforeForward, 1);

    /* ④ 非主线程：只记录/转发、不弹窗（横幅仍停在 ③ 的消息）。 */
    worker = XThread_create_func(xmh_workerDispatch, NULL);
    XQ_REQUIRE(worker != NULL);
    XQ_REQUIRE(XThread_start(worker));
    XQ_CHECK(XThread_wait(worker, 5000));
    XClassDelete((XClass*)worker);
    XQ_EQ_I64(XErrorMessage_messageCount(), 3);
    current = XErrorMessage_currentMessage(handler);
    XQ_CHECK(current != NULL && strstr(current, "mh-worker-thread") == NULL);
    XQ_EQ_I64(capture.count, 3);
    XQ_EQ_STR(capture.lastMessage, "mh-worker-thread");
    XQ_EQ_I64(capture.displayedBeforeForward, 0);

    XErrorMessage_qtHandlerCleanup();
    (void)XMessageHandler_install(NULL, NULL);
    XCoreApplication_setApplicationName(savedAppName);
    if (savedAppName) XClassDelete((XClass*)savedAppName);
    if (probeAppName) XClassDelete((XClass*)probeAppName);
    if (savedHandler)
        (void)XMessageHandler_install(savedHandler, savedUserData);
}

#endif /* XGUI_ON && XWIDGET_ON && XDIALOG_ON && XERRORMESSAGE_ON */
