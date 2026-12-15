/**
 * @file       XEtherCATConfig.h
 * @brief      EtherCAT 库（Src/Industry/XEtherCAT/）子模块开关：按需裁剪
 *             主站 / ESI / 诊断 / 虚拟件 / 从站栈 / XObject 包装。
 * @details    口径与 Src/Industry/XIndustry_config.h 一致（#ifndef 缺省 +
 *             产品配置可在强制包含里提前覆盖）；总开关是
 *             XIndustry_config.h 的 **XINDUSTRY_ETHERCAT_ON**（置 0 整目录
 *             裁掉），本文件的子开关都在它之下再细分。
 *
 *             裁剪粒度说明：
 *             - **从站栈不再细拆**（Slave 核心 + Al/Coe/Emcy/Sii/Od/Esc/
 *               SoftwareEsc 是一条耦合协议栈：AL 状态镜像、SII 镜像都放在
 *               软件 ESC 里，拆细会做出"关了 CoE 但 run() 还引用"的假开关），
 *               要裁就从 XETHERCAT_SLAVE_ON 整族走；
 *             - **XEtherCAT/Adapter/ 适配层**（XEtherCATLink/IoModule）跟随
 *               XINDUSTRY_CHANNEL_ON 门控（它们是 XIoLink 子类/声明表桥，
 *               见各文件守卫），不归本文件管；
 *             - Frame/Port/Types 是两侧共用的底座，只随总开关。
 *
 *             覆盖时机：产品配置以强制包含方式先于本文件生效时，产品可在
 *             自己的配置里直接 #define 这些开关覆盖默认值。
 */
#ifndef XETHERCAT_CONFIG_H
#define XETHERCAT_CONFIG_H

#include "CXinYueConfig.h"
#include "XIndustry_config.h"

/** @brief 主站（XEtherCATMaster：扫描/两轮配置/周期过程数据/DC/SDO/SII 引擎/
 *         掉线恢复）+ 主站侧 SII 解析（XEtherCATSii）+ 真实网卡端口
 *         （XEtherCATPortDevice）。只要从站栈不要主站的 MCU 产品置 0。 */
#ifndef XETHERCAT_MASTER_ON
#define XETHERCAT_MASTER_ON XINDUSTRY_ETHERCAT_ON
#endif

/** @brief ESI XML 解析与自动配置（XEtherCATEsi：按身份选型 → 填
 *         XEtherCATSlaveSetup/PDO）。
 *  @note  消费方有两个：主站（启动期自动配置）与适配层 XEtherCATIoModule
 *         （读厂家 ESI 生成声明表）。置 0 前确认两者都不用。 */
#ifndef XETHERCAT_ESI_ON
#define XETHERCAT_ESI_ON XINDUSTRY_ETHERCAT_ON
#endif

/** @brief 诊断面（XEtherCATDiag：AL 错误码/SDO 中止码的中文文本、错误计数器解码）。 */
#ifndef XETHERCAT_DIAG_ON
#define XETHERCAT_DIAG_ON XINDUSTRY_ETHERCAT_ON
#endif

/** @brief 虚拟件（XEtherCATVirtualSlave 测试从站模型 + XEtherCATVirtualNetwork
 *         一线网段）——回归测试夹具，只集成产品从站栈的 MCU 产品置 0。 */
#ifndef XETHERCAT_VIRTUAL_ON
#define XETHERCAT_VIRTUAL_ON XINDUSTRY_ETHERCAT_ON
#endif

/** @brief 产品从站栈整族（XEtherCATSlave 核心 + Al/Coe/Emcy/Sii/Od/Esc/
 *         SoftwareEsc + XEtherCATSlave_config.h 容量宏；从站栈不细拆，
 *         见文件头说明）。 */
#ifndef XETHERCAT_SLAVE_ON
#define XETHERCAT_SLAVE_ON XINDUSTRY_ETHERCAT_ON
#endif

/** @brief 从站栈的 XObject 包装（XEtherCATSlaveObject：定时器 run + 信号）。
 *  @note  依赖框架对象系统（XObject/XClass）；裸机产品置 0，直接用
 *         XEtherCATSlave 一族普通结构体。 */
#ifndef XETHERCAT_SLAVE_OBJECT_ON
#define XETHERCAT_SLAVE_OBJECT_ON XETHERCAT_SLAVE_ON
#endif

/** @brief `--test xethercat` 闭环回归可用性（主站 × 从站栈 × 虚拟件的
 *         端到端回归需要全部子模块；派生开关，勿手改）。 */
#if XETHERCAT_MASTER_ON && XETHERCAT_ESI_ON && XETHERCAT_DIAG_ON && \
    XETHERCAT_VIRTUAL_ON && XETHERCAT_SLAVE_ON
#define XETHERCAT_TEST_ON 1
#else
#define XETHERCAT_TEST_ON 0
#endif

#endif /* XETHERCAT_CONFIG_H */
