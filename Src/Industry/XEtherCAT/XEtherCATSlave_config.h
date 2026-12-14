/**
 * @file       XEtherCATSlave_config.h
 * @brief      EtherCAT 从站协议栈骨架的固定容量与布局常量。
 * @details    [2026-12-13] 从站栈（ESC 访问抽象 / 对象字典 / 软件 ESC）不分配
 *             堆内存：所有容量都在编译期定死，结构体可由调用方放在栈上或
 *             全局区。这里的缺省值对齐中盛 ZS-DIO-R-5A-8-ETHERCAT 的 ESI
 *             布局（SM0/SM1 邮箱各 128 字节、SM2/SM3 过程数据各 2 字节）。
 *
 *             寄存器区覆盖 0x0000~0x09FF（标准 ESC 寄存器 + DC 区），
 *             DPRAM 覆盖 0x1000 起 1KB（SM/FMMU 指向的窗口都在其中）。
 *             产品可按自己的 ESC 容量覆盖这些宏（均带 #ifndef 缺省）。
 */
#ifndef XETHERCAT_SLAVE_CONFIG_H
#define XETHERCAT_SLAVE_CONFIG_H

/** @brief 寄存器镜像字节数：覆盖 ESC 地址 0x0000~0x09FF。 */
#ifndef XETHERCAT_SLAVE_REG_BYTES
#define XETHERCAT_SLAVE_REG_BYTES 0x0A00u
#endif

/** @brief 过程数据 RAM（DPRAM）字节数：覆盖 ESC 物理地址 0x1000 起的窗口。 */
#ifndef XETHERCAT_SLAVE_DPRAM_BYTES
#define XETHERCAT_SLAVE_DPRAM_BYTES 0x0400u
#endif

/** @brief 软件 ESC 支持的同步管理器（SM）数（与寄存器布局一致）。 */
#ifndef XETHERCAT_SLAVE_SM_COUNT
#define XETHERCAT_SLAVE_SM_COUNT 4u
#endif

/** @brief 软件 ESC 支持的 FMMU 数。 */
#ifndef XETHERCAT_SLAVE_FMMU_COUNT
#define XETHERCAT_SLAVE_FMMU_COUNT 4u
#endif

/** @brief SII/EEPROM 镜像字数（ESI 常见 128 字；S12 的 SII 服务器使用）。 */
#ifndef XETHERCAT_SLAVE_SII_WORDS
#define XETHERCAT_SLAVE_SII_WORDS 128u
#endif

/** @brief 演示字典的输入过程数据对象（0x6000:01 = SM3 字节 0）。 */
#ifndef XETHERCAT_SLAVE_PD_INPUT_INDEX
#define XETHERCAT_SLAVE_PD_INPUT_INDEX 0x6000u
#endif

/** @brief 演示字典的输出过程数据对象（0x7000:01/:02 = SM2 字节 0/1）。 */
#ifndef XETHERCAT_SLAVE_PD_OUTPUT_INDEX
#define XETHERCAT_SLAVE_PD_OUTPUT_INDEX 0x7000u
#endif

/** @brief 演示布局的输出 PDO 分配索引（0x1C12:1 缺省值，SII 占位区同源）。 */
#ifndef XETHERCAT_OD_RXPDO_ASSIGN_DEFAULT
#define XETHERCAT_OD_RXPDO_ASSIGN_DEFAULT 0x1A00u
#endif

/** @brief 演示布局的输入 PDO 分配索引（0x1C13:1 缺省值，SII 占位区同源）。 */
#ifndef XETHERCAT_OD_TXPDO_ASSIGN_DEFAULT
#define XETHERCAT_OD_TXPDO_ASSIGN_DEFAULT 0x1600u
#endif

/** @brief SM 控制字节的看门狗触发位（bit6；主站启用 SM 看门狗时置位）。 */
#ifndef XETHERCAT_SM_CONTROL_WD_TRIGGER
#define XETHERCAT_SM_CONTROL_WD_TRIGGER 0x40u
#endif

/** @brief SM 看门狗寄存器（0x0420，u16 拍数；主站写「毫秒 × 10」）。 */
#ifndef XETHERCAT_SLAVE_REG_WD_SM
#define XETHERCAT_SLAVE_REG_WD_SM 0x0420u
#endif

/**
 * @brief SM 看门狗的一拍时长（纳秒）。
 * @details 主站把毫秒 × 10 写进 0x0420 ⇒ 一拍 = 100 µs（ETG.1000.6 的看门狗
 *          缺省分频口径；0x0400/0x0404 分频器本实现不建模，拍长固定）。
 */
#ifndef XETHERCAT_SLAVE_WD_TICK_NS
#define XETHERCAT_SLAVE_WD_TICK_NS 100000u
#endif

/**
 * @brief 缺省 ZS-DIO 演示对象字典的条目数。
 * @details 0x1000/0x1008/0x100A/0x1018(5)/0x1C00(5)/0x1C12(2)/0x1C13(2)/
 *          0x1A00(3)/0x1600(3)/0x6000(1)/0x7000(2) 合计 26 条。
 */
#ifndef XETHERCAT_SLAVE_OD_DEFAULT_ENTRY_COUNT
#define XETHERCAT_SLAVE_OD_DEFAULT_ENTRY_COUNT 26u
#endif

/**
 * @brief 协议栈实例前向声明（XEtherCATSlave.h 定义结构体；AL/CoE 头共用）。
 * @note  这里只声明类型名，不依赖 XEtherCATSlave.h 的完整定义：AL 与 CoE
 *        两个模块的公开头都按本类型名声明入口，避免三个头互相包含。
 */
struct XEtherCATSlave;
typedef struct XEtherCATSlave XEtherCATSlave;

#endif /* XETHERCAT_SLAVE_CONFIG_H */
