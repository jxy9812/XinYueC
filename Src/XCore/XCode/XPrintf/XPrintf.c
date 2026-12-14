#include"XPrintf.h"
#if XPRINTF_OUTPUT_REDIRECT_ON
#include "XAtomic.h"
#include "XMemory.h"
#include "XMutex.h" /* 抽水线程字节队列互斥锁。 */
#endif
#include <limits.h>
#include"XStringUtils.h" /* strlen 直出改经 XStrlen（外部依赖约束） */
#include"XString.h"
#include"XByteArray.h"
#include"XMessageHandler.h" /* 框架消息处理器镜像（对标 qInstallMessageHandler）。 */

/* XPrintf 是统一输出入口，底层控制台写出必须使用 fwrite，避免递归调用自身。 */
static int xprintf_write_stdout(const char* data, size_t size)
{
    size_t written;

    if (!data || !size)
        return 0;
    written = fwrite(data, 1, size, stdout);
    return written > (size_t)INT_MAX ? INT_MAX : (int)written;
}

#if XPRINTF_OUTPUT_REDIRECT_ON
/* XAtomic 统一提供跨平台的线程局部存储限定符，避免各模块重复判断编译器。 */
static XATOMIC_THREAD_LOCAL XPrintfOutputWrite g_xprintf_output_write;
static XATOMIC_THREAD_LOCAL void* g_xprintf_output_userData;

/* [2026-10-31 重入门] 回调链内再打日志（label setText → 布局 → 框架内部
 * XError/XPrintf）会递归进入本函数 → 无限递归 → 栈踩坏 → 垃圾函数指针/
 * 崩溃（demo 实测：xprintf_write_redirect 调用处读 0xFFFFFFFFFFFFFFFF）。
 * 重入期改写**原 fd 1**（改道前保存的副本，控制台/调试器输出窗口），
 * 绝不递归回调、也绝不写管道（fd 1 已是管道，写回 = 自回声）。 */
static XATOMIC_THREAD_LOCAL int g_xprintf_redirectDepth;



/* ==================== 标准 C 输出旁路拦截 ====================
 * [2026-10-31 根因修复] 此前 XPrintf 只重定向自身各入口
 * （XPrintf/XPrintf_3/XPrintf_string…）——测试代码里直接调
 * `printf`/`fprintf(stdout, …)`/`puts` 的输出完全绕过重定向，落进
 * 控制台而不进 GUI 输出区。用户实测：测试菜单点了动作，输出区里
 * "少了很多行"，控制台却有（XBinarySearchTest 等大量用例用 printf）。
 * Qt 侧无此问题：qDebug/qInfo 与 stdout 都归 QMessageHandler 统一收口。
 *
 * 处方：作用域生效期间把 **流程 1 号文件描述符** 重定向到匿名管道，
 * 后台线程持续抽走管道内容并转投 g_xprintf_output_write。stdio 家族
 * （printf/fputs/puts/fwrite(stdout)）与 WriteFile(GetStdHandle) 全部
 * 经 fd 1，一次改道即全部收口，无需逐个 API 打桩。
 *
 * 时序：XPrintf_outputPush 建管、_dup2 改道、起读线程；
 *       XPrintf_outputPop 恢复原 fd 1、关闭管道写端、等读线程收尾。
 * 崩溃免疫要点：读线程挂起期若主线程已 pop（句柄失效），只允许它读到
 * EOF 自然退出；pop 必须等线程真正结束才 free 上下文，杜绝 UAF。
 * 只作用于当前同步作用域（Shell 命令执行期 / GUI 动作触发期），
 * 其余时间 fd 1 原样，控制台行为零变化。 */
#include <fcntl.h>
#include <string.h>

typedef struct XPrintfStdoutRelay
{
    int savedFd1;      /**< 改道前的原 fd 1（-1=未改道）。 */
    int pipeRead;      /**< 管道读端（-1=未建）。 */
    int pipeWrite;     /**< 管道写端（-1=未建）。 */
    void* thread;      /**< 抽水线程句柄（平台相关）。 */
    int* stopFlag;     /**< 读线程退出标志（堆，线程与主线程共享）。 */
    /* [2026-10-31 第二轮根修] 抽水线程**不得直接调用任何捕获回调**：
     * 回调链（demo 的 tm_captureWrite → XLabel_setText → 布局/堆操作）不是
     * 线程安全的，抽水线程与主线程并发调用即堆破坏（实测：菜单树
     * 损坏（空按钮）+回调指针变垃圾（调用处读 0xFFFFFFFFFFFFFFFF）。
     * 处置：抽水线程只把字节追加进**互斥锁保护的字节队列**；主线程在
     * processEvents 排空（XPrintf_drainRedirectedOutput）时才在主线程调 TLS
     * 回调（GUI 安全）。 */
    XMutex* queueMutex;   /**< 队列互斥锁（懒创）。 */
    char* queueBuf;       /**< 待排空字节（堆）。 */
    size_t queueLen;      /**< 队列字节数。 */
    size_t queueCap;      /**< 队列容量。 */
} XPrintfStdoutRelay;

static XATOMIC_THREAD_LOCAL XPrintfStdoutRelay g_xprintf_stdout_relay;
static XATOMIC_THREAD_LOCAL int g_xprintf_stdout_relayActive;

/* 平台差异收敛：POSIX 用 pipe/_pipe 与 dup2，Windows 用 _pipe/_dup2。
 * 读线程统一用「轮询 + 非阻塞读」实现，避免依赖平台线程 API 差异：
 * 每轮先取退出标志，再从管道读可用字节转投回调。 */
#ifdef _WIN32
#include <io.h>
#include <process.h>
#include <windows.h> /* WaitForSingleObject/CloseHandle/Sleep（抽水线程收尾）。 */
#define XPRINTF_CLOSE_FD _close
#define XPRINTF_DUP2 _dup2
#define XPRINTF_OPEN_PIPE(fds, sz, mode) _pipe((fds), (sz), (mode))
#define XPRINTF_READ_FD _read
#define XPRINTF_WRITE_FD _write
typedef intptr_t XPrintfThreadHandle;
static XPrintfThreadHandle xprintf_threadStart(unsigned (__stdcall* fn)(void*),
                                               void* arg)
{
    return _beginthreadex(NULL, 0, fn, arg, 0, NULL);
}
static void xprintf_threadJoin(XPrintfThreadHandle h)
{
    if (h) { WaitForSingleObject((HANDLE)h, 5000); CloseHandle((HANDLE)h); }
}
static void xprintf_sleepMs(int ms) { Sleep((DWORD)ms); }
#else
#include <unistd.h>
#include <fcntl.h>   /* fcntl(F_DUPFD)：管道端挪出标准 fd（见 relayStart） */
#include <pthread.h>
#include <errno.h>
#define XPRINTF_CLOSE_FD close
#define XPRINTF_DUP2 dup2
#define XPRINTF_OPEN_PIPE(fds, sz, mode) pipe((fds))
#define XPRINTF_READ_FD read
#define XPRINTF_WRITE_FD write
typedef pthread_t XPrintfThreadHandle;
static XPrintfThreadHandle xprintf_threadStart(void* (*fn)(void*), void* arg)
{
    pthread_t t;
    if (pthread_create(&t, NULL, fn, arg) != 0) return 0;
    return t;
}
static void xprintf_threadJoin(XPrintfThreadHandle h)
{
    if (h) pthread_join(h, NULL);
}
static void xprintf_sleepMs(int ms) { usleep((useconds_t)ms * 1000u); }
#endif

/** @brief 管道抽水线程：把 fd 重定向后落进管道的字节转投重定向回调。
 *  @note  退出条件=退出标志置位且管道已读到 EOF/无后续数据。上下文
 *         由主线程在 join 之后释放，线程内不释放任何堆对象。 */
static
#ifdef _WIN32
unsigned __stdcall
#else
void*
#endif
xprintf_stdoutRelayThread(void* arg)
{
    XPrintfStdoutRelay* relay = (XPrintfStdoutRelay*)arg;
    char buf[1024];
    int idleRounds = 0;
    if (!relay) return 0;
    while (relay->stopFlag && !*relay->stopFlag) {
        int n = (int)XPRINTF_READ_FD(relay->pipeRead, buf, (unsigned)sizeof(buf));
        if (n > 0) {
            idleRounds = 0;
            /* 只入队（互斥锁保护）；主线程 processEvents 排空时才调 TLS 回调
             * （GUI 安全）。队列无上限；OOM 时丢增量保命。 */
            if (relay->queueMutex) {
                XMutex_lock(relay->queueMutex);
                if (relay->queueLen + (size_t)n + 1 > relay->queueCap) {
                    size_t ncap = relay->queueCap ? relay->queueCap * 2 : 4096;
                    char* nbuf;
                    while (ncap < relay->queueLen + (size_t)n + 1) ncap *= 2;
                    nbuf = (char*)XRealloc_System(relay->queueBuf, ncap);
                    if (nbuf) { relay->queueBuf = nbuf; relay->queueCap = ncap; }
                }
                if (relay->queueBuf &&
                    relay->queueLen + (size_t)n + 1 <= relay->queueCap) {
                    XMemcpy(relay->queueBuf + relay->queueLen, buf, (size_t)n);
                    relay->queueLen += (size_t)n;
                    relay->queueBuf[relay->queueLen] = 0;
                } /* 队列失败（OOM）：丢增量。 */
                XMutex_unlock(relay->queueMutex);
            }
        } else if (n == 0) {
            break; /* EOF：写端已关闭。 */
        } else {
            /* 无数据可读：短暂让出，避免忙转。收尾期最多再转 100ms。 */
            if (++idleRounds > 100) break;
            xprintf_sleepMs(1);
        }
    }
    return 0;
}

/** @brief 建立 fd 1 到管道的改道（作用域 push 期）。
 *  @note  XPRINTF_NO_STDOUT_RELAY=1 时跳过改道（诊断开关：仅 XPrintf
 *         自身路径进重定向，标准 C 输出走原控制台——用于二分定位）。 */
static int xprintf_write_redirect(const void* data, size_t size)
{
    int64_t written;
    if (!g_xprintf_output_write) return -1;
    if (!size) return 0;
    if (!data) return -1;
    if (g_xprintf_redirectDepth > 0) {
        /* 重入：写回原 fd 1（未改道副本），不递归回调。 */
        if (g_xprintf_stdout_relay.savedFd1 >= 0)
            XPRINTF_WRITE_FD(g_xprintf_stdout_relay.savedFd1, data,
                             (unsigned)size);
        return (int)size;
    }
    ++g_xprintf_redirectDepth;
    written = g_xprintf_output_write(g_xprintf_output_userData,
                                     (const char*)data, size);
    --g_xprintf_redirectDepth;
    if (written < 0 || (uint64_t)written != (uint64_t)size)
        return -1;
    return size > (size_t)INT_MAX ? INT_MAX : (int)size;
}
static void xprintf_stdoutRelayStart(void)
{
    XPrintfStdoutRelay* relay = &g_xprintf_stdout_relay;
    int fds[2];
    int* stop;
    if (g_xprintf_stdout_relayActive) return;
    if (getenv("XPRINTF_NO_STDOUT_RELAY")) return;
    if (XPRINTF_OPEN_PIPE(fds, 64 * 1024, 0) != 0) return; /* 建管失败：只留 XPrintf 路径。 */
#if !defined(_WIN32)
    /* [2026-12-13 标准 fd 守卫] 若调用方已把 fd0 关掉，pipe() 会把**读端**
     * 放到 fd0 ⇒ 后续交互式代码（scanf/fgets）读到的是本 relay 的管道，
     * 且抽水线程与主线程双读同一管 ⇒ anon_pipe_read 永久阻塞（全量菜单
     * 扫批实测：前序动作关掉 fd0 后，UDP客户端 交互用例停在 287 项）。
     * 管道端一律挪出 0/1/2（F_DUPFD 取 >=3 的空闲 fd），relay 绝不占用
     * 标准 fd；挪不动时保持原状（老路径行为不变）。 */
    if (fds[0] <= 2) {
        int moved = fcntl(fds[0], F_DUPFD, 3);
        if (moved >= 0) { close(fds[0]); fds[0] = moved; }
    }
    if (fds[1] <= 2) {
        int moved = fcntl(fds[1], F_DUPFD, 3);
        if (moved >= 0) { close(fds[1]); fds[1] = moved; }
    }
#endif
    relay->pipeRead = fds[0];
    relay->pipeWrite = fds[1];
    relay->savedFd1 = -1;
    relay->thread = 0;
    relay->queueBuf = NULL;
    relay->queueLen = 0;
    relay->queueCap = 0;
    relay->queueMutex = XMutex_create(XLock_NonRecursive);
    stop = (int*)XMalloc_System(sizeof(int));
    if (!stop) {
        XPRINTF_CLOSE_FD(relay->pipeRead);
        XPRINTF_CLOSE_FD(relay->pipeWrite);
        relay->pipeRead = relay->pipeWrite = -1;
        if (relay->queueMutex) {
            XMutex_delete(relay->queueMutex);
            relay->queueMutex = NULL;
        }
        return;
    }
    *stop = 0;
    relay->stopFlag = stop;
    /* 保存原 fd 1 副本（pop 时 dup2 还原；原句柄不动）。
     * 局部变量不得叫 dup：C 的标识符作用域始于声明符结束处、早于初始化
     * 器，`int dup = dup(1);` 的 dup(1) 解析到未初始化的新变量而非 POSIX
     * 函数（GCC: called object is not a function；MSVC 因走 _dup 分支
     * 从未暴露，2026-10-31 新机 WSL 首次 POSIX 构建实证）。 */
    {
#ifdef _WIN32
        int savedFd = _dup(1);
#else
        int savedFd = dup(1);
#endif
        relay->savedFd1 = savedFd;
    }
    if (relay->savedFd1 < 0 ||
        XPRINTF_DUP2(relay->pipeWrite, 1) < 0) {
        if (relay->savedFd1 >= 0) XPRINTF_CLOSE_FD(relay->savedFd1);
        XPRINTF_CLOSE_FD(relay->pipeRead);
        XPRINTF_CLOSE_FD(relay->pipeWrite);
        XFree_System(stop);
        relay->stopFlag = NULL;
        relay->pipeRead = relay->pipeWrite = -1;
        relay->savedFd1 = -1;
        if (relay->queueMutex) {
            XMutex_delete(relay->queueMutex);
            relay->queueMutex = NULL;
        }
        return;
    }
    /* 冲刷 stdio 缓冲：改道前已写入但未落盘的字节属旧目标。 */
    fflush(stdout);
    relay->thread = xprintf_threadStart(xprintf_stdoutRelayThread, relay);
    g_xprintf_stdout_relayActive = 1;
}

/** @brief 撤销改道、等抽水线程收尾。 */
static void xprintf_stdoutRelayStop(void)
{
    XPrintfStdoutRelay* relay = &g_xprintf_stdout_relay;
    if (!g_xprintf_stdout_relayActive) return;
    g_xprintf_stdout_relayActive = 0;
    fflush(stdout);
    if (relay->savedFd1 >= 0) {
        XPRINTF_DUP2(relay->savedFd1, 1);
        XPRINTF_CLOSE_FD(relay->savedFd1);
        relay->savedFd1 = -1;
    }
    /* 关写端：读端读到 EOF，抽水线程自然结束（不靠标志抢跑）。 */
    if (relay->pipeWrite >= 0) {
        XPRINTF_CLOSE_FD(relay->pipeWrite);
        relay->pipeWrite = -1;
    }
    if (relay->thread) {
        xprintf_threadJoin((XPrintfThreadHandle)relay->thread);
        relay->thread = 0;
    }
    if (relay->pipeRead >= 0) {
        XPRINTF_CLOSE_FD(relay->pipeRead);
        relay->pipeRead = -1;
    }
    /* 线程已 join：此刻释放共享标志安全（无并发读者）。 */
    if (relay->stopFlag) {
        *relay->stopFlag = 1;
        XFree_System(relay->stopFlag);
        relay->stopFlag = NULL;
    }
    /* [所有权 2026-11-09 修] 队列缓冲与互斥锁也是 Start 建、Stop 必收的
     * 堆对象：此前只回收 fd/线程/标志，这两项留在 relay 上被下一次 Start
     * 覆盖指针 ⇒ 每对 push/pop 漏 sizeof(XMutex)（实测 48B）+ 队列缓冲。
     * Start 已把队列清零，这里释放后一并归零，保持"未建"状态可重入。 */
    if (relay->queueMutex) {
        XMutex_delete(relay->queueMutex);
        relay->queueMutex = NULL;
    }
    if (relay->queueBuf) {
        XFree_System(relay->queueBuf);
        relay->queueBuf = NULL;
    }
    relay->queueLen = 0;
    relay->queueCap = 0;
}

/* ==================== 排空抽水队列（主线程） ==================== */

/** @brief 把抽水线程收集的标准 C 输出在**当前线程**转投给 TLS 回调。
 *  @note  由 processEvents 在主线程调用；重入门（回调链再 XPrintf）由
 *         xprintf_write_redirect 的 depth 门写回原 fd 1，不递归。 */
void XPrintf_drainRedirectedOutput(void)
{
    XPrintfStdoutRelay* relay = &g_xprintf_stdout_relay;
    if (!g_xprintf_stdout_relayActive || !relay->queueMutex) return;
    if (!g_xprintf_output_write) return;
    XMutex_lock(relay->queueMutex);
    if (relay->queueLen > 0 && relay->queueBuf) {
        /* 交换出队（O(1)）：回调链可能再入队，不能持锁调。 */
        char* out = relay->queueBuf;
        size_t len = relay->queueLen;
        relay->queueBuf = NULL;
        relay->queueLen = 0;
        relay->queueCap = 0;
        XMutex_unlock(relay->queueMutex);
        ++g_xprintf_redirectDepth;
        g_xprintf_output_write(g_xprintf_output_userData, out, (int64_t)len);
        --g_xprintf_redirectDepth;
        XFree_System(out);
    } else {
        XMutex_unlock(relay->queueMutex);
    }
}

bool XPrintf_outputPush(XPrintfOutputScope* scope, XPrintfOutputWrite write,
                        void* userData)
{
    if (!scope || !write) return false;
    /* 重复 push 守卫只认「签名匹配且 active」——脏作用域（未零初始化的
     * 栈对象、已 pop 过又被复用的对象）不参与判定，直接接管。反过来说，
     * 旧实现只看 active 字节：脏内存里的 0xCC 让 push 静默失败（输出
     * 不进 GUI 输出区），随后调用方无条件 pop 又把 0xCCCCCCCCCCCCCCCC
     * 回写进 TLS 回调槽——下一次 XPrintf 即跳转该地址。 */
    if (scope->magic == XPRINTF_SCOPE_MAGIC && scope->active) return false;
    scope->previousWrite = g_xprintf_output_write;
    scope->previousUserData = g_xprintf_output_userData;
    scope->magic = XPRINTF_SCOPE_MAGIC;
    scope->active = true;
    g_xprintf_output_write = write;
    g_xprintf_output_userData = userData;
    /* 标准 C 输出旁路（printf/fputs/WriteFile）一并收口到本回调：只在
     * 最外层作用域建管，嵌套作用域沿用同一管道（回调随 push 切换）。 */
    if (!g_xprintf_stdout_relayActive)
        xprintf_stdoutRelayStart();
    return true;
}

void XPrintf_outputPop(XPrintfOutputScope* scope)
{
    if (!scope) return;
    /* 签名不匹配 = 从未经本实现 push（脏内存 / 他人伪造）：绝不回写
     * previousWrite，否则等于把一个未定义指针装进 TLS 回调槽。 */
    if (scope->magic != XPRINTF_SCOPE_MAGIC) return;
    scope->magic = 0;
    if (!scope->active) return;
    g_xprintf_output_write = scope->previousWrite;
    g_xprintf_output_userData = scope->previousUserData;
    scope->previousWrite = NULL;
    scope->previousUserData = NULL;
    scope->active = false;
    /* 无外层重定向才收管道（嵌套期由外层继续持有）。 */
    if (!g_xprintf_output_write)
        xprintf_stdoutRelayStop();
}
#endif

/* ========================================================================== */
/*                        Windows 控制台编码控制                               */
/* ========================================================================== */
#ifdef _WIN32
/* Windows 控制台代码页切换由 Drive/windows 提供；公共 Src 不包含平台头。 */
extern void XPrintf_platformInitConsole(void);
#endif /* _WIN32 */

/* ========================================================================== */
/*                   已格式化 UTF-8 文本的统一输出收口                          */
/* ========================================================================== */
/** @brief 输出一段已格式化的 UTF-8 文本（XPrintf / XPrintf_3 /
 *         XPrintf_context 共用）。
 *  @details 三条路径与重构前逐字一致：输出重定向作用域 → Windows 控制台
 *           编码 → stdout。XPrintf_string 不走本函数——它在 Windows 下用
 *           XString_toLocal 转换（与这里的 XChar_utf8ToGbkStream 不同源），
 *           保留原实现以免默认输出变化。
 *  @param utf8_buf UTF-8 文本；NULL 返回 0。
 *  @return 同原实现的写出字节数。
 */
static int xprintf_outputUtf8(const char* utf8_buf)
{
    int result;
    if (!utf8_buf) return 0;
#if XPRINTF_OUTPUT_REDIRECT_ON
    if (g_xprintf_output_write)
        return xprintf_write_redirect(utf8_buf, XStrlen(utf8_buf));
#endif
    result = 0;
#ifdef _WIN32
    XPrintf_platformInitConsole();
#if XPRINTF_UTF8_CONSOLE
    result = xprintf_write_stdout(utf8_buf, XStrlen(utf8_buf));
#else
    {
        int gbk_len = XChar_utf8ToGbkStream(utf8_buf, 0, NULL, 0);
        if (gbk_len <= 0) return 0;
        {
            char* gbk_buf = (char*)XMalloc_System(gbk_len + 1);
            if (!gbk_buf) return 0;
            if (XChar_utf8ToGbkStream(utf8_buf, 0, gbk_buf, gbk_len + 1) > 0)
                result = xprintf_write_stdout(gbk_buf, XStrlen(gbk_buf));
            XFree_System(gbk_buf);
        }
    }
#endif
#else
    result = xprintf_write_stdout(utf8_buf, XStrlen(utf8_buf));
#endif
    return result;
}

/** @brief XPrintf_context 标签 → 消息类型。
 *  @details Qt 无同名映射（qDebug/qWarning 由调用点区分）；本库既有标签
 *           口径：XERROR_PRINTF 打 "XError" ⇒ Critical，XDEBUG_PRINTF 打
 *           "Debug"/空 ⇒ Debug。未知标签按 Debug 处理（不臆造类型）。
 *  @param label 标签；NULL/空串视为 Debug。
 *  @return 对应消息类型。
 */
static XMessageHandlerType xprintf_messageTypeFromLabel(const char* label)
{
    if (!label || !label[0]) return XMessageHandlerType_Debug;
    if (XStrcmp(label, "XError") == 0) return XMessageHandlerType_Critical;
    if (XStrcmp(label, "Warning") == 0) return XMessageHandlerType_Warning;
    if (XStrcmp(label, "Fatal") == 0) return XMessageHandlerType_Fatal;
    if (XStrcmp(label, "Info") == 0) return XMessageHandlerType_Info;
    return XMessageHandlerType_Debug;
}

/* ========================================================================== */
/*                            XPrintf_string                                   */
/* ========================================================================== */
int XPrintf_string(const XString* str)
{
    const char* utf8;
    int result;
    if (str == NULL)
        return 0;
    utf8 = XString_toUtf8(str);
    if (!utf8)
        return 0;
#if XPRINTF_OUTPUT_REDIRECT_ON
    if (g_xprintf_output_write) {
        result = xprintf_write_redirect(utf8, XStrlen(utf8));
        /* 原输出写完再镜像给处理器（旁路观察者；未安装时 no-op）。 */
        XMessageHandler_notify(XMessageHandlerType_Debug, NULL, utf8);
        return result;
    }
#endif
#ifdef _WIN32
    XPrintf_platformInitConsole();
#if XPRINTF_UTF8_CONSOLE
    result = xprintf_write_stdout(utf8, XStrlen(utf8));
#else
    {
        const char* local = XString_toLocal(str);
        result = local ? xprintf_write_stdout(local, XStrlen(local)) : 0;
    }
#endif
#else
    result = xprintf_write_stdout(utf8, XStrlen(utf8));
#endif
    /* 处理器拿 UTF-8 原文（不是控制台本地编码副本）。 */
    XMessageHandler_notify(XMessageHandlerType_Debug, NULL, utf8);
    return result;
}

/* ========================================================================== */
/*                              XPrintf_3                                     */
/* ========================================================================== */
int XPrintf_3(const char* utf8_str)
{
    int result;
    if (!utf8_str) return 0;
    /* 重定向 / Windows 控制台编码两条路径收口到 xprintf_outputUtf8，
     * 写出字节与重构前逐字相同；随后镜像给消息处理器。 */
    result = xprintf_outputUtf8(utf8_str);
    XMessageHandler_notify(XMessageHandlerType_Debug, NULL, utf8_str);
    return result;
}

/* ========================================================================== */
/*                              XPrintf_4                                     */
/* ========================================================================== */
int XPrintf_4(const XByteArray* array)
{
    size_t len;
    /* 字节数组按原始字节输出，可能含 NUL / 非 UTF-8 序列，**不做**消息
     * 处理器镜像（处理器消息是 NUL 结尾 UTF-8 文本；逐字节派发只会产出
     * 半截消息）。文本镜像走 XPrintf/XPrintf_3/XPrintf_string。 */
    if(!array||XByteArray_isEmpty_base((const XContainer*)array))
        return 0;
    len = XByteArray_size_base((const XContainer*)array);
#if XPRINTF_OUTPUT_REDIRECT_ON
    if (g_xprintf_output_write)
        return xprintf_write_redirect(XByteArray_data((XByteArray*)array), len);
#endif
    return xprintf_write_stdout((const char*)XByteArray_data((XByteArray*)array), len);
}

/* ========================================================================== */
/*                              XPrintf (主函数)                               */
/* ========================================================================== */
int XPrintf(const char* format, ...)
{
    int result;
    if (!format) return 0;

    va_list args;
    va_start(args, format);

    /* 步骤1：计算所需UTF-8缓冲区大小 */
    va_list args_copy;
    va_copy(args_copy, args);
    int utf8_len = vsnprintf(NULL, 0, format, args_copy) + 1;
    va_end(args_copy);

    if (utf8_len <= 0)
    {
        va_end(args);
        return 0;
    }

    /* 步骤2：格式化UTF-8内容 */
    char* utf8_buf = (char*)XMalloc_System(utf8_len);
    if (!utf8_buf)
    {
        va_end(args);
        return 0;
    }

    vsnprintf(utf8_buf, utf8_len, format, args);
    va_end(args);

    /* 步骤3：统一输出（重定向 / Windows 控制台编码 / stdout 三路径收口），
     * 随后把同一份 UTF-8 文本镜像给消息处理器。未安装处理器时 notify 是
     * no-op ⇒ 默认输出与重构前逐字相同。 */
    result = xprintf_outputUtf8(utf8_buf);
    XMessageHandler_notify(XMessageHandlerType_Debug, NULL, utf8_buf);

    XFree_System(utf8_buf);
    return result;
}

/* 先格式化用户参数，再由统一输出收口处理平台输出编码和换行。
 * 消息处理器拿**正文 + 文件/函数/行号上下文**（Qt 把 file/line/function
 * 放在 QMessageLogContext 里，而不是消息文本里）；控制台仍是原来那一行
 * 带 [FILE:...][FUNC:...][LINE:...] 的装饰文本，字节不变。 */
int XPrintf_context(const char* label, const char* file, const char* function,
                    int line, const char* format, ...)
{
    va_list args;
    va_list args_copy;
    int body_len;
    char* body;
    char* line_buf;
    int line_len;
    int result;
    XMessageHandlerContext context;

    if (!format) return 0;
    va_start(args, format);
    va_copy(args_copy, args);
    body_len = vsnprintf(NULL, 0, format, args_copy);
    va_end(args_copy);
    if (body_len < 0) {
        va_end(args);
        return 0;
    }
    body = (char*)XMalloc_System((size_t)body_len + 1u);
    if (!body) {
        va_end(args);
        return 0;
    }
    vsnprintf(body, (size_t)body_len + 1u, format, args);
    va_end(args);
    /* 装饰串与旧实现（委托 XPrintf 打印的格式串）逐字相同，含结尾换行。 */
    if (label && label[0]) {
        line_len = snprintf(NULL, 0, "%s [FILE:%s][FUNC:%s][LINE:%d]\n->%s\n",
                            label, file, function, line, body);
    } else {
        line_len = snprintf(NULL, 0, "[FILE:%s][FUNC:%s][LINE:%d]\n->%s\n",
                            file, function, line, body);
    }
    if (line_len < 0) {
        XFree_System(body);
        return 0;
    }
    line_buf = (char*)XMalloc_System((size_t)line_len + 1u);
    if (!line_buf) {
        XFree_System(body);
        return 0;
    }
    if (label && label[0])
        snprintf(line_buf, (size_t)line_len + 1u,
                 "%s [FILE:%s][FUNC:%s][LINE:%d]\n->%s\n",
                 label, file, function, line, body);
    else
        snprintf(line_buf, (size_t)line_len + 1u,
                 "[FILE:%s][FUNC:%s][LINE:%d]\n->%s\n",
                 file, function, line, body);
    result = xprintf_outputUtf8(line_buf);
    /* 既有标签口径：XERROR_PRINTF 打 "XError" ⇒ Critical；
     * XDEBUG_PRINTF 打 "Debug"/空 ⇒ Debug（映射见上方辅助函数）。 */
    XMessageHandlerContext_init(&context, file, line, function, "default");
    XMessageHandler_notify(xprintf_messageTypeFromLabel(label), &context, body);
    XFree_System(line_buf);
    XFree_System(body);
    return result;
}

int XPrintf_line(const char* prefix, const char* format, ...)
{
    va_list args;
    va_list args_copy;
    int body_len;
    char* body;
    int result;

    if (!format) return 0;
    va_start(args, format);
    va_copy(args_copy, args);
    body_len = vsnprintf(NULL, 0, format, args_copy);
    va_end(args_copy);
    if (body_len < 0) {
        va_end(args);
        return 0;
    }
    body = (char*)XMalloc_System((size_t)body_len + 1u);
    if (!body) {
        va_end(args);
        return 0;
    }
    vsnprintf(body, (size_t)body_len + 1u, format, args);
    va_end(args);
    result = XPrintf("%s%s\n", prefix ? prefix : "", body);
    XFree_System(body);
    return result;
}

/* ========================================================================== */
/*                              XPrintf_5                                     */
/* ========================================================================== */
int XPrintf_5(XChar* ch)
{
    /* 单字符入口是 XDebug 流式输出的原语：逐字符派发会把一条日志拆成
     * N 条单字消息，**不做**消息处理器镜像（整段文本镜像走 XPrintf /
     * XPrintf_3 / XPrintf_string）。 */
    if (!ch) return 0;

#ifdef _WIN32
#if XPRINTF_OUTPUT_REDIRECT_ON
    if (!g_xprintf_output_write)
#endif
    XPrintf_platformInitConsole();
#endif

    XChar chs[] = { *ch, 0 };
    char buff[5] = { 0 };
#if defined(_WIN32) && !XPRINTF_UTF8_CONSOLE
    /* GBK模式：XChar(UTF-16) -> GBK */
#if XPRINTF_OUTPUT_REDIRECT_ON
    if (g_xprintf_output_write)
        XChar_toUtf8Stream(chs, 1, (uint8_t*)buff, 5);
    else
#endif
        XChar_toLocalStream(chs, 1, buff, 5);
#else
    /* UTF-8模式：XChar(UTF-16) -> UTF-8 */
    XChar_toUtf8Stream(chs, 1, (uint8_t*)buff, 5);
#endif
#if XPRINTF_OUTPUT_REDIRECT_ON
    if (g_xprintf_output_write)
        return xprintf_write_redirect(buff, XStrlen(buff));
#endif
    return xprintf_write_stdout(buff, XStrlen(buff));
}
