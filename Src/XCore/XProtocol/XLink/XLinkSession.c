/** @file       XLinkSession.c
 * @brief      XLink 私有协议会话对象实现（收发/分发/订阅/待应答/心跳）。
 * @details    实现只依赖 XinYueC 抽象层（XIODevice/XObject/XMemory/XDateTime），
 *             禁止调用 Win32、POSIX 或其他平台 API。
 *
 *             双驱动口径：会话继承 XObject 后支持两种驱动方式，可并存——
 *               异步模式：setDevice 挂载传输时自动接线传输的 readyRead 信号
 *               （收包事件驱动）并启动内建定时器（心跳/判线节拍），时间由
 *               本类经 XDateTime_currentMSecsSinceEpoch()（单调毫秒）内部取；
 *               手动模式：调用方按圈调 XLinkSession_pump(nowMs) 注入时间
 *               （环回设备不发 readyRead、测试注入固定时钟均走此路径）。
 *               pump 幂等，两种驱动混用无副作用。
 * @author     XinYueC 团队
 */
#include "XLinkSession.h"

#if XLINK_ON && XLINK_SESSION_ON

#include "XLinkCodec.h"
#if XLINK_AUTH_ON
#include "XLinkAuth.h"
#endif
#include "XMemory.h"
#include "XDateTime.h"
#include "XPrintf.h"
#include <string.h>

/* ========================================================================== */
/*                  诊断：最近一次复位原因（见头文件声明）                      */
/* ========================================================================== */

/* [2026-12-13 诊断] 判线是「链路莫名断开」最常见的终局：只 reset 不留痕，
 * 现场/门禁只能从外部反推。这里记一个进程级原因短标签，供
 * XLinkSession_lastResetReason() 直接回答「会话为什么被回收」。 */
static char g_xlinkResetReason[40] = "none";

static void xlinkSessionNoteResetReason(const char* why)
{
    size_t n;
    if (!why)
        return;
    n = strlen(why);
    if (n >= sizeof(g_xlinkResetReason))
        n = sizeof(g_xlinkResetReason) - 1u;
    XMemcpy(g_xlinkResetReason, why, n);
    g_xlinkResetReason[n] = '\0';
}

const char* XLinkSession_lastResetReason(void)
{
    return g_xlinkResetReason;
}


/* ========================================================================== */
/*                  内部工具（异步驱动接线与自动握手）                         */
/* ========================================================================== */

/* 前置声明：attachAsync 接线与 deinit 摘线都引用 readyRead 槽
   （定义在下方静态虚函数段）。 */
static void VXLinkSession_onReadyRead(XObject* receiver, XVarList* args);

/**
 * @brief 状态迁移辅助：仅真变化时赋值并发射 stateChanged 信号。
 * @note  全类唯一的 m_state 写入口（init 置初值除外）：同态重复设置静默
 *        返回（不重发信号）；发射在赋值之后，槽内反查 state() 已是新值。
 *        两条信号函数的原型由 XLinkSession.h 提供（XEmitSignal 信号标识 =
 *        函数自身地址）。
 */
static void XLinkSessionPrivate_setState(XLinkSession* self,
                                         XLinkSessionState state)
{
    if (ISNULL(self, "XLinkSessionPrivate_setState self"))
        return;
    if (self->m_state == state)
        return;
    self->m_state = state;
    XLinkSession_stateChanged_signal(self, state);
}

/** @brief 异步驱动路径的当前时刻：单调毫秒。
 *  @note  异步路径（定时器事件/readyRead 槽）库内经 XDateTime 取时，与
 *         XAbstractSocket 等框架模块同口径（仓库时间源裁定：时长测量用
 *         XDateTime_currentMSecsSinceEpoch 单调毫秒）；手动 pump 模式仍由
 *         调用方注入时间，测试可注入固定时钟。 */
static uint32_t XLinkSessionPrivate_nowMs(void)
{
    return (uint32_t)XDateTime_currentMSecsSinceEpoch();
}

/** @brief 停止异步心跳定时器（未启动或无事件分发器时安全空操作）。 */
static void XLinkSessionPrivate_stopTimer(XLinkSession* self)
{
    if (self->m_timerId != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_timerId);
        self->m_timerId = XTIMER_INVALID_ID;
    }
}

/** @brief 启动异步驱动：内建定时器（心跳/判线节拍）+ 传输 readyRead 接线。
 *  @note  无事件分发器（裸测试环境）时 startTimer 返回无效 id，定时器自动
 *         缺席，会话退化为手动 pump 模式；readyRead 接线不受影响。
 *         环回设备等不发 readyRead 的传输同样退化为手动 pump。 */
static void XLinkSessionPrivate_attachAsync(XLinkSession* self,
                                            XIODevice* device)
{
    self->m_timerId = XTIMER_INVALID_ID;
#if XLINK_HEARTBEAT_TICK_MS > 0
    self->m_timerId = XObject_startTimer((XObject*)self,
                                            XLINK_HEARTBEAT_TICK_MS,
                                            XTimerType_CoarseTimer);
#endif
    XObject_connect((XObject*)device, XSignal(XIODevice_readyRead_signal),
                      (XObject*)self, VXLinkSession_onReadyRead,
                      XConnectionType_Auto);
}

/** @brief 自动握手：Connected 态首次驱动时补发 Hello（每条链路仅一次）。
 *  @return 已发出或无需发送返回 true；编码/发送失败返回 false
 *          （不置 m_helloSent，由下一轮节拍/readyRead/pump 重试；
 *          成功后 m_helloSent 由 XLinkSession_sendSession(Hello) 置位）。 */
static bool XLinkSessionPrivate_ensureHello(XLinkSession* self)
{
    uint8_t helloBuf[4];
    if (self->m_helloSent || self->m_state != XLinkSessionState_Connected)
        return true;
    if (!XLinkCodec_encodeHello(&(XLinkHelloPayload){ XLINK_VERSION,
                                                      self->m_localCapability },
                                helloBuf, sizeof(helloBuf), NULL))
        return false;
    return XLinkSession_sendSession(self, XLinkSessionCode_Hello, helloBuf, 4);
}

/* ========================================================================== */
/*                        静态虚函数实现                                     */
/* ========================================================================== */

/**
 * @brief 反初始化：停定时器、释放收发缓冲并回链基类清理。
 * @param  object 基类指针（虚表槽统一签名），内部回转为 XLinkSession。
 * @note   末尾必须回链 XObject_deinit：定时器回调在计时线程异步触发，
 *         若对象先亡而分发器轮表残留，回调将向已释放内存 postEvent
 *         （实测堆 UAF）；XObject_deinit 负责对象级定时器注销与
 *         信号连接清理，禁止省略。
 */
static void VXLinkSession_deinit(XClass* object)
{
    XLinkSession* obj;
    if (!object)
        return;
    obj = (XLinkSession*)object;
    XLinkSessionPrivate_stopTimer(obj);
    /* 传输设备是借用对象，可能比本会话长寿：显式摘掉 readyRead 接线，
       防止设备后续收包回调到已释放的会话。 */
    if (obj->m_device) {
        XObject_disconnect((XObject*)obj->m_device,
                             XSignal(XIODevice_readyRead_signal),
                             (XObject*)obj, VXLinkSession_onReadyRead);
        obj->m_device = NULL;
    }
    if (obj->m_rxBuffer) {
        XFree_System(obj->m_rxBuffer);
        obj->m_rxBuffer = NULL;
    }
#if XLINK_TX_QUEUE_BYTES == 0
    if (obj->m_txBuffer) {
        XFree_System(obj->m_txBuffer);
        obj->m_txBuffer = NULL;
    }
#endif
    if (obj->m_txQueue) {
        XFree_System(obj->m_txQueue);
        obj->m_txQueue = NULL;
    }
    obj->m_rxFilled = 0;
    obj->m_txUsed = 0;
    obj->m_txHead = 0;
    obj->m_txTail = 0;
    obj->m_dispatchCallback = NULL;
    obj->m_userData = NULL;
    obj->m_fileCallback = NULL;
#if XLINK_AUTH_ON
    obj->m_authLookup = NULL;
    obj->m_authRespond = NULL;
    if (obj->m_authUser) {
        XClassDelete((XClass*)obj->m_authUser);
        obj->m_authUser = NULL;
    }
    if (obj->m_authPendingUser) {
        XClassDelete((XClass*)obj->m_authPendingUser);
        obj->m_authPendingUser = NULL;
    }
#endif
    XClass_Deinit_Parent(XObject, (XObject*)obj);
}

/**
 * @brief 默认消息分发实现：转调调用方注册的回调。
 * @note 未注册回调时静默丢弃（属正常用法：只发不收的单向用法）。
 */
static void VXLinkSession_dispatch(XLinkSession* self,
                                   const XLinkFrameHeader* frame,
                                   const uint8_t* payload)
{
    if (ISNULL(self, "VXLinkSession_dispatch self")
        || ISNULL(frame, "VXLinkSession_dispatch frame"))
        return;
    if (!self->m_dispatchCallback)
        return;
    self->m_dispatchCallback(self, frame, payload);
}

/** @brief readyRead 信号槽：事件驱动抽干传输收缓冲并逐帧解码分发。 */
static void VXLinkSession_onReadyRead(XObject* receiver, XVarList* args)
{
    (void)args;
    if (!receiver)
        return;
    XLinkSession_pump((XLinkSession*)receiver, XLinkSessionPrivate_nowMs());
}

/**
 * @brief 定时器事件：心跳发送与静默判线的异步节拍。
 * @note  只处理本会话启动的定时器（m_timerId 过滤，不吞用户自启的定时器）；
 *        其余 id 交回 XObject 默认实现（按风格指南经 XClass_Parent 调父类
 *        槽位，不得走对象自身 *_base 以免虚表递归）。
 */
static void VXLinkSession_timerEvent(XObject* object, XTimerEvent* event)
{
    XLinkSession* self = (XLinkSession*)object;
    if (!self || !event)
        return;
    if (XTimerEvent_timerId(event) != self->m_timerId) {
        XClass_Parent(XObject, EXObject_TimerEvent,
                      void(*)(XObject*, XTimerEvent*))((XObject*)self, event);
        return;
    }
    XLinkSession_pump(self, XLinkSessionPrivate_nowMs());
}

/* ========================================================================== */
/*                        虚函数表初始化                                     */
/* ========================================================================== */

XVtable* XLinkSession_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XLinkSession)
    XVTABLE_INHERIT_XCLASS(XObject);
    /* 先继承后重载（顺序颠倒重载会被继承覆盖，见风格指南）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXLinkSession_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXLinkSession_timerEvent);
    /* 新增槽位（消息分发）：派生类可重载以接管框架层之外的协议消息处理。 */
    XVTABLE_OVERLOAD_DEFAULT(EXLinkSession_dispatch, VXLinkSession_dispatch);
    return XVTABLE_DEFAULT;
}

/* ========================================================================== */
/*                        构造与析构                                         */
/* ========================================================================== */

void XLinkSession_init(XLinkSession* obj)
{
    if (!obj)
        return;
    XMemset(obj, 0, sizeof(XLinkSession));
    XObject_init((XObject*)obj);
    XClassSetVtable(obj, XLinkSession);
    /* 收发缓冲全生命周期一次性申请，稳态收发零堆分配。 */
    obj->m_rxBuffer = (uint8_t*)XMalloc_System(
        (size_t)(XLINK_HEADER_SIZE + XLINK_MAX_PAYLOAD));
#if XLINK_TX_QUEUE_BYTES == 0
    obj->m_txBuffer = (uint8_t*)XMalloc_System(
        (size_t)(XLINK_HEADER_SIZE + XLINK_MAX_PAYLOAD));
#endif
#if XLINK_TX_QUEUE_BYTES > 0
    obj->m_txQueue = (uint8_t*)XMalloc_System((size_t)XLINK_TX_QUEUE_BYTES);
    obj->m_txQueueCap = obj->m_txQueue ? (uint32_t)XLINK_TX_QUEUE_BYTES : 0;
#endif
    obj->m_txHead = 0;
    obj->m_txTail = 0;
    obj->m_txUsed = 0;
    obj->m_device = NULL;
    obj->m_timerId = XTIMER_INVALID_ID;
    obj->m_helloSent = false;
    obj->m_state = XLinkSessionState_Inactive;
    obj->m_nextRequestId = 1; /* 0 保留为"无效 id" */
    /* 请求自动超时/重试默认值：被动模式（0/0），行为与无自动重试时一致。 */
    obj->m_retryCount = XLINK_RETRY_MAX_DEFAULT;
    obj->m_requestTimeoutMs = XLINK_REQUEST_TIMEOUT_MS;
    /* 推送失步踢线默认值（编译期可裁剪；0=禁用）。 */
    obj->m_txDesyncKickMs = XLINK_TX_DESYNC_KICK_MS;
    /* 握手/认证超时默认值（编译期可裁剪）。 */
    obj->m_attachTick = 0;
    obj->m_authStartTick = 0;
    obj->m_handshakeTimeoutMs = XLINK_HANDSHAKE_TIMEOUT_MS;
    obj->m_authTimeoutMs = XLINK_AUTH_TIMEOUT_MS;
    obj->m_authFailureLimit = XLINK_AUTH_FAILURE_LIMIT;
    obj->m_authRequired = false;
    obj->m_authPassed = false;
#if XLINK_AUTH_ON
    obj->m_authRole = XLinkAuthRole_Anonymous;
    obj->m_authFailures = 0;
    obj->m_authUser = XString_create_utf8("");
    obj->m_authPendingUser = XString_create_utf8("");
#endif
    XMemset(&obj->m_stats, 0, sizeof(obj->m_stats));
}

XLinkSession* XLinkSession_create(void)
{
    XMemoryType memory = XCLASS_DEFAULT_MEMORY_TYPE;
    XLinkSession* obj = (XLinkSession*)XMemory_malloc(sizeof(XLinkSession),
                                                      memory);
    if (!obj)
        return NULL;
    XLinkSession_init(obj);
    Set_Class_Memory(obj, memory);
    Set_Class_IsHeap(obj, true);
    return obj;
}

XLinkSession* XLinkSession_create_ex(XIODevice* device)
{
    XLinkSession* obj = XLinkSession_create();
    if (!obj)
        return NULL;
    XLinkSession_setDevice(obj, device);
    return obj;
}

/* ========================================================================== */
/*                        虚函数调度入口                                     */
/* ========================================================================== */

void XLinkSession_dispatch_base(XLinkSession* self,
                                const XLinkFrameHeader* frame,
                                const uint8_t* payload)
{
    if (ISNULL(self, "XLinkSession_dispatch_base self")
        || ISNULL(frame, "XLinkSession_dispatch_base frame")
        || ISNULL(XClassGetVtable(self), "Vtable"))
        return;
    XClassGetVirtualFunc(self, EXLinkSession_dispatch,
                         void(*)(XLinkSession*, const XLinkFrameHeader*,
                                  const uint8_t*))(self, frame, payload);
}

/* ========================================================================== */
/*                        内部工具                                           */
/* ========================================================================== */

/** @brief 分配下一个请求 id（0 跳过并回绕）。 */
static uint32_t XLinkSessionPrivate_nextRequestId(XLinkSession* self)
{
    uint32_t id = self->m_nextRequestId++;
    if (self->m_nextRequestId == 0)
        self->m_nextRequestId = 1;
    if (id == 0)
        id = self->m_nextRequestId++;
    return id;
}

/**
 * @brief 数据类型取值是否合法（与解码侧校验同口径）。
 * @note  发送路径的入口校验：非法值直接拒绝，绝不把对端必判违例的帧发出去。
 *        解码侧独立再校验一次（不信任线上字节），两侧共用同一份取值集合。
 */
static bool XLinkSessionPrivate_isDataTypeValid(XLinkDataType dataType)
{
    return dataType == XLinkDataType_Raw
        || dataType == XLinkDataType_Json
        || dataType == XLinkDataType_Bson;
}

/** @brief 清空待应答表与订阅表（换设备/断链时调用）。 */
static void XLinkSessionPrivate_clearTables(XLinkSession* self)
{
    XMemset(self->m_pending, 0, sizeof(self->m_pending));
    XMemset(self->m_subscriptions, 0, sizeof(self->m_subscriptions));
    /* 订阅占用位图随表一起作废：只清表不清位图，重挂后旧位残留会让
       新订阅被误判"已占用"而静默丢失（订阅位图泄漏根修）。 */
    self->m_subscriptionUsed = 0;
}

/**
 * @brief 登记一条待应答并快照载荷（自动重发用）；表满返回 false。
 * @param dataType 该请求的载荷数据类型（XLinkDataType），重发时原样回填。
 * @note  载荷不超过 XLINK_RETRY_PAYLOAD_MAX 时快照进槽（空载荷也算可重试，
 *        m_payloadLen=0）；超长请求照常发送但 m_payloadLen 置 0 且
 *        m_retryCount 置 0xFF 哨兵，标记不可重试（避免定容表膨胀，
 *        见 XLink_config.h XLINK_RETRY_PAYLOAD_MAX）。
 */
static bool XLinkSessionPrivate_addPending(XLinkSession* self, uint32_t id,
                                           uint16_t command,
                                           XLinkDataType dataType,
                                           uint32_t nowMs,
                                           const uint8_t* payload,
                                           uint32_t length)
{
    int i;
    for (i = 0; i < XLINK_PENDING_SLOTS; i++) {
        if (!self->m_pending[i].m_used) {
            self->m_pending[i].m_used = true;
            self->m_pending[i].m_requestId = id;
            self->m_pending[i].m_command = command;
            self->m_pending[i].m_dataType = (uint8_t)dataType;
            self->m_pending[i].m_sendTick = nowMs;
            if (length <= XLINK_RETRY_PAYLOAD_MAX) {
                self->m_pending[i].m_payloadLen = length;
                self->m_pending[i].m_retryCount = 0;
                /* payload 为 NULL 的非法组合由 send 校验拒绝并出表，
                   这里不再重复判错，仅防快照时解引用空指针。 */
                if (length > 0 && payload)
                    XMemcpy(self->m_pending[i].m_payload, payload, length);
            } else {
                /* 超长不可重试：不快照；0xFF 哨兵永不满足重试额度判定 */
                self->m_pending[i].m_payloadLen = 0;
                self->m_pending[i].m_retryCount = 0xFFu;
            }
            return true;
        }
    }
    return false; /* 表满 */
}

/** @brief 按 id 移除一条待应答；未命中返回 false。 */
static bool XLinkSessionPrivate_removePending(XLinkSession* self, uint32_t id)
{
    int i;
    for (i = 0; i < XLINK_PENDING_SLOTS; i++) {
        if (self->m_pending[i].m_used && self->m_pending[i].m_requestId == id) {
            self->m_pending[i].m_used = false;
            return true;
        }
    }
    return false;
}

/** @brief 追加订阅；表满返回 false。 */
static bool XLinkSessionPrivate_addSub(XLinkSession* self, uint32_t topicId)
{
    int i;
    for (i = 0; i < XLINK_TOPIC_SLOTS; i++) {
        /* 槽位占用位走会话级位图（表项退化为纯 u32，16 槽 128→64 字节）。 */
        if (!(self->m_subscriptionUsed & (1u << (unsigned)i))) {
            self->m_subscriptionUsed |= (1u << (unsigned)i);
            self->m_subscriptions[i].m_topicId = topicId;
            return true;
        }
    }
    return false;
}

/** @brief 移除订阅；未命中返回 false。 */
static bool XLinkSessionPrivate_removeSub(XLinkSession* self, uint32_t topicId)
{
    int i;
    for (i = 0; i < XLINK_TOPIC_SLOTS; i++) {
        if ((self->m_subscriptionUsed & (1u << (unsigned)i))
            && self->m_subscriptions[i].m_topicId == topicId) {
            self->m_subscriptionUsed &= ~(1u << (unsigned)i);
            return true;
        }
    }
    return false;
}

#if XLINK_AUTH_ON

/* 前置声明：认证内核函数在使用点之后定义（与 onFrame 相互引用）。 */
static void XLinkSessionPrivate_onAuthFrame(XLinkSession* self,
                                            const XLinkFrameHeader* frame,
                                            const uint8_t* payload);
static void XLinkSessionPrivate_authFail(XLinkSession* self, uint8_t status,
                                         bool notifyPeer);

/** @brief 发送认证会话帧（统一走 sendSession，自动处理状态前置校验）。
 *  @return 成功返回 true。 */
static bool XLinkSessionPrivate_sendAuthFrame(XLinkSession* self,
                                              XLinkSessionCode code,
                                              const uint8_t* buf, size_t len)
{
    return XLinkSession_sendSession(self, code, buf, (uint32_t)len);
}

/**
 * @brief 认证结果落地：通过则转 Ready，失败则计数并可能断链。
 * @param self 会话。
 * @param status 结果码。
 * @param notifyPeer true 时服务端向对端发送 AuthResult（失败路径）。
 * @param role 通过时的角色。
 * @param user 通过时的用户名（可为 NULL）。
 * @param proof 通过时的服务端证明（服务端视角；客户端为 NULL）。
 */
static void XLinkSessionPrivate_authConclude(XLinkSession* self,
                                             uint8_t status, bool notifyPeer,
                                             uint8_t role, const char* user,
                                             const uint8_t* proof)
{
    if (status == XLinkAuthStatus_Ok) {
        self->m_authPassed = true;
        self->m_authRole = role;
        self->m_authFailures = 0;
        if (self->m_authUser)
            XString_assign_utf8(self->m_authUser, user ? user : "");
        /* 认证结论先落状态再发信号：槽内反查已是新值。 */
        XLinkSessionPrivate_setState(self, XLinkSessionState_Ready);
        XLinkSession_authChanged_signal(self, true, status, role);
        return;
    }

    /* 失败：服务端按失败上限决定是否断链；客户端收到拒绝直接终局。
       [Rejected 不计入失败次数] 策略性拒绝（同账并发/会话上限）不是
       凭据失败：计入会让客户端在同一连接上重试满 3 次就被断链，
       也会把「账户已在线」这类瞬时状态错记成账户侧的失败痕迹。 */
    if (status != XLinkAuthStatus_Rejected && self->m_authFailures < 0xFFu)
        self->m_authFailures++;

    if (notifyPeer) {
        XLinkAuthResultPayload result;
        uint8_t buf[4 + XLINK_AUTH_TEXT_BYTES + XLINK_AUTH_NONCE_BYTES];
        size_t len = 0;
        const char* text = status == XLinkAuthStatus_BadUser
                               ? "unknown user"
                               : (status == XLinkAuthStatus_Locked
                                      ? "account locked"
                                      : (status == XLinkAuthStatus_BadPassword
                                             ? "bad password"
                                             : "authentication rejected"));
        XMemset(&result, 0, sizeof(result));
        result.m_status = status;
        result.m_role = 0;
        result.m_textLen = (uint16_t)strlen(text);
        XMemcpy(result.m_text, text, result.m_textLen);
        /* 失败结果不带证明；编解码要求 32 字节字段，全 0 即可。 */
        if (XLinkAuth_encodeResult(&result, buf, sizeof(buf), &len))
            XLinkSessionPrivate_sendAuthFrame(self,
                                              XLinkSessionCode_AuthResult,
                                              buf, len);
    }

    /* 客户端：服务端拒绝即终局断链（口令错误属永久失败，不该重试）。
       服务端：达到失败上限才断链，未达上限允许对端重试（换用户/换口令）。 */
    if (!notifyPeer) {
        /* [失败终局可观测] 客户端拒绝路径原先只发信号、不留日志，
           错口令表现为"登录挂 8s 再报连接超时"，无从判断是认证被拒。
           终局（reset 前）留一行：结果码 + 累计失败数。 */
        XPrintf("XLinkSession: 认证失败终局（status=%u，累计失败 %u 次）\n",
                (unsigned)status, (unsigned)self->m_authFailures);
        /* 终局断链路径由 authFail 统一发射失败信号，此处不再重复发射
           （认证失败信号双发收敛：客户端收拒绝只报一次 authChanged）。 */
        XLinkSessionPrivate_authFail(self, status, false);
        return;
    }
    XLinkSession_authChanged_signal(self, false, status, 0);
    /* [按最后活动重新起算认证超时] 服务端未达失败上限时不断链、停在
       Authenticating 等对端重试（XLink.md §重试口径）。原先认证超时起算点
       m_authStartTick 只在进入态时补记一次，拒绝后不重算：慢速重试可能在
       「进入态起 5s 一刀切」中被中途掐断。这里把基准改为「本次拒绝」，下一
       拍 pump 补记为 nowMs，沉默 XLINK_AUTH_TIMEOUT_MS（默认 5s）无新认证
       帧后由既有超时路径 authFail(Timeout) → reset → Inactive → reap 收口；
       每次重试（新拒绝）都会重新置 0，故每次拒绝都获得完整重试窗口。
       注：本行只改超时基准精度、不新增状态/分配；它把半开拒绝会话的收口
       相对「进入态一刀切」延后（最坏按失败上限累加到 3 次），对会话数上限
       策略闸的影响见提交说明 residual，需业主按现场口径裁定是否保留。 */
    self->m_authStartTick = 0;
    if (self->m_authFailures >= self->m_authFailureLimit) {
        /* [失败终局可观测] 服务端达上限断链原先无日志：现场只看到"客户端
           莫名连不上"，分不清是口令错还是网络问题。reset 前留一行。 */
        XPrintf("XLinkSession: 认证失败达上限断链（status=%u，失败 %u/%u 次）\n",
                (unsigned)status, (unsigned)self->m_authFailures,
                (unsigned)self->m_authFailureLimit);
        /* Goodbye 原因字节让对端区分「认证失败」与普通断开。 */
        uint8_t reason = XLinkGoodbyeReason_AuthFailed;
        XLinkSession_sendSession(self, XLinkSessionCode_Goodbye, &reason, 1);
        XLinkSession_reset(self);
    }
}

/**
 * @brief 认证失败收尾：清敏感态并按需断开。
 * @param notifyPeer true 表示本端是客户端，需要通知服务端原因。
 */
static void XLinkSessionPrivate_authFail(XLinkSession* self, uint8_t status,
                                         bool notifyPeer)
{
    (void)status;
    (void)notifyPeer;
    XLinkSession_authChanged_signal(self, false, status, 0);
    XLinkSession_reset(self);
}

/**
 * @brief 服务端处理 AuthRequest：查表下发挑战。
 */
static void XLinkSessionPrivate_handleAuthRequest(XLinkSession* self,
                                                  const uint8_t* payload,
                                                  uint32_t payloadLen)
{
    XLinkAuthRequestPayload request;
    XLinkAuthChallengePayload challenge;
    uint8_t buf[8 + XLINK_AUTH_SALT_BYTES + XLINK_AUTH_NONCE_BYTES];
    size_t len = 0;

    if (!XLinkAuth_decodeRequest(payload, payloadLen, &request)) {
        XLinkSession_authChallenge_signal(self, "", XLinkAuthStatus_Protocol);
        XLinkSessionPrivate_authConclude(self, XLinkAuthStatus_Protocol, true,
                                         0, NULL, NULL);
        return;
    }
    if (!self->m_authLookup) {
        /* 本端未要求认证却收到请求：按协议错误拒绝（不泄露账户信息）。 */
        XLinkSessionPrivate_authConclude(self, XLinkAuthStatus_Protocol, true,
                                         0, NULL, NULL);
        return;
    }

    /* 重置本连接的挑战上下文（同一连接重试时换新盐与新 nonce）。 */
    XMemset(self->m_authHash, 0, sizeof(self->m_authHash));
    XMemset(self->m_authNonce, 0, sizeof(self->m_authNonce));
    self->m_authIterations = 0;
    self->m_authPendingRole = XLinkAuthRole_Anonymous;
    if (self->m_authPendingUser)
        XContainer_clear_base((XContainer*)self->m_authPendingUser);
    self->m_authChallengeSent = false;

    XMemset(&challenge, 0, sizeof(challenge));
    challenge.m_method = (uint8_t)XLinkAuthMethod_IteratedHmac;
    if (!XLinkAuth_randomFill(challenge.m_nonce, XLINK_AUTH_NONCE_BYTES)) {
        XLinkSessionPrivate_authConclude(self, XLinkAuthStatus_Rejected, true,
                                         0, NULL, NULL);
        return;
    }

    /* 查表：用户不存在/锁定时的处理口径是**不区分**（同回"挑战"），
       避免把用户存在性暴露给未认证连接；后续应答必然不匹配。 */
    {
        uint8_t lookupRole = XLinkAuthRole_Anonymous;
        uint32_t iterations = XLINK_AUTH_HASH_ITERATIONS;
        uint8_t lookupHash[XLINK_AUTH_NONCE_BYTES];
        uint8_t lookupSalt[XLINK_AUTH_SALT_BYTES];
        int lookup;

        XMemset(lookupHash, 0, sizeof(lookupHash));
        XMemset(lookupSalt, 0, sizeof(lookupSalt));
        lookup = self->m_authLookup(self->m_authLookupUserData,
                                    request.m_name, lookupSalt, &iterations,
                                    lookupHash, &lookupRole);
        if (lookup == XLinkSessionAuthLookup_Rejected) {
            /* [策略性拒绝：真实码，不造假挑战 2026-11-09 根修]
               同账并发/会话数上限等属**服务端瞬时状态**，与凭据无关。
               此处若沿下面 BadUser/Locked 的假挑战路径，客户端算出的应答
               必然不匹配 ⇒ 最终收到 BadPassword ⇒ 按"口令错误"永久放弃
               自动重连。实锅：模拟模式下客户端与旧 root 会话的林接竞态
               （旧会话还没被静默回收）⇒ 一次网络抖动后界面永久全 `--`，
               换个时间重登又好。故这里直接下发 Rejected（客户端按瞬时失败
               退避重试），同时**不消耗**认证失败次数（不把账户往锁定上推）。
               反枚举不受影响：用户不存在/锁定仍走下面的假挑战路径。 */
            XLinkSessionPrivate_authConclude(self, XLinkAuthStatus_Rejected,
                                             true, 0, NULL, NULL);
            return;
        }
        if (lookup != XLinkSessionAuthLookup_Ok) {
            /* 用户不存在/锁定：下发随机盐 + 随机 nonce，但摘要保持全 0，
               应答永远不可能匹配（常量时间比较照样执行）。
               用随机盐而非账户盐，避免泄漏"该用户名是否存在"。 */
            if (!XLinkAuth_randomFill(challenge.m_salt,
                                      XLINK_AUTH_SALT_BYTES)) {
                XLinkSessionPrivate_authConclude(
                    self, XLinkAuthStatus_Rejected, true, 0, NULL, NULL);
                return;
            }
            challenge.m_iterations = XLINK_AUTH_HASH_ITERATIONS;
            XMemset(self->m_authHash, 0, sizeof(self->m_authHash));
            XMemcpy(self->m_authNonce, challenge.m_nonce,
                   XLINK_AUTH_NONCE_BYTES);
            self->m_authIterations = challenge.m_iterations;
            if (self->m_authPendingUser)
                XString_assign_utf8(self->m_authPendingUser, request.m_name);
            self->m_authPendingRole = XLinkAuthRole_Anonymous;
            self->m_authChallengeSent = true;
            XLinkSessionPrivate_setState(self,
                                         XLinkSessionState_Authenticating);
            XLinkSession_authChallenge_signal(self, request.m_name, lookup);
            if (XLinkAuth_encodeChallenge(&challenge, buf, sizeof(buf),
                                          &len))
                XLinkSessionPrivate_sendAuthFrame(
                    self, XLinkSessionCode_AuthChallenge, buf, len);
            return;
        }

        /* 命中：挑战必须携带**账户存储的盐**与迭代次数——客户端据此
           派生 H，服务端才能用同一 H 复算应答。若这里换新盐，双方 H
           不同，应答必然不匹配。 */
        XMemcpy(challenge.m_salt, lookupSalt, XLINK_AUTH_SALT_BYTES);
        challenge.m_iterations = iterations;
        XMemcpy(self->m_authNonce, challenge.m_nonce, XLINK_AUTH_NONCE_BYTES);
        self->m_authIterations = iterations;
        XMemcpy(self->m_authHash, lookupHash, XLINK_AUTH_NONCE_BYTES);
        XLinkAuth_secureZero(lookupHash, sizeof(lookupHash));
        self->m_authPendingRole = lookupRole;
        if (self->m_authPendingUser)
            XString_assign_utf8(self->m_authPendingUser, request.m_name);
        self->m_authChallengeSent = true;

        XLinkSessionPrivate_setState(self, XLinkSessionState_Authenticating);
        XLinkSession_authChallenge_signal(self, request.m_name,
                                          XLinkSessionAuthLookup_Ok);
        if (XLinkAuth_encodeChallenge(&challenge, buf, sizeof(buf), &len))
            XLinkSessionPrivate_sendAuthFrame(
                self, XLinkSessionCode_AuthChallenge, buf, len);
    }
}

/**
 * @brief 服务端处理 AuthResponse：同式重算并比对。
 */
static void XLinkSessionPrivate_handleAuthResponse(XLinkSession* self,
                                                   const uint8_t* payload,
                                                   uint32_t payloadLen)
{
    XLinkAuthResponsePayload response;
    uint8_t expected[XLINK_AUTH_NONCE_BYTES];

    if (!self->m_authChallengeSent || self->m_authIterations == 0) {
        /* 未发挑战就收到应答：协议违例。 */
        XLinkSessionPrivate_authConclude(self, XLinkAuthStatus_Protocol, true,
                                         0, NULL, NULL);
        return;
    }
    if (!XLinkAuth_decodeResponse(payload, payloadLen, &response)
        || response.m_method != (uint8_t)XLinkAuthMethod_IteratedHmac) {
        XLinkSessionPrivate_authConclude(self, XLinkAuthStatus_Protocol, true,
                                         0, NULL, NULL);
        return;
    }

    XMemset(expected, 0, sizeof(expected));
    if (!XLinkAuth_computeResponse(self->m_authHash, self->m_authNonce,
                                   expected)) {
        XLinkAuth_secureZero(expected, sizeof(expected));
        XLinkSessionPrivate_authConclude(self, XLinkAuthStatus_Rejected, true,
                                         0, NULL, NULL);
        return;
    }

    if (!XLinkAuth_constantTimeEqual(expected, response.m_response,
                                     XLINK_AUTH_NONCE_BYTES)) {
        XLinkAuth_secureZero(expected, sizeof(expected));
        /* 用户不存在与口令错误对外同码（不暴露账户存在性）。 */
        XLinkSessionPrivate_authConclude(self, XLinkAuthStatus_BadPassword,
                                         true, 0, NULL, NULL);
        return;
    }

    /* 通过：下发带服务端证明的 AuthResult，然后转 Ready。
       先发结果帧再转状态——结果帧本身不受 Ready 门控。 */
    {
        XLinkAuthResultPayload result;
        uint8_t buf[4 + XLINK_AUTH_TEXT_BYTES + XLINK_AUTH_NONCE_BYTES];
        size_t len = 0;
        XMemset(&result, 0, sizeof(result));
        result.m_status = XLinkAuthStatus_Ok;
        result.m_role = self->m_authPendingRole;
        result.m_textLen = 0;
        if (!XLinkAuth_computeServerProof(self->m_authHash, self->m_authNonce,
                                          result.m_serverProof)
            || !XLinkAuth_encodeResult(&result, buf, sizeof(buf), &len)
            || !XLinkSessionPrivate_sendAuthFrame(
                self, XLinkSessionCode_AuthResult, buf, len)) {
            XLinkAuth_secureZero(expected, sizeof(expected));
            XLinkSessionPrivate_authConclude(self, XLinkAuthStatus_Rejected,
                                             true, 0, NULL, NULL);
            return;
        }
    }
    XLinkAuth_secureZero(expected, sizeof(expected));

    /* 服务端清理挑战临时态：只保留认证结果。 */
    XLinkAuth_secureZero(self->m_authHash, sizeof(self->m_authHash));
    XLinkAuth_secureZero(self->m_authNonce, sizeof(self->m_authNonce));
    self->m_authIterations = 0;
    self->m_authChallengeSent = false;
    XLinkSessionPrivate_authConclude(self, XLinkAuthStatus_Ok, false,
                                     self->m_authPendingRole,
                                     XString_toUtf8(self->m_authPendingUser),
                                     NULL);
}

/**
 * @brief 客户端处理 AuthChallenge：本地派生并回应答。
 */
static void XLinkSessionPrivate_handleAuthChallenge(XLinkSession* self,
                                                    const uint8_t* payload,
                                                    uint32_t payloadLen)
{
    XLinkAuthChallengePayload challenge;
    XLinkAuthResponsePayload response;
    uint8_t computed[XLINK_AUTH_NONCE_BYTES];
    uint8_t buf[4 + XLINK_AUTH_NONCE_BYTES];
    size_t len = 0;
    uint8_t method = (uint8_t)XLinkAuthMethod_IteratedHmac;

    if (!self->m_authRespond) {
        /* 对端要求认证但本端无凭据：按 AuthRequired 断链。 */
        uint8_t reason = XLinkGoodbyeReason_AuthRequired;
        XLinkSession_sendSession(self, XLinkSessionCode_Goodbye, &reason, 1);
        XLinkSession_reset(self);
        return;
    }
    if (!XLinkAuth_decodeChallenge(payload, payloadLen, &challenge)) {
        XLinkSessionPrivate_authFail(self, XLinkAuthStatus_Protocol, false);
        return;
    }

    /* 保存挑战上下文（用于校验服务端证明）。 */
    XMemcpy(self->m_authNonce, challenge.m_nonce, XLINK_AUTH_NONCE_BYTES);
    self->m_authIterations = challenge.m_iterations;

    XMemset(computed, 0, sizeof(computed));
    XMemset(self->m_authHash, 0, sizeof(self->m_authHash));
    if (!self->m_authRespond(self->m_authRespondUserData, &challenge, &method,
                             computed, self->m_authHash)) {
        XLinkAuth_secureZero(computed, sizeof(computed));
        XLinkSessionPrivate_authFail(self, XLinkAuthStatus_Rejected, false);
        return;
    }

    XMemset(&response, 0, sizeof(response));
    response.m_method = method;
    response.m_len = XLINK_AUTH_NONCE_BYTES;
    XMemcpy(response.m_response, computed, XLINK_AUTH_NONCE_BYTES);
    XLinkAuth_secureZero(computed, sizeof(computed));

    if (!XLinkAuth_encodeResponse(&response, buf, sizeof(buf), &len)
        || !XLinkSessionPrivate_sendAuthFrame(
            self, XLinkSessionCode_AuthResponse, buf, len)) {
        XLinkSessionPrivate_authFail(self, XLinkAuthStatus_Rejected, false);
        return;
    }

    if (self->m_state != XLinkSessionState_Authenticating) {
        self->m_authStartTick = 0;
        XLinkSessionPrivate_setState(self, XLinkSessionState_Authenticating);
    }
}

/**
 * @brief 客户端处理 AuthResult：校验结果与服务端证明。
 */
static void XLinkSessionPrivate_handleAuthResult(XLinkSession* self,
                                                 const uint8_t* payload,
                                                 uint32_t payloadLen)
{
    XLinkAuthResultPayload result;
    uint8_t expectedProof[XLINK_AUTH_NONCE_BYTES];

    if (!XLinkAuth_decodeResult(payload, payloadLen, &result)) {
        XLinkSessionPrivate_authFail(self, XLinkAuthStatus_Protocol, false);
        return;
    }
    if (result.m_status != XLinkAuthStatus_Ok) {
        XLinkSessionPrivate_authConclude(self, result.m_status, false, 0,
                                         NULL, NULL);
        return;
    }

    /* 校验服务端证明：只有持有同一 H 的一方才能算出正确 proof。
       若客户端尚未保存 H（应由应答回调侧填写），这里按"无法验证"处理。 */
    XMemset(expectedProof, 0, sizeof(expectedProof));
    if (self->m_authIterations == 0
        || !XLinkAuth_computeServerProof(self->m_authHash, self->m_authNonce,
                                         expectedProof)
        || !XLinkAuth_constantTimeEqual(expectedProof, result.m_serverProof,
                                        XLINK_AUTH_NONCE_BYTES)) {
        XLinkAuth_secureZero(expectedProof, sizeof(expectedProof));
        /* 证明不符：可能是中间人或配置错误，绝不放行。 */
        XLinkSessionPrivate_authFail(self, XLinkAuthStatus_Rejected, false);
        return;
    }
    XLinkAuth_secureZero(expectedProof, sizeof(expectedProof));

    XLinkAuth_secureZero(self->m_authHash, sizeof(self->m_authHash));
    XLinkAuth_secureZero(self->m_authNonce, sizeof(self->m_authNonce));
    self->m_authIterations = 0;
    /* 客户端同样记录用户名：服务端不回传用户名（不泄露账户存在性），
       本地登录名由客户端自己在发起时保存。 */
    XLinkSessionPrivate_authConclude(self, XLinkAuthStatus_Ok, false,
                                     result.m_role,
                                     XString_toUtf8(self->m_authPendingUser),
                                     NULL);
}

/**
 * @brief 认证帧入口：按本端角色（是否要求认证）分流。
 */
static void XLinkSessionPrivate_onAuthFrame(XLinkSession* self,
                                            const XLinkFrameHeader* frame,
                                            const uint8_t* payload)
{
    /* 握手未完成就收到认证帧：协议违例（认证必须在握手之后）。 */
    if (self->m_state != XLinkSessionState_Connected
        && self->m_state != XLinkSessionState_Authenticating) {
        /* Ready 后重复认证帧忽略（幂等，防重放干扰）。
           Inactive 已无意义。 */
        return;
    }

    switch ((XLinkSessionCode)frame->m_msgCode) {
    case XLinkSessionCode_AuthRequest:
        /* 只有服务端（要求认证）处理；客户端收到属协议违例，忽略。 */
        if (self->m_authRequired)
            XLinkSessionPrivate_handleAuthRequest(self, payload,
                                                  frame->m_payloadLen);
        break;
    case XLinkSessionCode_AuthChallenge:
        /* 只有客户端（配置了应答回调）处理。 */
        if (!self->m_authRequired && self->m_authRespond)
            XLinkSessionPrivate_handleAuthChallenge(self, payload,
                                                    frame->m_payloadLen);
        break;
    case XLinkSessionCode_AuthResponse:
        if (self->m_authRequired)
            XLinkSessionPrivate_handleAuthResponse(self, payload,
                                                   frame->m_payloadLen);
        break;
    case XLinkSessionCode_AuthResult:
        if (!self->m_authRequired)
            XLinkSessionPrivate_handleAuthResult(self, payload,
                                                 frame->m_payloadLen);
        break;
    default:
        break;
    }
}

#endif /* XLINK_AUTH_ON */

/**
 * @brief 会话层内部消息处理：维护握手状态机与待应答表，业务消息再交给分发。
 * @details 与 VXLinkSession_dispatch 分工：后者是调用方可见的分发槽位，
 *          本函数在框架层先行消化会话帧（Hello 记录能力交集、Response 出表），
 *          避免这些协议内务泄漏到应用回调。
 */
static void XLinkSessionPrivate_onFrame(XLinkSession* self,
                                        const XLinkFrameHeader* frame,
                                        const uint8_t* payload)
{
    uint8_t helloBuf[4];
    XLinkHelloPayload hello;

    switch (frame->m_msgClass) {
    case XLinkMsgClass_Session:
        switch ((XLinkSessionCode)frame->m_msgCode) {
        case XLinkSessionCode_Hello:
        case XLinkSessionCode_HelloAck:
            if (XLinkCodec_decodeHello(payload, frame->m_payloadLen, &hello)) {
                self->m_remoteVersion = hello.m_version;
                self->m_peerDeclaredCapability = hello.m_capability;
                self->m_remoteCapability = (uint16_t)(
                    hello.m_capability & self->m_localCapability);
                /* 【主版本强制校验】帧头宽度只在主版本升级时变化（1.x 为
                   12 字节、2.x 为 16 字节）。主版本不一致时旧对端会按旧宽度
                   切开新帧，从此整条字节流错位——它不会报错，只会把垃圾数据
                   当帧头继续解析，表现为"连着但业务全乱"，排查成本极高。
                   故此处直接判协议违例断链，绝不进入握手后续步骤。
                   次版本（低字节）不校验：新增能力位/命令号属兼容扩展。 */
                if ((uint8_t)(hello.m_version >> 8)
                    != (uint8_t)(XLINK_VERSION >> 8)) {
                    uint8_t reason = XLinkGoodbyeReason_Protocol;
                    self->m_stats.m_protocolErrors++;
                    XLinkSession_sendSession(self, XLinkSessionCode_Goodbye,
                                             &reason, 1);
                    XLinkSession_reset(self);
                    return;
                }
                if (frame->m_msgCode == XLinkSessionCode_Hello) {
                    /* 对端先发 Hello：本端应答 HelloAck（对称，见头文件设计）。 */
                    if (XLinkCodec_encodeHello(
                            &(XLinkHelloPayload){ XLINK_VERSION,
                                                  self->m_localCapability },
                            helloBuf, sizeof(helloBuf), NULL)) {
                        XLinkFrameHeader ack;
                        ack.m_payloadLen = 4;
                        ack.m_msgClass = XLinkMsgClass_Session;
                        ack.m_msgCode = XLinkSessionCode_HelloAck;
                        ack.m_requestId = 0;
                        ack.m_dataType = XLinkDataType_Raw;
                        XLinkSession_send(self, &ack, helloBuf);
                    }
                }
#if XLINK_AUTH_ON
                /* 握手完成后的分流（顺序即优先级）：
                   1) 客户端配了凭据且对端要求认证 → 主动发 AuthRequest，
                      进入 Authenticating（不置 authPassed）；
                   2) 本端要求认证且对端支持 → 进入 Authenticating 等对端；
                   3) 本端要求认证但对端不支持 → 默认拒绝（防能力位降级绕过）；
                   4) 客户端无凭据但对端要求认证 → 快速失败（不发必错请求，
                      也不谎报 Ready；防止短暂 Ready 让业务误判可用）；
                   5) 其余 → 匿名链路，直接 Ready。
                   整段仅在**握手尚未定局**（Connected）时执行：自动握手会让
                   双方各收到 Hello 与 HelloAck 两帧，第二次进入时状态已是
                   Ready/Authenticating，必须整体跳过——否则认证态会被覆盖
                   成 Ready（认证门控失效）。 */
                if (self->m_state == XLinkSessionState_Connected) {
                    /* "对端要求认证"必须看对端**原始声明**（不是交集）：
                       客户端未宣告 Auth 时交集里没有该位，但服务端仍要求，
                       必须能识别出来并快速失败，而不是短暂 Ready。 */
                    bool peerNeedsAuth = !self->m_authRequired
                        && (self->m_peerDeclaredCapability
                            & XLinkCapability_Auth);
                    if (peerNeedsAuth && self->m_authRespond) {
                        XLinkAuthRequestPayload request;
                        uint8_t authBuf[1 + XLINK_AUTH_NAME_BYTES];
                        size_t authLen = 0;
                        const char* pendingUser =
                            XString_toUtf8(self->m_authPendingUser);
                        size_t nameLen = pendingUser ? strlen(pendingUser) : 0;
                        XMemset(&request, 0, sizeof(request));
                        if (nameLen == 0 || nameLen >= XLINK_AUTH_NAME_BYTES) {
                            /* 无用户名：无法登录，按 AuthRequired 断开。 */
                            uint8_t reason = XLinkGoodbyeReason_AuthRequired;
                            XLinkSession_sendSession(
                                self, XLinkSessionCode_Goodbye, &reason, 1);
                            XLinkSession_reset(self);
                            return;
                        }
                        request.m_nameLen = (uint8_t)nameLen;
                        XMemcpy(request.m_name, pendingUser, nameLen);
                        if (!XLinkAuth_encodeRequest(&request, authBuf,
                                                    sizeof(authBuf), &authLen)
                            || !XLinkSessionPrivate_sendAuthFrame(
                                self, XLinkSessionCode_AuthRequest, authBuf,
                                authLen)) {
                            XLinkSession_reset(self);
                            return;
                        }
                        self->m_authStartTick = 0;
                        XLinkSessionPrivate_setState(
                            self, XLinkSessionState_Authenticating);
                    }
                    else if (self->m_authRequired
                             && (self->m_remoteCapability
                                 & XLinkCapability_Auth)) {
                        /* 服务端视角：交集里含 Auth 说明对端确实支持登录，
                           进入等待态等它发 AuthRequest。 */
                        self->m_authStartTick = 0; /* 首拍起算，见 pump 超时 */
                        XLinkSessionPrivate_setState(
                            self, XLinkSessionState_Authenticating);
                    }
                    else if (self->m_authRequired
                             && !self->m_authAllowAnonymous) {
                        /* 本端要求认证但对端不宣告 Auth（老对端/恶意降级）：
                           默认拒绝。允许匿名时才回落 Ready（显式兼容）。 */
                        uint8_t reason = XLinkGoodbyeReason_AuthRequired;
                        XLinkSession_sendSession(self, XLinkSessionCode_Goodbye,
                                                 &reason, 1);
                        XLinkSession_reset(self);
                        return;
                    }
                    else if (peerNeedsAuth) {
                        /* 对端要求认证而本端没有任何凭据：快速失败（不发
                           必错的登录请求，也不谎报 Ready）。
                           注意：客户端不宣告 Auth 时，双方能力交集仍可能含
                           Auth（服务端强制置位），因此必须按"对端要求"而非
                           "本地能力"判断；否则会出现短暂 Ready 窗口。 */
                        uint8_t reason = XLinkGoodbyeReason_AuthRequired;
                        XLinkSession_sendSession(self, XLinkSessionCode_Goodbye,
                                                 &reason, 1);
                        XLinkSession_authChanged_signal(
                            self, false, XLinkAuthStatus_NoCredential, 0);
                        XLinkSession_reset(self);
                        return;
                    }
                    else {
                        self->m_authPassed = true; /* 匿名链路：可服务 */
                        XLinkSessionPrivate_setState(self,
                                                     XLinkSessionState_Ready);
                    }
                }
#else
                self->m_authPassed = true;
                XLinkSessionPrivate_setState(self, XLinkSessionState_Ready);
#endif
            }
            break;
        case XLinkSessionCode_Heartbeat:
            break; /* 心跳已在 pump 的静默判线中体现，无需额外处理 */
        case XLinkSessionCode_Goodbye:
            xlinkSessionNoteResetReason("goodbye");
            XLinkSession_reset(self);
            break;
#if XLINK_AUTH_ON
        case XLinkSessionCode_AuthRequest:
        case XLinkSessionCode_AuthChallenge:
        case XLinkSessionCode_AuthResponse:
        case XLinkSessionCode_AuthResult:
            /* 登录帧全部由认证内核消化，绝不外发到业务回调。 */
            XLinkSessionPrivate_onAuthFrame(self, frame, payload);
            return;
#endif
        default:
            break;
        }
        /* 会话帧不外发到业务回调。 */
        return;

    case XLinkMsgClass_Response:
        /* 应答命中待应答表才算请求终局：出表成功发射 requestFinished(true)；
           漂移应答（无对应槽）与重复应答（槽已出表）不发射。 */
        if (XLinkSessionPrivate_removePending(self, frame->m_requestId))
            XLinkSession_requestFinished_signal(self, frame->m_requestId,
                                                frame->m_msgCode, true);
        break; /* 应答出表后再外发，便于应用层在回调里同步查询状态 */

    case XLinkMsgClass_Request:
        /* 请求不自动应答：应答可能耗时（真实设备 IO），由应用层在完成时调用
           XLinkSession_sendResponse 显式回执（允许异步应答）。 */
        break;

    case XLinkMsgClass_Subscribe:
        /* 对端订阅登记镜像：收到客户端的 Subscribe 帧即登记到本端会话的
           订阅表——XLinkServer_publish 据此把消息一对多分发给订户，
           应用层无需自己维护"哪个客户端订了什么"。 */
        if (frame->m_payloadLen >= 4) {
            uint32_t topic = 0;
            XMemory_read_data(payload, XBYTE_ORDER_LITTLE_ENDIAN,
                              (uint8_t*)&topic, sizeof(topic));
            if (topic >= XLINK_TOPIC_USER_BASE
                && !XLinkSession_isSubscribed(self, topic))
                XLinkSessionPrivate_addSub(self, topic);
        }
        break;

    case XLinkMsgClass_Unsubscribe:
        if (frame->m_payloadLen >= 4) {
            uint32_t topic = 0;
            XMemory_read_data(payload, XBYTE_ORDER_LITTLE_ENDIAN,
                              (uint8_t*)&topic, sizeof(topic));
            XLinkSessionPrivate_removeSub(self, topic);
        }
        break;

#if XLINK_FILE_ON
    case XLinkMsgClass_File:
        /* 文件传输帧只交给挂接的传输引擎；未协商能力或未注册回调时丢弃
           （永不落到业务分发回调，避免业务层误把文件块当业务消息）。
           认证未完成（非 Ready）时同样不处理。 */
        if (self->m_state != XLinkSessionState_Ready)
            return;
        if ((self->m_remoteCapability & XLinkCapability_FileTransfer)
            && self->m_fileCallback)
            self->m_fileCallback(self, frame, payload, self->m_fileUserData);
        return;
#endif

    default:
        break;
    }

    /* 握手未完成前不投递业务消息，避免把未建立状态下的乱序帧喂给应用。 */
    if (self->m_state != XLinkSessionState_Ready)
        return;

    XLinkSession_dispatch_base(self, frame, payload);
}

/**
 * @brief 队列剩余空间（字节）。
 * @note  队列为环形：满/空用 m_txUsed 区分，读写游标只在 [0,cap) 内回绕。
 */
static uint32_t XLinkSessionPrivate_txSpace(const XLinkSession* self)
{
    if (!self->m_txQueue || self->m_txQueueCap == 0)
        return 0;
    return self->m_txQueueCap - self->m_txUsed;
}

/**
 * @brief 把一段字节追加进发送队列（调用方已确认空间足够）。
 * @note  允许跨环尾分两段拷贝；不推进设备写。
 */
static void XLinkSessionPrivate_txAppend(XLinkSession* self,
                                         const uint8_t* data, uint32_t length)
{
    uint32_t first;
    if (!self->m_txQueue || length == 0)
        return;
    first = self->m_txQueueCap - self->m_txTail;
    if (first > length)
        first = length;
    XMemcpy(&self->m_txQueue[self->m_txTail], data, first);
    if (length > first)
        XMemcpy(&self->m_txQueue[0], data + first, length - first);
    self->m_txTail = (self->m_txTail + length) % self->m_txQueueCap;
    self->m_txUsed += length;
}

/**
 * @brief 把发送队列中可写部分推给设备；返回本次写出的字节数。
 * @note  短写只推进读游标——这是「不丢半帧」的关键：剩余字节留在队列里，
 *        下一轮 pump 继续写。设备返回 <=0 视为本轮不可写（背压/暂满），
 *        不视为错误，不丢队列内容。
 */
static uint32_t XLinkSessionPrivate_txFlush(XLinkSession* self)
{
    uint32_t total = 0;
    while (self->m_txUsed > 0 && self->m_device) {
        uint32_t contiguous = self->m_txQueueCap - self->m_txHead;
        int64_t written;
        /* 设备已关闭（对端断开/连接错误）：立刻丢弃积压并停手。
         * 不丢的话队列只增不减（每拍 publish 都往里塞），而 write 恒 -1
         * 永远排不空——既是无界内存增长，也让"链路已死"被延后到静默
         * 判线才暴露（实测症状：服务端会话收不到订阅、发不出推送）。
         * 会话状态的收口由 pump 入口的设备已关闭检查完成，这里只止损。 */
        if (!XIODevice_isOpen(self->m_device)) {
            self->m_txHead = 0;
            self->m_txTail = 0;
            self->m_txUsed = 0;
            break;
        }
        if (contiguous > self->m_txUsed)
            contiguous = self->m_txUsed;
        written = XIODevice_write_1(self->m_device,
                                    (const char*)&self->m_txQueue[self->m_txHead],
                                    (int64_t)contiguous);
        if (written <= 0)
            break; /* 背压：剩余字节留待下一轮，不丢数据 */
        self->m_txHead = (self->m_txHead + (uint32_t)written) % self->m_txQueueCap;
        self->m_txUsed -= (uint32_t)written;
        total += (uint32_t)written;
    }
    if (total > 0) {
        /* 【心跳基准守卫】m_nowTick 为 0（本链路未取过时刻）时不写基准戳，
           避免 m_lastSendTick 落 0 让心跳 base==0 分支逐拍空发。 */
        if (self->m_nowTick != 0)
            self->m_lastSendTick = self->m_nowTick;
        self->m_stats.m_bytesSent += total;
    }
#if XLINK_HEARTBEAT_TIMEOUT_MS > 0
    /* [发方向判线记账] 与收方向「收到任意字节即刷新 m_lastReceiveTick」
       对称：本轮写出过任意字节（哪怕短写 1 字节）或队列已排空，都把
       「连续零写出且仍有积压」的起算点清 0；本轮零写出且仍有积压时，
       只在本链路首次出现该状况记一次时刻，之后每轮保持、不刷新——
       于是判线量的是「连续多久毫无进展」，而非累计失败次数。
       设备已关闭分支把 m_txUsed 置 0，下一条件 m_txUsed == 0 自动清零。
       注：本函数也在入队路径（sendWithPrefix）被调用，此时 m_nowTick 是
       上一拍 pump 的时刻，起算点最多有一拍（XLINK_HEARTBEAT_TICK_MS
       默认 250ms）的滞后，相对 6s 阈值可忽略；pump 路径用的是本拍时刻。 */
    if (total > 0 || self->m_txUsed == 0) {
        self->m_lastTxProgressTick = 0;
    } else if (self->m_lastTxProgressTick == 0 && self->m_nowTick != 0) {
        self->m_lastTxProgressTick = self->m_nowTick;
    }
#endif
    /* [排空补发] 失步期间队列一旦排空，发射补发信号：应用层按该会话的
     * 订阅表补发全量快照，消除拥塞窗内丢帧造成的状态分歧。先清失步戳
     * 再发射——补发槽内重新入队会递归进本函数，清零后不得二次触发。 */
    if (self->m_desyncSinceTick != 0 && self->m_txUsed == 0) {
        self->m_desyncSinceTick = 0;
        XLinkSession_txResyncNeeded_signal(self);
    }
    return total;
}

/**
 * @brief 统计"当前入队帧"的写出完成情况，用于更新帧计数。
 * @note  队列以字节为单位，帧边界不单独记账；帧计数在入队时按帧累加
 *        （m_framesSent 语义为「已受理入队的帧数」，实际落地由队列推进）。
 */
static bool XLinkSessionPrivate_sendWithPrefix(XLinkSession* self,
                                               const XLinkFrameHeader* frame,
                                               const uint8_t* prefix,
                                               uint32_t prefixLen,
                                               const uint8_t* payload,
                                               uint32_t length);

/**
 * @brief 处理缓冲区内已就绪的完整帧；返回消耗的字节数。
 * @note  onFrame 可能在处理 Goodbye/协议违例时调用 reset（清空 m_rxFilled），
 *        故每帧处理后必须复查会话是否已被复位——若已复位则立即停止本轮
 *        解析并返回已消耗字节数，否则会带着过期的 available 继续访问
 *        已被 reset 逻辑作废的缓冲区（越界访问）。
 */
static uint32_t XLinkSessionPrivate_consumeFrames(XLinkSession* self,
                                                  uint32_t available)
{
    uint8_t hdrBuf[XLINK_HEADER_SIZE];
    XLinkFrameHeader frame;
    uint32_t consumed = 0;

    while (available - consumed >= XLINK_HEADER_SIZE) {
        XMemcpy(hdrBuf, &self->m_rxBuffer[consumed], XLINK_HEADER_SIZE);
        if (!XLinkCodec_decodeHeader(hdrBuf, XLINK_HEADER_SIZE, &frame)) {
            /* 协议违例：直接断链并作废本轮缓冲，不让畸形帧进入业务层。 */
            XPrintf("XLinkSession: 协议违例 available=%u consumed=%u\n",
                    (unsigned)available, (unsigned)consumed);
            self->m_stats.m_protocolErrors++;
            xlinkSessionNoteResetReason("protocol-error");
            XLinkSession_reset(self);
            return XLINK_HEADER_SIZE;
        }

        uint32_t frameLen = XLINK_HEADER_SIZE + frame.m_payloadLen;
        if (available - consumed < frameLen)
            break; /* 半帧：留待下次 pump */

#if XLINK_TRACE_FRAMES
        XPrintf("[xltrace] t=%llu RX cls=%u code=0x%04X len=%u\n",
                (unsigned long long)XDateTime_currentMSecsSinceEpoch(),
                (unsigned)frame.m_msgClass, (unsigned)frame.m_msgCode,
                (unsigned)frame.m_payloadLen);
#endif
        XLinkSessionPrivate_onFrame(self, &frame,
                                    frame.m_payloadLen
                                        ? &self->m_rxBuffer[consumed + XLINK_HEADER_SIZE]
                                        : NULL);
        self->m_stats.m_framesReceived++;
        consumed += frameLen;

        /* onFrame 可能已复位会话（Goodbye 等）：缓冲基准已变，必须停止。 */
        if (self->m_rxFilled == 0)
            return consumed;
    }
    return consumed;
}

/* ========================================================================== */
/*                        传输挂载                                           */
/* ========================================================================== */

bool XLinkSession_setDevice(XLinkSession* self, XIODevice* device)
{
    if (ISNULL(self, "XLinkSession_setDevice self"))
        return false;

    /* 换设备前先摘掉旧设备的 readyRead 接线（旧设备归调用方所有且此时存活），
       防止旧链路的收包事件泵到新设备上。 */
    if (self->m_device) {
        XObject_disconnect((XObject*)self->m_device,
                             XSignal(XIODevice_readyRead_signal),
                             (XObject*)self, VXLinkSession_onReadyRead);
    }

    XLinkSessionPrivate_stopTimer(self);
    XLinkSessionPrivate_clearTables(self);
    self->m_rxFilled = 0;
    self->m_remoteVersion = 0;
    self->m_remoteCapability = 0;
    self->m_peerDeclaredCapability = 0;
    self->m_helloSent = false;
    self->m_attachTick = 0;
    self->m_authStartTick = 0;
    /* 【复用根修】收发时间戳必须随旧链路作废：静默判线（pump）只认
       m_lastReceiveTick，会话对象复用（同一对象挂新传输）时若残留上一链路
       的空闲时刻，新链路第一拍 pump 的 nowMs - 旧时刻 就会超过
       XLINK_HEARTBEAT_TIMEOUT_MS，健康的链路会被立刻误判断开。
       m_lastSendTick 是主动心跳基准，同理归零；m_nowTick 归零让"本链路
       尚未取到过时刻"重新可识别（下面的 m_attachTick 取 0 起算即依赖它）。
       新增的 m_lastTxProgressTick（发方向判线起算点）同理归零：残留旧链路
       的起算时刻会让新链路首拍就满足 (nowMs - 旧值) > 阈值而误判断开。
       m_desyncSinceTick（推送失步起算点）同理归零：失步是链路级状态，
       换链路后旧失步窗不得渗透（累计计数 m_txOverflowFrames 保留，
       与统计口径一致）。 */
    self->m_lastReceiveTick = 0;
    self->m_lastSendTick = 0;
    self->m_nowTick = 0;
    self->m_lastTxProgressTick = 0;
    self->m_desyncSinceTick = 0;
    self->m_authRequired = false;
    self->m_authPassed = false;
#if XLINK_AUTH_ON
    self->m_authFailures = 0;
    self->m_authRole = XLinkAuthRole_Anonymous;
    if (self->m_authUser) XContainer_clear_base((XContainer*)self->m_authUser);
    /* 挑战上下文同样随链路作废（与 reset() 同口径）：会话对象复用（同一
       对象挂新传输或 setDevice(NULL) 摘除后重挂）时若残留上一链路的
       H/nonce 与迭代次数，服务端重挂后重新 setAuthLookup 置回
       m_authRequired，旧 AuthResponse 即可凭残留的 m_authChallengeSent/
       m_authIterations 通过 handleAuthResponse 的门槛构成跨链路重放；
       客户端侧残留的 H/nonce 同样能让重放的旧 AuthResult 通过
       handleAuthResult 的服务端证明校验。 */
    XLinkAuth_secureZero(self->m_authHash, sizeof(self->m_authHash));
    XLinkAuth_secureZero(self->m_authNonce, sizeof(self->m_authNonce));
    self->m_authIterations = 0;
    self->m_authChallengeSent = false;
#endif
    /* 换设备/断开：丢弃尚未写出的残余帧（旧链路的数据不该泄漏到新链路）。 */
    self->m_txHead = 0;
    self->m_txTail = 0;
    self->m_txUsed = 0;

    if (ISNULL(device, "XLinkSession_setDevice device")) {
        self->m_device = NULL;
        XLinkSessionPrivate_setState(self, XLinkSessionState_Inactive);
        return true;
    }

    self->m_device = device;
    self->m_attachTick = self->m_nowTick;  /* 握手超时起算（首拍 nowTick 为 0 则下一拍补记） */
    XLinkSessionPrivate_setState(self, XLinkSessionState_Connected);
    XLinkSessionPrivate_attachAsync(self, device);
    return true;
}

void XLinkSession_reset(XLinkSession* self)
{    if (ISNULL(self, "XLinkSession_reset self"))
        return;
    /* 定时器随链路一起停：Inactive 态下节拍只会空转。重连经 setDevice 重启。 */
    XLinkSessionPrivate_stopTimer(self);
    XLinkSessionPrivate_clearTables(self);
    self->m_rxFilled = 0;
    self->m_helloSent = false;
    self->m_attachTick = 0;
    self->m_authStartTick = 0;
    /* 【复用根修】收发时间戳随链路作废，理由同 setDevice：reset 后会话常被
       复用去挂新传输，残留的 m_lastReceiveTick 会让新链路第一拍 pump 的
       静默判线（nowMs - 旧时刻 > XLINK_HEARTBEAT_TIMEOUT_MS）立刻成立而
       误判断开；m_lastSendTick 是主动心跳基准，m_nowTick 是本链路时刻快照，
       一并归零，避免旧链路的时刻渗透进新链路的超时判定。新增的
       m_lastTxProgressTick（发方向判线起算点）同理归零。
       m_desyncSinceTick（推送失步起算点）同理归零，理由同 setDevice。 */
    self->m_lastReceiveTick = 0;
    self->m_lastSendTick = 0;
    self->m_nowTick = 0;
    self->m_lastTxProgressTick = 0;
    self->m_desyncSinceTick = 0;
    self->m_authRequired = false;
    self->m_authPassed = false;
#if XLINK_AUTH_ON
    self->m_authFailures = 0;
    self->m_authRole = XLinkAuthRole_Anonymous;
    if (self->m_authUser) XContainer_clear_base((XContainer*)self->m_authUser);
    /* 挑战上下文同样随链路作废：会话对象复用时若残留上一链路的 H/nonce
       与迭代次数，新链路的应答会带着旧挑战通过 handleAuthResponse 的
       m_authChallengeSent/m_authIterations 门槛，构成跨链路重放窗口。 */
    XLinkAuth_secureZero(self->m_authHash, sizeof(self->m_authHash));
    XLinkAuth_secureZero(self->m_authNonce, sizeof(self->m_authNonce));
    self->m_authIterations = 0;
    self->m_authChallengeSent = false;
#endif
    /* 残帧随链路作废：未写出的队列内容不再属于任何连接。 */
    self->m_txHead = 0;
    self->m_txTail = 0;
    self->m_txUsed = 0;
    self->m_stats.m_resets++;
    XLinkSessionPrivate_setState(self, XLinkSessionState_Inactive);
}

void XLinkSession_onDisconnected(XLinkSession* self)
{
    if (ISNULL(self, "XLinkSession_onDisconnected self"))
        return;
    if (self->m_state == XLinkSessionState_Inactive)
        return; /* 幂等：已复位。 */
    /* 传输已断：复位会话（清订阅表/待应答/积压队列），使
     * XLinkServerPrivate_reap 能回收它、应用 tick 不再往死链路推数据。
     * 设备本身不在此关闭——生命周期归持有者。 */
    XPrintf("[xlsess] 传输断开，会话复位（原 state=%d，积压=%uB）\n",
            (int)self->m_state, (unsigned)self->m_txUsed);
    xlinkSessionNoteResetReason("peer-disconnected");
    XLinkSession_reset(self);
}

/* ========================================================================== */
/*                        收发                                               */
/* ========================================================================== */

void XLinkSession_pump(XLinkSession* self, uint32_t nowMs)
{
    int64_t available;
    uint32_t consumed;

    if (ISNULL(self, "XLinkSession_pump self"))
        return;
    if (!self->m_device || self->m_state == XLinkSessionState_Inactive)
        return;

    /* 记录本轮时刻：供发请求打时间戳、心跳间隔判定使用（本类不自行取时）。 */
    self->m_nowTick = nowMs;

    /* 发送队列续写：上一轮（或入队时）未写完的字节在此推进。
       短写只推进游标不丢数据——非阻塞 TCP 的背压由此自然吸收。 */
#if XLINK_TX_QUEUE_BYTES > 0
    if (self->m_txUsed > 0)
        XLinkSessionPrivate_txFlush(self);
#endif

    /* 握手超时：挂载后长时间未握手完成（半开连接）即断开回收。
       已进入 Ready/Authenticating 的链路不再受此约束（认证另有超时）。
       m_attachTick 为 0 表示尚未取到过有效时刻（首拍前），以本拍补记起算。 */
    if (self->m_handshakeTimeoutMs > 0
        && self->m_state == XLinkSessionState_Connected) {
        if (self->m_attachTick == 0)
            self->m_attachTick = nowMs;
        else if (nowMs >= self->m_attachTick
                 && (nowMs - self->m_attachTick) > self->m_handshakeTimeoutMs) {
            XLinkSession_reset(self);
            return;
        }
    }

#if XLINK_AUTH_ON
    /* 认证超时：进入 Authenticating 后长期无结果即断开（服务端资源不被悬挂）。 */
    if (self->m_authTimeoutMs > 0
        && self->m_state == XLinkSessionState_Authenticating) {
        if (self->m_authStartTick == 0)
            self->m_authStartTick = nowMs;
        else if (nowMs >= self->m_authStartTick
                 && (nowMs - self->m_authStartTick) > self->m_authTimeoutMs) {
            xlinkSessionNoteResetReason("auth-timeout");
            XLinkSessionPrivate_authFail(self, XLinkAuthStatus_Timeout, true);
            return;
        }
    }
#endif

    /* 自动握手：Connected 态首次驱动时补发 Hello（手动已发则跳过），
       异步与手动模式共用此入口——挂载传输后无需再手写握手代码。 */
    XLinkSessionPrivate_ensureHello(self);

    /* 收到任何字节即刷新静默计时。
       不以 bytesAvailable 作为读取前提：不同传输的「可读字节数」口径与
       XIODevice_read_1 的内部读缓冲层不一定一致（回环设备即如此：前者报
       底层环占用，后者走 XIODevicePrivate 读缓冲），据其判定会把可读帧
       误判为不可读。改为直接读，读到 0 即视为本轮无可读数据。 */
    {
        /* 【越界根修】读取空间必须是**剩余容量**（cap - m_rxFilled），
           而非"已填充 + 最大载荷"再截到总容量：半帧残留（m_rxFilled > 0）
           时旧公式会向 rxBuffer 之外最多写出 m_rxFilled 字节（堆损坏，
           文件传输 4KB 分块高频出现半帧时必现）。 */
        const uint32_t cap = (uint32_t)(XLINK_HEADER_SIZE + XLINK_MAX_PAYLOAD);
        int drainRound;

        /* [2026-11-04 单次读滞留根修] 一次 pump 必须把设备里可读的数据**读空**，
         * 而不是只读一次就收工。
         *
         * 原实现每轮只调一次 `XIODevice_read_1`（最多 cap 字节），pump 又只由
         * `readyRead` 信号驱动。当一轮完成包里带进来的字节超过一次读取量、
         * 或半帧把 space 压得很小时，剩余数据会滞留在设备读缓冲里；而那个
         * 时刻的 readyRead 已经消费完了 ⇒ **没有第二次信号来触发再读** ⇒
         * 数据永久滞留，会话表现为"一直在收、却某刻起再也收不到"，
         * 6 秒后静默判线。实测症状：两端都在收发，但字节数只对上约一半
         * （客户端收 2595 / 服务端发 5590），随后同一时刻双向冻结。
         *
         * 上界用固定轮数而非 while(true)：半帧卡住时 space 可能很小，
         * 无界循环会在异常链路上空转；正常链路上几轮就能抽干。 */
        for (drainRound = 0; drainRound < 64; ++drainRound) {
            int64_t space = (int64_t)(cap - self->m_rxFilled);
            if (space <= 0) break;   /* 缓冲已满：consumeFrames 处理后下轮再读 */

            available = XIODevice_read_1(self->m_device,
                                         (char*)&self->m_rxBuffer[self->m_rxFilled],
                                         space);
            if (available <= 0) break;   /* 读空（0）或出错（<0）：本轮结束 */

            self->m_rxFilled += (uint32_t)available;
            self->m_lastReceiveTick = nowMs;
            self->m_stats.m_bytesReceived += (uint64_t)available;

            /* 抽干积压后逐帧分发：完整帧优先，半帧留待下次。
               注意：consumeFrames 内部可能因 Goodbye/协议违例调用 reset
               把 m_rxFilled 清零，此时不得再按 consumed 做搬移。 */
            consumed = XLinkSessionPrivate_consumeFrames(self, self->m_rxFilled);
            if (consumed > 0 && consumed <= self->m_rxFilled) {
                uint32_t left = self->m_rxFilled - consumed;
                if (left > 0)
                    XMemmove(self->m_rxBuffer, &self->m_rxBuffer[consumed], left);
                self->m_rxFilled = left;
            }
            /* onFrame 可能已复位会话：链路已作废，立即停止抽干。 */
            if (self->m_state == XLinkSessionState_Inactive
                || !self->m_device)
                break;
        }
    }

    /* [2026-11-05 心跳发送根修] 在判线之前先补心跳。
     *
     * 原实现只有「心跳处理」（收到就丢弃）与「静默判线」，
     * **从来没有任何代码发心跳**：于是任何客户端只要 6s
     * 内没发帧（例如停在无推送的页面上）就会被判断线——
     * 实测：空闲 6010ms 后 reset，客户端侧表现为「无故断线/重连」。
     *
     * 发送节拍取超时的 1/3（6s → 2s）：容忍两帧丢失仍不误判，
     * 并且与既有「心跳定义在 pump 中体现」的设计意图一致。 */
    if (XLINK_HEARTBEAT_TIMEOUT_MS > 0
        && self->m_state != XLinkSessionState_Inactive
        && self->m_state != XLinkSessionState_Connected
        && self->m_lastSendTick != 0
        && nowMs >= self->m_lastSendTick
        && (nowMs - self->m_lastSendTick) > (XLINK_HEARTBEAT_TIMEOUT_MS / 3u)) {
        XLinkSession_sendSession(self, XLinkSessionCode_Heartbeat, NULL, 0);
    }

#if XLINK_TX_QUEUE_BYTES > 0
    /* [发方向判线] 与收方向静默判线严格对称，补的是「收通发不通」的单向
       故障：收方向持续有对端数据/心跳刷新 m_lastReceiveTick（故下面的静默
       判线永不成立），但发方向 write 恒 <=0、队列持续积压——会话停在 Ready
       却永远投不出推送。纯半开（双向断、无 FIN）本就会被下面的 6s 静默
       判线 reset，本判线在该场景是冗余、不会更早触发。
       判的是「连续 6s 零进展且此刻仍有积压」，不是累计失败次数：任意一次
       written>0（哪怕短写 1 字节）或队列排空都把 m_lastTxProgressTick 清 0
       （见 txFlush），与收方向「收到任意字节即刷新」完全同构，正常非阻塞
       TCP 背压（EWOULDBLOCK/短写）250ms 一拍内窗口重开即恢复，不误杀。
       文件传输长停滞由 XLinkSession_keepAlive 清零本起算点（逃生阀），避免
       比文件引擎自身 30s 空闲容忍更激进地 reset 健康的大文件传输。
       双闸 m_lastTxProgressTick != 0 / m_txUsed > 0 分别要求「确实已连续
       零写出」「此刻仍有要保护的数据」。 */
    if (XLINK_HEARTBEAT_TIMEOUT_MS > 0 && self->m_lastTxProgressTick != 0
        && self->m_txUsed > 0 && nowMs >= self->m_lastTxProgressTick
        && (nowMs - self->m_lastTxProgressTick) > XLINK_HEARTBEAT_TIMEOUT_MS) {
        xlinkSessionNoteResetReason("tx-silence");
        XPrintf("XLinkSession: 发方向判线（持续写失败 %ums > %ums，积压 %uB，"
                "本链路累计收 %llu / 发 %llu 字节）\n",
                (unsigned)(nowMs - self->m_lastTxProgressTick),
                (unsigned)XLINK_HEARTBEAT_TIMEOUT_MS,
                (unsigned)self->m_txUsed,
                (unsigned long long)self->m_stats.m_bytesReceived,
                (unsigned long long)self->m_stats.m_bytesSent);
        XLinkSession_reset(self);
        return;
    }
    /* [推送失步踢线] Publish 队满拒帧后长期不排空 = 消费端过慢（写入尚能
     * 滴漏，上面的发方向判线「任一写出即复位」永不成立，收方向又持续有
     * 心跳刷新）——这正是「界面数据冻结、连接显示正常」的静默冻结窗口。
     * 淘汰慢消费方：客户端自动重连 + 重订阅 + 订阅即补发，完成再同步。 */
    if (self->m_txDesyncKickMs > 0 && self->m_desyncSinceTick != 0
        && self->m_txUsed > 0 && nowMs >= self->m_desyncSinceTick
        && (nowMs - self->m_desyncSinceTick) > self->m_txDesyncKickMs) {
        xlinkSessionNoteResetReason("tx-desync");
        XPrintf("XLinkSession: 推送失步踢线（队满拒帧 %u 次，失步 %ums > %ums "
                "未排空，积压 %uB，本链路累计收 %llu / 发 %llu 字节）\n",
                (unsigned)self->m_txOverflowFrames,
                (unsigned)(nowMs - self->m_desyncSinceTick),
                (unsigned)self->m_txDesyncKickMs,
                (unsigned)self->m_txUsed,
                (unsigned long long)self->m_stats.m_bytesReceived,
                (unsigned long long)self->m_stats.m_bytesSent);
        XLinkSession_reset(self);
        return;
    }
#endif

    /* 静默超时判线。 */
    if (XLINK_HEARTBEAT_TIMEOUT_MS > 0 && self->m_lastReceiveTick != 0
        && nowMs >= self->m_lastReceiveTick
        && (nowMs - self->m_lastReceiveTick) > XLINK_HEARTBEAT_TIMEOUT_MS) {
        xlinkSessionNoteResetReason("heartbeat-silence");
        /* [永久诊断 2026-11-04] 静默判线是"联调时链路莫名断开"最常见的
         * 终局，过去只 reset、不留任何痕迹，排查只能从外部（netstat/对端
         * 日志）反推。这里保留一行可观测记录：空闲时长 + 本链路累计收发
         * 字节，足以立刻区分「对端没发」「我方没读到」「发了但解析不出」。 */
        XPrintf("XLinkSession: 静默超时判线（空闲 %ums > %ums，"
                "本链路累计收 %llu / 发 %llu 字节）\n",
                (unsigned)(nowMs - self->m_lastReceiveTick),
                (unsigned)XLINK_HEARTBEAT_TIMEOUT_MS,
                (unsigned long long)self->m_stats.m_bytesReceived,
                (unsigned long long)self->m_stats.m_bytesSent);
        XLinkSession_reset(self);
        return;
    }

    /* 请求自动超时与重试（被动模式下 m_requestTimeoutMs=0 整段跳过，
       行为与无自动超时时完全一致）。
       判定口径：严格大于阈值才算超时。扫描在收包消化之后进行——本圈
       刚收到的应答已先出表，不会被误判超时。 */
    if (self->m_requestTimeoutMs > 0) {
        int i;
        for (i = 0; i < XLINK_PENDING_SLOTS; i++) {
            XLinkPendingRequest* slot = &self->m_pending[i];
            XLinkFrameHeader frame;
            if (!slot->m_used)
                continue;
            if (slot->m_sendTick == 0) {
                /* 从未 pump 过时发出的请求以 m_nowTick=0 打戳（见 sendRequest
                   注释）：本拍起算，绝不据此判超时——否则判定式 nowMs >= 0
                   恒真，异步模式首拍真实单调毫秒远超阈值，刚发出的请求会被
                   立即重发/终局（非幂等命令被执行两次的根源）。 */
                slot->m_sendTick = nowMs;
                continue;
            }
            if (!(nowMs >= slot->m_sendTick
                  && (nowMs - slot->m_sendTick) > self->m_requestTimeoutMs))
                continue;
            if (slot->m_retryCount < self->m_retryCount) {
                /* 原 requestId 静默重发：对端按同一关联 id 应答，不换 id。 */
                frame.m_payloadLen = slot->m_payloadLen;
                frame.m_msgClass = XLinkMsgClass_Request;
                frame.m_msgCode = slot->m_command;
                frame.m_requestId = slot->m_requestId;
                /* 重发必须原样回填数据类型：否则 JSON/BSON 请求超时重发后
                   对端会按 Raw 处理载荷，解析失败。 */
                frame.m_dataType = slot->m_dataType;
                if (XLinkSession_send(self, &frame,
                                      slot->m_payloadLen ? slot->m_payload
                                                         : NULL)) {
                    slot->m_sendTick = nowMs; /* 重发起算，递增重试计数 */
                    slot->m_retryCount++;
                    continue;
                }
                /* 重发失败（链路已坏）：立即终局，不逐圈空转重试。 */
            }
            /* 额度用尽 / 不可重试 / 重发失败：终局上报并出表。
               先出表再发射——槽内回调若重入 sendRequest 可安全复用本槽。 */
            slot->m_used = false;
            XLinkSession_requestFinished_signal(self, slot->m_requestId,
                                                slot->m_command, false);
        }
    }

    /* 主动心跳：握手完成后按间隔发 Heartbeat，供对端刷新其静默计时。 */
    if (XLINK_HEARTBEAT_INTERVAL_MS > 0
        && self->m_state == XLinkSessionState_Ready) {
        uint32_t base = self->m_lastSendTick ? self->m_lastSendTick
                                            : self->m_lastReceiveTick;
        if (base == 0 || (nowMs >= base
            && (nowMs - base) >= XLINK_HEARTBEAT_INTERVAL_MS)) {
            bool hb = XLinkSession_sendSession(self, XLinkSessionCode_Heartbeat,
                                               NULL, 0);
        }
    }
}

bool XLinkSession_send(XLinkSession* self, const XLinkFrameHeader* frame,
                       const uint8_t* payload)
{
    if (ISNULL(self, "XLinkSession_send self")
        || ISNULL(frame, "XLinkSession_send frame"))
        return false;
    if (!self->m_device || self->m_state == XLinkSessionState_Inactive)
        return false;
    if (frame->m_payloadLen > XLINK_MAX_PAYLOAD)
        return false;
    if (frame->m_payloadLen > 0 && ISNULL(payload, "XLinkSession_send payload"))
        return false;
    /* 数据类型入口校验（与解码侧同口径）：非法值发出去必被对端判协议违例
       并断链，不如在发送侧就地拒绝，让调用方立刻看到失败。 */
    if (!XLinkSessionPrivate_isDataTypeValid((XLinkDataType)frame->m_dataType))
        return false;

    return XLinkSessionPrivate_sendWithPrefix(self, frame, NULL, 0,
                                              payload, frame->m_payloadLen);
}

static bool XLinkSessionPrivate_sendWithPrefix(XLinkSession* self,
                                               const XLinkFrameHeader* frame,
                                               const uint8_t* prefix,
                                               uint32_t prefixLen,
                                               const uint8_t* payload,
                                               uint32_t length)
{
    uint8_t hdrBuf[XLINK_HEADER_SIZE];
    uint8_t stackBuf[256];
    uint8_t* buf;
    int64_t total;
    int64_t written;

    if (ISNULL(self, "XLinkSessionPrivate_sendWithPrefix self")
        || ISNULL(frame, "XLinkSessionPrivate_sendWithPrefix frame"))
        return false;
    if (!self->m_device || self->m_state == XLinkSessionState_Inactive)
        return false;
    if (length > XLINK_MAX_PAYLOAD || prefixLen > XLINK_MAX_PAYLOAD)
        return false;
    if (length > 0 && ISNULL(payload, "XLinkSessionPrivate_sendWithPrefix payload"))
        return false;

    total = (int64_t)XLINK_HEADER_SIZE + prefixLen + length;
    if (!XLinkCodec_encodeHeader(frame, hdrBuf))
        return false;

#if XLINK_TX_QUEUE_BYTES > 0
    /* 有发送队列：整帧原子入队（空间不足则整帧拒绝，绝不半帧入队），
       随后尽力立即推进；短写只推进游标，剩余字节由后续 pump 续写。
       这使非阻塞 TCP 的短写不再丢帧，也让大块文件数据可以安全排队。 */
    if (self->m_txQueue) {
        if (XLinkSessionPrivate_txSpace(self) < (uint32_t)total) {
            /* [推送失步记账 2026-11-09] 队满整帧拒绝对 Publish 是**有损**
             * 丢弃：请求/应答有超时重发兜底，发布帧（尤其变值事件帧——
             * 设备健康变化、阀告警、单次状态跃迁）没有。记失步起算点 +
             * 计数，交给两级自愈：排空瞬间 txFlush 发 txResyncNeeded
             * 补发全量；长期不排空由 pump 失步踢线淘汰慢消费方。
             * （m_nowTick 为 0 = 本链路尚未 pump 过，顺延到下一拍置位，
             *  拥塞是持续态，下一帧拒绝仍会落到置位路径。） */
            if ((XLinkMsgClass)frame->m_msgClass == XLinkMsgClass_Publish) {
                ++self->m_txOverflowFrames;
                self->m_stats.m_txOverflowFrames = self->m_txOverflowFrames;
                if (self->m_desyncSinceTick == 0 && self->m_nowTick != 0)
                    self->m_desyncSinceTick = self->m_nowTick;
            }
            return false; /* 队列满：背压，调用方稍后重试 */
        }
        XLinkSessionPrivate_txAppend(self, hdrBuf, XLINK_HEADER_SIZE);
        if (prefixLen > 0)
            XLinkSessionPrivate_txAppend(self, prefix, prefixLen);
        if (length > 0)
            XLinkSessionPrivate_txAppend(self, payload, length);
        self->m_stats.m_framesSent++;
#if XLINK_TRACE_FRAMES
        /* len 打 **payload+prefix 合计**：订阅/退订帧的 topicId 走 prefix
         * （不是 payload），只打 length 会显示成 0 而产生误导。 */
        XPrintf("[xltrace] t=%llu TX cls=%u code=0x%04X plen=%u pfx=%u queued=%u\n",
                (unsigned long long)XDateTime_currentMSecsSinceEpoch(),
                (unsigned)frame->m_msgClass, (unsigned)frame->m_msgCode,
                (unsigned)length, (unsigned)prefixLen,
                (unsigned)self->m_txUsed);
#endif
        XLinkSessionPrivate_txFlush(self);
        return true;
    }
#endif

    /* 无发送队列（XLINK_TX_QUEUE_BYTES=0 或队列申请失败）：退回单次原子写。
       缓冲优先用会话常驻发送缓冲（仅 XLINK_TX_QUEUE_BYTES=0 时存在，与
       接收缓冲对称），稳态零堆分配；仅当常驻缓冲不可用且帧超大时才退回
       一次性堆申请。 */
#if XLINK_TX_QUEUE_BYTES == 0
    if (self->m_txBuffer) {
        buf = self->m_txBuffer;
    } else
#endif
    if (total <= (int64_t)sizeof(stackBuf)) {
        buf = stackBuf;
    } else {
        buf = (uint8_t*)XMalloc_System((size_t)total);
        if (!buf)
            return false;
    }

    XMemcpy(buf, hdrBuf, XLINK_HEADER_SIZE);
    if (prefixLen > 0)
        XMemcpy(&buf[XLINK_HEADER_SIZE], prefix, prefixLen);
    if (length > 0)
        XMemcpy(&buf[XLINK_HEADER_SIZE + prefixLen], payload, length);

    written = XIODevice_write_1(self->m_device, (const char*)buf, total);
#if XLINK_TX_QUEUE_BYTES == 0
    if (buf != stackBuf && buf != self->m_txBuffer)
#else
    if (buf != stackBuf)
#endif
        XFree_System(buf);

    if (written != total)
        return false;
    /* 【心跳基准守卫】同 txFlush：m_nowTick 为 0（本链路未取过时刻）时
       不写心跳基准戳；统计照常累计。 */
    if (self->m_nowTick != 0)
        self->m_lastSendTick = self->m_nowTick;
    self->m_stats.m_bytesSent += (uint64_t)total;
    self->m_stats.m_framesSent++;
    return true;
}

bool XLinkSession_sendSession(XLinkSession* self, XLinkSessionCode code,
                              const uint8_t* payload, uint32_t length)
{
    XLinkFrameHeader frame;
    bool ok;
    frame.m_payloadLen = length;
    frame.m_msgClass = XLinkMsgClass_Session;
    frame.m_msgCode = (uint16_t)code;
    frame.m_requestId = 0;
    frame.m_dataType = XLinkDataType_Raw; /* 会话帧载荷非业务数据，恒 Raw */
    ok = XLinkSession_send(self, &frame, payload);
    if (ok && code == XLinkSessionCode_Hello)
        self->m_helloSent = true; /* 手动握手与自动握手互斥，防重复 Hello */
    return ok;
}

bool XLinkSession_sendRequest(XLinkSession* self, uint16_t command,
                              const uint8_t* payload, uint32_t length,
                              uint32_t* outRequestId)
{
    return XLinkSession_sendRequest_ex(self, command, XLinkDataType_Raw,
                                       payload, length, outRequestId);
}

bool XLinkSession_sendRequest_ex(XLinkSession* self, uint16_t command,
                                 XLinkDataType dataType,
                                 const uint8_t* payload, uint32_t length,
                                 uint32_t* outRequestId)
{
    XLinkFrameHeader frame;
    uint32_t id;

    if (ISNULL(self, "XLinkSession_sendRequest_ex self"))
        return false;
    if (!XLinkSessionPrivate_isDataTypeValid(dataType))
        return false; /* 非法格式：发出去必被对端判违例，就地拒绝 */

    id = XLinkSessionPrivate_nextRequestId(self);
    /* 发送时间戳取自最近一次 pump 传入的 nowTick（本类不自行取时，见头文件时间口径），
       未 pump 过时 m_nowTick 为 0，超时判定退化为"下次 pump 起算"，不误报。
       同时快照载荷进槽（不超过 XLINK_RETRY_PAYLOAD_MAX 才可自动重发）。 */
    if (!XLinkSessionPrivate_addPending(self, id, command, dataType,
                                        self->m_nowTick, payload, length))
        return false; /* 表满：拒绝发请求，避免对端应答无槽可落 */

    frame.m_payloadLen = length;
    frame.m_msgClass = XLinkMsgClass_Request;
    frame.m_msgCode = command;
    frame.m_requestId = id;
    frame.m_dataType = (uint8_t)dataType;
    if (!XLinkSession_send(self, &frame, payload)) {
        XLinkSessionPrivate_removePending(self, id);
        return false;
    }
    if (outRequestId)
        *outRequestId = id;
    return true;
}

bool XLinkSession_sendResponse(XLinkSession* self, uint32_t requestId,
                               uint16_t command, const uint8_t* payload,
                               uint32_t length)
{
    return XLinkSession_sendResponse_ex(self, requestId, command,
                                        XLinkDataType_Raw, payload, length);
}

bool XLinkSession_sendResponse_ex(XLinkSession* self, uint32_t requestId,
                                  uint16_t command, XLinkDataType dataType,
                                  const uint8_t* payload, uint32_t length)
{
    XLinkFrameHeader frame;
    if (!XLinkSessionPrivate_isDataTypeValid(dataType))
        return false;
    frame.m_payloadLen = length;
    frame.m_msgClass = XLinkMsgClass_Response;
    frame.m_msgCode = command;
    frame.m_requestId = requestId;
    frame.m_dataType = (uint8_t)dataType;
    return XLinkSession_send(self, &frame, payload);
}

bool XLinkSession_sendPublish(XLinkSession* self, uint32_t topicId,
                              const uint8_t* payload, uint32_t length)
{
    return XLinkSession_sendPublish_ex(self, topicId, XLinkDataType_Raw,
                                       payload, length);
}

bool XLinkSession_sendPublish_ex(XLinkSession* self, uint32_t topicId,
                                 XLinkDataType dataType,
                                 const uint8_t* payload, uint32_t length)
{
    XLinkFrameHeader frame;
    uint8_t topicBuf[4];

    if (ISNULL(self, "XLinkSession_sendPublish_ex self"))
        return false;
    if (topicId < XLINK_TOPIC_USER_BASE)
        return false;
    if (!XLinkSessionPrivate_isDataTypeValid(dataType))
        return false;

    /* topicId 完整 u32 置于载荷首 4 字节（msgCode 只承载低 16 位，见 XLinkProto.h
       topicId 承载规则）：前缀与业务载荷由 sendWithPrefix 一次拼入常驻发送
       缓冲后单次原子写出——既不拆帧，也不多一次整帧拷贝。 */
    XMemory_write_data(&topicBuf[0], XBYTE_ORDER_LITTLE_ENDIAN,
                       (const uint8_t*)&topicId, sizeof(topicId));

    frame.m_msgClass = XLinkMsgClass_Publish;
    frame.m_msgCode = (uint16_t)(topicId & 0xFFFFu);
    frame.m_requestId = 0;
    frame.m_dataType = (uint8_t)dataType;

    if (length == 0 || ISNULL(payload, "XLinkSession_sendPublish_ex payload"))
        length = 0;

    /* XLINK_MAX_PAYLOAD 约束的是「线上载荷总量」（含 topicId 前缀）：
       业务载荷可用上限为 XLINK_MAX_PAYLOAD - 4（u32 topicId）。 */
    if (length > XLINK_MAX_PAYLOAD - 4)
        return false;

    frame.m_payloadLen = 4 + length;
    return XLinkSessionPrivate_sendWithPrefix(self, &frame, topicBuf, 4,
                                              payload, length);
}

/* ========================================================================== */
/*                        订阅                                               */
/* ========================================================================== */

bool XLinkSession_subscribe(XLinkSession* self, uint32_t topicId)
{
    XLinkFrameHeader frame;
    uint8_t topicBuf[4];
    if (ISNULL(self, "XLinkSession_subscribe self"))
        return false;
    if (topicId < XLINK_TOPIC_USER_BASE)
        return false;
    /* 幂等：重复订阅等价一次——不重复占定容表槽位、不向对端重发帧。 */
    if (XLinkSession_isSubscribed(self, topicId))
        return true;
    if (!XLinkSessionPrivate_addSub(self, topicId))
        return false; /* 表满 */

    /* 完整 u32 topicId 走载荷首 4 字节（见 XLinkProto.h topicId 承载规则）。 */
    XMemory_write_data(&topicBuf[0], XBYTE_ORDER_LITTLE_ENDIAN,
                       (const uint8_t*)&topicId, sizeof(topicId));
    frame.m_payloadLen = 4;
    frame.m_msgClass = XLinkMsgClass_Subscribe;
    frame.m_msgCode = (uint16_t)(topicId & 0xFFFFu);
    frame.m_requestId = 0;
    frame.m_dataType = XLinkDataType_Raw; /* 订阅帧载荷仅 topicId，无数据类型 */
    if (!XLinkSessionPrivate_sendWithPrefix(self, &frame, topicBuf, 4,
                                            NULL, 0)) {
        XLinkSessionPrivate_removeSub(self, topicId);
        return false;
    }
    return true;
}

bool XLinkSession_unsubscribe(XLinkSession* self, uint32_t topicId)
{
    XLinkFrameHeader frame;
    uint8_t topicBuf[4];
    if (ISNULL(self, "XLinkSession_unsubscribe self"))
        return false;
    if (topicId < XLINK_TOPIC_USER_BASE)
        return false;
    if (!XLinkSessionPrivate_removeSub(self, topicId))
        return false; /* 未订阅：不发无意义帧 */

    XMemory_write_data(&topicBuf[0], XBYTE_ORDER_LITTLE_ENDIAN,
                       (const uint8_t*)&topicId, sizeof(topicId));
    frame.m_payloadLen = 4;
    frame.m_msgClass = XLinkMsgClass_Unsubscribe;
    frame.m_msgCode = (uint16_t)(topicId & 0xFFFFu);
    frame.m_requestId = 0;
    frame.m_dataType = XLinkDataType_Raw; /* 退订帧载荷仅 topicId，无数据类型 */
    return XLinkSessionPrivate_sendWithPrefix(self, &frame, topicBuf, 4,
                                              NULL, 0);
}

bool XLinkSession_isSubscribed(const XLinkSession* self, uint32_t topicId)
{
    int i;
    if (ISNULL(self, "XLinkSession_isSubscribed self"))
        return false;
    for (i = 0; i < XLINK_TOPIC_SLOTS; i++) {
        if ((self->m_subscriptionUsed & (1u << (unsigned)i))
            && self->m_subscriptions[i].m_topicId == topicId)
            return true;
    }
    return false;
}

/* ========================================================================== */
/*                        待应答查询                                         */
/* ========================================================================== */

bool XLinkSession_isPending(const XLinkSession* self, uint32_t requestId)
{
    int i;
    if (ISNULL(self, "XLinkSession_isPending self"))
        return false;
    for (i = 0; i < XLINK_PENDING_SLOTS; i++) {
        if (self->m_pending[i].m_used && self->m_pending[i].m_requestId == requestId)
            return true;
    }
    return false;
}

/* ========================================================================== */
/*                        属性                                               */
/* ========================================================================== */

bool XLinkSession_setDispatchCallback(XLinkSession* self,
                                      XLinkSessionDispatchCallback callback,
                                      void* userData)
{
    if (ISNULL(self, "XLinkSession_setDispatchCallback self"))
        return false;
    self->m_dispatchCallback = callback;
    self->m_userData = userData;
    return true;
}

bool XLinkSession_setCapability(XLinkSession* self, uint16_t capability)
{
    if (ISNULL(self, "XLinkSession_setCapability self"))
        return false;
    self->m_localCapability = capability;
    return true;
}

uint16_t XLinkSession_negotiatedCapability(const XLinkSession* self)
{
    if (ISNULL(self, "XLinkSession_negotiatedCapability self"))
        return 0;
    return self->m_remoteCapability;
}

uint16_t XLinkSession_remoteVersion(const XLinkSession* self)
{
    if (ISNULL(self, "XLinkSession_remoteVersion self"))
        return 0;
    return self->m_remoteVersion;
}

XLinkSessionState XLinkSession_state(const XLinkSession* self)
{
    if (ISNULL(self, "XLinkSession_state self"))
        return XLinkSessionState_Inactive;
    return self->m_state;
}

XIODevice* XLinkSession_device(const XLinkSession* self)
{
    if (ISNULL(self, "XLinkSession_device self"))
        return NULL;
    return self->m_device;
}

bool XLinkSession_isReady(const XLinkSession* self)
{
    if (ISNULL(self, "XLinkSession_isReady self"))
        return false;
    return self->m_state == XLinkSessionState_Ready;
}

/* ========================================================================== */
/*                  请求自动超时与重试（自动模式配置）                         */
/* ========================================================================== */

bool XLinkSession_setNumberOfRetries(XLinkSession* self, uint8_t count)
{
    if (ISNULL(self, "XLinkSession_setNumberOfRetries self"))
        return false;
    self->m_retryCount = count;
    return true;
}

uint8_t XLinkSession_numberOfRetries(const XLinkSession* self)
{
    if (ISNULL(self, "XLinkSession_numberOfRetries self"))
        return 0;
    return self->m_retryCount;
}

bool XLinkSession_setRequestTimeout(XLinkSession* self, uint32_t ms)
{
    if (ISNULL(self, "XLinkSession_setRequestTimeout self"))
        return false;
    self->m_requestTimeoutMs = ms;
    return true;
}

uint32_t XLinkSession_requestTimeout(const XLinkSession* self)
{
    if (ISNULL(self, "XLinkSession_requestTimeout self"))
        return 0;
    return self->m_requestTimeoutMs;
}

/* ========================================================================== */
/*                        发送队列与统计                                     */
/* ========================================================================== */

uint32_t XLinkSession_pendingBytes(const XLinkSession* self)
{
    if (ISNULL(self, "XLinkSession_pendingBytes self"))
        return 0;
    return self->m_txUsed;
}

bool XLinkSession_stats(const XLinkSession* self, XLinkSessionStats* out)
{
    if (ISNULL(self, "XLinkSession_stats self") || !out)
        return false;
    *out = self->m_stats;
    return true;
}

bool XLinkSession_keepAlive(XLinkSession* self, uint32_t nowMs)
{
    if (ISNULL(self, "XLinkSession_keepAlive self"))
        return false;
    if (!self->m_device || self->m_state == XLinkSessionState_Inactive)
        return false;
    if (nowMs == 0)
        nowMs = XLinkSessionPrivate_nowMs();
    self->m_lastReceiveTick = nowMs;
    self->m_lastSendTick = nowMs;
    self->m_nowTick = nowMs;
    /* [逃生阀同步] 文件传输活跃期（XLinkFileTransfer / XLinkFileServer）用本
       接口抑制「收方向静默判线」以容忍 IOCP 大流量后 send/recv 完成的数秒
       停滞（XLink_config.h 默认 6s，文件引擎另有 30s 空闲容忍）。新增的发
       方向判线同样必须随这里归零：否则传输停滞时收方向被放行、发方向却在
       6s 后被判死，比文件引擎自身容忍度激进、会误杀健康的大文件传输。 */
    self->m_lastTxProgressTick = 0;
    return true;
}

bool XLinkSession_setHandshakeTimeout(XLinkSession* self, uint32_t ms)
{
    if (ISNULL(self, "XLinkSession_setHandshakeTimeout self"))
        return false;
    self->m_handshakeTimeoutMs = ms;
    return true;
}

uint32_t XLinkSession_handshakeTimeout(const XLinkSession* self)
{
    if (ISNULL(self, "XLinkSession_handshakeTimeout self"))
        return 0;
    return self->m_handshakeTimeoutMs;
}

/* ========================================================================== */
/*                        登录认证公开 API                                   */
/* ========================================================================== */

#if XLINK_AUTH_ON

bool XLinkSession_setAuthLookup(XLinkSession* self,
                                XLinkSessionAuthLookupCallback callback,
                                void* userData)
{
    if (ISNULL(self, "XLinkSession_setAuthLookup self"))
        return false;
    self->m_authLookup = callback;
    self->m_authLookupUserData = userData;
    /* 设置查表回调即"本端要求认证"：握手后进入 Authenticating。
       同时声明 Auth 能力位（否则对端看不到本位，交集里永远没有它）。 */
    self->m_authRequired = (callback != NULL);
    if (self->m_authRequired)
        self->m_localCapability |= XLinkCapability_Auth;
    return true;
}

bool XLinkSession_setAuthResponse(XLinkSession* self,
                                  XLinkSessionAuthResponseCallback callback,
                                  void* userData)
{
    if (ISNULL(self, "XLinkSession_setAuthResponse self"))
        return false;
    self->m_authRespond = callback;
    self->m_authRespondUserData = userData;
    return true;
}

bool XLinkSession_setAuthAllowAnonymous(XLinkSession* self, bool allow)
{
    if (ISNULL(self, "XLinkSession_setAuthAllowAnonymous self"))
        return false;
    self->m_authAllowAnonymous = allow;
    return true;
}

bool XLinkSession_setAuthUser(XLinkSession* self, const char* user)
{
    if (ISNULL(self, "XLinkSession_setAuthUser self") || !user)
        return false;
    if (!self->m_authPendingUser)
        return false;
    return XString_assign_utf8(self->m_authPendingUser, user);
}

bool XLinkSession_isAuthenticated(const XLinkSession* self)
{
    if (ISNULL(self, "XLinkSession_isAuthenticated self"))
        return false;
    return self->m_authPassed;
}

const char* XLinkSession_authUser_const(const XLinkSession* self)
{
    if (ISNULL(self, "XLinkSession_authUser_const self"))
        return NULL;
    if (!self->m_authPassed || !self->m_authUser
        || XString_isEmpty_base(self->m_authUser))
        return NULL;
    return XString_toUtf8(self->m_authUser);
}

uint8_t XLinkSession_authRole(const XLinkSession* self)
{
    if (ISNULL(self, "XLinkSession_authRole self"))
        return XLinkAuthRole_Anonymous;
    return self->m_authRole;
}

bool XLinkSession_setAuthTimeout(XLinkSession* self, uint32_t ms)
{
    if (ISNULL(self, "XLinkSession_setAuthTimeout self"))
        return false;
    self->m_authTimeoutMs = ms;
    return true;
}

bool XLinkSession_setAuthFailureLimit(XLinkSession* self, uint8_t limit)
{
    if (ISNULL(self, "XLinkSession_setAuthFailureLimit self"))
        return false;
    self->m_authFailureLimit = limit ? limit : 1;
    return true;
}

void* XLinkSession_authChallenge_signal(XLinkSession* self, const char* user,
                                        int result)
{
    XEmitSignal(self, XLinkSession_authChallenge_signal,
        XVarList_Create(XVar(const char*, user), XVar(int, result)),
        NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XLinkSession_authChanged_signal(XLinkSession* self, bool passed,
                                      uint8_t status, uint8_t role)
{
    XEmitSignal(self, XLinkSession_authChanged_signal,
        XVarList_Create(XVar(bool, passed), XVar(uint8_t, status),
                        XVar(uint8_t, role)),
        NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XLinkSession_txResyncNeeded_signal(XLinkSession* self)
{
    /* 参数：被拒 Publish 帧累计数 + 会话指针（服务端槽据此转发应用回调）。
     * [信号函数 NULL 契约] XObject_signalIdOf 以 self=NULL 调用本函数采集
     *   信号 id（id=函数地址），故 self 解引用必须判空——只在宏内使用。
     * [XVar 取址陷阱] 宏展开是 &var，右值（强转表达式）取不了址——先落局部。 */
    int frames = self ? (int)self->m_txOverflowFrames : 0;
    XEmitSignal(self, XLinkSession_txResyncNeeded_signal,
        XVarList_Create(XVar(int, frames), XVar(XLinkSession*, self)),
        NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

bool XLinkSession_setTxDesyncKickMs(XLinkSession* self, uint32_t ms)
{
    if (ISNULL(self, "XLinkSession_setTxDesyncKickMs self"))
        return false;
    self->m_txDesyncKickMs = ms;
    return true;
}

#endif /* XLINK_AUTH_ON */

/* ========================================================================== */
/*                        文件传输钩子                                       */
/* ========================================================================== */

#if XLINK_FILE_ON

bool XLinkSession_setFileCallback(XLinkSession* self,
                                  XLinkSessionFileCallback callback,
                                  void* userData)
{
    if (ISNULL(self, "XLinkSession_setFileCallback self"))
        return false;
    self->m_fileCallback = callback;
    self->m_fileUserData = userData;
    return true;
}

#endif /* XLINK_FILE_ON */

/* ========================================================================== */
/*                        信号                                               */
/* ========================================================================== */
/* 发射写法对齐 XModbusClient：XEmitSignal 宏 + XVarList_Create(XVar(...)) +
   XEVENT_PRIORITY_NORMAL；信号标识 = 信号函数自身地址（见 XObject.h XSignal）。 */

void* XLinkSession_stateChanged_signal(XLinkSession* self,
                                       XLinkSessionState state)
{
    XEmitSignal(self, XLinkSession_stateChanged_signal,
        XVarList_Create(XVar(XLinkSessionState, state)),
        NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XLinkSession_requestFinished_signal(XLinkSession* self, uint32_t requestId,
                                          uint16_t command, bool succeeded)
{
    XEmitSignal(self, XLinkSession_requestFinished_signal,
        XVarList_Create(XVar(uint32_t, requestId), XVar(uint16_t, command),
                        XVar(bool, succeeded)),
        NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

#endif /* XLINK_ON && XLINK_SESSION_ON */
