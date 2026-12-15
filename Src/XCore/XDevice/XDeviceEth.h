/**
 * @file       XDeviceEth.h
 * @brief      二层原始以太网统一设备门面（XDevice 体系；EtherCAT / lwip netif
 *             等一切 L2 消费方共用）。
 * @details    分层与 CAN 子系统同款：
 *
 *               业务/协议（Src/Industry/XEtherCAT 等）
 *                 -> XDeviceEth（本文件：平台无关门面 + 数据类型 + 钩子声明）
 *                    -> Drive/windows/Device/Eth/XDeviceEth_win32.c
 *                       （动态加载 Npcap；m_kind 忽略——Npcap 无 TAP 形态）
 *                    -> Drive/Posix/Device/Eth/XDeviceEth_posix.c
 *                       （双形态：AF_PACKET/SOCK_RAW + TAP(/dev/net/tun)，
 *                        按打开选项 m_kind 选择；均非阻塞收发）
 *                    -> Drive/Unsupported/.../XDeviceEth_unsupported.c
 *                       （安全桩：open 明确失败，不误报成功）
 *
 *             本门面只做四件事：打开选项组装、XFd 生命周期、平台钩子转发、
 *             MAC 查询。**协议层（XEtherCATMaster/XEtherCATPort）不包含任何平台头
 *            文件、不直接调用 socket/pcap API。**
 *
 *             接收模型：平台按"非阻塞取一帧"实现（timeoutMs=0 时无帧立即
 *             返回 0）。事件循环由上层适配器（XEtherCATPortDevice）用框架的
 *             dispatcher poll 回调抽干；与 XCanBusDevice 的收帧泵同口径。
 */
#ifndef XDEVICE_ETH_H
#define XDEVICE_ETH_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XDevice.h"
#include "XDevice_config.h"

#if XDEVICE_ON && XDEVICE_ETH_ON

/* ==================== 打开选项 ==================== */

/** @brief 缺省 EtherType：EtherCAT（0x88A4）。lwip 等其它 L2 消费方自行指定。 */
#define XDEVICE_ETH_ETHERTYPE_DEFAULT 0x88A4u

/**
 * @brief 二层帧口打开选项（通用 L2，EtherCAT / lwip netif 等共用）。
 * @details m_base.m_target 指向网口名/设备名（UTF-8，XString）：
 *          - Linux PACKET 形态：如 "eth0"（AF_PACKET 绑定网口）；
 *          - Linux TAP 形态：如 "tap0"/"lwip0"（/dev/net/tun 的 TAP 口名；
 *            口不存在时 TUNSETIFF 创建它，需要 root/CAP_NET_ADMIN）；
 *          - Windows：Npcap 设备名（\Device\NPF_{GUID}）或网卡描述。
 * @note  m_etherType 决定链路层过滤：posix PACKET 形态把它作为 AF_PACKET
 *        的协议绑定（htons 后只收该 EtherType；0 = ETH_P_ALL 收全部）；
 *        TAP 形态与 win32 Npcap 后端不过滤（收全部帧，过滤由上层做）。
 */
typedef struct XDeviceEthOpenOptions {
    XDeviceOpenOptions m_base;        /**< 通用打开选项（m_target=网口名）。 */
    uint8_t m_sourceMac[6];           /**< 源 MAC；全 0 = 由平台查询/缺省。 */
    uint8_t m_destinationMac[6];      /**< 目的 MAC；全 0 = 广播。 */
    uint16_t m_etherType;             /**< EtherType 过滤（0 = 收全部；缺省 0x88A4）。 */
    uint8_t m_kind;                   /**< 后端形态（XDEVICE_ETH_KIND_*；缺省 AUTO）。 */
    uint8_t m_reserved0;              /**< 保留（必须 0）。 */
    uint32_t m_flags;                 /**< bit0 = 混杂模式；bit1~31 保留（必须 0）。 */
    uint32_t m_reserved1;             /**< 保留（必须 0）。 */
} XDeviceEthOpenOptions;

/** @brief m_kind：后端形态。AUTO 按口名判定（Linux "tap*" 前缀 -> TAP，
 *         否则 PACKET；win32 恒 Npcap）；TAP 仅 posix 支持（win32 传 TAP
 *         按 Npcap 打开等于误用——消费方自行保证平台匹配）。 */
#define XDEVICE_ETH_KIND_AUTO   0u
#define XDEVICE_ETH_KIND_PACKET 1u
#define XDEVICE_ETH_KIND_TAP    2u

/** @brief m_flags：混杂模式位（随机 MAC 类消费方需要——NIC 硬件不认随机
 *         MAC，必须混杂收包 + 上层过滤；posix = PACKET_MR_PROMISC，
 *         win32 = Npcap PCAP_OPENFLAG_PROMISCUOUS）。 */
#define XDEVICE_ETH_OPENFLAG_PROMISCUOUS 0x1u

/** @brief 初始化打开选项安全默认值（目的 MAC=广播，源 MAC 由平台填，
 *         EtherType = 0x88A4 兼容 EtherCAT 既有用法）。 */
void XDeviceEthOpenOptions_init(XDeviceEthOpenOptions* options);

/* ==================== 类对象 ==================== */

/** @brief 打开上下文；平台句柄不透明，由钩子解释。 */
typedef struct XDeviceEthContext {
    XDeviceContext m_base;            /**< 通用设备上下文，首成员。 */
    void* m_platform;                 /**< 平台钩子句柄（open 创建，close 销毁）。 */
    uint8_t m_sourceMac[6];           /**< 生效源 MAC。 */
    uint8_t m_destinationMac[6];      /**< 生效目的 MAC。 */
} XDeviceEthContext;

/** @brief 类对象；基类必须是第一个成员。 */
typedef struct XDeviceEth {
    XDevice m_base;
} XDeviceEth;

XCLASS_DEFINE_BEGING(XDeviceEth)
XCLASS_DEFINE_EXTEND_END(XDeviceEth, XDevice)

/* ---- 类四件套（框架惯例） ---- */
XVtable* XDeviceEth_class_init(void);
void XDeviceEth_init(XDeviceEth* self);
XDeviceEth* XDeviceEth_create(void);
bool XDeviceEth_register(void);

/* ==================== XFd 便捷 API ==================== */

/** @brief 按类别名 "eth" 打开；返回统一句柄，用完 XDeviceEth_close。 */
#define XDeviceEth_open(options, error) \
    XDevice_openClass("eth", (const XDeviceOpenOptions*)(options), (error))

/** @brief 关闭设备（门面统一回收上下文与 fd）。 */
#define XDeviceEth_close(fd) XDevice_close(fd)

/**
 * @brief 发送一帧完整 Ethernet 帧（含 14 字节头）。
 * @param fd 设备句柄。
 * @param frame 帧数据。
 * @param len 帧长。
 * @param timeoutMs 发送超时（毫秒；0=平台缺省）。当前实现非阻塞。
 * @return 受理 true；未打开/参数非法/平台失败 false。
 */
bool XDeviceEth_send(XFd fd, const uint8_t* frame, uint32_t len, int32_t timeoutMs);

/**
 * @brief 非阻塞取一帧。
 * @param fd 设备句柄。
 * @param buf 输出缓冲。
 * @param cap 容量。
 * @param timeoutMs 超时（毫秒；0=立即返回）。
 * @return >0 = 帧长；0 = 当前无帧；<0 = 错误/未打开。
 * @note 平台实现只在 timeoutMs=0 时保证无帧立即返回；上层适配器一律传 0。
 */
int32_t XDeviceEth_receive(XFd fd, uint8_t* buf, uint32_t cap, int32_t timeoutMs);

/** @brief 取本口源 MAC（打开后）。 @return 成功 true。 */
bool XDeviceEth_getMac(XFd fd, uint8_t mac[6]);

/* ==================== 进阶接口（重消费方：lwip netif 等） ==================== */

/** @brief 逐包回调（dispatchBatch 每收一帧调用一次）。 */
typedef void (*XDeviceEthPktCb)(void* user, const uint8_t* data, uint32_t len);

/**
 * @brief 挂内核级 MAC 过滤（本口只收目标 MAC 匹配/广播/组播且非本 MAC 源的帧）。
 * @details 重消费方（lwip 随机 MAC + DHCP）需要：NIC 硬件不认随机 MAC，必须
 *          混杂/协议绑定 + 内核过滤配合。
 *          - Windows：拼 BPF 表达式经 Npcap 挂内核过滤器；
 *          - Linux：内置生成器产出 cBPF 指令挂 SO_ATTACH_FILTER（路线 a，
 *            不依赖 libpcap）。
 *          失败（平台无此能力/表达式非法）由调用方退回用户态过滤。
 * @param fd 已打开的帧口句柄。
 * @param mac 本口 MAC（过滤正向匹配的目标地址）。
 * @return 成功 true；平台无能力 false。
 */
bool XDeviceEth_setMacFilter(XFd fd, const uint8_t mac[6]);

/**
 * @brief 批量收帧：一次调用处理当前已到达的全部可用帧（逐帧回调），非阻塞。
 * @param fd 设备句柄。
 * @param cb 每帧回调（user/data/len；data 借用到回调返回）。
 * @param user 回调上下文。
 * @param maxPackets 本次最多处理的帧数；<=0 = 不限量（抽干为止）。
 * @return 处理的帧数；<0 = 错误/未打开。
 * @note win32 = Npcap pcap_dispatch；Linux = recvfrom 循环到 EAGAIN /
 *       maxPackets（内核接收缓冲区抽干语义，等价 pcap_dispatch(-1)）。
 */
int XDeviceEth_dispatchBatch(XFd fd, XDeviceEthPktCb cb, void* user, int maxPackets);

/**
 * @brief 取「平台可等待的内核就绪对象」（等待令牌；收发就绪异步化的唯一取数口）。
 * @details 同一 API，两平台各自给出该平台等待集认识的对象：
 *          - posix：底层裸 fd（AF_PACKET socket / TAP fd，普通可 poll 对象）
 *            ——喂 `XAbstractNetIoRing_registerPassiveWaitable`（epoll_ctl）；
 *          - win32：Npcap `pcap_getevent()` 的内核事件 HANDLE（有帧到达
 *            置位、缓冲读空后驱动复位）——喂 RegisterWaitForSingleObject /
 *            MsgWaitForMultipleObjectsEx。pcap_t* 本身既不是 OS fd 也不是
 *            可等待对象，等待能力经由 getevent 事件句柄（指针当句柄是
 *            registerEvent 注释里记过的历史实锅，勿重蹈）。
 *          与 socket 的 XDeviceNetwork_socketDescriptor 同款 accessor 惯例：
 *          原生句柄归平台钩子所有，门面只读透传、零状态重复；**不进
 *          XFileDescriptor 表**（fd 表口径是「编号+元数据」，不存原生资源）。
 * @return 可等待令牌（intptr_t 装得下 fd 或 HANDLE）；<0 = 未打开或平台
 *         拿不到（老 wpcap.dll 缺 pcap_getevent）⇒ 消费方回落轮询。
 * @note   只读借用：posix fd 生命周期随设备（close 后失效）；win32 HANDLE
 *         归 pcap——消费方**绝不 CloseHandle**，且 close 设备前必须先撤销
 *         等待注册（防回调摸已释放的 session）。令牌只用于注册等待监听。
 */
intptr_t XDeviceEth_waitable(XFd fd);

/* ==========================================================================
 * 平台钩子（本文件只声明；Drive/<平台>/Device/Eth/ 实现，Unsupported 桩）
 * ========================================================================== */

/** @brief 创建平台句柄（只建软件状态，不占硬件）；失败填 error。 */
void* XDeviceEth_platformCreateContext(const XDeviceEthOpenOptions* options,
                                        int* error);
/** @brief 销毁平台句柄（含仍打开的资源；可为 NULL）。 */
void XDeviceEth_platformDeleteContext(void* platform);
/** @brief 打开硬件（网口/Npcap）。 */
bool XDeviceEth_platformOpen(void* platform);
/** @brief 关闭硬件（句柄保留可再 Open）。 */
void XDeviceEth_platformClose(void* platform);
/** @brief 非阻塞发送一帧完整 Ethernet 帧。 @return 成功 true。 */
bool XDeviceEth_platformSend(void* platform, const uint8_t* frame, uint32_t len);
/** @brief 非阻塞取一帧。 @return >0 帧长；0 无帧；<0 错误。 */
int32_t XDeviceEth_platformReceive(void* platform, uint8_t* buf, uint32_t cap);
/** @brief 取本口 MAC。 @return 成功 true。 */
bool XDeviceEth_platformGetMac(void* platform, uint8_t mac[6]);
/** @brief 挂内核级 MAC 过滤（可选能力；平台不支持返回 false）。 */
bool XDeviceEth_platformSetMacFilter(void* platform, const uint8_t mac[6]);
/** @brief 批量收帧（非阻塞；返回处理帧数，<0 错误）。 */
int XDeviceEth_platformDispatchBatch(void* platform, XDeviceEthPktCb cb,
                                     void* user, int maxPackets);
/** @brief 取平台可等待内核就绪对象（posix=裸 fd；win32=getevent 事件
 *         HANDLE；<0 = 平台无此能力）。 */
intptr_t XDeviceEth_platformWaitable(void* platform);

#ifdef __cplusplus
}
#endif

#endif /* XDEVICE_ON && XDEVICE_ETH_ON */

#endif /* XDEVICE_ETH_H */
