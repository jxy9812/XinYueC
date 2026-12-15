/**
 * @file       XEtherCATSlaveDc.h
 * @brief      EtherCAT 从站 DC（分布式时钟）寄存器引擎：0x0900~0x09FF 语义
 *             单源实现（软件 ESC / 虚拟从站委托）。
 * @details    [2026-12-15 抽取] 此前 DC 寄存器语义在 XEtherCATSlaveSoftwareEsc
 *             与 XEtherCATVirtualSlave 各有一份近似实现（0x0910 稳态抽象、
 *             0x0918 锁存、0x0920 偏移——出过实锅的地方），本模块把它们收编
 *             成一份。委托方式：
 *             - 事务级副作用：委托方在自己的寄存器写事务里检测"覆盖了某 DC
 *               寄存器"后调一次 @ref XEtherCATSlaveDc_onWriteTx（锁存 /
 *               0x0910 稳态 / 0x0920 偏移 / 0x0928/0x0930/0x0934/0x0980/
 *               0x0981/0x0990/0x09A0/0x09A4 的字段写入都在这里收口）；
 *             - 逐字节读/写：委托方对 0x0900~0x09FF 的每个字节调
 *               @ref XEtherCATSlaveDc_readByte / writeByte；返回 false 的
 *               字节（0x092C 真机只读、0x092D~0x092F、0x09A8 以上）不归本
 *               模块，委托方按自己的存储回落（软件 ESC = 寄存器镜像，
 *               虚拟从站 = 读 0）。
 *             - 原始本地计数的推进/注入归持有方（时间源各自不同），任何
 *               读/写前用 @ref XEtherCATSlaveDc_setRawNs 把当前原始计数
 *               同步进来；本模块不推进时间、不阻塞、不建线程、不分配内存。
 *
 *             **0x0910 稳态抽象的模式差异**（两份历史实现的口径都保留，
 *             由 m_sysTimeMode 选择）：
 *             - RawWrite（软件 ESC / 第 4 代施工单口径）：写 0x0910 直接把
 *               原始本地计数设为写入值（偏移不动）；
 *             - OffsetAdjust（虚拟从站口径）：写 0x0910 调偏移 =
 *               写入值 − 当前原始计数（原始计数不变）。
 *             两种模式读回 0x0910 都等于写入值；差异只在后续锁存/计数的
 *             基准，与既有回归锁一致（软件 ESC 走 RawWrite、虚拟从站走
 *             OffsetAdjust）。
 */
#ifndef XETHERCAT_SLAVE_DC_H
#define XETHERCAT_SLAVE_DC_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

#include "XEtherCATTypes.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

/** @brief 0x0910 写的稳态抽象模式（两份历史实现的口径，见文件头）。 */
typedef enum {
    XEtherCATSlaveDcSysTime_RawWrite = 0,     /**< 写 0x0910 直接改原始本地计数。 */
    XEtherCATSlaveDcSysTime_OffsetAdjust = 1  /**< 写 0x0910 调偏移（原始计数不变）。 */
} XEtherCATSlaveDcSysTimeMode;

/**
 * @brief DC 寄存器引擎实例（固定容量，可放栈/全局区；全部值语义字段）。
 */
typedef struct XEtherCATSlaveDc {
    uint8_t  m_capable;          /**< 1 = 支持 DC（0x0008 bit2 的语义镜像）。 */
    uint8_t  m_sysTimeMode;      /**< 0x0910 稳态抽象模式（XEtherCATSlaveDcSysTimeMode）。 */
    uint8_t  m_cyclicControl;    /**< 0x0980 周期单元控制。 */
    uint8_t  m_activate;         /**< 0x0981 同步激活（bit0 周期单元、bit1 SYNC0、bit2 SYNC1）。 */
    uint16_t m_speedCountStart;  /**< 0x0930 速度计数启动。 */
    uint16_t m_timeFilter;       /**< 0x0934 时间滤波。 */
    int32_t  m_delayNs;          /**< 0x0928 传播延时（纳秒，i32）。 */
    uint32_t m_cycle0Ns;         /**< 0x09A0 SYNC0 周期。 */
    uint32_t m_cycle1Ns;         /**< 0x09A4 SYNC1 周期。 */
    uint64_t m_rawNs;            /**< 原始本地计数（持有方经 setRawNs 同步）。 */
    uint64_t m_offsetNs;         /**< 0x0920 系统时间偏移。 */
    uint64_t m_latchRawNs;       /**< 0x0918 写 0x0900 那一帧锁存的原始本地时间。 */
    uint64_t m_sync0StartNs;     /**< 0x0990 SYNC0 起始时间。 */
    uint32_t m_portNs[4];        /**< 0x0900~0x090C 四个端口的锁存接收时间。 */
} XEtherCATSlaveDc;

/* ==================== 生命周期/配置 ==================== */

/** @brief 初始化（清零；capable = 0、0x0910 模式 = RawWrite）。 */
void XEtherCATSlaveDc_init(XEtherCATSlaveDc* dc);

/** @brief 设置是否支持 DC（不支持：读一律 0、onWriteTx 不生效）。 */
void XEtherCATSlaveDc_setCapable(XEtherCATSlaveDc* dc, bool capable);

/** @brief 是否支持 DC。 */
bool XEtherCATSlaveDc_capable(const XEtherCATSlaveDc* dc);

/** @brief 选择 0x0910 稳态抽象模式（见文件头的两端口径）。 */
void XEtherCATSlaveDc_setSysTimeMode(XEtherCATSlaveDc* dc, XEtherCATSlaveDcSysTimeMode mode);

/* ==================== 时间与锁存 ==================== */

/** @brief 同步原始本地计数（持有方在每次读/写事务前调用）。 */
void XEtherCATSlaveDc_setRawNs(XEtherCATSlaveDc* dc, uint64_t rawNs);

/** @brief 取原始本地计数。 */
uint64_t XEtherCATSlaveDc_rawNs(const XEtherCATSlaveDc* dc);

/** @brief 取系统时间 = 原始计数 + 偏移（0x0910 的读出口径）。 */
uint64_t XEtherCATSlaveDc_systemTime(const XEtherCATSlaveDc* dc);

/** @brief 取 0x0920 系统时间偏移。 */
uint64_t XEtherCATSlaveDc_offsetNs(const XEtherCATSlaveDc* dc);

/** @brief 写 0x0920 系统时间偏移（adjustDcOffset 类 API 的落点）。 */
void XEtherCATSlaveDc_setOffsetNs(XEtherCATSlaveDc* dc, uint64_t offsetNs);

/** @brief 取 0x0928 传播延时。 */
int32_t XEtherCATSlaveDc_delayNs(const XEtherCATSlaveDc* dc);

/** @brief 取 0x0981 同步激活位（bit0 周期单元、bit1 SYNC0、bit2 SYNC1）。 */
uint8_t XEtherCATSlaveDc_activate(const XEtherCATSlaveDc* dc);

/** @brief 取 0x0990 SYNC0 起始时间。 */
uint64_t XEtherCATSlaveDc_sync0StartNs(const XEtherCATSlaveDc* dc);

/** @brief 取 0x09A0 SYNC0 周期。 */
uint32_t XEtherCATSlaveDc_cycle0Ns(const XEtherCATSlaveDc* dc);

/** @brief 取 0x09A4 SYNC1 周期。 */
uint32_t XEtherCATSlaveDc_cycle1Ns(const XEtherCATSlaveDc* dc);

/**
 * @brief 锁存（写 0x0900 覆盖时的语义）：0x0918 = 当前原始计数；端口锁存
 *        取 portNs（4 项，借用；NULL = 四个端口都用原始计数低 32 位——
 *        软件 ESC 的单节点口径）。
 * @param portNs 端口锁存数组；NULL = 全用原始计数。
 */
void XEtherCATSlaveDc_latch(XEtherCATSlaveDc* dc, const uint32_t* portNs);

/** @brief 写 0x0910（按 m_sysTimeMode 应用稳态抽象）。 */
void XEtherCATSlaveDc_setSysTime(XEtherCATSlaveDc* dc, uint64_t value);

/* ==================== 寄存器语义（0x0900~0x09FF） ==================== */

/**
 * @brief 事务级写副作用（委托方的写事务检测到与 0x0900~0x09FF 重叠时调用；
 *        内部按覆盖关系收口所有字段写）。不支持 DC 时整体不生效。
 * @param addr 事务起始地址。
 * @param data 数据。
 * @param len 长度。
 */
void XEtherCATSlaveDc_onWriteTx(XEtherCATSlaveDc* dc, uint16_t addr,
                                const uint8_t* data, uint16_t len);

/**
 * @brief 逐字节读（0x0900~0x09FF；不支持 DC 读回 0）。
 * @return true = 本模块已处理（*out 有效）；false = 不归本模块
 *         （0x092C/0x092D~0x092F/0x09A8 以上——委托方按自己的存储回落）。
 */
bool XEtherCATSlaveDc_readByte(const XEtherCATSlaveDc* dc, uint16_t offset, uint8_t* out);

/**
 * @brief 逐字节写（0x0900~0x09FF 的存值字段；计算值区 0x0900~0x0927 接受写
 *        但忽略——副作用只在 onWriteTx 收口）。
 * @return true = 本模块已处理；false = 不归本模块（0x092C/0x092D~0x092F/
 *         0x09A8 以上——委托方按自己的存储回落）。
 */
bool XEtherCATSlaveDc_writeByte(XEtherCATSlaveDc* dc, uint16_t offset, uint8_t value);

/* ==================== 纯数学（无状态，供协议层复用） ==================== */

/**
 * @brief SYNC 脉冲惰性计数：now < start 返回 0；否则 (now − start)/cycle + 1。
 * @note  与 XEtherCATSlave 同步计数、虚拟从站的口径一致（首拍即计数 1）。
 */
uint32_t XEtherCATSlaveDc_pulseCount(uint64_t nowNs, uint64_t startNs, uint32_t cycleNs);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_SLAVE_DC_H */
