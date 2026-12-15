/**
 * @file       XEtherCATDiag.h
 * @brief      EtherCAT 运行期诊断：AL 状态码文本与从站错误计数器解码。
 * @details    本文件只做纯数据转换（不碰主站状态、不发帧）：
 *              - XEtherCAT_alStatusText：AL 状态码 → 可读文本（逐条照 SOEM
 *                ec_print.c 的 ec_ALstatuscode2string 表；未知码给「未知状态码」）；
 *              - XEtherCAT_decodeErrorCounters：0x0300~0x0313 的 20 字节原始
 *                读数 → XEtherCATErrorCounters（纯函数，不依赖主站）。
 *
 *             [错误计数器寄存器布局]（Beckhoff Section I §14 Table 56 /
 *             ET1100；SOEM ec_type.h 409~414 行同名常量）：
 *               - 0x0300 + 2p：端口 p 的无效帧计数（低字节；高字节是 RX 错误）
 *               - 0x0301 + 2p：端口 p 的接收错误计数（高字节）
 *               - 0x0308 + p ：端口 p 的转发接收错误计数
 *               - 0x030C     ：ECAT 处理单元错误计数
 *               - 0x030D     ：PDI 错误计数
 *               - 0x030E:0x030F：PDI 错误码（u16，小端）
 *               - 0x0310 + p ：端口 p 的丢失链路计数
 *             计数器各自独立、到 0xFF 饱和不回绕；写任意值清对应计数器
 *             （虚拟从站按「写覆盖范围清零」实现）。
 */
#ifndef XETHERCAT_DIAG_H
#define XETHERCAT_DIAG_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATTypes.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_DIAG_ON

/**
 * @brief 一台从站的错误计数器快照（0x0300~0x0313）。
 * @note  端口 0~3 分别对应 ESC 的四个物理端口；本实现只按寄存器布局解码，
 *        不解释端口与拓扑的对应关系。
 */
typedef struct XEtherCATErrorCounters {
    uint8_t  m_invalidFrames[4];  /**< 0x0300+2p：端口 p 的无效帧计数。 */
    uint8_t  m_rxError[4];        /**< 0x0301+2p：端口 p 的接收错误计数。 */
    uint8_t  m_fwdRxError[4];     /**< 0x0308+p：端口 p 的转发接收错误计数。 */
    uint8_t  m_ecatError;         /**< 0x030C：ECAT 处理单元错误计数。 */
    uint8_t  m_pdiError;          /**< 0x030D：PDI 错误计数。 */
    uint16_t m_pdiErrorCode;      /**< 0x030E:0x030F：PDI 错误码（小端 u16）。 */
    uint8_t  m_lostLink[4];       /**< 0x0310+p：端口 p 的丢失链路计数。 */
} XEtherCATErrorCounters;

/**
 * @brief 把 AL 状态码翻成可读文本（照 SOEM ec_ALstatuscode2string）。
 * @param code AL Status Code（0x0134 读回的 16 位值）。
 * @param buf 输出缓冲；不能为 NULL（cap 为 0 时原样返回）。
 * @param cap 缓冲容量（字节）。
 * @note  文本逐条搬自 SOEM（英文原文）；表里没有的码（含 0xFFFF）写
 *        「未知状态码 0x%04X」。
 */
void XEtherCAT_alStatusText(uint16_t code, char* buf, uint32_t cap);

/**
 * @brief 解码 0x0300~0x0313 的 20 字节原始读数为错误计数器快照（纯函数）。
 * @param raw 20 字节原始数据（0x0300 起按寄存器地址连续排布）。
 * @param out 输出；不能为 NULL。
 * @return 解码成功 true；参数非法 false（out 被清零）。
 */
bool XEtherCAT_decodeErrorCounters(const uint8_t raw[20], XEtherCATErrorCounters* out);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_DIAG_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_DIAG_H */
