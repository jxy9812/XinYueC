/**
 * @file       XEtherCATSlaveEeprom.h
 * @brief      EtherCAT 从站 EEPROM/SII 寄存器引擎：0x0500~0x050F 语义单源
 *             （软件 ESC / 虚拟从站委托）。
 * @details    [2026-12-15 抽取] 此前 EEPROM 寄存器状态机在
 *             XEtherCATSlaveSoftwareEsc 与 XEtherCATVirtualSlave 各有一份
 *             近似实现（BUSY/NACK/R64 推进、读命令、NOP 清 NACK），本模块
 *             收编成一份；两处历史遗留的测试钩子（每命令忙次数 / NACK 次数
 *             / R64）成为引擎字段，**顺带补上 S10 评审指出的"软件 ESC 版
 *             钩子零用例"缺口**（11d 段直接对引擎做单元回归）。
 *
 *             委托方式（与 XEtherCATSlaveDc 同款）：
 *             - 读事务：覆盖 0x0502 的读先调 @ref XEtherCATSlaveEeprom_onReadTx
 *               （一次读只推进一次：生成状态字 → 忙计数递减 / NACK 报出即清）；
 *             - 写事务：覆盖 0x0502 的写先调 @ref XEtherCATSlaveEeprom_onWriteTx
 *               （命令字 = 偏移 1；READ 命令取偏移 2..3 为字地址并装 busy/
 *               消耗 NACK；NOP 清 pending NACK）；
 *             - 逐字节读/写：0x0500 配置、0x0502/0x0503 状态、0x0504/0x0505
 *               字地址、0x0508~0x050F 数据（按字地址读写借用的 SII 镜像）。
 *
 *             SII 镜像**借用**不拥有（软件 ESC/虚拟从站各自持有镜像数组，
 *             引擎只存指针）；不分配内存、不阻塞、不建线程。
 */
#ifndef XETHERCAT_SLAVE_EEPROM_H
#define XETHERCAT_SLAVE_EEPROM_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

#include "XEtherCATTypes.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

/**
 * @brief EEPROM 寄存器引擎实例（固定容量；SII 镜像借用）。
 */
typedef struct XEtherCATSlaveEeprom {
    uint16_t m_addr;        /**< 0x0504 当前 EEPROM 字地址。 */
    uint16_t m_status;      /**< 0x0502 最近一次状态读锁存值。 */
    uint16_t m_busyLeft;    /**< 剩余"忙"状态读次数。 */
    uint16_t m_busyReads;   /**< 每条读命令产生的忙状态读次数（测试钩子）。 */
    uint16_t m_nackLeft;    /**< 剩余 NACK 次数（每条读命令消耗一个；测试钩子）。 */
    uint8_t  m_cfg;         /**< 0x0500 EEPROM 配置值。 */
    uint8_t  m_pendingNack; /**< 1 = 下一次状态读报 NACK，报出即清。 */
    uint8_t  m_r64;         /**< 1 = 状态字带 R64（0x0508 数据读 8 字节）。 */
    uint16_t* m_image;      /**< SII 镜像（借用，不拥有）。 */
    uint32_t m_words;       /**< SII 镜像字数。 */
} XEtherCATSlaveEeprom;

/* ==================== 生命周期/钩子 ==================== */

/**
 * @brief 初始化（清零 + 借用 SII 镜像）。
 * @param eeprom 引擎实例；不能为 NULL。
 * @param image SII 镜像（字数组，借用；调用方保证生命周期覆盖引擎）。
 * @param words 镜像字数。
 */
void XEtherCATSlaveEeprom_init(XEtherCATSlaveEeprom* eeprom, uint16_t* image, uint32_t words);

/** @brief 测试钩子：每条 EEPROM 读命令后产生多少次"忙"状态读（缺省 0）。 */
void XEtherCATSlaveEeprom_setBusyReads(XEtherCATSlaveEeprom* eeprom, uint32_t n);

/** @brief 测试钩子：还剩多少次 NACK（每条读命令消耗一个；缺省 0）。 */
void XEtherCATSlaveEeprom_setNackLeft(XEtherCATSlaveEeprom* eeprom, uint32_t n);

/** @brief 测试钩子：状态字是否带 R64（1 = 0x0508 数据读 8 字节）。 */
void XEtherCATSlaveEeprom_setR64(XEtherCATSlaveEeprom* eeprom, bool r64);

/* ==================== 寄存器语义（0x0500~0x050F） ==================== */

/** @brief 读事务入口：覆盖 0x0502 的读先调（一次读只推进一次）。 */
void XEtherCATSlaveEeprom_onReadTx(XEtherCATSlaveEeprom* eeprom, uint16_t addr, uint16_t len);

/** @brief 写事务入口：覆盖 0x0502 的写先调（命令解析：READ/NOP）。 */
void XEtherCATSlaveEeprom_onWriteTx(XEtherCATSlaveEeprom* eeprom, uint16_t addr,
                                    const uint8_t* data, uint16_t len);

/**
 * @brief 逐字节读（0x0500/0x0502/0x0503/0x0504/0x0505/0x0508~0x050F）。
 * @return true = 本模块已处理（*out 有效）；false = 不归本模块（0x0501/
 *         0x0506/0x0507 与其余地址——委托方按自己的存储回落）。
 */
bool XEtherCATSlaveEeprom_readByte(const XEtherCATSlaveEeprom* eeprom, uint16_t addr,
                                   uint8_t* out);

/**
 * @brief 逐字节写（0x0500 配置、0x0504/0x0505 字地址、0x0508~0x050F 数据；
 *        0x0502/0x0503 状态接受写但忽略——副作用只在 onWriteTx 收口）。
 * @return true = 本模块已处理；false = 不归本模块。
 */
bool XEtherCATSlaveEeprom_writeByte(XEtherCATSlaveEeprom* eeprom, uint16_t addr, uint8_t value);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_SLAVE_EEPROM_H */
