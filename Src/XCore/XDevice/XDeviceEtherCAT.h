/**
 * @file       XDeviceEtherCAT.h
 * @brief      EtherCAT 二层原始以太网统一设备门面（XDevice 体系）。
 * @details    分层与 CAN 子系统同款：
 *
 *               业务/协议（Src/Industry/XEtherCAT）
 *                 -> XDeviceEtherCAT（本文件：平台无关门面 + 数据类型 + 钩子声明）
 *                    -> Drive/windows/Device/EtherCAT/XDeviceEtherCAT_win32.c
 *                       （动态加载 Npcap，非阻塞 pcap_next_ex/pcap_sendpacket）
 *                    -> Drive/Posix/Device/EtherCAT/XDeviceEtherCAT_posix.c
 *                       （AF_PACKET/SOCK_RAW + 非阻塞 recvfrom/sendto）
 *                    -> Drive/Unsupported/.../XDeviceEtherCAT_unsupported.c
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
#ifndef XDEVICEETHERCAT_H
#define XDEVICEETHERCAT_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XDevice.h"
#include "XDevice_config.h"

#if XDEVICE_ON && XDEVICE_ETHERCAT_ON

/* ==================== 打开选项 ==================== */

/**
 * @brief EtherCAT 设备打开选项。
 * @details m_base.m_target 指向网口名/设备名（UTF-8，XString）：
 *          - Linux：如 "eth0"（AF_PACKET 绑定网口）；
 *          - Windows：Npcap 设备名（\Device\NPF_{GUID}）或网卡描述。
 */
typedef struct XDeviceEtherCATOpenOptions {
    XDeviceOpenOptions m_base;        /**< 通用打开选项（m_target=网口名）。 */
    uint8_t m_sourceMac[6];           /**< 源 MAC；全 0 = 由平台查询/缺省。 */
    uint8_t m_destinationMac[6];      /**< 目的 MAC；全 0 = 广播。 */
    uint32_t m_flags;                 /**< 保留（必须 0）。 */
    uint32_t m_reserved;              /**< 保留（必须 0）。 */
} XDeviceEtherCATOpenOptions;

/** @brief 初始化打开选项安全默认值（目的 MAC=广播，源 MAC 由平台填）。 */
void XDeviceEtherCATOpenOptions_init(XDeviceEtherCATOpenOptions* options);

/* ==================== 类对象 ==================== */

/** @brief 打开上下文；平台句柄不透明，由钩子解释。 */
typedef struct XDeviceEtherCATContext {
    XDeviceContext m_base;            /**< 通用设备上下文，首成员。 */
    void* m_platform;                 /**< 平台钩子句柄（open 创建，close 销毁）。 */
    uint8_t m_sourceMac[6];           /**< 生效源 MAC。 */
    uint8_t m_destinationMac[6];      /**< 生效目的 MAC。 */
} XDeviceEtherCATContext;

/** @brief 类对象；基类必须是第一个成员。 */
typedef struct XDeviceEtherCAT {
    XDevice m_base;
} XDeviceEtherCAT;

XCLASS_DEFINE_BEGING(XDeviceEtherCAT)
XCLASS_DEFINE_EXTEND_END(XDeviceEtherCAT, XDevice)

/* ---- 类四件套（框架惯例） ---- */
XVtable* XDeviceEtherCAT_class_init(void);
void XDeviceEtherCAT_init(XDeviceEtherCAT* self);
XDeviceEtherCAT* XDeviceEtherCAT_create(void);
bool XDeviceEtherCAT_register(void);

/* ==================== XFd 便捷 API ==================== */

/** @brief 按类别名 "ethercat" 打开；返回统一句柄，用完 XDeviceEtherCAT_close。 */
#define XDeviceEtherCAT_open(options, error) \
    XDevice_openClass("ethercat", (const XDeviceOpenOptions*)(options), (error))

/** @brief 关闭设备（门面统一回收上下文与 fd）。 */
#define XDeviceEtherCAT_close(fd) XDevice_close(fd)

/**
 * @brief 发送一帧完整 Ethernet 帧（含 14 字节头）。
 * @param fd 设备句柄。
 * @param frame 帧数据。
 * @param len 帧长。
 * @param timeoutMs 发送超时（毫秒；0=平台缺省）。当前实现非阻塞。
 * @return 受理 true；未打开/参数非法/平台失败 false。
 */
bool XDeviceEtherCAT_send(XFd fd, const uint8_t* frame, uint32_t len, int32_t timeoutMs);

/**
 * @brief 非阻塞取一帧。
 * @param fd 设备句柄。
 * @param buf 输出缓冲。
 * @param cap 容量。
 * @param timeoutMs 超时（毫秒；0=立即返回）。
 * @return >0 = 帧长；0 = 当前无帧；<0 = 错误/未打开。
 * @note 平台实现只在 timeoutMs=0 时保证无帧立即返回；上层适配器一律传 0。
 */
int32_t XDeviceEtherCAT_receive(XFd fd, uint8_t* buf, uint32_t cap, int32_t timeoutMs);

/** @brief 取本口源 MAC（打开后）。 @return 成功 true。 */
bool XDeviceEtherCAT_getMac(XFd fd, uint8_t mac[6]);

/* ==========================================================================
 * 平台钩子（本文件只声明；Drive/<平台>/Device/EtherCAT/ 实现，Unsupported 桩）
 * ========================================================================== */

/** @brief 创建平台句柄（只建软件状态，不占硬件）；失败填 error。 */
void* XDeviceEtherCAT_platformCreateContext(const XDeviceEtherCATOpenOptions* options,
                                        int* error);
/** @brief 销毁平台句柄（含仍打开的资源；可为 NULL）。 */
void XDeviceEtherCAT_platformDeleteContext(void* platform);
/** @brief 打开硬件（网口/Npcap）。 */
bool XDeviceEtherCAT_platformOpen(void* platform);
/** @brief 关闭硬件（句柄保留可再 Open）。 */
void XDeviceEtherCAT_platformClose(void* platform);
/** @brief 非阻塞发送一帧完整 Ethernet 帧。 @return 成功 true。 */
bool XDeviceEtherCAT_platformSend(void* platform, const uint8_t* frame, uint32_t len);
/** @brief 非阻塞取一帧。 @return >0 帧长；0 无帧；<0 错误。 */
int32_t XDeviceEtherCAT_platformReceive(void* platform, uint8_t* buf, uint32_t cap);
/** @brief 取本口 MAC。 @return 成功 true。 */
bool XDeviceEtherCAT_platformGetMac(void* platform, uint8_t mac[6]);

#ifdef __cplusplus
}
#endif

#endif /* XDEVICE_ON && XDEVICE_ETHERCAT_ON */

#endif /* XDEVICEETHERCAT_H */
