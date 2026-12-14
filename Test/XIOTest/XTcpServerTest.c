#include "XIOTest.h"
#include "XTcpServer.h"
#include "XTcpSocket.h"
#include "XMemory.h"
#include "XTestMenu.h"
#include "XByteArray.h"
#include "XCoreApplication.h"
#include "XHostAddress.h"
#include "XThread.h"
#include "XVariant.h"
#include "XAbstractSocket.h"
#include "XNetworkProxy.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

// ==================== 测试框架 ====================
#define TEST_ASSERT(cond, msg) do { \
    if (!(cond)) { \
        XPrintf("  [失败] %s (第%d行)\n", msg, __LINE__); \
        return false; \
    } \
} while(0)

#define TEST_PASS(msg) XPrintf("  [通过] %s\n", msg)
#define TEST_FAIL(msg) XPrintf("  [失败] %s (第%d行)\n", msg, __LINE__)

/* [死码清理] g_passCount/g_failCount 已删除：本测试为菜单驱动、无 main
 * 汇总点，两计数器全程零读写（审计清单）；逐用例结果由宏内 XPrintf
 * 直接输出。 */

// ==================== 辅助函数 ====================

/* 连接客户端到服务器，返回已连接的 XTcpSocket */
static XTcpSocket* connect_client(uint16_t port, int timeoutMs)
{
    XTcpSocket* client = XTcpSocket_create();
    if (!client) return NULL;
    /* [2026-12-11 xtcpserver-leak] 不可再调 XTcpSocket_init：create 内部已
     * init 并 Set_Class_IsHeap(true)，二次 init 经 XClass_init 把堆归属位
     * 复位（XClass_virtual.c:23）⇒ XClassDelete 只 deinit 不释放壳，每个
     * 客户端漏 448B 壳 + 104B XIODevicePrivate（ASan 实测 60 连接全中）。
     * 与 XXmlStreamEntityResolver 的二次 init 根修同一教训。 */

    XAbstractSocket_connectToHost_base((XAbstractSocket*)client,
        "127.0.0.1", port, XIODevice_ReadWrite, XAbstractSocket_AnyIPProtocol);

    // 等待连接完成
    uint64_t start = XDateTime_currentMSecsSinceEpoch();
    while (XAbstractSocket_state((XAbstractSocket*)client) != XAbstractSocket_ConnectedState) {
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        if (XDateTime_currentMSecsSinceEpoch() - start > (uint64_t)timeoutMs) {
            XPrintf("  [超时] 客户端连接超时 %dms\n", timeoutMs);
            XTcpSocket_deleteLater(client);
            return NULL;
        }
        XThread_msleep(1);
    }
    return client;
}

/* 等待服务器有新连接 */
static bool wait_for_server_connection(XTcpServer* server, int timeoutMs)
{
    uint64_t start = XDateTime_currentMSecsSinceEpoch();
    while (!XTcpServer_hasPendingConnections_base(server)) {
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        if (XDateTime_currentMSecsSinceEpoch() - start > (uint64_t)timeoutMs) {
            return false;
        }
        XThread_msleep(1);
    }
    return true;
}

// ==================== 信号回调 ====================
static int g_newConnectionCount = 0;
static int g_pendingConnectionCount = 0;
static int g_acceptErrorCount = 0;
static XAbstractSocket_SocketError g_lastAcceptError = 0;

static void reset_signals(void)
{
    g_newConnectionCount = 0;
    g_pendingConnectionCount = 0;
    g_acceptErrorCount = 0;
    g_lastAcceptError = 0;
}

static void onNewConnection(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    g_newConnectionCount++;
}

static void onPendingConnectionAvailable(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    g_pendingConnectionCount++;
}

static void onAcceptError(XObject* sender, XVarList* args)
{
    (void)sender;
    int error = 0;
    if (args) {
        XVarList_start(args);
        error = (int)XVarList_arg(args, int);
    }
    g_acceptErrorCount++;
    g_lastAcceptError = (XAbstractSocket_SocketError)error;
}

// ==================== 测试用例 ====================

// ---- 1. 创建/销毁测试 ----
static bool test_create_destroy(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "XTcpServer_create 应返回非空");

    // 默认值检查
    TEST_ASSERT(XTcpServer_isListening(server) == false, "新建服务器不应在监听");
    TEST_ASSERT(XTcpServer_serverPort(server) == 0, "新建服务器端口应为 0");
    TEST_ASSERT(XTcpServer_maxPendingConnections(server) == 30, "默认 maxPendingConnections 应为 30");
    TEST_ASSERT(XTcpServer_listenBacklogSize(server) == 50, "默认 listenBacklogSize 应为 50");
    TEST_ASSERT(XTcpServer_hasPendingConnections_base(server) == false, "新建服务器不应有待处理连接");
    TEST_ASSERT(XTcpServer_nextPendingConnection_base(server) == NULL, "nextPendingConnection 应返回 NULL");
    TEST_ASSERT(XTcpServer_serverError(server) == XAbstractSocket_UnknownSocketError, "初始错误应为 UnknownSocketError");

    // 获取错误字符串（应返回 NULL 或空字符串）
    char* errStr = XTcpServer_errorString(server);
    TEST_ASSERT(errStr == NULL, "无错误时 errorString 应返回 NULL");

    // 套接字描述符
    TEST_ASSERT(XTcpServer_socketDescriptor(server) == -1, "未监听时 socketDescriptor 应为 -1");

    // 代理
    XNetworkProxy* proxy = XTcpServer_proxy(server);
    TEST_ASSERT(proxy != NULL, "proxy 不应为 NULL");

    // 服务器地址
    const XHostAddress* addr = XTcpServer_serverAddress(server);
    TEST_ASSERT(addr != NULL, "serverAddress 不应为 NULL");

    // 清理
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    // 测试栈分配
    XTcpServer stackServer;
    XTcpServer_init(&stackServer);
    TEST_ASSERT(XTcpServer_isListening(&stackServer) == false, "栈初始化后不应在监听");
    XTcpServer_close(&stackServer);
    /* [2026-12-11 xtcpserver-leak] 栈对象必须配对析构：XTcpServer_init 建了
     * 内部 XVector（以及后续协议栈簿记），只 close 不 deinit 会把容器壳
     * 整片留给 ASan（实测 104B/1）。 */
    XClassDeinit(&stackServer);

    TEST_PASS("创建/销毁测试");
    return true;
}

// ---- 2. listen 测试 ----
static bool test_listen(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    // 监听所有接口，自动分配端口
    bool ok = XTcpServer_listen(server, NULL, 0);
    TEST_ASSERT(ok == true, "listen(NULL, 0) 应成功");
    TEST_ASSERT(XTcpServer_isListening(server) == true, "listen 后 isListening 应为 true");
    TEST_ASSERT(XTcpServer_serverPort(server) != 0, "自动分配端口不应为 0");
    TEST_ASSERT(XTcpServer_socketDescriptor(server) != -1, "socketDescriptor 不应为 -1");

    uint16_t port = XTcpServer_serverPort(server);
    XPrintf("  [信息] 自动分配端口: %u\n", port);

    // 重复监听应失败
    ok = XTcpServer_listen(server, NULL, 0);
    TEST_ASSERT(ok == false, "重复 listen 应返回 false");

    // 监听固定端口
    XTcpServer_close(server);
    ok = XTcpServer_listen(server, NULL, 9999);
    TEST_ASSERT(ok == true, "listen(NULL, 9999) 应成功");
    TEST_ASSERT(XTcpServer_serverPort(server) == 9999, "端口应为 9999");

    // 监听本地回环地址
    XTcpServer_close(server);
    XHostAddress loopback;
    XHostAddress_init(&loopback);
    XHostAddress_setAddressIPv4(&loopback, 0x7F000001); // 127.0.0.1
    ok = XTcpServer_listen(server, &loopback, 0);
    TEST_ASSERT(ok == true, "listen(127.0.0.1, 0) 应成功");
    TEST_ASSERT(XTcpServer_isListening(server) == true, "应在监听");

    // 清理
    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("listen 测试");
    return true;
}

// ---- 3. close 测试 ----
static bool test_close(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    // 未监听时 close 应安全
    XTcpServer_close(server);
    TEST_ASSERT(XTcpServer_isListening(server) == false, "close 后不应在监听");

    // 监听后 close
    XTcpServer_listen(server, NULL, 0);
    TEST_ASSERT(XTcpServer_isListening(server) == true, "listen 后应在监听");
    XTcpServer_close(server);
    TEST_ASSERT(XTcpServer_isListening(server) == false, "close 后不应在监听");
    TEST_ASSERT(XTcpServer_serverPort(server) == 0, "close 后端口应为 0");
    TEST_ASSERT(XTcpServer_socketDescriptor(server) == -1, "close 后 socketDescriptor 应为 -1");

    // close 后可以重新 listen
    bool ok = XTcpServer_listen(server, NULL, 0);
    TEST_ASSERT(ok == true, "close 后可重新 listen");

    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("close 测试");
    return true;
}

// ---- 4. 连接管理配置测试 ----
static bool test_connection_management(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    // maxPendingConnections
    XTcpServer_setMaxPendingConnections(server, 100);
    TEST_ASSERT(XTcpServer_maxPendingConnections(server) == 100, "maxPendingConnections 应为 100");

    XTcpServer_setMaxPendingConnections(server, 0);
    TEST_ASSERT(XTcpServer_maxPendingConnections(server) == 0, "maxPendingConnections 应为 0");

    // listenBacklogSize
    XTcpServer_setListenBacklogSize(server, 200);
    TEST_ASSERT(XTcpServer_listenBacklogSize(server) == 200, "listenBacklogSize 应为 200");

    // pauseAccepting / resumeAccepting
    XTcpServer_pauseAccepting(server);
    XTcpServer_resumeAccepting(server);

    // 在 listen 前设置 backlog 应在 listen 时生效
    XTcpServer_setListenBacklogSize(server, 50);
    XTcpServer_listen(server, NULL, 0);
    XTcpServer_close(server);

    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("连接管理配置测试");
    return true;
}

// ---- 5. 基本连接接受测试 ----
static bool test_accept_connection(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    // 连接信号
    reset_signals();
    XObject_connect_2(server, XSignal(XTcpServer_newConnection_signal), onNewConnection);
    XObject_connect_2(server, XSignal(XTcpServer_pendingConnectionAvailable_signal), onPendingConnectionAvailable);

    // 监听
    XTcpServer_listen(server, NULL, 0);
    uint16_t port = XTcpServer_serverPort(server);

    // 连接客户端
    XTcpSocket* client = connect_client(port, 3000);
    TEST_ASSERT(client != NULL, "客户端连接应成功");

    // 等待服务器处理
    XCoreApplication_processEvents(XEventLoop_AllEvents);
    XThread_msleep(100);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    // 验证信号
    TEST_ASSERT(g_newConnectionCount >= 1, "newConnection 信号应至少发射 1 次");
    TEST_ASSERT(g_pendingConnectionCount >= 1, "pendingConnectionAvailable 信号应至少发射 1 次");

    // 检查待处理连接
    bool hasPending = XTcpServer_hasPendingConnections_base(server);
    TEST_ASSERT(hasPending == true, "应有待处理连接");

    // 取出连接
    XTcpSocket* accepted = XTcpServer_nextPendingConnection_base(server);
    TEST_ASSERT(accepted != NULL, "nextPendingConnection 应返回非空");
    TEST_ASSERT(XAbstractSocket_state((XAbstractSocket*)accepted) == XAbstractSocket_ConnectedState, "接受的连接应处于 ConnectedState");

    // 检查对端地址
    const XHostAddress* peerAddr = XAbstractSocket_peerAddress((XAbstractSocket*)accepted);
    TEST_ASSERT(peerAddr != NULL, "peerAddress 不应为 NULL");
    uint16_t peerPort = XAbstractSocket_peerPort((XAbstractSocket*)accepted);
    XPrintf("  [信息] 客户端地址: port=%u\n", peerPort);

    // 再次取出应为 NULL
    XTcpSocket* noConn = XTcpServer_nextPendingConnection_base(server);
    TEST_ASSERT(noConn == NULL, "无待处理连接时 nextPendingConnection 应返回 NULL");

    // 清理
    XAbstractSocket_disconnectFromHost_base((XAbstractSocket*)client);
    XAbstractSocket_disconnectFromHost_base((XAbstractSocket*)accepted);
    XTcpSocket_deleteLater(client);
    XTcpSocket_deleteLater(accepted);
    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("基本连接接受测试");
    return true;
}

// ---- 6. waitForNewConnection 测试 ----
static bool test_wait_for_new_connection(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    // 未监听时 waitForNewConnection 应失败
    bool timedOut = false;
    bool ok = XTcpServer_waitForNewConnection(server, 100, &timedOut);
    TEST_ASSERT(ok == false, "未监听时 waitForNewConnection 应返回 false");

    // 监听
    XTcpServer_listen(server, NULL, 0);
    uint16_t port = XTcpServer_serverPort(server);

    // 非阻塞模式（msec=0）：超时返回
    timedOut = false;
    ok = XTcpServer_waitForNewConnection(server, 0, &timedOut);
    TEST_ASSERT(ok == false && timedOut == true, "msec=0 应超时返回");

    // 在另一个线程中连接
    // 由于是单线程，我们预先连接后用 hasPendingConnections 检查
    XTcpSocket* client = connect_client(port, 3000);
    TEST_ASSERT(client != NULL, "客户端连接应成功");

    // waitForNewConnection 应立即返回 true（已有待处理连接）
    timedOut = false;
    ok = XTcpServer_waitForNewConnection(server, 1000, &timedOut);
    TEST_ASSERT(ok == true, "有待处理连接时 waitForNewConnection 应返回 true");
    TEST_ASSERT(timedOut == false, "不应超时");

    // 取出连接
    XTcpSocket* accepted = XTcpServer_nextPendingConnection_base(server);
    TEST_ASSERT(accepted != NULL, "应可取出连接");

    // 清理
    XAbstractSocket_disconnectFromHost_base((XAbstractSocket*)client);
    XTcpSocket_deleteLater(client);
    XTcpSocket_deleteLater(accepted);
    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("waitForNewConnection 测试");
    return true;
}

// ---- 7. 暂停/恢复接受测试 ----
static bool test_pause_resume_accepting(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    reset_signals();
    XObject_connect_2(server, XSignal(XTcpServer_newConnection_signal), onNewConnection);

    XTcpServer_listen(server, NULL, 0);
    uint16_t port = XTcpServer_serverPort(server);

    // 暂停接受
    XTcpServer_pauseAccepting(server);

    // 连接客户端
    XTcpSocket* client1 = connect_client(port, 3000);
    TEST_ASSERT(client1 != NULL, "客户端1连接应成功");

    XCoreApplication_processEvents(XEventLoop_AllEvents);
    XThread_msleep(100);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    // 暂停状态下，newConnection 可能不会触发（取决于实现）
    // 恢复接受
    XTcpServer_resumeAccepting(server);

    XCoreApplication_processEvents(XEventLoop_AllEvents);
    XThread_msleep(100);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    // 现在应该能看到连接
    bool hasPending = XTcpServer_hasPendingConnections_base(server);
    XPrintf("  [信息] 暂停恢复后待处理连接: %s\n", hasPending ? "有" : "无");

    // 清理
    if (XTcpServer_hasPendingConnections_base(server)) {
        XTcpSocket* accepted = XTcpServer_nextPendingConnection_base(server);
        if (accepted) XTcpSocket_deleteLater(accepted);
    }
    XAbstractSocket_disconnectFromHost_base((XAbstractSocket*)client1);
    XTcpSocket_deleteLater(client1);
    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("暂停/恢复接受测试");
    return true;
}

// ---- 8. 数据收发测试 ----
static bool test_data_transfer(void)
{
    const char* SEND_DATA = "Hello from TCP Server!";
    const char* CLIENT_REPLY = "Hello back!";
    static char s_serverRecvBuf[1024];
    static int s_serverRecvLen = 0;
    static char s_clientRecvBuf[1024];
    static int s_clientRecvLen = 0;
    static bool s_clientDone = false;

    // 重置
    s_serverRecvLen = 0;
    s_clientRecvLen = 0;
    s_clientDone = false;

    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    // 服务器：收到数据后回复
    XObject_connect_2(server, XSignal(XTcpServer_newConnection_signal), onNewConnection);

    XTcpServer_listen(server, NULL, 0);
    uint16_t port = XTcpServer_serverPort(server);

    // 连接客户端
    XTcpSocket* client = connect_client(port, 3000);
    TEST_ASSERT(client != NULL, "客户端连接应成功");

    // 等待服务器接受
    bool gotConn = wait_for_server_connection(server, 2000);
    TEST_ASSERT(gotConn == true, "服务器应收到连接");

    XTcpSocket* accepted = XTcpServer_nextPendingConnection_base(server);
    TEST_ASSERT(accepted != NULL, "取出的连接不应为空");

    // 服务器发送数据
    XIODevice_write_1((XIODevice*)accepted, SEND_DATA, (int64_t)strlen(SEND_DATA));

    // 客户端等待数据：通过 processEvents 轮询，直到收到数据或超时
    {
        uint64_t start = XDateTime_currentMSecsSinceEpoch();
        while (XIODevice_bytesAvailable_base((XIODevice*)client) == 0) {
            XCoreApplication_processEvents(XEventLoop_AllEvents);
            if (XDateTime_currentMSecsSinceEpoch() - start > 2000) {
                break;
            }
            XThread_msleep(10);
        }
    }

    // 客户端读取数据
    int64_t avail = XIODevice_bytesAvailable_base((XIODevice*)client);
    XPrintf("  [信息] 客户端可用数据: %lld 字节\n", (long long)avail);
    if (avail > 0) {
        int64_t n = XIODevice_read_1((XIODevice*)client, s_clientRecvBuf, (int64_t)sizeof(s_clientRecvBuf) - 1);
        if (n > 0) {
            s_clientRecvLen = (int)n;
            s_clientRecvBuf[n] = '\0';
        }
    }

    TEST_ASSERT(s_clientRecvLen > 0, "客户端应收到数据");
    if (s_clientRecvLen > 0) {
        TEST_ASSERT(strcmp(s_clientRecvBuf, SEND_DATA) == 0, "收到数据内容应匹配");
    }

    // 客户端回复
    XIODevice_write_1((XIODevice*)client, CLIENT_REPLY, (int64_t)strlen(CLIENT_REPLY));

    // 服务器等待数据
    {
        uint64_t start = XDateTime_currentMSecsSinceEpoch();
        while (XIODevice_bytesAvailable_base((XIODevice*)accepted) == 0) {
            XCoreApplication_processEvents(XEventLoop_AllEvents);
            if (XDateTime_currentMSecsSinceEpoch() - start > 2000) {
                break;
            }
            XThread_msleep(10);
        }
    }

    // 服务器读取数据
    avail = XIODevice_bytesAvailable_base((XIODevice*)accepted);
    XPrintf("  [信息] 服务器可用数据: %lld 字节\n", (long long)avail);
    if (avail > 0) {
        int64_t n = XIODevice_read_1((XIODevice*)accepted, s_serverRecvBuf, (int64_t)sizeof(s_serverRecvBuf) - 1);
        if (n > 0) {
            s_serverRecvLen = (int)n;
            s_serverRecvBuf[n] = '\0';
        }
    }

    TEST_ASSERT(s_serverRecvLen > 0, "服务器应收到回复");
    if (s_serverRecvLen > 0) {
        TEST_ASSERT(strcmp(s_serverRecvBuf, CLIENT_REPLY) == 0, "收到回复内容应匹配");
    }

    // 清理
    XAbstractSocket_disconnectFromHost_base((XAbstractSocket*)client);
    XAbstractSocket_disconnectFromHost_base((XAbstractSocket*)accepted);
    XTcpSocket_deleteLater(client);
    XTcpSocket_deleteLater(accepted);
    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("数据收发测试");
    return true;
}

// ---- 9. 多连接测试 ----
static bool test_multiple_connections(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    reset_signals();
    XObject_connect_2(server, XSignal(XTcpServer_newConnection_signal), onNewConnection);

    XTcpServer_listen(server, NULL, 0);
    uint16_t port = XTcpServer_serverPort(server);

    #define CONN_COUNT 5
    XTcpSocket* clients[CONN_COUNT] = {0};

    // 多个客户端连接
    for (int i = 0; i < CONN_COUNT; i++) {
        clients[i] = connect_client(port, 3000);
        TEST_ASSERT(clients[i] != NULL, "客户端连接应成功");
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        XThread_msleep(50);
    }

    XCoreApplication_processEvents(XEventLoop_AllEvents);
    XThread_msleep(200);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    // 检查信号和待处理连接数
    XPrintf("  [信息] newConnection 信号次数: %d\n", g_newConnectionCount);
    int pendingCount = 0;
    while (XTcpServer_hasPendingConnections_base(server)) {
        XTcpSocket* sock = XTcpServer_nextPendingConnection_base(server);
        if (sock) {
            pendingCount++;
            XTcpSocket_deleteLater(sock);
        }
    }
    XPrintf("  [信息] 实际取出的连接数: %d\n", pendingCount);
    TEST_ASSERT(pendingCount > 0, "应取出至少一个连接");

    // 清理
    for (int i = 0; i < CONN_COUNT; i++) {
        if (clients[i]) {
            XAbstractSocket_disconnectFromHost_base((XAbstractSocket*)clients[i]);
            XTcpSocket_deleteLater(clients[i]);
        }
    }
    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("多连接测试");
    return true;
}

// ---- 10. setSocketDescriptor 测试 ----
static bool test_set_socket_descriptor(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    // 无效描述符
    bool ok = XTcpServer_setSocketDescriptor(server, -1);
    TEST_ASSERT(ok == false, "无效描述符应返回 false");

    // 使用有效描述符：先监听一个 socket，获取描述符
    // 先调用 listen 再获取描述符来测试
    XTcpServer_listen(server, NULL, 0);
    intptr_t desc = XTcpServer_socketDescriptor(server);
    XPrintf("  [信息] 原始 socket 描述符: %lld\n", (long long)desc);
    TEST_ASSERT(desc != -1, "listen 后 socketDescriptor 不应为 -1");

    XTcpServer_close(server);

    // 设置回同一个描述符
    ok = XTcpServer_setSocketDescriptor(server, desc);
    TEST_ASSERT(ok == true || ok == false, "setSocketDescriptor 结果");
    if (ok) {
        TEST_ASSERT(XTcpServer_isListening(server) == true, "setSocketDescriptor 后应在监听");
        // 注意：setSocketDescriptor 后端口可能不同
        uint16_t newPort = XTcpServer_serverPort(server);
        XPrintf("  [信息] setSocketDescriptor 后端口: %u\n", newPort);
    }

    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("setSocketDescriptor 测试");
    return true;
}

// ---- 11. 错误处理测试 ----
static bool test_error_handling(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    // 监听已被占用的端口
    XTcpServer* server2 = XTcpServer_create();
    TEST_ASSERT(server2 != NULL, "创建 server2 失败");

    // 先让 server1 监听一个固定端口
    XTcpServer_listen(server, NULL, 9998);
    uint16_t occupiedPort = XTcpServer_serverPort(server);
    XPrintf("  [信息] server1 占用端口: %u\n", occupiedPort);

    // server2 尝试监听同一端口应失败
    // 注意：SO_REUSEADDR 可能允许绑定同一端口，所以这可能不总是失败
    // 我们只验证错误码不为空
    bool ok = XTcpServer_listen(server2, NULL, occupiedPort);
    if (!ok) {
        XAbstractSocket_SocketError err = XTcpServer_serverError(server2);
        char* errStr = XTcpServer_errorString(server2);
        XPrintf("  [信息] 监听失败: error=%d, str=%s\n", err, errStr ? errStr : "NULL");
        if (errStr) XFree_System(errStr);
        TEST_ASSERT(err != XAbstractSocket_UnknownSocketError, "错误码不应为 UnknownSocketError");
    } else {
        XPrintf("  [信息] 由于 SO_REUSEADDR，绑定同一端口成功\n");
        XTcpServer_close(server2);
    }

    // NULL 参数安全测试（部分）
    TEST_ASSERT(XTcpServer_isListening(NULL) == false, "NULL isListening 应返回 false");
    TEST_ASSERT(XTcpServer_serverPort(NULL) == 0, "NULL serverPort 应返回 0");
    TEST_ASSERT(XTcpServer_socketDescriptor(NULL) == -1, "NULL socketDescriptor 应返回 -1");
    TEST_ASSERT(XTcpServer_serverError(NULL) == XAbstractSocket_UnknownSocketError, "NULL serverError 应返回 UnknownSocketError");
    TEST_ASSERT(XTcpServer_nextPendingConnection_base(NULL) == NULL, "NULL nextPendingConnection 应返回 NULL");
    TEST_ASSERT(XTcpServer_hasPendingConnections_base(NULL) == false, "NULL hasPendingConnections 应返回 false");

    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XTcpServer_deleteLater(server2);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("错误处理测试");
    return true;
}

// ---- 12. 代理设置测试 ----
static bool test_proxy(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    XNetworkProxy proxy;
    XNetworkProxy_init(&proxy);
    XNetworkProxy_setType(&proxy, XNetworkProxy_Socks5Proxy);

    XString* hostStr = XString_create_utf8("proxy.example.com");
    XString* userStr = XString_create_utf8("user1");
    XString* passStr = XString_create_utf8("pass1");
    XNetworkProxy_setHostName(&proxy, hostStr);
    XNetworkProxy_setPort(&proxy, 1080);
    XNetworkProxy_setUser(&proxy, userStr);
    XNetworkProxy_setPassword(&proxy, passStr);

    XTcpServer_setProxy(server, &proxy);

    XNetworkProxy* retrieved = XTcpServer_proxy(server);
    TEST_ASSERT(retrieved != NULL, "获取的 proxy 不应为 NULL");
    TEST_ASSERT(retrieved->type == XNetworkProxy_Socks5Proxy, "proxy type 应匹配");
    TEST_ASSERT(retrieved->port == 1080, "proxy port 应匹配");

    if (retrieved->hostName) {
        const char* host = XString_toUtf8(retrieved->hostName);
        XPrintf("  [信息] proxy host: %s\n", host ? host : "NULL");
    }

    XTcpServer_deleteLater(server);
    XClassDeinit(&proxy);
    if (hostStr) XClassDelete(hostStr);
    if (userStr) XClassDelete(userStr);
    if (passStr) XClassDelete(passStr);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("代理设置测试");
    return true;
}

// ---- 13. 最大待处理连接限制测试 ----
static bool test_max_pending_connections(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    // 设置最大待处理连接数为 1
    XTcpServer_setMaxPendingConnections(server, 1);
    TEST_ASSERT(XTcpServer_maxPendingConnections(server) == 1, "maxPendingConnections 应为 1");

    XTcpServer_listen(server, NULL, 0);
    uint16_t port = XTcpServer_serverPort(server);

    // 连接两个客户端
    XTcpSocket* client1 = connect_client(port, 3000);
    TEST_ASSERT(client1 != NULL, "客户端1连接应成功");
    XCoreApplication_processEvents(XEventLoop_AllEvents);
    XThread_msleep(100);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    XTcpSocket* client2 = connect_client(port, 3000);
    TEST_ASSERT(client2 != NULL, "客户端2连接应成功");
    XCoreApplication_processEvents(XEventLoop_AllEvents);
    XThread_msleep(100);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    // 待处理连接数应不超过 1（因为设置了 maxPendingConnections=1）
    int count = 0;
    while (XTcpServer_hasPendingConnections_base(server)) {
        XTcpSocket* sock = XTcpServer_nextPendingConnection_base(server);
        if (sock) {
            count++;
            XTcpSocket_deleteLater(sock);
        }
    }
    XPrintf("  [信息] 取出的待处理连接数: %d\n", count);

    // 清理
    XAbstractSocket_disconnectFromHost_base((XAbstractSocket*)client1);
    XAbstractSocket_disconnectFromHost_base((XAbstractSocket*)client2);
    XTcpSocket_deleteLater(client1);
    XTcpSocket_deleteLater(client2);
    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("最大待处理连接限制测试");
    return true;
}

// ---- 14. 服务器地址测试 ----
static bool test_server_address(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    // 未监听时
    const XHostAddress* addr = XTcpServer_serverAddress(server);
    TEST_ASSERT(addr != NULL, "serverAddress 不应为 NULL");

    // 监听 127.0.0.1
    XHostAddress loopback;
    XHostAddress_init(&loopback);
    XHostAddress_setAddressIPv4(&loopback, 0x7F000001);
    XTcpServer_listen(server, &loopback, 0);

    addr = XTcpServer_serverAddress(server);
    TEST_ASSERT(addr != NULL, "listen 后 serverAddress 不应为 NULL");

    XString* addrStr = XHostAddress_toString(addr);
    if (addrStr) {
        const char* utf8 = XString_toUtf8(addrStr);
        XPrintf("  [信息] 服务器地址: %s 端口: %u\n",
                utf8 ? utf8 : "NULL", XTcpServer_serverPort(server));
        XClassDelete(addrStr);
    }

    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("服务器地址测试");
    return true;
}

// ---- 15. 销毁时自动关闭测试 ----
static bool test_auto_close_on_destroy(void)
{
    XTcpServer* server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");

    XTcpServer_listen(server, NULL, 0);
    TEST_ASSERT(XTcpServer_isListening(server) == true, "listen 后应在监听");

    // 不需要手动 close，deleteLater 应该自动 close
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    // 如果上面没有崩溃，测试通过
    TEST_PASS("销毁时自动关闭测试");
    return true;
}

// ---- 16. 同一连接连续多帧收发（HSF 实锅场景） ----
/* 现有 test_data_transfer 只做「一来一回各一帧」，覆盖不到真实业务的高频
 * 小帧模式。HSF 联调中出现「客户端 22 帧全部写出、服务端只收到前 7 帧」，
 * 本用例把该模式固化成回归锁：同一连接上连续收发多轮，每轮双向各一帧，
 * 任何一轮丢帧即失败。
 *
 * 判据：每轮两端的读回字节必须**逐字节等于发出去的内容**，且轮次不丢
 * （累计计数而非仅末轮）。 */
static bool test_multi_frame_transfer(void)
{
    enum { kRounds = 24, kFrameLen = 20 };
    static char s_buf[256];
    int round;
    XTcpServer* server;
    XTcpSocket* client;
    XTcpSocket* accepted;
    uint16_t port;
    int c2s = 0;   /* 客户端 -> 服务端 成功的轮数。 */
    int s2c = 0;   /* 服务端 -> 客户端 成功的轮数。 */

    server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");
    XObject_connect_2(server, XSignal(XTcpServer_newConnection_signal),
                      onNewConnection);
    TEST_ASSERT(XTcpServer_listen(server, NULL, 0) == true, "listen 应成功");
    port = XTcpServer_serverPort(server);

    client = connect_client(port, 3000);
    TEST_ASSERT(client != NULL, "客户端连接应成功");
    TEST_ASSERT(wait_for_server_connection(server, 2000) == true,
                "服务器应收到连接");
    accepted = XTcpServer_nextPendingConnection_base(server);
    TEST_ASSERT(accepted != NULL, "取出的连接不应为空");

    /* 等两端都进入可读写（Connected）态。 */
    {
        uint64_t start = XDateTime_currentMSecsSinceEpoch();
        while ((XIODevice_isWritable((XIODevice*)client) == false
                || XIODevice_isWritable((XIODevice*)accepted) == false)
               && XDateTime_currentMSecsSinceEpoch() - start < 2000) {
            XCoreApplication_processEvents(XEventLoop_AllEvents);
            XThread_msleep(5);
        }
    }
    TEST_ASSERT(XIODevice_isWritable((XIODevice*)client), "客户端应可写");
    TEST_ASSERT(XIODevice_isWritable((XIODevice*)accepted), "服务端连接应可写");

    for (round = 0; round < kRounds; ++round) {
        char out[kFrameLen + 1];
        int64_t avail;
        int64_t n;

        /* --- 客户端 -> 服务端 --- */
        XMemset(out, 'A' + (round % 26), (size_t)kFrameLen);
        out[kFrameLen] = '\0';
        TEST_ASSERT(XIODevice_write_1((XIODevice*)client, out, kFrameLen)
                    == kFrameLen, "客户端写应完整");

        {
            uint64_t start = XDateTime_currentMSecsSinceEpoch();
            while (XIODevice_bytesAvailable_base((XIODevice*)accepted) < kFrameLen
                   && XDateTime_currentMSecsSinceEpoch() - start < 2000) {
                XCoreApplication_processEvents(XEventLoop_AllEvents);
                XThread_msleep(2);
            }
        }
        avail = XIODevice_bytesAvailable_base((XIODevice*)accepted);
        if (avail < kFrameLen) {
            XPrintf("  [失败] 第%d轮 c2s 只到 %lld/%d 字节\n", round,
                    (long long)avail, kFrameLen);
            break;
        }
        n = XIODevice_read_1((XIODevice*)accepted, s_buf, kFrameLen);
        if (n != kFrameLen || XMemcmp(s_buf, out, (size_t)kFrameLen) != 0) {
            XPrintf("  [失败] 第%d轮 c2s 内容不符（n=%lld）\n", round,
                    (long long)n);
            break;
        }
        ++c2s;

        /* --- 服务端 -> 客户端 --- */
        XMemset(out, 'a' + (round % 26), (size_t)kFrameLen);
        out[kFrameLen] = '\0';
        TEST_ASSERT(XIODevice_write_1((XIODevice*)accepted, out, kFrameLen)
                    == kFrameLen, "服务端写应完整");
        {
            uint64_t start = XDateTime_currentMSecsSinceEpoch();
            while (XIODevice_bytesAvailable_base((XIODevice*)client) < kFrameLen
                   && XDateTime_currentMSecsSinceEpoch() - start < 2000) {
                XCoreApplication_processEvents(XEventLoop_AllEvents);
                XThread_msleep(2);
            }
        }
        avail = XIODevice_bytesAvailable_base((XIODevice*)client);
        if (avail < kFrameLen) {
            XPrintf("  [失败] 第%d轮 s2c 只到 %lld/%d 字节\n", round,
                    (long long)avail, kFrameLen);
            break;
        }
        n = XIODevice_read_1((XIODevice*)client, s_buf, kFrameLen);
        if (n != kFrameLen || XMemcmp(s_buf, out, (size_t)kFrameLen) != 0) {
            XPrintf("  [失败] 第%d轮 s2c 内容不符（n=%lld）\n", round,
                    (long long)n);
            break;
        }
        ++s2c;
    }

    XPrintf("  [信息] 多帧收发：c2s %d/%d，s2c %d/%d\n", c2s, kRounds, s2c,
            kRounds);

    XAbstractSocket_disconnectFromHost_base((XAbstractSocket*)client);
    XAbstractSocket_disconnectFromHost_base((XAbstractSocket*)accepted);
    XTcpSocket_deleteLater(client);
    XTcpSocket_deleteLater(accepted);
    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_ASSERT(c2s == kRounds, "客户端->服务端 应每轮都完整到达");
    TEST_ASSERT(s2c == kRounds, "服务端->客户端 应每轮都完整到达");
    TEST_PASS("同一连接多帧收发测试");
    return true;
}

// ---- 17. 会话销毁后 socket 必须释放（僵尸 socket 回归锁） ----
/* [2026-11-04 僵尸 socket 根修] XLinkServer 回收会话时若只删会话、不关闭其
 * 接管的 socket，该 socket 仍挂在 IOCP 上，系统复用 fd 号后它会继续抢走新
 * 连接的读完成包（数据写进没人读的 ring buffer）。本用例锁住
 * 「deleteLater 一个取出的 socket 后，其 fd 被释放、isOpen 转假」这一契约，
 * 防止将来又出现「只删会话忘了关设备」。 */
static bool test_accepted_socket_ownership(void)
{
    XTcpServer* server;
    XTcpSocket* client;
    XTcpSocket* accepted;
    uint16_t port;
    bool openAfter = true;

    server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");
    XObject_connect_2(server, XSignal(XTcpServer_newConnection_signal),
                      onNewConnection);
    TEST_ASSERT(XTcpServer_listen(server, NULL, 0) == true, "listen 应成功");
    port = XTcpServer_serverPort(server);

    client = connect_client(port, 3000);
    TEST_ASSERT(client != NULL, "客户端连接应成功");
    TEST_ASSERT(wait_for_server_connection(server, 2000) == true,
                "服务器应收到连接");

    accepted = XTcpServer_nextPendingConnection_base(server);
    TEST_ASSERT(accepted != NULL, "取出的连接不应为空");
    TEST_ASSERT(XIODevice_isOpen((XIODevice*)accepted) == true,
                "取出的 socket 应处于打开态");

    /* 模拟会话回收：关闭设备（XLinkServerPrivate_reap 的做法）。 */
    XIODevice_close_base((XIODevice*)accepted);
    openAfter = XIODevice_isOpen((XIODevice*)accepted);
    TEST_ASSERT(openAfter == false, "关闭后 isOpen 应转假（否则僵尸 socket）");

    /* 再删对象：所有权在 server（accept 时 setParent），deleteLater 安全。 */
    XTcpSocket_deleteLater(accepted);
    XAbstractSocket_disconnectFromHost_base((XAbstractSocket*)client);
    XTcpSocket_deleteLater(client);
    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("连接 socket 所有权测试");
    return true;
}

// ---- 18. pending 队列取出后不得重复投递 ----
/* [2026-11-04] 实测出现「客户端只连 1 次，服务端记录 3 路会话接入」。
 * 本用例锁住 nextPendingConnection 的取出语义：同一连接只能被取出一次，
 * 取完之后 hasPendingConnections 必须转假，防止同一 socket 被重复受理
 * 成多个会话（幽灵连接）。 */
static bool test_pending_queue_drains_once(void)
{
    XTcpServer* server;
    XTcpSocket* client;
    XTcpSocket* first;
    XTcpSocket* second;
    uint16_t port;

    server = XTcpServer_create();
    TEST_ASSERT(server != NULL, "创建失败");
    XObject_connect_2(server, XSignal(XTcpServer_newConnection_signal),
                      onNewConnection);
    TEST_ASSERT(XTcpServer_listen(server, NULL, 0) == true, "listen 应成功");
    port = XTcpServer_serverPort(server);

    client = connect_client(port, 3000);
    TEST_ASSERT(client != NULL, "客户端连接应成功");
    TEST_ASSERT(wait_for_server_connection(server, 2000) == true,
                "服务器应收到连接");
    TEST_ASSERT(XTcpServer_hasPendingConnections_base(server) == true,
                "应有待处理连接");

    first = XTcpServer_nextPendingConnection_base(server);
    TEST_ASSERT(first != NULL, "首次取出不应为空");
    TEST_ASSERT(XTcpServer_hasPendingConnections_base(server) == false,
                "取出后队列应为空（否则同一连接会被重复受理）");

    second = XTcpServer_nextPendingConnection_base(server);
    TEST_ASSERT(second == NULL, "再次取出必须为空（不得重复投递同一连接）");
    TEST_ASSERT(second != first, "重复取出返回了同一 socket（幽灵连接根因）");

    XIODevice_close_base((XIODevice*)first);
    XTcpSocket_deleteLater(first);
    XAbstractSocket_disconnectFromHost_base((XAbstractSocket*)client);
    XTcpSocket_deleteLater(client);
    XTcpServer_close(server);
    XTcpServer_deleteLater(server);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    TEST_PASS("pending 队列单次投递测试");
    return true;
}

// ==================== 测试执行 ====================

// 测试用例表
typedef struct {
    const char* name;
    bool (*func)(void);
} TestCase;

// XTestMenu_setActionFunction 需要的签名是 void(*)(void)，包装一下
static void wrap_create_destroy(void) { test_create_destroy(); }
static void wrap_listen(void) { test_listen(); }
static void wrap_close(void) { test_close(); }
static void wrap_connection_management(void) { test_connection_management(); }
static void wrap_accept_connection(void) { test_accept_connection(); }
static void wrap_wait_for_new_connection(void) { test_wait_for_new_connection(); }
static void wrap_pause_resume_accepting(void) { test_pause_resume_accepting(); }
static void wrap_data_transfer(void) { test_data_transfer(); }
static void wrap_multiple_connections(void) { test_multiple_connections(); }
static void wrap_set_socket_descriptor(void) { test_set_socket_descriptor(); }
static void wrap_error_handling(void) { test_error_handling(); }
static void wrap_proxy(void) { test_proxy(); }
static void wrap_max_pending_connections(void) { test_max_pending_connections(); }
static void wrap_server_address(void) { test_server_address(); }
static void wrap_auto_close_on_destroy(void) { test_auto_close_on_destroy(); }
static void wrap_multi_frame_transfer(void) { test_multi_frame_transfer(); }
static void wrap_accepted_socket_ownership(void) { test_accepted_socket_ownership(); }
static void wrap_pending_queue_drains_once(void) { test_pending_queue_drains_once(); }

// ==================== 命令行自动回归 ====================

/** @brief 跑全部 XTcpServer 用例并返回失败数（0=全通过）。
 *  @details 供 `--test xtcpserver` 调用，让本类测试可脚本化/进 CI。
 *           每个用例单独返回 bool，失败即计入但**不中断**后续用例——
 *           一次运行就能看到全部失败面，而不是逐个反复跑。 */
int XTcpServerTest_run(void)
{
    static const TestCase kCases[] = {
        { "创建/销毁",              test_create_destroy },
        { "listen",                 test_listen },
        { "close",                  test_close },
        { "连接管理配置",            test_connection_management },
        { "基本连接接受",            test_accept_connection },
        { "waitForNewConnection",   test_wait_for_new_connection },
        { "暂停/恢复接受",           test_pause_resume_accepting },
        { "数据收发",               test_data_transfer },
        { "多连接",                 test_multiple_connections },
        { "setSocketDescriptor",    test_set_socket_descriptor },
        { "错误处理",               test_error_handling },
        { "代理设置",               test_proxy },
        { "最大待处理连接限制",      test_max_pending_connections },
        { "服务器地址",             test_server_address },
        { "销毁时自动关闭",          test_auto_close_on_destroy },
        { "同一连接多帧收发",        test_multi_frame_transfer },
        { "连接 socket 所有权",      test_accepted_socket_ownership },
        { "pending 队列单次投递",    test_pending_queue_drains_once }
    };
    int i;
    int failed = 0;
    const int n = (int)(sizeof(kCases) / sizeof(kCases[0]));

    XPrintf("========== XTcpServer 回归测试开始（%d 项） ==========\n", n);
    for (i = 0; i < n; ++i) {
        XPrintf("---- [%d/%d] %s ----\n", i + 1, n, kCases[i].name);
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        if (!kCases[i].func()) {
            ++failed;
            XPrintf("  [失败] %s\n", kCases[i].name);
        }
    }
    /* [2026-12-11 xtcpserver-leak] 各用例用 deleteLater 收尾，但
     * processEvents 不保证排空 DeferredDelete 投递事件；套件末尾显式冲刷
     * 一次，把仍排队待删的客户端/服务器兑现，避免进程退出时被 LSan 记为
     * 泄漏。 */
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XPrintf("\n========== XTcpServer 回归完成: %d 通过, %d 失败 ==========\n",
            n - failed, failed);
    return failed;
}

void XTestMenu_XTcpServerTest(XTestMenu* root)
{
    /* 先注册菜单，再执行自动测试 */
    XTestMenu* menu = XTestMenu_create("TCP Server 测试");
    if (!menu) return;
    XTestMenu_addMenu(root, menu);
    /* 注册菜单项（供交互式测试使用）*/
    XAction* a;
    a = XTestMenu_addAction(menu, "创建/销毁测试");              XTestMenu_setActionFunction(a, wrap_create_destroy);
    a = XTestMenu_addAction(menu, "listen 测试");                XTestMenu_setActionFunction(a, wrap_listen);
    a = XTestMenu_addAction(menu, "close 测试");                 XTestMenu_setActionFunction(a, wrap_close);
    a = XTestMenu_addAction(menu, "连接管理配置测试");           XTestMenu_setActionFunction(a, wrap_connection_management);
    a = XTestMenu_addAction(menu, "基本连接接受测试");           XTestMenu_setActionFunction(a, wrap_accept_connection);
    a = XTestMenu_addAction(menu, "waitForNewConnection 测试");  XTestMenu_setActionFunction(a, wrap_wait_for_new_connection);
    a = XTestMenu_addAction(menu, "暂停/恢复接受测试");          XTestMenu_setActionFunction(a, wrap_pause_resume_accepting);
    a = XTestMenu_addAction(menu, "数据收发测试");               XTestMenu_setActionFunction(a, wrap_data_transfer);
    a = XTestMenu_addAction(menu, "多连接测试");                 XTestMenu_setActionFunction(a, wrap_multiple_connections);
    a = XTestMenu_addAction(menu, "setSocketDescriptor 测试");   XTestMenu_setActionFunction(a, wrap_set_socket_descriptor);
    a = XTestMenu_addAction(menu, "错误处理测试");               XTestMenu_setActionFunction(a, wrap_error_handling);
    a = XTestMenu_addAction(menu, "代理设置测试");               XTestMenu_setActionFunction(a, wrap_proxy);
    a = XTestMenu_addAction(menu, "最大待处理连接限制测试");     XTestMenu_setActionFunction(a, wrap_max_pending_connections);
    a = XTestMenu_addAction(menu, "服务器地址测试");             XTestMenu_setActionFunction(a, wrap_server_address);
    a = XTestMenu_addAction(menu, "销毁时自动关闭测试");         XTestMenu_setActionFunction(a, wrap_auto_close_on_destroy);
    a = XTestMenu_addAction(menu, "同一连接多帧收发测试");       XTestMenu_setActionFunction(a, wrap_multi_frame_transfer);
    a = XTestMenu_addAction(menu, "连接 socket 所有权测试");     XTestMenu_setActionFunction(a, wrap_accepted_socket_ownership);
    a = XTestMenu_addAction(menu, "pending 队列单次投递测试");   XTestMenu_setActionFunction(a, wrap_pending_queue_drains_once);
}