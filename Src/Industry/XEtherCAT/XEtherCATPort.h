/**
 * @file       XEtherCATPort.h
 * @brief      EtherCAT 二层以太网端口抽象（协议层唯一接触网络的地方）。
 * @details    端口只做三件事：打开/关闭、发一帧、把收到的 EtherCAT 帧交给
 *             登记的回调。协议层（XEtherCATMaster）不认识 socket/pcap/线程。
 *
 *             事件模型：
 *               - POSIX：AF_PACKET 原始套接字 + 框架 XAbstractNetIoRing 的
 *                 "被动可读 fd" 等待集；收到帧时内核唤醒事件循环，回调在
 *                 事件循环线程里抽干 socket。后端不支持被动 fd 时自动退回
 *                 框架的周期 poll 回调。
 *               - Windows：动态加载 Npcap（wpcap.dll），用框架周期 poll 回调
 *                 非阻塞取帧；没有 Npcap 时打开失败并给出明确错误。
 *               - 虚拟口：发送后在事件循环的 0ms 定时器里由虚拟从站应答，
 *                 用于无硬件回归/仿真，保证"完成晚于受理"。
 *
 *             线程模型：所有回调都在对象所属的事件循环线程执行。
 */
#ifndef XETHERCAT_PORT_H
#define XETHERCAT_PORT_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATTypes.h"
#include "XObject.h"
#include "XTimer.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON

/* ==================== 类定义 ==================== */

XCLASS_DEFINE_BEGING(XEtherCATPort)
XCLASS_DEFINE_ENUM(XEtherCATPort, Open) = XCLASS_VTABLE_GET_SIZE(XObject),
XCLASS_DEFINE_ENUM(XEtherCATPort, Close),
XCLASS_DEFINE_ENUM(XEtherCATPort, SendFrame),
XCLASS_DEFINE_END(XEtherCATPort)

/**
 * @brief 收到一帧 EtherCAT 的回调。
 * @param user 登记时传入的上下文。
 * @param frame 帧数据（借用，仅在回调期间有效）。
 * @param len 帧长。
 */
typedef void (*XEtherCATPortFrameFn)(void* user, const uint8_t* frame, uint32_t len);

/**
 * @brief EtherCAT 端口基类。
 */
typedef struct XEtherCATPort {
    XObject m_class;                 /**< 基类。 */
    uint8_t m_srcMac[6];             /**< 源 MAC（打开后由后端填写/缺省）。 */
    uint8_t m_dstMac[6];             /**< 目的 MAC（缺省广播）。 */
    char m_ifName[64];               /**< 网口名/设备名。 */
    XEtherCATPortFrameFn m_frameFn;      /**< 收帧回调。 */
    void* m_frameUser;               /**< 收帧回调上下文。 */
    uint8_t m_opened;                /**< 1 = 已打开。 */
    uint8_t m_reserved[3];           /**< 对齐。 */
    XEtherCATPortStats m_stats;          /**< 收发统计。 */
    char m_lastError[128];           /**< 最近一次错误文本。 */
} XEtherCATPort;

/* ==================== 构造/析构 ==================== */

/** @brief 初始化 XEtherCATPort 类的虚函数表（单例）。 @return 虚表；不可释放。 */
XVtable* XEtherCATPort_class_init(void);

/**
 * @brief 初始化端口基段（抽象基类，不直接使用）。
 * @param port 端口对象；不能为 NULL。
 * @return 无。
 */
void XEtherCATPort_init(XEtherCATPort* port);

/* 释放：不设公开 _deinit（仓库约定）——派生类析构经 XClass_Deinit_Parent
 * 自动走进本类 EXClass_Deinit 虚槽（close + 父类）；堆/栈分别用
 * XClassDelete / XClassDeinit。 */

/* ==================== 配置 ==================== */

/**
 * @brief 设置网口名/设备名（打开前调用）。
 * @param port 端口。
 * @param name UTF-8 名称；NULL/空 = 清空。
 * @return 成功 true；名称过长 false。
 */
bool XEtherCATPort_setInterfaceName(XEtherCATPort* port, const char* name);

/** @brief 取网口名（借用）。 @param port 端口。 @return 名称；无效返回 ""。 */
const char* XEtherCATPort_interfaceName(const XEtherCATPort* port);

/** @brief 设置源 MAC（6 字节）。 @return 成功 true。 */
bool XEtherCATPort_setSourceMac(XEtherCATPort* port, const uint8_t mac[6]);

/** @brief 设置目的 MAC（缺省广播）。 @return 成功 true。 */
bool XEtherCATPort_setDestinationMac(XEtherCATPort* port, const uint8_t mac[6]);

/** @brief 取源 MAC 指针（借用）。 */
const uint8_t* XEtherCATPort_sourceMac(const XEtherCATPort* port);

/** @brief 取目的 MAC 指针（借用）。 */
const uint8_t* XEtherCATPort_destinationMac(const XEtherCATPort* port);

/* ==================== 打开/关闭/收发 ==================== */

/**
 * @brief 打开端口（同步建立资源；收帧仍由事件循环异步驱动）。
 * @param port 端口。
 * @return 成功 true；已打开也返回 true。
 */
bool XEtherCATPort_open(XEtherCATPort* port);

/** @brief 关闭端口。 @param port 端口。 @return 无。 */
void XEtherCATPort_close(XEtherCATPort* port);

/** @brief 是否已打开。 @return 已打开 true。 */
bool XEtherCATPort_isOpen(const XEtherCATPort* port);

/**
 * @brief 发一帧（非阻塞；受理只代表已交给后端）。
 * @param port 端口。
 * @param frame 完整 Ethernet 帧（含 14 字节头）。
 * @param len 帧长；须 ≥ 14 且 ≤ XETHERCAT_MAX_FRAME_LEN。
 * @return 后端受理 true。
 */
bool XEtherCATPort_sendFrame(XEtherCATPort* port, const uint8_t* frame, uint32_t len);

/**
 * @brief 登记收帧回调（协议层在 start 前调用）。
 * @param port 端口。
 * @param fn 回调；NULL = 注销。
 * @param user 上下文（借用）。
 * @return 无。
 */
void XEtherCATPort_setFrameHandler(XEtherCATPort* port, XEtherCATPortFrameFn fn, void* user);

/** @brief 最近一次错误文本（借用）；无错误返回 ""。 */
const char* XEtherCATPort_lastError(const XEtherCATPort* port);

/** @brief 收发统计（借用）。 */
const XEtherCATPortStats* XEtherCATPort_stats(const XEtherCATPort* port);

/* ==================== 工厂 ==================== */

/**
 * @brief 创建框架设备门面（XDeviceEtherCAT，"ethercat" 类别）支撑的端口。
 * @param ifName 网口名/设备名（Linux 如 "eth0"；Windows 为 Npcap 设备名
 *               或网卡描述）；不能为 NULL/空。
 * @return 端口；平台不支持/分配失败返回 NULL。
 * @note  平台实现位于 Drive/<平台>/Device/EtherCAT/，协议层零平台依赖。
 */
XEtherCATPort* XEtherCATPortDevice_create(const char* ifName);

/**
 * @brief 创建进程内虚拟端口（无硬件，供回归/仿真）。
 * @return 新端口；分配失败返回 NULL。
 */
XEtherCATPort* XEtherCATPortVirtual_create(void);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_PORT_H */
