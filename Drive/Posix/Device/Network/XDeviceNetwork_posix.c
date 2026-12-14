/**
 * @file XDeviceNetwork_posix.c
 * @brief XNetwork POSIX 平台实现（Linux io_uring 异步 I/O）
 *
 * 对标 Windows XDeviceNetwork_win32.c 的 IOCP 异步 I/O 实现，
 * 使用 io_uring 实现完全异步的 Socket 读写、连接和接受操作。
 */

 /* ====== 配置文件 ====== */
#include "XNetwork_config.h"
#if defined(XNETWORK_USE_PLATFORM_API) && (defined(__linux__) || defined(__APPLE__) || defined(__BSD__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__))

/* ====== 项目头文件 ====== */
#include "XDeviceNetwork.h"
#if defined(__ANDROID__)
/* 安卓：/proc/net 与 resolv.conf 应用域不可读，网络配置查询/设置走系统
 * 服务桥（WifiManager/ConnectivityManager）。平台策略已下沉到
 * Drive/Android/Device/Network/XDeviceNetwork_android.c（与 WiFi 后端同处
 * 平台层），本驱动只保留基础实现与调用点。 */
#include "XDeviceNetwork_android.h"
/* [MAC 2026-10-25][下沉 2026-10-29] 接口枚举的 ioctl(SIOCGIFHWADDR) 在
 * 安卓 SELinux 下恒失败（/sys/class/net 对应用 uid 不可读），MAC 兜底
 * 在平台层 XDeviceNetwork_android.c（Java 桥），本驱动只留调用点。 */
#endif
#include "XIODevice.h"
#include "XIODevice_Protected.h"
#include "XIODevicePrivate.h"
#include "XMemory.h"
#include "XStringUtils.h"
#include "XRingBuffer.h"
#include "XEvent.h"
#include "XHostAddress.h"
#include "XAbstractSocket.h"
#include "XNetworkInterface.h"
#include "XNetworkAddressEntry.h"
#include "XVector.h"
#include "XString.h"
#include "XDateTime.h"
#include "XFileDescriptor.h"
#include "XAbstractNetIoRing.h"
#include "XNetIoRingPosix.h"

/* ====== POSIX 系统头文件 ====== */
#include <stdio.h>
#include <stdlib.h>
#include <dirent.h>
#include <signal.h>
#include <sys/wait.h>
#include <net/route.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <limits.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/ioctl.h>
#ifdef __linux__
/* [2026-10-03 互联测试指挥官] 设备侧 socket IO 逐操作追踪(默认 0):
 * MCGS 真机会话 RECV 续传诊断, 编译期 -DXDEVNET_IO_DEBUG=1 重开。 */
#ifndef XDEVNET_IO_DEBUG
#define XDEVNET_IO_DEBUG 0
#endif

/* [2026-10-24 安卓 NTP 诊断] Android 上 fprintf(stderr) 进不了 logcat，
 * 诊断走 __android_log_print（tag=XDevNet）；非安卓维持零开销。 */
#if defined(__ANDROID__)
#include <android/log.h>
#define XDEVNET_AND_TRACE(...) \
    __android_log_print(ANDROID_LOG_INFO, "XDevNet", __VA_ARGS__)
#else
#define XDEVNET_AND_TRACE(...) do {} while (0)
#endif

#if XNET_USE_IO_URING  /* 探测宏来自 XNetIoRingPosix.h；epoll 回退用其伪 SQE 兼容层 */
#if XNET_BUILD_IO_URING  /* 探测宏来自 XNetIoRingPosix.h；epoll 回退用其伪 SQE 兼容层 */
#include <linux/io_uring.h>
#endif
#endif
#endif
#ifdef HAVE_GSSAPI
#include <gssapi/gssapi.h>
#include <gssapi/gssapi_krb5.h>
#endif

/* =========================================================================
 * 常量定义
 * ========================================================================= */

#define XNETWORK_READ_BUFFER_SIZE  8192
/* [2026-12-13 评审 8 轮·阈值收紧] 读/写停摆判据的时限统一取 **1000ms**：
 * 平台完成事件的正常派发延迟是毫秒级（门禁循环 2ms 抽一次），而 XLink
 * 会话的收方向静默判线是 6s——恢复动作必须显著早于判线才有意义（3s 阈值
 * 在大文件传输里只剩一次机会，稍有抖动就落到会话复位后才恢复）。
 * 安全性靠判据本身保证：读侧要求 FIONREAD>0（数据确实还在内核才重挂），
 * 写侧要求 TIOCOUTQ==0（确有在途数据时不动），零窗口背压不会误判。 */
#define XNETWORK_READ_STALL_MS 1000u
#define XNETWORK_WRITE_STALL_MS 1000u
#ifndef TIOCOUTQ
#define TIOCOUTQ 0x5411   /* Linux SIOCOUTQ/TIOCOUTQ：出向队列字节数 */
#endif
#define XNETWORK_WRITE_BUFFER_SIZE 8192
#define XNETWORK_IO_PENDING_RESULT INT64_MIN

/* [2026-10-16 io_uring CONNECT 能力门] 昆仑通态 A33(5.2.9 MCGS 定制内核)
 * 实测 IORING_OP_CONNECT 完成恒 res=-EINVAL——操作被内核拒绝, socket 从未
 * 发起 connect(SO_ERROR 恒 0), 上层按假成功空转(Modbus 主站「断线重连中」、
 * XUpgrade 引擎 HTTP 超时, 而同机裸 connect()/wget 全通)。置门后该进程内
 * 所有 TCP connect 走同步非阻塞回退分支(EINPROGRESS 语义, 与非 io_uring
 * 平台既有路径同款)。同型先例: accept FAST_POLL 僵死的 EPOLL 能力门。 */
static int g_ioConnectBroken = 0; /* 0=未知/可用, -1=内核拒绝(CONNECT 门) */

/* ICMP Echo 报文头固定为 type、code、checksum、identifier、sequence。 */
#define XNETWORK_ICMP_HEADER_SIZE 8u

typedef enum XMulticastOp {
    XMC_Join, XMC_Leave, XMC_SetIf, XMC_GetIf,
    XMC_SetTtl, XMC_GetTtl, XMC_SetLoop, XMC_GetLoop
} XMulticastOp;

/* 本文件内后置实现的钩子，不属于公共头文件契约。 */
void XDeviceNetwork_socketDisconnect(XFd fd);
int XDeviceNetwork_multicastOp(XDeviceNetworkSocketHandle socketHandle,
    XMulticastOp operation, void* argument);

/* =========================================================================
 * 地址转换辅助函数
 * ========================================================================= */

static void addr2sa(const XHostAddress* addr, uint16_t port,
                     struct sockaddr_storage* ss, int* ssLen)
{
    XMemset(ss, 0, sizeof(*ss));

    if (XHostAddress_protocol(addr) == XHostAddress_IPv6Protocol) {
        struct sockaddr_in6* s6 = (struct sockaddr_in6*)ss;
        s6->sin6_family = AF_INET6;
        s6->sin6_port = htons(port);
        XHostAddress_toIPv6Address(addr, &s6->sin6_addr);
        *ssLen = sizeof(struct sockaddr_in6);
    } else {
        struct sockaddr_in* s4 = (struct sockaddr_in*)ss;
        s4->sin_family = AF_INET;
        s4->sin_port = htons(port);
        s4->sin_addr.s_addr = htonl(XHostAddress_toIPv4Address(addr));
        *ssLen = sizeof(struct sockaddr_in);
    }
}

static void sa2addr(const struct sockaddr_storage* ss, XHostAddress* addr, uint16_t* port)
{
    if (ss->ss_family == AF_INET6) {
        const struct sockaddr_in6* s6 = (const struct sockaddr_in6*)ss;
        XHostAddress_setAddressIPv6(addr, (const uint8_t*)&s6->sin6_addr);
        if (port) *port = ntohs(s6->sin6_port);
    } else {
        const struct sockaddr_in* s4 = (const struct sockaddr_in*)ss;
        XHostAddress_setAddressIPv4(addr, ntohl(s4->sin_addr.s_addr));
        if (port) *port = ntohs(s4->sin_port);
    }
}

static uint16_t xnetwork_icmp_checksum(const uint8_t* data, size_t size)
{
    uint32_t sum = 0;
    while (size > 1u) {
        sum += ((uint32_t)data[0] << 8) | data[1];
        data += 2;
        size -= 2u;
    }
    if (size) sum += (uint32_t)data[0] << 8;
    while (sum >> 16) sum = (sum & 0xffffu) + (sum >> 16);
    return (uint16_t)~sum;
}

static uint16_t xnetwork_icmp6_checksum(const uint8_t* src6, const uint8_t* dst6,
                                        const uint8_t* data, size_t size)
{
    /* ICMPv6 校验和覆盖伪首部：src(16) + dst(16) + upper-layer length(32) +
     * 3 字节零 + next header(58)，随后是 ICMPv6 报文。 */
    uint32_t sum = 0;
    size_t i;
    for (i = 0; i < 16u; i += 2u)
        sum += ((uint32_t)src6[i] << 8) | src6[i + 1u];
    for (i = 0; i < 16u; i += 2u)
        sum += ((uint32_t)dst6[i] << 8) | dst6[i + 1u];
    /* 上层长度按网络字节序写入 32 位字段 */
    sum += ((uint32_t)((size >> 8) & 0xffu)) | ((uint32_t)(size & 0xffu) << 8);
    sum += 58u; /* IPPROTO_ICMPV6 */
    while (size > 1u) {
        sum += ((uint32_t)data[0] << 8) | data[1];
        data += 2;
        size -= 2u;
    }
    if (size) sum += (uint32_t)data[0] << 8;
    while (sum >> 16) sum = (sum & 0xffffu) + (sum >> 16);
    return (uint16_t)~sum;
}

bool XDeviceNetwork_icmpEchoSupported(void)
{
    return true;
}

bool XDeviceNetwork_icmpEcho(const XHostAddress* address, uint16_t identifier,
                       uint16_t sequence, const void* payload, size_t payloadSize,
                       int timeoutMilliseconds, uint32_t* elapsedMilliseconds)
{
    struct sockaddr_in destination4;
    struct sockaddr_in6 destination6;
    uint8_t* request = NULL;
    uint8_t response[2048];
    size_t requestSize;
    int socketFd = -1;
    bool datagramSocket = false;
    bool isIpv6 = false;
    int pollResult;
    uint64_t start;
    uint64_t deadline;
    bool matched = false;

    if (!address ||
        (XHostAddress_protocol(address) != XHostAddress_IPv4Protocol &&
         XHostAddress_protocol(address) != XHostAddress_IPv6Protocol) ||
        (payloadSize && !payload) || payloadSize > 65507u || timeoutMilliseconds <= 0)
        return false;
    isIpv6 = (XHostAddress_protocol(address) == XHostAddress_IPv6Protocol);
    requestSize = XNETWORK_ICMP_HEADER_SIZE + payloadSize;
    request = (uint8_t*)XMalloc_System(requestSize);
    if (!request) return false;
    XMemset(request, 0, requestSize);
    request[0] = isIpv6 ? 128u : 8u; /* ICMPv6 / ICMP Echo request */
    request[1] = 0u;
    request[4] = (uint8_t)(identifier >> 8);
    request[5] = (uint8_t)identifier;
    request[6] = (uint8_t)(sequence >> 8);
    request[7] = (uint8_t)sequence;
    if (payloadSize) XMemcpy(request + XNETWORK_ICMP_HEADER_SIZE, payload, payloadSize);

    if (!isIpv6) {
        uint16_t checksum = xnetwork_icmp_checksum(request, requestSize);
        request[2] = (uint8_t)(checksum >> 8);
        request[3] = (uint8_t)checksum;
    }

    if (isIpv6) {
        XMemset(&destination6, 0, sizeof(destination6));
        destination6.sin6_family = AF_INET6;
        XHostAddress_toIPv6Address(address, (uint8_t*)&destination6.sin6_addr);
        socketFd = socket(AF_INET6, SOCK_DGRAM, IPPROTO_ICMPV6);
        if (socketFd >= 0) datagramSocket = true;
        else socketFd = socket(AF_INET6, SOCK_RAW, IPPROTO_ICMPV6);
        if (socketFd < 0) goto cleanup;
        /* connect() 让内核选择源地址，用于计算 ICMPv6 伪首部校验和 */
        if (connect(socketFd, (const struct sockaddr*)&destination6, sizeof(destination6)) < 0)
            goto cleanup;
        {
            struct sockaddr_storage local;
            socklen_t localLen = (socklen_t)sizeof(local);
            uint8_t src6[16];
            XMemset(&local, 0, sizeof(local));
            XMemset(src6, 0, sizeof(src6));
            if (getsockname(socketFd, (struct sockaddr*)&local, &localLen) == 0 &&
                local.ss_family == AF_INET6) {
                const struct sockaddr_in6* l6 = (const struct sockaddr_in6*)&local;
                XMemcpy(src6, &l6->sin6_addr, sizeof(src6));
            }
            {
                uint16_t checksum = xnetwork_icmp6_checksum(src6,
                    (const uint8_t*)&destination6.sin6_addr, request, requestSize);
                request[2] = (uint8_t)(checksum >> 8);
                request[3] = (uint8_t)checksum;
            }
        }
        if (sendto(socketFd, request, requestSize, 0,
                   (const struct sockaddr*)&destination6, sizeof(destination6)) < 0)
            goto cleanup;
    } else {
        XMemset(&destination4, 0, sizeof(destination4));
        destination4.sin_family = AF_INET;
        destination4.sin_addr.s_addr = htonl(XHostAddress_toIPv4Address(address));
        socketFd = socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP);
        if (socketFd >= 0) datagramSocket = true;
        else socketFd = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
        if (socketFd < 0) goto cleanup;
        if (sendto(socketFd, request, requestSize, 0,
                   (const struct sockaddr*)&destination4, sizeof(destination4)) < 0)
            goto cleanup;
    }

    start = (uint64_t)XDateTime_currentMSecsSinceEpoch();
    deadline = start + (uint64_t)timeoutMilliseconds;
    while (!matched) {
        uint64_t now = (uint64_t)XDateTime_currentMSecsSinceEpoch();
        int remaining = now >= deadline ? 0 : (int)(deadline - now);
        struct pollfd descriptor;
        ssize_t received;
        size_t offset = 0;
        uint8_t ihl;
        if (remaining <= 0) break;
        descriptor.fd = socketFd;
        descriptor.events = POLLIN;
        descriptor.revents = 0;
        pollResult = poll(&descriptor, 1, remaining);
        if (pollResult <= 0) break;
        if (!(descriptor.revents & POLLIN)) continue;
        received = recvfrom(socketFd, response, sizeof(response), 0, NULL, NULL);
        if (received < (ssize_t)XNETWORK_ICMP_HEADER_SIZE) continue;
        /* 原始套接字可能包含 IP 头；数据报 ICMP 套接字通常不包含。 */
        if (isIpv6) {
            if ((response[0] >> 4) == 6u) {
                offset = 40u; /* IPv6 基础头 */
                if ((size_t)received < offset + XNETWORK_ICMP_HEADER_SIZE) continue;
            }
        } else if ((response[0] >> 4) == 4u) {
            ihl = (uint8_t)(response[0] & 0x0fu);
            if (ihl < 5u || (size_t)received < (size_t)ihl * 4u + XNETWORK_ICMP_HEADER_SIZE)
                continue;
            offset = (size_t)ihl * 4u;
        }
        if ((isIpv6 ? response[offset] != 129u : response[offset] != 0u) ||
            response[offset + 1u] != 0u ||
            response[offset + 6u] != request[6] || response[offset + 7u] != request[7] ||
            (!datagramSocket && (response[offset + 4u] != request[4] ||
                                 response[offset + 5u] != request[5])))
            continue;
        matched = true;
    }
    if (matched && elapsedMilliseconds)
        *elapsedMilliseconds = (uint32_t)((uint64_t)XDateTime_currentMSecsSinceEpoch() - start);

cleanup:
    if (socketFd >= 0) close(socketFd);
    if (request) XFree_System(request);
    return matched;
}
/* =========================================================================
 * 平台初始化
 * ========================================================================= */

static int g_initCount = 0;

void XDeviceNetwork_ensureInit(void)
{
    g_initCount++;
}

void XDeviceNetwork_cleanup(void)
{
    if (g_initCount > 0) g_initCount--;
}

void XDeviceNetwork_poll(void)
{
}

/* 公共层平台错误钩子：POSIX 域即 errno。 */
int XDeviceNetwork_platformLastError(void)
{
    return errno;
}

char* XDeviceNetwork_errorString(int errorCode)
{
    char* buf = (char*)XMalloc_System(256);
    if (buf) {
        strerror_r(errorCode, buf, 256);
        buf[255] = '\0'; /* strerror_r 在消息超长时可能不补 NUL，强制截断终止。 */
    }
    return buf;
}

#if defined(__linux__) && !defined(__ANDROID__)
bool XDeviceNetwork_getNetworkCounters(uint64_t* rxBytes, uint64_t* txBytes)
{
    FILE* file;
    char line[512];
    bool found = false;

    if (!rxBytes || !txBytes)
        return false;
    *rxBytes = 0;
    *txBytes = 0;

    file = fopen("/proc/net/dev", "r");
    if (!file)
        return false;

    while (fgets(line, sizeof(line), file))
    {
        char* colon = strchr(line, ':');
        char* name;
        char* cursor;
        char* end;
        int field;
        uint64_t rx = 0;
        uint64_t tx = 0;

        if (!colon)
            continue;
        *colon = '\0';
        name = line;
        while (*name == ' ' || *name == '\t')
            ++name;
        if (strcmp(name, "lo") == 0)
            continue;

        cursor = colon + 1;
        for (field = 0; field < 16; ++field)
        {
            unsigned long long value;
            while (*cursor == ' ' || *cursor == '\t')
                ++cursor;
            value = strtoull(cursor, &end, 10);
            if (end == cursor)
                break;
            if (field == 0)
                rx = (uint64_t)value;
            if (field == 8)
                tx = (uint64_t)value;
            cursor = end;
        }

        if (field == 16)
        {
            *rxBytes += rx;
            *txBytes += tx;
            found = true;
        }
    }

    fclose(file);
    return found;
}
#else
/* Android：SELinux 对 untrusted_app 隐藏 /proc/net/dev（含 /proc/self/net
   的全局视图），改经 Drive/Android/Core/XSystemAndroid.c 的 JNI
   TrafficStats 系统级收发计数。 */
bool XAndroid_getNetworkCounters(uint64_t* rxBytes, uint64_t* txBytes);
bool XDeviceNetwork_getNetworkCounters(uint64_t* rxBytes, uint64_t* txBytes)
{
    return XAndroid_getNetworkCounters(rxBytes, txBytes);
}
#endif /* __linux__ */

/* =========================================================================
 * 套接字私有数据结构（平台无关基类 + POSIX 扩展）
 * 对标 Windows XDeviceNetworkContextWin32
 * ========================================================================= */

typedef struct XDeviceNetworkContextPosix {
    XDeviceNetworkContext base;             /**< 第一位：平台无关基类 (owner/xfd/notifiers) */
    int socket;                             /**< POSIX socket fd */

    /* 状态标志 */
    bool readPending;
    bool writePending;
    /* [2026-12-13 短写余量根修] 一次异步 SEND 只完成了一部分时，未写出的
     * 尾部字节驻留在 writeBuffer[0 .. writeStashLen)，由续写路径**优先于**
     * 写环里的新数据重发（保序、不丢）。对齐 Windows 后端的
     * `writeStash/writeStashLen`（XDeviceNetwork_win32.c:1155-1201）。
     * 0 = 无短写余量。 */
    size_t writeStashLen;
    /* [2026-12-13 读链在飞看门狗] 最近一次 RECV 提交时刻（ms）。与
     * result==PENDING + FIONREAD>0 联合判定「提交被 io_uring 短提交回滚/
     * 静默丢失」——此时完成永远不会来，readPending 是陈旧守卫。 */
    uint64_t readArmTickMs;
    /* [2026-12-13 评审 6 轮·完成事件丢失重投] 正完成已落进上下文
     * （result/finishedBytes>0）但调度层 CQ 队满 pushCompletion 返回 false
     * ⇒ 事件从未投给设备层 ⇒ readPending 永挂、sticky 标记又把 readData
     * 路径的搬运关掉 ⇒ 读链永久停摆。超过 XNETWORK_READ_STALL_MS 后由
     * socketContinueRead 重投一条 Read 完成事件（限频 1s）。 */
    uint64_t readRepostTickMs;
    /* [2026-12-13 写链在飞看门狗] 最近一次 SEND 提交时刻（ms）。与
     * result==PENDING + TIOCOUTQ==0 联合判定「写提交被短提交回滚/丢失」。 */
    uint64_t writeArmTickMs;
    bool connectPending;
    unsigned char peekByte; /* 假 EOF 复核的 MSG_PEEK 单字节(2026-10-16)。 */
    bool autoRead;
    bool isServer;                          /**< 是否为服务器套接字 */
    bool acceptPending;                     /**< 是否有待处理的 Accept */
    /* [复审 P3 2026-11-21][T-12 2026-11-21] 按套接字记录的「最近一次失败」
     * errno。
     * 不能直接返回线程级的 `errno`：本后端把 socket 设为非阻塞 ⇒ 读不到
     * 数据时 `recv` 返 EAGAIN ⇒ errno 恒为 11 ⇒ 框架按它映射出
     * TemporaryError，把真正的关闭原因顶掉（且 Linux 上「对端正常关闭」
     * 会被报成「临时错误」）。语义：0 = **本代连接**没有失败过 ⇒ 对端正常关闭。
     *
     * [T-12] 记录口径（与 Windows 后端同款）：
     *   · **读侧**：读完成时更新（成功/EOF/瞬态 ⇒ 0，真错误 ⇒ errno）；
     *   · **写侧**：写完成失败时记 errno（**成功路径不更新**）；此前 POSIX
     *     侧只记读侧 ⇒ 写侧致命错误（如 EPIPE/ENETUNREACH/EDESTADDRREQ）
     *     完全不落码 ⇒ 框架读到的永远是 0 ⇒ 把「写失败」报成「对端已关闭」；
     *   · **背压不进错误通道**：EAGAIN/EWOULDBLOCK/EINTR/ENOMEM 一律不记
     *     （见 xdevnet_recordSocketError）；
     *   · **代内状态**：新一代连接（connect / bind / 接管 fd）时清零，
     *     免得上一代的错误码被当成本代的（同 Windows 的 xw32_resetConnState）；
     *     **断开时不清**——断开是本代的末尾，框架要在断开流程里读到本代
     *     的失败原因（下一个「代」自己会清）。 */
    int lastError;

    /* UDP 来源地址 */
    struct sockaddr_in6 fromAddr;
    socklen_t fromAddrLen;

    /* io_uring 异步 I/O 上下文（对标 Windows XEventContext_IOCP） */
    /* UDP datagram destination for directed sends. The engine (io_uring
     * SENDMSG / epoll sendmsg / sync sendto fallback) keeps the referenced
     * sockaddr/msghdr alive until the request completes, so they must
     * live in this long-lived context, not on startAsyncWrite's stack. */
    struct sockaddr_storage destAddr;
    socklen_t destAddrLen;
    bool destAddrValid;
    /* 定向发送的 msghdr/iovec（IORING_OP_SENDMSG 与 epoll 引擎共用），
     * 与 destAddr 同理须驻留到完成回收之后。 */
    struct msghdr destMsgHdr;
    struct iovec destIov;
    /* [2026-10-22 NTP 根修] UDP 接收的源地址捕获：RECVMSG 载荷（msg_name
     * 指向 fromAddr），与 dest 同理驻留本上下文；完成后 fromAddrLen 记录
     * 最近一报来源长度，供 platformGetLastDatagramSender 上报。 */
    struct msghdr fromMsgHdr;
    struct iovec fromIov;
    XEventContext_IO readContext;
    XEventContext_IO writeContext;
    union {
        XEventContext_IO connectContext;    /**< 客户端连接上下文 */
        XEventContext_IO acceptContext;     /**< 服务器 Accept 上下文 */
    };

    /* 待连接信息 */
    XHostAddress pendingPeerAddr;
    uint16_t pendingPeerPort;
    struct sockaddr_storage connectAddress; /**< io_uring 连接请求的持久目标地址。 */
    socklen_t connectAddressLength;

    /* 缓冲区联合体（服务器用 acceptBuffer，客户端用 readBuffer/writeBuffer） */
    union {
        struct {
            char readBuffer[XNETWORK_READ_BUFFER_SIZE];
            char writeBuffer[XNETWORK_WRITE_BUFFER_SIZE];
        };
        struct {
            char acceptBuffer[sizeof(struct sockaddr_in6) * 2 + 32];
            int acceptSocket;               /**< Accept 创建的套接字 */
        };
    };
} XDeviceNetworkContextPosix;

/* 便捷转换宏 */
#define P32(p) ((XDeviceNetworkContextPosix*)(p))

/* =========================================================================
 * 「最近一次失败」错误码的记录辅助（T-12）
 *
 * 口径与 Windows 后端（Drive/windows/Device/Network/XDeviceNetwork_win32_select.c
 * 的 xw32_recvFail / xw32_sendFailUdp / 写侧直写分支）**同款**：
 *   · **只有失败才记**；成功路径不更新（不清 0）；
 *   · **背压不进错误通道**：`EAGAIN`/`EWOULDBLOCK`（暂时读不到/写不出去）、
 *     `EINTR`（被信号打断）、`ENOMEM`（内存不足）都是「暂时做不成」，**不是
 *     错误** ⇒ 记进去会留在 `lastError` 里，框架按它映射出 TemporaryError，
 *     把真正的关闭原因顶掉（实测口径：对端优雅关闭后应报「对端已关闭」，
 *     而不是「临时错误」）。
 * ========================================================================= */

/**
 * @brief 该 errno 是否属于「暂时做不成」（背压 / 被信号打断 / 内存不足）。
 * @param err 原始 errno（正数）。
 * @return 属于瞬态（不得进错误通道）时 true。
 */
static bool xdevnet_errnoIsTransient(int err)
{
    return err == EAGAIN || err == EWOULDBLOCK || err == EINTR || err == ENOMEM;
}

/**
 * @brief 把一次**失败**的 errno 记进按套接字记录的 `lastError`。
 * @param p   套接字上下文（可为 NULL）。
 * @param err 原始 errno（正数；<=0 无错误语义，不记）。
 * @details ① 背压/瞬态 errno（EAGAIN/EWOULDBLOCK/EINTR/ENOMEM）**不记**；
 *          ② 成功路径**不调用本函数**（成功不清 0，避免把先前记录的
 *          失败原因擦掉）。
 */
static void xdevnet_recordSocketError(XDeviceNetworkContextPosix* p, int err)
{
    if (!p || err <= 0) return;
    if (xdevnet_errnoIsTransient(err)) return;
    p->lastError = err;
}

/* Synchronize the public endpoint properties after an outbound connection.
 * Active FTP uses the local address to choose PORT/EPRT and its listener's
 * address family. */
static void syncSocketEndpoints(XDeviceNetworkContext* priv)
{
    if (!priv || !priv->m_owner) return;
    XDeviceNetworkContextPosix* p = P32(priv);
    if (p->socket < 0) return;

    XAbstractSocket* socket = (XAbstractSocket*)priv->m_owner;
    struct sockaddr_storage address;
    socklen_t addressLength = sizeof(address);
    XHostAddress endpoint;
    uint16_t port = 0;

    XHostAddress_init(&endpoint);
    if (getsockname(p->socket, (struct sockaddr*)&address, &addressLength) == 0) {
        sa2addr(&address, &endpoint, &port);
        XAbstractSocket_setLocalAddress(socket, &endpoint);
        XAbstractSocket_setLocalPort(socket, port);
    }

    addressLength = sizeof(address);
    if (getpeername(p->socket, (struct sockaddr*)&address, &addressLength) == 0) {
        sa2addr(&address, &endpoint, &port);
        XAbstractSocket_setPeerAddress(socket, &endpoint);
        XAbstractSocket_setPeerPort(socket, port);
    }
    XClassDeinit(&endpoint);
}

/* =========================================================================
 * io_uring 辅助函数
 * ========================================================================= */

#ifdef __linux__

/* 获取全局 io_uring 实例 */
static XNetIoRingPosix* getIoRing(void) {
    return (XNetIoRingPosix*)XAbstractNetIoRing_global();
}

/* 提交一条 SQE 并返回 */
static XNetSqe* getSqe(void) {
    XNetIoRingPosix* ring = getIoRing();
    return ring ? XNetIoRingPosix_getSqe(ring) : NULL;
}

/* [2026-12-14] 返回内核是否受理：调用方据此决定要不要置「在飞」标志，
 * 短提交（未受理）时不置位、下一拍重试，不再依赖超时看门狗。 */
static bool submitSqe(int count) {
    XNetIoRingPosix* ring = getIoRing();
    if (!ring) return false;
    return XNetIoRingPosix_submitSqe(ring, count);
}

static bool cancelSqe(XEventContext_IO* context)
{
    XNetSqe* sqe;

    if (!context) return false;
    sqe = getSqe();
    if (!sqe) return false;

    XMemset(sqe, 0, sizeof(*sqe));
    sqe->opcode = IORING_OP_ASYNC_CANCEL;
    sqe->addr = (uint64_t)(uintptr_t)&context->base;
    sqe->cancel_flags = 0;
    sqe->user_data = 0;
    submitSqe(1);
    return true;
}

static void waitForCancel(XEventContext_IO* context, bool* pending)
{
    XAbstractNetIoRing* ring;
    int tries = 0;
    if (!context || !pending || !*pending) return;
    ring = XAbstractNetIoRing_global();
    if (!ring) return;
    while (context->base.result == XNETWORK_IO_PENDING_RESULT && tries++ < 20) {
        XAbstractNetIoRing_waitForEvents_base(ring, 10);
        XAbstractNetIoRing_drainCQ(ring);
    }
    *pending = false;
}

#endif /* __linux__ */

/* =========================================================================
 * 异步读取启动（对标 Windows startAsyncRead）
 * ========================================================================= */

#ifdef __linux__
/**
 * @brief [test-only] 消费一次性 XNET_TEST_RECV_LOST_ONCE 注入。
 * @details 模拟「RECV 提交被内核短提交回滚/静默丢失」：不提交真读，把读
 *          上下文置成 result=PENDING 哨兵、finishedBytes=0、readPending=true，
 *          并把 readArmTickMs 拨到 2s 前 ⇒ socketContinueRead 的「在飞超时 +
 *          FIONREAD>0」旁路必须清陈旧守卫并重挂，否则读链永久停摆（§5.7）。
 */
static bool xdevnet_testConsumeRecvLostOnce(void)
{
    const char* v = getenv("XNET_TEST_RECV_LOST_ONCE");
    if (!v || v[0] == '\0')
        return false;
    (void)unsetenv("XNET_TEST_RECV_LOST_ONCE");
    return true;
}

/**
 * @brief [test-only] 消费一次性 XNET_TEST_SWALLOW_READ_EVENT_ONCE 注入。
 * @details 模拟「读完成已落进上下文、但完成事件被调度层丢弃」：设备层收到
 *          首条读事件时**不按常规收口**（不清在飞守卫、不搬数据）——
 *          与调度层 0 字节裁决丢弃事件后设备层看到的状态一致。公共层仍会
 *          按 ReadFinishedBytes 搬这批数据（上层事件处理独立于本返回值），
 *          此后没有在飞 RECV ⇒ 读链必须由 socketContinueRead 的计时看门狗
 *          （finishedBytes>0 超过停摆阈值 ⇒ 重投读事件）与
 *          socketDrainEngineReadBuffer 的 sticky 续读（恢复路径可达）
 *          自行恢复。XLinkQualityTest §5.8 用完整传输锁住该自愈。
 */
static bool xdevnet_testConsumeSwallowReadEventOnce(void)
{
    const char* v = getenv("XNET_TEST_SWALLOW_READ_EVENT_ONCE");
    if (!v || v[0] == '\0')
        return false;
    (void)unsetenv("XNET_TEST_SWALLOW_READ_EVENT_ONCE");
    return true;
}
#endif /* __linux__ */

static void startAsyncRead(XDeviceNetworkContext* priv, bool isUdp)
{
#ifdef __linux__
    XDeviceNetworkContextPosix* p = P32(priv);
    if (!p || p->readPending || p->socket < 0) return;

    if (xdevnet_testConsumeRecvLostOnce()) {
        p->readContext.base.result = XNETWORK_IO_PENDING_RESULT;
        p->readContext.base.finishedBytes = 0;
        p->readPending = true;   /* 提交丢失：设备层永远等不到完成 */
        p->readArmTickMs = (uint64_t)XDateTime_currentMSecsSinceEpoch() - 2000u;
        return;
    }

    XMemset(&p->readContext, 0, sizeof(p->readContext));
    p->readContext.base.type = XEventContextType_Type_Socket;
    p->readContext.base.fd = priv->m_base.m_fd;
    p->readContext.base.buffer = p->readBuffer;
    p->readContext.base.bufferSize = XNETWORK_READ_BUFFER_SIZE;
    p->readContext.base.eventMask = XSocketActType_Read;
    p->readContext.base.result = XNETWORK_IO_PENDING_RESULT;
    p->readContext.socket = XSocketDescriptor_fromIntptr(p->socket);

    XNetSqe* sqe = getSqe();
    if (!sqe) return;

    XMemset(sqe, 0, sizeof(*sqe));
    sqe->fd = p->socket;
    sqe->user_data = (uint64_t)(uintptr_t)&p->readContext.base;

    if (isUdp) {
        /* [2026-10-22 NTP 根修] UDP 用 RECVMSG 捕获来源地址：msg_name 指向
         * 驻留上下文的 fromAddr，完成后由 socketHandleEvent 把 msg_namelen
         * 收编进 fromAddrLen，供 platformGetLastDatagramSender 上报真实
         * 来源。旧实现用 RECV（无源地址），无连接 socket 的应答服务器
         * 永远拿不到对端地址（XNtpTest 回环 mock 全线失败的根因之一）。
         * 注意 fromAddrLen 不在此清零——本函数在每次 ContinueRead 重挂
         * 时都会执行，而重挂发生在 readyRead 派发【之前】，先清零会把
         * 刚完成那一报的来源抹掉（GLS 恒报不可知 → 应答服务器向端口 0
         * 回发 → sendmsg EINVAL）。语义=「最近一报来源」，只在同步兜底
         * 读（来源不可知）与上下文创建时归零。 */
        XMemset(&p->fromIov, 0, sizeof(p->fromIov));
        p->fromIov.iov_base = p->readBuffer;
        p->fromIov.iov_len = XNETWORK_READ_BUFFER_SIZE;
        XMemset(&p->fromMsgHdr, 0, sizeof(p->fromMsgHdr));
        p->fromMsgHdr.msg_name = &p->fromAddr;
        p->fromMsgHdr.msg_namelen = sizeof(p->fromAddr);
        p->fromMsgHdr.msg_iov = &p->fromIov;
        p->fromMsgHdr.msg_iovlen = 1;

        sqe->opcode = IORING_OP_RECVMSG;
        sqe->addr = (uint64_t)(uintptr_t)&p->fromMsgHdr;
#if XNET_HAS_IO_URING_HDR
        sqe->msg_flags = 0;
#endif
    } else {
        sqe->opcode = IORING_OP_RECV;
        sqe->addr = (uint64_t)(uintptr_t)p->readBuffer;
        sqe->len = XNETWORK_READ_BUFFER_SIZE;
    }

    p->readArmTickMs = (uint64_t)XDateTime_currentMSecsSinceEpoch();
    /* [2026-12-14] 提交未被受理 ⇒ 不置在飞标记：读链由下一次 ContinueRead
     * （幂等）重试；置了标记反而会挡掉重试、等 2s 提交丢失看门狗。 */
    if (!submitSqe(1)) {
        p->readPending = false;
        return;
    }
    p->readPending = true;
#if XDEVNET_IO_DEBUG
    fprintf(stderr, "[XDEVNET] submit op=%d fd=%d\n",
            (int)sqe->opcode, p->socket);
#endif
#else
    (void)priv; (void)isUdp;
#endif
}

/* 本机 linux-libc-dev 的 io_uring UAPI 无 SENDTO 枚举（新内核才入库）：
 * SEND 自 5.11 起支持 addr=对端地址，语义等价。 */
#ifndef IORING_OP_SENDTO
#define IORING_OP_SENDTO IORING_OP_SEND
#endif

/* =========================================================================
 * 异步写入启动（对标 Windows startAsyncWrite）
 *
 * [2026-10-22 NTP 应答超时根修] 旧实现提交 IORING_OP_SEND 时把 sockaddr
 * 写进 sqe->addr（数据缓冲槽）、把地址长度写进 sqe->off/addr2 槽——而
 * io_uring_sqe 中 off 与 addr2 是同一联合槽（后写覆盖前写），内核
 * io_send_setup 实际读取的 addr_len 槽从未被写。内核对 addr2 伪指针做
 * move_addr_to_kernel 恒 -EINVAL，CQE 报错、报文从未上线。一切「无连接
 * UDP + 显式目标地址」发送（NTP 校时、udp-directed 用例一）双平台全灭；
 * 已连接 socket 的纯 send（用例二）不受影响，故 Modbus/TCP 既往全绿掩盖。
 * 独立裸环实验（6.18.38 内核）三布局对照钉死：正确契约应为
 * addr=数据缓冲 + addr2=sockaddr指针 + addr_len 槽=长度；但 SEND 携带
 * 目的地址是 6.x 才入库的契约，老内核（5.11~5.19 SEND 存在而定向不支持）
 * 无解。故定向发送统一改走 IORING_OP_SENDMSG（自 io_uring 5.1 首日即
 * 有，msg_name=目的地址，单一契约覆盖全内核矩阵），msghdr/iovec 驻留
 * 上下文直到完成回收。本机回环 SENDMSG 实测收发一致。
 * ========================================================================= */

/* 核心：以显式 sockaddr 提交定向写（dest 非空=UDP 定向 SENDMSG；
 * dest 为空=普通 SEND，覆盖 TCP 与已连接 UDP）。 */
static void startAsyncWriteCore(XDeviceNetworkContext* priv, const void* data,
                                int64_t len,
                                const struct sockaddr_storage* dest,
                                socklen_t destLen)
{
#ifdef __linux__
    XDeviceNetworkContextPosix* p = P32(priv);
    if (!p || p->writePending || p->socket < 0) return;
    if (len <= 0 || len > XNETWORK_WRITE_BUFFER_SIZE) return;

    /* [2026-10-03 互联测试指挥官] memcpy→memmove: 短写续传路径以
     * writeBuffer+sent 自身再入本函数, 区间重叠, memcpy 未定义。 */
    XMemmove(p->writeBuffer, data, (size_t)len);

    XMemset(&p->writeContext, 0, sizeof(p->writeContext));
    p->writeContext.base.type = XEventContextType_Type_Socket;
    p->writeContext.base.fd = priv->m_base.m_fd;
    p->writeContext.base.buffer = p->writeBuffer;
    /* 注意：bufferSize 记的是**逻辑提交长度**（上层以为发出去的总量），
     * 与下面可能被测试注入截短的 sqe 长度不同：完成回调按 bufferSize
     * 判短写并补发余量，因此截短同样不会被丢。 */
    p->writeContext.base.bufferSize = (size_t)len;
    p->writeContext.base.eventMask = XSocketActType_Write;
    p->writeContext.base.result = XNETWORK_IO_PENDING_RESULT;
    p->writeContext.base.finishedBytes = (size_t)len;
    p->writeContext.socket = XSocketDescriptor_fromIntptr(p->socket);

    /* [2026-12-13 测试用故障注入·非产品路径] XNET_TEST_SEND_CAP=<n>：把每笔
     * TCP 异步 SEND 的**提交长度**截到 n（bufferSize 仍记逻辑长度），用于
     * 质量门禁确定性复现「SEND 只完成 N<len」的短写余量路径
     * （XLinkQualityTest §5.5）。不设该环境变量时行为与产品完全一致；
     * UDP 数据报不截（截断会改变报文语义）。 */
    size_t submitLen = (size_t)len;
    if (priv->m_socketType != XDeviceNetwork_Udp) {
        const char* capText = getenv("XNET_TEST_SEND_CAP");
        if (capText && capText[0] != '\0') {
            long cap = strtol(capText, NULL, 10);
            if (cap > 0 && (size_t)cap < submitLen)
                submitLen = (size_t)cap;
        }
    }
    /* 定向数据报的 sockaddr 先于 SQE 获取落位：SQ 无空槽时数据已驻留
     * writeBuffer 等下一轮续发，若此时才拷目标，UDP 余量会按**旧目标**
     * 重发（跨目标错投）。 */
    if (dest) {
        XMemcpy(&p->destAddr, dest, sizeof(p->destAddr));
        p->destAddrLen = destLen;
        p->destAddrValid = true;
    } else {
        p->destAddrValid = false; /* 普通写：同步兜底不得再引用旧目的。 */
    }

    XNetSqe* sqe = getSqe();
    if (!sqe) return;

    XMemset(sqe, 0, sizeof(*sqe));
    sqe->fd = p->socket;
    sqe->user_data = (uint64_t)(uintptr_t)&p->writeContext.base;

    if (dest) {
        /* 定向数据报：载荷、sockaddr、msghdr 全部驻留长命上下文。 */
        XMemset(&p->destIov, 0, sizeof(p->destIov));
        p->destIov.iov_base = p->writeBuffer;
        p->destIov.iov_len = submitLen;
        XMemset(&p->destMsgHdr, 0, sizeof(p->destMsgHdr));
        p->destMsgHdr.msg_name = &p->destAddr;
        p->destMsgHdr.msg_namelen = p->destAddrLen;
        p->destMsgHdr.msg_iov = &p->destIov;
        p->destMsgHdr.msg_iovlen = 1;

        sqe->opcode = IORING_OP_SENDMSG;
        sqe->addr = (uint64_t)(uintptr_t)&p->destMsgHdr;
#if XNET_HAS_IO_URING_HDR
        sqe->msg_flags = MSG_NOSIGNAL; /* 真内核 SENDMSG 的 flags 槽 */
#endif
    } else {
        sqe->opcode = IORING_OP_SEND;
        sqe->addr = (uint64_t)(uintptr_t)p->writeBuffer;
        sqe->len = (unsigned)submitLen;
    }

    p->writeArmTickMs = (uint64_t)XDateTime_currentMSecsSinceEpoch();
    /* [2026-12-14] 提交未被受理 ⇒ 不置在飞标记，数据仍留在 writeBuffer；
     * 调用方（socketWrite/stash 闸）据 false 走「入写环/下次再试」。 */
    if (!submitSqe(1))
        return;
    p->writePending = true;
#if XDEVNET_IO_DEBUG
    fprintf(stderr, "[XDEVNET] submit op=%d fd=%d len=%lld\n",
            (int)sqe->opcode, p->socket, (long long)submitLen);
#endif
#else
    (void)priv; (void)data; (void)len; (void)dest; (void)destLen;
#endif
}

static void startAsyncWrite(XDeviceNetworkContext* priv, const void* data, int64_t len,
                             const XHostAddress* destAddr, uint16_t destPort, bool isUdp)
{
#ifdef __linux__
    struct sockaddr_storage dest;
    int destLen;
    if (isUdp && destAddr) {
        addr2sa(destAddr, destPort, &dest, &destLen);
        startAsyncWriteCore(priv, data, len, &dest, (socklen_t)destLen);
    } else {
        startAsyncWriteCore(priv, data, len, NULL, 0);
    }
#else
    (void)priv; (void)data; (void)len; (void)destAddr; (void)destPort; (void)isUdp;
#endif
}

/**
 * @brief 把「短写余量」当作下一笔发送**优先**重发（对齐 Windows 后端 stash 语义）。
 * @details 余量驻留在 `writeBuffer[0 .. writeStashLen)`：一次异步 SEND 只
 *          完成了 `sent < bufferSize` 时，未写出的尾部先 memmove 到缓冲前部，
 *          再置本位；续写路径（socketContinueWrite / socketWrite）在读取写环
 *          之前先调本函数，保证「新数据排在余量之后」，字节流顺序不变。
 * @return true=余量已在途（`writePending`）；false=无余量或本次无在途写
 *         （余量已同步前进，或 EAGAIN 先保留，或链路已错时丢弃）。
 */
static bool xdevnet_flushWriteStash(XDeviceNetworkContext* priv)
{
    XDeviceNetworkContextPosix* p = P32(priv);
    if (!p || p->writePending || p->socket < 0 || p->writeStashLen == 0)
        return false;
    if (p->writeStashLen > XNETWORK_WRITE_BUFFER_SIZE)
        p->writeStashLen = XNETWORK_WRITE_BUFFER_SIZE;
    /* 余量已位于 writeBuffer 前部：startAsyncWriteCore 的 memmove 是
     * 同地址自拷贝（no-op），不会改变内容。 */
    {
        size_t len = p->writeStashLen;
        startAsyncWriteCore(priv, p->writeBuffer, (int64_t)len,
                            p->destAddrValid ? &p->destAddr : NULL, p->destAddrLen);
        if (p->writePending) {
            p->writeStashLen = 0;
            return true;
        }

        /* [2026-12-13 评审根修] 异步提交失败（SQ 无空槽）时若把余量原样
         * 留在 stash 等下一轮，而此刻没有在途写 ⇒ 不会再有完成事件来推进，
         * 空闲谓词会把它当「永远写不完」，关闭/优雅 drain 也可能卡住。
         * 这里同步兜底一次（MSG_NOSIGNAL，与 epoll 引擎的 send 同口径），
         * 保证余量始终有前进路径；EAGAIN 则保留余量等下一轮。 */
        {
            ssize_t n;
            do {
                if (p->destAddrValid)
                    n = sendto(p->socket, p->writeBuffer, len, MSG_NOSIGNAL,
                               (const struct sockaddr*)&p->destAddr,
                               p->destAddrLen);
                else
                    n = send(p->socket, p->writeBuffer, len, MSG_NOSIGNAL);
            } while (n < 0 && errno == EINTR);
            if (n > 0) {
                size_t sent = (size_t)n;
                p->writeContext.base.result = (int64_t)sent;
                p->writeContext.base.finishedBytes = sent;
                if (sent < len) {
                    XMemmove(p->writeBuffer, p->writeBuffer + sent, len - sent);
                    p->writeStashLen = len - sent;
                } else {
                    p->writeStashLen = 0;
                }
                return false;   /* 无在途写；余量已前进（可能仍有残余） */
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                /* 一字未发：复位「完成口径」，余量原样保留。 */
                p->writeContext.base.result = 0;
                p->writeContext.base.finishedBytes = 0;
                return false;
            }
            if (n == 0) {
                /* 0 字节同步完成：同样没有在途/完成，复位可观察口径。 */
                p->writeContext.base.result = 0;
                p->writeContext.base.finishedBytes = 0;
                return false;
            }
            if (n < 0) {
                xdevnet_recordSocketError(p, errno);
                p->writeContext.base.result = 0;
                p->writeContext.base.finishedBytes = 0;
                p->writeStashLen = 0;   /* 链路已错：不再无限滞留 */
#if defined(__linux__)
                if (XNetIoRingPosix_isLinkDeadErrno(errno))
                    p->base.m_connected = false;
#endif
            }
        }
    }
    return false;
}

/**
 * @brief [2026-12-13 评审 7 轮·写提交丢失看门狗·fail-closed]
 *        识别「writePending 但内核没有任何在途 SEND」的失联状态。
 * @details ioSubmitEntries 在 io_uring_enter 短提交时回滚 SQ tail（未真入
 *          内核），而 startAsyncWriteCore 已无条件置 writePending=true ⇒
 *          完成事件永远不来、writePending 永挂；socketContinueWrite 因此
 *          永远早退、设备写环再也不推进（接收端表现为「只收到最初几批，
 *          之后 ACK 全停」）。判据：writePending 且 result 仍为 PENDING、
 *          提交时刻超过 XNETWORK_WRITE_STALL_MS、且内核**出向队列为空**
 *          （TIOCOUTQ==0，证明没有正在传输的 SEND；零窗口背压时该值 >0，
 *          不会误判）。
 *          **处置取 fail-closed：不重发**。同判据无法区分「提交丢」与
 *          「SEND 已执行但 CQE 尚未被 pollPlatform 收取」——后者重发会
 *          重复字节、且旧 CQE 迟到会覆盖新请求的 result（同 ctx 复用）。
 *          字节流一旦有重复即不可信，故此处只把链路标记为断开并投一条
 *          Connect 完成，交给框架既有断开/重连路径；未发出的字节丢弃
 *          （流已作废，重连后由上层重传）。宁可断链重连，不可带毒续跑。
 * @return true=已识别并断开；false=无此状态。
 */
static bool xdevnet_recoverLostWriteSubmit(XDeviceNetworkContext* priv)
{
#if defined(__linux__)
    XDeviceNetworkContextPosix* p = P32(priv);
    int outq = 0;
    uint64_t now;
    if (!p || !p->writePending || p->socket < 0)
        return false;
    if (p->writeContext.base.result != XNETWORK_IO_PENDING_RESULT)
        return false;   /* 完成已落上下文（事件未处理）不是丢提交 */
    now = (uint64_t)XDateTime_currentMSecsSinceEpoch();
    if (p->writeArmTickMs == 0 || now < p->writeArmTickMs
        || (now - p->writeArmTickMs) <= XNETWORK_WRITE_STALL_MS)
        return false;
    if (ioctl(p->socket, TIOCOUTQ, &outq) != 0 || outq != 0)
        return false;   /* 有在途数据（含零窗口背压）：正常等待完成 */
    {
        XAbstractNetIoRing* ring = XAbstractNetIoRing_global();
        p->writePending = false;   /* 陈旧守卫作废 */
        p->writeStashLen = 0;      /* 未证明已发出的字节随链路作废 */
        p->writeContext.base.result = 0;
        p->writeContext.base.finishedBytes = 0;
        p->writeContext.base.bufferSize = 0;
        p->base.m_connected = false;
        if (ring) {
            XAbstractNetIoRing_CQEntry e;
            XMemset(&e, 0, sizeof(e));
            e.m_fd = priv->m_base.m_fd;
            e.m_fdType = XFd_type(priv->m_base.m_fd);
            e.m_events = XSocketActType_Connect;
            e.m_sourceType = XAbstractNetIoRing_Source_NativeIO;
            e.m_osFd = p->socket;
            (void)XAbstractNetIoRing_pushCompletion(ring, &e);
        }
#if XDEVNET_IO_DEBUG
        fprintf(stderr, "[XDEVNET] lost SEND submit -> link reset (fail-closed)\n");
#endif
    }
    return true;
#else
    (void)priv;
    return false;
#endif
}

/**
 * @brief [2026-12-13 评审 6 轮·写完成事件丢失看门狗] 识别并收口
 *        「SEND 完成已落进上下文、但完成事件从未派发」的写链停摆。
 * @details 与 socketContinueRead 的读侧重投同源：processOneCompletion 先写
 *          `ctx->result/finishedBytes`，再 `XAbstractNetIoRing_pushCompletion`
 *          ——后者在 CQ 队列满（XNETIORING_CQ_CAPACITY=128）时返回 false
 *          **并丢弃条目**（XLockFreeQueue.c:190-193），调用方不检查返回值
 *          ⇒ 设备层永远等不到写事件：writePending 永挂 ⇒ socketWrite 只往
 *          写环追加、ContinueWrite 永不推进 ⇒ 发送窗口耗尽后整条链路停摆。
 *          判据：writePending + result **不是** PENDING 哨兵（完成已落）
 *          + 提交时刻超过 XNETWORK_WRITE_STALL_MS。收口语义与
 *          socketHandleEvent 的 Write 分支逐条一致（短写余量搬前部登记
 *          stash、瞬态失败整段 stash、链路死类置断开），但**绝不重发**
 *          （完成是内核真执行过的，重发会重复字节）。
 *         收口后把上下文（result/finishedBytes/bufferSize）清零：即使该
 *          完成事件只是**迟到**而非丢失，迟到的旧事件按 requested==0 走
 *          空操作，不会把余量搬第二遍。
 * @return true=已收口（调用方可继续推进写环）；false=无此状态。
 */
static bool xdevnet_recoverDroppedWriteEvent(XDeviceNetworkContext* priv)
{
    XDeviceNetworkContextPosix* p = P32(priv);
    int64_t res;
    size_t requested;
    uint64_t now;

    if (!p || !p->writePending || p->socket < 0)
        return false;
    res = p->writeContext.base.result;
    if (res == XNETWORK_IO_PENDING_RESULT)
        return false;   /* 真在飞（或提交丢失，交给 lost-submit 看门狗） */
    now = (uint64_t)XDateTime_currentMSecsSinceEpoch();
    if (p->writeArmTickMs == 0 || now < p->writeArmTickMs
        || (now - p->writeArmTickMs) <= XNETWORK_WRITE_STALL_MS)
        return false;
    requested = p->writeContext.base.bufferSize;
    if (requested > XNETWORK_WRITE_BUFFER_SIZE)
        requested = XNETWORK_WRITE_BUFFER_SIZE;
    p->writePending = false;
    if (res >= 0 && (size_t)res < requested) {
        /* 短写：未写出尾部搬到缓冲前部，由 stash 闸优先重发（保序、不丢）。 */
        size_t sent = (size_t)res;
        XMemmove(p->writeBuffer, p->writeBuffer + sent, requested - sent);
        p->writeStashLen = requested - sent;
    } else if (res < 0) {
        int err = (int)(-res);
        if (xdevnet_errnoIsTransient(err)) {
            /* 本次一字未写出（数据仍在 writeBuffer）：整段进 stash 重发。 */
            p->writeStashLen = requested;
        } else {
            xdevnet_recordSocketError(p, err);
#if defined(__linux__)
            if (XNetIoRingPosix_isLinkDeadErrno(err))
                p->base.m_connected = false;
#endif
        }
    }
    p->writeContext.base.result = 0;
    p->writeContext.base.finishedBytes = 0;
    p->writeContext.base.bufferSize = 0;
#if XDEVNET_IO_DEBUG
    fprintf(stderr, "[XDEVNET] dropped SEND event recovered: res=%lld "
            "req=%zu stash=%zu\n", (long long)res, requested,
            p->writeStashLen);
#endif
    return true;
}

/* =========================================================================
 * 私有数据管理
 * ========================================================================= */

XDeviceNetworkContext* XDeviceNetwork_createContext(void)
{
    XDeviceNetworkContextPosix* p = (XDeviceNetworkContextPosix*)XCalloc_System(1, sizeof(XDeviceNetworkContextPosix));
    XDEVNET_AND_TRACE("createContext: p=%p", (void*)p);
    if (!p) return NULL;

    p->socket = -1;
    p->base.m_base.m_fd = XFD_INVALID;
    p->autoRead = true;

    XHostAddress_init(&p->pendingPeerAddr);
    XHostAddress_setAddressSpecial(&p->pendingPeerAddr, XHostAddress_NullSpecial);

    return (XDeviceNetworkContext*)p;
}

void XDeviceNetwork_deleteContext(XDeviceNetworkContext* priv)
{
    if (!priv) return;
    XDeviceNetworkContextPosix* p = P32(priv);

    if (p->socket >= 0) {
        close(p->socket);
        p->socket = -1;
    }

    XClassDeinit(&p->pendingPeerAddr);
    XFree_System(p);
}

intptr_t XDeviceNetwork_socketDescriptor(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    return priv ? (intptr_t)P32(priv)->socket : -1;
}

/* =========================================================================
 * 非阻塞模式设置
 * ========================================================================= */

static bool setNonBlocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) >= 0;
}

/* =========================================================================
 * TCP_NODELAY（小帧请求/应答不得被 Nagle 扣住）
 * =========================================================================
 *
 * [B26 epoll-wake 2026-11-21 根修·设备层]
 *
 * 缺陷现象：XLink 客户端发出请求后，服务端的小帧应答「迟迟不到」，桌面上
 * 强制 epoll 引擎时稳定复现「客户端收不到 0x5A 回显应答」。
 *
 * 根因（strace 实测定死，非猜测）：
 *   23:59:12.947074 sendto(7, "<17B 应答帧>", 17, MSG_NOSIGNAL) = 17
 *              ← 服务端把应答交给内核（syscall 成功、字节已拷贝进发送缓冲）
 *   23:59:12.947828 epoll_ctl(3, EPOLL_CTL_ADD, 6, {EPOLLIN}) = 0
 *              ← 客户端 fd 以 EPOLLIN 入等待集（此时客户端 socket 里还没有数据）
 *   23:59:12.948263 epoll_wait(3, [], 64, 0) = 0   ← 连续约 500 次全空
 *   23:59:12.983943 recvfrom(6, ...) = -1 EAGAIN    ← 客户端 socket 确实还没有数据！
 *   23:59:12.984251 sendto(6, "<16B>", 16) = 16   ← 客户端自己发了一帧
 *   23:59:12.984804 epoll_wait(3, [{EPOLLIN, fd=6}], 64, 0) = 3  ← 数据一到立刻报 IN
 *   23:59:12.984926 recvfrom(6, "<17B 应答帧>", 8192, 0) = 17
 *
 * ⇒ 服务端那 17 字节在**发送队列里被扣了约 37ms** 才上网：服务端此前有
 *   未确认数据（上一帧），客户端的**延迟 ACK**（delayed ACK，Linux 最长
 *   ~40ms）迟迟不回 ⇒ 服务端 Nagle 规则不许再发新的小分段 ⇒ 应答滞留在
 *   本机发送队列；直到客户端自己发了一帧（顺带把 ACK 捎出去）才被放行。
 *   epoll 引擎在数据**真正到达**后 0.7ms 内就报了 EPOLLIN（实测 .984804），
 *   **没有丢任何唤醒**——丢的是「应答根本没到」，不是「到了没被报出来」。
 *
 * 对照实验（不改任何源码，LD_PRELOAD 强制所有已连接 TCP 套接字
 * TCP_NODELAY）：`XNET_FORCE_EPOLL=1 --test xlink` 由 824 通过/9 失败
 * 变为 **833 通过/0 失败**（含本次的 0x5A 断言与另外 8 条同源失败）。
 *
 * 修法（候选）：数据套接字（客户端 connect 侧 + 服务端 accept 侧）开
 * TCP_NODELAY。XLink / Modbus-TCP / HTTP / MQTT / 远端屏都是「小帧
 * 请求-应答」协议，Nagle 在这类协议上只会增加延迟、不增加吞吐。
 * 放在**设备层**（而非引擎层）是必须的：两个引擎共用同一条设备层路径，
 * 否则 TCP_NODELAY 会变成「只有 epoll 引擎生效」⇒ 缺陷跟着引擎漂。
 *
 * [2026-11-21 主线程收口：改为「默认关闭、按需开启」]
 *   本项原为**默认对所有平台开启**，但独立复核在真机上发现它会引入
 *   新回归：真机「下载完成 / 下载后文件逐字节一致 / 不存在文件的请求」
 *   三项在开启后 5 次采样里 4 次 FAIL（基线关闭时 0 次 FAIL）——插桩日志
 *   显示传输进行到 8192B 分块正常收发后**服务端会话被复位**，epoll 层无
 *   socket 错误（无 ECONNRESET/EPIPE/EOF）⇒ **未能定位到确切一行**。
 *   施工员自己的结论也是「在查清前不应在真机默认开 TCP_NODELAY」，
 *   而代码恰恰默认全平台开 ⇒ **代码与结论矛盾，按结论收口**：
 *   现改为**默认关闭**，需显式 `XNET_TCP_NODELAY=1` 才开启（保留
 *   `XNET_TCP_NODELAY_OFF=1` 作反向强制关闭，两开关对称供现场 A/B）。
 *   ⇒ 代价：真机上「0x5A 回显应答 + 推送同族 5 项」的 40ms 延迟 ACK
 *   症状**回到基线**（这是已知缺陷，非本处引入）；根修方向改为
 *   **XLink 帧读取容忍半包**（Nagle 关闭时一帧会被拆成多次 recv ⇒ 帧
 *   读取器若假设「一次 recv 得到完整帧」就会错帧/断链——这既是本条
 *   NODELAY 回归的可疑根因，也是不依赖 NODELAY 的正解）。
 *
 * A/B 开关：XNET_TCP_NODELAY=1 开启（默认关）；XNET_TCP_NODELAY_OFF=1
 * 强制关闭（现场对照用）。两个引擎共用本设备层路径 ⇒ 开关对 epoll /
 * io_uring 一致生效。
 */
static void applyTcpNoDelay(int fd) {
    int soType = 0;
    socklen_t typeLen = sizeof(soType);
    int on = 1;
    const char* enable;
    const char* off;
    if (fd < 0) return;
    /* 默认关闭（见上方收口说明）：只有显式 XNET_TCP_NODELAY=1 才开。 */
    enable = getenv("XNET_TCP_NODELAY");
    off = getenv("XNET_TCP_NODELAY_OFF");
    if (off && off[0] == '1') return;
    if (!enable || enable[0] != '1') return;
    /* 只对流式套接字生效（数据报套接字上 setsockopt 会返回 ENOPROTOOPT，
     * 忽略即可；此处先查类型以免留下无意义的失败调用）。 */
    if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &soType, &typeLen) != 0) return;
    if (soType != SOCK_STREAM) return;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
}

/* =========================================================================
 * 核心操作实现
 * ========================================================================= */

uint16_t XDeviceNetwork_socketBind(XFd xfd, const XHostAddress* address,
                              uint16_t port, bool reuseAddr, bool shareAddr,
                              XDeviceNetworkSocketType sockType)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    if (!priv || !address) return 0;
    XDeviceNetworkContextPosix* p = P32(priv);

    XDeviceNetwork_ensureInit();
    int af = (XHostAddress_protocol(address) == XHostAddress_IPv6Protocol) ? AF_INET6 : AF_INET;
    int type = (sockType == XDeviceNetwork_Tcp) ? SOCK_STREAM : SOCK_DGRAM;
    int proto = (sockType == XDeviceNetwork_Tcp) ? IPPROTO_TCP : IPPROTO_UDP;
    (void)shareAddr;

    p->socket = socket(af, type, proto);
    XDEVNET_AND_TRACE("bind: af=%d type=%d proto=%d socket=%d errno=%d",
                      af, type, proto, (int)p->socket,
                      p->socket < 0 ? errno : 0);
    if (p->socket < 0) return 0;

    /* [T-12] **新一代连接**（新建 socket）⇒ 代内状态清零：上一代记下的
     * 失败 errno 不得被当成本代的（同 Windows 的 xw32_resetConnState：
     * 「上一代的错误码会被当成本代的 ⇒ 框架按它映射出错误码时会把『对端
     * 正常关闭』误报成上一代的错误」）。 */
    p->lastError = 0;

    setNonBlocking(p->socket);

    if (reuseAddr) {
        int opt = 1;
        setsockopt(p->socket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    }

    struct sockaddr_storage addrStorage;
    int addrLen;
    addr2sa(address, port, &addrStorage, &addrLen);

    if (bind(p->socket, (struct sockaddr*)&addrStorage, addrLen) != 0) {
        XDEVNET_AND_TRACE("bind: bind() failed errno=%d", errno);
        close(p->socket);
        p->socket = -1;
        return 0;
    }

    uint16_t actualPort = 0;
    struct sockaddr_storage boundAddr;
    socklen_t boundAddrLen = sizeof(boundAddr);
    if (getsockname(p->socket, (struct sockaddr*)&boundAddr, &boundAddrLen) == 0) {
        if (boundAddr.ss_family == AF_INET6) {
            actualPort = ntohs(((struct sockaddr_in6*)&boundAddr)->sin6_port);
        } else {
            actualPort = ntohs(((struct sockaddr_in*)&boundAddr)->sin_port);
        }
    }

    p->base.m_connected = true;

    if (sockType == XDeviceNetwork_Udp) startAsyncRead(priv, true);
    XDEVNET_AND_TRACE("bind: ok port=%u", (unsigned)actualPort);
    return actualPort;
}

bool XDeviceNetwork_socketConnect(XFd xfd, const XString* hostName,
                             uint16_t port, XDeviceNetworkProtocol protocol,
                             XDeviceNetworkSocketType sockType)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    if (!priv || !hostName) return false;
    const char* hostStr = XString_toUtf8(hostName);
    if (!hostStr) return false;
    XDeviceNetworkContextPosix* p = P32(priv);

    XDeviceNetwork_ensureInit();
    struct addrinfo hints = { 0 }, * result = NULL;
    hints.ai_family = (protocol == XDeviceNetwork_IPv6) ? AF_INET6 :
                       (protocol == XDeviceNetwork_IPv4) ? AF_INET : AF_UNSPEC;
    hints.ai_socktype = (sockType == XDeviceNetwork_Tcp) ? SOCK_STREAM : SOCK_DGRAM;

    if (getaddrinfo(hostStr, NULL, &hints, &result) != 0) return false;

    struct addrinfo* ai = result;
    while (ai && ai->ai_family != hints.ai_family) ai = ai->ai_next;
    if (!ai) ai = result;

    int type = (sockType == XDeviceNetwork_Tcp) ? SOCK_STREAM : SOCK_DGRAM;
    int proto = (sockType == XDeviceNetwork_Tcp) ? IPPROTO_TCP : IPPROTO_UDP;

    p->socket = socket(ai->ai_family, type, proto);
    if (p->socket < 0) { freeaddrinfo(result); return false; }

    /* [T-12] **新一代连接**（新建 socket）⇒ 代内状态清零（上一代的失败
     * errno 不得被当成本代的，同 xw32_resetConnState）。 */
    p->lastError = 0;
    p->writeStashLen = 0; /* 旧链路的短写余量不得跨连接 */

    setNonBlocking(p->socket);
    /* [B26 epoll-wake 2026-11-21] 客户端数据套接字开 TCP_NODELAY：
     * 小帧请求不得被 Nagle 扣住（详见 applyTcpNoDelay 处的根修说明）。 */
    applyTcpNoDelay(p->socket);

    struct sockaddr_storage localAddr = { 0 };
    socklen_t localLen = (ai->ai_family == AF_INET6) ? sizeof(struct sockaddr_in6) : sizeof(struct sockaddr_in);
    ((struct sockaddr*)&localAddr)->sa_family = (sa_family_t)ai->ai_family;

    if (bind(p->socket, (struct sockaddr*)&localAddr, localLen) != 0) {
        close(p->socket); p->socket = -1; freeaddrinfo(result); return false;
    }

    struct sockaddr_storage destAddr;
    int destLen;
    XMemset(&destAddr, 0, sizeof(destAddr));
    if (ai->ai_family == AF_INET6) {
        struct sockaddr_in6* s6 = (struct sockaddr_in6*)&destAddr;
        s6->sin6_family = AF_INET6; s6->sin6_port = htons(port);
        XMemcpy(&s6->sin6_addr, &((struct sockaddr_in6*)ai->ai_addr)->sin6_addr, sizeof(struct in6_addr));
        destLen = sizeof(struct sockaddr_in6);
    } else {
        struct sockaddr_in* s4 = (struct sockaddr_in*)&destAddr;
        s4->sin_family = AF_INET; s4->sin_port = htons(port);
        s4->sin_addr = ((struct sockaddr_in*)ai->ai_addr)->sin_addr;
        destLen = sizeof(struct sockaddr_in);
    }
    freeaddrinfo(result);

    sa2addr(&destAddr, &p->pendingPeerAddr, &p->pendingPeerPort);
    p->pendingPeerPort = port;
    XMemcpy(&p->connectAddress, &destAddr, sizeof(destAddr));
    p->connectAddressLength = (socklen_t)destLen;

    if (sockType == XDeviceNetwork_Tcp) {

        /* [2026-10-26 物理断链(拔网线)不恢复·平台层根修]
         *
         * 拔网线是「链路层静默」断链：对端不发 FIN/RST，本机既无读完成
         * （对端无数据）也无写错误（数据进内核发送缓冲，未收到 RST 即无
         * EPIPE），socket 永远停在 ESTABLISHED ⇒ 平台层无任何事件可报
         * ⇒ 框架层的 disconnected 信号永不发出 ⇒ 自动重连永不启动。
         *
         * Windows 平台无此症状：其 TCP 栈在链路失效时由系统网卡状态变更
         * 驱动，立即让挂起的 WSARecv 失败并投递错误事件。本平台（POSIX）
         * 必须自行提供等价的「链路死亡探测」能力，否则上层协议
         * （Modbus/远程屏/NTP/HTTP）全部卡在假连接态。
         *
         * 修法：启用 SO_KEEPALIVE 并收紧探测参数，使内核在链路静默后
         * 主动探测失败并把挂起的读操作以 ETIMEDOUT 唤醒——平台层由此
         * 拿到「对端已死」的确证，走既有错误上报路径驱动框架重连。
         *   TCP_KEEPIDLE  10s  空闲多久后开始探测
         *   TCP_KEEPINTVL  3s  探测包间隔
         *   TCP_KEEPCNT    3   连续失败次数（≈19s 判定链路已死）
         *
         * TCP_USER_TIMEOUT：拔网线的另一形态——对端网卡下线但内核仍在
         * 跑，本机写操作**本地成功**（数据进发送缓冲）却永远收不到 ACK，
         * 此时 keepalive 探测同样收不到响应，TCP_USER_TIMEOUT 令内核在
         * 设定时限内拿不到 ACK 即以 ETIMEDOUT 终止连接（默认无限长＝
         * 永不断链）。两者互补覆盖「对端静默」与「对端消失」两种拔线
         * 形态；探测参数取较严者（keepalive 约 19s，user_timeout 15s）。
         *
         * 环境变量可调（供不同现场/板卡调参，0 或非法值表示不覆盖）：
         *   XNET_KEEPALIVE_IDLE / XNET_KEEPALIVE_INTVL / XNET_KEEPALIVE_CNT
         *   XNET_TCP_USER_TIMEOUT_MS
         * 置 XNET_KEEPALIVE_OFF=1 可整体关闭（退回旧行为，仅供 A/B 对照）。
         */
        if (!getenv("XNET_KEEPALIVE_OFF")) {
            int on = 1;
            int idle = 10, intvl = 3, cnt = 3;
            int userTimeoutMs = 15000;
            const char* eIdle = getenv("XNET_KEEPALIVE_IDLE");
            const char* eIntvl = getenv("XNET_KEEPALIVE_INTVL");
            const char* eCnt = getenv("XNET_KEEPALIVE_CNT");
            const char* eUserTimeout = getenv("XNET_TCP_USER_TIMEOUT_MS");
            if (eIdle && atoi(eIdle) > 0) idle = atoi(eIdle);
            if (eIntvl && atoi(eIntvl) > 0) intvl = atoi(eIntvl);
            if (eCnt && atoi(eCnt) > 0) cnt = atoi(eCnt);
            if (eUserTimeout && atoi(eUserTimeout) > 0)
                userTimeoutMs = atoi(eUserTimeout);
            setsockopt(p->socket, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
#ifdef TCP_KEEPIDLE
            setsockopt(p->socket, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
#endif
#ifdef TCP_KEEPINTVL
            setsockopt(p->socket, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
#endif
#ifdef TCP_KEEPCNT
            setsockopt(p->socket, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
#endif
#ifdef TCP_USER_TIMEOUT
            /* 本机写成功但对端 ACK 永不到 ⇒ 拔网线的静默形态。 */
            setsockopt(p->socket, IPPROTO_TCP, TCP_USER_TIMEOUT,
                       &userTimeoutMs, sizeof(userTimeoutMs));
#endif
        }

#ifdef __linux__
        /* [io_uring CONNECT 能力门 2026-10-16] 内核已拒绝过该操作时直接走
         * 同步回退，不再重复提交注定 -EINVAL 的 SQE。 */
        if (g_ioConnectBroken) {
            int ret = connect(p->socket, (struct sockaddr*)&p->connectAddress,
                              p->connectAddressLength);
            if (ret == 0 || errno == EINPROGRESS) {
                p->base.m_connected = true;
                p->connectPending = false;
                syncSocketEndpoints(priv);
                startAsyncRead(priv, false);
                return true;
            }
            close(p->socket); p->socket = -1;
            return false;
        }
        /* 发起 io_uring 异步连接（对标 Windows ConnectEx） */
        XMemset(&p->connectContext, 0, sizeof(p->connectContext));
        p->connectContext.base.type = XEventContextType_Type_Socket;
        p->connectContext.base.fd = priv->m_base.m_fd;
        p->connectContext.base.eventMask = XSocketActType_Connect;
        p->connectContext.base.result = XNETWORK_IO_PENDING_RESULT;
        p->connectContext.socket = XSocketDescriptor_fromIntptr(p->socket);

        XNetSqe* sqe = getSqe();
        if (sqe) {
            XMemset(sqe, 0, sizeof(*sqe));
            sqe->opcode = IORING_OP_CONNECT;
            sqe->fd = p->socket;
            sqe->addr = (uint64_t)(uintptr_t)&p->connectAddress;
            sqe->off = (uint32_t)p->connectAddressLength;
            sqe->user_data = (uint64_t)(uintptr_t)&p->connectContext.base;
            /* [2026-12-14] 提交未受理 ⇒ 不置 connectPending，落回下方同步
             * connect 回退（否则没有完成事件、connectPending 永挂）。 */
            if (submitSqe(1)) {
                p->connectPending = true;
                return true;
            }
        }
#endif
        /* 回退到同步 connect（非 io_uring 平台） */
        int ret = connect(p->socket, (struct sockaddr*)&p->connectAddress,
                          p->connectAddressLength);
        if (ret == 0 || errno == EINPROGRESS) {
            p->base.m_connected = true;
            p->connectPending = false;
            syncSocketEndpoints(priv);
            startAsyncRead(priv, false);
            return true;
        }
        close(p->socket); p->socket = -1;
        return false;
    }

    if (sockType == XDeviceNetwork_Udp) {
        /* Connect the UDP socket for real. This is what makes send()/recv()
         * usable without SENDTO/RECVMSG: the kernel routes every datagram to
         * the connected peer and silently drops datagrams from anyone else,
         * which is exactly the source filtering an NTP client needs. It also
         * keeps working on kernels older than 5.12, where IORING_OP_RECVMSG
         * (the only way to read the source address of an unconnected
         * datagram) is not available yet. */
        int ret = connect(p->socket, (struct sockaddr*)&p->connectAddress,
                          p->connectAddressLength);
        if (ret != 0 && errno != EINPROGRESS) {
            close(p->socket); p->socket = -1; return false;
        }
        p->base.m_connected = true;
        p->connectPending = false;
        syncSocketEndpoints(priv);
        startAsyncRead(priv, true);
        return true;
    }
    return true;
}

bool XDeviceNetwork_socketConnectLocal(XFd xfd, const XString* socketPath,
                                 XDeviceNetworkLocalStreamType streamType,
                                 int timeoutMs,
                                 XDeviceNetworkSocketType sockType)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    XDeviceNetworkContextPosix* p;
    const char* path;
    struct sockaddr_un address;
    size_t length;
    int fd;

    (void)timeoutMs;
    if (!priv || !socketPath || streamType != XDeviceNetwork_LocalStream_UnixSocket
        || sockType != XDeviceNetwork_Tcp) return false;
    path = XString_toUtf8(socketPath);
    if (!path || path[0] == '\0') return false;
    length = strlen(path);
    if (length >= sizeof(address.sun_path)) return false;

    p = P32(priv);
    XDeviceNetwork_socketDisconnect(xfd);
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;

    XMemset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    XMemcpy(address.sun_path, path, length + 1);
    if (connect(fd, (struct sockaddr*)&address, sizeof(address)) != 0) {
        close(fd);
        return false;
    }
    if (!setNonBlocking(fd)) {
        close(fd);
        return false;
    }

    p->socket = fd;
    /* [T-12] **新一代连接**（接管新 fd）⇒ 代内状态清零。 */
    p->lastError = 0;
    p->base.m_connected = true;
    p->connectPending = false;
    p->readPending = false;
    p->writePending = false;
    p->writeStashLen = 0; /* 旧 fd 的短写余量不得跨连接 */
    startAsyncRead(priv, false);
    return true;
}

void XDeviceNetwork_socketDisconnect(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    if (!priv) return;
    XDeviceNetworkContextPosix* p = P32(priv);

#ifdef __linux__
    if (p->readPending) {
        p->readContext.base.eventMask = 0;
        p->readContext.base.result = XNETWORK_IO_PENDING_RESULT;
        (void)cancelSqe(&p->readContext);
    }
    if (p->writePending) {
        p->writeContext.base.eventMask = 0;
        p->writeContext.base.result = XNETWORK_IO_PENDING_RESULT;
        (void)cancelSqe(&p->writeContext);
    }
    if (p->connectPending) {
        p->connectContext.base.eventMask = 0;
        p->connectContext.base.result = XNETWORK_IO_PENDING_RESULT;
        (void)cancelSqe(&p->connectContext);
    }
    /* 取消请求可能在 close 后才完成；先消费对应 CQE，再释放上下文，
       避免迟到 CQE 访问已释放的上下文或命中复用的 XFd 槽位。 */
    waitForCancel(&p->readContext, &p->readPending);
    waitForCancel(&p->writeContext, &p->writePending);
    waitForCancel(&p->connectContext, &p->connectPending);
#endif
    if (p->socket >= 0) {
        close(p->socket);
        p->socket = -1;
    }
    p->base.m_connected = false;
    p->connectPending = false;
    p->readPending = false;
    p->writePending = false;
    /* 链路作废：短写余量属于旧连接，不得渗入下一代连接（与 Windows
     * resetWriteSlots 清 stash 同口径）。 */
    p->writeStashLen = 0;
    p->readArmTickMs = 0;   /* 读提交看门狗随链路作废 */
    p->readRepostTickMs = 0; /* 完成事件重投限频随链路作废 */
    p->writeArmTickMs = 0;  /* 写提交看门狗随链路作废 */
}

/* 前置声明：socketRead 的驱动侧读链兜底复用 ContinueRead 的幂等看门狗
 * （定义在本文件后部；无应用回调、可安全重入）。 */
void XDeviceNetwork_socketContinueRead(XFd xfd, bool isUdp);

int64_t XDeviceNetwork_socketRead(XFd xfd, void* buf, int64_t len,
                             XDeviceNetworkSocketType sockType, void* ringBuffer)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    if (!priv || !buf || len <= 0) return -1;
    XDeviceNetworkContextPosix* p = P32(priv);
    if (p->socket < 0) return -1;

    /* [2026-12-13 评审 8 轮·读链驱动侧自愈] 应用每次取数本身就是「读链
     * 应该还有在飞 RECV」的证据。公共层 drain 的 ContinueRead 会被
     * sticky / drainPending / 在飞闸等条件跳过（门禁实测停摆现场
     * readPending=1、finishedBytes=0、读环空而会话静默判线），这里改由
     * 驱动自有入口直接跑同一份**幂等**逻辑：
     *   · 已有在飞读 ⇒ ContinueRead 内部完成事件丢失看门狗/0 字节复核；
     *   · 无在飞读且上下文无待搬批次（result 为 PENDING 哨兵、
     *     finishedBytes=0）且链路已连接 ⇒ 就地补挂一次异步读。
     * 判据保证不会双 RECV（readPending 即驱动器登记的在飞事实）。 */
    if (p->readPending) {
        XDeviceNetwork_socketContinueRead(xfd, sockType == XDeviceNetwork_Udp);
    } else if (p->base.m_connected && p->socket >= 0
               && p->readContext.base.result == XNETWORK_IO_PENDING_RESULT
               && p->readContext.base.finishedBytes == 0) {
        startAsyncRead(priv, sockType == XDeviceNetwork_Udp);
    }

    if (ringBuffer) {
        struct XRingBuffer* rb = (struct XRingBuffer*)ringBuffer;
        size_t available = XRingBuffer_available(rb);
        if (available > 0) {
            size_t toRead = (len < (int64_t)available) ? (size_t)len : available;
            return XRingBuffer_read(rb, buf, toRead);
        }
    }
    (void)sockType;
    return 0;
}

int64_t XDeviceNetwork_socketWrite(XFd xfd, const void* buf, int64_t len,
                              XDeviceNetworkSocketType sockType, const XHostAddress* destAddr,
                              uint16_t destPort, void* ringBuffer)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    if (!priv || !buf || len <= 0) return -1;
    XDeviceNetworkContextPosix* p = P32(priv);
    if (p->socket < 0) return -1;

    /* [2026-12-13 写提交丢失看门狗·fail-closed] 先检测「writePending 但内核
     * 无在途 SEND」的失联状态：识别即断链（不重发，见该函数说明）。 */
    (void)xdevnet_recoverLostWriteSubmit(priv);
    if (!p->base.m_connected)
        return -1;   /* 失联已判：不再受理新字节 */
    /* [2026-12-13 写完成事件丢失看门狗] SEND 完成已落上下文、事件却被调度
     * 层丢弃（CQ 队满）⇒ 先按完成语义收口（短写余量进 stash），否则本函数
     * 只会把新数据继续追加进写环、永不推进。 */
    (void)xdevnet_recoverDroppedWriteEvent(priv);

    /* [2026-12-13 短写余量根修] 余量（上一笔 SEND 未写出的尾部）是**最老**
     * 的待发字节，必须先于写环里的新数据。每轮先给驱动一次续发机会
     * （ContinueWrite/本函数都幂等；无余量时无副作用）；续发仍未成功时
     * 新字节绝不能直接提交——否则会越过旧数据上线（TCP 乱序 → 对端错帧）。 */
    if (!p->writePending && p->writeStashLen > 0)
        (void)xdevnet_flushWriteStash(priv);

    if (ringBuffer) {
        struct XRingBuffer* rb = (struct XRingBuffer*)ringBuffer;
        if (!p->writePending) {
            size_t pending = XRingBuffer_available(rb);
            if (pending > 0) {
                char tempBuf[XNETWORK_WRITE_BUFFER_SIZE];
                /* 先 peek 后 skip：只有 SEND 真正提交成功才把数据移出写环。
                 * 旧实现先 read 再 startAsyncWrite，遇 SQ 无空槽（提交失败）
                 * 时这段数据已离开写环且不在途 ⇒ 静默丢失。 */
                size_t toSend = XRingBuffer_peek(rb, tempBuf,
                                                 XNETWORK_WRITE_BUFFER_SIZE);
                if (toSend > 0) {
                    startAsyncWrite(priv, tempBuf, (int64_t)toSend, destAddr, destPort,
                                    sockType == XDeviceNetwork_Udp);
                    if (p->writePending)
                        (void)XRingBuffer_skip(rb, toSend);
                }
            }
        }
    }

    /* [2026-12-13 评审根修·不得插队] 老数据（stash 或写环里的积压）仍未
     * 进入在途 ⇒ 本次新数据只能排队/拒绝。旧实现会在环头提交失败后
     * fall-through 直接提交本次数据（或把它记成 stash），新数据因此可能
     * 先于旧数据上线——与 Windows 参考实现
     * XDeviceNetwork_win32.c:2618-2624「前面仍有未发出的字节 ⇒ 本次数据
     * 只能排队」相悖。无写环（数据报）时本次拒绝、由调用方重试，下一轮
     * 会先把余量续发出去（不再出现「首次失败后永久发不出」）。 */
    if (!p->writePending &&
        (p->writeStashLen > 0
         || (ringBuffer
             && XRingBuffer_available((struct XRingBuffer*)ringBuffer) > 0))) {
        if (ringBuffer)
            return (int64_t)XRingBuffer_write((struct XRingBuffer*)ringBuffer,
                                              buf, (size_t)len);
        return -1;
    }

    if (!p->writePending) {
        if (len > XNETWORK_WRITE_BUFFER_SIZE) {
            if (ringBuffer) {
                struct XRingBuffer* rb = (struct XRingBuffer*)ringBuffer;
                size_t accepted = XRingBuffer_write(rb, buf, (size_t)len);
                if (accepted > 0) {
                    char tempBuf[XNETWORK_WRITE_BUFFER_SIZE];
                    size_t toSend = XRingBuffer_peek(rb, tempBuf,
                                                     XNETWORK_WRITE_BUFFER_SIZE);
                    if (toSend > 0) {
                        startAsyncWrite(priv, tempBuf, (int64_t)toSend,
                                        destAddr, destPort, sockType == XDeviceNetwork_Udp);
                        if (p->writePending)
                            (void)XRingBuffer_skip(rb, toSend);
                    }
                }
                /* [2026-12-13 入环部分写根修] 只承认**真正进入写环**的字节
                 * 数（旧实现无条件 return len：环分配失败时余下字节既不在
                 * 环也不在途却被当成已受理 ⇒ 发送端静默丢字节、接收端错帧）。
                 * 调用方（XLinkSessionPrivate_txFlush）据返回值保留余量。 */
                return (int64_t)accepted;
            }
            len = XNETWORK_WRITE_BUFFER_SIZE;
        }
        startAsyncWrite(priv, buf, len, destAddr, destPort, sockType == XDeviceNetwork_Udp);
        if (!p->writePending) {
            /* SQ 无空槽（提交失败）：数据已被 startAsyncWriteCore 拷入
             * writeBuffer，登记为短写余量由下一轮优先续发；对外仍算
             * 「已受理」（所有权已转移到设备层），不会与调用方重发重复。 */
            p->writeStashLen = (size_t)len;
            /* [2026-12-13 评审根修·可观察口径] 提交失败 ⇒ 没有在途请求、
             * 也没有任何字节完成。startAsyncWriteCore 刚把
             * bufferSize/finishedBytes 置成本次请求长度；此处必须复位为 0，
             * 否则 WriteFinishedBytes 会把「已受理未发送」误报成「已完成」。 */
            p->writeContext.base.result = 0;
            p->writeContext.base.finishedBytes = 0;
        }
#if XDEVNET_IO_DEBUG
        XDEVNET_AND_TRACE("write: submitted len=%lld writePending=%d errno=%d",
                          (long long)len, (int)p->writePending,
                          p->writePending ? 0 : errno);
#endif
        return len;
    }

#if XDEVNET_IO_DEBUG
    XDEVNET_AND_TRACE("write: busy, queue len=%lld", (long long)len);
#endif
    if (ringBuffer) {
        struct XRingBuffer* rb = (struct XRingBuffer*)ringBuffer;
        return (int64_t)XRingBuffer_write(rb, buf, (size_t)len);
    }
    return -1;
}

bool XDeviceNetwork_socketHandleEvent(XFd xfd, void* event)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    if (!priv || !event) return false;
    XDeviceNetworkContextPosix* p = P32(priv);

    XEvent* e = (XEvent*)event;
    if (e->m_type != XEVENT_TYPE_SOCK_ACT) return false;

    XEventSockAct* sockAct = (XEventSockAct*)e;

#if XDEVNET_IO_DEBUG
    if (sockAct->actType & XSocketActType_Write)
        fprintf(stderr, "[XDEVNET] event W result=%lld finished=%zu\n",
                (long long)p->writeContext.base.result,
                p->writeContext.base.finishedBytes);
    else
        fprintf(stderr, "[XDEVNET] event R result=%lld finished=%zu\n",
                (long long)p->readContext.base.result,
                p->readContext.base.finishedBytes);
#endif
    if (sockAct->actType & XSocketActType_Read) {
        /* [2026-12-13 评审 6 轮·陈旧/重复读事件守卫] read 完成事件可能因
         * 调度层重投（读链停摆恢复）或排队延迟而**迟到**：此刻
         * startAsyncRead 已把这套上下文复位成 PENDING 哨兵（新 RECV 在飞），
         * 该事件没有任何待搬数据。绝不能按常规路径清在飞守卫——否则上层
         * 的 ContinueRead 会在守卫被误清的窗口里再挂一条 RECV，两条在飞
         * RECV 共享同一份 readContext/readBuffer ⇒ 垃圾完成（文档见
         * socketContinueRead 的「双 RECV 根修」）。直接吞掉即可：上层对
         * 零字节完成本就是「ContinueRead 幂等」路径。 */
        if (p->readContext.base.result == XNETWORK_IO_PENDING_RESULT) {
            /* [2026-12-13 评审 7 轮·陈旧事件不得被当 EOF] 公共层对「0 字节
             * 读事件」按对端 FIN 关设备（XAbstractSocket.c 的正常数据读取
             * else 分支）。陈旧/重复读事件到达时上下文已被 startAsyncRead
             * 复位为 PENDING（ReadFinishedBytes==0），若原样交给公共层就会被
             * 误判 FIN ⇒ 健康链路被关、会话随之复位（两端口同时「session
             * gone」）。这里把事件对象上的 Read 位摘掉：公共层不再按读事件
             * 处理，本在飞 RECV 的守卫保持不动。 */
            sockAct->actType = (XSocketActType)
                ((int)sockAct->actType & ~(int)XSocketActType_Read);
            return true;
        }
#if defined(__linux__)
        /* [test-only §5.8] 模拟「完成事件被调度层丢弃」：事件对公共层不可见
         * （摘掉 Read 位），设备层也不清在飞守卫/不搬数据。批次随后由应用
         * readData 路径（下一拍 pump）搬入读环；此后没有在飞 RECV，必须由
         * socketContinueRead 的计时看门狗重投事件恢复。 */
        if (xdevnet_testConsumeSwallowReadEventOnce()) {
            sockAct->actType = (XSocketActType)
                ((int)sockAct->actType & ~(int)XSocketActType_Read);
            return true;
        }
#endif
        p->readPending = false;
        /* [复审 P3 2026-11-21][T-12] 更新「最近一次失败」：
         *   · 读成功 / 读到 0 字节（对端 FIN）⇒ **不是错误** ⇒ 记 0；
         *   · 瞬态错误（EAGAIN/EWOULDBLOCK/EINTR/ENOMEM）⇒ 不是错误 ⇒ 记 0
         *     （**背压不进错误通道**，判据与写侧共用 xdevnet_errnoIsTransient）；
         *   · 真错误 ⇒ 记下 errno（框架据此映射成 NetworkError 等）。 */
        {
            int rerr = 0;
            if (p->readContext.base.result < 0 &&
                p->readContext.base.result != XNETWORK_IO_PENDING_RESULT)
                rerr = (int)(-p->readContext.base.result);
            if (xdevnet_errnoIsTransient(rerr))
                rerr = 0;
            p->lastError = rerr;
        }
        /* [2026-10-22 NTP 根修] RECVMSG 完成后收编来源地址长度：内核把
         * 实际来源长度回写进 msg_namelen（msg_name 为空=TCP RECV 臂，
         * 跳过）。platformGetLastDatagramSender 据此上报真实来源。 */
        if (p->fromMsgHdr.msg_name)
            p->fromAddrLen = p->fromMsgHdr.msg_namelen;
#if XDEVNET_IO_DEBUG
        fprintf(stderr, "[XDEVNET] READ done res=%lld autoRead=%d\n",
                (long long)p->readContext.base.result, (int)p->autoRead);
#endif
        /* [2026-10-16 假 EOF 复核] 昆仑通态 A33(5.2.9)实测: 新建连接上
         * 收到一条 result=0/finishedBytes=0 的读完成(0~350ms 内), 按_EOF
         * 处理即断链——Modbus 主站「连上即断线重连」循环, 而同机裸
         * socket 连接+闲置+收发全通(疑内核边缘事件语义, 与无 FAST_POLL
         * accept 僵死同族)。复核 MSG_PEEK: EAGAIN=连接活着(误报, 重挂
         * 读维持会话); pr==0=真 EOF(照旧断链); pr>0=有数据待读(重挂读
         * 把数据读进来)。 */
        if (p->readContext.base.result == 0 &&
            p->readContext.base.finishedBytes == 0 && p->socket >= 0) {
            /* [2026-10-16 connect 型 socket 同步读兜底] A33 5.2.9 内核对
             * outbound connect socket 的 io_uring RECV 恒完成 0 字节
             * (假 EOF), 但数据实际到达(MSG_PEEK pr>0 实证, 裸 recv 可读)。
             * 复核分类: pr>0=同步 recv 把数据读进 readBuffer 交付上层;
             * EAGAIN=活着无数据, 重挂读; pr==0=真对端 FIN, 照旧断链。 */
            int pr = (int)recv(p->socket, &p->peekByte, 1,
                               MSG_PEEK | MSG_DONTWAIT);
            if (pr > 0) {
                ssize_t n = recv(p->socket, p->readBuffer,
                                 XNETWORK_READ_BUFFER_SIZE, MSG_DONTWAIT);
                if (n > 0) {
                    /* 同步兜底读未捕获来源：失效上一报的来源记录，宁可
                       上报「不可知」也不误报旧来源。 */
                    p->fromAddrLen = 0;
                    p->readContext.base.result = (int64_t)n;
                    p->readContext.base.finishedBytes = (size_t)n;
                    return true;
                }
            }
            if (pr < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                if (!p->readPending) startAsyncRead(priv, false);
                return true;
            }
            /* pr==0(真 FIN)或 recv 其他错误: 照旧按断链走。 */
        }
        /* [2026-10-26 物理断链根修·平台层] 读完成若为「链路已死」类
         * 错误（errno 白名单，见 XNetIoRingPosix_isLinkDeadErrno）：
         * 置 m_connected=false，配合引擎层「链路死错误补 Connect 位」的
         * 映射，框架的 Connect 分支读到 false → 走既有断开路径
         * （disconnected 信号 → 上层自动重连）。此前此处不置位，错误被
         * 静默吞掉，设备状态恒为「已连接」，拔网线后永不恢复。
         * 白名单口径避免把 EAGAIN/EINTR/ENOMEM 等瞬态错误误判为断链。 */
        if (p->readContext.base.result < 0 &&
            p->readContext.base.result != XNETWORK_IO_PENDING_RESULT &&
            XNetIoRingPosix_isLinkDeadErrno((int)(-p->readContext.base.result))) {
            p->base.m_connected = false;
        }
        return p->readContext.base.finishedBytes > 0;
    }
    if (sockAct->actType & XSocketActType_Write) {
        /* [2026-12-13 评审 6 轮·陈旧写事件守卫] 写完成事件迟到/重复时，
         * startAsyncWriteCore 已把上下文复位成 PENDING 哨兵（新 SEND 在飞）
         * ⇒ 不得按常规路径清在飞守卫（否则会双 SEND 共享 writeContext/
         * writeBuffer）。直接吞掉；上层 ContinueWrite 幂等。 */
        if (p->writeContext.base.result == XNETWORK_IO_PENDING_RESULT) {
            /* 陈旧/重复写事件：摘掉 Write 位（公共层不再按写完成派发），
             * 新在飞 SEND 的守卫保持不动。 */
            sockAct->actType = (XSocketActType)
                ((int)sockAct->actType & ~(int)XSocketActType_Write);
            return true;
        }
        p->writePending = false;
        /* [T-12] 写侧失败记录开关：本次写失败时的 errno 由**唯一**一处
         * 落码（同步兜底失败时记兜底 errno，否则记异步完成的 errno），
         * 避免同一个失败被记成两个不同的码。 */
        bool writeErrRecorded = false;
        /* [2026-12-13 短写余量根修] 「提交长度」与「完成长度」是两个量：
         *   · `bufferSize` = 本次 SEND 提交时的请求长度（提交后不再改变）；
         *   · `finishedBytes` = 本次实际完成字节数——完成回调
         *     XNetIoRingPosix.c:349 已把它覆写成 res（=result）。
         * 旧实现拿 `finishedBytes` 当提交长度 ⇒ `sent == total` 恒成立 ⇒
         * 下面的「短写续传」分支永远不执行 ⇒ 部分完成的 SEND 尾部被静默
         * 丢弃 ⇒ TCP 流自此去同步：接收端在帧边界少若干字节，下一帧头在
         * 错误偏移出现 → 协议违例 → 会话复位（4MB 传输 ~800KB 停滞 /
         * 256KB demo「session gone」的 wire 侧根因）。
         * Windows 后端以 `slot->submittedLen` 计短写余量
         * （XDeviceNetwork_win32.c:1155-1162），此处与它同口径。 */
        size_t requested = p->writeContext.base.bufferSize;
        if (requested > XNETWORK_WRITE_BUFFER_SIZE)
            requested = XNETWORK_WRITE_BUFFER_SIZE;
        /* [2026-10-16 connect 型 socket 写同步兜底] A33 5.2.9 内核对
         * outbound connect socket 的 io_uring WRITEV 完成恒 res=-1——
         * 数据根本未发出(XDEVNET event W 实证), 上层却按入队长度认定
         * 已写, 请求全部石沉大海(Modbus 轮询超时/XUpgrade HTTP 超时)。
         * res<0 时同步 write() 补发(非阻塞小帧必全量; EAGAIN 重挂),
         * accept 型 socket 与正常内核不受影响(result>=0 走原路径)。
         * [2026-10-22 NTP 根修顺带] 定向数据报(writePending 提交时带
         * destAddr)同步兜底必须走 sendto——无连接 UDP 上 write() 恒
         * EDESTADDRREQ, 兜底自身即失败, 与主路径同族错置。 */
        {
            int64_t wres = p->writeContext.base.result;
            if (wres < 0 && wres != XNETWORK_IO_PENDING_RESULT &&
                p->socket >= 0 && requested > 0) {
                ssize_t n;
                do {
                    if (p->destAddrValid)
                        n = sendto(p->socket, p->writeBuffer, requested,
                                   MSG_NOSIGNAL,
                                   (const struct sockaddr*)&p->destAddr,
                                   p->destAddrLen);
                    else
                        /* 用 send+MSG_NOSIGNAL 而非 write()：对端已 RST 时
                         * write() 会触发 SIGPIPE（本进程未全局忽略）直接杀
                         * 进程；与 epoll 引擎的 send(MSG_NOSIGNAL) 同口径。 */
                        n = send(p->socket, p->writeBuffer, requested,
                                 MSG_NOSIGNAL);
                } while (n < 0 && errno == EINTR);
                if (n > 0) {
                    size_t actual = (size_t)n;
                    p->writeContext.base.result = (int64_t)actual;
                    p->writeContext.base.finishedBytes = actual;
                    if (actual < requested) {
                        /* 同步兜底本身也短写：未写出尾部搬到缓冲前部，
                         * 由续写路径优先重发（保序、不丢）。 */
                        XMemmove(p->writeBuffer, p->writeBuffer + actual,
                                 requested - actual);
                        p->writeStashLen = requested - actual;
                    }
                    return true;
                }
                if (n < 0 && errno == EAGAIN) {
                    /* [2026-10-22 NTP 根修顺带] 重挂保留原目的地址：
                     * 定向数据报按原 sockaddr 重提（SENDMSG）；普通写
                     * 走 NULL（纯 SEND）。
                     * [T-12] **背压不进错误通道**：EAGAIN/EWOULDBLOCK 是
                     * 「暂时写不出去」⇒ 不记 lastError（否则框架按它映射出
                     * TemporaryError，把真正的关闭原因顶掉）。
                     * 数据整段仍在 writeBuffer：重提；SQ 无空槽时登记为
                     * 短写余量、下一轮优先续发。 */
                    startAsyncWriteCore(priv, p->writeBuffer, (int64_t)requested,
                                        p->destAddrValid ? &p->destAddr : NULL,
                                        p->destAddrLen);
                    if (!p->writePending)
                        p->writeStashLen = requested;
                    /* 本次完成字节数为 0：复位可观察口径（startAsyncWriteCore
                     * 刚把新请求长度写进 finishedBytes）。 */
                    p->writeContext.base.result = 0;
                    p->writeContext.base.finishedBytes = 0;
                    return true;
                }
                /* 其他错误: 落到原路径(短写续传判 sent>0 不命中)。
                 * [T-12] 同步兜底也失败 ⇒ 记 errno（背压/瞬态由
                 * xdevnet_recordSocketError 统一排除）。 */
                if (n < 0) {
                    xdevnet_recordSocketError(p, errno);
                    writeErrRecorded = true;
                }
            }
        }
        /* [T-12] **写侧失败落码**（此前 POSIX 侧只记读侧 ⇒ 写侧致命错误
         * 完全不落码 ⇒ 框架读到的永远是 0 ⇒ 把「写失败」报成「对端已关闭」）：
         *   · 异步写完成 res<0 ⇒ 记 errno（res 已是 -errno 归一化码，
         *     见 XNetIoRingPosix 的 processOneCompletion / epoll 引擎归一）；
         *   · 成功路径（res>=0）**不更新** lastError；
         *   · 背压/瞬态（EAGAIN/EWOULDBLOCK/EINTR/ENOMEM）**不记**；
         *   · 已由同步兜底记过（writeErrRecorded）时不重复记。 */
        if (!writeErrRecorded) {
            int64_t wres = p->writeContext.base.result;
            if (wres < 0 && wres != XNETWORK_IO_PENDING_RESULT)
                xdevnet_recordSocketError(p, (int)(-wres));
        }
        /* [2026-10-03 互联测试指挥官修复归因] 短写续传: 非阻塞 SEND 部分
         * 完成时(res>0 且 <提交长度), 残余字节原被静默丢弃——TCP 流自此
         * 去同步, 接收端从半帧中段解析后续帧(真机 MCGS 资源档 tile 流实证:
         * 客户端镜像出现整体错位碎片+大面积黑洞, 见 build/xgui-remote-mcgs/
         * run_1003_174826/clt_view0.png; 桌面回环因 send 缓冲充裕几乎不出
         * 现短写, io_uring 用例既往全绿掩盖此缺陷)。此处对残余重提,
         * 语义=完全写完才叫完成。
         * [2026-12-13 复活] 旧判据 `sent < finishedBytes` 恒不成立（见上方
         * 「提交长度 vs 完成长度」注）⇒ 本分支是死代码。现按 `bufferSize`
         * 判短写，并把余量搬到缓冲前部登记为 stash：不在此处立即重提，
         * 避免 SQ 无空槽时 startAsyncWriteCore 失败导致余量被后续新数据
         * 覆盖；由 socketContinueWrite / socketWrite 的 stash 闸优先续发。 */
        {
            int64_t sent64 = p->writeContext.base.result;
            /* res==0 也按「本次一字未写出」处理：数据仍在 writeBuffer，
             * 交给 stash 下一轮重发，绝不因 0 完成把整段丢掉。 */
            if (sent64 >= 0 && (size_t)sent64 < requested) {
                size_t sent = (size_t)sent64;
                XMemmove(p->writeBuffer, p->writeBuffer + sent,
                         requested - sent);
                p->writeStashLen = requested - sent;
#if XDEVNET_IO_DEBUG
                fprintf(stderr, "[XDEVNET] short write sent=%zu/%zu stash=%zu\n",
                        sent, requested, p->writeStashLen);
#endif
            }
        }
        /* [2026-10-26 物理断链根修·平台层] 写完成若为「链路已死」类错误
         * （errno 白名单）：置 m_connected=false，配合引擎层「链路死错误
         * 补 Connect 位」的映射，框架 Connect 分支读到 false → 走既有
         * 断开路径（disconnected 信号 → 上层自动重连）。
         * 实证：拔网线场景写完成恒 result=-32(EPIPE)，而错误被静默吞掉，
         * 设备状态恒为「已连接」，拔线后永不恢复。
         * 白名单口径避免把 EAGAIN/EINTR/ENOMEM 等瞬态错误误判为断链。 */
        if (p->writeContext.base.result < 0 &&
            p->writeContext.base.result != XNETWORK_IO_PENDING_RESULT &&
            XNetIoRingPosix_isLinkDeadErrno((int)(-p->writeContext.base.result))) {
            p->base.m_connected = false;
        }
        return true;
    }
    if (sockAct->actType & XSocketActType_Connect) {
        p->connectPending = false;
        /* 检查连接是否真正成功 */
        int soError = 0;
        socklen_t soLen = sizeof(soError);
        getsockopt(p->socket, SOL_SOCKET, SO_ERROR, &soError, &soLen);
        /* [io_uring CONNECT 能力门 2026-10-16] cqe res<0 且 SO_ERROR==0 =
         * 内核拒绝操作(5.2.9 MCGS 内核 IORING_OP_CONNECT 恒 -EINVAL)——
         * connect() 从未发起, 原逻辑查 SO_ERROR=0 误判假成功。置全局门并
         * 就地回退裸 connect(非阻塞 EINPROGRESS 语义)。真实对端拒绝
         * (ECONNREFUSED 等)时 SO_ERROR 同值非 0, 仍走下方常规失败分支。
         * [2026-10-25 断线重连不恢复根修] 上面的「SO_ERROR==0 ⇒ 内核拒操
         * 作」判别式把两件事混为一谈：①epoll 引擎 epExecutePending 的
         * CONNECT 分支已用 getsockopt(SO_ERROR) 读走拒因(res=-err)，本处
         * 重读恒 0；②io_uring 真实拒连时拒因只随 CQE res 传达，SO_ERROR
         * 同样为 0。于是两引擎上「从站下线期间的正常 ECONNREFUSED」都被
         * 误判成内核拒操作 → g_ioConnectBroken=-1 全进程锁死，此后一律走
         * 同步 connect 兜底——其 EINPROGRESS 分支谎报 m_connected=true 且
         * 没有任何完成事件机制，拒绝后设备状态永久卡 Connecting、重连定
         * 时器已被消费不再重挂（桌面双引擎+安卓真机三方复现：杀从站 8s
         * 即楔死；对齐 Windows 语义：ConnectEx 失败就是普通连接失败，重试
         * 即可，绝不永久切换连接模式）。修=仅操作码级拒绝(EINVAL/ENOSYS/
         * EOPNOTSUPP/EPERM)才锁门回退，网络级失败(ioRes=-ECONNREFUSED 等)
         * 照常置 m_connected=false 交由上层重连。A33(5.2.9 io_uring
         * CONNECT 恒 -EINVAL) 的既有兜底语义不变。 */
        {
            int64_t ioRes = p->connectContext.base.result;
            if (ioRes < 0 && ioRes != XNETWORK_IO_PENDING_RESULT &&
                ioRes != -ECANCELED && ioRes != -ENOENT && soError == 0) {
                switch (ioRes) {
                case -EINVAL:
                case -ENOSYS:
                case -EOPNOTSUPP:
                case -EPERM: {
                    int ret;
                    g_ioConnectBroken = -1;
                    ret = connect(p->socket, (struct sockaddr*)&p->connectAddress,
                                  p->connectAddressLength);
                    if (ret == 0 || errno == EINPROGRESS) {
                        p->base.m_connected = true;
                        syncSocketEndpoints(priv);
                        /* first read started by XDeviceNetwork_socketContinueRead
                         * in event handler */
                    } else {
                        p->base.m_connected = false;
                    }
                    return true;
                }
                default:
                    /* 网络级失败：真实拒连（对端下线/端口未开/不可达），
                     * 走常规失败分支由上层自动重连。 */
                    p->base.m_connected = false;
                    return true;
                }
            }
        }
        if (soError == 0) {
            p->base.m_connected = true;
            syncSocketEndpoints(priv);
            /* first read started by XDeviceNetwork_socketContinueRead in event handler */
        } else {
            p->base.m_connected = false;
        }
        return true;
    }
    return false;
}

bool XDeviceNetwork_socketSetDescriptor(XFd deviceFd, intptr_t fd, int state, int openMode)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(deviceFd);
    if (!priv || fd < 0) return false;
    (void)openMode;
    XDeviceNetworkContextPosix* p = P32(priv);

    p->socket = (int)fd;
    /* [T-12] **新一代连接**（接管已有 fd）⇒ 代内状态清零（上一代的失败
     * errno 不得被当成本代的，同 xw32_resetConnState）。 */
    p->lastError = 0;
    p->writeStashLen = 0; /* 新连接不得继承上一代短写余量 */
    p->writePending = false;
    setNonBlocking(p->socket);
    /* [B26 epoll-wake 2026-11-21] 服务端 accept 侧的数据套接字同样开
     * TCP_NODELAY：应答帧不得被 Nagle + 对端延迟 ACK 扣住 ~40ms
     * （实测根因见 applyTcpNoDelay 处说明）。 */
    applyTcpNoDelay(p->socket);
    p->base.m_connected = (state == 3);
    if (p->base.m_connected) { p->autoRead = true; startAsyncRead(priv, false); }
    return true;
}

bool XDeviceNetwork_serverSetDescriptor(XFd deviceFd, intptr_t fd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(deviceFd);
    XDeviceNetworkContextPosix* p;

    if (!priv || fd < 0) return false;
    p = P32(priv);
    if (p->socket >= 0 || p->isServer) return false;

    p->socket = (int)fd;
    if (!setNonBlocking(p->socket)) {
        close(p->socket);
        p->socket = -1;
        return false;
    }

    /* [T-12] **新一代监听**（接管已有 fd）⇒ 代内状态清零。 */
    p->lastError = 0;
    p->isServer = true;
    p->base.m_connected = true;
    return true;
}

bool XDeviceNetwork_socketSetOption(XFd xfd, int option, const void* value)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    if (!priv || !value) return false;
    XDeviceNetworkContextPosix* p = P32(priv);
    if (p->socket < 0) return false;
    int* intVal = (int*)value;
    switch (option) {
    case 0: return setsockopt(p->socket, IPPROTO_TCP, TCP_NODELAY, intVal, sizeof(int)) == 0;
    case 1: return setsockopt(p->socket, SOL_SOCKET, SO_KEEPALIVE, intVal, sizeof(int)) == 0;
    case 2: return XDeviceNetwork_multicastOp((XDeviceNetworkSocketHandle)(intptr_t)p->socket, XMC_SetTtl, intVal) == 0;
    case 3: { bool enabled = (*intVal != 0); return XDeviceNetwork_multicastOp((XDeviceNetworkSocketHandle)(intptr_t)p->socket, XMC_SetLoop, &enabled) == 0; }
    case 4: return setsockopt(p->socket, IPPROTO_IP, IP_TOS, intVal, sizeof(int)) == 0;
    case 5: return setsockopt(p->socket, SOL_SOCKET, SO_SNDBUF, intVal, sizeof(int)) == 0;
    case 6: return setsockopt(p->socket, SOL_SOCKET, SO_RCVBUF, intVal, sizeof(int)) == 0;
    case 8: return setsockopt(p->socket, SOL_SOCKET, SO_BROADCAST, intVal, sizeof(int)) == 0;
    default: return false;
    }
}

void* XDeviceNetwork_socketGetOption(XFd xfd, int option)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    if (!priv) return NULL;
    XDeviceNetworkContextPosix* p = P32(priv);
    if (p->socket < 0) return NULL;
    static int result; socklen_t optLen = sizeof(int);
    switch (option) {
    case 0: if (getsockopt(p->socket, IPPROTO_TCP, TCP_NODELAY, &result, &optLen) == 0) return &result; break;
    case 1: if (getsockopt(p->socket, SOL_SOCKET, SO_KEEPALIVE, &result, &optLen) == 0) return &result; break;
    case 2: if (XDeviceNetwork_multicastOp((XDeviceNetworkSocketHandle)(intptr_t)p->socket, XMC_GetTtl, &result) == 0) return &result; break;
    case 3: { bool e = false; if (XDeviceNetwork_multicastOp((XDeviceNetworkSocketHandle)(intptr_t)p->socket, XMC_GetLoop, &e) == 0) { result = e ? 1 : 0; return &result; } break; }
    case 4: if (getsockopt(p->socket, IPPROTO_IP, IP_TOS, &result, &optLen) == 0) return &result; break;
    case 5: if (getsockopt(p->socket, SOL_SOCKET, SO_SNDBUF, &result, &optLen) == 0) return &result; break;
    case 6: if (getsockopt(p->socket, SOL_SOCKET, SO_RCVBUF, &result, &optLen) == 0) return &result; break;
    case 7: if (getsockopt(p->socket, SOL_SOCKET, SO_ERROR, &result, &optLen) == 0) return &result; break;
    case 8: if (getsockopt(p->socket, SOL_SOCKET, SO_BROADCAST, &result, &optLen) == 0) return &result; break;
    default: break;
    }
    return NULL;
}

void XDeviceNetwork_socketSetReadBufferSize(XFd xfd, int64_t size)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    if (!priv) return;
    XDeviceNetworkContextPosix* p = P32(priv);
    if (p->socket < 0 || size <= 0) return;
    int bufSize = (int)((size > INT_MAX) ? INT_MAX : size);
    setsockopt(p->socket, SOL_SOCKET, SO_RCVBUF, &bufSize, sizeof(bufSize));
}

/* =========================================================================
 * 异步读取状态
 * ========================================================================= */

const char* XDeviceNetwork_socketReadBuffer(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    return priv ? P32(priv)->readBuffer : NULL;
}

size_t XDeviceNetwork_socketReadFinishedBytes(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    return priv ? P32(priv)->readContext.base.finishedBytes : 0;
}

/**
 * @brief 内核待读字节数（对标 Qt 6.8 原生引擎 `nativeBytesAvailable`）。
 * @details 原文依据：`qnativesocketengine_unix.cpp:768-787`
 *          `qint64 QNativeSocketEnginePrivate::nativeBytesAvailable() const`
 *          —— `qt_safe_ioctl(socketDescriptor, FIONREAD, (char *)&nbytes)`
 *          成功则取 `nbytes`，返回 `available > 0 ? available : 0`
 *          （iOS/macOS 上 UDP 另有 `getsockopt(SO_NREAD)` 快路，语义等价，
 *          本框架直接走 FIONREAD 单一路径）。Qt 对 Unix 域套接字注明
 *          「gives shorter than true amounts」，故**不**把结果当精确值使用
 *          （本框架也仅用于 bytesAvailable 的下界报告）。
 * @note 与 Qt 同口径：只读、不改状态；ioctl 失败（未连接/已关闭/
 *       非套接字 fd/Android 上的 tty 与管道）按 0 处理并返回 false，
 *       由属性层转成「后端不支持」。
 * @param xfd 设备句柄。
 * @param value 输出字节数；NULL 时返回 false。
 * @return 查询成功（ioctl 返回 0）且结果已写出时 true。
 */
bool XDeviceNetwork_socketPendingReadBytes(XFd xfd, size_t* value)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    XDeviceNetworkContextPosix* p;
    int nbytes = 0;
    if (!priv || !value) return false;
    p = P32(priv);
    if (p->socket < 0) return false;
    if (ioctl(p->socket, FIONREAD, &nbytes) != 0) return false;
    *value = (nbytes > 0) ? (size_t)nbytes : (size_t)0;
    return true;
}

/**
 * @brief 取该套接字**本代连接最近一次失败**的原始 OS 错误码（POSIX errno）。
 * @details [2026-11-21] 框架层用它把平台错误翻译成 Qt 口径的
 *          `XAbstractSocket_SocketError`（Qt 在 POSIX 上对应
 *          `setErrorFromErrno()`）。
 * @note [W6 2026-11-21 复审订正][T-12 2026-11-21 订正] 本函数返回的是
 *       **按套接字记录的**码（`P32(priv)->lastError`），**不是**线程级的
 *       `errno` —— 旧注释写反了（本函数返回的就是 per-socket 字段）。
 *
 *       **语义（本代连接最近一次「失败」的 errno；没有失败过则 0）**：
 *       · 0 ⇒ 本代连接**没有失败过** ⇒ 框架据此判「对端正常关闭」
 *         （`XAbstractSocket_RemoteHostClosedError`）；
 *       · 非 0 ⇒ 本代连接最近一次失败的 errno，框架按它映射成
 *         `NetworkError` / `ConnectionRefusedError` / …。
 *
 *       **记录口径（与 Windows 后端同款）**：
 *       · **读侧**：读完成时更新 —— 读成功 / 读到 0 字节（对端 FIN）⇒ 记 0；
 *         真错误（ECONNRESET/ETIMEDOUT/…）⇒ 记 errno；
 *       · **写侧**：写完成失败时记 errno（EPIPE/ENETUNREACH/EDESTADDRREQ…）
 *         —— **T-12 补齐**：此前 POSIX 侧只记读侧 ⇒ 写侧致命错误完全不落码
 *         ⇒ 框架读到的永远是 0 ⇒ 把「写失败」报成「对端已关闭」；
 *         **写成功路径不更新**（不清 0，避免擦掉先前记录的失败原因）；
 *       · **背压不进错误通道**：`EAGAIN`/`EWOULDBLOCK`/`EINTR`/`ENOMEM` 是
 *         「暂时做不成」，**不记**（否则框架按它映射出 `TemporaryError`，
 *         把真正的关闭原因顶掉）；
 *       · **代内状态**：新一代连接（connect / bind / 接管 fd）时清零，
 *         上一代的错误码不得被当成本代的（同 Windows 的 `xw32_resetConnState`）。
 *
 *       **已知口径差异（未动，供上层判断）**：读侧仍按 POSIX 既有口径在
 *       **每次读完成时更新**（成功/EOF ⇒ 记 0）⇒ 若「写失败」之后又来一次
 *       **成功**读完成，写侧记下的码会被读侧的清零覆盖；「写失败 + 对端
 *       随后关闭」这类并发情形以最后一次读完成的口径为准。Windows 侧是
 *       「成功路径不更新」（最近一次失败一直留着）。本次按边界只补写侧
 *       记录，未改读侧既有口径。
 *
 * @note POSIX errno 空间小（EAGAIN=11…），与 Windows 的 WSA 码（≥10000）
 *       不同量级；框架层的映射函数按量级区分（见
 *       `XAbstractSocket.c` 的 `socketErrorFromPlatform`）。
 */
int XDeviceNetwork_socketLastError(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    if (!priv) return 0;
    return P32(priv)->lastError;
}

size_t XDeviceNetwork_socketWriteFinishedBytes(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    return priv ? P32(priv)->writeContext.base.finishedBytes : 0;
}

bool XDeviceNetwork_socketWritePending(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    /* [2026-12-13 评审根修·空闲谓词可见性] 短写余量（writeStashLen）同样是
     * 「仍有未发出的字节」：不把它算进 WritePending 时，stash 存在但无在途
     * 写的窗口里 socketWriteIdle/XAbstractSocket_flush/waitForBytesWritten/
     * VXDeviceNetwork_flush 都会误报空闲 ⇒ 半途断开/优雅 drain 会把尾部
     * 静默丢掉。语义与 Windows 后端把 stash 计入写空闲判定同口径。 */
    if (!priv) return false;
    return P32(priv)->writePending || P32(priv)->writeStashLen > 0;
}

/* [2026-12-13 诊断·读链停摆定位] 读侧在飞守卫 / 最近完成字节数 / 提交时刻。
 * 只读、无副作用；仅供 XLink 质量门禁与现场诊断取（测试侧以 extern 声明
 * 引用，Linux 专用诊断段使用）。定位口径：
 *   · readPending=1 & readFinished>0 ⇒ 完成已落上下文、事件未派发（重投看门狗域）
 *   · readPending=1 & readFinished=0 ⇒ 在飞 RECV（空闲/提交丢失）
 *   · readPending=0 & readFinished>0 ⇒ 公共层未搬（drain 路径被跳过）
 *   · readPending=0 & readFinished=0 ⇒ 无在飞读（未被重挂/链路已断） */
bool XDeviceNetwork_socketReadPendingDiag(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    if (!priv) return false;
    return P32(priv)->readPending;
}

size_t XDeviceNetwork_socketReadFinishedDiag(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    return priv ? P32(priv)->readContext.base.finishedBytes : 0;
}

uint64_t XDeviceNetwork_socketReadArmTickDiag(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    return priv ? P32(priv)->readArmTickMs : 0;
}

/* 读/写上下文原始结果（INT64_MIN=PENDING 哨兵）：判定「无完成」与「完成
 * 已落但事件未派发」的分界；FIONREAD/出向队列由调用方另取。 */
int64_t XDeviceNetwork_socketReadResultDiag(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    return priv ? P32(priv)->readContext.base.result
                : INT64_MIN;
}

int64_t XDeviceNetwork_socketWriteResultDiag(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    return priv ? P32(priv)->writeContext.base.result
                : INT64_MIN;
}

size_t XDeviceNetwork_socketWriteFinishedDiag(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    return priv ? P32(priv)->writeContext.base.finishedBytes : 0;
}

bool XDeviceNetwork_socketConnectedDiag(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    return priv ? P32(priv)->base.m_connected : false;
}

void XDeviceNetwork_socketContinueRead(XFd xfd, bool isUdp)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    if (!priv) return;
    XDeviceNetworkContextPosix* p = P32(priv);
    /* [2026-11-11 双 RECV 根修] 旧实现无条件清 readPending 再重挂：
     * 公共层 Qt 6.8 对齐（6fc0adb0）后 socketDrainEngineReadBuffer
     * **每批**都发 ContinueRead，且 readyRead/readData 恢复路径可能紧
     * 跟第二条 ⇒ 无条件清守卫后 startAsyncRead 的在飞闸（607 行）失效
     * ⇒ 同一 fd 两个在飞 RECV 共享单份 readContext ⇒ 垃圾完成
     * （result=IO_PENDING 哨兵被当真实结果投给公共层）⇒ 判链路死 ⇒
     * 客户端「登录成功↔断开」循环（板端实测 28 次后进程消失）。
     * 语义对照：写侧 ContinueWrite 一直有 `if (p->writePending) return`
     * 在飞守卫，读侧正是同款遗漏。
     * 正确语义：readPending=true = 已有一个在飞 RECV——它就是"重挂
     * 的读"，数据到来时会完成并重新走 drain ⇒ ContinueRead 幂等，
     * 什么都不做。正常路径（完成处理器 1269 行已清 readPending）不受
     * 影响。 */
    if (p->readPending) {
        /* [2026-12-13 评审 5 轮·读链停摆根修] 读完成**已经落进本上下文**
         * （result 不再是 PENDING 哨兵）但设备层没收到事件：调度层对
         * 「m_bytes==0 + Read + NativeIO + socket」的完成做 0 字节裁决，
         * 负 errno 的读完成（io_uring 快轮询下 RECV 可能以 -EAGAIN 完成；
         * 链路死类错误同理）m_osFd 恒 <=0 ⇒ 被**直接丢弃、不投递事件**
         * （XAbstractNetIoRing.c 的 `if (entry->m_osFd <= 0) return`）。
         * 后果：socketHandleEvent 永不执行、readPending 永挂，此后所有
         * ContinueRead 都被在飞闸挡回 => 读链永久停摆（门禁实测 rx 停在
         * 最初几帧、tx 全受理、protoErr=0）。
         * 处理：瞬时负错误（EAGAIN/EWOULDBLOCK/EINTR/ENOMEM）⇒ 清陈旧
         * 守卫并重挂读；链路死类错误 ⇒ 置 m_connected=false 并主动投一条
         * Connect 完成，把断开交给框架既有路径；正完成（finishedBytes>0）
         * 的事件可能仍在投递队列里，绝不清守卫（避免双 RECV）。 */
        int64_t r = p->readContext.base.result;
        if (r != XNETWORK_IO_PENDING_RESULT) {
            if (r < 0) {
                int err = (int)(-r);
                bool linkDead = false;
#if defined(__linux__)
                linkDead = XNetIoRingPosix_isLinkDeadErrno(err);
#endif
                if (linkDead) {
                    XAbstractNetIoRing* ring = XAbstractNetIoRing_global();
                    p->base.m_connected = false;
                    p->readPending = false;
                    if (ring) {
                        XAbstractNetIoRing_CQEntry e;
                        XMemset(&e, 0, sizeof(e));
                        e.m_fd = priv->m_base.m_fd;
                        e.m_fdType = XFd_type(priv->m_base.m_fd);
                        e.m_events = XSocketActType_Connect;
                        e.m_sourceType = XAbstractNetIoRing_Source_NativeIO;
                        e.m_osFd = p->socket;
                        (void)XAbstractNetIoRing_pushCompletion(ring, &e);
                    }
                    return;
                }
                if (!xdevnet_errnoIsTransient(err))
                    return;   /* 其它错误：交给会话静默判线收口 */
            } else if (p->readContext.base.finishedBytes > 0) {
                /* 正完成的事件可能仍在投递队列，免双 RECV；但若超过
                 * XNETWORK_READ_STALL_MS 仍未派发，就是调度层把完成事件丢了：
                 * XAbstractNetIoRing_pushCompletion 在 CQ 队列（容量
                 * XNETIORING_CQ_CAPACITY=128）满时返回 false 且**丢弃**
                 * （XLockFreeQueue.c:190-193），processOneCompletion 不检查
                 * 返回值 ⇒ 上下文已写好 result/finishedBytes，事件却永不
                 * 到达 ⇒ 本守卫永挂 + socketDrainFinish 探到 finishedBytes
                 * 未清零而置 sticky ⇒ readData 路径的搬运也被关掉 ⇒ 读链
                 * 永久停摆（门禁实测 rx 停在最初几帧、tx 全受理、protoErr=0）。
                 * 重投一条 Read 完成事件（限频 1s）：调度层按 SockAct 派发，
                 * socketHandleEvent 先清在飞守卫，再由公共层按当前上下文搬这
                 * 批数据（已搬过的由 drainDone 防重；本条不经过
                 * processOneCompletion，不会二次写 result）。 */
                uint64_t now = (uint64_t)XDateTime_currentMSecsSinceEpoch();
                if (p->readArmTickMs != 0 && now >= p->readArmTickMs
                    && (now - p->readArmTickMs) > XNETWORK_READ_STALL_MS
                    && (p->readRepostTickMs == 0
                        || (now >= p->readRepostTickMs
                            && now - p->readRepostTickMs >= 1000u))) {
                    XAbstractNetIoRing* ring = XAbstractNetIoRing_global();
                    if (ring) {
                        XAbstractNetIoRing_CQEntry e;
                        XMemset(&e, 0, sizeof(e));
                        e.m_fd = priv->m_base.m_fd;
                        e.m_fdType = XFd_type(priv->m_base.m_fd);
                        e.m_bytes =
                            (uint32_t)p->readContext.base.finishedBytes;
                        e.m_events = XSocketActType_Read;
                        e.m_sourceType = XAbstractNetIoRing_Source_NativeIO;
                        e.m_osFd = p->socket;
                        if (XAbstractNetIoRing_pushCompletion(ring, &e))
                            p->readRepostTickMs = now;
                    }
                }
                return;
            } else {
                /* [2026-12-13 评审 6 轮·0 字节假 EOF] r==0 有两种来源：
                 *   · 真对端 FIN（调度层 PEEK 判 0 后投 SockClose）；
                 *   · 「0 字节假 EOF」（PEEK 判非 FIN 后调度层**丢弃**事件，
                 *     设备层只看到 result=0/守卫在飞；A33 等内核/快轮询下
                 *     已知会偶发）。后者若也保持守卫，读链同样永久停摆。
                 * 用 MSG_PEEK 复核（与调度层同一判据）：pr==0 真 FIN ⇒ 保持
                 * 守卫；pr>0（有数据）或 EAGAIN（活着暂无数据）⇒ 假 EOF，
                 * 清陈旧守卫重挂读；其它错误交给判线。 */
                int pr = (int)recv(p->socket, &p->peekByte, 1,
                                   MSG_PEEK | MSG_DONTWAIT);
                if (pr == 0)
                    return;       /* 真 FIN：SockClose/静默判线收口 */
                if (pr < 0 && !(errno == EAGAIN || errno == EWOULDBLOCK))
                    return;       /* 其它错误：交给判线 */
                p->readPending = false;   /* 假 EOF：陈旧守卫 */
            }
            p->readPending = false;   /* 瞬时负错误：陈旧守卫 */
        } else {
            /* [2026-12-13 评审 6 轮·提交丢失看门狗] result 仍是 PENDING 哨兵
             * 通常表示「真在飞」。但 ioSubmitEntries 在 io_uring_enter 短提交时
             * 会回滚 SQ tail（未真正入内核），而 startAsyncRead 已无条件把
             * readPending 置 true ⇒ 永远不会有完成事件、readPending 永挂
             * （门禁实测 rx 停在最初几帧、tx 全受理、protoErr=0、session alive）。
             * 判据：在飞超过 XNETWORK_READ_STALL_MS 且内核**已有待读数据**
             * （FIONREAD>0）仍未完成 ⇒ 提交已丢（真在飞的 RECV 有数据时微秒级
             * 必完成）；清陈旧守卫并重挂。FIONREAD==0 时不动作（真空闲读）。
             * 不用 processReady 强排 CQ：与调度层/会话 pump 重入，实测会扰动
             * 同进程的 publish 链路（§N 订阅用例）。 */
            uint64_t now = (uint64_t)XDateTime_currentMSecsSinceEpoch();
            size_t pendingBytes = 0;
            if (p->readArmTickMs != 0 && now >= p->readArmTickMs
                && (now - p->readArmTickMs) > XNETWORK_READ_STALL_MS
                && XDeviceNetwork_socketPendingReadBytes(xfd, &pendingBytes)
                && pendingBytes > 0) {
                p->readPending = false;   /* 提交丢失：陈旧守卫 */
            } else {
                return;                   /* 真在飞 / 空闲等待 */
            }
        }
    }
    if (p->autoRead && p->base.m_connected) startAsyncRead(priv, isUdp);
}

void XDeviceNetwork_socketContinueWrite(XFd xfd, XRingBuffer* ringBuffer, bool isUdp)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    if (!priv || !ringBuffer) return;
    XDeviceNetworkContextPosix* p = P32(priv);
    if (!p) return;
    /* [2026-12-13 写提交丢失看门狗·fail-closed] 完成事件缺失/writePending
     * 永挂时，ContinueWrite 是唯一还会被事件驱动的入口：识别失联即断链
     * （不重发）。 */
    (void)xdevnet_recoverLostWriteSubmit(priv);
    if (!p->base.m_connected)
        return;
    /* [2026-12-13 写完成事件丢失看门狗] 完成已落上下文但事件被 CQ 队满丢弃：
     * 按完成语义收口（短写余量进 stash），后面的续写才不会被在飞闸挡回。 */
    (void)xdevnet_recoverDroppedWriteEvent(priv);
    if (p->writePending || p->socket < 0)
        return;
    /* [2026-12-13 短写余量根修] 余量（上一笔 SEND 未写出的尾部）优先于
     * 写环里的新数据续发。余量未续发出去（SQ 无空槽）时直接返回：此时
     * 绝不能从写环取新数据写进 writeBuffer（会覆盖余量 ⇒ 乱序/丢字节）。 */
    if (p->writeStashLen > 0) {
        (void)xdevnet_flushWriteStash(priv);
        return;
    }
    struct XRingBuffer* rb = (struct XRingBuffer*)ringBuffer;
    size_t pending = XRingBuffer_available(rb);
    if (pending == 0) return;
    size_t chunk = pending;
    if (chunk > XNETWORK_WRITE_BUFFER_SIZE) chunk = XNETWORK_WRITE_BUFFER_SIZE;
    char tempBuf[XNETWORK_WRITE_BUFFER_SIZE];
    /* 先 peek 后 skip：只有 SEND 真正提交成功才把数据移出写环（旧实现
     * 先 read 再 startAsyncWrite，SQ 无空槽时数据静默丢失）。 */
    size_t got = XRingBuffer_peek(rb, tempBuf, chunk);
    if (got > 0) {
        /* [2026-10-22 NTP 根修顺带] 续写目的与 VXDeviceNetwork_write 同源
         * （m_hasPeerAddress ? peer : NULL）——旧代码丢 dest，无连接 UDP
         * 挂起残余重提时退化为无目标 SEND，恒 EDESTADDRREQ。 */
        const XHostAddress* dest = NULL;
        uint16_t destPort = 0;
        if (isUdp && priv->m_hasPeerAddress) {
            dest = &priv->m_peerAddress;
            destPort = priv->m_peerPort;
        }
        startAsyncWrite(priv, tempBuf, (int64_t)got, dest, destPort, isUdp);
        if (p->writePending)
            (void)XRingBuffer_skip(rb, got);
    }
}

/* =========================================================================
 * 异步 Accept（公开 API：启动首次异步接受）
 * ========================================================================= */

bool XDeviceNetwork_serverAccept(XFd xfd)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    XDeviceNetworkContextPosix* p = P32(priv);
    if (!p || p->socket < 0) return false;
    if (p->acceptPending) return true;

#ifdef __linux__
    XMemset(&p->acceptContext, 0, sizeof(p->acceptContext));
    p->acceptContext.base.type = XEventContextType_Type_Socket;
    p->acceptContext.base.fd = priv->m_base.m_fd;
    p->acceptContext.base.eventMask = XSocketActType_Accept;
    p->acceptContext.base.result = XNETWORK_IO_PENDING_RESULT;
    p->acceptContext.socket = XSocketDescriptor_fromIntptr(p->socket);

    XNetSqe* sqe = getSqe();
    if (!sqe) return false;

    XMemset(sqe, 0, sizeof(*sqe));
    sqe->opcode = IORING_OP_ACCEPT;
    sqe->fd = p->socket;
    sqe->addr = (uint64_t)(uintptr_t)NULL;  /* 不需要存储地址，通过 getsockname 获取 */
    sqe->off = 0;
    sqe->user_data = (uint64_t)(uintptr_t)&p->acceptContext.base;

    /* [2026-12-14] 提交未受理 ⇒ 不置 acceptPending，调用方下次再挂。 */
    if (!submitSqe(1))
        return false;
    p->acceptPending = true;
    return true;
#else
    /* 非 io_uring 平台：同步 accept */
    struct sockaddr_storage addr;
    socklen_t addrLen = sizeof(addr);
    p->acceptSocket = accept(p->socket, (struct sockaddr*)&addr, &addrLen);
    p->acceptPending = true;
    return p->acceptSocket >= 0;
#endif
}

/* =========================================================================
 * TCP 服务器
 * ========================================================================= */

XDeviceNetworkServerHandle XDeviceNetwork_serverCreate(XFd deviceFd, const XHostAddress* addr,
                                     uint16_t port, int backlog, bool reuseAddr)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(deviceFd);
    if (!priv || !addr) return -1;
    int af = (XHostAddress_protocol(addr) == XHostAddress_IPv6Protocol) ? AF_INET6 : AF_INET;
    int fd = socket(af, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    setNonBlocking(fd);

    if (reuseAddr) {
        int opt = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    }

    if (af == AF_INET6) {
        int ipv6only = 0;
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &ipv6only, sizeof(ipv6only));
    }

    struct sockaddr_storage ss;
    int ssLen;
    addr2sa(addr, port, &ss, &ssLen);

    if (bind(fd, (struct sockaddr*)&ss, ssLen) != 0) {
        close(fd); return -1;
    }
    if (listen(fd, backlog) != 0) {
        close(fd); return -1;
    }

    /* 设置服务器套接字 */
    P32(priv)->socket = fd;
    P32(priv)->isServer = true;
    P32(priv)->base.m_connected = true;

    return (XDeviceNetworkServerHandle)(intptr_t)fd;
}

void XDeviceNetwork_serverClose(XFd xfd, XDeviceNetworkServerHandle server)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    XDeviceNetworkContextPosix* p = P32(priv);
    int fd = (int)server;
    if (fd < 0) return;
    if (p && p->acceptPending) {
#ifdef __linux__
        p->acceptContext.base.eventMask = 0;
        p->acceptContext.base.result = XNETWORK_IO_PENDING_RESULT;
        (void)cancelSqe(&p->acceptContext);
        waitForCancel(&p->acceptContext, &p->acceptPending);
#else
        p->acceptPending = false;
#endif
    }
    if (p && p->socket == fd) {
        close(p->socket);
        p->socket = -1;
        p->base.m_connected = false;
    } else {
        close(fd);
    }
}

uint16_t XDeviceNetwork_serverPort(XDeviceNetworkServerHandle server)
{
    int fd = (int)server;
    if (fd < 0) return 0;
    struct sockaddr_storage address;
    socklen_t length = sizeof(address);
    if (getsockname(fd, (struct sockaddr*)&address, &length) != 0) return 0;
    if (address.ss_family == AF_INET6)
        return ntohs(((struct sockaddr_in6*)&address)->sin6_port);
    return ntohs(((struct sockaddr_in*)&address)->sin_port);
}

XDeviceNetworkSocketHandle XDeviceNetwork_serverGetAcceptedSocket(XFd xfd, XHostAddress* clientAddr, uint16_t* clientPort)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    XDeviceNetworkContextPosix* p = P32(priv);
    if (!p || !p->acceptPending) return -1;

    int acceptedFd = (int)p->acceptContext.base.result;
    p->acceptContext.base.result = -1;
    p->acceptPending = false;

    if (acceptedFd >= 0 && clientAddr) {
        struct sockaddr_storage addr;
        socklen_t addrLen = sizeof(addr);
        if (getpeername(acceptedFd, (struct sockaddr*)&addr, &addrLen) == 0) {
            sa2addr(&addr, clientAddr, clientPort);
        }
    }

    return (XDeviceNetworkSocketHandle)acceptedFd;
}

/* =========================================================================
 * 网络接口
 * ========================================================================= */

/* =========================================================================
 * 网络接口枚举 - 内部迭代器状态
 * ========================================================================= */
static struct ifaddrs* g_ifaddrsList = NULL;
static struct ifaddrs* g_ifaddrsCurrent = NULL;
static char g_ifaddrsCurrentName[IFNAMSIZ] = "";
#define XNETWORK_MAX_ENUM_INTERFACES 64u
static char g_ifaddrsSeen[XNETWORK_MAX_ENUM_INTERFACES][IFNAMSIZ];
static size_t g_ifaddrsSeenCount = 0;

static bool xnetwork_ifaddr_seen(const char* name)
{
    size_t i;
    if (!name) return true;
    for (i = 0; i < g_ifaddrsSeenCount; ++i)
        if (strcmp(g_ifaddrsSeen[i], name) == 0) return true;
    return false;
}

XDeviceNetworkInterfaceIterator XDeviceNetwork_enumInterfacesBegin(void)
{
    if (g_ifaddrsList) {
        freeifaddrs(g_ifaddrsList);
        g_ifaddrsList = NULL;
        g_ifaddrsCurrent = NULL;
        g_ifaddrsCurrentName[0] = '\0';
        g_ifaddrsSeenCount = 0;
    }

    if (getifaddrs(&g_ifaddrsList) != 0) return NULL;
    g_ifaddrsCurrent = g_ifaddrsList;
    g_ifaddrsCurrentName[0] = '\0';
    g_ifaddrsSeenCount = 0;
    return (XDeviceNetworkInterfaceIterator)1; /* 非空标记 */
}

struct XNetworkInterface* XDeviceNetwork_enumInterfacesNext(XDeviceNetworkInterfaceIterator iter)
{
    (void)iter;
    if (!g_ifaddrsList) return NULL;

    /* 跳过重复的接口名称，每个接口只创建一个 XNetworkInterface */
    while (g_ifaddrsCurrent) {
        if (!xnetwork_ifaddr_seen(g_ifaddrsCurrent->ifa_name)) {
            strncpy(g_ifaddrsCurrentName, g_ifaddrsCurrent->ifa_name, IFNAMSIZ - 1);
            g_ifaddrsCurrentName[IFNAMSIZ - 1] = '\0';
            if (g_ifaddrsSeenCount < XNETWORK_MAX_ENUM_INTERFACES) {
                strncpy(g_ifaddrsSeen[g_ifaddrsSeenCount], g_ifaddrsCurrentName,
                        IFNAMSIZ - 1);
                g_ifaddrsSeen[g_ifaddrsSeenCount][IFNAMSIZ - 1] = '\0';
                ++g_ifaddrsSeenCount;
            }
            break;
        }
        g_ifaddrsCurrent = g_ifaddrsCurrent->ifa_next;
    }
    if (!g_ifaddrsCurrent) return NULL;

    /* 创建 XNetworkInterface 对象 */
    XNetworkInterface* iface = XNetworkInterface_create();
    if (!iface) return NULL;

    /* 名称 */
    if (iface->m_name)
        XString_assign_utf8(iface->m_name, g_ifaddrsCurrent->ifa_name);
    else
        iface->m_name = XString_create_utf8(g_ifaddrsCurrent->ifa_name);

    /* 接口索引 */
    iface->m_index = if_nametoindex(g_ifaddrsCurrent->ifa_name);

    /* 标志 */
    iface->m_flags = 0;
    if (g_ifaddrsCurrent->ifa_flags & IFF_UP)
        iface->m_flags |= XNetworkInterface_IsUp;
    if (g_ifaddrsCurrent->ifa_flags & IFF_RUNNING)
        iface->m_flags |= XNetworkInterface_IsRunning;
    if (g_ifaddrsCurrent->ifa_flags & IFF_LOOPBACK)
        iface->m_flags |= XNetworkInterface_IsLoopBack;
    if (g_ifaddrsCurrent->ifa_flags & IFF_BROADCAST)
        iface->m_flags |= XNetworkInterface_CanBroadcast;
    if (g_ifaddrsCurrent->ifa_flags & IFF_MULTICAST)
        iface->m_flags |= XNetworkInterface_CanMulticast;

    /* 类型 */
    if (g_ifaddrsCurrent->ifa_flags & IFF_LOOPBACK)
        iface->m_type = XNetworkInterface_Loopback;
    else if (g_ifaddrsCurrent->ifa_flags & IFF_POINTOPOINT)
        iface->m_type = XNetworkInterface_Ppp;
    else
        iface->m_type = XNetworkInterface_Ethernet;

    /* 硬件地址 (MAC) - 通过 ioctl SIOCGIFHWADDR 获取 */
    {
        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd >= 0) {
            struct ifreq ifr;
            XMemset(&ifr, 0, sizeof(ifr));
            strncpy(ifr.ifr_name, g_ifaddrsCurrent->ifa_name, IFNAMSIZ - 1);
            if (ioctl(fd, SIOCGIFHWADDR, &ifr) == 0) {
                unsigned char* mac = (unsigned char*)ifr.ifr_hwaddr.sa_data;
                if (mac[0] || mac[1] || mac[2] || mac[3] || mac[4] || mac[5]) {
                    char macStr[64];
                    snprintf(macStr, sizeof(macStr),
                             "%02X:%02X:%02X:%02X:%02X:%02X",
                             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
                    if (iface->m_hardwareAddress)
                        XString_assign_utf8(iface->m_hardwareAddress, macStr);
                    else
                        iface->m_hardwareAddress = XString_create_utf8(macStr);
                }
            }
            close(fd);
        }
#if defined(__ANDROID__)
        /* [MAC 2026-10-25][下沉 2026-10-29] 安卓应用域读不了
         * /sys/class/net，SIOCGIFHWADDR 在 SELinux enforcing 下恒失败
         * （真机实证 Permission denied），上面这段取不到任何值。兜底
         * 实现在平台层（XDeviceNetwork_android.c，Java 桥取系统认可的
         * MAC），共享驱动只保留调用点——与 applyInterfaceConfig 同款
         * 分层写法。 */
        if (!iface->m_hardwareAddress) {
            char macText[32];
            if (XAndroidNetwork_fillInterfaceMac(macText,
                                                 (int)sizeof(macText))) {
                iface->m_hardwareAddress = XString_create_utf8(macText);
            }
        }
#endif
    }

    /* MTU - 通过 ioctl SIOCGIFMTU 获取 */
    {
        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd >= 0) {
            struct ifreq ifr;
            XMemset(&ifr, 0, sizeof(ifr));
            strncpy(ifr.ifr_name, g_ifaddrsCurrent->ifa_name, IFNAMSIZ - 1);
            if (ioctl(fd, SIOCGIFMTU, &ifr) == 0) {
                iface->m_mtu = ifr.ifr_mtu;
            }
            close(fd);
        }
    }

    /* 收集该接口的所有地址条目 */
    struct ifaddrs* cur = g_ifaddrsList;
    while (cur) {
        if (strcmp(cur->ifa_name, g_ifaddrsCurrentName) != 0) {
            cur = cur->ifa_next;
            continue;
        }
        if (cur->ifa_addr && (cur->ifa_addr->sa_family == AF_INET ||
                              cur->ifa_addr->sa_family == AF_INET6)) {
            XNetworkAddressEntry entry;
            XNetworkAddressEntry_init(&entry);

            XHostAddress addr;
            XHostAddress_init(&addr);

            if (cur->ifa_addr->sa_family == AF_INET) {
                struct sockaddr_in* sin = (struct sockaddr_in*)cur->ifa_addr;
                XHostAddress_setAddressIPv4(&addr, ntohl(sin->sin_addr.s_addr));
            } else {
                struct sockaddr_in6* sin6 = (struct sockaddr_in6*)cur->ifa_addr;
                XHostAddress_setAddressIPv6(&addr, (const uint8_t*)&sin6->sin6_addr);
            }
            XNetworkAddressEntry_setIp(&entry, &addr);

            /* 子网掩码 */
            if (cur->ifa_netmask) {
                XHostAddress mask;
                XHostAddress_init(&mask);
                if (cur->ifa_netmask->sa_family == AF_INET) {
                    struct sockaddr_in* sin = (struct sockaddr_in*)cur->ifa_netmask;
                    XHostAddress_setAddressIPv4(&mask, ntohl(sin->sin_addr.s_addr));
                } else {
                    struct sockaddr_in6* sin6 = (struct sockaddr_in6*)cur->ifa_netmask;
                    XHostAddress_setAddressIPv6(&mask, (const uint8_t*)&sin6->sin6_addr);
                }
                XNetworkAddressEntry_setNetmask(&entry, &mask);
                XClassDeinit(&mask);
            }

            /* 广播地址 */
            if (cur->ifa_broadaddr && (cur->ifa_flags & IFF_BROADCAST)) {
                XHostAddress bcast;
                XHostAddress_init(&bcast);
                if (cur->ifa_broadaddr->sa_family == AF_INET) {
                    struct sockaddr_in* sin = (struct sockaddr_in*)cur->ifa_broadaddr;
                    XHostAddress_setAddressIPv4(&bcast, ntohl(sin->sin_addr.s_addr));
                }
                XNetworkAddressEntry_setBroadcast(&entry, &bcast);
                XClassDeinit(&bcast);
            }

            XVector_push_back_move_1_base(iface->m_addressEntries, &entry);
            XClassDeinit(&entry);
            XClassDeinit(&addr);
        }
        cur = cur->ifa_next;
    }

    /* 当前指针仍指向本接口的第一条记录；从下一条开始寻找尚未输出的接口。 */
    g_ifaddrsCurrent = g_ifaddrsCurrent ? g_ifaddrsCurrent->ifa_next : NULL;
    while (g_ifaddrsCurrent && xnetwork_ifaddr_seen(g_ifaddrsCurrent->ifa_name))
        g_ifaddrsCurrent = g_ifaddrsCurrent->ifa_next;

    iface->m_isValid = true;
    return iface;
}

void XDeviceNetwork_enumInterfacesEnd(XDeviceNetworkInterfaceIterator iter)
{
    (void)iter;
    if (g_ifaddrsList) {
        freeifaddrs(g_ifaddrsList);
        g_ifaddrsList = NULL;
    g_ifaddrsCurrent = NULL;
        g_ifaddrsSeenCount = 0;
    }
    g_ifaddrsCurrentName[0] = '\0';
    g_ifaddrsSeenCount = 0;
}

/* =========================================================================
 * 多播
 * ========================================================================= */

bool XDeviceNetwork_multicastGroup(XDeviceNetworkSocketHandle sock, bool join,
                              const XHostAddress* groupAddress, uint32_t ifIndex)
{
    struct ip_mreq mreq;
    int rc;
    XMemset(&mreq, 0, sizeof(mreq));
    /* [2026-12-13 字节序根修] XHostAddress_toIPv4Address 返回**主机序**整数，
     * 而 struct in_addr.s_addr 要求网络序 ⇒ 必须 htonl。旧实现直接赋主机序，
     * 239.255.0.1（主机序 0xEFFF0001）被按网络字节读成 1.0.255.239（非多播
     * 地址）⇒ IP_ADD_MEMBERSHIP 恒 EINVAL(22)，全量扫批/单测「加入多播组
     * 失败」。addr2sa 早已 htonl，本处漏了。 */
    mreq.imr_multiaddr.s_addr = htonl(XHostAddress_toIPv4Address(groupAddress));
    mreq.imr_interface.s_addr = INADDR_ANY;
    (void)ifIndex;
    rc = setsockopt((int)sock, IPPROTO_IP,
                    join ? IP_ADD_MEMBERSHIP : IP_DROP_MEMBERSHIP,
                    &mreq, sizeof(mreq));
    if (rc != 0) {
        /* [2026-12-13 诊断留证] 多播组加入/退出失败时把 fd、组地址、errno
         * 直接打出来：接口只回 bool，没有 errno 时无法区分「环境不支持」
         * 与「fd 不是本 socket」（全量扫批曾见无标记的静默失败）。 */
        fprintf(stderr,
                "[XDEVNET] %s_MEMBERSHIP failed fd=%d group=0x%08x errno=%d\n",
                join ? "IP_ADD" : "IP_DROP", (int)sock,
                (unsigned)mreq.imr_multiaddr.s_addr, errno);
    }
    return rc == 0;
}

int XDeviceNetwork_multicastOp(XDeviceNetworkSocketHandle sock, XMulticastOp op, void* arg)
{
    if (sock == (XDeviceNetworkSocketHandle)-1 || !arg) return -1;
    int fd = (int)sock;

    switch (op) {
    case XMC_SetIf: {
        uint32_t ifIndex = *(uint32_t*)arg;
        struct ifreq ifr;
        XMemset(&ifr, 0, sizeof(ifr));
        if (if_indextoname(ifIndex, ifr.ifr_name) == NULL) return -1;
        if (setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &ifr, sizeof(ifr)) != 0)
            return -1;
        return 0;
    }
    case XMC_GetIf: {
        struct ifreq ifr;
        XMemset(&ifr, 0, sizeof(ifr));
        if (getsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &ifr, &(socklen_t){sizeof(ifr)}) != 0)
            return -1;
        unsigned int idx = if_nametoindex(ifr.ifr_name);
        if (idx == 0) return -1;
        *(uint32_t*)arg = idx;
        return 0;
    }
    case XMC_SetTtl: {
        int ttl = *(int*)arg;
        /* IPv4 */
        if (setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl)) != 0)
            return -1;
        /* IPv6 */
        setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, &ttl, sizeof(ttl));
        return 0;
    }
    case XMC_GetTtl: {
        int ttl = 0;
        socklen_t len = sizeof(ttl);
        if (getsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, &len) != 0)
            return -1;
        *(int*)arg = ttl;
        return 0;
    }
    case XMC_SetLoop: {
        int loop = *(bool*)arg ? 1 : 0;
        /* IPv4 */
        if (setsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop)) != 0)
            return -1;
        /* IPv6 */
        setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, &loop, sizeof(loop));
        return 0;
    }
    case XMC_GetLoop: {
        int loop = 0;
        socklen_t len = sizeof(loop);
        if (getsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, &len) != 0)
            return -1;
        *(bool*)arg = (loop != 0);
        return 0;
    }
    default:
        return -1;
    }
}

/* =========================================================================
 * UDP 特有
 * ========================================================================= */

bool XDeviceNetwork_platformGetLastDatagramSender(XFd xfd,
                                     XHostAddress* srcAddr, uint16_t* srcPort)
{
    XDeviceNetworkContext* priv = (XDeviceNetworkContext*)XDevice_handle(xfd);
    XDeviceNetworkContextPosix* p = P32(priv);
    if (!p) return false;

    /* A connected UDP socket only ever accepts datagrams from its peer: the
     * kernel filters the others. Report that peer as the sender.
     *
     * [2026-10-22 NTP 根修] 无连接 socket 的来源上报：UDP 读臂已改用
     * RECVMSG（msg_name 指向驻留的 fromAddr），每报完成后 fromAddrLen
     * 即内核回写的实际来源长度——据此 sa2addr 上报真实来源，替代旧实现
     * 「无来源可报 → 恒 false」。RECVMSG 是 5.1 起的基础操作，全内核
     * 矩阵可用；老于该矩阵的同步兜底读路径已把 fromAddrLen 清零，此处
     * 自然回落 false（上层按「来源不可知」处理，不再反悔已读字节）。 */
    if (p->fromAddrLen > 0) {
        uint16_t port = 0;
        XHostAddress addr;
        struct sockaddr_storage sa;
        socklen_t copyLen = p->fromAddrLen;
        XMemset(&sa, 0, sizeof(sa));
        if (copyLen > (socklen_t)sizeof(sa)) copyLen = (socklen_t)sizeof(sa);
        XMemcpy(&sa, &p->fromAddr, copyLen);
        XHostAddress_init(&addr);
        sa2addr(&sa, &addr, &port);
        if (srcAddr) XClassCopy(srcAddr, &addr);
        if (srcPort) *srcPort = port;
        XClassDeinit(&addr);
        return true;
    }
    if (p->base.m_connected && p->connectAddress.ss_family != 0) {
        uint16_t port = 0;
        XHostAddress addr;
        sa2addr(&p->connectAddress, &addr, &port);
        if (srcAddr) XClassCopy(srcAddr, &addr);
        if (srcPort) *srcPort = port;
        return true;
    }
    return false;
}

/* =========================================================================
 * 系统代理与GSSAPI
 * ========================================================================= */

bool XDeviceNetwork_getSystemProxy(const XString* queryUrl, XNetworkProxy* outProxy)
{
    (void)queryUrl;
    if (!outProxy) return false;
    XNetworkProxy_setType(outProxy, XNetworkProxy_NoProxy);

    /* 读取环境变量获取系统代理配置
     * 优先级: HTTPS_PROXY > https_proxy > HTTP_PROXY > http_proxy */
    const char* proxyStr = NULL;
    const char* noProxyStr = getenv("no_proxy");
    if (!noProxyStr) noProxyStr = getenv("NO_PROXY");

    /* 检查是否在 no_proxy 列表中 */
    if (noProxyStr && queryUrl) {
        /* 此处简化处理：不对 URL 进行精确匹配，依赖于调用侧的代理绕过逻辑 */
    }

    /* 优先尝试 HTTPS 代理 */
    proxyStr = getenv("HTTPS_PROXY");
    if (!proxyStr) proxyStr = getenv("https_proxy");
    if (!proxyStr) proxyStr = getenv("HTTP_PROXY");
    if (!proxyStr) proxyStr = getenv("http_proxy");

    if (proxyStr && proxyStr[0]) {
        char proxyHost[256] = "";
        uint16_t proxyPort = 0;
        const char* p = proxyStr;

        /* 跳过协议前缀 */
        if (strncmp(p, "http://", 7) == 0) p += 7;
        else if (strncmp(p, "https://", 8) == 0) p += 8;
        else if (strncmp(p, "socks5://", 9) == 0) {
            p += 9;
            XNetworkProxy_setType(outProxy, XNetworkProxy_Socks5Proxy);
        } else if (strncmp(p, "socks4://", 9) == 0) {
            p += 9;
            XNetworkProxy_setType(outProxy, XNetworkProxy_Socks5Proxy);
        }

        /* 解析 host:port */
        const char* colon = strchr(p, ':');
        if (colon) {
            size_t hostLen = (size_t)(colon - p);
            if (hostLen < sizeof(proxyHost)) {
                strncpy(proxyHost, p, hostLen);
                proxyHost[hostLen] = '\0';
            }
            proxyPort = (uint16_t)atoi(colon + 1);
        } else {
            strncpy(proxyHost, p, sizeof(proxyHost) - 1);
            proxyHost[sizeof(proxyHost) - 1] = '\0';
            proxyPort = 80;
        }

        if (proxyHost[0]) {
            XString* host = XString_create_utf8(proxyHost);
            XNetworkProxy_setHostName(outProxy, host);
            XNetworkProxy_setPort(outProxy, proxyPort);
            XClassDelete(host);
            return true;
        }
    }

    return false;
}

/* GSSAPI 上下文结构 */
typedef struct {
    const char* targetName;
    int initialized;
} PosixGssapiContext;

int XDeviceNetwork_gssapiAuth(const XString* serviceName,
                         const XByteArray* inputToken,
                         XByteArray* outputToken,
                         void** context)
{
    if (!outputToken) return -1;

#ifdef HAVE_GSSAPI
    /* GSSAPI 实现 */
    PosixGssapiContext* ctx = (PosixGssapiContext*)*context;

    if (!ctx) {
        ctx = (PosixGssapiContext*)XCalloc_System(1, sizeof(PosixGssapiContext));
        if (!ctx) return -1;
        if (serviceName) {
            const char* svc = XString_toUtf8(serviceName);
            if (svc) ctx->targetName = XStrdup(svc);
        }
        *context = ctx;
    }

    /* GSSAPI 初始化 */
    gss_ctx_id_t gssCtx = GSS_C_NO_CONTEXT;
    gss_cred_id_t gssCred = GSS_C_NO_CREDENTIAL;
    gss_buffer_desc inputBuf = GSS_C_EMPTY_BUFFER;
    gss_buffer_desc outputBuf = GSS_C_EMPTY_BUFFER;
    OM_uint32 major, minor, retFlags;

    /* 获取默认凭据 */
    major = gss_acquire_cred(&minor, GSS_C_NO_NAME, GSS_C_INDEFINITE,
                             GSS_C_NO_OID_SET, GSS_C_INITIATE,
                             &gssCred, NULL, NULL);
    if (GSS_ERROR(major)) {
        if (ctx->targetName) XFree_System((void*)ctx->targetName);
        XFree_System(ctx);
        *context = NULL;
        return -1;
    }

    /* 准备输入令牌 */
    if (inputToken && XByteArray_size_base(inputToken) > 0) {
        inputBuf.value = XByteArray_data(inputToken);
        inputBuf.length = (size_t)XByteArray_size_base(inputToken);
    }

    /* 准备服务名称 */
    gss_buffer_desc nameBuf;
    OM_uint32 nameMinor;
    gss_name_t targetName = GSS_C_NO_NAME;
    if (ctx->targetName) {
        nameBuf.value = (void*)ctx->targetName;
        nameBuf.length = strlen(ctx->targetName);
        major = gss_import_name(&nameMinor, &nameBuf,
                                (gss_OID)GSS_C_NULL_OID, &targetName);
        if (GSS_ERROR(major)) {
            gss_release_cred(&minor, &gssCred);
            if (ctx->targetName) XFree_System((void*)ctx->targetName);
            XFree_System(ctx);
            *context = NULL;
            return -1;
        }
    }

    /* 执行 GSSAPI 初始化安全上下文 */
    major = gss_init_sec_context(&minor, gssCred, &gssCtx,
                                  targetName, GSS_C_NO_OID,
                                  GSS_C_MUTUAL_FLAG | GSS_C_REPLAY_FLAG,
                                  GSS_C_INDEFINITE, GSS_C_NO_CHANNEL_BINDINGS,
                                  &inputBuf, NULL, &outputBuf, &retFlags, NULL);

    /* 释放凭据 */
    gss_release_cred(&minor, &gssCred);
    if (targetName != GSS_C_NO_NAME)
        gss_release_name(&nameMinor, &targetName);

    if (GSS_ERROR(major)) {
        if (gssCtx != GSS_C_NO_CONTEXT)
            gss_delete_sec_context(&minor, &gssCtx, GSS_C_NO_BUFFER);
        if (ctx->targetName) XFree_System((void*)ctx->targetName);
        XFree_System(ctx);
        *context = NULL;
        return -1;
    }

    /* 复制输出令牌 */
    if (outputBuf.length > 0) {
        XByteArray_resize_base(outputToken, (int64_t)outputBuf.length);
        XMemcpy(XByteArray_data(outputToken), outputBuf.value, outputBuf.length);
        gss_release_buffer(&minor, &outputBuf);
    }

    if (major == GSS_S_COMPLETE) {
        /* 认证完成 */
        if (ctx->targetName) XFree_System((void*)ctx->targetName);
        XFree_System(ctx);
        *context = NULL;
        return 0;
    }

    /* 需要继续 (GSS_S_CONTINUE_NEEDED) */
    return 1;

#else
    /* 无 GSSAPI 库支持，返回失败 */
    (void)serviceName; (void)inputToken; (void)context;
    return -1;
#endif
}

void XDeviceNetwork_gssapiRelease(void** context)
{
    if (!context || !*context) return;

    /* Only the wrapper state lives in *context; every GSS object this file
     * creates is released inside gssapiAuth on its 0/-1 paths, so callers
     * abandoning a mid-negotiation (return 1) context only need this. */
    PosixGssapiContext* ctx = (PosixGssapiContext*)*context;
    if (ctx->targetName) {
        XFree_System((void*)ctx->targetName);
        ctx->targetName = NULL;
    }
    XFree_System(ctx);
    *context = NULL;
}

/* =========================================================================
 * DNS 查找
 * ========================================================================= */

XVector* XDeviceNetwork_lookupName(const XString* name)
{
    if (!name) return NULL;
    const char* nameStr = XString_toUtf8(name);
    if (!nameStr) return NULL;
    struct addrinfo hints, *res;
    XMemset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    if (getaddrinfo(nameStr, NULL, &hints, &res) != 0) return NULL;

    XVector* vec = XVector_create(sizeof(XHostAddress));
    if (!vec) {
        freeaddrinfo(res);
        return NULL;
    }
    XContainerSetDataMoveMethod(vec, XClass_move_base);
    XContainerSetDataCopyMethod(vec, XClass_copy_base);
    XContainerSetDataDeinitMethod(vec, XClass_deinit_base);

    XHostAddress addr;
    XHostAddress_init(&addr);
    struct sockaddr_in* sin = (struct sockaddr_in*)res->ai_addr;
    /* XHostAddress 的 IPv4 字段统一使用主机字节序，不能直接保存
     * sockaddr_in 中的网络字节序地址，否则 127.0.0.1 会变成 1.0.0.127。 */
    XHostAddress_setAddressIPv4(&addr, ntohl(sin->sin_addr.s_addr));
    XVector_push_back_1_base(vec, &addr);

    freeaddrinfo(res);
    return vec;
}

XString* XDeviceNetwork_localHostName(void)
{
    char hostname[256];
    if (gethostname(hostname, sizeof(hostname)) != 0) return NULL;
    return XString_create_utf8(hostname);
}

/* =========================================================================
 * 网卡配置（DHCP / 静态 IP）——POSIX 后端暂不支持
 * =========================================================================
 * Linux 侧可持久化配置由 NetworkManager/netplan/systemd-networkd 等发行
 * 版组件管辖，无统一系统调用通路；在框架内私改易与系统网络管理冲突，
 * 故本后端如实声明不支持（查询/设置返回 false，能力探测返回 false）。
 */

bool XDeviceNetwork_interfaceConfigSupported(void)
{
    /* [2026-10-06] DHCP(udhcpc)与静态(ioctl+route+resolv.conf)应用侧
     * 已实装; IPv6 静态走 rtnetlink。应用会短暂中断该网卡。 */
    return true;
}

/* [2026-10-06 参数不全根修] POSIX 配置查询实装: 此前恒 false, 网络设置页
 * 在全部非 Windows 平台永远走降级三行展示(状态/类型/IPv4/MAC), 掩码/
 * 网关/DNS/DHCP 全缺(用户「获取的参数不全」实证)。数据源(嵌入式可移植):
 * getifaddrs=地址/掩码/Up, /proc/net/route=IPv4 网关, /proc/net/if_inet6=
 * IPv6 地址+前缀, /proc/net/ipv6_route=IPv6 默认网关, /etc/resolv.conf=
 * DNS 前两条, /var/run/udhcpc.<if>.pid 存在=DHCP 启用( BusyBox 惯例)。 */
static bool xdevnet_read_proc_gateways4(const char* ifname, uint32_t* hostGw)
{
    FILE* f = fopen("/proc/net/route", "r");
    char line[256];
    bool ok = false;
    if (!f) return false;
    while (fgets(line, sizeof(line), f)) {
        char iface[IFNAMSIZ];
        char dest[16];
        char gwHex[16];
        unsigned v;
        if (sscanf(line, "%15s %15s %15s", iface, dest, gwHex) != 3)
            continue;
        if (strcmp(iface, ifname) != 0 || strcmp(dest, "00000000") != 0)
            continue;
        if (sscanf(gwHex, "%x", &v) != 1 || v == 0) continue;
        /* /proc 值=网序地址的 LE 读数, ntohl 还原为主序。 */
        *hostGw = ntohl((in_addr_t)v);
        ok = true;
        break;
    }
    fclose(f);
    return ok;
}

static bool xdevnet_parse_hex_ipv6(const char* hex32, uint8_t out[16])
{
    uint8_t bytes[16];
    int i;
    char buf[3];
    for (i = 0; i < 16; ++i) {
        buf[0] = hex32[i * 2];
        buf[1] = hex32[i * 2 + 1];
        buf[2] = '\0';
        if (buf[0] == '\0') return false;
        bytes[i] = (uint8_t)strtoul(buf, NULL, 16);
    }
    XMemcpy(out, bytes, 16);
    return true;
}

/** @brief [2026-10-06 对齐 win32] 从常见 DHCP 租约痕迹里找服务器地址。
 *  @details 依次探测(命中即回):
 *    ? /run/systemd/netif/leases/<ifIndex>  SERVER_ADDRESS=a.b.c.d
 *    ? /var/lib/dhcp/dhclient.<if>.leases ? /var/lib/dhclient/*.leases
 *       ? option dhcp-server-identifier <ip>;
 *    ③ /var/run/udhcpc.<if>.info  server=<ip>(部分 BusyBox 定制脚本)。
 *  @return true 时 serverHost=主序地址。 */
/** @brief [2026-10-06] udhcpc 守护进程在跑?(嵌入式无 pid 文件时的
 *  DHCP 判定信号: 扫 /proc 数字目录 cmdline 含 "udhcpc" 即真, 有界)。 */
static bool xdevnet_udhcpcRunning(void)
{
    static const int kMaxProcs = 1024;
    DIR* dir = opendir("/proc");
    struct dirent* de;
    int scanned = 0;
    if (!dir) return false;
    while ((de = readdir(dir)) != NULL && scanned < kMaxProcs) {
        char path[64];
        char cmd[128];
        FILE* f;
        int fd = -1;
        size_t n;
        int allDigits = 1;
        const char* p;
        for (p = de->d_name; *p; ++p)
            if (*p < '0' || *p > '9') { allDigits = 0; break; }
        if (!allDigits) continue;
        ++scanned;
        snprintf(path, sizeof(path), "/proc/%s/cmdline", de->d_name);
        f = fopen(path, "r");
        if (!f) continue;
        n = fread(cmd, 1, sizeof(cmd) - 1, f);
        fclose(f);
        cmd[n] = '\0';
        if (strstr(cmd, "udhcpc")) {
            closedir(dir);
            return true;
        }
    }
    closedir(dir);
    return false;
}

static bool xdevnet_find_dhcp_server(uint32_t ifIndex, const char* ifname,
                                     uint32_t* serverHost)
{
    char path[160];
    char line[256];
    char ip[64];
    FILE* f;

    /* ① systemd-networkd 租约。 */
    snprintf(path, sizeof(path),
             "/run/systemd/netif/leases/%u", ifIndex);
    f = fopen(path, "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "SERVER_ADDRESS=", 15) == 0) {
                if (sscanf(line + 15, " %63s", ip) == 1) {
                    struct in_addr a4;
                    if (inet_pton(AF_INET, ip, &a4) == 1) {
                        *serverHost = ntohl(a4.s_addr);
                        fclose(f);
                        return true;
                    }
                }
            }
        }
        fclose(f);
    }

    /* ② dhclient 租约(server-identifier, 取文件内最后一次)。 */
    {
        static const char* kDhclient[] = {
            "/var/lib/dhcp/dhclient.%s.leases",
            "/var/lib/dhclient/dhclient-%s.leases",
            "/var/lib/dhclient/dhclient.%s.leases"
        };
        size_t k;
        for (k = 0; k < sizeof(kDhclient) / sizeof(kDhclient[0]); ++k) {
            snprintf(path, sizeof(path), kDhclient[k], ifname);
            f = fopen(path, "r");
            if (!f) continue;
            while (fgets(line, sizeof(line), f)) {
                char* p = strstr(line, "dhcp-server-identifier");
                if (p && sscanf(p, "%*[^0-9]%63s", ip) == 1) {
                    struct in_addr a4;
                    if (inet_pton(AF_INET, ip, &a4) == 1)
                        *serverHost = ntohl(a4.s_addr);
                }
            }
            fclose(f);
            if (*serverHost) return true;
        }
    }

    /* ③ BusyBox udhcpc 定制 info。 */
    snprintf(path, sizeof(path), "/var/run/udhcpc.%s.info", ifname);
    f = fopen(path, "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "server=", 7) == 0) {
                if (sscanf(line + 7, " %63s", ip) == 1) {
                    struct in_addr a4;
                    if (inet_pton(AF_INET, ip, &a4) == 1) {
                        *serverHost = ntohl(a4.s_addr);
                        fclose(f);
                        return true;
                    }
                }
            }
        }
        fclose(f);
    }
    return false;
}

bool XDeviceNetwork_queryInterfaceConfig(uint32_t ifIndex,
                                         XDeviceNetworkInterfaceConfig* outConfig)
{
    struct ifaddrs* list = NULL;
    struct ifaddrs* it;
    char ifname[IFNAMSIZ] = {0};
    bool found = false;
    bool haveV6 = false;
    char dns1[80] = {0};
    char dns2[80] = {0};
    uint32_t gwHost = 0;
    char path[96];
    FILE* f;

    if (!outConfig || ifIndex == 0) return false;
    XMemset(outConfig, 0, sizeof(*outConfig));
    /* memset 会清掉内嵌 XHostAddress 的 vtable——逐址 init 恢复
     * (vtable 缺失时 setAddress 全部静默无效, 查询恒空)。 */
    XHostAddress_init(&outConfig->ipv4Address);
    XHostAddress_init(&outConfig->ipv4Netmask);
    XHostAddress_init(&outConfig->ipv4Gateway);
    XHostAddress_init(&outConfig->ipv6Address);
    XHostAddress_init(&outConfig->ipv6Gateway);
    XHostAddress_init(&outConfig->dhcpServer);
    XHostAddress_init(&outConfig->dnsPrimary);
    XHostAddress_init(&outConfig->dnsSecondary);
    XHostAddress_init(&outConfig->dnsV6Primary);
    XHostAddress_init(&outConfig->dnsV6Secondary);

    /* 1) getifaddrs: 按 ifIndex 定位 → 名称/Up/IPv4 地址+掩码/IPv6 地址。 */
    if (getifaddrs(&list) != 0) return false;
    for (it = list; it; it = it->ifa_next) {
        unsigned idx;
        if (!it->ifa_name || !it->ifa_addr) continue;
        idx = if_nametoindex(it->ifa_name);
        if (idx != ifIndex) continue;
        if (!found) {
            found = true;
            strncpy(ifname, it->ifa_name, IFNAMSIZ - 1);
        }
        if (it->ifa_flags & IFF_UP) outConfig->operUp = true;
        if (it->ifa_addr->sa_family == AF_INET &&
            XHostAddress_isNull(&outConfig->ipv4Address)) {
            struct sockaddr_in* sin = (struct sockaddr_in*)it->ifa_addr;
            XHostAddress_setAddressIPv4(&outConfig->ipv4Address,
                                        ntohl(sin->sin_addr.s_addr));
            if (it->ifa_netmask &&
                it->ifa_netmask->sa_family == AF_INET) {
                struct sockaddr_in* m = (struct sockaddr_in*)it->ifa_netmask;
                XHostAddress_setAddressIPv4(&outConfig->ipv4Netmask,
                                            ntohl(m->sin_addr.s_addr));
            }
        }
        if (it->ifa_addr->sa_family == AF_INET6 &&
            !haveV6) {
            struct sockaddr_in6* s6 = (struct sockaddr_in6*)it->ifa_addr;
            const uint8_t* b = (const uint8_t*)&s6->sin6_addr;
            bool linkLocal = (b[0] == 0xFE && (b[1] & 0xC0) == 0x80);
            /* 地址预填优先全局单播; 仅链路本地时也接受(首见即录)。 */
            if (!haveV6) {
                XHostAddress_setAddressIPv6(&outConfig->ipv6Address, b);
                haveV6 = true;
            }
            (void)linkLocal;
        }
    }
    freeifaddrs(list);
    if (!found) return false;
    outConfig->friendlyName = XString_create_utf8(ifname);

    /* 2) IPv4 默认网关。 */
    if (xdevnet_read_proc_gateways4(ifname, &gwHost))
        XHostAddress_setAddressIPv4(&outConfig->ipv4Gateway, gwHost);

    /* 3) IPv6 地址前缀 + 默认网关(/proc/net/if_inet6 + ipv6_route)。
     *    前缀取自与 getifaddrs 选定地址逐字节相同的那一行。 */
    f = fopen("/proc/net/if_inet6", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            char hex[40];
            int prefix = 0;
            char dev[IFNAMSIZ];
            uint8_t b6[16];
            if (sscanf(line, "%39s %*x %x %*x %*x %15s",
                       hex, &prefix, dev) != 3)
                continue;
            if (strcmp(dev, ifname) != 0) continue;
            if (!xdevnet_parse_hex_ipv6(hex, b6)) continue;
            if (XHostAddress_isNull(&outConfig->ipv6Address)) {
                XHostAddress_setAddressIPv6(&outConfig->ipv6Address, b6);
                outConfig->ipv6PrefixLength = prefix;
            } else {
                uint8_t cur[16];
                XHostAddress_toIPv6Address(&outConfig->ipv6Address, cur);
                if (XMemcmp(cur, b6, 16) == 0)
                    outConfig->ipv6PrefixLength = prefix;
            }
        }
        fclose(f);
    }
    f = fopen("/proc/net/ipv6_route", "r");
    if (f) {
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            char dest[40];
            char dplen[4];
            char nexthop[40];
            char dev[IFNAMSIZ];
            if (sscanf(line, "%39s %3s %*39s %*3s %39s %*x %*x %*x %*x %15s",
                       dest, dplen, nexthop, dev) >= 4 &&
                strcmp(dest, "00000000000000000000000000000000") == 0 &&
                strcmp(dplen, "00") == 0 &&
                strcmp(dev, ifname) == 0) {
                uint8_t b6[16];
                if (xdevnet_parse_hex_ipv6(nexthop, b6) &&
                    XHostAddress_isNull(&outConfig->ipv6Gateway)) {
                    bool zero = false;
                    int k;
                    for (k = 0; k < 16; ++k)
                        if (b6[k]) { zero = true; break; }
                    if (zero)
                        XHostAddress_setAddressIPv6(
                            &outConfig->ipv6Gateway, b6);
                }
                break;
            }
        }
        fclose(f);
    }
    /* 4) DNS: /etc/resolv.conf nameserver 前两条(支持 v4/v6)。 */
    f = fopen("/etc/resolv.conf", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            char ns[80];
            if (strncmp(line, "nameserver", 10) != 0) continue;
            if (sscanf(line + 10, " %79s", ns) != 1) continue;
            if (!dns1[0]) snprintf(dns1, sizeof(dns1), "%s", ns);
            else if (!dns2[0]) { snprintf(dns2, sizeof(dns2), "%s", ns); break; }
        }
        fclose(f);
    }
    /* [DNS 分族 2026-10-25] resolv.conf 里 v4/v6 nameserver 混排：按地址
     * 族各写各的槽（此前一律塞进 v4 的 dnsPrimary/dnsSecondary，v6 DNS
     * 会显示到界面「IPv4 设置」里）。 */
    if (dns1[0]) {
        struct in_addr a4;
        uint8_t b6[16];
        if (inet_pton(AF_INET, dns1, &a4) == 1)
            XHostAddress_setAddressIPv4(&outConfig->dnsPrimary,
                                        ntohl(a4.s_addr));
        else if (inet_pton(AF_INET6, dns1, b6) == 1)
            XHostAddress_setAddressIPv6(&outConfig->dnsV6Primary, b6);
    }
    if (dns2[0]) {
        struct in_addr a4;
        uint8_t b6[16];
        if (inet_pton(AF_INET, dns2, &a4) == 1)
            XHostAddress_setAddressIPv4(&outConfig->dnsSecondary,
                                        ntohl(a4.s_addr));
        else if (inet_pton(AF_INET6, dns2, b6) == 1)
            XHostAddress_setAddressIPv6(&outConfig->dnsV6Secondary, b6);
    }

    /* 5) DHCP: pid 文件(BusyBox)或租约痕迹(对齐 win32 的 dhcpServer);
     *    均无时以 udhcpc 守护进程在跑为信号(嵌入式常见无 pid 文件)。 */
    snprintf(path, sizeof(path), "/var/run/udhcpc.%s.pid", ifname);
    outConfig->dhcpEnabled = (access(path, F_OK) == 0);
    if (!outConfig->dhcpEnabled) {
        snprintf(path, sizeof(path), "/var/run/udhcpcd-%s.pid", ifname);
        outConfig->dhcpEnabled = (access(path, F_OK) == 0);
    }
    if (!outConfig->dhcpEnabled)
        outConfig->dhcpEnabled = xdevnet_udhcpcRunning();
    {
        uint32_t serverHost = 0;
        if (xdevnet_find_dhcp_server(ifIndex, ifname, &serverHost)) {
            outConfig->dhcpEnabled = true; /* 有租约=自动获取。 */
            XHostAddress_setAddressIPv4(&outConfig->dhcpServer, serverHost);
        }
    }
#if defined(__ANDROID__)
    /* 6) 安卓补充：上面 2)/4)/5) 的常规取数路径在安卓应用域全空
     *    （/proc/net 被 SELinux 拒、无 /etc/resolv.conf、无 udhcpc）——
     *    网关/DNS/DHCP 模式从系统服务取（WifiManager.getDhcpInfo +
     *    ConnectivityManager.LinkProperties）。
     *    平台策略已下沉到 Drive/Android/Device/Network/XDeviceNetwork_android.c，
     *    此处只留调用（共享驱动不该知道安卓的取数细节）。 */
    XAndroidNetwork_applyInterfaceConfig(outConfig, ifname);
#endif /* __ANDROID__ */
    return true;
}

void XDeviceNetwork_freeInterfaceConfig(XDeviceNetworkInterfaceConfig* config)
{
    if (!config) return;
    if (config->friendlyName) XClassDelete(config->friendlyName);
    XClassDeinit(&config->ipv4Address);
    XClassDeinit(&config->ipv4Netmask);
    XClassDeinit(&config->ipv4Gateway);
    XClassDeinit(&config->ipv6Address);
    XClassDeinit(&config->ipv6Gateway);
    XClassDeinit(&config->dhcpServer);
    XClassDeinit(&config->dnsPrimary);
    XClassDeinit(&config->dnsSecondary);
    XClassDeinit(&config->dnsV6Primary);
    XClassDeinit(&config->dnsV6Secondary);
    XMemset(config, 0, sizeof(*config));
}

/* ==================== [2026-10-06] 配置应用侧实装 ====================
 *  DHCP=拉起 /sbin/udhcpc(-b 后台续约, default.script 落地址/路由/
 *  resolv.conf); 静态=ioctl(SIOCSIFADDR/NETMASK/FLAGS)+SIOCADDRT/DELRT
 *  +重写 /etc/resolv.conf。切换前先杀旧 udhcpc(pid 文件+/proc 兜底)。 */

static bool xdevnet_ifnameFromIndex(uint32_t ifIndex, char* name, size_t cap)
{
    return if_indextoname(ifIndex, name) != NULL && cap > 0;
}

static void xdevnet_killDhcp(const char* ifname)
{
    char path[96];
    FILE* f;
    char buf[32];
    long pid;
    long victims[8];
    int victimCount = 0;
    DIR* dir;
    struct dirent* de;
    int scanned = 0;
    int i;

    snprintf(path, sizeof(path), "/var/run/udhcpc.%s.pid", ifname);
    f = fopen(path, "r");
    if (f) {
        if (fgets(buf, sizeof(buf), f)) {
            pid = strtol(buf, NULL, 10);
            if (pid > 1 && victimCount < 8)
                victims[victimCount++] = pid;
        }
        fclose(f);
        unlink(path);
    }
    dir = opendir("/proc");
    if (dir) {
        while ((de = readdir(dir)) != NULL && scanned < 1024) {
            char cmdpath[64];
            char cmd[128];
            FILE* cf;
            size_t n;
            int allDigits = 1;
            const char* q;
            long cand;
            for (q = de->d_name; *q; ++q)
                if (*q < '0' || *q > '9') { allDigits = 0; break; }
            if (!allDigits) continue;
            ++scanned;
            cand = strtol(de->d_name, NULL, 10);
            if (cand <= 1) continue;
            snprintf(cmdpath, sizeof(cmdpath), "/proc/%s/cmdline",
                     de->d_name);
            cf = fopen(cmdpath, "r");
            if (!cf) continue;
            n = fread(cmd, 1, sizeof(cmd) - 1, cf);
            fclose(cf);
            cmd[n] = '\0';
            if (strstr(cmd, "udhcpc") &&
                (!ifname[0] || strstr(cmd, ifname))) {
                bool dup = false;
                for (i = 0; i < victimCount; ++i)
                    if (victims[i] == cand) { dup = true; break; }
                if (!dup && victimCount < 8)
                    victims[victimCount++] = cand;
            }
        }
        closedir(dir);
    }
    for (i = 0; i < victimCount; ++i)
        kill((pid_t)victims[i], SIGTERM);
    {
        struct timespec ts = { 0, 300 * 1000 * 1000 };
        nanosleep(&ts, NULL);
    }
    for (i = 0; i < victimCount; ++i)
        kill((pid_t)victims[i], SIGKILL);
}

static bool xdevnet_udhcpcPath(char* out, size_t cap)
{
    static const char* kPaths[] = {
        "/sbin/udhcpc", "/usr/sbin/udhcpc", "/bin/udhcpc", "/usr/bin/udhcpc"
    };
    size_t k;
    for (k = 0; k < sizeof(kPaths) / sizeof(kPaths[0]); ++k)
        if (access(kPaths[k], X_OK) == 0) {
            snprintf(out, cap, "%s", kPaths[k]);
            return true;
        }
    return false;
}

bool XDeviceNetwork_setInterfaceDhcp(uint32_t ifIndex)
{
#if defined(__ANDROID__)
    /* 安卓：系统 WiFi 的 IP 模式在 WifiConfiguration 上（ipAssignment），
     * 经 XNetAdapter 反射 updateNetwork。对用户在系统里连过的网络受
     * 所有权限制（会被拒）；当前已是 DHCP（租约在）则目标态已达成。
     * 平台实现见 Drive/Android/Device/Network/XDeviceNetwork_android.c。 */
    return XAndroidNetwork_setDhcp(ifIndex);
#else
    char ifname[IFNAMSIZ] = {0};
    char udhcpcPath[64];
    char pidPath[96];
    pid_t pid;
    int status;
    if (!xdevnet_ifnameFromIndex(ifIndex, ifname, sizeof(ifname)))
        return false;
    if (!xdevnet_udhcpcPath(udhcpcPath, sizeof(udhcpcPath)))
        return false; /* 板上无 DHCP 客户端。 */
    xdevnet_killDhcp(ifname);
    pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        setsid();
        freopen("/dev/null", "w", stdout);
        freopen("/dev/null", "w", stderr);
        freopen("/dev/null", "r", stdin);
        snprintf(pidPath, sizeof(pidPath),
                 "/var/run/udhcpc.%s.pid", ifname);
        execl(udhcpcPath, "udhcpc", "-i", ifname, "-b", "-p", pidPath,
              (char*)NULL);
        _exit(127);
    }
    /* 首进程在 -b 下拿到租约后台化后即退, 即时收割防僵尸。 */
    waitpid(pid, &status, 0);
    return true;
#endif /* __ANDROID__ */
}

static bool xdevnet_ifreqAddr(const char* ifname, unsigned long req,
                              struct in_addr* in)
{
    struct ifreq ifr;
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    int rc;
    if (sock < 0) return false;
    XMemset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, ifname, IFNAMSIZ - 1);
    ((struct sockaddr_in*)&ifr.ifr_addr)->sin_family = AF_INET;
    if (req == SIOCSIFADDR || req == SIOCSIFNETMASK)
        ((struct sockaddr_in*)&ifr.ifr_addr)->sin_addr = *in;
    rc = ioctl(sock, req, &ifr);
    if (req == SIOCGIFFLAGS || rc == 0)
        XMemcpy(in, &((struct sockaddr_in*)&ifr.ifr_addr)->sin_addr,
               sizeof(*in));
    close(sock);
    return rc == 0;
}

static bool xdevnet_ifUp(const char* ifname)
{
    struct ifreq ifr;
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return false;
    XMemset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, ifname, IFNAMSIZ - 1);
    if (ioctl(sock, SIOCGIFFLAGS, &ifr) == 0) {
        ifr.ifr_flags |= IFF_UP | IFF_RUNNING;
        ioctl(sock, SIOCSIFFLAGS, &ifr);
    }
    close(sock);
    return true;
}

static bool xdevnet_routeDefault(uint32_t gwHost, const char* ifname,
                                 bool add)
{
    struct rtentry rt;
    struct sockaddr_in* sin;
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    int rc;
    if (sock < 0 || gwHost == 0) { if (sock >= 0) close(sock); return false; }
    XMemset(&rt, 0, sizeof(rt));
    sin = (struct sockaddr_in*)&rt.rt_gateway;
    sin->sin_family = AF_INET;
    sin->sin_addr.s_addr = htonl(gwHost);
    sin = (struct sockaddr_in*)&rt.rt_dst;
    sin->sin_family = AF_INET;
    sin = (struct sockaddr_in*)&rt.rt_genmask;
    sin->sin_family = AF_INET;
    rt.rt_flags = RTF_UP | RTF_GATEWAY;
    rt.rt_dev = (char*)ifname;
    rc = ioctl(sock, add ? SIOCADDRT : SIOCDELRT, &rt);
    close(sock);
    return rc == 0;
}

static void xdevnet_writeResolv(const char* dns1, const char* dns2)
{
    FILE* f;
    if ((!dns1 || !dns1[0]) && (!dns2 || !dns2[0])) return;
    f = fopen("/etc/resolv.conf", "w");
    if (!f) return;
    if (dns1 && dns1[0]) fprintf(f, "nameserver %s\n", dns1);
    if (dns2 && dns2[0]) fprintf(f, "nameserver %s\n", dns2);
    fclose(f);
}


bool XDeviceNetwork_setInterfaceStatic(uint32_t ifIndex, const char* ipv4Address,
                                       const char* ipv4Netmask,
                                       const char* ipv4Gateway,
                                       const char* dnsPrimary,
                                       const char* dnsSecondary)
{
#if defined(__ANDROID__)
    /* 安卓：静态 v4 经 WifiConfiguration（XNetAdapter 反射 updateNetwork，
     * 受配置所有权限制）；掩码文本换算前缀长度（StaticIpConfiguration
     * 用 prefixLength 而非掩码）。
     * 平台实现见 Drive/Android/Device/Network/XDeviceNetwork_android.c。 */
    return XAndroidNetwork_setStaticV4(ifIndex, ipv4Address, ipv4Netmask,
                                          ipv4Gateway, dnsPrimary,
                                          dnsSecondary);
#else
    char ifname[IFNAMSIZ] = {0};
    struct in_addr in;
    uint32_t oldGw = 0;
    in_addr_t parsed;
    if (!xdevnet_ifnameFromIndex(ifIndex, ifname, sizeof(ifname)))
        return false;
    if (!ipv4Address || (parsed = inet_addr(ipv4Address)) == INADDR_NONE)
        return false;
    xdevnet_killDhcp(ifname); /* 静态切换前先停 DHCP 客户端。 */
    in.s_addr = parsed;
    if (!xdevnet_ifreqAddr(ifname, SIOCSIFADDR, &in)) return false;
    if (ipv4Netmask && inet_addr(ipv4Netmask) != INADDR_NONE) {
        in.s_addr = inet_addr(ipv4Netmask);
        (void)xdevnet_ifreqAddr(ifname, SIOCSIFNETMASK, &in);
    }
    (void)xdevnet_ifUp(ifname);
    /* 旧默认路由摘除再挂新网关(重复挂同一网关=幂等错误可忽略)。 */
    {
        uint32_t probe = 0;
        if (xdevnet_read_proc_gateways4(ifname, &probe)) {
            oldGw = probe;
            (void)xdevnet_routeDefault(oldGw, ifname, false);
        }
    }
    if (ipv4Gateway && inet_addr(ipv4Gateway) != INADDR_NONE) {
        in.s_addr = inet_addr(ipv4Gateway);
        (void)xdevnet_routeDefault(ntohl(in.s_addr), ifname, true);
    }
    xdevnet_writeResolv(dnsPrimary, dnsSecondary);
    return true;
#endif /* __ANDROID__ */
}

/* ---- [2026-10-06] IPv6 静态配置: v6 地址/网关必须走 rtnetlink
 * (SIOCSIFADDR 对 v6 不支持前缀指定)。 ---- */
static int xdevnet_nl_talk(struct nlmsghdr* nlh)
{
    int sock = socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE);
    struct sockaddr_nl addr;
    char buf[512];
    ssize_t n;
    int err = -1;
    if (sock < 0) return -1;
    XMemset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    if (bind(sock, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(sock);
        return -1;
    }
    if (sendto(sock, nlh, nlh->nlmsg_len, 0,
               (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(sock);
        return -1;
    }
    while ((n = recv(sock, buf, sizeof(buf), 0)) > 0) {
        struct nlmsghdr* h = (struct nlmsghdr*)buf;
        while (n >= (ssize_t)sizeof(*h)) {
            if (h->nlmsg_len > (unsigned)n || h->nlmsg_len < sizeof(*h))
                break;
            if (h->nlmsg_type == NLMSG_ERROR) {
                struct nlmsgerr* e = (struct nlmsgerr*)NLMSG_DATA(h);
                err = (h->nlmsg_len >= sizeof(*h) + sizeof(*e)) ? e->error : -1;
                /* EEXIST=已配置, 视为成功(幂等)。 */
                close(sock);
                return (err == 0 || err == -EEXIST) ? 0 : -1;
            }
            if (h->nlmsg_type == NLMSG_DONE) { close(sock); return 0; }
            n -= NLMSG_ALIGN(h->nlmsg_len);
            h = (struct nlmsghdr*)((char*)h + NLMSG_ALIGN(h->nlmsg_len));
        }
    }
    close(sock);
    return err;
}

bool XDeviceNetwork_setInterfaceStaticIpv6(uint32_t ifIndex,
                                           const char* ipv6Address,
                                           int prefixLength,
                                           const char* ipv6Gateway)
{
#if defined(__ANDROID__)
    /* 安卓：AOSP 的 WiFi 静态 IP（StaticIpConfiguration）只支持 v4 地址，
     * 系统 WiFi 设置页同样没有静态 IPv6 选项——系统级不支持，如实拒绝。
     * 平台实现见 Drive/Android/Device/Network/XDeviceNetwork_android.c。 */
    return XAndroidNetwork_setStaticIpv6(ifIndex, ipv6Address,
                                          prefixLength, ipv6Gateway);
#else
    uint8_t addr6[16];
    uint8_t gw6[16];
    char reqBuf[512];
    struct nlmsghdr* nlh;
    struct ifaddrmsg* ifa;
    struct rtmsg* rtm;
    struct rtattr* rta;
    int nlLen;
    bool haveGw = false;
    if (!ipv6Address ||
        inet_pton(AF_INET6, ipv6Address, addr6) != 1)
        return false;
    if (prefixLength < 0 || prefixLength > 128) prefixLength = 64;
    haveGw = (ipv6Gateway && ipv6Gateway[0] &&
              inet_pton(AF_INET6, ipv6Gateway, gw6) == 1);

    /* 地址: RTM_NEWADDR(IFA_LOCAL+IFA_ADDRESS, prefix)。 */
    XMemset(reqBuf, 0, sizeof(reqBuf));
    nlh = (struct nlmsghdr*)reqBuf;
    nlh->nlmsg_type = RTM_NEWADDR;
    nlh->nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_REPLACE;
    ifa = (struct ifaddrmsg*)NLMSG_DATA(nlh);
    ifa->ifa_family = AF_INET6;
    ifa->ifa_prefixlen = (unsigned char)prefixLength;
    ifa->ifa_index = ifIndex;
    ifa->ifa_scope = 0;
    nlLen = NLMSG_LENGTH(sizeof(*ifa));
    rta = (struct rtattr*)((char*)nlh + NLMSG_ALIGN(nlLen));
    rta->rta_type = IFA_LOCAL;
    rta->rta_len = RTA_LENGTH(16);
    XMemcpy(RTA_DATA(rta), addr6, 16);
    nlLen = NLMSG_ALIGN(nlLen) + RTA_ALIGN(rta->rta_len);
    rta = (struct rtattr*)((char*)nlh + NLMSG_ALIGN(nlLen));
    rta->rta_type = IFA_ADDRESS;
    rta->rta_len = RTA_LENGTH(16);
    XMemcpy(RTA_DATA(rta), addr6, 16);
    nlLen = NLMSG_ALIGN(nlLen) + RTA_ALIGN(rta->rta_len);
    nlh->nlmsg_len = nlLen;
    if (xdevnet_nl_talk(nlh) != 0) return false;

    /* 网关: RTM_NEWROUTE 默认路由(dst=/0, RTA_GATEWAY)。 */
    if (haveGw) {
        XMemset(reqBuf, 0, sizeof(reqBuf));
        nlh = (struct nlmsghdr*)reqBuf;
        nlh->nlmsg_type = RTM_NEWROUTE;
        nlh->nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE |
                           NLM_F_REPLACE;
        rtm = (struct rtmsg*)NLMSG_DATA(nlh);
        rtm->rtm_family = AF_INET6;
        rtm->rtm_dst_len = 0;
        rtm->rtm_src_len = 0;
        rtm->rtm_table = RT_TABLE_MAIN;
        rtm->rtm_protocol = RTPROT_STATIC;
        rtm->rtm_scope = RT_SCOPE_UNIVERSE;
        rtm->rtm_type = RTN_UNICAST;
        nlLen = NLMSG_LENGTH(sizeof(*rtm));
        rta = (struct rtattr*)((char*)nlh + NLMSG_ALIGN(nlLen));
        rta->rta_type = RTA_GATEWAY;
        rta->rta_len = RTA_LENGTH(16);
        XMemcpy(RTA_DATA(rta), gw6, 16);
        nlLen = NLMSG_ALIGN(nlLen) + RTA_ALIGN(rta->rta_len);
        rta = (struct rtattr*)((char*)nlh + NLMSG_ALIGN(nlLen));
        rta->rta_type = RTA_DST;
        rta->rta_len = RTA_LENGTH(16);
        XMemset(RTA_DATA(rta), 0, 16);
        nlLen = NLMSG_ALIGN(nlLen) + RTA_ALIGN(rta->rta_len);
        nlh->nlmsg_len = nlLen;
        if (xdevnet_nl_talk(nlh) != 0) return false;
    }
    return true;
#endif /* __ANDROID__ */
}

#endif /* XNETWORK_USE_PLATFORM_API && POSIX */
