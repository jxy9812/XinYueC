// XAbstractSocket.c
// Copyright (C) 2026 Your Project Authors
// SPDX-License-Identifier: MIT OR LGPL-3.0-only

#include "XAbstractSocket.h"
#include "XDeviceNetwork.h"
#include "XIODevice_Protected.h"   /* XIODevice_open / XIODevice_bytesAvailable（非虚基类实现） */
#include "XMemory.h"
#include "XString.h"
#include "XStringUtils.h"   /* XSnprintf：bind 失败错误串要带平台码 */
#include "XVariant.h"
#include "XVariantList.h"
#include "XIODevicePrivate.h"
#include "XDateTime.h"
#include "XEvent.h"
#include "XCoreApplication.h"
#include "XEventLoop.h"
#include "XRingBuffer.h"
#include "XNetworkProxyHandshake.h"
#include "XHostInfo.h"
#include <string.h>
#include <stdlib.h>
#include <assert.h>
#include <errno.h>
#if XNETWORK_ON
#if XNETWORK_ABSTRACT_SOCKET_ON

/* SocketType 转换：XAbstractSocket_SocketType -> XDeviceNetworkSocketType */
static XDeviceNetworkSocketType toNetworkSockType(XAbstractSocket_SocketType type)
{
    return (type == XAbstractSocket_UdpSocket) ? XDeviceNetwork_Udp : XDeviceNetwork_Tcp;
}

/* Protocol 转换：XAbstractSocket_NetworkLayerProtocol -> XDeviceNetworkProtocol */
static XDeviceNetworkProtocol toNetworkProtocol(XAbstractSocket_NetworkLayerProtocol protocol)
{
    switch (protocol) {
    case XAbstractSocket_IPv4Protocol: return XDeviceNetwork_IPv4;
    case XAbstractSocket_IPv6Protocol: return XDeviceNetwork_IPv6;
    default: return XDeviceNetwork_Any;
    }
}

static XFd socketDeviceFd(const XAbstractSocket* socket)
{
    return socket ? socket->m_deviceFd : XFD_INVALID;
}

/* =========================================================================
 * 私有数据（PIMPL）：引擎批搬运游标
 * =========================================================================
 * [2026-12-13] 这些字段**不放公共结构体**：本仓 ninja 没有头文件依赖，
 * 给 XAbstractSocket 加字段会让未重编的 TU 继续用旧 sizeof 分配（XTcpSocket/
 * XUdpSocket 按值内嵌）⇒ XAbstractSocket_init 越界写 ⇒ 堆损坏（AGENTS 2026-11-14
 * 实锅同款）。放 d_ptr 指向的堆块里，结构体布局与改动前逐字节一致，增删
 * 本组状态不再要求全量重编。
 * 语义：drainOffset=当前平台批次已搬进读环的字节数；drainBatch=该游标所属
 * 批次长度（识别新批次）；drainPending=本批未搬完（禁止 ContinueRead，
 * 否则平台展示槽被下一批覆写）。d_ptr 为 NULL（分配失败/极端环境）时退化为
 * 「无游标」= 只要 reserve 成功就整段搬完并 ContinueRead。
 */
struct XAbstractSocketPrivate {
    size_t drainOffset;
    size_t drainBatch;
    bool drainPending;
    /* [2026-12-13] 本批已由 **非事件路径**（readData）完整搬进读环，但对应的
     * SOCK_ACT 事件还没送达（ContinueRead 被驱动器的在飞读守卫挡回、平台
     * finishedBytes 未清零）。迟到的事件**不能再搬第二遍**——重复整批会让
     * 接收端文件 DATA 偏移错位 → 协议违例/会话复位。事件路径看到本标志且
     * 批长一致时只补收尾（重挂读），清标志后不再搬。 */
    bool drainDone;
};

static struct XAbstractSocketPrivate* socketPriv(const XAbstractSocket* socket)
{
    return socket ? socket->d_ptr : NULL;
}

static size_t socketDrainOffset(const XAbstractSocket* socket)
{
    const struct XAbstractSocketPrivate* p = socketPriv(socket);
    return p ? p->drainOffset : 0;
}

static size_t socketDrainBatch(const XAbstractSocket* socket)
{
    const struct XAbstractSocketPrivate* p = socketPriv(socket);
    return p ? p->drainBatch : 0;
}

static bool socketDrainPending(const XAbstractSocket* socket)
{
    const struct XAbstractSocketPrivate* p = socketPriv(socket);
    return p ? p->drainPending : false;
}

static void socketDrainReset(XAbstractSocket* socket)
{
    struct XAbstractSocketPrivate* p = socketPriv(socket);
    if (!p)
        return;
    p->drainBatch = 0;
    p->drainOffset = 0;
    p->drainPending = false;
    p->drainDone = false;
}

static bool socketGetBoolProperty(const XAbstractSocket* socket, XDeviceProperty property, bool* value)
{
    XVariant result;
    if (!socket || !value || socketDeviceFd(socket) == XFD_INVALID) return false;
    /* 桶规约: 必须走 XVariant_init(建 vtable)+setValue_null(经 XClassDeinit
     * 释放值槽)。旧 memset+XVariant_clear 组合只清内容不释放——ASan 实测
     * 每次 getProperty 泄漏值槽堆块(远程会话统计采样随时长无上限增长)。
     * 【真机修复 2026-10-04】init 前必须 memset: XVariant_init 对传入结构
     * 自带「旧 m_data 防御性释放」(XVariant.c:88-92), 未初始化栈对象该字段
     * 为栈残影——armel Release(-O3) 热栈槽残留陈旧非空指针, init 内直接
     * XFree_System(垃圾指针) → glibc "free(): invalid pointer" 启动即崩
     * (Debug 栈区恰逢全零故不现形; 真机复验: 5 处补 memset 后干净监听)。 */
    XMemset(&result, 0, sizeof(result));
    XVariant_init(&result, NULL, 0, XVariantType_NULL);
    if (!XDevice_getProperty(socketDeviceFd(socket), property, &result)) {
        XVariant_setValue_null(&result);
        return false;
    }
    *value = XVariant_toBool(&result);
    XVariant_setValue_null(&result);
    return true;
}

static bool socketGetSizeProperty(const XAbstractSocket* socket, XDeviceProperty property, size_t* value)
{
    XVariant result;
    if (!socket || !value || socketDeviceFd(socket) == XFD_INVALID) return false;
    XMemset(&result, 0, sizeof(result)); /* fix(r7crash): 见 socketGetBoolProperty 真机修复注。 */
    XVariant_init(&result, NULL, 0, XVariantType_NULL);
    if (!XDevice_getProperty(socketDeviceFd(socket), property, &result)) {
        XVariant_setValue_null(&result);
        return false;
    }
    *value = XVariant_toSize_t(&result);
    XVariant_setValue_null(&result);
    return true;
}

static bool socketControlEvent(XAbstractSocket* socket, XEvent* event)
{
    XVarList* input;
    bool ok;
    if (!socket || !event || socketDeviceFd(socket) == XFD_INVALID) return false;
    input = XVarList_Create(XVar(XEvent*, event));
    if (!input) return false;
    ok = XDevice_control(socketDeviceFd(socket), XDeviceNetworkCommand_HandleEvent, input, NULL);
    XVarList_delete(input);
    return ok;
}

static bool socketControlNoArgs(XAbstractSocket* socket, XDeviceNetworkCommand command)
{
    return socket && socketDeviceFd(socket) != XFD_INVALID &&
        XDevice_control(socketDeviceFd(socket), command, NULL, NULL);
}

static const char* socketReadBuffer(XAbstractSocket* socket)
{
    const char* buffer = NULL;
    XVarList* output;
    bool ok;
    if (!socket || socketDeviceFd(socket) == XFD_INVALID) return NULL;
    output = XVarList_Create(XVar(const char*, buffer));
    if (!output) return NULL;
    ok = XDevice_control(socketDeviceFd(socket), XDeviceNetworkCommand_GetReadBuffer, NULL, output);
    if (ok) {
        XVarList_start(output);
        buffer = XVarList_arg(output, const char*);
    }
    XVarList_delete(output);
    return buffer;
}

/**
 * @brief 平台后端已收妥、尚未搬进本层读环的字节数 + 内核仍待读的字节数
 *        （本框架的「引擎缓冲」两部分）。
 * @details Qt 6.8 `QAbstractSocket::bytesAvailable()` =
 *          `QIODevice::bytesAvailable() + socketEngine->bytesAvailable()`
 *          （qabstractsocket.cpp:1755-1767）；原生引擎的后者是
 *          `nativeBytesAvailable()` = `ioctl(FIONREAD)`
 *          （qnativesocketengine_unix.cpp:768-787 /
 *          Windows 侧 `ioctlsocket(FIONREAD)`）。本框架的「引擎」是
 *          XDeviceNetwork，同一事实被拆成两笔**互不重叠**的量：
 *          ① `ReadFinishedBytes`——异步读完成把数据搬进平台侧展示缓冲、
 *             尚未由本层搬进读环的那一批；
 *          ② `PendingReadBytes`（§B15）——**仍在内核里**、尚未被任何一次
 *             异步读交付的字节（各后端分别走 `ioctl(FIONREAD)` /
 *             `ioctlsocket(FIONREAD)`；lwIP 无此信息恒 0）。
 *          完成包已入队、SOCK_ACT 尚未派发的窗口里只查读环会得到「假 EOF」
 *          （read 返回 0 且 atEnd() 为 true，数据被丢——对齐台账
 *          gaps #27/#28）；只有 ② 在飞（读请求已提交、数据刚到内核）时
 *          同样会假 EOF，故两笔都计入。
 * @note `readPaused` 时该批数据**已经**搬进读环、平台展示槽尚未释放
 *       （背压路径故意不调 ContinueRead），此时叠加 ① 会重复计数；② 亦
 *       按既有背压契约**不叠加**（背压期只回答「读环里真能读走多少」）。
 * @note 后端若在 `ContinueRead` 后**不**清零 `ReadFinishedBytes`（win32-select
 *       的该字段语义是「最近一次交付字节数」），读环之外无法区分「新批次」
 *       与「已搬过的旧批次」；这类后端由 socketDrainEngineReadBuffer 探测后
 *       置 `m_engineCountSticky`，本函数对 ① 退回「只认读环」（即不叠加），
 *       宁可保留旧语义也不重复投递同一段数据。② 与 sticky 无关（它从不被
 *       搬移/清零），照常叠加。
 * @note ② 是**下界**语义（Qt 对 Unix 域套接字同样注明 FIONREAD
 *       "gives shorter than true amounts"）：它只会少报不会多报。因此
 *       「②>0 但 read() 当次返回 0」在本框架里可能出现（内核数据必须经
 *       一次异步读完成才进读环，而本框架的 `XDeviceNetwork_socketRead`
 *       只从读环取数）——`atEnd()` 语义（读到 0 且 bytesAvailable 为 0）
 *       由此不再误判为 EOF，这正是 Qt 侧 FIONREAD 的用途。
 */
static int64_t socketEngineBytesAvailable(const XAbstractSocket* self)
{
    size_t finished = 0;
    size_t pending = 0;
    int64_t total = 0;
    if (!self || self->readPaused) return 0;
    /* ① 平台展示槽里那一批（sticky 后端不叠加，见上注）。 */
    if (!self->m_engineCountSticky &&
        socketGetSizeProperty(self, (XDeviceProperty)XDeviceNetworkProperty_ReadFinishedBytes,
                              &finished)) {
        /* 0 = 平台已释放展示槽；等于已消费字节数 = 已搬过的旧批次。 */
        if (finished != 0 && (int64_t)finished != self->m_engineConsumedBytes) {
            int64_t extra = (int64_t)finished;
            /* [2026-12-13] 批次搬运中断（读环扩容失败）时，前缀已进读环：
             * 平台侧待搬只剩 finished - 已搬偏移，不能再把前缀重复计入。 */
            if (socketDrainPending(self) && finished == socketDrainBatch(self))
                extra -= (int64_t)socketDrainOffset(self);
            if (extra > 0)
                total += extra;
        }
    }
    /* ② 内核待读（§B15 FIONREAD 口径；后端不支持时属性查询失败 ⇒ 0）。 */
    if (socketGetSizeProperty(self, (XDeviceProperty)XDeviceNetworkProperty_PendingReadBytes,
                              &pending))
        total += (int64_t)pending;
    return total;
}

/**
 * @brief [test-only] 消费一次性读侧故障注入 XNET_TEST_DRAIN_FAIL_ONCE。
 * @details 质量门禁用它确定性命中「平台批次未搬完 → 保留断点（不
 *          ContinueRead）→ readyRead 重试从断点续搬」路径。不设该环境
 *          变量时对产品零影响（XLinkQualityTest §5.6）。
 */
static bool socketTestConsumeDrainFailOnce(void)
{
#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__)
    const char* v = getenv("XNET_TEST_DRAIN_FAIL_ONCE");
    if (!v || v[0] == '\0')
        return false;
#if defined(_WIN32)
    (void)_putenv_s("XNET_TEST_DRAIN_FAIL_ONCE", "");
#else
    (void)unsetenv("XNET_TEST_DRAIN_FAIL_ONCE");
#endif
    return true;
#else
    /* 无 POSIX 环境变量的嵌入式平台：不提供注入（产品路径零影响）。 */
    return false;
#endif
}

/**
 * @brief 一批数据已在读环后的统一收尾（背压判定 / 重挂读 / 后端清零探测）。
 * @param self 套接字。
 * @param bytesTransferred 刚搬完的平台批次长度。
 * @param fromEvent true=本次由 SOCK_ACT 读完成事件驱动。
 * @return bytesTransferred（供事件处理器判断本批有新数据可分发给应用）。
 * @note 同时维护「迟到事件防重搬」标记：只有**非事件路径**（readData）且
 *       ContinueRead 被驱动器在飞读守卫挡回（probe 看到 finishedBytes 未清零、
 *       且此前不是已知 sticky 后端）时，才标记本批已搬完（drainDone=true）；
 *       事件路径/清零后端一律清标记。这样既不会把迟到事件重搬第二遍，也
 *       不会把「新到的同长批次」误当已搬完而漏搬。
 */
static int64_t socketDrainFinish(XAbstractSocket* self, size_t bytesTransferred,
                                 bool fromEvent)
{
    size_t afterContinue = 0;
    bool wasSticky;
    struct XAbstractSocketPrivate* dp;

    if (!self) return 0;
    dp = self->d_ptr;
    wasSticky = self->m_engineCountSticky;
    if (dp) {
        dp->drainOffset = 0;
        dp->drainPending = false;
    }
    self->m_engineConsumedBytes = (int64_t)bytesTransferred;
    /* 数据已在读环：按 setReadBufferSize 的背压语义决定是否重挂读
     * （qabstractsocket.cpp:616-622）。上限判断用**非虚**的基类
     * bytesAvailable——此刻平台展示槽尚未释放，走虚表会把这批再算一遍。 */
    if (self->readBufferSize > 0 &&
        XIODevice_bytesAvailable((XIODevice*)self) >= self->readBufferSize) {
        self->readPaused = true;
    } else {
        socketControlNoArgs(self, XDeviceNetworkCommand_ContinueRead);
        /* 探测后端是否在释放展示槽时清零计数：清零的是「每完成一批」语义
         * （POSIX / IOCP），下一批即使与上一批等长也能识别；不清零的
         * 后端（win32-select）标记为 sticky，读环之外不再叠加待读字节。 */
        if (socketGetSizeProperty(self, (XDeviceProperty)XDeviceNetworkProperty_ReadFinishedBytes,
                                  &afterContinue) && afterContinue == 0) {
            self->m_engineConsumedBytes = 0;
            /* 清零后端不存在 sticky 语义；若曾在「ContinueRead 被在飞读守卫
             * 挡回」的提前搬运里被误判为 sticky（probe 看到未清零的旧值），
             * 这里复位，避免此后 readData 永远不再搬平台批次。 */
            self->m_engineCountSticky = false;
        } else {
            self->m_engineCountSticky = true;
        }
    }
    /* 迟到事件防重搬标记（见 @note）：仅「非事件路径 + ContinueRead 被在飞
     * 读挡回 + 此前不是已知 sticky 后端」才成立。事件路径一律清标记。 */
    if (dp) {
        dp->drainDone = (!fromEvent && !wasSticky && afterContinue != 0);
    }
    return (int64_t)bytesTransferred;
}

/**
 * @brief 把平台侧已收妥的一批数据搬进当前读通道的读环（引擎 → 读缓冲）。
 * @details 对应 Qt 引擎读缓冲的「内核 → QIODevice 读缓冲」那一步。readData
 *          与 SOCK_ACT 处理器共用本函数，保证 `bytesAvailable()` 报告的
 *          待读字节**真的能被 read 取到**（否则会出现「bytesAvailable>0 但
 *          read 返回 0」的伪可读）。
 * @param self 套接字。
 * @param fromEvent true 表示调用方是 SOCK_ACT 读完成处理器——此刻平台刚
 *        投递新批次，`ReadFinishedBytes` 必是本批大小，不做「旧批次」判定。
 * @return 本次真正搬入读环的字节数；无待搬数据、背压中或分配失败返回 0。
 * @note 读环扩容可能失败：此时**一个字节都不写**、保留平台缓冲（fail-closed），
 *       分批断点记在 PIMPL 的 drainOffset，下次从断点续搬；`ContinueRead` 只在
 *       整批搬完后调用（释放平台展示槽并重挂下一次读），顺序不变、不重不丢。
 */
static int64_t socketDrainEngineReadBuffer(XAbstractSocket* self, bool fromEvent)
{
    size_t bytesTransferred = 0;
    size_t need;
    size_t written = 0;
    size_t offset;
    const char* readBuf;
    int channel;
    struct XRingBuffer* rb;
    struct XAbstractSocketPrivate* dp;

    if (!self || !self->base.m_d) return 0;
    dp = self->d_ptr;
    if (self->readPaused) return 0;   /* 该批已在读环里，见 socketEngineBytesAvailable 注 */
    if (self->m_engineCountSticky && !fromEvent
        && !(dp && dp->drainPending)) {
        /* [2026-12-13 评审 6 轮·恢复路径可达性] 「旧批次」判定不是「什么都
         * 不做」的许可：驱动侧 ContinueRead 幂等（真在飞/真空闲直接返回），
         * 且能把「完成已落上下文、事件却被调度层丢弃」的停摆经计时看门狗
         * 重投事件（见 XDeviceNetwork_posix.c 的 socketContinueRead）。
         * 旧实现在这里直接返回 0 ⇒ 应用每次读空（readData 走本函数的
         * sticky 分支）都不再调 ContinueRead ⇒ 恢复永不触发 ⇒ sticky 把
         * 读链锁死到会话静默超时（门禁实测：rx 停在最初几帧、tx 全受理、
         * protoErr=0，随后 session gone）。 */
        socketControlNoArgs(self, XDeviceNetworkCommand_ContinueRead);
        return 0;
    }
    if (!socketGetSizeProperty(self, (XDeviceProperty)XDeviceNetworkProperty_ReadFinishedBytes,
                               &bytesTransferred) || bytesTransferred == 0) {
        /* [2026-12-13 读链防断·评审 3 轮] 没有可搬的完成包时也确保读链上
         * 仍有在飞 RECV。驱动侧的 socketContinueRead 是幂等的（已有在飞读
         * 直接返回），所以这里无条件续挂不会双 RECV；但一旦某次漏挂（事件
         * 丢失/时序错位），没有本行就永远不会再有读完成 → 发送端窗口填满、
         * 双方空转到 idle timeout（门禁实测 tx 已全部受理、rx 只有最初几帧，
         * session/protoErr 均正常）。
         * [2026-12-13 评审 4 轮] 但「本批未搬完」（drainPending）时绝不能
         * 续挂：平台展示槽会被下一批覆写，余量丢失；由 drain 完成后自行
         * 重挂（同其它 ContinueRead 点）。 */
        if (!socketDrainPending(self))
            socketControlNoArgs(self, XDeviceNetworkCommand_ContinueRead);
        return 0;
    }
    /* [test-only 2026-12-13] 一次性注入「读环扩容失败」：本批第一次搬运
     * fail-closed（不写读环、保留平台批次、禁止 ContinueRead）。此后由
     * readyRead 触发的读路径重试 drain，必须能从中断点续搬且逐字节一致。 */
    if (socketTestConsumeDrainFailOnce()) {
        if (dp) {
            dp->drainBatch = bytesTransferred;
            dp->drainOffset = 0;
            dp->drainPending = true;
            dp->drainDone = false;
        }
        self->m_engineConsumedBytes = 0;
        return 0;
    }
    /* [2026-12-13 迟到事件防重搬] 本批已由非事件路径（readData）提前完整
     * 搬入读环、但对应 SOCK_ACT 尚未送达（ContinueRead 当时被驱动器的在飞
     * 读守卫挡回 ⇒ 平台 finishedBytes 未清零、consumed 仍==批长）。迟到的
     * 事件**绝不能再写第二遍**：重复整批会让接收端文件 DATA 偏移错位/协议
     * 违例（服务端定时器 pump 与 socket 完成同批投递时最容易命中）。 */
    if (dp && dp->drainDone && dp->drainBatch == bytesTransferred) {
        if (!fromEvent)
            return 0;                 /* 已搬完的旧批，重复读不再搬 */
        dp->drainDone = false;        /* 迟到事件：只补收尾，不搬 */
        return socketDrainFinish(self, bytesTransferred, true);
    }
    /* [2026-12-13 引擎批搬运游标] 批次识别：长度变化 = 平台换了新一批
     * （旧游标作废）。正常路径「未搬完不 ContinueRead」保证同一游标期间
     * 平台展示槽不会被覆写，故同长度一定是同一批。 */
    if (dp && bytesTransferred != dp->drainBatch) {
        dp->drainBatch = bytesTransferred;
        dp->drainOffset = 0;
        dp->drainPending = false;
        dp->drainDone = false;
    }
    if (!fromEvent && (int64_t)bytesTransferred == self->m_engineConsumedBytes
        && (!dp || dp->drainOffset == 0))
        return 0;                     /* 已搬过的旧批次（后端不清零），不再重复搬 */
    readBuf = socketReadBuffer(self);
    channel = XIODevice_currentReadChannel((XIODevice*)self);
    rb = XIODevicePrivate_getOrCreateReadBuffer(self->base.m_d, channel);
    if (!rb || !readBuf) {
        /* 读环/平台缓冲不可用：整批保留在平台侧，不 ContinueRead，下轮重试。 */
        if (dp)
            dp->drainPending = true;
        return 0;
    }
    /* 防御：断点不可能超过批长（批次变化时已在上面归零）。
     * 若仍出现（内存损坏/后端异常），按「从头搬」处理并保留整批。 */
    if (dp && dp->drainOffset > bytesTransferred)
        dp->drainOffset = 0;
    offset = dp ? dp->drainOffset : 0;
    need = bytesTransferred - offset;
    if (need > 0) {
        /* [2026-12-13 余字节不丢根修] 先预扩容再整段写入：XRingBuffer_write
         * 在扩容分配失败时会「写一半、返回部分」，旧实现把这种部分写直接
         * 当整批已搬并 ContinueRead ⇒ 平台展示槽被下一批覆写，未写入的
         * 余字节**静默丢失**（读侧帧流自此错位）。现在：容量不足就一个
         * 字节都不写、保留平台缓冲（fail-closed）；写入短了保留断点，
         * 下次从 readBuf + offset 续搬——顺序不变、不重不丢。 */
        if (XRingBuffer_reserve(rb, need) < need) {
            if (dp)
                dp->drainPending = true;
            return 0;
        }
        written = XRingBuffer_write(rb, readBuf + offset, need);
        if (dp) {
            dp->drainOffset += written;
            if (written < need) {
                /* 防御分支（预扩容后正常不可达）：保留断点，绝不丢余量。 */
                dp->drainPending = true;
                return (int64_t)written;
            }
        } else if (written < need) {
            /* 无 PIMPL 游标（分配失败）：无法续搬 ⇒ 本批不回读环、也不
             * ContinueRead（调用方按 bytesAvailable 仍能看到平台批次）。 */
            return (int64_t)written;
        }
    }
    /* 整批已入读环：统一收尾（背压/重挂读/后端清零探测；迟到事件防重搬
     * 标记由 socketDrainFinish 依「非事件 + ContinueRead 是否被挡回」判定）。 */
    return socketDrainFinish(self, bytesTransferred, fromEvent);
}

static void socketCloseDevice(XAbstractSocket* socket)
{
    if (!socket || socketDeviceFd(socket) == XFD_INVALID) return;
    XDevice_close(socket->m_deviceFd);
    socket->m_deviceFd = XFD_INVALID;
}

static XFd socketOpenDevice(XAbstractSocket* socket, XDeviceNetworkOpenOptions* options, int* error)
{
    XFd fd;
    if (!socket || !options) return XFD_INVALID;
    socketCloseDevice(socket);
    options->m_owner = socket;
    fd = XDevice_open(XDeviceType_Socket, &options->m_base, error);
    if (fd != XFD_INVALID)
        socket->m_deviceFd = fd;
    return fd;
}

// ==================== 内部辅助函数声明 ====================
static void VXAbstractSocket_deinit(XAbstractSocket* sock);
static bool VXAbstractSocket_open(XAbstractSocket* self, XIODeviceBaseMode mode);
static void VXAbstractSocket_close(XAbstractSocket* self);
static int64_t VXAbstractSocket_readData(XAbstractSocket* self, char* data, int64_t maxlen);
static int64_t VXAbstractSocket_writeData(XAbstractSocket* self, const char* data, int64_t len);
static bool VXAbstractSocket_isSequential(const XAbstractSocket* self);
/* BytesAvailable 重载（引擎待读字节 + 读环），AtEnd **不重载**——Qt 的
 * QAbstractSocket 也没有 atEnd 重载，它继承 QIODevice::atEnd，而后者调
 * 虚函数 bytesAvailable()（qiodevice.cpp:910-920）。 */
static int64_t VXAbstractSocket_bytesAvailable(const XAbstractSocket* self);
static bool VXAbstractSocket_waitForReadyRead(XAbstractSocket* self, int msecs);
static bool VXAbstractSocket_waitForBytesWritten(XAbstractSocket* self, int msecs);
static int64_t VXAbstractSocket_pos(const XAbstractSocket* self);
static int64_t VXAbstractSocket_size(const XAbstractSocket* self);
static bool VXAbstractSocket_seek(XAbstractSocket* self, int64_t pos);
static bool VXAbstractSocket_reset(XAbstractSocket* self);
static int64_t VXAbstractSocket_readLineData(XAbstractSocket* self, char* data, int64_t maxlen);
static int64_t VXAbstractSocket_skipData(XAbstractSocket* self, int64_t maxSize);
static bool VXAbstractSocket_event(XAbstractSocket* self, XEvent* e);
/* 主机名解析 / 断开收尾（实现在 ConnectToHost 之前） */
static void socketCancelHostLookup(XAbstractSocket* self);
static bool socketWriteIdle(const XAbstractSocket* self);
static void socketFinishDisconnectIfIdle(XAbstractSocket* self);
static bool socketStartConnect(XAbstractSocket* self, const XHostAddress* address,
                               uint16_t port, XIODeviceBaseMode mode,
                               XAbstractSocket_NetworkLayerProtocol protocol);
static void socketCompleteHostLookup(XAbstractSocket* self);
// --- XAbstractSocket 特有虚函数（默认实现）---
static void VXAbstractSocket_Resume(XAbstractSocket* self);
static bool VXAbstractSocket_Bind(XAbstractSocket* self, const XHostAddress* address, uint16_t port, XAbstractSocket_BindMode mode);
static void VXAbstractSocket_ConnectToHost(XAbstractSocket* self, const char* hostName, uint16_t port, XIODeviceBaseMode mode, XAbstractSocket_NetworkLayerProtocol protocol);
static void VXAbstractSocket_DisconnectFromHost(XAbstractSocket* self);
static intptr_t VXAbstractSocket_SocketDescriptor(const XAbstractSocket* self);
static bool VXAbstractSocket_SetSocketDescriptor(XAbstractSocket* self, intptr_t socketDescriptor, XAbstractSocket_SocketState state, XIODeviceBaseMode openMode);
static void VXAbstractSocket_SetSocketOption(XAbstractSocket* self, XAbstractSocket_SocketOption option, const XVariant* value);
static XVariant* VXAbstractSocket_SocketOption(XAbstractSocket* self, XAbstractSocket_SocketOption option);
static void VXAbstractSocket_SetReadBufferSize(XAbstractSocket* self, int64_t size);
static bool VXAbstractSocket_WaitForConnected(XAbstractSocket* self, int msecs);
static bool VXAbstractSocket_WaitForDisconnected(XAbstractSocket* self, int msecs);
// ==================== 虚函数表初始化 ====================
XVtable* XAbstractSocket_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XAbstractSocket)
    // 继承 XIODevice 的虚表
    XVTABLE_INHERIT_XCLASS(XIODevice);
    // 添加 XAbstractSocket 特有虚函数
    void* table[] = {
        VXAbstractSocket_Resume,
        VXAbstractSocket_Bind,
        VXAbstractSocket_ConnectToHost,
        VXAbstractSocket_DisconnectFromHost,
        VXAbstractSocket_SocketDescriptor,
        VXAbstractSocket_SetSocketDescriptor,
        VXAbstractSocket_SetSocketOption,
        VXAbstractSocket_SocketOption,
        VXAbstractSocket_SetReadBufferSize,
        VXAbstractSocket_WaitForConnected,
        VXAbstractSocket_WaitForDisconnected
    };
    XVTABLE_ADD_FUNC_LIST_DEFAULT(table);
        // 重载关键虚函数
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXAbstractSocket_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Open, VXAbstractSocket_open);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Close, VXAbstractSocket_close);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_ReadData, VXAbstractSocket_readData);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_WriteData, VXAbstractSocket_writeData);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_IsSequential, VXAbstractSocket_isSequential);
    /* `EXIODevice_BytesAvailable` 重载：对齐 Qt 6.8
     * `QAbstractSocket::bytesAvailable()`（qabstractsocket.cpp:1755-1767）
     * = `QIODevice::bytesAvailable()` + `socketEngine->bytesAvailable()`。
     * 实现里调**非虚**的 `XIODevice_bytesAvailable()` 取基类部分——调
     * `XIODevice_bytesAvailable_base` 会经虚表回到本类自身形成无限递归
     * （历史实测栈溢出），这正是此前不敢重载的原因（对齐台账 gaps #28）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_BytesAvailable, VXAbstractSocket_bytesAvailable);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_WaitForReadyRead, VXAbstractSocket_waitForReadyRead);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_WaitForBytesWritten, VXAbstractSocket_waitForBytesWritten);
    /* `EXIODevice_AtEnd` 不重载：对齐 Qt——QAbstractSocket 没有 atEnd 重载，
     * 基类 QIODevice::atEnd 的判据是「缓冲空且 bytesAvailable()==0」，而
     * bytesAvailable 已是上面的重载（含引擎待读字节），因此「内核有数据
     * 但未预读」不再被误判成 EOF（对齐台账 gaps #27）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Pos, VXAbstractSocket_pos);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Size, VXAbstractSocket_size);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Seek, VXAbstractSocket_seek);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Reset, VXAbstractSocket_reset);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_ReadLineData, VXAbstractSocket_readLineData);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_SkipData, VXAbstractSocket_skipData);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VXAbstractSocket_event);

        XCLASS_SHOW_SIZE_DEFAULT(XAbstractSocket);
        return XVTABLE_DEFAULT;
}

// ==================== 析构函数 ====================
static void VXAbstractSocket_deinit(XAbstractSocket* sock)
{
    if (!sock) return;
    XCoreApplication_processEvents(XEventLoop_AllEvents);
    XCoreApplication_sendPostedEvents(sock, 0);
    socketCloseDevice(sock);

    // 清理自身资源
    if (sock->errorString) {
        XClassDelete(sock->errorString);
        sock->errorString = NULL;
    }
    if (sock->peerName) {
        XClassDelete(sock->peerName);
        sock->peerName = NULL;
    }
    if (sock->protocolTag) {
        XClassDelete(sock->protocolTag);
        sock->protocolTag = NULL;
    }
    /* 在途主机名解析：撤销待处理事件并释放目标名（不遗留悬空事件）。 */
    if (sock->hostLookupPending) {
        XCoreApplication_removePostedEvents((XObject*)sock, XEVENT_TYPE_HOST_LOOKUP);
        sock->hostLookupPending = false;
    }
    if (sock->lookupHostName) {
        XClassDelete(sock->lookupHostName);
        sock->lookupHostName = NULL;
    }
    // 释放代理配置资源
    XClassDeinit(&sock->proxy);
    // 释放代理握手上下文
    if (sock->proxyHandshakeCtx) {
        XNetworkProxyHandshake_destroyContext(sock->proxyHandshakeCtx);
        sock->proxyHandshakeCtx = NULL;
    }
    // 释放地址对象
    XClassDeinit((XHostAddress*)&sock->localAddress);
    XClassDeinit((XHostAddress*)&sock->peerAddress);
    // 调用父类析构（XIODevice → XObject → XClass）
    XClass_Deinit_Parent(XIODevice, sock);
    /* [2026-12-13 PIMPL] 释放引擎批搬运游标私有块（与 init 成对；放在父类
     * 析构之后——父类析构若经虚表回调读取 d_ptr 时不至于悬空）。 */
    if (sock->d_ptr) {
        XFree_System(sock->d_ptr);
        sock->d_ptr = NULL;
    }
}

// ==================== 初始化函数 ====================
void XAbstractSocket_init(XAbstractSocket* sock, XAbstractSocket_SocketType type)
{
    if (!sock) return;

    // 初始化父类 XIODevice
    XIODevice_init((XIODevice*)sock);
    XClassGetVtable(sock) = XAbstractSocket_class_init();

    // 初始化自身字段
    sock->socketType = type;
    sock->state = XAbstractSocket_UnconnectedState;
    sock->error = XAbstractSocket_UnknownSocketError;
    sock->errorString = NULL;
    XHostAddress_init(&sock->localAddress);
    XHostAddress_setAddressSpecial(&sock->localAddress, XHostAddress_NullSpecial);
    sock->localPort = 0;
    XHostAddress_init(&sock->peerAddress);
    XHostAddress_setAddressSpecial(&sock->peerAddress, XHostAddress_NullSpecial);
    sock->peerPort = 0;
    sock->peerName = NULL;
    sock->readBufferSize = -1; // 无限制
    sock->m_engineConsumedBytes = 0; // 尚未搬过平台批次
    sock->m_engineCountSticky = false; // 未知后端语义，首次释放后探测
    sock->m_pauseMode = XAbstractSocket_PauseNever;
    sock->autoDeleteOnDisconnect = false;
    sock->isValidFlag = false;
    sock->disconnectPending = false;
    sock->readPaused = false;
    sock->hostLookupPending = false;
    sock->lookupEmitHostFound = true;
    sock->lookupHostName = NULL;
    sock->lookupPort = 0;
    sock->lookupMode = (int32_t)XIODevice_ReadWrite;
    sock->lookupProtocol = (int32_t)XAbstractSocket_AnyIPProtocol;
    sock->protocolTag = NULL;
    XNetworkProxy_init(&sock->proxy);
    sock->proxyHandshakeCtx = NULL;
    sock->d_ptr = NULL;
    /* [2026-12-13 PIMPL] 引擎批搬运游标放在私有块：公共结构体大小与改动前
     * 完全一致（本仓 ninja 无头文件依赖，结构体加字段会逼全量重编，否则
     * 未重编 TU 用旧 sizeof 分配、init 越界写 ⇒ 堆损坏）。分配失败时 d_ptr
     * 保持 NULL，drain 退化为「无游标」路径（reserve 成功则整段搬完）。 */
    sock->d_ptr = (struct XAbstractSocketPrivate*)XCalloc_System(
        1, sizeof(struct XAbstractSocketPrivate));
    sock->m_deviceFd = XFD_INVALID;
}

// ==================== Getter 实现 ====================
XAbstractSocket_SocketType XAbstractSocket_socketType(const XAbstractSocket* sock)
{
    return sock ? sock->socketType : XAbstractSocket_UnknownSocketType;
}

XAbstractSocket_SocketState XAbstractSocket_state(const XAbstractSocket* sock)
{
    return sock ? sock->state : XAbstractSocket_UnconnectedState;
}

XAbstractSocket_SocketError XAbstractSocket_error(const XAbstractSocket* sock)
{
    return sock ? sock->error : XAbstractSocket_UnknownSocketError;
}

XString* XAbstractSocket_errorString(const XAbstractSocket* sock)
{
    if (!sock) return XString_create_utf8("Invalid socket");
    if (sock->errorString) return XString_create_copy(sock->errorString);
    return XString_create_utf8("Unknown error");
}

const XHostAddress* XAbstractSocket_localAddress(const XAbstractSocket* sock)
{
    return sock ? &sock->localAddress : &XHostAddress_Null;
}

uint16_t XAbstractSocket_localPort(const XAbstractSocket* sock)
{
    return sock ? sock->localPort : 0;
}

const XHostAddress* XAbstractSocket_peerAddress(const XAbstractSocket* sock)
{
    return sock ? &sock->peerAddress : &XHostAddress_Null;
}

uint16_t XAbstractSocket_peerPort(const XAbstractSocket* sock)
{
    return sock ? sock->peerPort : 0;
}

XString* XAbstractSocket_peerName(const XAbstractSocket* sock)
{
    if (!sock || !sock->peerName) return NULL;
    return XString_create_copy(sock->peerName);
}

int64_t XAbstractSocket_readBufferSize(const XAbstractSocket* sock)
{
    return sock ? sock->readBufferSize : -1;
}

XAbstractSocket_PauseModes XAbstractSocket_pauseMode(const XAbstractSocket* sock)
{
    return sock ? sock->m_pauseMode : XAbstractSocket_PauseNever;
}

bool XAbstractSocket_isValid(const XAbstractSocket* sock)
{
    /* Qt 6.8（qabsock.cpp:1595）：引擎有效即有效（连接中/已连接/已绑定都算），
     * 无引擎时退回 isOpen()。本框架以「网络设备句柄已打开」等价引擎有效；
     * `isValidFlag` 保留给通过描述符接管等特殊路径。 */
    if (!sock) return false;
    if (socketDeviceFd(sock) != XFD_INVALID) return true;
    return sock->isValidFlag;
}

XString* XAbstractSocket_protocolTag(const XAbstractSocket* sock)
{
    return sock ? sock->protocolTag : NULL;
}

// ==================== Setter 实现 ====================
void XAbstractSocket_setReadBufferSize_base(XAbstractSocket* sock, int64_t size)
{
    if (ISNULL(sock, "") || ISNULL(XClassGetVtable(sock), ""))
        return ;
    XClassGetVirtualFunc(sock, EXAbstractSocket_SetReadBufferSize, void (*)(XAbstractSocket*, int64_t))(sock, size);
}

void XAbstractSocket_setPauseMode(XAbstractSocket* sock, XAbstractSocket_PauseModes mode)
{
    if (sock) sock->m_pauseMode = mode;
}

void XAbstractSocket_setProtocolTag(XAbstractSocket* sock, const char* tag)
{
    if (!sock) return;
  
    // 释放旧的标签
    if (sock->protocolTag) {
        XClassDelete(sock->protocolTag);
        sock->protocolTag = NULL;
    }
  
    // 创建新的标签
    if (tag && tag[0] != '\0') {
        sock->protocolTag = XString_create_fmt_utf8(tag);
    }
}

void XAbstractSocket_setProxy(XAbstractSocket* sock, const XNetworkProxy* proxy)
{
    if (!sock) return;

    /* 经四件套入口整体替换嵌入 proxy（对齐 XTcpServer_setProxy 标准写法）：
     * XAbstractSocket_init 已对 sock->proxy 调 XNetworkProxy_init（vtable 就绪），
     * deinit 释放旧载荷、init 复位空壳，字符串经 XNetworkProxy_set* 深拷贝，
     * 不再逐字段手工释放 + 复制。 */
    XClassDeinit(&sock->proxy);
    XNetworkProxy_init(&sock->proxy);
    if (proxy) {
        sock->proxy.type = proxy->type;
        sock->proxy.capabilities = proxy->capabilities;
        sock->proxy.port = proxy->port;
        if (proxy->hostName) {
            XNetworkProxy_setHostName(&sock->proxy, proxy->hostName);
        }
        if (proxy->user) {
            XNetworkProxy_setUser(&sock->proxy, proxy->user);
        }
        if (proxy->password) {
            XNetworkProxy_setPassword(&sock->proxy, proxy->password);
        }
    }
}

XNetworkProxy* XAbstractSocket_proxy(const XAbstractSocket* sock)
{
    return sock ? (XNetworkProxy*)&sock->proxy : NULL;
}

// flush - 刷新发送缓冲区，等待所有待发送数据发送完毕
bool XAbstractSocket_flush(XAbstractSocket* sock)
{
    bool writePending;
    if (!sock) return false;
    XIODevice* io = (XIODevice*)sock;

    // 检查是否有待发送数据：既包括 XIODevice 环形缓冲队列，也包括平台
    // 已提交但尚未完成的异步写请求（io_uring/IOCP 的 SEND 仍在内核队列时，
    // bytesToWrite 可能已经是 0，但 writePending 仍为 true，直接关闭会丢包）。
    while (XIODevice_bytesToWrite_base(io) > 0 ||
           (socketGetBoolProperty(sock, (XDeviceProperty)XDeviceNetworkProperty_WritePending, &writePending) && writePending)) {
        // 等待数据发送完成
        if (!XAbstractSocket_waitForBytesWritten(sock, 100)) {
            // 超时或出错
            return false;
        }
    }

    return true;
}

// ==================== 受保护的 setter ====================
void XAbstractSocket_setLocalPort(XAbstractSocket* sock, uint16_t port)
{
    if (sock) sock->localPort = port;
}

void XAbstractSocket_setLocalAddress(XAbstractSocket* sock, const XHostAddress* address)
{
    if (sock && address)
    {
        XClassCopy(&sock->localAddress, address);
    }
}

void XAbstractSocket_setPeerPort(XAbstractSocket* sock, uint16_t port)
{
    if (sock) sock->peerPort = port;
}

void XAbstractSocket_setPeerAddress(XAbstractSocket* sock, const XHostAddress* address)
{
    if (sock && address) {
        XClassCopy(&sock->peerAddress, address);
    }
}

void XAbstractSocket_setPeerName(XAbstractSocket* sock, const char* name)
{
    if (!sock|| !name) return;
    if (sock->peerName) {
        XString_assign_utf8(sock->peerName, name);
    }
    else
    {
        sock->peerName = XString_create_utf8(name);
    }
}

void XAbstractSocket_setSocketState(XAbstractSocket* sock, XAbstractSocket_SocketState state)
{
    if (!sock || sock->state == state) return;

    XAbstractSocket_SocketState oldState = sock->state;
    sock->state = state;

    // 发射 stateChanged 信号
    XAbstractSocket_stateChanged_signal(sock, state);

    // 特殊状态转换处理
    if (state == XAbstractSocket_ConnectedState) 
    {
        /* Qt 的 isValid()（qabsock.cpp:1595）在引擎有效期间恒为 true；
         * 本框架以「设备句柄有效"或"已连接/已绑定」为准（见 isValid）。 */
        sock->isValidFlag = true;
        XIODevice_open_base(sock, XIODevice_ReadWrite);
        /* hostFound 不再在此发射：[2026-11-04] 对齐 Qt 的时序——它在
         * **主机名解析成功后、发起 connect 之前**发射（qabsock.cpp:979），
         * 由 socketCompleteHostLookup 负责；「HostLookup→Connected」这条
         * 转换在正常 connectToHost 下永远不会发生（中间必经过
         * ConnectingState），原实现因此从未发出过该信号。 */
        // 无论从哪个状态转换到 ConnectedState，都发出 connected 信号
        XAbstractSocket_connected_signal(sock);
    }
    else if (state == XAbstractSocket_UnconnectedState && oldState != XAbstractSocket_UnconnectedState)
    {
        /* [2026-11-04 Qt 6.8 对齐] 远端 FIN 不关闭 QIODevice 的 openMode。
         * Qt 的 `disconnectFromHost`（qabsock.cpp:2612）只 reset socket 引擎
         * 并置 UnconnectedState；**只有显式 `QAbstractSocket::close()`
         * （qabsock.cpp:2593）才调 `QIODevice::close()` 清 openMode**。
         * 原实现在这里把 m_openMode 置 NotOpen，于是「数据先到、FIN 后到」
         * 的时序下（HTTP/1.0 Connection: close 的常态），已经取进 ring buffer
         * 的字节会被 `XIODevice_read_1` 的 CHECK_READABLE 拒掉，返回 -1 ⇒
         * 应用侧看到空应答（实测 DDNS 15 项失败、XLink 文件传输全断）。
         * 显式关闭路径由 `VXAbstractSocket_close` → 基类 `XIODevice_close` 负责。 */
        sock->isValidFlag = false;
        /* [2026-12-13] 链路作废：平台批次搬运游标归零（迟到的完成事件
         * 不得把旧断点续到新链路上）。 */
        socketDrainReset(sock);
        /* [2026-11-26 Qt 6.8 对齐 / 2026-12-10 门控纠偏] 读通道随连接结束而
         * 结束 ⇒ **先发 readChannelFinished，再发 disconnected**。Qt 的
         * `QAbstractSocket::disconnectFromHost` 收尾块（qabstractsocket.cpp:
         * 2676-2684）顺序为：`state = UnconnectedState` → `emit stateChanged(...)`
         * → `emit readChannelFinished()`（:2680，源码原注 "we got an EOF"，
         * **无条件发**）→ 仅在 `previousState == ConnectedState ||
         * previousState == ClosingState` 时 `emit disconnected()`
         * （:2682-2684，源码原注 "only emit disconnected if we were connected
         * before"）。本仓的断开路径——显式 `disconnectFromHost`/`close`/
         * `abort` 与远端 FIN（SOCK_ACT 0 字节读、SOCK_CLOSE 事件）——全部经
         * 本分支落到 Unconnected，故在此单一收口点发射。
         * 〔2026-12-10 纠偏（审计 SOCKET lane）〕2026-11-26 版把两个门装反了
         * （readChannelFinished 按 oldState∈{Connected,Closing} 门控、
         * disconnected 无条件），后果：
         * ① 连接失败/解析失败/代理失败（oldState=Connecting/HostLookup）
         *    多发 disconnected——消费方把「连不上」当「掉线」做重连/回收
         *    （Qt 失败分支只发 stateChanged + errorOccurred：主机未找到
         *    qabstractsocket.cpp:966、地址穷尽 :1004、连接超时 :1133）；
         * ② Bound→Unconnected（已绑定再断）与 Connecting 下 abort
         *    （abortCalled ⇒ Qt 跳过 Closing 过渡直达收尾块，
         *    qabstractsocket.cpp:2638-2646）少发 readChannelFinished——
         *    以 EOF 收尾读侧的调用方等不到。
         * 现按 Qt 对齐：readChannelFinished 对本分支内所有非 Unconnected
         * 起点都发；disconnected 仅 Connected/Closing 起点发。
         * 残差说明（有意保留）：Qt 的连接失败分支不收 readChannelFinished；
         * 本仓所有落 Unconnected 的路径共用本收口点，无法区分「失败」与
         * 「真断开」，故失败路径也会发一条——从未连上的套接字读侧本就是
         * EOF（Qt readData 在非 Connected 一律返回 EOF，
         * qabstractsocket.cpp:2388-2390），且全 Src 无套接字侧消费方
         * （grep readChannelFinished_signal 仅 XProcess 同族自发射），多发
         * 无害；disconnected 的误发才是真故障，已在本分支根除。
         * 基类 `XIODevice_close` 不发该信号（Qt 的 `QIODevice::close`
         * 只发 aboutToClose，qiodevice.cpp:779-799），信号归能感知 EOF 的
         * 子类发射（XProcess.c:972-977 同口径）。 */
        XIODevice_readChannelFinished_signal((XIODevice*)sock);
        if (oldState == XAbstractSocket_ConnectedState ||
            oldState == XAbstractSocket_ClosingState) {
            XAbstractSocket_disconnected_signal(sock);
        }
        if (sock->autoDeleteOnDisconnect) {
            XAbstractSocket_deleteLater(sock);
        }
    }
    else if (state == XAbstractSocket_BoundState)
    {
        /* Qt：bind 成功后引擎有效 ⇒ isValid() 为 true。 */
        sock->isValidFlag = true;
    }
}

/**
 * @brief 只写错误字段，不发 errorOccurred 信号。
 * @note 对齐 Qt 6.8 `QAbstractSocket::setSocketError`（qabsock.cpp:2797）：
 *       受保护 setter 只赋值；信号由私有的 `setErrorAndEmit` 发射。
 *       需要“写字段 + 发信号”的调用方用 `XAbstractSocket_setSocketErrorAndEmit`。
 */
void XAbstractSocket_setSocketError(XAbstractSocket* sock, XAbstractSocket_SocketError error, const char* str)
{
    if (!sock) return;

    sock->error = error;

    if (str) {
        if (sock->errorString) {
            XString_assign_utf8(sock->errorString, str);
        }
        else {
            sock->errorString = XString_create_utf8(str);
        }
    }
}

/**
 * @brief 写错误字段并发 errorOccurred 信号（对标 Qt 私有 setErrorAndEmit）。
 */
void XAbstractSocket_setSocketErrorAndEmit(XAbstractSocket* sock, XAbstractSocket_SocketError error, const char* str)
{
    if (!sock) return;
    XAbstractSocket_setSocketError(sock, error, str);
    XAbstractSocket_errorOccurred_signal(sock, error);
}

/**
 * @brief 把平台原始错误码翻译成 Qt 口径的套接字错误码。
 * @param code     平台错误码：Windows 上是 WSA 码（≥10000），POSIX 上是 errno。
 * @param bindPath true = 该错误发生在 bind 路径（Qt 对同一 WSA 码在
 *                 bind 与 connect 上映射不同，见下）。
 * @return 对应的 `XAbstractSocket_SocketError`；无法识别时返回
 *         `XAbstractSocket_UnknownSocketError`。
 * @details [2026-11-21 新增·Qt 6.8 对齐] 主体口径照 Qt 6.8 的
 *          `QNativeSocketEnginePrivate::setErrorFromWSAError()`
 *          （`qnativesocketengine_win.cpp`）与 POSIX 侧对应的
 *          `setErrorFromErrno()`；**在此之上有本仓的扩展项**（Qt 那张表里
 *          没有，但现场确实需要区分）：
 *            · `WSAECONNRESET` / `WSAECONNABORTED` → NetworkError
 *              （Qt 的 `setErrorFromWSAError` **没有**这两项；Qt 在读侧把
 *              它们归一成 0 字节 ⇒ 走「对端关闭」路径，本仓在写侧需要它）
 *            · `WSAENETDOWN` / `WSAENOBUFS` / `WSAEMFILE` / `WSAENOTSOCK`
 *              → NetworkError / SocketResourceError
 *            · `WSAEOPNOTSUPP` → UnsupportedSocketOperationError
 *            · `WSAEWOULDBLOCK` → TemporaryError
 *          Qt 表里有、但**本仓放在后端**处理的一项：`WSAEISCONN` ⇒
 *          Qt 是 `setConnectedState()`（「已经连上了」），本仓在后端
 *          `socketConnect` 里按「已连接」收口（后端:1007 附近）。
 *
 *          Qt 6.8 `setErrorFromWSAError` 实际覆盖的 11 项：
 *            WSAECONNREFUSED  → ConnectionRefusedError
 *            WSAEHOSTUNREACH / WSAENETUNREACH / WSAENETDOWN /
 *            WSAETIMEDOUT / WSAECONNRESET / WSAECONNABORTED → NetworkError
 *            WSAEADDRINUSE    → bind 路径 AddressInUseError；connect 路径 NetworkError
 *            WSAEADDRNOTAVAIL → bind 路径 SocketAddressNotAvailableError；connect 路径 NetworkError
 *            WSAEACCES        → SocketAccessError
 *            WSAEINPROGRESS / WSAEINVAL / WSAEALREADY → UnfinishedSocketOperationError
 *            WSAENOBUFS / WSAEMFILE / WSAENOTSOCK → SocketResourceError
 *            WSAEOPNOTSUPP    → UnsupportedSocketOperationError
 *            WSAEWOULDBLOCK   → TemporaryError
 *          **同一 WSA 码在不同路径映射不同**（`WSAEADDRINUSE` 是现成反例）
 *          ——所以本函数带 `bindPath` 参数。
 * @note 之前框架只有一个「连接失败 ⇒ ConnectionRefusedError」⇒ 主机不可达、
 *       连接超时、地址被占用在现场全都显示成「连接被拒绝」，排障无法区分。
 */
static XAbstractSocket_SocketError socketErrorFromPlatform(int code, bool bindPath)
{
    /* Windows 的 WSA 错误码都从 10000 起；POSIX 的 errno 都很小 ⇒ 用量级区分。 */
    if (code >= 10000) {
        switch (code) {
        case 10061: return XAbstractSocket_ConnectionRefusedError;   /* WSAECONNREFUSED */
        case 10065: return XAbstractSocket_NetworkError;              /* WSAEHOSTUNREACH */
        case 10051: return XAbstractSocket_NetworkError;              /* WSAENETUNREACH */
        case 10050: return XAbstractSocket_NetworkError;              /* WSAENETDOWN */
        case 10060: return XAbstractSocket_NetworkError;              /* WSAETIMEDOUT */
        case 10054: return XAbstractSocket_NetworkError;              /* WSAECONNRESET */
        case 10053: return XAbstractSocket_NetworkError;              /* WSAECONNABORTED */
        case 10048: return bindPath ? XAbstractSocket_AddressInUseError
                                    : XAbstractSocket_NetworkError;  /* WSAEADDRINUSE */
        case 10049: return bindPath ? XAbstractSocket_SocketAddressNotAvailableError
                                    : XAbstractSocket_NetworkError;  /* WSAEADDRNOTAVAIL */
        case 10013: return XAbstractSocket_SocketAccessError;        /* WSAEACCES */
        case 10036: return XAbstractSocket_UnfinishedSocketOperationError; /* WSAEINPROGRESS */
        case 10022: return XAbstractSocket_UnfinishedSocketOperationError; /* WSAEINVAL */
        case 10037: return XAbstractSocket_UnfinishedSocketOperationError; /* WSAEALREADY */
        case 10055: return XAbstractSocket_SocketResourceError;       /* WSAENOBUFS */
        case 10024: return XAbstractSocket_SocketResourceError;       /* WSAEMFILE */
        case 10038: return XAbstractSocket_SocketResourceError;       /* WSAENOTSOCK */
        case 10045: return XAbstractSocket_UnsupportedSocketOperationError; /* WSAEOPNOTSUPP */
        case 10035: return XAbstractSocket_TemporaryError;            /* WSAEWOULDBLOCK */
        default: break;
        }
    }
    else if (code < 0) {
        /* [复审 P5 2026-11-21] **负值 = Windows 命名管道的 Win32 错误码**
         * （后端用负值标记来源，避免与 errno 空间混淆：Linux 的 errno.h 里
         * 109 就是 EADDRINUSE，与 Win32 的 ERROR_BROKEN_PIPE=109 同值）。
         *   109 = ERROR_BROKEN_PIPE       （对端已关管 ⇒ 等同 FIN）
         *   233 = ERROR_PIPE_NOT_CONNECTED（同上）
         *   232 = ERROR_NO_DATA           （管道缓冲满 ⇒ 背压，可重试） */
        switch (-code) {
        case 109: case 233: return XAbstractSocket_RemoteHostClosedError;
        case 232: return XAbstractSocket_TemporaryError;
        default: break;
        }
    }
    else if (code != 0) {
#if defined(_WIN32)
        /* [IOCP 2026-11-21] **Win32 码区间**（IOCP 读完成未决失败返回的是
         * Win32 码而不是 WSA 码：ERROR_NETNAME_DELETED(64)=对端已关闭——
         * HSF 跨端联调「断开循环」实测；1236=连接被中止）。与 WSA 表分开：
         * 同值在 Linux errno 里语义完全不同（如 64=ENOTUNIQ），必须门控。 */
        switch (code) {
        case 64:   /* ERROR_NETNAME_DELETED       对端对象已消失 */
        case 1236: /* ERROR_CONNECTION_ABORTED    连接被中止 */
            return XAbstractSocket_RemoteHostClosedError;
        case 109:  /* ERROR_BROKEN_PIPE           管道断裂 */
        case 233:  /* ERROR_PIPE_NOT_CONNECTED    管道未连接 */
            return XAbstractSocket_RemoteHostClosedError;
        case 232:  /* ERROR_NO_DATA               管道缓冲满（背压） */
            return XAbstractSocket_TemporaryError;
        default: break;
        }
#endif
        switch (code) {
        case ECONNREFUSED: return XAbstractSocket_ConnectionRefusedError;
        case EHOSTUNREACH: case ENETUNREACH: case ENETDOWN:
        case ETIMEDOUT: case ECONNRESET: case ECONNABORTED:
            return XAbstractSocket_NetworkError;
        case EADDRINUSE: return bindPath ? XAbstractSocket_AddressInUseError
                                         : XAbstractSocket_NetworkError;
        case EADDRNOTAVAIL: return bindPath ? XAbstractSocket_SocketAddressNotAvailableError
                                            : XAbstractSocket_NetworkError;
        case EACCES: return XAbstractSocket_SocketAccessError;
        case EINPROGRESS: case EINVAL: case EALREADY:
            return XAbstractSocket_UnfinishedSocketOperationError;
        case ENOBUFS: case EMFILE: case ENOTSOCK:
            return XAbstractSocket_SocketResourceError;
        case EOPNOTSUPP: return XAbstractSocket_UnsupportedSocketOperationError;
        case EAGAIN: return XAbstractSocket_TemporaryError;
        default: break;
        }
    }
    return XAbstractSocket_UnknownSocketError;
}

/**
 * @brief 取该套接字最近一次失败的平台错误码（按套接字记录）。
 * @details 设备尚未打开（open 就失败）时退回线程级的
 *          `XDeviceNetwork_platformLastError()`。
 */
static int socketPlatformLastError(XAbstractSocket* self)
{
    XFd fd;
    if (!self) return 0;
    fd = socketDeviceFd(self);
    if (fd != XFD_INVALID) {
        /* [复审 P2 2026-11-21] **有设备时就用按套接字记录的码**，**不要**回退
         * 线程级的 `WSAGetLastError()`：后者是「本线程最近一次任意 Winsock
         * 失败」留下的值，**成功调用不会把它清零** ⇒ 线程上任何一次历史失败
         * （含 `WSAEWOULDBLOCK`）都会污染「对端正常关闭」的判定 ⇒
         * 「对端关闭 ⇒ RemoteHostClosedError」在实践中不确定。
         * 按套接字记录的码为 0 ⇒ 语义是「**本代连接没有失败过**」
         * ⇒ 就是「对端正常关闭」，正合用。 */
        return XDeviceNetwork_socketLastError(fd);
    }
    /* 设备尚未打开（open 当场失败）⇒ 只能退回线程级平台码。 */
    return XDeviceNetwork_platformLastError();
}

// ==================== 核心操作（存根，由子类实现）====================
bool XAbstractSocket_bind_base(XAbstractSocket* sock, const XHostAddress* address, uint16_t port, XAbstractSocket_BindMode mode)
{
    if (ISNULL(sock, "") || ISNULL(XClassGetVtable(sock), ""))
        return false;
    return XClassGetVirtualFunc(sock, EXAbstractSocket_Bind, bool(*)(XAbstractSocket*, const XHostAddress*, uint16_t, XAbstractSocket_BindMode))(sock, address,port, mode);
}

/**
 * @brief 本轮绑定是否优先尝试双栈（AnyIPv6）。
 * @details 运行环境可能「编译期保留了 AF_INET6、运行期却没有 IPv6 栈」：
 *          裁掉 ipv6 模块的嵌入式内核（实测全志 A33 5.2.9 无
 *          /proc/net/if_inet6，socket(AF_INET6) 直接 EAFNOSUPPORT）、
 *          精简容器、被运维禁用的网络命名空间。这类环境里双栈绑定必然
 *          失败，必须能回退 IPv4-Any。
 *          `XNET_DISABLE_IPV6=1` 是显式覆盖口（与 XGUI_WHEEL_TRACE /
 *          XPRINTF_NO_STDOUT_RELAY 同口径的 env 探针），既供现场运维强制
 *          IPv4，也让回退分支能在双栈开发机上被回归用例确定性覆盖。
 * @note   每次调用读一次 env（不缓存）：bind 不在热路径，避免探针结果
 *         与用例中途改 env 的时序耦合（缓存会让用例受执行顺序影响）。
 */
static bool xabstractsocket_ipv6Preferred(void)
{
    const char* env = getenv("XNET_DISABLE_IPV6");
    return !(env && env[0] && env[0] != '0');
}

bool XAbstractSocket_bindAny(XAbstractSocket* sock, uint16_t port, XAbstractSocket_BindMode mode)
{
    XHostAddress any;
    bool result = false;
    XHostAddress_init(&any);
    /* [Qt 6.8 对齐] `QAbstractSocket::bind(quint16 port, BindMode)`
     * （qabsock.cpp:1580）等价于 `bind(QHostAddress::Any, port, mode)`：
     * Any 走双栈（AF_INET6 + IPV6_V6ONLY=0），**不分 TCP/UDP**。
     * 原实现给 UDP 选 IPv4-Any，导致绑定后收不到 IPv6 数据报。
     *
     * [2026-11-07 IPv4-only 内核根修] Qt 的「Any=双栈」是**编译期**能力
     * （QT_CONFIG(ipv6) 关闭时 QHostAddress::Any 落 IPv4），本框架没有该
     * 开关，只能运行期兜底：双栈失败后回退 0.0.0.0 再绑一次。实测 A33
     * 5.2.9 上原实现令 NTP（UDP）与远程服务（TCP listen）全部“套接字
     * 创建失败”。回退只在首次失败时发生，双栈可用时行为不变。 */
    if (xabstractsocket_ipv6Preferred()) {
        XHostAddress_setAddressSpecial(&any, XHostAddress_AnyIPv6Special);
        result = XAbstractSocket_bind_base(sock, &any, port, mode);
    }
    if (!result) {
        XHostAddress_setAddressSpecial(&any, XHostAddress_AnyIPv4Special);
        result = XAbstractSocket_bind_base(sock, &any, port, mode);
    }
    XClassDeinit(&any);
    return result;
}

void XAbstractSocket_connectToHost_base(XAbstractSocket* sock, const char* hostName, uint16_t port, XIODeviceBaseMode mode, XAbstractSocket_NetworkLayerProtocol protocol)
{
    if (ISNULL(sock, "") || ISNULL(XClassGetVtable(sock), ""))
        return ;
    XClassGetVirtualFunc(sock, EXAbstractSocket_ConnectToHost, bool(*)(XAbstractSocket*, const char*, uint16_t, XIODeviceBaseMode, XAbstractSocket_NetworkLayerProtocol))(sock, hostName, port, mode, protocol);
}
void XAbstractSocket_disconnectFromHost_base(XAbstractSocket* sock)
{
    if (ISNULL(sock, "") || ISNULL(XClassGetVtable(sock), ""))
        return;
    XClassGetVirtualFunc(sock, EXAbstractSocket_DisconnectFromHost, bool(*)(XAbstractSocket*))(sock);
}

/**
 * @brief 立即中止套接字（对标 Qt 6.8 `QAbstractSocket::abort`，
 *        qabsock.cpp:2346）。
 * @details Qt 实现：
 *          ```
 *          d->setWriteChannelCount(0);   // 丢弃待写通道
 *          d->abortCalled = true;        // 标记「不等残留数据」
 *          close();                      // 走 close 统一收尾
 *          ```
 *          原实现顺序相反（先把 state 直接改成 UnconnectedState 再 close），
 *          跳过了「丢弃待写」这一步，且绕开了 close 的完整收尾。
 *
 *          本框架的对应关系：
 *          - `setWriteChannelCount(0)` → 关闭时由平台层 `socketDisconnect`
 *            丢弃 ring buffer 在途写（已在后端实现）；
 *          - `abortCalled` 语义 → 直接 close（不等数据），由
 *            `XIODevice_close_base` 触发 `VXAbstractSocket_close` 的完整
 *            收尾（关设备句柄 + 复位状态）。
 * @note 状态复位交给 `VXAbstractSocket_close` 之后统一按 Unconnected 处理；
 *       这里不抢先改 state，避免「状态已 Unconnected 但设备仍打开」的
 *       中间态被上层观察到。
 */
void XAbstractSocket_abort(XAbstractSocket* sock)
{
    if (!sock) return;
    socketCancelHostLookup(sock);
    sock->disconnectPending = false;
    XIODevice_close_base((XIODevice*)sock);
    XAbstractSocket_setSocketState(sock, XAbstractSocket_UnconnectedState);
}

void XAbstractSocket_resume_base(XAbstractSocket* sock)
{
    if (ISNULL(sock, "") || ISNULL(XClassGetVtable(sock), ""))
        return ;
    XClassGetVirtualFunc(sock, EXAbstractSocket_Resume, void(*)(XAbstractSocket*))(sock);
}

// ==================== 套接字选项（存根）====================
void XAbstractSocket_setSocketOption_base(XAbstractSocket* sock, XAbstractSocket_SocketOption option, const XVariant* value)
{
    if (ISNULL(sock, "") || ISNULL(XClassGetVtable(sock), ""))
        return ;
    XClassGetVirtualFunc(sock, EXAbstractSocket_SetSocketOption, void (*)(XAbstractSocket*, XAbstractSocket_SocketOption, const XVariant*))(sock, option, value);
}

XVariant* XAbstractSocket_socketOption_base(XAbstractSocket* sock, XAbstractSocket_SocketOption option)
{
    if (ISNULL(sock, "") || ISNULL(XClassGetVtable(sock), ""))
        return NULL;
    return XClassGetVirtualFunc(sock, EXAbstractSocket_SocketOption, XVariant* (*)(XAbstractSocket*, XAbstractSocket_SocketOption))(sock, option);
}

// ==================== 平台句柄 ====================
intptr_t XAbstractSocket_socketDescriptor_base(const XAbstractSocket* sock)
{
    if (ISNULL(sock, "") || ISNULL(XClassGetVtable(sock), "")|| XVtable_size(XClassGetVtable(sock))<= EXAbstractSocket_SocketDescriptor)
        return 0;
    return XClassGetVirtualFunc(sock, EXAbstractSocket_SocketDescriptor, intptr_t(*)(XAbstractSocket*))(sock);
}

bool XAbstractSocket_setSocketDescriptor_base(XAbstractSocket* sock, intptr_t socketDescriptor, XAbstractSocket_SocketState state, XIODeviceBaseMode openMode)
{
    if (ISNULL(sock, "") || ISNULL(XClassGetVtable(sock), ""))
        return false;
    return XClassGetVirtualFunc(sock, EXAbstractSocket_SetSocketDescriptor, bool (*)(XAbstractSocket*, intptr_t, XAbstractSocket_SocketState, XIODeviceBaseMode))(sock, socketDescriptor, state, openMode);
}

// ==================== 同步等待 ====================
bool XAbstractSocket_waitForConnected_base(XAbstractSocket* sock, int msecs)
{
    if (ISNULL(sock, "") || ISNULL(XClassGetVtable(sock), ""))
        return false;
    return XClassGetVirtualFunc(sock, EXAbstractSocket_WaitForConnected, bool (*)(XAbstractSocket*, int))(sock, msecs);
}

bool XAbstractSocket_waitForDisconnected_base(XAbstractSocket* sock, int msecs)
{
    if (ISNULL(sock, "") || ISNULL(XClassGetVtable(sock), ""))
        return false;
    return XClassGetVirtualFunc(sock, EXAbstractSocket_WaitForDisconnected, bool (*)(XAbstractSocket*, int))(sock, msecs);
}

bool XAbstractSocket_waitForBytesWritten(XAbstractSocket* sock, int msecs)
{
    return XIODevice_waitForBytesWritten_base((XIODevice*)sock, msecs);
}

// ==================== 虚函数重载 ====================

static bool VXAbstractSocket_open(XAbstractSocket* self, XIODeviceBaseMode mode)
{
    /* 内部使用：设置打开模式。走**非虚**的基类 open 收口——Qt 的
     * QAbstractSocket 没有 open 重载，套接字在 initSocketLayer 里调
     * `QIODevice::open(mode)`，读/写通道数随之置 1（通道信号与
     * readChannelFinished 的前提）。原实现只写 m_openMode，通道数恒 0。 */
    if (!self) return false;
    /* 新打开 = 新链路：平台批次搬运游标作废（迟到的旧完成事件不得续搬）。 */
    socketDrainReset(self);
    return XIODevice_open((XIODevice*)self, mode);
}

static void VXAbstractSocket_close(XAbstractSocket* self)
{
    if (!self) return;
    socketCancelHostLookup(self);
    self->disconnectPending = false;
    /* 平台批次/搬运游标随连接作废（新链路不复用旧断点）。 */
    socketDrainReset(self);
    if (socketDeviceFd(self) != XFD_INVALID) {
        socketCloseDevice(self);
        self->isValidFlag = false;
    }
    XClass_Parent(XIODevice, EXIODevice_Close, void (*)(XIODevice*))((XIODevice*)self);
    /* [Qt 6.8 对齐] `QAbstractSocket::close()`（qabsock.cpp:2593）=
     * `QIODevice::close()` + 状态未断开时走 `disconnectFromHost()`；后者
     * 最终把状态落到 UnconnectedState 并发 disconnected。原实现只关设备，
     * 状态机停在 Connected/Closing，调用方观察到"已关闭但仍已连接"。 */
    if (self->state != XAbstractSocket_UnconnectedState)
        XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
}

/**
 * @brief 底层读（对标 Qt 6.8 `QAbstractSocket::readData`，qabsock.cpp:2385）。
 * @details Qt 语义：
 *          - 未连接 / 引擎无效 ⇒ `maxSize ? -1 : 0`（-1 表示 EOF）。
 *          - 引擎读到 EAGAIN（Qt 引擎返回 -2）⇒ 转 0，即「暂无数据」，
 *            由上层稍后再读。**不是错误**。
 *          - 引擎读出错（< 0）⇒ 置错误、复位套接字层、转 Unconnected。
 * @note 本实现把「设备层返回的『暂不可读』」统一折算为 0：平台后端用
 *       `-1` 同时表达「真错误」和「背压/暂无数据」，而 Qt 用 -2 区分。
 *       按 Qt 语义，**暂无数据必须返回 0**，否则调用方会把正常背压
 *       当成读失败（实测 DDNS/HTTP 逐段收包因此整段丢弃）。
 */
static int64_t VXAbstractSocket_readData(XAbstractSocket* self, char* data, int64_t maxlen)
{
    int64_t got;
    if (!self) return maxlen ? -1 : 0;
    if (socketDeviceFd(self) == XFD_INVALID)
        return maxlen ? -1 : 0;             /* Qt：未连接按 EOF 处理。 */

    /* [Qt 6.8 对齐] 读缓冲曾因 setReadBufferSize 上限暂停（readPaused）：
     * 应用开始消费、缓冲低于上限 ⇒ 恢复读通知。Qt 在
     * setReadBufferSize/读走数据后重新使能读通知（qabsock.cpp:2736-2747）。
     * 上限判断用**非虚**基类字节数：平台展示槽尚未释放，走虚表会重复计数。
     *
     * [2026-11-21 真缺陷根修·位置] 这段判定必须在 `maxlen == 0` 的早退**之前**：
     * 设备层的读是「缓冲优先」（`XIODevice.c:346-410` 的 xioRead）⇒ 应用把
     * 缓冲读空时，**不会**再走 `readData(data, >0)`，只会回调一次
     * `readData(data, 0)` 的「缓冲已空」钩子（`XIODevice.c:447`）。而
     * 「应用把缓冲读空」恰恰就是需要恢复读通知的时刻——判定排在早退之后
     * ⇒ 恢复永远不触发 ⇒ 平台侧不再投递新批次 ⇒ **剩余数据永远收不到**
     * （实测：读缓冲上限暂停后恢复，只收到首批 8192/65536 字节）。 */
    if (self->readPaused
        && (self->readBufferSize <= 0
            || XIODevice_bytesAvailable((XIODevice*)self) < self->readBufferSize)) {
        self->readPaused = false;
        /* [2026-12-13] 平台批次未搬完时不得重挂读：ContinueRead 会覆写
         * 平台展示槽，未搬余量丢失。由 drain 完成后自行重挂。 */
        if (!socketDrainPending(self))
            socketControlNoArgs(self, XDeviceNetworkCommand_ContinueRead);
    }
    if (maxlen == 0)
        return 0;

    /* 引擎 → 读环：平台侧已收妥但 SOCK_ACT 尚未派发的一批数据，必须在向
     * 设备取数之前搬进来。否则 `bytesAvailable()`（已按 Qt 叠加了引擎字节）
     * 报告可读、read() 却拿到 0——「伪可读 + 假 EOF」的另一半
     * （对齐台账 gaps #27/#28）。搬入后 XDevice_read 从同一个读环取数。 */
    (void)socketDrainEngineReadBuffer(self, false);

    got = XDevice_read(socketDeviceFd(self), data, maxlen);
    if (got == 0)
        return 0;                            /* 暂无数据（等价 Qt 引擎 -2 → 0）。 */

    /* [2026-11-21 真缺陷根修] 恢复读通知必须**在消费之后**再判一次。
     *
     * 旧实现只在「读之前」判 readPaused ⇒ 存在一个死等窗口：
     *   应用把读环读空的那一次 readData 调用，进来时缓冲仍 ≥ 上限
     *   （例如上限 1024、环里 8192 ⇒ 8192 ≥ 1024 ⇒ 不恢复），
     *   这一次读走 8192 之后环已低于上限，但**恢复判定已经过去了**；
     *   随后应用看 bytesAvailable()==0 ⇒ 不再调 read ⇒ 永远不触发
     *   ContinueRead ⇒ 平台侧不再投递新批次 ⇒ **剩余数据永远收不到**
     *   （实测：读缓冲上限暂停后恢复，只收到首批 8192/65536 字节）。
     *
     * Qt 的口径是「消费之后重新使能读通知」（qabstractsocket.cpp:2736-2747
     * 的 setReadBufferSize 与 readData 的读后判定），所以这里补读后判定：
     * 读完之后缓冲若已低于上限 ⇒ 立刻恢复读通知。
     * 判据仍用**非虚**基类字节数（平台展示槽尚未释放时不计入）。 */
    if (self->readPaused
        && (self->readBufferSize <= 0
            || XIODevice_bytesAvailable((XIODevice*)self) < self->readBufferSize)) {
        self->readPaused = false;
        if (!socketDrainPending(self))
            socketControlNoArgs(self, XDeviceNetworkCommand_ContinueRead);
    }
    return got;
}

static int64_t VXAbstractSocket_writeData(XAbstractSocket* self, const char* data, int64_t len)
{
    if (!self || socketDeviceFd(self) == XFD_INVALID) return -1;
    return XDevice_write(socketDeviceFd(self), data, len);
}

static bool VXAbstractSocket_isSequential(const XAbstractSocket* self)
{
    (void)self;
    return true; // 所有套接字都是顺序设备
}


/* [死码清理] VXAbstractSocket_canReadLine 已删除：与基类缺省
 * VXIODevice_canReadLine（XIODevice_virtual.c:173，同为
 * XIODevicePrivate_canReadLineFromBuffer）逐字同体，挂接行注释后成
 * 孤儿；基类经虚表分派已覆盖 socket 语义，无需第二份。 */

/**
 * @brief 阻塞等待可读（对标 Qt 6.8 `QAbstractSocket::waitForReadyRead`，
 *        qabsock.cpp:2139）。
 * @details Qt 语义要点（原实现三处偏差）：
 *          1. **UnconnectedState ⇒ 立即 false**（不是等待超时）。
 *          2. **ConnectingState / HostLookupState ⇒ 先 waitForConnected**；
 *             连接失败直接 false。原实现把它当「非 Connected 就 false」，
 *             会让「connectToHost 后立刻 waitForReadyRead」的调用方
 *             （DDNS/HTTP 的同步 GET）在连接完成的瞬间失败退出。
 *          3. 循环退出条件是 `deadline` 到期，**且每轮都必须让出事件循环**
 *             以驱动平台 I/O 与 CQ 派发；`msecs < 0` 表示不超时。
 * @note 本实现沿用框架的 `processEvents` 驱动模型（Qt 走引擎的
 *       `waitForReadOrWrite`），但判定顺序与返回值语义与 Qt 一致。
 */
static bool VXAbstractSocket_waitForReadyRead(XAbstractSocket* self, int msecs)
{
    uint64_t deadline;
    if (!self) return false;


    /* 1. Qt：未连接直接 false。 */
    if (self->state == XAbstractSocket_UnconnectedState) return false;

    /* 2. Qt：仍在连接中 ⇒ 先等连接完成。 */
    if (self->state == XAbstractSocket_HostLookupState ||
        self->state == XAbstractSocket_ConnectingState) {
        if (!VXAbstractSocket_WaitForConnected(self, msecs)) return false;
    }

    if (XAbstractSocket_bytesAvailable_base(self) > 0) return true;

    deadline = (msecs < 0) ? 0 : (XDateTime_currentMSecsSinceEpoch() + (uint64_t)msecs);
    do {
        /* Qt：只有 ConnectedState / BoundState 才继续等。 */
        if (self->state != XAbstractSocket_ConnectedState &&
            self->state != XAbstractSocket_BoundState)
            return false;
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        if (XAbstractSocket_bytesAvailable_base(self) > 0) return true;
        if (msecs >= 0 && XDateTime_currentMSecsSinceEpoch() >= deadline) return false;
    } while (1);
}

/**
 * @brief 阻塞等待至少一个字节写出（对标 Qt 6.8
 *        `QAbstractSocket::waitForBytesWritten`，qabsock.cpp:2208）。
 * @details Qt 语义要点（原实现两处偏差）：
 *          1. **写缓冲为空 ⇒ 返回 false**（Qt 原文 `if (d->writeBuffer.isEmpty())
 *             return false;`）。原实现返回 **true**，语义相反——调用方据此
 *             以为「本轮确实写出去过」，把空闲误报成写成功。
 *          2. **ConnectingState / HostLookupState ⇒ 先 waitForConnected**。
 * @note 「写缓冲」在本框架对应「用户 ring buffer 里待发 + 平台在途写」
 *       两部分，两者都为 0 才算空。
 */
static bool VXAbstractSocket_waitForBytesWritten(XAbstractSocket* self, int msecs)
{
    bool writePending = false;
    uint64_t deadline;
    int64_t buffered;

    if (!self) return false;

    /* 1. Qt：未连接直接 false。 */
    if (self->state == XAbstractSocket_UnconnectedState) return false;

    /* 2. Qt：仍在连接中 ⇒ 先等连接完成。 */
    if (self->state == XAbstractSocket_HostLookupState ||
        self->state == XAbstractSocket_ConnectingState) {
        if (!VXAbstractSocket_WaitForConnected(self, msecs)) return false;
    }

    /* 3. Qt：写缓冲为空 ⇒ false（没有「待写」可等）。 */
    buffered = XAbstractSocket_bytesToWrite_base(self);
    if (!socketGetBoolProperty(self,
            (XDeviceProperty)XDeviceNetworkProperty_WritePending, &writePending))
        writePending = false;
    if (buffered == 0 && !writePending) return false;

    deadline = (msecs < 0) ? 0 : (XDateTime_currentMSecsSinceEpoch() + (uint64_t)msecs);
    do {
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        /* [2026-12-13 评审根修] 短写余量在 SQ 无空槽时可能没有在途写 ⇒
         * 不会再有完成事件来推进。每轮给驱动一次续写机会（ContinueWrite
         * 幂等，无残留时无副作用），否则这里的等待只会空转到超时。 */
        if (socketDeviceFd(self) != XFD_INVALID)
            socketControlNoArgs(self, XDeviceNetworkCommand_ContinueWrite);

        buffered = XAbstractSocket_bytesToWrite_base(self);
        if (!socketGetBoolProperty(self,
                (XDeviceProperty)XDeviceNetworkProperty_WritePending, &writePending))
            writePending = false;
        if (buffered == 0 && !writePending) return true;   /* 已全部写出。 */

        if (self->state != XAbstractSocket_ConnectedState) return false;
        if (msecs >= 0 && XDateTime_currentMSecsSinceEpoch() >= deadline) return false;
    } while (1);
}

/**
 * @brief 可读字节数（对标 Qt 6.8 `QAbstractSocket::bytesAvailable`，
 *        qabstractsocket.cpp:1755-1767）。
 * @details `QIODevice::bytesAvailable()` + `socketEngine->bytesAvailable()`：
 *          前者是读环里已预读的字节（含 unget 栈、扣除事务偏移），后者是
 *          平台后端已收妥、尚未搬进读环的一批（见 socketEngineBytesAvailable）。
 *          两段都算，`atEnd()`（基类实现，判 bytesAvailable()==0）才不会在
 *          「数据已到、SOCK_ACT 还没派发」的窗口里误报 EOF。
 * @note 基类部分必须调**非虚**的 `XIODevice_bytesAvailable`——调
 *       `XIODevice_bytesAvailable_base` 会经虚表回到本函数造成无限递归
 *       （历史实测栈溢出，对齐台账 gaps #28）。
 */
static int64_t VXAbstractSocket_bytesAvailable(const XAbstractSocket* self)
{
    if (!self) return 0;
    return XIODevice_bytesAvailable((const XIODevice*)self) + socketEngineBytesAvailable(self);
}

static int64_t VXAbstractSocket_pos(const XAbstractSocket* self)
{
    (void)self;
    return 0; // 顺序设备无位置概念
}

static int64_t VXAbstractSocket_size(const XAbstractSocket* self)
{
    (void)self;
    return 0; // 未知大小
}

static bool VXAbstractSocket_seek(XAbstractSocket* self, int64_t pos)
{
    (void)self; (void)pos;
    return false; // 顺序设备不可 seek
}

static bool VXAbstractSocket_reset(XAbstractSocket* self)
{
    (void)self;
    return false; // 顺序设备不可 reset
}

/**
 * @brief 读一行（对标 Qt 6.8 `QIODevice::readLine` 的前置约束，
 *        qiodevice.cpp:1314 + `CHECK_LINEMAXLEN`，qiodevice.cpp:82）。
 * @details Qt 在 `readLine` 入口就要求 `maxSize >= 2`（要留一个字节给
 *          终止符）；原实现只在 `maxlen <= 0` 时拒绝，`maxlen == 1`
 *          会走进 `readLineFromBuffer` 并写下越界的终止符。
 */
static int64_t VXAbstractSocket_readLineData(XAbstractSocket* self, char* data, int64_t maxlen)
{
    if (!self || !self->base.m_d) return -1;
    /* Qt CHECK_LINEMAXLEN：maxSize < 2 视为参数错误。 */
    if (maxlen < 2) return -1;
    return XIODevicePrivate_readLineFromBuffer(self->base.m_d, data, maxlen);
}

static int64_t VXAbstractSocket_skipData(XAbstractSocket* self, int64_t maxSize)
{
    // 通用实现：从缓冲区跳过数据
    if (!self || !self->base.m_d || maxSize <= 0) return 0;
    int currentReadChannel = XIODevice_currentReadChannel((XIODevice*)self);
    struct XRingBuffer* readBuf = XIODevicePrivate_getOrCreateReadBuffer(self->base.m_d, currentReadChannel);
    if (!readBuf) return 0;
    size_t available = XRingBuffer_available(readBuf);
    size_t toSkip = (maxSize > (int64_t)available) ? available : (size_t)maxSize;
    XRingBuffer_skip(readBuf, toSkip);
    return (int64_t)toSkip;
}

static bool VXAbstractSocket_event(XAbstractSocket* self, XEvent* e)
{
    if (!self) return false;
    /* [memhunt F2 根修 2026-10-06] fd 失效不可拦截 DeferredDelete：
     * abort/close 后 fd=XFD_INVALID，旧代码此行把投递到本 socket 的
     * XEVENT_TYPE_DEFERRED_DELETE 一并 return false 吞掉——XObject_event
     * 的 DeferredDelete 分支（XClassDelete(receiver)）永不执行，
     * deleteLater 永不兑现，会话设备树（4KB 通道 ring buffer+设备私有，
     * XIODevicePrivate.c:58/:121）整体泄漏。LSan 实证：单轮「连接→对端
     * 消失→优雅退出」SUMMARY 55008B/138，设备树全 Indirect、[DD-handler]
     * 对 socket 对象零兑现；派发门控(shouldDeliver)已判 "->1 放行"后
     * 事件仍消失，断点即本行。修后仅放行 DD（与 Qt QObject::event 对
     * DeferredDelete 的处理同构），SOCK_ACT/SOCK_CLOSE 等其余事件维持
     * fd 失效挡护（行为不变，改动最小化）。 */
    if (socketDeviceFd(self) == XFD_INVALID &&
        e->m_type != XEVENT_TYPE_DEFERRED_DELETE &&
        e->m_type != XEVENT_TYPE_HOST_LOOKUP)
        return false;

    /* 主机名解析完成事件：此时设备尚未打开（fd 无效），必须在 fd 守卫之后、
     * SOCK_ACT 分支之前处理。解析与连接都在本线程完成，无跨线程状态。 */
    if (e->m_type == XEVENT_TYPE_HOST_LOOKUP) {
        socketCompleteHostLookup(self);
        return true;
    }

    if (e->m_type == XEVENT_TYPE_SOCK_ACT) {
        XEventSockAct* sockAct = (XEventSockAct*)e;
        //XPrintf("消费:%p %d\n", e, sockAct->actType);
        socketControlEvent(self, e);

        if (sockAct->actType & XSocketActType_Read) {
            // 检查是否在代理握手过程中
            if (self->proxyHandshakeCtx && !XNetworkProxyHandshake_isCompleted(self->proxyHandshakeCtx)) {
                // 处理代理握手读事件
                XProxyHandshakeState hsState = XNetworkProxyHandshake_process(self, self->proxyHandshakeCtx);
                
                if (hsState == XProxyHandshakeState_Completed) {
                    // 代理握手完成，进入连接状态
                    XAbstractSocket_setSocketState(self, XAbstractSocket_ConnectedState);
                    XNetworkProxyHandshake_destroyContext(self->proxyHandshakeCtx);
                    self->proxyHandshakeCtx = NULL;
                    /* [2026-12-13 评审根修] 与其它 ContinueRead 点同闸：平台
                     * 批次未搬完时重挂读会覆写平台缓冲（余量丢失）；由
                     * drain 完成后自行重挂。 */
                    if (!socketDrainPending(self))
                        socketControlNoArgs(self, XDeviceNetworkCommand_ContinueRead);
                }
                else if (hsState == XProxyHandshakeState_Failed) {
                    // 代理握手失败
                    XAbstractSocket_setSocketErrorAndEmit(self, XAbstractSocket_ProxyProtocolError,
                        XNetworkProxyHandshake_errorMessage(self->proxyHandshakeCtx));
                    XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
                    XNetworkProxyHandshake_destroyContext(self->proxyHandshakeCtx);
                    self->proxyHandshakeCtx = NULL;
                }
                // 否则握手仍在进行中，继续等待
            }
            else {
                // 正常数据读取
                size_t bytesTransferred = 0;
                socketGetSizeProperty(self, (XDeviceProperty)XDeviceNetworkProperty_ReadFinishedBytes,
                                      &bytesTransferred);
                if (bytesTransferred > 0 && self->base.m_d) {
                    int channel = XIODevice_currentReadChannel((XIODevice*)self);
                    /* 引擎 → 读环 + 背压判定统一走 socketDrainEngineReadBuffer
                     * （与 readData 同一份实现，避免两处口径分叉）。
                     * [Qt 6.8 对齐] setReadBufferSize 的背压语义：达到上限时
                     * **关闭读通知**（不 ContinueRead），等应用读走、缓冲低于
                     * 上限后再恢复（见 readData 的恢复点）。Qt 在
                     * canReadNotification 里同样按 readBufferMaxSize 关闭读通知
                     * （qabstractsocket.cpp:616-622）。 */
                    if (self->readPaused) {
                        /* 背压中：这一批已搬进读环（readPaused 的置位点），
                         * 不重复搬、也不重挂读。 */
                    } else if (socketDrainEngineReadBuffer(self, true) > 0) {
                        XIODevice_readyRead_signal((XIODevice*)self);
                        /* channelReadyRead：数据到达某个读通道（Qt 由
                         * QProcess 等多通道设备发射；本框架由套接字在数据
                         * 到达时发射，通道号即当前读通道，见 gaps #32）。 */
                        XIODevice_channelReadyRead_signal((XIODevice*)self, channel);
                    } else {
                        /* [2026-12-13] 本批没能（完整）搬进读环（读环分配失败
                         * 或部分写入）：**不得** ContinueRead——平台展示槽
                         * 一旦释放，readBuffer 会被下一批覆写，未搬的余量
                         * 静默丢失。保留批次与断点，下一轮从断点续搬；
                         * 持续失败时链路由会话静默超时 fail-closed 收口。
                         * [2026-12-13 评审根修·自愈] 批次客观存在于平台缓冲
                         * （bytesAvailable 已计入），仍发一次 readyRead：应用
                         * 读路径会经 readData 再调 drain，瞬时分配失败下能从
                         * 断点续搬成功（否则没有后续事件，只能等超时）。 */
                        if (socketDrainPending(self)) {
                            XIODevice_readyRead_signal((XIODevice*)self);
                            XIODevice_channelReadyRead_signal((XIODevice*)self, channel);
                        } else {
                            socketControlNoArgs(self, XDeviceNetworkCommand_ContinueRead);
                        }
                    }
                } else if (self->d_ptr
                           && ((struct XAbstractSocketPrivate*)self->d_ptr)->drainDone) {
                    /* [2026-12-13 评审 4 轮·迟到事件不得误判 EOF]
                     * 本批已由 readData 在事件送达前提前搬进读环（当时
                     * ContinueRead 被在飞读挡回 ⇒ 置 drainDone）。事件到达时
                     * ReadFinishedBytes 可能已被后续 ContinueRead 清零 ⇒ 旧
                     * 逻辑会把「健康链路的迟到事件」当对端 FIN 关掉套接字
                     * （会话随即复位、传输失败）。此处只补收尾（重挂读）并
                     * 通知应用读环数据，drainDone 由 socketDrainFinish 清掉。 */
                    struct XAbstractSocketPrivate* dp =
                        (struct XAbstractSocketPrivate*)self->d_ptr;
                    (void)socketDrainFinish(self, dp->drainBatch, true);
                    XIODevice_readyRead_signal((XIODevice*)self);
                    XIODevice_channelReadyRead_signal(
                        (XIODevice*)self,
                        XIODevice_currentReadChannel((XIODevice*)self));
                } else {
                    /* [2026-11-05 对端 FIN 丢失根修] 这里收到的是
                     * 「0 字节读完成」，它的确切含义是
                     * **对端已关闭（FIN所有数据已读完）或硬错误**，
                     * 绝不是「暂无数据」。原实现在这里只发
                     * ContinueRead 就返回，既不转断开也不上报 EOF：
                     * 实测后果——**服务端进程被杀后，客户端连续
                     * 33 秒不知道对端已死**，界面继续显示旧数据、
                     * 不触发重连（工业界面最不能容忍的一类隐式故障）。
                     *
                     * [与 XAbstractNetIoRing 的 PEEK 复核分工] 引擎层已经拿
                     * MSG_PEEK 判过一遍（假 EOF 不会送到这里），
                     * 故此处可以直接断开。 */
                    socketCloseDevice(self);
                    /* [Qt 6.8 对齐 2026-11-21] 对端优雅关闭要**报出明确原因**：
                     * Qt 在 `QAbstractSocketPrivate::readFromSocket()` 读到 0
                     * 字节时报 `RemoteHostClosedError`（"The remote host closed
                     * the connection"）再发 disconnected（qabsock.cpp:1152-1168
                     * 与 QNativeSocketEngine::read L904-912）。本仓原先只转
                     * 断开、不报错误 ⇒ 上层分不清「对端正常关闭」与「链路故障」。
                     * @note 只在**对端关闭**这条路径报；本端主动 close 不报
                     *       （Qt 同样如此）。 */
                    XAbstractSocket_setSocketErrorAndEmit(
                        self, XAbstractSocket_RemoteHostClosedError,
                        "The remote host closed the connection");
                    XAbstractSocket_setSocketState(
                        self, XAbstractSocket_UnconnectedState);
                }
            }
        }

        if (sockAct->actType & XSocketActType_Write) {
            // 检查是否在代理握手过程中
            if (self->proxyHandshakeCtx && !XNetworkProxyHandshake_isCompleted(self->proxyHandshakeCtx)) {
                // 处理代理握手写事件
                XProxyHandshakeState hsState = XNetworkProxyHandshake_process(self, self->proxyHandshakeCtx);
                
                if (hsState == XProxyHandshakeState_Completed) {
                    // 代理握手完成，进入连接状态
                    XAbstractSocket_setSocketState(self, XAbstractSocket_ConnectedState);
                    XNetworkProxyHandshake_destroyContext(self->proxyHandshakeCtx);
                    self->proxyHandshakeCtx = NULL;
                }
                else if (hsState == XProxyHandshakeState_Failed) {
                    // 代理握手失败
                    XAbstractSocket_setSocketErrorAndEmit(self, XAbstractSocket_ProxyProtocolError,
                        XNetworkProxyHandshake_errorMessage(self->proxyHandshakeCtx));
                    XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
                    XNetworkProxyHandshake_destroyContext(self->proxyHandshakeCtx);
                    self->proxyHandshakeCtx = NULL;
                }
            }
            else {
                // 正常数据写入完成
                size_t bytesWritten = 0;
                socketGetSizeProperty(self, (XDeviceProperty)XDeviceNetworkProperty_WriteFinishedBytes,
                                      &bytesWritten);
                if (bytesWritten > 0) {
                    XIODevice_bytesWritten_signal((XIODevice*)self, bytesWritten);
                    /* channelBytesWritten：某个写通道完成了 n 字节（Qt 由
                     * QProcess 发射；本框架由套接字在写完成时发射，通道号即
                     * 当前写通道，见 gaps #32）。 */
                    XIODevice_channelBytesWritten_signal((XIODevice*)self,
                        XIODevice_currentWriteChannel((XIODevice*)self),
                        (int64_t)bytesWritten);
                }
                /* 继续投递写环形缓冲区中残留数据 */
                {
                    socketControlNoArgs(self, XDeviceNetworkCommand_ContinueWrite);
                }
                /* 延迟断开收尾：写缓冲已排空且此前请求过断开 ⇒ 此刻真正关闭。 */
                socketFinishDisconnectIfIdle(self);
            }
        }

        if (sockAct->actType & XSocketActType_Connect) {
            bool connected = false;
            if (socketGetBoolProperty(self, (XDeviceProperty)XDeviceNetworkProperty_Connected, &connected) && connected) {
                // 检查是否需要代理握手
                if (self->proxyHandshakeCtx) {
                    // 开始异步代理握手
                    if (!XNetworkProxyHandshake_start(self, self->proxyHandshakeCtx)) {
                        XAbstractSocket_setSocketErrorAndEmit(self, XAbstractSocket_ProxyProtocolError,
                            XNetworkProxyHandshake_errorMessage(self->proxyHandshakeCtx));
                        XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
                        XNetworkProxyHandshake_destroyContext(self->proxyHandshakeCtx);
                        self->proxyHandshakeCtx = NULL;
                    }
                    // 握手开始，等待读写事件继续处理
                }
                else {
                    // 无代理，直接连接成功
                    XAbstractSocket_setSocketState(self, XAbstractSocket_ConnectedState);
                    /* [2026-12-13 评审根修] 与其它 ContinueRead 点同闸（防御性：
                     * 新连接通常无待搬批次，但不得让「批次长度不变=同一批」的
                     * 断点识别依赖调用顺序）。 */
                    if (!socketDrainPending(self))
                        socketControlNoArgs(self, XDeviceNetworkCommand_ContinueRead);
                }
            }
            else {
                /* [Qt 6.8 对齐 2026-11-21] 连接失败的具体原因按平台错误码
                 * 翻译（Qt 的 setErrorFromWSAError）：主机不可达 / 超时 /
                 * 资源不足 / 被拒绝 各归各的，不再一律「连接被拒绝」。 */
                int pcode = socketPlatformLastError(self);
                XAbstractSocket_SocketError cerr =
                    socketErrorFromPlatform(pcode, false);
                if (cerr == XAbstractSocket_UnknownSocketError)
                    cerr = XAbstractSocket_ConnectionRefusedError; /* 兜底：保持旧口径 */
                XAbstractSocket_setSocketErrorAndEmit(self, cerr, "Connection failed");
                XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
            }
        }

        return true;
    }
    else if (e->m_type == XEVENT_TYPE_SOCK_CLOSE) {
        /* [Qt 6.8 对齐 2026-11-21] 关闭事件要报出**具体原因**。
         *
         * Qt 的口径：`QAbstractSocket` 收到对端关闭时报
         * `RemoteHostClosedError`（"The remote host closed the connection"）；
         * 读侧 RST 被引擎归一成 0 字节 ⇒ 与真 FIN **不可区分** ⇒ 同样报
         * `RemoteHostClosedError`（`qnativesocketengine_win.cpp` nativeRead
         * 的 `case WSAECONNRESET: ret = 0;` + `qabstractsocket.cpp` 的
         * readFromSocket）。其余致命错误（写侧失败、链路不可达等）报
         * `NetworkError`。
         *
         * 本仓原先只转断开、不报错误 ⇒ 上层分不清「对端正常关闭」与
         * 「链路故障」⇒ 现场排障只能靠猜。
         */
        /* [W5 2026-11-21 复审] 关闭事件路径**不退回线程级陈旧码**：
         * 设备若已失效（本地已 close 过），线程级的 `WSAGetLastError()`
         * 可能是上一次别的操作留下的值（如 `WSAEWOULDBLOCK`）⇒ 会把
         * 「对端正常关闭」误报成 TemporaryError。⇒ 设备已失效时按
         * 「没有失败过」处理（pcode = 0 ⇒ RemoteHostClosedError）。 */
        int pcode = (socketDeviceFd(self) != XFD_INVALID)
                        ? XDeviceNetwork_socketLastError(socketDeviceFd(self))
                        : 0;
        XAbstractSocket_SocketError cerr;
        const char* msg;
        if (pcode == 0 || pcode == 10054 /*WSAECONNRESET*/ ||
            pcode == 10053 /*WSAECONNABORTED*/ ||
            pcode == 64 /*ERROR_NETNAME_DELETED：IOCP 未决读在对端关闭时
                          完成返回此码（HSF 跨端联调「断开循环」实测）——
                          语义=对端已关闭，等同 10054/10053*/ ||
            pcode == 1236 /*ERROR_CONNECTION_ABORTED*/) {
            cerr = XAbstractSocket_RemoteHostClosedError;
            msg = "The remote host closed the connection";
        }
        else {
            cerr = socketErrorFromPlatform(pcode, false);
            if (cerr == XAbstractSocket_UnknownSocketError)
                cerr = XAbstractSocket_NetworkError;
            msg = "Socket closed by error";
        }
        socketCloseDevice(self);
        XAbstractSocket_setSocketErrorAndEmit(self, cerr, msg);
        XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
        return true;
    }

    // 调用父类事件处理
    return XClass_Parent(XIODevice, EXObject_Event, bool (*)(XIODevice*, XEvent*))((XIODevice*)self, e);
}

// ==================== XAbstractSocket 特有虚函数 ====================
static void VXAbstractSocket_Resume(XAbstractSocket* self)
{
    // 非SSL套接字不需要特殊处理
    (void)self;
}

static bool VXAbstractSocket_Bind(XAbstractSocket* self, const XHostAddress* address, uint16_t port, XAbstractSocket_BindMode mode)
{
    XDeviceNetworkOpenOptions options;
    XVariant value;
    bool reuseAddr = (mode & XAbstractSocket_ShareAddress) || (mode & XAbstractSocket_ReuseAddressHint);
    bool shareAddr = (mode & XAbstractSocket_ShareAddress) != 0;
    uint16_t actualPort;
    int error = XDeviceError_None;
    if (!self || !address) return false;
    XMemset(&options, 0, sizeof(options));
    options.m_base.m_openMode = XIODevice_ReadWrite;
    options.m_socketType = toNetworkSockType(self->socketType);
    options.m_protocol = (XDeviceNetworkProtocol)XHostAddress_protocol(address);
    options.m_operation = XDeviceNetworkOpen_Bind;
    options.m_address = address;
    options.m_port = port;
    options.m_reuseAddress = reuseAddr;
    options.m_shareAddress = shareAddr;
    if (socketOpenDevice(self, &options, &error) == XFD_INVALID) {
        /* [Qt 6.8 对齐 2026-11-21] **bind 失败要报具体原因**。
         * Qt 的 `nativeBind` 把 WSA 错误码映射成 `AddressInUseError` /
         * `SocketAccessError` / `SocketAddressNotAvailableError`
         * （`qnativesocketengine_win.cpp` nativeBind L711-720），
         * `QAbstractSocket::bind` 随之发 errorOccurred。
         * 本仓原先只 `return false` ⇒ **一个错误码都不报** ⇒ 上层分不清
         * 「地址被占用」「权限不足」「本地地址不可用」，现场只能靠猜。
         * @note 此刻设备还没打开 ⇒ 按套接字记录的码取不到，只能用线程级的
         *       平台码（后端 bind 失败时记的就是它，见
         *       `XDeviceNetwork_socketBind` 的 `p->lastError = WSAGetLastError()`）。
         *       线程级值理论上可能是上一次别的 socket 的残留 ⇒ 映射不到就
         *       退到 `OperationError`（至少让上层知道「bind 失败且原因不明」）。 */
        {
            int pcode = XDeviceNetwork_lastOperationError();
            XAbstractSocket_SocketError berr = socketErrorFromPlatform(pcode, true);
            char msg[64];
            if (berr == XAbstractSocket_UnknownSocketError)
                berr = XAbstractSocket_OperationError;
            /* 错误串带上平台码：现场只看到「bind 失败」时无从判断是
               「地址被占用」「权限不足」还是「本地地址不可用」。 */
            XSnprintf(msg, sizeof(msg), "Bind failed (platform error %d)", pcode);
            XAbstractSocket_setSocketErrorAndEmit(self, berr, msg);
        }
        return false;
    }
    XMemset(&value, 0, sizeof(value)); /* fix(r7crash): 见 socketGetBoolProperty 真机修复注。 */
    XVariant_init(&value, NULL, 0, XVariantType_NULL); /* 桶规约: 见 socketGetBoolProperty。 */
    if (!XDevice_getProperty(socketDeviceFd(self), (XDeviceProperty)XDeviceNetworkProperty_LocalPort, &value)) {
        XVariant_setValue_null(&value);
        socketCloseDevice(self);
        return false;
    }
    actualPort = (uint16_t)XVariant_toInt(&value);
    XVariant_setValue_null(&value);
    XAbstractSocket_setLocalAddress(self, address);
    XAbstractSocket_setLocalPort(self, actualPort);  // 使用实际端口
    XAbstractSocket_setSocketState(self, XAbstractSocket_BoundState);

    XClass_Parent(XIODevice, EXIODevice_Open, bool (*)(XIODevice*, XIODeviceBaseMode))(self, XIODevice_ReadWrite);
    return true;
}

/* ==================== 主机名解析（同线程 · 事件驱动） ====================
 * 设计约束（用户指定）：不新增线程、不使用线程池；解析在调用线程的事件
 * 循环里执行，完成后用 XEVENT_TYPE_HOST_LOOKUP 事件通知同一个 socket。
 * 与 Qt 的差异仅在执行体所在线程（Qt 用 QHostInfo 工作线程），对外契约
 * （connectToHost 立即返回、HostLookupState、hostFound 时序）保持一致。 */

/** @brief 取消在途解析：撤销待处理事件并释放目标名。 */
static void socketCancelHostLookup(XAbstractSocket* self)
{
    if (!self) return;
    if (self->hostLookupPending) {
        XCoreApplication_removePostedEvents((XObject*)self, XEVENT_TYPE_HOST_LOOKUP);
        self->hostLookupPending = false;
    }
    if (self->lookupHostName) {
        XClassDelete(self->lookupHostName);
        self->lookupHostName = NULL;
    }
}

/**
 * @brief 是否已无待写数据（用户 ring buffer + 平台在途写都为空）。
 * @details 对应 Qt `allWriteBuffersEmpty() && engine->bytesToWrite() == 0`
 *          在 `disconnectFromHost` 里的判据。
 */
static bool socketWriteIdle(const XAbstractSocket* self)
{
    bool writePending = false;
    if (!self) return true;
    if (XIODevice_bytesToWrite_base((XIODevice*)self) > 0) return false;
    if (socketGetBoolProperty(self,
            (XDeviceProperty)XDeviceNetworkProperty_WritePending, &writePending)
        && writePending) return false;
    return true;
}

/** @brief 写缓冲已排空且此前请求过断开 ⇒ 完成关闭收尾。 */
static void socketFinishDisconnectIfIdle(XAbstractSocket* self)
{
    if (!self || !self->disconnectPending) return;
    /* [2026-12-13 评审根修] 短写余量可能没有任何在途写（SQ 无空槽续发失败），
     * 此时既不会再来写完成事件，空闲谓词若只看 writePending 就会把尾部当
     * 「已空闲」直接关掉。先给驱动一次续写机会（ContinueWrite 幂等），再判
     * 空闲；WritePending 现在也把 stash 计入（驱动 side），故仍有余量时
     * 不会关套接字。 */
    if (self->state != XAbstractSocket_UnconnectedState &&
        socketDeviceFd(self) != XFD_INVALID)
        socketControlNoArgs(self, XDeviceNetworkCommand_ContinueWrite);
    if (!socketWriteIdle(self)) return;
    self->disconnectPending = false;
    socketCloseDevice(self);
    XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
}

/**
 * @brief 用已解析地址发起连接（不做 DNS；地址串为数字形式）。
 * @details 对齐 Qt `connectToHost(QHostAddress, ...)` 的语义：不产生
 *          HostLookupState、不发 hostFound。
 */
static bool socketStartConnect(XAbstractSocket* self, const XHostAddress* address,
                               uint16_t port, XIODeviceBaseMode mode,
                               XAbstractSocket_NetworkLayerProtocol protocol)
{
    XDeviceNetworkOpenOptions options;
    XString* target;
    int error = XDeviceError_None;

    if (!self || !address) return false;
    target = XHostAddress_toString((XHostAddress*)address);
    if (!target) {
        XAbstractSocket_setSocketErrorAndEmit(self, XAbstractSocket_OperationError,
                                              "Failed to format address");
        XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
        return false;
    }
    XMemset(&options, 0, sizeof(options));
    options.m_base.m_openMode = mode;
    options.m_base.m_target = target;
    options.m_socketType = toNetworkSockType(self->socketType);
    options.m_protocol = toNetworkProtocol(protocol);
    options.m_operation = XDeviceNetworkOpen_Connect;
    options.m_port = port;
    if (socketOpenDevice(self, &options, &error) == XFD_INVALID) {
        XClassDelete(target);
        /* [Qt 6.8 对齐 2026-11-21] open 就失败 ⇒ 按平台错误码翻译具体原因
         * （设备还没打开 ⇒ 用线程级的 platformLastError）。 */
        {
            /* [2026-11-21] open 当场失败 ⇒ 设备已销毁 ⇒ 用**留存槽**里的
             * 原始平台码（见 `XDeviceNetwork_setLastError`）；取不到再退回
             * 线程级的平台码。 */
            int pcode = XDeviceNetwork_lastOperationError();
            if (pcode == 0) pcode = socketPlatformLastError(self);
            XAbstractSocket_SocketError cerr =
                socketErrorFromPlatform(pcode, false);
            if (cerr == XAbstractSocket_UnknownSocketError)
                cerr = XAbstractSocket_ConnectionRefusedError; /* 兜底：保持旧口径 */
            XAbstractSocket_setSocketErrorAndEmit(self, cerr, "Connection failed");
        }
        XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
        return false;
    }
    XClassDelete(target);

    /* 对齐 QAbstractSocket::connectToHost：`QIODevice::open(openMode)`。
     * 少了这一步，设备自身 m_openMode 恒 NotOpen ⇒ read_1/write_1 全被
     * 守卫拒绝（实测 read_1 NOT READABLE mode=0x0）。 */
    XIODevice_open_base((XIODevice*)self, mode);

    /* UDP 的 connect 在平台层立即完成且不产生连接事件，直接置 Connected；
     * TCP 保持 ConnectingState，等平台 Connect 完成事件。 */
    if (self->socketType == XAbstractSocket_UdpSocket)
        XAbstractSocket_setSocketState(self, XAbstractSocket_ConnectedState);
    else
        XAbstractSocket_setSocketState(self, XAbstractSocket_ConnectingState);
    return true;
}

/** @brief 按协议族复制地址（XClassCopy 不会搬 XHostAddress 的字段）。 */
static bool socketCopyHostAddress(XHostAddress* dst, const XHostAddress* src)
{
    if (!dst || !src) return false;
    if (XHostAddress_protocol(src) == XHostAddress_IPv4Protocol) {
        XHostAddress_setAddressIPv4(dst, XHostAddress_toIPv4Address(src));
        return true;
    }
    if (XHostAddress_protocol(src) == XHostAddress_IPv6Protocol) {
        uint8_t ip6[16];
        XHostAddress_toIPv6Address(src, ip6);
        XHostAddress_setAddressIPv6(dst, ip6);
        return true;
    }
    return false;
}

/**
 * @brief 解析完成回调（由 HOST_LOOKUP 事件在调用线程驱动）。
 * @details 与 Qt `qabstractsocket.cpp:975-979` 的时序一致：
 *          先进入 ConnectingState（发 stateChanged），再发 hostFound，
 *          最后发起 connect。数字地址不发 hostFound。
 */
static void socketCompleteHostLookup(XAbstractSocket* self)
{
    XHostInfo* info = NULL;
    XHostAddress chosen;
    bool haveAddress = false;
    bool emitHostFound;
    uint16_t port;
    XIODeviceBaseMode mode;
    XAbstractSocket_NetworkLayerProtocol protocol;
    XString* hostName;

    if (!self || !self->hostLookupPending) return;
    self->hostLookupPending = false;

    hostName = self->lookupHostName;
    self->lookupHostName = NULL;
    port = self->lookupPort;
    mode = (XIODeviceBaseMode)self->lookupMode;
    protocol = (XAbstractSocket_NetworkLayerProtocol)self->lookupProtocol;
    emitHostFound = self->lookupEmitHostFound;

    if (!hostName) {
        XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
        return;
    }

    XHostAddress_init(&chosen);

    /* 数字地址：不再走 DNS（对齐 Qt：地址直连无解析、无 hostFound）。
     * 注意 `XHostAddress.protocol` 是 31 位位域：Unknown(-1) 存成
     * 0x7FFFFFFF，不能与枚举常量直接比较；用 `isNull` 判定更可靠。 */
    XHostAddress_setAddress(&chosen, XString_toUtf8(hostName));
    if (!chosen.isNull) {
        haveAddress = true;
        emitHostFound = false;
    } else {
        info = XHostInfo_fromName(hostName);
        if (info) {
            const XVector* addresses = XHostInfo_addresses_const(info);
            size_t count = addresses ? XVector_size_base(addresses) : 0;
            size_t i;
            for (i = 0; i < count; ++i) {
                const XHostAddress* candidate =
                    (const XHostAddress*)XVector_at_base(addresses, (int64_t)i);
                int candidateProtocol;
                if (!candidate) continue;
                candidateProtocol = (int)XHostAddress_protocol(candidate);
                if (protocol == XAbstractSocket_IPv4Protocol
                    && candidateProtocol != (int)XHostAddress_IPv4Protocol)
                    continue;
                if (protocol == XAbstractSocket_IPv6Protocol
                    && candidateProtocol != (int)XHostAddress_IPv6Protocol)
                    continue;
                if (socketCopyHostAddress(&chosen, candidate)) {
                    haveAddress = true;
                    break;
                }
            }
            XClassDelete(info);
        }
    }

    XClassDelete(hostName);

    if (!haveAddress) {
        XClassDeinit((XClass*)&chosen);
        XAbstractSocket_setSocketErrorAndEmit(self, XAbstractSocket_HostNotFoundError,
                                              "Host not found");
        XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
        return;
    }

    XAbstractSocket_setPeerAddress(self, &chosen);
    XAbstractSocket_setSocketState(self, XAbstractSocket_ConnectingState);
    if (emitHostFound)
        XAbstractSocket_hostFound_signal(self);
    (void)socketStartConnect(self, &chosen, port, mode, protocol);
    XClassDeinit((XClass*)&chosen);
}

static void VXAbstractSocket_ConnectToHost(XAbstractSocket* self, const char* hostName, uint16_t port, XIODeviceBaseMode mode, XAbstractSocket_NetworkLayerProtocol protocol)
{
    XDeviceNetworkOpenOptions options;
    int error = XDeviceError_None;
    if (!self || !hostName) return;

    XAbstractSocket_setPeerName(self, hostName);
    XAbstractSocket_setPeerPort(self, port);

    // 检查是否需要使用代理
    if (self->proxy.type != XNetworkProxy_NoProxy && self->proxy.type != XNetworkProxy_DefaultProxy) {
        // 使用代理连接
        if (!self->proxy.hostName || self->proxy.port == 0) {
            XAbstractSocket_setSocketErrorAndEmit(self, XAbstractSocket_ProxyNotFoundError, "Proxy server not configured");
            XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
            return;
        }

        // 销毁旧的代理握手上下文
        if (self->proxyHandshakeCtx) {
            XNetworkProxyHandshake_destroyContext(self->proxyHandshakeCtx);
        }
        
        // 创建代理握手上下文
        self->proxyHandshakeCtx = XNetworkProxyHandshake_createContext(
            &self->proxy, hostName, port);
        
        if (!self->proxyHandshakeCtx) {
            XAbstractSocket_setSocketErrorAndEmit(self, XAbstractSocket_OperationError, "Failed to create proxy handshake context");
            XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
            return;
        }

        // 先连接到代理服务器
        XAbstractSocket_setSocketState(self, XAbstractSocket_HostLookupState);

        XMemset(&options, 0, sizeof(options));
        options.m_base.m_openMode = mode;
        options.m_base.m_target = self->proxy.hostName;
        options.m_socketType = toNetworkSockType(self->socketType);
        options.m_protocol = toNetworkProtocol(protocol);
        options.m_operation = XDeviceNetworkOpen_Connect;
        options.m_port = self->proxy.port;
        if (socketOpenDevice(self, &options, &error) == XFD_INVALID) {
            /* 代理设备打开失败: fd 无效, 先清代理握手上下文再复位状态,
               状态机归未连接, 上层由 connectToHost 的错误信号收尾。 */
            XNetworkProxyHandshake_destroyContext(self->proxyHandshakeCtx);
            self->proxyHandshakeCtx = NULL;
            XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
            return;
        }

        XAbstractSocket_setSocketState(self, XAbstractSocket_ConnectingState);
    }
    else {
        /* 直接连接（无代理）：**同线程、事件驱动**的主机名解析。
         *
         * 对齐 `QAbstractSocket::connectToHost`（qabsock.cpp:1623）的异步契约：
         * 调用即刻返回，先进入 HostLookupState；解析成功后置 Connecting、
         * 发 hostFound，再发起 connect。区别仅在**执行线程**：Qt 把解析放到
         * 全局线程池（QHostInfo 的工作线程），本实现按项目约束**不新增线程、
         * 不使用线程池**，而是在调用线程的事件循环里执行解析（结果经
         * XEVENT_TYPE_HOST_LOOKUP 事件回到同一个 socket）。
         *
         * 取舍：`getaddrinfo` 仍占用事件循环一次调用的时长；换来的是零新增
         * 线程、零跨线程状态，以及 `connectToHost` 不再同步阻塞调用方。 */
        socketCancelHostLookup(self);
        if (socketDeviceFd(self) != XFD_INVALID)
            socketCloseDevice(self);

        self->lookupHostName = XString_create_utf8(hostName);
        if (!self->lookupHostName) {
            XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
            return;
        }
        self->lookupPort = port;
        self->lookupMode = (int32_t)mode;
        self->lookupProtocol = (int32_t)protocol;
        self->lookupEmitHostFound = true;
        self->hostLookupPending = true;
        XAbstractSocket_setSocketState(self, XAbstractSocket_HostLookupState);
        {
            XEvent* ev = XEvent_create(XEVENT_TYPE_HOST_LOOKUP);
            if (ev)
                XCoreApplication_postEvent((XObject*)self, ev, XEVENT_PRIORITY_NORMAL);
            else
                socketCompleteHostLookup(self);   /* 事件申请失败：同线程立即完成 */
        }
        return;
    }
}


/**
 * @brief 正常断开（对标 Qt 6.8 `QAbstractSocket::disconnectFromHost`，:2612）。
 * @details Qt 语义：
 *          - 已 Unconnected ⇒ 空操作；
 *          - 仍在连接中 ⇒ 记 pendingClose，等连接完成后再断；
 *          - 有待写数据 ⇒ 置 ClosingState 并**延迟断开**，写完由写通知收尾；
 *          - 无待写数据 ⇒ 立即 reset 并转 Unconnected（发 disconnected）。
 *          原实现直接关设备返回，未发完的写缓冲被丢弃。
 */
static void VXAbstractSocket_DisconnectFromHost(XAbstractSocket* self)
{
    if (!self) return;
    if (self->state == XAbstractSocket_UnconnectedState) return;

    /* 解析在途：取消后直接收尾（Qt: ConnectingState 时置 pendingClose）。 */
    if (self->hostLookupPending
        || self->state == XAbstractSocket_HostLookupState) {
        socketCancelHostLookup(self);
        socketCloseDevice(self);
        XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
        return;
    }

    XAbstractSocket_setSocketState(self, XAbstractSocket_ClosingState);

    /* 有待写数据：延迟断开，写事件里由 socketFinishDisconnectIfIdle 收尾。
     * [2026-12-13 评审根修] 先立刻尝试一次续写：短写余量可能没有在途写
     * （不会有写事件），只能靠这里同步兜底送出后再判空闲。 */
    if (!socketWriteIdle(self)) {
        self->disconnectPending = true;
        socketFinishDisconnectIfIdle(self);
        return;
    }

    socketCloseDevice(self);
    XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
}

static intptr_t VXAbstractSocket_SocketDescriptor(const XAbstractSocket* self)
{
    XVariant value;
    if (!self || socketDeviceFd(self) == XFD_INVALID) return -1;
    XMemset(&value, 0, sizeof(value)); /* fix(r7crash): 见 socketGetBoolProperty 真机修复注。 */
    XVariant_init(&value, NULL, 0, XVariantType_NULL); /* 桶规约: 见 socketGetBoolProperty。 */
    if (!XDevice_getProperty(socketDeviceFd(self), XDeviceProperty_NativeHandle, &value)) {
        XVariant_setValue_null(&value);
        return -1;
    }
    {
        intptr_t handle = (intptr_t)XVariant_toPtr(&value);
        XVariant_setValue_null(&value);
        return handle;
    }
}

static bool VXAbstractSocket_SetSocketDescriptor(XAbstractSocket* self, intptr_t socketDescriptor, XAbstractSocket_SocketState state, XIODeviceBaseMode openMode)
{
    XDeviceNetworkOpenOptions options;
    int error = XDeviceError_None;
    if (!self || socketDescriptor < 0) return false;
    XMemset(&options, 0, sizeof(options));
    options.m_base.m_openMode = openMode;
    options.m_socketType = toNetworkSockType(self->socketType);
    options.m_protocol = XDeviceNetwork_Any;
    options.m_operation = XDeviceNetworkOpen_Adopt;
    options.m_socketDescriptor = socketDescriptor;
    options.m_initialState = (int)state;
    if (socketOpenDevice(self, &options, &error) == XFD_INVALID) {
        return false;
    }
    
    XAbstractSocket_setSocketState(self, state);
    /* 走 protected 的 setOpenMode（Qt 6.8 qiodevice.cpp:508-518 同款）：置
     * openMode 并同步读/写通道数。直接写 m_openMode 会让已 adopt 的套接字
     * 通道数恒 0（readChannelFinished 等通道生命周期信号因此永不成立）。 */
    XIODevice_setOpenMode((XIODevice*)self, openMode);
    self->isValidFlag = (state == XAbstractSocket_ConnectedState);
    return true;
}

static void VXAbstractSocket_SetSocketOption(XAbstractSocket* self, XAbstractSocket_SocketOption option, const XVariant* value)
{
    XVarList* input;
    int networkOption = (int)option;
    if (!self || !value || socketDeviceFd(self) == XFD_INVALID) return;
    input = XVarList_Create(XVar(int, networkOption), XVar(const XVariant*, value));
    if (!input) return;
    (void)XDevice_control(socketDeviceFd(self), XDeviceNetworkCommand_SetSocketOption, input, NULL);
    XVarList_delete(input);
}

static XVariant* VXAbstractSocket_SocketOption(XAbstractSocket* self, XAbstractSocket_SocketOption option)
{
    XVarList* input;
    XVarList* output;
    int networkOption = (int)option;
    int result = 0;
    bool ok;
    if (!self || socketDeviceFd(self) == XFD_INVALID) return NULL;
    input = XVarList_Create(XVar(int, networkOption));
    output = XVarList_Create(XVar(int, result));
    if (!input || !output) {
        if (input) XVarList_delete(input);
        if (output) XVarList_delete(output);
        return NULL;
    }
    ok = XDevice_control(socketDeviceFd(self), XDeviceNetworkCommand_GetSocketOption, input, output);
    if (ok) {
        XVarList_start(output);
        result = XVarList_arg(output, int);
    }
    XVarList_delete(input);
    XVarList_delete(output);
    return ok ? XVariant_create_int(result) : NULL;
}


static void VXAbstractSocket_SetReadBufferSize(XAbstractSocket* self, int64_t size)
{
    XVariant value;
    if (!self) return;
    self->readBufferSize = size;
    /* [Qt 6.8 对齐] 上限放宽/取消时若读通知处于暂停态，立即恢复
     * （qabsock.cpp:2736-2747：`setReadNotificationEnabled(size == 0
     * || buffer.size() < size)`）。比较的是**读环里的实际字节**，用非虚
     * 基类实现——虚表版会再叠加平台待搬字节，把上限判断放大。 */
    if (self->readPaused
        && (size <= 0
            || XIODevice_bytesAvailable((XIODevice*)self) < size)) {
        self->readPaused = false;
        if (socketDeviceFd(self) != XFD_INVALID && !socketDrainPending(self))
            socketControlNoArgs(self, XDeviceNetworkCommand_ContinueRead);
    }
    if (socketDeviceFd(self) == XFD_INVALID) return;
    XMemset(&value, 0, sizeof(value)); /* fix(r7crash): 见 socketGetBoolProperty 真机修复注。 */
    XVariant_init(&value, NULL, 0, XVariantType_NULL); /* 桶规约: 见 socketGetBoolProperty。 */
    XVariant_setValue_int64(&value, size);
    (void)XDevice_setProperty(socketDeviceFd(self),
                              (XDeviceProperty)XDeviceNetworkProperty_ReadBufferSize, &value);
    XVariant_setValue_null(&value);
}

/**
 * @brief 阻塞等待连接完成（对标 Qt 6.8 `QAbstractSocket::waitForConnected`，
 *        qabsock.cpp:2049）。
 * @details Qt 语义要点（原实现两处偏差）：
 *          1. **UnconnectedState ⇒ 立即 false**（不是继续等）。
 *          2. **超时/仍在 ConnectingState ⇒ 置 SocketTimeoutError 并转
 *             UnconnectedState + resetSocketLayer**，而不是静默返回 false
 *             把「超时」伪装成普通未连接——调用方据 `error()` 无法区分
 *             「被拒」与「超时」。
 * @note 本实现沿用 `processEvents` 驱动；判定与收尾语义对齐 Qt。
 */
static bool VXAbstractSocket_WaitForConnected(XAbstractSocket* self, int msecs)
{
    uint64_t deadline;

    if (!self) return false;
    /* Qt：已连接直接 true。 */
    if (self->state == XAbstractSocket_ConnectedState) return true;
    /* Qt：未连接且不在连接中 ⇒ false。 */
    if (self->state == XAbstractSocket_UnconnectedState) return false;

    deadline = (msecs < 0) ? 0 : (XDateTime_currentMSecsSinceEpoch() + (uint64_t)msecs);
    while (self->state == XAbstractSocket_HostLookupState ||
           self->state == XAbstractSocket_ConnectingState) {
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        if (self->state == XAbstractSocket_ConnectedState) return true;
        if (self->state == XAbstractSocket_UnconnectedState) return false;
        if (msecs >= 0 && XDateTime_currentMSecsSinceEpoch() >= deadline) {
            /* Qt：超时 ⇒ 置错误 + 转未连接 + 复位套接字层。 */
            socketCancelHostLookup(self);
            XAbstractSocket_setSocketErrorAndEmit(self, XAbstractSocket_SocketTimeoutError,
                                           "Socket operation timed out");
            XAbstractSocket_setSocketState(self, XAbstractSocket_UnconnectedState);
            return false;
        }
    }
    return self->state == XAbstractSocket_ConnectedState;
}

static bool VXAbstractSocket_WaitForDisconnected(XAbstractSocket* self, int msecs)
{
    // 通用实现：事件循环等待断开状态
    if (!self) return true;
    if (self->state == XAbstractSocket_UnconnectedState) return true;
    
    uint64_t deadline = XDateTime_currentMSecsSinceEpoch() + msecs;
    while (self->state != XAbstractSocket_UnconnectedState) {
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        /* 延迟断开可能不再产生写事件（积压已在 processEvents 中排空）：
         * 这里补一次收尾检查，避免等待循环空转到超时。 */
        socketFinishDisconnectIfIdle(self);
        if (msecs >= 0 && XDateTime_currentMSecsSinceEpoch() >= deadline) return false;
    }
    return true;
}

// ==================== 信号实现 ====================

void* XAbstractSocket_hostFound_signal(XAbstractSocket* sock)
{
    XEmitSignal(sock, XAbstractSocket_hostFound_signal, NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XAbstractSocket_connected_signal(XAbstractSocket* sock)
{
    XEmitSignal(sock, XAbstractSocket_connected_signal, NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XAbstractSocket_disconnected_signal(XAbstractSocket* sock)
{
    XEmitSignal(sock, XAbstractSocket_disconnected_signal, NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XAbstractSocket_stateChanged_signal(XAbstractSocket* sock, XAbstractSocket_SocketState state)
{
    XEmitSignal(sock, XAbstractSocket_stateChanged_signal, XVarList_Create(XVar(XAbstractSocket_SocketState, state)), NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XAbstractSocket_errorOccurred_signal(XAbstractSocket* sock, XAbstractSocket_SocketError error)
{
    XEmitSignal(sock, XAbstractSocket_errorOccurred_signal, XVarList_Create(XVar(XAbstractSocket_SocketError, error)), NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

// ==================== Qt6 对齐：按地址直连（跳过 DNS）====================
/**
 * @brief 直接按已解析地址连接（对齐 Qt `connectToHost(const QHostAddress&, ...)`）。
 * @details Qt 的地址重载**不做主机名解析、不进入 HostLookupState、不发
 *          hostFound**；原实现转成字符串后走 hostName 重载，会多绕一圈
 *          解析语义。这里直接走 socketStartConnect。
 */
void XAbstractSocket_connectToHostByAddress(XAbstractSocket* sock, const XHostAddress* address, uint16_t port, XIODeviceBaseMode mode)
{
    if (!sock || !address) return;
    socketCancelHostLookup(sock);
    if (socketDeviceFd(sock) != XFD_INVALID)
        socketCloseDevice(sock);
    XAbstractSocket_setPeerAddress(sock, address);
    XAbstractSocket_setPeerPort(sock, port);
    (void)socketStartConnect(sock, address, port, mode, XAbstractSocket_AnyIPProtocol);
}

bool XAbstractSocket_connectLocalStream_private(XAbstractSocket* sock,
                                                const XString* endpoint,
                                                XDeviceNetworkLocalStreamType streamType,
                                                int timeoutMs)
{
    XDeviceNetworkOpenOptions options;
    const char* path;
    int error = XDeviceError_None;
    if (!sock || !endpoint || XString_length_base(endpoint) == 0) return false;
    path = XString_toUtf8(endpoint);
    if (!path) return false;
    XMemset(&options, 0, sizeof(options));
    options.m_base.m_openMode = XIODevice_ReadWrite;
    options.m_base.m_target = endpoint;
    options.m_socketType = toNetworkSockType(sock->socketType);
    options.m_protocol = XDeviceNetwork_Any;
    options.m_operation = XDeviceNetworkOpen_Local;
    options.m_localStreamType = streamType;
    options.m_timeoutMs = timeoutMs;
    if (socketOpenDevice(sock, &options, &error) == XFD_INVALID) {
        XAbstractSocket_setSocketErrorAndEmit(sock, XAbstractSocket_OperationError,
                                       "Local stream connection failed");
        XAbstractSocket_setSocketState(sock, XAbstractSocket_UnconnectedState);
        return false;
    }
    XAbstractSocket_setPeerName(sock, path);
    XAbstractSocket_setPeerPort(sock, 0);
    XAbstractSocket_setSocketState(sock, XAbstractSocket_ConnectedState);
    sock->isValidFlag = true;
    return true;
}

// ==================== Qt6 对齐：代理认证信号 ====================
void* XAbstractSocket_proxyAuthenticationRequired_signal(XAbstractSocket* sock, XNetworkProxy* proxy, void* authenticator)
{
    XEmitSignal(sock, XAbstractSocket_proxyAuthenticationRequired_signal,
                XVarList_Create(XVar(void*, proxy), XVar(void*, authenticator)),
                NULL, NULL, XEVENT_PRIORITY_NORMAL);
    return (void*)XAbstractSocket_proxyAuthenticationRequired_signal;
}
#endif // XNETWORK_ABSTRACT_SOCKET_ON
#endif /* XNETWORK_ON */
