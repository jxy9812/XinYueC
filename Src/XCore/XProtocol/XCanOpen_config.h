/** @file XCanOpen_config.h
 * @brief CANopen 协议栈（XCanOpen）裁剪开关配置文件
 *
 * 通过此配置文件可以裁剪 XCanOpen 旗下各个子域：
 *   1. XCANOPEN_SDO_ON       - SDO 异步客户端（SdoClient/SdoReply）
 *   2. XCANOPEN_PDO_ON       - PDO 收发映射 + 经 SDO 配置映射
 *   3. XCANOPEN_HEARTBEAT_ON - 心跳消费与节点状态表
 *   4. XCANOPEN_NMT_ON       - NMT 网络管理命令下发
 *   5. XCANOPEN_EMCY_ON      - EMCY 紧急报文消费
 *   6. XCANOPEN_SYNC_ON      - SYNC 生产（周期同步帧）
 *
 * 总开关 XCANOPEN_ON 派生自四因：XPROTOCOL_ON（协议栈总闸，CXinYueConfig.h /
 * XProtocol_config.h 兜底）&& XCAN_ON（CAN 总线协议，XProtocol_config.h）&&
 * XCAN_DEVICE_ON && XCAN_FRAME_ON（CAN 设备与帧子开关，XCan_config.h）。
 * 四因全含，故各消费点单层 #if XCANOPEN_ON 即完备——XPROTOCOL_ON=0 时
 * XProtocol_config.h 开关表整块跳过、XCAN_ON 未定义按 0 求值，整栈消失。
 *
 * 放置说明（v2 定案）：本文件居 Src/XCore/XProtocol/ 与 XCan_config.h 同层，
 * **不放** Src/Industry/CanOpen/——Industry 叶子目录不在 XinYueCore/主库 TU
 * 的 add_subdirectory 快照 include 集内（根 CMakeLists.txt:634-641 快照语义
 * 实证注释；XCore 由 FIND_INCLUDE_DIR 自动采集叶子目录，Src/XCore/CMakeLists.txt:16），
 * 裸名 include 必 C1083。
 *
 * 命令行 -DXCANOPEN_ON=0 / -DXCANOPEN_SDO_ON=0 仍可覆盖（命令行宏先于一切头）。
 */

#ifndef XCANOPEN_CONFIG_H
#define XCANOPEN_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

/* 引入全局配置与上游派生因子（显式包含，保证本头被单独引用时四因可见，
 * XIndustry_config.h 显式包含上游做派生的同款纪律） */
#include "CXinYueConfig.h"
#include "XCan_config.h"

#ifndef XCANOPEN_ON
#define XCANOPEN_ON (XPROTOCOL_ON && XCAN_ON && XCAN_DEVICE_ON && XCAN_FRAME_ON)
#endif

#if XCANOPEN_ON

/* ========================================================================== */
/*                        子域开关（三行式，缺省全开）                        */
/* ========================================================================== */

/** @brief SDO 异步客户端（XCanOpenSdoClient / XCanOpenSdoReply）：
 *         expedited 读写 + 超时重试 + AbandonReply；分段/块传输二期预留。 */
#ifndef XCANOPEN_SDO_ON
#define XCANOPEN_SDO_ON 1
#endif

/** @brief PDO 收发映射（addRpdo/addTpdo/writeTpdo/rpdoValueU32）与
 *         经 SDO 的从站 PDO 配置（configurePdoViaSdo，考察报告3 §3.5 协议序）。 */
#ifndef XCANOPEN_PDO_ON
#define XCANOPEN_PDO_ON 1
#endif

/** @brief 心跳消费（节点状态表 + 超时沿 + boot-up 重武装）。 */
#ifndef XCANOPEN_HEARTBEAT_ON
#define XCANOPEN_HEARTBEAT_ON 1
#endif

/** @brief NMT 网络管理（sendNmt：启动/停止/预操作/复位节点/复位通信）。 */
#ifndef XCANOPEN_NMT_ON
#define XCANOPEN_NMT_ON 1
#endif

/** @brief EMCY 紧急报文消费（emcyReceived 信号：错误码 + 错误寄存器）。 */
#ifndef XCANOPEN_EMCY_ON
#define XCANOPEN_EMCY_ON 1
#endif

/** @brief SYNC 生产（setSyncProduction 周期同步帧 + 计数器回绕）。 */
#ifndef XCANOPEN_SYNC_ON
#define XCANOPEN_SYNC_ON 1
#endif

#endif /* XCANOPEN_ON */

#ifdef __cplusplus
}
#endif

#endif /* XCANOPEN_CONFIG_H */
