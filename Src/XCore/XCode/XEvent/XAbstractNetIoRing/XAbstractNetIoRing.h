/**
 * @file       XAbstractNetIoRing.h
 * @brief      异步网络 I/O 事件环（SQ/CQ 双无锁队列）平台抽象 API。
 * @details    对齐 io_uring 提交/完成双队列模型（Qt 无直接对应类）；平台后端
 *             （IOCP/epoll 等）通过继承本类重载平台虚函数接入；实现只依赖
 *             XinYueC 抽象层，禁止直接调用 Win32、POSIX、Qt 或其他平台 API。
 */
#ifndef XABSTRACTNETIORING_H
#define XABSTRACTNETIORING_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#if XAbstractNetIoRing_ON

#include "XClass.h"
#include "XTypes.h"
#include "XFileDescriptor.h"
#include "XLockFreeQueue.h"
#include <stdbool.h>
#include <stdint.h>

/* ================================================================
 * SQ/CQ 容量配置
 * ================================================================ */
#ifndef XNETIORING_SQ_CAPACITY
#define XNETIORING_SQ_CAPACITY  64    /**< 提交队列容量(平台->核心的通知数) */
#endif

#ifndef XNETIORING_CQ_CAPACITY
#define XNETIORING_CQ_CAPACITY  128   /**< 完成队列容量(核心->应用的完成事件数) */
#endif

/* ================================================================
 * 虚函数表定义(基类,提供 class_init 和默认虚函数实现)
 *
 * 平台后端(XNetIoRingWin32 / XNetIoRingLinux 等)通过继承本类,
 * 在各自的 class_init 中调用 XVTABLE_INHERIT_XCLASS(XAbstractNetIoRing)
 * 继承默认实现,然后仅重载平台特定的虚函数(如 PollPlatform、
 * WaitForEvents、WakeUp、GetEventFd、RegisterEvent、Deinit)。
 * ================================================================ */
XCLASS_DEFINE_BEGING(XAbstractNetIoRing)
XCLASS_DEFINE_ENUM(XAbstractNetIoRing, GetEventFd) = XCLASS_VTABLE_GET_SIZE(XClass), /**< 获取平台事件 fd */
XCLASS_DEFINE_ENUM(XAbstractNetIoRing, ProcessSource),    /**< 处理一条 SQ 条目(如 pcap_dispatch) */
XCLASS_DEFINE_ENUM(XAbstractNetIoRing, PollPlatform),     /**< 轮询平台 I/O(如 IOCP / epoll),将完成推入 CQ */
XCLASS_DEFINE_ENUM(XAbstractNetIoRing, HasPendingInput),  /**< 检查是否有待处理输入 */
XCLASS_DEFINE_ENUM(XAbstractNetIoRing, RegisterEvent),    /**< 注册事件源(如 RegisterWaitForSingleObject) */
XCLASS_DEFINE_ENUM(XAbstractNetIoRing, UnregisterEvent),  /**< 注销事件源 */
XCLASS_DEFINE_ENUM(XAbstractNetIoRing, DispatchCQEntry),  /**< 分发一条 CQ 完成事件到应用层 */
XCLASS_DEFINE_ENUM(XAbstractNetIoRing, WaitForEvents),    /**< 阻塞等待事件(超时返回),由平台后端重载 */
XCLASS_DEFINE_ENUM(XAbstractNetIoRing, WakeUp),           /**< 唤醒阻塞中的 WaitForEvents,由平台后端重载 */
XCLASS_DEFINE_ENUM(XAbstractNetIoRing, RegisterPassiveWaitable), /**< 注册平台可等待内核就绪对象为被动事件源（见下方 API 注；2026-12-15 由 RegisterPassiveOsFd(int) 合一而来） */
XCLASS_DEFINE_ENUM(XAbstractNetIoRing, UnregisterPassiveWaitable), /**< 注销被动等待令牌事件源（对称通道） */
XCLASS_DEFINE_END(XAbstractNetIoRing)

/* ================================================================
 * 事件来源类型
 * ================================================================ */
typedef enum {
    XAbstractNetIoRing_Source_None     = 0,   /**< 无 */
    XAbstractNetIoRing_Source_Netif    = 1,   /**< 网卡数据包就绪(pcap / TAP / 硬件 ISR) */
    XAbstractNetIoRing_Source_NativeIO = 2,   /**< 系统原生异步 I/O 完成(Windows=IOCP, Linux=epoll/io_uring) */
    XAbstractNetIoRing_Source_Timer    = 3,   /**< 定时器到期(系统定时机制) */
    XAbstractNetIoRing_Source_Custom   = 4,   /**< 自定义事件 */
    XAbstractNetIoRing_Source_ISR      = 5    /**< 裸机硬件中断(UART/SPI/Ethernet DMA ISR) */
} XAbstractNetIoRing_SourceType;

/* ================================================================
 * SQ 条目 - 提交队列(平台 -> 核心)
 * ================================================================ */
typedef struct {
    XFd      m_fd;              /**< 文件描述符(fd 表索引,O(1) 查找) */
    uint32_t m_sourceData;      /**< 来源特定数据(网卡索引 / IOCP key 等) */
    uint32_t m_bytes;           /**< 传输字节数(IOCP 完成时有效) */
    /* 位域压缩:原 3×4=12B -> 4B,结构体从 24B 降至 16B */
    uint32_t m_events     : 5;  /**< 事件掩码(XSocketActType 位掩码,0-31) */
    uint32_t m_sourceType : 3;  /**< 事件来源(XAbstractNetIoRing_SourceType,0-4) */
    uint32_t m_fdType     : 4;  /**< fd 类型(XFdType,0-6,预留扩展至 15) */
    int      m_error      : 16; /**< 错误码(-32768~32767,覆盖 Windows/lwIP 错误码) */
    uint32_t              : 4;  /**< 保留位 */
} XAbstractNetIoRing_SQEntry;

/* ================================================================
 * CQ 条目 - 完成队列(核心 -> 应用)
 * ================================================================ */
typedef struct {
    XFd      m_fd;              /**< 文件描述符(fd 表索引,O(1) 查找) */
    int      m_osFd;            /**< [2026-10-23 对端 FIN 误丢根修] 原生 OS fd：
                                     POSIX 引擎对流式套接字完成填写真实文件描述符
                                     （XFd 是 fd 表槽位号, 与 OS fd 是两个编号空间,
                                      二者常不相等）。假 EOF 复核 PEEK 必须用它；
                                      <0 = 不适用（非流式/非套接字/其他引擎），
                                      调度层跳过关闭判定按普通完成下发。 */
    uint32_t m_bytes;           /**< 传输字节数 */
    /* 位域压缩:原 3×4=12B -> 4B,结构体从 20B 降至 12B */
    uint32_t m_events     : 5;  /**< 事件掩码(XSocketActType 位掩码,0-31) */
    uint32_t m_sourceType : 3;  /**< 事件来源(XAbstractNetIoRing_SourceType,0-4) */
    uint32_t m_fdType     : 4;  /**< fd 类型(XFdType,0-6,预留扩展至 15) */
    int      m_error      : 16; /**< 错误码(-32768~32767) */
    uint32_t              : 4;  /**< 保留位 */
} XAbstractNetIoRing_CQEntry;

/* ================================================================
 * XAbstractNetIoRing 类结构体(基类,提供默认虚函数实现)
 *
 * 继承 XClass,内含 SQ/CQ 双无锁环形队列。
 * 本类提供 class_init 和全部 9 个虚函数的默认实现(平台无关):
 *   - GetEventFd:        返回 XFD_INVALID(无单一事件源)
 *   - ProcessSource:     空操作
 *   - PollPlatform:      空操作(由子类重载为 IOCP/epoll 轮询)
 *   - HasPendingInput:   检查 SQ + CQ 是否有待处理条目
 *   - RegisterEvent:     返回 true(默认允许)
 *   - UnregisterEvent:   返回 true(默认允许)
 *   - DispatchCQEntry:   从 CQ 条目创建 XEventSockAct/XEventSockClose 投递
 *   - WaitForEvents:     空操作(裸机单线程不阻塞)
 *   - WakeUp:            空操作
 * 子类只需重载平台特定的虚函数,其余沿用基类默认实现。
 * ================================================================ */
typedef struct XAbstractNetIoRing {
    XClass m_class;                /**< 基类(必须位于第一位) */
    XLockFreeQueue* m_sq;         /**< 提交队列:平台事件源 -> 核心处理 */
    XLockFreeQueue* m_cq;         /**< 完成队列:核心处理 -> 应用层 */
    XFd    m_eventFd;              /**< 平台事件 fd(XFD_INVALID=无事件源) */
    bool   m_enabled;              /**< 是否启用异步 I/O */
} XAbstractNetIoRing;

/* ==================== 构造与析构 ==================== */

/**
 * @brief 初始化基类部分(设置虚函数表 + 创建 SQ/CQ 无锁队列)
 * @param ring 待初始化的 XAbstractNetIoRing 实例指针
 * @note 设置基类虚函数表(含默认实现),子类可在调用本函数后
 *       通过 XClassSetVtable 重载为子类虚函数表。
 *       子类 init 应先 memset 清零整个子类结构体。
 */
void XAbstractNetIoRing_init(XAbstractNetIoRing* ring);

/**
 * @brief 虚函数表初始化(创建并返回基类虚函数表)
 * @return 基类虚函数表指针(含 XClass + 9 个默认虚函数实现)
 * @note 子类 class_init 中通过 XVTABLE_INHERIT_XCLASS(XAbstractNetIoRing) 继承
 */
XVtable* XAbstractNetIoRing_class_init(void);

/**
 * @brief 创建基类实例(堆分配,使用默认虚函数实现)
 * @return 新创建的 XAbstractNetIoRing 指针,失败返回 NULL
 * @note 用于无 IOCP/epoll 的平台(裸机 / 嵌入式),直接使用基类默认实现。
 *       平台后端(如 XNetIoRingWin32)使用各自的 _create 函数。
 */
XAbstractNetIoRing* XAbstractNetIoRing_create_ex(XMemoryType memory);

/**
 * @brief 清理 SQ/CQ 队列资源(非虚函数,供子类 deinit 调用)
 * @param ring XAbstractNetIoRing 实例指针
 */
void XAbstractNetIoRing_cleanupQueues(XAbstractNetIoRing* ring);

/** @brief 反初始化(宏复用基类,等价于 XClass_deinit_base) */
/** @brief 释放对象(宏复用基类,等价于 XClass_delete_base) */

/* ==================== 核心功能(非虚函数,无 _base 后缀) ==================== */

/**
 * @brief 向提交队列(SQ)推入一条条目
 * @param ring  XAbstractNetIoRing 实例指针
 * @param entry 待推入的 SQ 条目指针
 * @return true=推入成功;false=队列已满或参数无效
 */
bool XAbstractNetIoRing_pushSQ(XAbstractNetIoRing* ring, const XAbstractNetIoRing_SQEntry* entry);

/**
 * @brief 向完成队列(CQ)推入一条完成事件
 * @param ring  XAbstractNetIoRing 实例指针
 * @param entry 待推入的 CQ 条目指针
 * @return true=推入成功;false=队列已满或参数无效
 */
bool XAbstractNetIoRing_pushCompletion(XAbstractNetIoRing* ring, const XAbstractNetIoRing_CQEntry* entry);

/**
 * @brief 排空完成队列(CQ),逐条通过虚函数 DispatchCQEntry 分发到应用层
 * @param ring XAbstractNetIoRing 实例指针
 */
void XAbstractNetIoRing_drainCQ(XAbstractNetIoRing* ring);

/**
 * @brief 处理就绪的 I/O 事件(一次完整轮询周期)
 *
 * 执行流程:
 *   1. 调用虚函数 PollPlatform 轮询平台 I/O(IOCP/epoll),完成事件推入 CQ
 *   2. 排空 SQ,对每条调用虚函数 ProcessSource
 *   3. 排空 CQ,通过虚函数 DispatchCQEntry 投递完成事件到应用层
 *
 * @param ring XAbstractNetIoRing 实例指针
 */
void XAbstractNetIoRing_processReady(XAbstractNetIoRing* ring);

/**
 * @brief 检查提交队列(SQ)是否有待处理条目
 * @param ring XAbstractNetIoRing 实例指针
 * @return true=SQ 非空;false=SQ 为空或参数无效
 */
bool XAbstractNetIoRing_hasSQPending(const XAbstractNetIoRing* ring);

/**
 * @brief 检查完成队列(CQ)是否有待处理条目
 * @param ring XAbstractNetIoRing 实例指针
 * @return true=CQ 非空;false=CQ 为空或参数无效
 */
bool XAbstractNetIoRing_hasCQPending(const XAbstractNetIoRing* ring);

/**
 * @brief 检查 IoRing 是否已启用异步 I/O
 * @param ring XAbstractNetIoRing 实例指针
 * @return true=已启用;false=未启用或参数无效
 */
bool XAbstractNetIoRing_isEnabled(const XAbstractNetIoRing* ring);

/* ==================== 虚函数调度入口(通过 vtable 分发到平台后端) ==================== */

/**
 * @brief 获取平台事件源 fd(虚函数)
 * @param ring XAbstractNetIoRing 实例指针
 * @return 平台事件 fd(如 IOCP 端口句柄),XFD_INVALID 表示无事件源
 */
XFd XAbstractNetIoRing_getEventFd_base(XAbstractNetIoRing* ring);

/**
 * @brief 处理一条 SQ 条目(虚函数)
 * @param ring  XAbstractNetIoRing 实例指针
 * @param entry 待处理的 SQ 条目指针
 */
void XAbstractNetIoRing_processSource_base(XAbstractNetIoRing* ring, const XAbstractNetIoRing_SQEntry* entry);

/**
 * @brief 轮询平台 I/O,将完成事件推入 CQ(虚函数)
 * @param ring XAbstractNetIoRing 实例指针
 * @note 平台后端实现:Win32 调用 GetQueuedCompletionStatus,POSIX 调用 epoll_wait
 */
void XAbstractNetIoRing_pollPlatform_base(XAbstractNetIoRing* ring);

/**
 * @brief 检查是否有待处理输入(虚函数)
 * @param ring XAbstractNetIoRing 实例指针
 * @return true=有待处理输入;false=无
 */
bool XAbstractNetIoRing_hasPendingInput_base(const XAbstractNetIoRing* ring);

/**
 * @brief 注册事件源到平台后端(虚函数)
 * @param ring XAbstractNetIoRing 实例指针
 * @param fd   待注册的文件描述符
 * @return true=注册成功;false=失败
 */
bool XAbstractNetIoRing_registerEvent_base(XAbstractNetIoRing* ring, XFd fd);

/**
 * @brief 从平台后端注销事件源(虚函数)
 * @param ring XAbstractNetIoRing 实例指针
 * @param fd   待注销的文件描述符
 * @return true=注销成功;false=失败
 */
bool XAbstractNetIoRing_unregisterEvent_base(XAbstractNetIoRing* ring, XFd fd);

/**
 * @brief 分发一条 CQ 完成事件到应用层(虚函数)
 * @param ring  XAbstractNetIoRing 实例指针
 * @param entry CQ 条目指针(包含 fd、事件掩码、错误码)
 * @note 平台后端实现:从 CQ 条目创建 XEventSockAct,通过 XCoreApplication_postEvent 投递
 */
void XAbstractNetIoRing_dispatchCQEntry_base(XAbstractNetIoRing* ring, const XAbstractNetIoRing_CQEntry* entry);

/**
 * @brief 阻塞等待事件(超时返回),由平台后端重载(虚函数)
 * @param ring      XAbstractNetIoRing 实例指针
 * @param timeoutMs 超时毫秒数(-1=无限等待,0=立即返回)
 * @note 平台后端实现:Win32 调用 GetQueuedCompletionStatus(timeout),
 *       裸机/非阻塞平台直接返回
 */
void XAbstractNetIoRing_waitForEvents_base(XAbstractNetIoRing* ring, int timeoutMs);

/**
 * @brief 把一个「平台可等待内核就绪对象」（等待令牌）注册为被动事件源（虚函数）
 * @param  ring  事件环实例指针
 * @param  token 平台等待令牌（XDeviceEth_waitable() 口径；**内核编号空间，
 *         与 RegisterEvent 的 XFd 槽位号是两套编号空间，勿混用**）：
 *         posix = 裸 OS fd（如 evdev 输入设备的 /dev/input/event0——不在
 *         XFd 表内，套用 RegisterEvent 会注册到错误的槽位）；win32 =
 *         内核事件 HANDLE（pcap_getevent 口径，经 RegisterWaitForSingleObject
 *         桥进完成端口）。
 * @param  notify 就绪回调（可为 NULL）；就绪时以 token 为参调用一次
 * @return true=注册成功；false=失败（该后端不支持或令牌无效）
 * @details 语义：令牌就绪时**唤醒阻塞中的事件循环**（与 socket notifier
 *          同款「数据就绪直接唤醒、零轮询延迟」），并回调 notify 通知
 *          属主去读取。属主的读取动作（如 evdev 抽干报文）由属主自己在
 *          回调或后续轮询回调链中完成，本 API 不代为读取。属主回调里
 *          **必须抽干**（win32 事件在缓冲读空时才复位）⇒ 不抽干 = 忙唤醒。
 *
 * @note  平台实现：
 *          - POSIX epoll 引擎：epoll_ctl(ADD) 纳入等待集；
 *          - POSIX io_uring 引擎：POLL_ADD 提交；
 *          - Windows IOCP 引擎：RegisterWaitForSingleObject 桥（IOCP 只接纳
 *            OVERLAPPED I/O 绑定的句柄，事件就绪由系统等待线程投标记完成包，
 *            完成分派点在主线程 ⇒ 单线程栈（lwIP NO_SYS=1）的喂食天然落回
 *            主线程）。令牌归属主所有；注销必须先于属主释放令牌（pcap_close）。
 *          - 其他后端：默认实现返回 false（调用方须保留轮询兜底路径）。
 *
 * @par   历史（2026-12-15 合一）：本通道原名 RegisterPassiveOsFd（int 裸 fd），
 *         与 Windows 侧新增的等待令牌通道语义重复（fd 塞 intptr_t 无损），
 *         合并为单一 Waitable 通道；posix 引擎内部仍按 int 记账。
 */
bool XAbstractNetIoRing_registerPassiveWaitable_base(XAbstractNetIoRing* ring,
                                                      intptr_t token,
                                                      void (*notify)(intptr_t token));

/**
 * @brief 从异步后端注销「被动等待令牌」事件源（与 RegisterPassiveWaitable 对称）
 * @param  ring  异步事件环实例指针
 * @param  token 此前经 RegisterPassiveWaitable 注册的等待令牌
 * @return true=已注销（含「本就未注册」的幂等情形）；false=失败
 * @note  属主释放令牌（关闭 fd / pcap_close）前**必须**先注销：等待集里
 *        留一个即将失效的令牌，会让事件循环在其他令牌就绪时摸到失效对象
 *        （EBADF/fd 号复用风险）；win32 用 UnregisterWaitEx(等待句柄,
 *        INVALID_HANDLE_VALUE) 同步等系统等待线程离开，防回调摸已释放的
 *        属主上下文。
 */
bool XAbstractNetIoRing_unregisterPassiveWaitable_base(XAbstractNetIoRing* ring,
                                                        intptr_t token);

/**
 * @brief 唤醒阻塞中的 WaitForEvents(虚函数)
 * @param ring XAbstractNetIoRing 实例指针
 * @note 平台后端实现:Win32 调用 PostQueuedCompletionStatus,
 *       裸机/非阻塞平台为空操作
 */
void XAbstractNetIoRing_wakeUp_base(XAbstractNetIoRing* ring);

/* ==================== 平台钩子 ==================== */

/**
 * @brief 平台钩子:创建平台特定的 XAbstractNetIoRing 后端
 * @return 平台后端实例(Win32->XNetIoRingWin32, Linux/裸机->基类默认实现)
 * @note 由各平台 Drive 层实现,XAbstractEventDispatcher 通过此函数创建 I/O 后端
 */
XAbstractNetIoRing* XAbstractNetIoRing_createPlatform(void);

/**
 * @brief 平台钩子：复核「0 字节读完成」是否真是对端 FIN。
 * @param osFd 产生该完成事件的**裸 OS fd**（内核编号空间，非 XFd 槽位号）；
 *             负数表示不可用。
 * @return true=对端确已关闭（应下发 SOCK_CLOSE）；
 *         false=连接仍活（假 EOF，**丢弃**关闭事件，按普通 0 字节读完成
 *               交给设备层重挂读）。
 * @details [假 EOF 根因 2026-11-04] 部分内核/驱动会在连接健在时以 0 字节
 *          完成挂起的读（POSIX：昆仑通态 A33 定制内核，连接后 0~350ms；
 *          Windows：本机 IOCP 环回实测同征——服务端 socket 莫名 Unconnected
 *          而客户端从未断开，导致订阅全丢、推送发不出、tx 队列无界积压）。
 *
 *          判定口径统一为 **PEEK 复核**（两端同源，避免语义分叉）：
 *          - pr == 0                       → 真 FIN（对端关闭）；
 *          - pr < 0 且 EAGAIN/EWOULDBLOCK  → 连接活着（假 EOF）；
 *          - pr < 0 且其他错误(EBADF 等)   → 不当作关闭；
 *          - pr > 0                        → 对端有数据待读，更非关闭。
 * @note      平台实现：
 *            - POSIX（Linux/Unix）：`Drive/Posix/Core/XNetIoRingPosix.c`；
 *            - Windows：winsock `recv` + MSG_PEEK，实现于
 *              `Drive/windows/Core/XNetIoRingWin32.c`；
 *            - 裸机/ESP8266：无 BSD socket 语义，恒返回 true（保持"0 字节
 *              即关闭"的原有行为，与引入本钩子前逐位一致）。
 * @warning    osFd 必须是产生该完成事件的真实 OS fd（`m_osFd`）。拿 XFd
 *             槽位号顶替会把 PEEK 打到无关 fd 上——历史上就因此把一切真
 *             FIN 误判成假 EOF（见 POSIX 侧注释）。
 */
bool XAbstractNetIoRing_platformPeerReallyClosed(int osFd);

/* ==================== 全局单例 ==================== */

/**
 * @brief 获取全局 XAbstractNetIoRing 单例
 * @return 全局 IoRing 实例指针,未设置返回 NULL
 */
XAbstractNetIoRing* XAbstractNetIoRing_global(void);

/**
 * @brief 设置全局 XAbstractNetIoRing 单例
 * @param ring 要设置为全局单例的 IoRing 实例指针
 */
void XAbstractNetIoRing_setGlobal(XAbstractNetIoRing* ring);

/* ==================== lwIP pcap 轮询(通用实现,平台无关) ==================== */

#ifdef XNETWORK_USE_LWIP
/**
 * @brief 轮询 lwIP pcap 网卡数据包(通用实现,由 XAbstractNetIoRing.c 提供)
 * @note 仅在 XNETWORK_USE_LWIP 模式下编译,由事件调度器在 processEvents 中调用。
 *       仅负责 pcap 数据包轮询,Socket 事件由 lwIP 回调直接投递 CQ(无需轮询)。
 */
void XAbstractNetIoRing_pollLwip(void);
#endif

#endif /* XAbstractNetIoRing_ON */

#include <stdint.h> /* 探针 API 用 uint64_t(置于环开关门控之外)。 */

/* ==================== 事件循环唤醒延迟探针(诊断, env 门控) ====================
 * env XGUI_REMOTE_WAKE_PROF=1 时启用;未开启时全部恒 0/空操作,热路径零开销。
 * 置于环开关门控之外:消息层调用点无需随 XAbstractNetIoRing_ON 裁剪
 * (环关闭时无打点发生, 查询恒 0, 调用方据此跳过采样)。
 * 用途:环层在读完成(recv 执行 / io_uring CQE 回收,res>0)时刻按 fd 登记
 * 时间戳,消息层(XGuiServer/XGuiClient/XGuiRemoteUdpChannel)据此测量
 * 「socket 数据到达 → 解析并派发」的逐消息事件循环响应延迟,每 5s 汇总
 * P50/P95 输出 [wake] 行(设计稿 out/mcgs-campaign/udp-design.md
 * 「事件循环唤醒延迟」章节;历史前科:RECV 唤醒节拍 ~183ms 恒定延迟)。 */

/**
 * @brief 探针时钟(单调 µs)。
 * @note  探针专用单调时钟:全部探针打点/查询统一经此取时,同进程内差值恒确,
 *        不受墙钟跳变影响(业务时间源仍走 XDateTime 口径,此处为诊断例外)。
 */
uint64_t XAbstractNetIoRing_profNowUs(void);

/**
 * @brief 环层读完成打点(fd 最近一次 >0 字节读完成的时刻)。
 * @param fd XFileDescriptor 统一标识符(环内 ctx->fd)。
 * @note  仅 posix 环 processOneCompletion(双引擎共用漏斗)在 res>0 且
 *        Socket 读方向(eventMask=XSocketActType_Read)完成时调用;内部经
 *        XFd_get(fd)->object 解析属主对象为键(注意: XFd id 是池索引,
 *        与平台原生 fd 数值无关--调用方禁以原生 fd 查询)。
 *        表满/未知 fd/无属主静默忽略。
 */
void XAbstractNetIoRing_profMarkRecv(int fd);

/**
 * @brief 消息层查询:属主对象最近一次读完成时刻。
 * @param ownerObj 套接字属主对象指针(XObject*; 即 XFd 表 desc->object,
 *                 TCP=XTcpSocket 或 XSslSocket 设备、UDP=XUdpSocket 对象)。
 * @return 单调 µs 时间戳;探针未开/无记录返回 0(调用方据此跳过采样)。
 */
uint64_t XAbstractNetIoRing_profLastRecvUs(const void* ownerObj);

#ifdef __cplusplus
}
#endif


/* XClass create API default-memory wrappers. */
#undef XAbstractNetIoRing_create
#define XAbstractNetIoRing_create() XAbstractNetIoRing_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)

#endif /* XABSTRACTNETIORING_H */
