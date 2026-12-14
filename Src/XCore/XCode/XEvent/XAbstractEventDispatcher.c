#include "XAbstractEventDispatcher.h"
#include "XAbstractEventDispatcher_Protected.h" /* 私有结构体完整定义与 _init/_deinit */
#include "XMemory.h"
#include "XCoreApplication.h"
#include "XVector.h"
#include "XDeviceTimerPrivate.h"
#include "XAbstractNativeEventFilter.h"
#include "XThreadData.h"
#include "XThread.h"
#include "XDateTime.h"
#include "XPrintf.h" /* [PUMPGAP 2026-10-29 诊断] 泵返回间隔对账。 */
#include <time.h>
#include "XFileDescriptor.h"
#include "XSocketNotifier.h"   /* poll(notifier fds)：激活信号发射 */
#include "XWindowEvent.h"      /* XPaintEvent（重型事件画像诊断） */
#include "XAbstractNetIoRing.h"
#include "XDeviceNetwork.h"
#include "XDeviceConsole.h"
#if (XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
     XCONSOLE_SHELL_ASYNC_ON && XCONSOLE_SHELL_MULTI_SESSION_ON && \
     XCONSOLE_SHELL_XTCPSERVER_BACKEND_ON) && \
    (XCONSOLE_SHELL_XSSHSERVER_BACKEND_ON || XCONSOLE_SHELL_XTELNETSERVER_BACKEND_ON)
#include "XConsoleShell_XTcpServer.h"
#include "XTcpServer.h"
#endif
#include <string.h>
#include <stdlib.h>
#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON
#include "XConsoleShell.h"
#include "XPrintf.h"
#include <stdio.h>
#endif
static XVector* global_nativeFilters;///< 本地事件过滤器列表
static XMutex* global_mutex = NULL;
#define PlatformPrivate(Dispatcher)  (((XAbstractEventDispatcher*)Dispatcher)->m_d_ptr)
#define GetXMutex(Dispatcher)         PlatformPrivate(Dispatcher)->mutex
#define Global_Lock             XMutex_lock(global_mutex)
#define Global_UnLock           XMutex_unlock(global_mutex)
#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON

typedef struct MainConsoleTransport {
    XFd inputFd;     /* 控制台设备 XFd。 */
    XFd backendFd;   /* 平台后端 XFd，仅用于事件 owner 绑定。 */
    bool endOfInput; /* 标准输入已到文件尾。 */
} MainConsoleTransport;

static int64_t console_read(void* userData, void* data, size_t size)
{
    MainConsoleTransport* transport = (MainConsoleTransport*)userData;
    int64_t result;
    if (!transport || (!data && size) || size == 0 ||
        transport->inputFd == XFD_INVALID) return -1;
    result = XDevice_read(transport->inputFd, data, (int64_t)size);
    return result;
}

static bool console_attach(void* userData, XConsoleShell* shell)
{
    MainConsoleTransport* transport = (MainConsoleTransport*)userData;
    int error = 0;
    (void)shell;
    if (!transport) return false;
    transport->inputFd = XDeviceConsole_openStandardInput(&error);
    transport->backendFd = XDeviceConsole_backendFd(transport->inputFd);
    transport->endOfInput = false;
    if (transport->inputFd != XFD_INVALID && shell) {
        if (transport->backendFd != XFD_INVALID)
            XFd_setObject(transport->backendFd, shell);
        shell->m_asyncInputEventDriven =
            XAbstractNetIoRing_global() != NULL &&
            XAbstractNetIoRing_isEnabled(XAbstractNetIoRing_global()) &&
            XFd_get(transport->backendFd) != NULL &&
            XFd_type(transport->backendFd) == XFD_TYPE_CONSOLE;
        if (shell->m_asyncInputEventDriven)
            (void)XConsoleShell_notifyInput(shell);
    }
    return transport->inputFd != XFD_INVALID;
}

static void console_detach(void* userData, XConsoleShell* shell)
{
    MainConsoleTransport* transport = (MainConsoleTransport*)userData;
    (void)shell;
    if (!transport) return;
    if (shell) shell->m_asyncInputEventDriven = false;
    if (transport->backendFd != XFD_INVALID)
        XFd_setObject(transport->backendFd, NULL);
    if (transport->inputFd != XFD_INVALID) {
        XDeviceConsole_close(transport->inputFd);
        transport->inputFd = XFD_INVALID;
    }
    transport->backendFd = XFD_INVALID;
}

static bool console_input_echo(void* userData, bool enabled)
{
    MainConsoleTransport* transport = (MainConsoleTransport*)userData;
    if (!transport || transport->inputFd == XFD_INVALID) return false;
    return XDeviceConsole_setEcho(transport->inputFd, enabled);
}

static void console_prompt(void* userData, XConsoleShell* shell)
{
    const char* name = NULL;
    (void)userData;
#if XCONSOLE_SHELL_LOGIN_ON
    name = XConsoleShellLogin_userName(shell);
#endif
    if (!name || !name[0]) name = XCONSOLE_SHELL_DEFAULT_PROMPT_NAME;
    (void)XConsoleShell_writeUtf8(shell, name);
    (void)XConsoleShell_writeUtf8(shell, "> ");
}

static int64_t console_write(void* userData, const void* data, size_t size)
{
    (void)userData;
    if ((!data && size) || (size && fwrite(data, 1, size, stdout) != size)) return -1;
    return (int64_t)size;
}

static bool console_flush(void* userData)
{
    (void)userData;
    return fflush(stdout) == 0;
}

#if !XCONSOLE_SHELL_CONSOLE_ON
/* 本地控制台关闭时 Shell 主 I/O 仍需要一个可用的 write/flush，但输出应丢弃，
 * 不向程序 stdout 打印任何 Shell 内容。 */
static int64_t console_null_write(void* userData, const void* data, size_t size)
{
    (void)userData;
    (void)data;
    return (int64_t)size;
}

static bool console_null_flush(void* userData)
{
    (void)userData;
    return true;
}
#endif

static XConsoleShell* create_shell(MainConsoleTransport* transport)
{
    XConsoleShellIo io;
    XConsoleShell* shell;
    XMemset(&io, 0, sizeof(io));
#if XCONSOLE_SHELL_CONSOLE_ON
    io.read = console_read;
    io.write = console_write;
    io.flush = console_flush;
    io.inputAttach = console_attach;
    io.inputDetach = console_detach;
    io.inputEcho = console_input_echo;
    io.prompt = console_prompt;
#else
    /* 本地控制台关闭：不附加标准输入，Shell 的输出直接丢弃，不打印提示符。
       保留 read 仅用于满足 Shell 异步启动的接口约束，实际不会读取 stdin。 */
    io.read = console_read;
    io.write = console_null_write;
    io.flush = console_null_flush;
#endif
    io.userData = transport;
    shell = XConsoleShell_create(&io);
    if (!shell) {
        XPrintf("默认 Shell 初始化失败\n");
        return NULL;
    }
    return shell;
}

static void console_show_initial_prompt(XAbstractEventDispatcherPrivate* dp)
{
#if XCONSOLE_SHELL_CONSOLE_ON
    if (!dp || dp->m_consolePromptShown || !dp->m_consoleTransport ||
        !dp->m_consoleShell)
        return;
    console_prompt((MainConsoleTransport*)dp->m_consoleTransport,
                   (XConsoleShell*)dp->m_consoleShell);
    dp->m_consolePromptShown = true;
#endif
}

#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON && XCONSOLE_SHELL_XSSHSERVER_BACKEND_ON && \
    XCONSOLE_SHELL_MULTI_SESSION_ON && XCONSOLE_SHELL_XTCPSERVER_BACKEND_ON
static bool console_ssh_attach(XAbstractEventDispatcher* self)
{
    XAbstractEventDispatcherPrivate* dp;
    XConsoleShellXTcpServerAdapter* adapter;
    XTcpServer* server;
    if (!self || !self->m_d_ptr || !self->m_d_ptr->m_consoleShell) return false;
    dp = self->m_d_ptr;
    if (dp->m_consoleSshServer && dp->m_consoleSshAdapter) return true;

    server = XTcpServer_create();
    adapter = (XConsoleShellXTcpServerAdapter*)XCalloc_System(1, sizeof(*adapter));
    if (!server || !adapter) {
        if (server) XClassDelete((XClass*)server);
        if (adapter) XFree_System(adapter);
        return false;
    }
    if (!XTcpServer_listen(server, NULL,
                           (uint16_t)XCONSOLE_SHELL_XSSH_SERVER_PORT)) {
        XClassDelete((XClass*)server);
        XFree_System(adapter);
        return false;
    }
    XConsoleShellXTcpServerAdapter_init(
        adapter, (XConsoleShell*)dp->m_consoleShell, server);
    dp->m_consoleSshServer = server;
    dp->m_consoleSshAdapter = adapter;
    XPrintf("默认 SSH 服务端监听端口: %u\n",
            (unsigned)XTcpServer_serverPort(server));
    return true;
}

static void console_ssh_pump(XAbstractEventDispatcherPrivate* dp)
{
    XConsoleShellXTcpServerAdapter* adapter;
    if (!dp || !dp->m_consoleSshServer || !dp->m_consoleSshAdapter) return;
    adapter = (XConsoleShellXTcpServerAdapter*)dp->m_consoleSshAdapter;
    (void)XConsoleShellXTcpServerAdapter_acceptPending(adapter);
    (void)XConsoleShellXTcpServerAdapter_pump(adapter, 4096);
}

static void console_ssh_detach(XAbstractEventDispatcherPrivate* dp)
{
    XConsoleShellXTcpServerAdapter* adapter;
    XTcpServer* server;
    if (!dp) return;
    adapter = (XConsoleShellXTcpServerAdapter*)dp->m_consoleSshAdapter;
    server = (XTcpServer*)dp->m_consoleSshServer;
    if (adapter) {
        XConsoleShellXTcpServerAdapter_closeAll(adapter);
        XFree_System(adapter);
        dp->m_consoleSshAdapter = NULL;
    }
    if (server) {
        XTcpServer_close(server);
        XClassDelete((XClass*)server);
        dp->m_consoleSshServer = NULL;
    }
}
#endif

#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON && XCONSOLE_SHELL_XTELNETSERVER_BACKEND_ON && \
    XCONSOLE_SHELL_MULTI_SESSION_ON && XCONSOLE_SHELL_XTCPSERVER_BACKEND_ON
static bool console_telnet_attach(XAbstractEventDispatcher* self)
{
    XAbstractEventDispatcherPrivate* dp;
    XConsoleShellXTcpServerAdapter* adapter;
    XTcpServer* server;
    if (!self || !self->m_d_ptr || !self->m_d_ptr->m_consoleShell) return false;
    dp = self->m_d_ptr;
    if (dp->m_consoleTelnetServer && dp->m_consoleTelnetAdapter) return true;

    server = XTcpServer_create();
    adapter = (XConsoleShellXTcpServerAdapter*)XCalloc_System(1, sizeof(*adapter));
    if (!server || !adapter) {
        if (server) XClassDelete((XClass*)server);
        if (adapter) XFree_System(adapter);
        return false;
    }
    if (!XTcpServer_listen(server, NULL,
                           (uint16_t)XCONSOLE_SHELL_XTELNET_SERVER_PORT)) {
        XClassDelete((XClass*)server);
        XFree_System(adapter);
        return false;
    }
    if (!XConsoleShellXTcpServerAdapter_initProtocol(
            adapter, (XConsoleShell*)dp->m_consoleShell, server,
            XConsoleShellXTcpServerProtocol_Telnet)) {
        XClassDelete((XClass*)server);
        XFree_System(adapter);
        return false;
    }
    dp->m_consoleTelnetServer = server;
    dp->m_consoleTelnetAdapter = adapter;
    XPrintf("默认 Telnet 服务端监听端口: %u\n",
            (unsigned)XTcpServer_serverPort(server));
    return true;
}

static void console_telnet_pump(XAbstractEventDispatcherPrivate* dp)
{
    XConsoleShellXTcpServerAdapter* adapter;
    if (!dp || !dp->m_consoleTelnetServer || !dp->m_consoleTelnetAdapter) return;
    adapter = (XConsoleShellXTcpServerAdapter*)dp->m_consoleTelnetAdapter;
    (void)XConsoleShellXTcpServerAdapter_acceptPending(adapter);
    (void)XConsoleShellXTcpServerAdapter_pump(adapter, 4096);
}

static void console_telnet_detach(XAbstractEventDispatcherPrivate* dp)
{
    XConsoleShellXTcpServerAdapter* adapter;
    XTcpServer* server;
    if (!dp) return;
    adapter = (XConsoleShellXTcpServerAdapter*)dp->m_consoleTelnetAdapter;
    server = (XTcpServer*)dp->m_consoleTelnetServer;
    if (adapter) {
        XConsoleShellXTcpServerAdapter_closeAll(adapter);
        XFree_System(adapter);
        dp->m_consoleTelnetAdapter = NULL;
    }
    if (server) {
        XTcpServer_close(server);
        XClassDelete((XClass*)server);
        dp->m_consoleTelnetServer = NULL;
    }
}
#endif

static bool console_shell_attach(XAbstractEventDispatcher* self)
{
    XAbstractEventDispatcherPrivate* dp;
    MainConsoleTransport* transport;
    XConsoleShell* shell;
    if (!self || !self->m_d_ptr) return false;
    dp = self->m_d_ptr;
    if (dp->m_consoleShell) return true;
    transport = (MainConsoleTransport*)XCalloc_System(1, sizeof(MainConsoleTransport));
    if (!transport) return false;
    transport->inputFd = XFD_INVALID;
    transport->backendFd = XFD_INVALID;
    transport->endOfInput = false;
    shell = create_shell(transport);
    if (!shell) {
        XFree_System(transport);
        return false;
    }
#if XCONSOLE_SHELL_ASYNC_ON && !XCONSOLE_SHELL_CONSOLE_ON
    /* 本地控制台关闭时 inputAttach 为空，Shell 创建阶段不会自动启动异步；
       但 SSH/Telnet 会话仍需 Shell 处于运行态，这里显式启动且不读取 stdin。 */
    if (!XConsoleShell_startAsync(shell)) {
        XClassDelete(shell);
        XFree_System(transport);
        return false;
    }
#endif
    dp->m_consoleTransport = transport;
    dp->m_consoleShell = shell;
    return true;
}

XConsoleShell* XAbstractEventDispatcher_consoleShell(XAbstractEventDispatcher* self)
{
    if (!console_shell_attach(self)) return NULL;
#if !(XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
      XCONSOLE_SHELL_ASYNC_ON && XCONSOLE_SHELL_XSSHSERVER_BACKEND_ON && \
      XCONSOLE_SHELL_MULTI_SESSION_ON && XCONSOLE_SHELL_XTCPSERVER_BACKEND_ON)
    console_show_initial_prompt(self->m_d_ptr);
#endif
    return (XConsoleShell*)self->m_d_ptr->m_consoleShell;
}

int XAbstractEventDispatcher_runDefaultShell(XAbstractEventDispatcher* self)
{
    if (!console_shell_attach(self)) return 1;
#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON && XCONSOLE_SHELL_XSSHSERVER_BACKEND_ON && \
    XCONSOLE_SHELL_MULTI_SESSION_ON && XCONSOLE_SHELL_XTCPSERVER_BACKEND_ON
    if (!console_ssh_attach(self)) return 2;
#endif
#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON && XCONSOLE_SHELL_XTELNETSERVER_BACKEND_ON && \
    XCONSOLE_SHELL_MULTI_SESSION_ON && XCONSOLE_SHELL_XTCPSERVER_BACKEND_ON
    if (!console_telnet_attach(self)) return 3;
#endif
#if XCONSOLE_SHELL_CONSOLE_ON
    console_show_initial_prompt(self->m_d_ptr);
#endif
    return XCoreApplication_exec();
}
#endif
// 前向声明虚函数
static bool VXAbstractEventDispatcher_processEvents(XAbstractEventDispatcher* self, XEventLoopProcessEventsFlags flags);
static void VXAbstractEventDispatcher_registerSocketNotifier(XAbstractEventDispatcher* self, XSocketNotifier* notifier);
static void VXAbstractEventDispatcher_unregisterSocketNotifier(XAbstractEventDispatcher* self, XSocketNotifier* notifier);
static void VXAbstractEventDispatcher_registerTimer(XAbstractEventDispatcher* self, XTimerId timerId, XDuration interval, XTimerType timerType, XObject* object);
static bool VXAbstractEventDispatcher_unregisterTimer(XAbstractEventDispatcher* self, XTimerId timerId);
static bool VXAbstractEventDispatcher_unregisterTimers(XAbstractEventDispatcher* self, XObject* object);
static XVector* VXAbstractEventDispatcher_timersForObject(const XAbstractEventDispatcher* self, const XObject* object);
static XDuration VXAbstractEventDispatcher_remainingTime(const XAbstractEventDispatcher* self, XTimerId timerId);
static void VXAbstractEventDispatcher_wakeUp(XAbstractEventDispatcher* self);
static void VXAbstractEventDispatcher_interrupt(XAbstractEventDispatcher* self);
static void VXAbstractEventDispatcher_startingUp(XAbstractEventDispatcher* self);
static void VXAbstractEventDispatcher_closingDown(XAbstractEventDispatcher* self);
static void VXAbstractEventDispatcher_deinit(XAbstractEventDispatcher* self);

static void global_init();

// ===================================================================
// === 虚函数表初始化 ================================================
// ===================================================================

/* ======================================================================
 * 周期轮询回调（USB Host/Gadget、串口等需周期处理的设备）
 * ====================================================================== */

typedef struct XAbstractEventDispatcher_PollEntry
{
    XAbstractEventDispatcher_PollCallback m_callback;
    void* m_userData;
    struct XAbstractEventDispatcher_PollEntry* m_next;
    bool m_removed;
} XAbstractEventDispatcher_PollEntry;

static void xPollDispatch(XAbstractEventDispatcherPrivate* dp)
{
    XAbstractEventDispatcher_PollEntry* entry;
    XAbstractEventDispatcher_PollEntry** pp;
    if (!dp || !dp->m_pollCallbacks) return;
    /* 调用所有未标记删除的回调 */
    entry = (XAbstractEventDispatcher_PollEntry*)dp->m_pollCallbacks;
    while (entry) {
        XAbstractEventDispatcher_PollEntry* next = entry->m_next;
        if (!entry->m_removed && entry->m_callback) {
            entry->m_callback(entry->m_userData);
        }
        entry = next;
    }
    /* 懒回收已删除的节点 */
    pp = (XAbstractEventDispatcher_PollEntry**)&dp->m_pollCallbacks;
    while (*pp) {
        if ((*pp)->m_removed) {
            XAbstractEventDispatcher_PollEntry* dead = *pp;
            *pp = dead->m_next;
            XFree_System(dead);
        } else {
            pp = &(*pp)->m_next;
        }
    }
}

XHandle XAbstractEventDispatcher_addPollCallback(
    XAbstractEventDispatcher_PollCallback callback, void* userData)
{
    XAbstractEventDispatcher* disp = XAbstractEventDispatcher_instance(NULL);
    XAbstractEventDispatcherPrivate* dp;
    XAbstractEventDispatcher_PollEntry* entry;
    if (!disp || !callback) return NULL;
    dp = disp->m_d_ptr;
    if (!dp) return NULL;
    entry = (XAbstractEventDispatcher_PollEntry*)XCalloc_System(1, sizeof(*entry));
    if (!entry) return NULL;
    entry->m_callback = callback;
    entry->m_userData = userData;
    entry->m_next = (XAbstractEventDispatcher_PollEntry*)dp->m_pollCallbacks;
    entry->m_removed = false;
    dp->m_pollCallbacks = entry;
    return (XHandle)entry;
}

void XAbstractEventDispatcher_removePollCallback(XHandle handle)
{
    XAbstractEventDispatcher_PollEntry* entry = (XAbstractEventDispatcher_PollEntry*)handle;
    if (!entry) return;
    entry->m_removed = true;
    /* 实际释放在下一次 xPollDispatch 中懒回收 */
}

/* ====================================================================== */

void XAbstractEventDispatcherPrivate_init(XAbstractEventDispatcherPrivate* dp)
{
    dp->m_hrtimerGroup = NULL;
    dp->m_notifiers = NULL;
    dp->m_ioRing = NULL;
    dp->m_pollCallbacks = NULL;
    XAtomic_init(dp->m_interrupt, false);
    dp->m_threadData = NULL;
    /* 进程级时间轮只由 XDeviceTimer 初始化；每线程红黑树保持按需创建。 */
    (void)XDeviceTimer_register();
#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON
    dp->m_consoleTransport = NULL;
    dp->m_consoleShell = NULL;
    dp->m_consolePromptShown = false;
#endif
#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON && XCONSOLE_SHELL_XSSHSERVER_BACKEND_ON && \
    XCONSOLE_SHELL_MULTI_SESSION_ON && XCONSOLE_SHELL_XTCPSERVER_BACKEND_ON
    dp->m_consoleSshServer = NULL;
    dp->m_consoleSshAdapter = NULL;
#endif
#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON && XCONSOLE_SHELL_XTELNETSERVER_BACKEND_ON && \
    XCONSOLE_SHELL_MULTI_SESSION_ON && XCONSOLE_SHELL_XTCPSERVER_BACKEND_ON
    dp->m_consoleTelnetServer = NULL;
    dp->m_consoleTelnetAdapter = NULL;
#endif
}

void XAbstractEventDispatcherPrivate_deinit(XAbstractEventDispatcherPrivate * dp)
{
    XAbstractEventDispatcher_PollEntry* pollEntry;
#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON && XCONSOLE_SHELL_XSSHSERVER_BACKEND_ON && \
    XCONSOLE_SHELL_MULTI_SESSION_ON && XCONSOLE_SHELL_XTCPSERVER_BACKEND_ON
    console_ssh_detach(dp);
#endif
#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON && XCONSOLE_SHELL_XTELNETSERVER_BACKEND_ON && \
    XCONSOLE_SHELL_MULTI_SESSION_ON && XCONSOLE_SHELL_XTCPSERVER_BACKEND_ON
    console_telnet_detach(dp);
#endif
#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON
    /* 默认 Shell 由调度器托管，析构时先停止异步并释放传输。 */
    if (dp->m_consoleShell) {
        XClassDelete((XConsoleShell*)dp->m_consoleShell);
        dp->m_consoleShell = NULL;
    }
    if (dp->m_consoleTransport) {
        XFree_System(dp->m_consoleTransport);
        dp->m_consoleTransport = NULL;
    }
#endif
    /* 事件循环不再运行时，已注销和仍登记的回调都不能再依赖下一轮懒回收。 */
    pollEntry = (XAbstractEventDispatcher_PollEntry*)dp->m_pollCallbacks;
    while (pollEntry) {
        XAbstractEventDispatcher_PollEntry* next = pollEntry->m_next;
        XFree_System(pollEntry);
        pollEntry = next;
    }
    dp->m_pollCallbacks = NULL;
    /* 高精度红黑树由 XDeviceTimer 统一管理，但实例仍归当前调度器所有。 */
    if (dp->m_notifiers)
    {
        XClassDelete(dp->m_notifiers);
        dp->m_notifiers = NULL;
    }
    /* ioRing 是全局单例，生命周期独立，此处仅清空指针 */
    dp->m_ioRing = NULL;
}

XVtable* XAbstractEventDispatcher_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XAbstractEventDispatcher)

        // 继承 XObject 的虚函数表
        XVTABLE_INHERIT_XCLASS(XObject);

    // 添加本类虚函数
    void* table[] = {
        (void*)VXAbstractEventDispatcher_processEvents,
        (void*)VXAbstractEventDispatcher_registerSocketNotifier,
        (void*)VXAbstractEventDispatcher_unregisterSocketNotifier,
        (void*)VXAbstractEventDispatcher_registerTimer,
        (void*)VXAbstractEventDispatcher_unregisterTimer,
        (void*)VXAbstractEventDispatcher_unregisterTimers,
        (void*)VXAbstractEventDispatcher_timersForObject,
        (void*)VXAbstractEventDispatcher_remainingTime,
        (void*)VXAbstractEventDispatcher_wakeUp,
        (void*)VXAbstractEventDispatcher_interrupt,
        (void*)VXAbstractEventDispatcher_startingUp,
        (void*)VXAbstractEventDispatcher_closingDown
    };
    XVTABLE_ADD_FUNC_LIST_DEFAULT(table);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, (void*)VXAbstractEventDispatcher_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(XAbstractEventDispatcher);

    return XVTABLE_DEFAULT;
}

// ===================================================================
// === 对象创建与初始化 ==============================================
// ===================================================================

XAbstractEventDispatcher* XAbstractEventDispatcher_create_ex(XMemoryType memory, XObject* parent)
{
    XAbstractEventDispatcher* self = (XAbstractEventDispatcher*)XMemory_malloc(sizeof(XAbstractEventDispatcher), memory);
    if (self) {
        XAbstractEventDispatcher_init(self, parent);
        Set_Class_Memory(self, memory); Set_Class_IsHeap(self, true);
    }
    return self;
}

void XAbstractEventDispatcher_init(XAbstractEventDispatcher* self, XObject* parent)
{
    if (ISNULL(self, "self is NULL in XAbstractEventDispatcher_init")) {
        return;
    }

    // 初始化基类（XObject）
    XObject_init((XObject*)self);
    XClassGetVtable(self) = XAbstractEventDispatcher_class_init();

    // 设置父对象
    XObject_setParent((XObject*)self, (XObject*)parent);

    ///* 不能在这里分配并初始化私有数据，这个类要被继承，子类需要扩展数据*/
    //self->m_d_ptr = (XAbstractEventDispatcherPrivate*)XMalloc_System(sizeof(XAbstractEventDispatcherPrivate));
    //if (self->m_d_ptr) {
    //    XAbstractEventDispatcherPrivate_init(self->m_d_ptr);
    //}

    global_init();
    //self->m_hrtimerGroup = XHrTimerGroup_create(1);
  
}

// ===================================================================
// === 虚函数默认实现（纯虚函数应由子类重写，此处提供空/错误实现）===
// ===================================================================

/** @brief 无 ioRing 主线程 poll 等待的 fd 快照上限（超出者退化为
 *  心跳轮询覆盖，见 processEvents 回退分支注释）。 */
static bool VXAbstractEventDispatcher_processEvents(XAbstractEventDispatcher* self, XEventLoopProcessEventsFlags flags)
{
    XAtomic_store_bool(&self->m_d_ptr->m_interrupt, false, XAtomic_MemoryOrder_Release);

    /* 1. 先处理定时器任务 */
    XDeviceTimer_process(self, XAbstractEventDispatcher_isMainThread(self));

    /* 周期轮询回调（USB Host/Gadget、串口等需周期处理的设备） */
    xPollDispatch(self->m_d_ptr);
    XAbstractNetIoRing* ioRing = self->m_d_ptr->m_ioRing;
    if (XAbstractEventDispatcher_isMainThread(self))
    {
        /* 2. 处理 I/O 事件（仅主线程轮询共享 IOCP/epoll 完成端口，
         *    工作线程不触碰共享 IOCP，防止窃取主线程的 I/O 完成事件） */

        if (ioRing && XAbstractNetIoRing_isEnabled(ioRing))
        {
            XAbstractNetIoRing_processReady(ioRing);
        }
    }

    /* 3. 处理投递事件（含定时器/I/O 产生的事件）
     * [TIMER 保底派发 2026-10-29] 定时器事件由后端提取后投递进同一条
     * posted 队列，与推帧洪水按优先级稳定序排队——持续推帧时 TIMER 事
     * 件被压在整批非定时事件之后，实测派发排队缺口 ~921ms（板上
     * Modbus 50ms 轮询 TICKGAP 对账：提取层零迟滞、缺口全在队列段）。
     * 两圈派发：第一圈只派发 TIMER 类事件，第二圈按原有顺序派发其余
     * （第一圈已派槽位经 m_event 置空守卫自然跳过）。越车边界：输入
     * 事件之前——TIMER 只越过首个待派用户输入事件之前的队列段，输入
     * 一旦在队，其后事件（含 TIMER）严格按原序，键盘连删节拍/收口
     * 语义不因保底圈改变（实测无此边界时 ⑦.13 起振/收口断言翻红）。
     * 对标 Qt 定时器事件不经普通队列合并的语义。 */
    size_t size = 0;
    XVector* events = XThreadData_takePostedEvents();
    if (events)
    {
        int timerPass;
        size_t postCount = XContainerSize(events);
        XPostEvent* posts = (XPostEvent*)XContainerDataAddr(events);
        size_t firstInputIdx = postCount;
        size_t scanIdx;
        if (!XThreadData_pushActivePostedEvents(events)) {
            XThreadData_push_front_list(events);
            XClassDelete(events);
            return false;
        }
        for (scanIdx = 0; scanIdx < postCount; ++scanIdx)
        {
            XPostEvent* scanned = &posts[scanIdx];
            if (scanned->m_event &&
                scanned->m_event->m_input_event == XEventLoop_ExcludeUserInputEvents)
            {
                firstInputIdx = scanIdx;
                break;
            }
        }
        for (timerPass = 1; timerPass >= 0; --timerPass)
        {
            size_t slotIdx = 0;
            for_each_iterator(events, XVector, it)
            {
                XPostEvent* ePost = XVector_iterator_data(&it);
                size_t curSlot = slotIdx++;
                if (!ePost|| !ePost->m_event) continue;
                if (timerPass)
                {
                    if (ePost->m_event->m_type != XEVENT_TYPE_TIMER) continue;
                    if (curSlot >= firstInputIdx) continue;
                }
                if (ePost->m_event->m_type == XEVENT_TYPE_DEFERRED_DELETE
                    && !XDeferredDeleteEvent_shouldDeliver((XDeferredDeleteEvent*)ePost->m_event,
                                                            XThreadData_current(), false))
                {
                    continue;
                }
                if ((flags & XEventLoop_ExcludeUserInputEvents) && ePost->m_event->m_input_event == XEventLoop_ExcludeUserInputEvents)
                {
                    continue;
                }
                if ((flags & XEventLoop_ExcludeSocketNotifiers) && ePost->m_event->m_type == XEVENT_TYPE_SOCK_ACT) {
                    continue;
                }
                if ((flags & XEventLoop_X11ExcludeTimers) && ePost->m_event->m_type == XEVENT_TYPE_TIMER) {
                    continue;
                }
                if (!ePost->m_receiver||ePost->m_receiver->m_is_deleting_children)
                {
                    XThreadData_discardPostedEvent(ePost);
                    ++size;
                    continue;
                }
                XThreadData_deliverPostedEvent(ePost);
                ++size;
            }
        }
        XThreadData_popActivePostedEvents(events);
        XThreadData_push_front_list(events);
        XClassDelete(events);
    }

#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON && XCONSOLE_SHELL_XSSHSERVER_BACKEND_ON && \
    XCONSOLE_SHELL_MULTI_SESSION_ON && XCONSOLE_SHELL_XTCPSERVER_BACKEND_ON
    /* 默认 SSH Server 与主事件循环共用线程，避免引入额外线程和竞态。 */
    console_ssh_pump(self->m_d_ptr);
#endif
#if XCONSOLE_SHELL_ON && XCONSOLE_SHELL_COMMAND_ON && XCONSOLE_SHELL_IO_ON && \
    XCONSOLE_SHELL_ASYNC_ON && XCONSOLE_SHELL_XTELNETSERVER_BACKEND_ON && \
    XCONSOLE_SHELL_MULTI_SESSION_ON && XCONSOLE_SHELL_XTCPSERVER_BACKEND_ON
    /* 默认 Telnet Server 与主事件循环共用线程，避免引入额外线程和竞态。 */
    console_telnet_pump(self->m_d_ptr);
#endif

    /* 4. Qt 6.8: 阻塞等待（对标 QAbstractEventDispatcher::processEvents 的 WaitForMoreEvents）
     *    - 检查 canWait: 有事件时不阻塞（对标 QThreadData::canWait）
     *    - 检查 m_interrupt: 被 exit() 中断时不阻塞（对标 Qt 6.8 interrupt() 唤醒）
     */
    if ((flags & XEventLoop_WaitForMoreEvents) && size == 0
        && !XAtomic_load_bool(&self->m_d_ptr->m_interrupt, XAtomic_MemoryOrder_Acquire)
        && XThreadData_canWait(XThreadData_current()))
    {
        /* 计算超时：统一截止查询（高精度红黑树 + 主线程的全局时间轮普通
         * 定时器，见 XDeviceTimer_nextPreciseDeadline），对标 Qt 6.8
         * QEventDispatcherUNIX 的"阻塞时长 = 最近一个定时器的剩余时间"。 */
        uint64_t deadlineNs = XDeviceTimer_nextPreciseDeadline(self);
        int timeoutMs = -1;
        if (deadlineNs != UINT64_MAX)
        {
            /* 双时钟轴归一（交互模式 exec 忙轮活锁的根修，L 路 2026-09-27）：
             * nextPreciseDeadline 聚合的两个定时器后端各在一条时钟轴上——
             *  - HrTimerGroup（Precise）：纳秒轴（XDateTime_currentNSecsSinceEpoch）；
             *  - 全局时间轮（Coarse）：毫秒轴 ×1e6。
             * [2026-11-05 纪元口径统一后] 两轴已由同一组纪元锚派生
             * （桌面端 monolithic 源 + 首调墙钟基线），ns/1e6 == ms 严格成立，
             * 理论上不再需要分轴。但**裸机后端仍是两条轴**（STM32 的
             * ms 是 FreeRTOS tick，ns 由 ms×1e6 派生；ESP8266 类似），且
             * 时间轮在未对齐冷启动刻度时会短暂返回相对刻度——保留按量纲
             * 选轴的判据，代价极小、且对任一后端都不会错。
             * 1e18 ns 分界：墙钟/纪元轴 2001-09 之后恒超 1e18；相对量纲轴
             * 即使连续开机 31.7 年也到不了。 */
            uint64_t nowNs;
            if (deadlineNs >= 1000000000000000000ULL)
                nowNs = (uint64_t)XDateTime_currentNSecsSinceEpoch();
            else
                nowNs = (uint64_t)XDateTime_currentMSecsSinceEpoch() * 1000000ULL;
            int64_t ns = (int64_t)deadlineNs - (int64_t)nowNs;
            /* 1ms 粒度向上取整（§23.4 规划 5）：时间轮到期刻度按毫秒量化，
             * 向上取整保证唤醒时 tick 已推进到到期毫秒、定时器即刻兑现；
             * 若向下截断，残余亚毫秒会不断产生 0 超时的空转迭代（忙等）。 */
            int64_t remainMs = (ns <= 0) ? 0 : (ns + 999999) / 1000000;
            /* 远期定时器封顶，防止超出 int 及各等待后端的毫秒范围 */
            if (remainMs > 999999999) remainMs = 999999999;
            /* 双时钟轴归一根修时误删「截止→等待」赋值（d01b3ca2 只留护栏
             * 与残留 remainMs 死存储）：timeoutMs 恒 -1 → 一律落到下方
             * 20ms 心跳——有定时器也按心跳节拍醒圈，阻塞等待被钳回心跳
             * 量化（2026-10-04 mcgs round1 wake 探针实证：两端环层
             * timeoutRounds ~230/5s、srv-udp 派发 p50=15.8ms≈一圈、
             * cli-udp 突发 p95≈25ms≈一圈）。恢复赋值：有定时器时严格按
             * 最近截止等待，无定时器仍走 20ms 心跳兜底。 */
            timeoutMs = (int)remainMs;
            /* 忙轮护栏：TO=0 表示按轴换算截止已到，但后端（全局时间轮的
             * 刻度消费）兑现存在延迟窗口——此时若以 0 超时 poll 会退化成
             * 每秒十万次的空转轮（实测占满半核）。钳到 1ms（= 时间轮自身
             * 精度）既保证到期定时器仍是最先兑现项，又把空轮封顶在
             * 千次/秒量级。 */
            if (timeoutMs == 0) timeoutMs = 1;
        }
        /* 空转保护：无任何定时器（截止查询返回 UINT64_MAX）时维持既有
         * 20ms 心跳节拍，兜底驱动周期轮询回调（USB/串口/原生事件泵）；
         * 有定时器时严格按最近截止等待，不再钳到 20ms——醒来必有进展：
         * 要么 I/O/投递事件就绪，要么定时器到期由下一轮开头的
         * XDeviceTimer_process 兑现并重设截止，因此不引入忙等。 */
        if (timeoutMs < 0) timeoutMs = 20;
        /* 轮询回调节奏兜底（2026-10-04 mcgs 战役 round2）：poll 回调链
         * （fbdev 触摸 xpfi_pump/串口/USB/远程帧泵 poll 口）不经 fd 就绪
         * 唤醒，只在事件循环圈边界执行——若按远期定时器截止长阻塞，
         * 回调会被饿到下个定时器到期（慢定时器页面触摸延迟可劣化到秒
         * 级，替掉被误删赋值期间 20ms 心跳事实上的回调节拍）。截止等待
         * 保留（≤20ms 的近截止按截止醒，远程会话 8ms 泵兜底定时器因此
         * 生效），超 20ms 一律钳回心跳，维持既有回调最坏一圈节拍。 */
        if (timeoutMs > 20) timeoutMs = 20;

        if (XAbstractEventDispatcher_isMainThread(self))
        {
            /* 主线程：阻塞在 IOCP 完成端口上（I/O 完成事件唤醒） */
            if (ioRing && XAbstractNetIoRing_isEnabled(ioRing))
            {
#ifndef XEVENT_PUMPGAP_ON
#define XEVENT_PUMPGAP_ON 0   /* 泵间隔对账诊断打点；排查事件泵睡死/时间轮失速时置 1 */
#endif
#if XEVENT_PUMPGAP_ON
                /* [PUMPGAP 2026-10-29 诊断] 泵返回间隔对账：两次返回的
                 * MONOTONIC 间隔 >200ms 打点（判事件泵睡死 vs 时间轮
                 * 兑现失速——主循环 921ms 冻结终审）。时间源走
                 * XDateTime_currentMSecsSinceEpoch（单调毫秒，跨平台；
                 * 原 clock_gettime 直呼在 Windows 编不过——"Src/ 禁止
                 * 直呼平台时间源"）。 */
                static uint64_t s_pumpLastWakeMs = 0;
                static int s_pumpGuard = 0;
                uint64_t now0Ms, now1Ms;
                now0Ms = (uint64_t)XDateTime_currentMSecsSinceEpoch();
                if (!s_pumpGuard) { s_pumpLastWakeMs = now0Ms; s_pumpGuard = 1; }
                XAbstractEventDispatcher_aboutToBlock_signal(self);
                XAbstractNetIoRing_waitForEvents_base(ioRing, timeoutMs);
                XAbstractEventDispatcher_awake_signal(self);
                now1Ms = (uint64_t)XDateTime_currentMSecsSinceEpoch();
                if (now1Ms - s_pumpLastWakeMs > 200u)
                    XPrintf("[PUMPGAP] %u ms since last pump return\n",
                            (unsigned)(now1Ms - s_pumpLastWakeMs));
                s_pumpLastWakeMs = now1Ms;
#else
                XAbstractEventDispatcher_aboutToBlock_signal(self);
                XAbstractNetIoRing_waitForEvents_base(ioRing, timeoutMs);
                XAbstractEventDispatcher_awake_signal(self);
#endif
            }
        }
        else
        {
            /* 工作线程：阻塞在线程局部信号量上（不触碰共享 IOCP，
             *    防止窃取主线程的 I/O 完成事件；由 postEvent -> signalWake 唤醒） */
            if (self->m_d_ptr->m_threadData)
            {
                XAbstractEventDispatcher_aboutToBlock_signal(self);
                XThreadData_waitForWake(self->m_d_ptr->m_threadData, timeoutMs);
                XAbstractEventDispatcher_awake_signal(self);
            }
        }
    }

    return size > 0;
}

static void VXAbstractEventDispatcher_registerSocketNotifier(XAbstractEventDispatcher* self, XSocketNotifier* notifier)
{
    if (!notifier || !self || !self->m_d_ptr) return;
    XFd fd = XSocketNotifier_socket(notifier);
    if (fd < 0) return;
    if (!self->m_d_ptr->m_notifiers)
    {
        self->m_d_ptr->m_notifiers = XHashMap_Create(XFd, XVector, Xuintptr_t_compare);
        XContainerSetDataDeinitMethod(self->m_d_ptr->m_notifiers, XClass_deinit_base);
    }
    /* 从 dispatcher 全局 HashMap 查找或创建 XVector */
    XVector* v = (XVector*)XHashMap_value_base(self->m_d_ptr->m_notifiers, &fd);
    if (!v)
    {
        v = XVector_Create(XSocketNotifier*);
        XContainerSetCompare(v, Xuintptr_t_compare);
        XMapBase_insert_valueMove_base(self->m_d_ptr->m_notifiers, &fd, v);
        XClassDelete(v);
        v = (XVector*)XHashMap_value_base(self->m_d_ptr->m_notifiers, &fd);
        if (!v)return;
    }
    if (XVector_indexOf(v, &notifier, 0) == -1)
    {
        XVector_append_1_base(v, &notifier);
    }
    /* notifier fd 注册进 ioRing 等待集（poll/io_uring 双模式在 Drive
     * 平台层）：数据就绪直接唤醒阻塞中的主循环，零轮询延迟。 */
    {
        XAbstractNetIoRing* ring = self->m_d_ptr->m_ioRing;
        if (ring)
            XAbstractNetIoRing_registerEvent_base(ring, fd);
    }
}

static void VXAbstractEventDispatcher_unregisterSocketNotifier(XAbstractEventDispatcher* self, XSocketNotifier* notifier)
{
    if (!notifier || !self || !self->m_d_ptr || !self->m_d_ptr->m_notifiers) return;
    XFd fd = XSocketNotifier_socket(notifier);
    if (fd < 0) return;

    XVector* v = (XVector*)XHashMap_value_base(self->m_d_ptr->m_notifiers, &fd);
    if (!v) return;

    int index = XVector_indexOf(v, &notifier, 0);
    if (index != -1)
    {
        XVector_remove_base(v, index, 1);
    }
    if (XVector_isEmpty_base(v))
    {
        XHashMap_remove_base(self->m_d_ptr->m_notifiers, &fd);
        //XClassDelete(v);
        /* fd 上已无任何 notifier：从 ioRing 等待集注销，停止唤醒。 */
        {
            XAbstractNetIoRing* ring = self->m_d_ptr->m_ioRing;
            if (ring)
                XAbstractNetIoRing_unregisterEvent_base(ring, fd);
        }
    }
}
static void TimerCallback(void* userData, XTimerData* timer)
{
    XObject* object = (XObject*)userData;
    if (!object)return;
    XEvent* timerEvent = XTimerEvent_create(XTimerData_timerId(timer));
    if (timerEvent)
    {
        timerEvent->m_posted = true;
        timerEvent->m_spontaneous = true;
        XCoreApplication_postEvent(object, timerEvent, XEVENT_PRIORITY_NORMAL);
    }
}
static void VXAbstractEventDispatcher_registerTimer(XAbstractEventDispatcher* dispatcher, XTimerId timerId, XDuration intervalNs, XTimerType timerType, XObject* object)
{
    if (!intervalNs || !object)return;
    XFileDescriptor* desc = XFd_get(timerId);
    if (!desc) return;

    XAbstractEventDispatcher_TimerInfo* timerInfo = (XAbstractEventDispatcher_TimerInfo*)XMalloc_Hybrid(sizeof(XAbstractEventDispatcher_TimerInfo));
    if (!timerInfo) {
        XFd_free(timerId);
        return;
    }
    XMemset(timerInfo, 0, sizeof(XAbstractEventDispatcher_TimerInfo));
    timerInfo->timerId = timerId;
    timerInfo->interval = intervalNs;
    timerInfo->timerType = timerType;
    //timerInfo->object = object;

    XTimerData data = { 0 };
    XTimerData_setAutoDelete(&data, true);
    XTimerData_setTimerId(&data, timerId);
    XTimerData_setTimerCallback(&data, TimerCallback);
    XTimerData_setUserData(&data, object);

    {
        XTimerType actualType;
        XHandle handle;
        if (XDeviceTimer_schedule(dispatcher, &data, intervalNs, timerType,
                &actualType, &handle))
        {
            timerInfo->timerType = actualType;
            timerInfo->m_handle = handle;
            desc->m_deviceCtx = timerInfo;
            XAbstractEventDispatcher_wakeUp_base(dispatcher);
            return;
        }
    }
    XFree_Hybrid(timerInfo);
    XFd_free(timerId);
}

static bool VXAbstractEventDispatcher_unregisterTimer(XAbstractEventDispatcher* dispatcher, XTimerId timerId)
{
    if (timerId == XTIMER_INVALID_ID) return false;
    XFileDescriptor* desc = XFd_get(timerId);
    if (!desc) return false;
    XAbstractEventDispatcher_TimerInfo* timerInfo = (XAbstractEventDispatcher_TimerInfo*)desc->m_deviceCtx;
    if (!timerInfo) {
        /* 迁移态（`XAbstractEventDispatcher_detachTimers` 已摘除、id 尚未被新线程
         * 重注册）：设备定时器已停，这里只需归还 id 槽位。非定时器类 XFd 不是
         * 本函数能处理的 ⇒ 返回 false 让调用方保留原状。 */
        if ((XFdType)desc->m_type == XFD_TYPE_TIMER) {
            XFd_free(timerId);
            return true;
        }
        return false;
    }

    bool is_ok = false;
    is_ok = XDeviceTimer_cancel(dispatcher, timerInfo->timerType, timerInfo->m_handle);
    /* 无论 removeTimer 是否成功，都释放 timerInfo 和 XFd，防止泄漏。
     * removeTimer 可能因 tick 已分离节点而返回 false，但定时器已停止。 */
    XFree_Hybrid(timerInfo);
    desc->m_deviceCtx = NULL;
    XFd_free(timerId);
    return is_ok;
}

static bool VXAbstractEventDispatcher_unregisterTimers(XAbstractEventDispatcher* dispatcher, XObject* object)
{
    if (!object) return false;
    XThread* objectThread = XObject_thread((XObject*)object);
    XThread* dispatcherThread = XObject_thread((XObject*)dispatcher);
    bool found = false;
    /* 遍历整个 XFd 表，查找属于指定 object 且同线程的定时器
     * [2026-11-23 C7] 句柄从 1 起（0=XTIMER_INVALID_ID），遍历 1..TABLE_SIZE。 */
    for (int i = 1; i <= XFD_TABLE_SIZE; i++)
    {
        XFileDescriptor* desc = XFd_get(i);
        if (!desc) continue;
        if ((XFdType)desc->m_type != XFD_TYPE_TIMER) continue;
        if (desc->object != object) continue;
        /* 检查所属线程 */
        if (objectThread && dispatcherThread && objectThread != dispatcherThread) continue;

        XAbstractEventDispatcher_TimerInfo* timerInfo = (XAbstractEventDispatcher_TimerInfo*)desc->m_deviceCtx;
        /* timerInfo 为空 = 「已摘除、待新线程重注册」的迁移态（见
         * XAbstractEventDispatcher_detachTimers）：定时器已停，但 id 仍被本对象
         * 占用 ⇒ 这里仍要归还槽位，否则对象析构后该 XFd 槽位永久泄漏。 */
        if (timerInfo)
        {
            XDeviceTimer_cancel(dispatcher, timerInfo->timerType, timerInfo->m_handle);
            XFree_Hybrid(timerInfo);
            desc->m_deviceCtx = NULL;
        }
        XFd_free(i);
        found = true;
    }
    return found;
}

/**
 * @brief 摘除对象定时器但保留 id（ThreadChange 迁移专用），见头文件契约。
 * @details 与 `VXAbstractEventDispatcher_unregisterTimers` 的唯一差别是**不调
 *          `XFd_free`**：取消底层设备定时器、释放 TimerInfo，槽位留在表里
 *          （`m_type` 仍是 `XFD_TYPE_TIMER`、`m_deviceCtx == NULL`、`object`
 *          不变），随后由新线程的 `registerTimer(同一个 id, …)` 重新布防。
 */
bool XAbstractEventDispatcher_detachTimers(XAbstractEventDispatcher* self, XObject* object)
{
    XThread* objectThread;
    XThread* dispatcherThread;
    bool found = false;
    if (!self || !object) return false;
    objectThread = XObject_thread((XObject*)object);
    dispatcherThread = XObject_thread((XObject*)self);
    for (int i = 1; i <= XFD_TABLE_SIZE; i++)
    {
        XFileDescriptor* desc = XFd_get(i);
        XAbstractEventDispatcher_TimerInfo* timerInfo;
        if (!desc) continue;
        if ((XFdType)desc->m_type != XFD_TYPE_TIMER) continue;
        if (desc->object != object) continue;
        if (objectThread && dispatcherThread && objectThread != dispatcherThread) continue;
        timerInfo = (XAbstractEventDispatcher_TimerInfo*)desc->m_deviceCtx;
        if (!timerInfo) continue;   /* 已被摘过：不重复计数 */
        XDeviceTimer_cancel(self, timerInfo->timerType, timerInfo->m_handle);
        XFree_Hybrid(timerInfo);
        /* 关键：保留 id（不 XFd_free），归属也随之保留 */
        desc->m_deviceCtx = NULL;
        found = true;
    }
    return found;
}

static XVector* VXAbstractEventDispatcher_timersForObject(const XAbstractEventDispatcher* dispatcher, const XObject* object)
{
    if (!object) return NULL;
    XThread* objectThread = XObject_thread((XObject*)object);
    XThread* dispatcherThread = XObject_thread((XObject*)dispatcher);

    XVector* result = XVector_Create(XAbstractEventDispatcher_TimerInfoV2);
    if (!result) return NULL;

    for (int i = 1; i <= XFD_TABLE_SIZE; i++)
    {
        XFileDescriptor* desc = XFd_get(i);
        if (!desc) continue;
        if ((XFdType)desc->m_type != XFD_TYPE_TIMER) continue;
        if (desc->object != object) continue;
        if (objectThread && dispatcherThread && objectThread != dispatcherThread) continue;

        XAbstractEventDispatcher_TimerInfo* timerInfo = (XAbstractEventDispatcher_TimerInfo*)desc->m_deviceCtx;
        if (!timerInfo) continue;

        XAbstractEventDispatcher_TimerInfoV2 info = {
            .interval = timerInfo->interval,
            .timerId = timerInfo->timerId,
            .timerType = timerInfo->timerType
        };
        XVector_push_back_1_base(result, &info);
    }
    return result;
}

static XDuration VXAbstractEventDispatcher_remainingTime(const XAbstractEventDispatcher* self, XTimerId timerId)
{
    (void)self; (void)timerId;
    return -1;
}

static void VXAbstractEventDispatcher_wakeUp(XAbstractEventDispatcher* self)
{
    if (!self || !self->m_d_ptr) return;
    if (XAbstractEventDispatcher_isMainThread(self))
    {
        /* 主线程：通过 IOCP 唤醒（主线程在 GetQueuedCompletionStatus 上阻塞）。
         * 无 ioRing 平台的等待由 notifier fd 注册进 ioRing 等待集解决
         * （XAbstractNetIoRing_registerEvent_base），不经信号量。 */
        if (self->m_d_ptr->m_ioRing)
            XAbstractNetIoRing_wakeUp_base(self->m_d_ptr->m_ioRing);
    }
    else
    {
        /* 工作线程：通过线程局部信号量唤醒（不触碰共享 IOCP） */
        if (self->m_d_ptr->m_threadData)
            XThreadData_signalWake(self->m_d_ptr->m_threadData);
    }
}

static void VXAbstractEventDispatcher_interrupt(XAbstractEventDispatcher* self)
{
    if (self && self->m_d_ptr)
    {
        XAtomic_store_bool(&self->m_d_ptr->m_interrupt, true, XAtomic_MemoryOrder_Release);
        XAbstractEventDispatcher_wakeUp_base(self);
    }
}

static void VXAbstractEventDispatcher_startingUp(XAbstractEventDispatcher* self)
{
    (void)self;
}

static void VXAbstractEventDispatcher_closingDown(XAbstractEventDispatcher* self)
{
    (void)self;
}
void VXAbstractEventDispatcher_deinit(XAbstractEventDispatcher* self)
{
    if (self->m_d_ptr) {
        XDeviceTimer_releaseDispatcher(self);
        XAbstractEventDispatcherPrivate_deinit(self->m_d_ptr);
        XFree_System(self->m_d_ptr);
        self->m_d_ptr = NULL;
    }
    XClass_Deinit_Parent(XObject, self);
}
void global_init()
{
    if (global_mutex)return;
    global_mutex = XMutex_create(XLock_Spin);
    XFd_init();
}

/* ================================================================
 * 工厂函数（平台无关）
 *
 * 创建 XAbstractEventDispatcher 实例 + 分配私有数据 + 创建平台 I/O 后端。
 * 原实现位于 XEventDispatcher_win32.c，现迁移至此处实现平台无关化。
 * ================================================================ */
XAbstractEventDispatcher* XEventDispatcher_create_ex(XMemoryType memory, XObject* parent)
{
    XAbstractEventDispatcher* self = (XAbstractEventDispatcher*)XMemory_malloc(sizeof(XAbstractEventDispatcher), memory);
    if (!self) return NULL;

    /* 初始化基类（设置 XAbstractEventDispatcher 虚函数表） */
    XAbstractEventDispatcher_init(self, parent);

    /* 分配私有数据 */
    XAbstractEventDispatcherPrivate* d = (XAbstractEventDispatcherPrivate*)XCalloc_System(1, sizeof(XAbstractEventDispatcherPrivate));
    if (!d)
    {
        /* 上面的 init 已执行：XObject_init 持有了线程数据引用、XObject_setParent
         * 已把 self 登记进父对象子列表。必须先经虚表反初始化解除这两处登记，
         * 再释放内存，否则线程数据引用泄漏、父对象子列表残留悬挂指针。 */
        XClassDeinit(self);
        XMemory_method(memory)->free(self);
        return NULL;
    }
    XAbstractEventDispatcherPrivate_init(d);
    self->m_d_ptr = d;

    /* 设置线程类型 */
    if (XThread_isMainThread())
        self->m_type = XDispatcherThreadType_Main;
    else
        self->m_type = XDispatcherThreadType_Worker;

    /* 建立反向引用：调度器 -> 所属线程的 XThreadData（工作线程信号量唤醒用） */
    d->m_threadData = XThreadData_current();

    /* 创建 I/O 事件环（平台钩子） */
#if XAbstractNetIoRing_ON
    if (!XAbstractNetIoRing_global())
    {
        d->m_ioRing = XAbstractNetIoRing_createPlatform();
        if (d->m_ioRing)
            XAbstractNetIoRing_setGlobal(d->m_ioRing);
    }
    else
    {
        /* 后续线程复用全局 ioRing 实例 */
        d->m_ioRing = XAbstractNetIoRing_global();
    }
#endif

    Set_Class_Memory(self, memory); Set_Class_IsHeap(self, true);
    return self;
}
// ===================================================================
// === 虚函数多态入口（_base 函数）====================================
// ===================================================================

bool XAbstractEventDispatcher_processEvents_base(XAbstractEventDispatcher* self, XEventLoopProcessEventsFlags flags)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    return XClassGetVirtualFunc(self, EXAbstractEventDispatcher_ProcessEvents, bool(*)(XAbstractEventDispatcher*, XEventLoopProcessEventsFlags))(self, flags);
}

void XAbstractEventDispatcher_registerSocketNotifier_base(XAbstractEventDispatcher* self, XSocketNotifier* notifier)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    XClassGetVirtualFunc(self, EXAbstractEventDispatcher_RegisterSocketNotifier, void(*)(XAbstractEventDispatcher*, XSocketNotifier*))(self, notifier);
}

void XAbstractEventDispatcher_unregisterSocketNotifier_base(XAbstractEventDispatcher* self, XSocketNotifier* notifier)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    XClassGetVirtualFunc(self, EXAbstractEventDispatcher_UnregisterSocketNotifier, void(*)(XAbstractEventDispatcher*, XSocketNotifier*))(self, notifier);
}

void XAbstractEventDispatcher_registerTimer_base(XAbstractEventDispatcher* self, XTimerId timerId, XDuration interval, XTimerType timerType, XObject* obj)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    XClassGetVirtualFunc(self, EXAbstractEventDispatcher_RegisterTimer, void(*)(XAbstractEventDispatcher*, XTimerId, XDuration, XTimerType, XObject*))(self, timerId, interval, timerType,obj);
}

bool XAbstractEventDispatcher_unregisterTimer_base(XAbstractEventDispatcher* self, XTimerId timerId)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    return XClassGetVirtualFunc(self, EXAbstractEventDispatcher_UnregisterTimer, bool(*)(XAbstractEventDispatcher*, XTimerId))(self, timerId);
}

/* 归属校验定时器注销：对标 QObject::killTimer 的 runningTimers 检查（见头注释）。 */
bool XAbstractEventDispatcher_unregisterTimerForObject(XAbstractEventDispatcher* self,
                                                       XTimerId timerId, XObject* object)
{
    if (!self || !object || timerId == XTIMER_INVALID_ID) return false;
    /* 先确认它是**定时器**（XFd_object 对任意存活条目都返回归属，不能只看归属）。 */
    if (XFd_type(timerId) != XFD_TYPE_TIMER) return false;
    if (XFd_object(timerId) != (void*)object) return false;
    /* 归属已确认：注销请求一律下发（含迁移态槽位回收），底层 cancel 的
     * 返回值不影响「这个 id 是不是本对象的」这一结论。 */
    (void)XAbstractEventDispatcher_unregisterTimer_base(self, timerId);
    return true;
}

bool XAbstractEventDispatcher_unregisterTimers_base(XAbstractEventDispatcher* self, XObject* object)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return false;
    return XClassGetVirtualFunc(self, EXAbstractEventDispatcher_UnregisterTimers, bool(*)(XAbstractEventDispatcher*, XObject*))(self, object);
}

XVector* XAbstractEventDispatcher_timersForObject_base(const XAbstractEventDispatcher* self, const XObject* object)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return NULL;
    return XClassGetVirtualFunc(self, EXAbstractEventDispatcher_TimersForObject, XVector * (*)(const XAbstractEventDispatcher*, const XObject*))(self, object);
}

XDuration XAbstractEventDispatcher_remainingTime_base(const XAbstractEventDispatcher* self, XTimerId timerId)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return -1;
    return XClassGetVirtualFunc(self, EXAbstractEventDispatcher_RemainingTime, XDuration(*)(const XAbstractEventDispatcher*, XTimerId))(self, timerId);
}

void XAbstractEventDispatcher_wakeUp_base(XAbstractEventDispatcher* self)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    XClassGetVirtualFunc(self, EXAbstractEventDispatcher_WakeUp, void(*)(XAbstractEventDispatcher*))(self);
}

void XAbstractEventDispatcher_interrupt_base(XAbstractEventDispatcher* self)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    XClassGetVirtualFunc(self, EXAbstractEventDispatcher_Interrupt, void(*)(XAbstractEventDispatcher*))(self);
}

void XAbstractEventDispatcher_startingUp_base(XAbstractEventDispatcher* self)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    XClassGetVirtualFunc(self, EXAbstractEventDispatcher_StartingUp, void(*)(XAbstractEventDispatcher*))(self);
}

void XAbstractEventDispatcher_closingDown_base(XAbstractEventDispatcher* self)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return;
    XClassGetVirtualFunc(self, EXAbstractEventDispatcher_ClosingDown, void(*)(XAbstractEventDispatcher*))(self);
}

void XAbstractEventDispatcher_installNativeEventFilter(XAbstractEventDispatcher* self, struct XAbstractNativeEventFilter* filter)
{
    (void)self; // 保留参数以匹配 Qt 签名
    if (ISNULL(filter, "filter is NULL")) return;
    if (XObject_thread(self))return;//子线程不需要原生事件过滤器
    //XMutex_lock(self->m_d_ptr->mutex);
    Global_Lock;
    // 首次使用时创建 vector
    if (!global_nativeFilters) {
        global_nativeFilters = XVector_Create(void*); // 宏展开为 sizeof(void*)
    }

    // 检查是否已存在（避免重复）
    for (size_t i = 0; i < XVector_size_base(global_nativeFilters); ++i) {
        XAbstractNativeEventFilter* existing = XVector_At_Base(global_nativeFilters, i, XAbstractNativeEventFilter*);
        if (existing == filter) {
            Global_UnLock; // 已存在：先解锁再返回，防止持全局自旋锁返回导致后续死锁
            return;
        }
    }

    // 头插：插入到索引 0（实现“后安装的先调用”）
    XVector_Insert(global_nativeFilters, 0, void*, filter);
    //XMutex_unlock(self->m_d_ptr->mutex);
    Global_UnLock;
}

void XAbstractEventDispatcher_removeNativeEventFilter(XAbstractEventDispatcher* self, struct XAbstractNativeEventFilter* filter)
{
    (void)self;
    if (ISNULL(filter, "filter is NULL") || !global_nativeFilters) return;
    if (XObject_thread(self))return;//子线程不需要原生事件过滤器
    //XMutex_lock(self->m_d_ptr->mutex);
    Global_Lock;
    // 查找并移除
    for (size_t i = 0; i < XVector_size_base(global_nativeFilters); ++i) {
        XAbstractNativeEventFilter* existing = XVector_At_Base(global_nativeFilters, i, XAbstractNativeEventFilter*);
        if (existing == filter) {
            XVector_removeAt_base(global_nativeFilters, i);
            break;
        }
    }
    //XMutex_unlock(self->m_d_ptr->mutex);
    Global_UnLock;
}

// ===================================================================
// === 非虚函数实现 ==================================================
// ===================================================================

bool XAbstractEventDispatcher_filterNativeEvent(XAbstractEventDispatcher* self, const XByteArray* eventType, void* message, int64_t* result)
{
    (void)self;
    if (ISNULL(eventType, "eventType is NULL") || !global_nativeFilters) {
        return false;
    }
    //XMutex_lock(self->m_d_ptr->mutex);
    Global_Lock;
   for (size_t i = 0; i < XVector_size_base(global_nativeFilters); ++i) {
        XAbstractNativeEventFilter* filter = *(XAbstractNativeEventFilter**)XVector_at_base(global_nativeFilters, i);
        if (filter && XAbstractNativeEventFilter_nativeEventFilter_base(filter, eventType, message, result)) {
            //XMutex_unlock(self->m_d_ptr->mutex);
            Global_UnLock;
            return true;
        }
    }
    //XMutex_unlock(self->m_d_ptr->mutex);
   Global_UnLock;
    return false;
}


XTimerId XAbstractEventDispatcher_registerTimer(
    XAbstractEventDispatcher* self,
    XDuration interval,
    XTimerType timerType,
    XObject* object)
{
    if (ISNULL(self, "") || !object || interval == 0)
        return XTIMER_INVALID_ID;
    XFd fd = XFd_alloc(XFD_TYPE_TIMER, NULL, object);
    if (fd < 0) return XTIMER_INVALID_ID;
    XAbstractEventDispatcher_registerTimer_base(self, (XTimerId)fd, interval, timerType, object);

    /* 虚函数在注册失败时会释放 fd。不要把一个未注册的 ID
     * 交给 XTimer，否则它会保持 running 并永久等待超时事件。 */
    XFileDescriptor* desc = XFd_get(fd);
    if (!desc || (XFdType)desc->m_type != XFD_TYPE_TIMER || !desc->m_deviceCtx)
    {
        if (desc && (XFdType)desc->m_type == XFD_TYPE_TIMER)
            XFd_free(fd);
        return XTIMER_INVALID_ID;
    }
    return (XTimerId)fd;
}

XAbstractEventDispatcher* XAbstractEventDispatcher_instance(XThread* thread)
{
#if XTHREAD_ON
    if(thread)
        return (XAbstractEventDispatcher*)XThread_dispatcher((XThread*)thread);
#endif
    return XCoreApplication_eventDispatcher();
}

// ===================================================================
// === 信号实现 ======================================================
// ===================================================================

void* XAbstractEventDispatcher_awake_signal(XAbstractEventDispatcher* self)
{
    if (self)
        XObject_emitSignal(self, XAbstractEventDispatcher_awake_signal, NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    return XAbstractEventDispatcher_awake_signal;
}

void* XAbstractEventDispatcher_aboutToBlock_signal(XAbstractEventDispatcher* self)
{
    if (self)
        XObject_emitSignal(self, XAbstractEventDispatcher_aboutToBlock_signal, NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    return XAbstractEventDispatcher_aboutToBlock_signal;
}

XDispatcherThreadType XAbstractEventDispatcher_threadType(XAbstractEventDispatcher* self)
{
    return self ? self->m_type: XDispatcherThreadType_Worker;
}

bool XAbstractEventDispatcher_isMainThread(XAbstractEventDispatcher* self)
{
    return self ? self->m_type == XDispatcherThreadType_Main : false;
}
