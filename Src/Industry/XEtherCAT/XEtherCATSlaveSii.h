/**
 * @file       XEtherCATSlaveSii.h
 * @brief      EtherCAT 从站 SII（EEPROM）镜像生成器。
 * @details    [2026-12-14] 由身份四元组、邮箱配置（SM0/SM1 起始/长度）、PDO
 *             声明与型号字符串生成 128 字 SII 镜像（与 XEtherCATVirtualSlave
 *             的缺省镜像同布局，主站 S1 的 SII 引擎与解析工具
 *             XEtherCATSii_* 可直接消费）：
 *             - 字 0x08~0x0F：身份（每个 u32 拆两个小端字，低字在前）；
 *             - 字 0x18~0x1C：SM0 起始/长度、SM1 起始/长度、邮箱协议位；
 *             - 类别区 0x40 起：类别 10（字符串，1 条 = 型号）、
 *               类别 30（General 32 字占位）、结束标记 0xFFFF；
 *             - 全部小端字。
 *
 *             占位区里的少量可观测字段（本实现口径）：General 数据字节
 *             16..17 = RxPDO 索引、18 = 输出条目数、20..21 = TxPDO 索引、
 *             22 = 输入条目数；其余 0。真机 ESI 的 General 语义（群组/图片/
 *             名字索引等）由接入阶段再细化，主站解析不受影响。
 *
 *             纯函数、无状态、不分配内存：镜像由调用方的缓冲承载
 *             （XEtherCATSlaveSoftwareEsc 的 m_sii 或外部后端自己的存储）。
 */
#ifndef XETHERCAT_SLAVE_SII_H
#define XETHERCAT_SLAVE_SII_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

#include "XEtherCATTypes.h"
#include "XEtherCATSlave_config.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

/** @brief ZS-DIO 演示型号字符串（缺省镜像的类别 10 / OD 0x1008 同源）。 */
#define XETHERCAT_SLAVE_MODEL_DEFAULT "ZS-DIO-R-5A-8-ETHERCAT"

/**
 * @brief SII 镜像的生成参数（值语义，调用方栈上准备即可）。
 */
typedef struct XEtherCATSlaveSiiConfig {
    uint32_t    m_identity[4];      /**< 身份四元组（Vendor/Product/Revision/Serial）。 */
    uint16_t    m_mbxOutStart;      /**< 字 0x18：SM0（邮箱出）物理起始。 */
    uint16_t    m_mbxOutLen;        /**< 字 0x19：SM0 长度。 */
    uint16_t    m_mbxInStart;       /**< 字 0x1A：SM1（邮箱入）物理起始。 */
    uint16_t    m_mbxInLen;         /**< 字 0x1B：SM1 长度。 */
    uint16_t    m_mbxProtocol;      /**< 字 0x1C：邮箱协议位（bit2 = CoE）。 */
    uint16_t    m_rxPdoIndex;       /**< 输出 PDO 索引（占位区可观测字段）。 */
    uint8_t     m_rxPdoEntryCount;  /**< 输出映射条目数。 */
    uint16_t    m_txPdoIndex;       /**< 输入 PDO 索引。 */
    uint8_t     m_txPdoEntryCount;  /**< 输入映射条目数。 */
    uint8_t     m_reserved0[2];     /**< 对齐。 */
    const char* m_model;            /**< 型号字符串（类别 10 的 1 条字符串）；NULL = 失败。 */
} XEtherCATSlaveSiiConfig;

/**
 * @brief 生成 SII 镜像（整体写入 words，长度不足按 fail-closed 返回 false）。
 * @param config 生成参数；不能为 NULL，m_model 不能为 NULL。
 * @param words 镜像输出缓冲（覆盖写入）。
 * @param wordCount 缓冲字数（128 字口径；放不下类别区整段时失败）。
 * @return 成功 true；参数非法/容量不足 false（words 内容不保证）。
 * @note  布局见文件头。型号字符串超长导致类别区越出缓冲时同样失败
 *        （不静默截断——截断的 SII 会让主站身份/配置读出半截数据）。
 */
bool XEtherCATSlaveSii_buildImage(const XEtherCATSlaveSiiConfig* config,
                                  uint16_t* words, uint32_t wordCount);

/**
 * @brief 只刷新镜像里的身份固定区（字 0x08~0x0F），其余内容不动。
 * @param identity 四元组；NULL = 忽略。
 * @return 成功 true；words 放不下 8 个身份字 false。
 * @note  运行期改身份（XEtherCATSlave_setIdentity）走这个入口，
 *        不重建类别区（类别内容与身份无关）。
 */
bool XEtherCATSlaveSii_writeIdentity(const uint32_t identity[4],
                                     uint16_t* words, uint32_t wordCount);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_SLAVE_SII_H */
