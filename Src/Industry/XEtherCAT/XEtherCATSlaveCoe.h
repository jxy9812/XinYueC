/**
 * @file       XEtherCATSlaveCoe.h
 * @brief      EtherCAT 从站 CoE/SDO 服务器（SDO 上传/下载、分段、中止）。
 * @details    [2026-12-14] 协议栈核心把 SM0 收到的邮箱请求交给本模块，模块
 *             按 SOES esc_coe.c 的 SDO_upload / SDO_uploadsegment / SDO_download
 *             / SDO_downloadsegment 口径生成 SM1 应答（含邮箱头）。要点：
 *             - 上传 ≤4 字节走 expedited（命令 0x43/0x47/0x4B/0x4F），更大
 *               对象走普通响应；总长 + SDO 头放不进 SM1 时记分段状态，
 *               后续段请求按 SM1 容量分片（末段不足 7 字节用邮箱数据长度 10
 *               并把空字节数写进命令字 bit1~3）；
 *             - 下载发起帧可带首段；后续段请求数据长度 = 邮箱数据长度 − 3，
 *               正好 7 时按命令字 bit1~3 扣空字节；
 *             - 每个段请求的翻转位必须与上一段相反（首个段请求 0；实现照
 *               XEtherCATVirtualSlave 的口径：期望值初值 0x10），不符回
 *               0x05030000；
 *             - 新的上传/下载发起清掉残留分段状态；主站中止帧（命令 0x80）
 *               只清状态并记数，不回帧；
 *             - 对象不存在/子索引不存在/只读/只写按对象字典的中止码；
 *               声明总长与对象容量不符 0x06070010；未知服务/命令 0x05040001。
 *
 *             本模块不分配内存、不阻塞、不建线程；状态由协议栈核心持有。
 */
#ifndef XETHERCAT_SLAVE_COE_H
#define XETHERCAT_SLAVE_COE_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

#include "XEtherCATTypes.h"
#include "XEtherCATSlave_config.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

/**
 * @brief CoE/SDO 服务器实例（计数 + 在途分段状态）。
 * @note  同一时刻只允许一条分段传输在途（EtherCAT 邮箱通道天然串行）。
 */
typedef struct XEtherCATSlaveCoe {
    uint32_t m_sdoReads;       /**< 成功回应的上传发起请求数。 */
    uint32_t m_sdoWrites;      /**< 完成的下载请求数（分段在末段计）。 */
    uint32_t m_abortSent;      /**< 发出的 SDO 中止响应数。 */
    uint32_t m_segments;       /**< 成功处理的分段请求数（上传段 + 下载段）。 */
    uint32_t m_abortReceived;  /**< 收到的主站中止帧数。 */
    uint32_t m_lastAbortCode;  /**< 最近一次发出/收到的中止码（诊断）。 */
    uint16_t m_segIndex;       /**< 在途分段的对象索引。 */
    uint8_t  m_segSubIndex;    /**< 在途分段的子索引。 */
    uint8_t  m_segActive;      /**< 1 = 有在途分段传输。 */
    uint8_t  m_segIsUpload;    /**< 1 = 上传（从站→主站）。 */
    uint8_t  m_segToggle;      /**< 上一段的翻转位（初值 0x10，首个段请求应为 0）。 */
    uint8_t  m_reserved0[2];   /**< 对齐。 */
    uint32_t m_segTotal;       /**< 传输总字节数（上传：对象字节数；下载：声明总长）。 */
    uint32_t m_segDone;        /**< 已完成字节数。 */
    uint32_t m_segCapacity;    /**< 下载对象字节容量（累计上限）。 */
    const uint8_t* m_segRead;  /**< 上传：数据源（对象宿主）。 */
    uint8_t* m_segWrite;       /**< 下载：目标宿主（对象 m_data）。 */
} XEtherCATSlaveCoe;

/** @brief 初始化 CoE/SDO 服务器状态（清零全部计数与分段状态）。 */
void XEtherCATSlaveCoe_init(XEtherCATSlaveCoe* coe);

/**
 * @brief 处理一条邮箱请求（含 6 字节邮箱头）并生成应答（含邮箱头）。
 * @param slave 协议栈实例（提供对象字典 m_od 与 ESC 访问器）。
 * @param request 请求邮箱帧（SM0 窗口内容，含邮箱头）。
 * @param requestLen 请求帧字节数（= 6 + 邮箱头的长度字段）。
 * @param response 应答缓冲（由调用方清零；本函数只写前 responseLen 字节）。
 * @param responseCapacity SM1 窗口字节数（应答总长不得超过它）。
 * @param responseLen 输出应答字节数（= 6 + 应答邮箱头的长度字段）。
 * @return 生成应答 true；主站中止帧/参数非法/容量不足 false（无应答）。
 */
bool XEtherCATSlaveCoe_handleMailbox(XEtherCATSlave* slave, const uint8_t* request,
                                     uint32_t requestLen, uint8_t* response,
                                     uint32_t responseCapacity, uint32_t* responseLen);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_SLAVE_COE_H */
