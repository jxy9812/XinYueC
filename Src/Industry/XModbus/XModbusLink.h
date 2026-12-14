/**
 * @file       XModbusLink.h
 * @brief      Modbus 链路：XIoLink 的 Modbus 实现（一台从站在一条总线上的接入点）。
 * @details    [2026-12-06 XIoData 第 4 代] 链路只搬字节：把声明表里的块登记成
 *             Hub 的映射段，按块把 Hub 缓存拼成字节流上报，把上层的写交给 Hub。
 *             它不认识点、不做解码、不含任何设备语义。
 *
 *             [一台从站一个链路] 构造参数是 (Hub, 设备号, 站号)。同一条总线上
 *             的多台从站各建一个链路、共享同一个 Hub。
 *
 *             [地址知识只出现在两处] 声明表里每块的 m_native 指向一个
 *             XModbusBlockAddr（品牌适配文件写）；本链路读它。通道核心对它
 *             不透明。
 *
 *             [虚拟地址由链路分配] 登记块时，链路在 Hub 的统一虚拟地址空间里
 *             为该块分配一段区间并登记映射（XModbusMapRange）。调用方不必再
 *             手工编排虚拟地址；需要知道「这块落在哪个虚拟地址」时用
 *             XModbusLink_queryBlock。
 *
 *             [字节排布] 寄存器区：每个寄存器 2 字节，高字节在前（网络序）；
 *             声明表因此用 XIO_DESC(XIoFormat_U16/S16) 即大端，32 位量再用
 *             字节序宏表达字交换。位区（线圈/离散输入）：按位打包，块内第 i 位
 *             = 区内第 i 个点，声明表用 XIO_BIT(i)。
 *
 *             [块与采集] 周期 > 0 的块参与 Hub 轮询；周期为 0 或被停用的块不
 *             轮询，只在显式 read / write 时访问。实际刷新周期 = Hub 每拍间隔
 *             × 本设备的读组数（总线轮转），由 BlockPeriod 槽如实回报，通道组
 *             据此算陈旧门限。
 *
 *             [Hub 的事件] valueChanged → BlockData；writeCompleted → WriteDone；
 *             unitLost → 该从站所有块 BlockOffline。unitAlive 不发事件（下一拍
 *             数据到达自然回 Good）。
 *
 *             线程模型：与框架一致单线程事件循环。
 */
#ifndef XMODBUSLINK_H
#define XMODBUSLINK_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XIoLink.h"
#include "XModbusHub.h"
#include <stdint.h>
#include <stdbool.h>

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON && XINDUSTRY_MODBUS_ON && XMODBUS_HUB_ON

/**
 * @brief 声明表里一块的 Modbus 原生地址（XIoBlockSpec.m_native 指向它）。
 * @note  只出现在品牌适配文件（如 XVfdM512_Modbus.c）与测试夹具里。
 */
typedef struct XModbusBlockAddr {
    uint8_t  m_area;           /**< XModbusRegisterType：寄存器区。 */
    uint16_t m_address;        /**< 远端起始地址。 */
    uint16_t m_count;          /**< 段长：寄存器区为字数，位区为位数。 */
} XModbusBlockAddr;

/* ==================== 类定义 ==================== */

XCLASS_DEFINE_BEGING(XModbusLink)
XCLASS_DEFINE_ENUM(XModbusLink, Bind) = XCLASS_VTABLE_GET_SIZE(XIoLink),
XCLASS_DEFINE_ENUM(XModbusLink, Unbind),
XCLASS_DEFINE_ENUM(XModbusLink, Start),
XCLASS_DEFINE_ENUM(XModbusLink, Stop),
XCLASS_DEFINE_ENUM(XModbusLink, Read),
XCLASS_DEFINE_ENUM(XModbusLink, Write),
XCLASS_DEFINE_ENUM(XModbusLink, Cancel),
XCLASS_DEFINE_ENUM(XModbusLink, SetSchedule),
XCLASS_DEFINE_ENUM(XModbusLink, BlockPeriod),
XCLASS_DEFINE_END(XModbusLink)

/**
 * @brief Modbus 链路（一台从站在一条总线上的接入点）。
 * @details 成员禁止直接访问，一律经 XModbusLink_* / XIoLink_* API。
 */
typedef struct XModbusLink {
    XIoLink m_base;                   /**< 基类（第一成员）。 */
    XModbusHub* m_hub;                /**< 所属 Hub（借用，不拥有）。 */
    int m_deviceId;                   /**< Hub 设备号（XModbusHub_addDevice 的返回值）。 */
    uint8_t m_unit;                   /**< 从站地址。 */
    uint8_t m_started;                /**< 1 = 已启动（已订阅 Hub 信号）。 */
    uint8_t m_limitsSet;              /**< 1 = 已设从站约束。 */
    uint8_t m_reserved;               /**< 保留，必须为 0。 */
    XModbusHubUnitLimits m_limits;    /**< 从站约束（XModbusLink_setUnitLimits 设置）。 */
    void* m_blocks;                   /**< 块表（实现私有）。 */
    void* m_inFlight;                 /**< 在途请求表（实现私有）。 */
    XConnection* m_valueConn;         /**< Hub valueChanged 订阅。 */
    XConnection* m_doneConn;          /**< Hub writeCompleted 订阅。 */
    XConnection* m_lostConn;          /**< Hub unitLost 订阅。 */
} XModbusLink;

/* ==================== 构造与析构 ==================== */

/** @brief 初始化 XModbusLink 类的虚函数表（单例）。 @return 虚表；不可释放。 */
XVtable* XModbusLink_class_init(void);

/**
 * @brief 栈上初始化。
 * @param link 目标对象；不能为 NULL。
 * @param hub 所属 Hub（借用，生命周期须覆盖本链路）；不能为 NULL。
 * @param deviceId Hub 设备号。
 * @param unitId 从站地址。
 * @return 无。
 */
void XModbusLink_init(XModbusLink* link, XModbusHub* hub, int deviceId, uint8_t unitId);

/**
 * @brief 堆上创建（不再使用时 XClassDelete；须在 Hub 仍有效时释放）。
 * @param hub 所属 Hub（借用）；不能为 NULL。
 * @param deviceId Hub 设备号。
 * @param unitId 从站地址。
 * @return 新链路；分配失败返回 NULL。
 */
XModbusLink* XModbusLink_create(XModbusHub* hub, int deviceId, uint8_t unitId);

/* ==================== 查询与配置 ==================== */

/** @brief 读所属 Hub（借用）。@param link 链路；NULL 返回 NULL。@return Hub。 */
XModbusHub* XModbusLink_hub(const XModbusLink* link);
/** @brief 读 Hub 设备号。@param link 链路；NULL 返回 -1。@return 设备号。 */
int XModbusLink_deviceId(const XModbusLink* link);
/** @brief 读从站地址。@param link 链路；NULL 返回 0。@return 站号。 */
uint8_t XModbusLink_unit(const XModbusLink* link);

/**
 * @brief 设从站约束（单帧读上限、是否只支持单寄存器写等）。
 * @param link 链路。
 * @param limits 约束（内容被拷贝）；NULL = 清除（用 Hub 缺省）。
 * @return 无。在 Start 之前或之后均可调用。
 * @note  与品牌适配文件提供的 XVfdUnitProtocol 对应：装配层把后者翻译成本结构。
 */
void XModbusLink_setUnitLimits(XModbusLink* link, const XModbusHubUnitLimits* limits);

/**
 * @brief 查一块被登记到了 Hub 的哪个虚拟区间。
 * @param link 链路。
 * @param blockId 块 id。
 * @param outArea 输出区（XModbusRegisterType）；可为 NULL。
 * @param outVirtualStart 输出虚拟起始地址；可为 NULL。
 * @param outCount 输出段长（寄存器数/位数）；可为 NULL。
 * @return 已登记 true。
 */
bool XModbusLink_queryBlock(const XModbusLink* link, uint16_t blockId, int* outArea,
                            uint16_t* outVirtualStart, uint16_t* outCount);

/** @brief 已登记块数。@param link 链路；NULL 返回 0。@return 块数。 */
int XModbusLink_boundCount(const XModbusLink* link);

#ifdef __cplusplus
}
#endif

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON && XINDUSTRY_MODBUS_ON && XMODBUS_HUB_ON */

#ifdef __cplusplus
}
#endif
#endif /* XMODBUSLINK_H */
