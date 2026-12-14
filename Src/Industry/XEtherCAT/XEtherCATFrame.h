/**
 * @file       XEtherCATFrame.h
 * @brief      EtherCAT 二层帧的组装与解析（纯函数，不碰网络口）。
 * @details    帧布局（ETG.1000）：
 *
 *                Ethernet 头 14 字节（目的 MAC / 源 MAC / EtherType 0x88A4）
 *                EtherCAT 帧头 2 字节：长度 11 位 + 保留 1 位 + 类型 4 位
 *                数据报 1：命令 1 / 索引 1 / ADP 2 / ADO 2 / 数据长度 2 /
 *                          中断 2 / 数据 N / WKC 2
 *                数据报 2：…（数据长度 bit15 = 1 表示后面还有）
 *
 *             注意：**只有第一个数据报前面有 2 字节帧头**；后续数据报紧接
 *             前一个数据报的 WKC。长度字段 bit15 = "还有后续数据报"。
 *             这与 SOEM 的 ec_comt 视图一致（第一个 16 位字段是帧头，
 *             后续数据报的 16 位 "elength" 槽位实际是前一个 WKC）。
 *
 *             本文件只负责字节搬运；地址语义（自增/配置/逻辑）由调用方
 *             按 EtherCAT 命令决定。
 */
#ifndef XETHERCAT_FRAME_H
#define XETHERCAT_FRAME_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATTypes.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON

/**
 * @brief EtherCAT 帧组装器（定容，不分配内存）。
 */
typedef struct XEtherCATFrameBuilder {
    uint8_t* m_buf;            /**< 输出帧缓冲（借用）。 */
    uint32_t m_cap;            /**< 缓冲容量。 */
    uint32_t m_len;            /**< 已写入的帧总长（含 Ethernet 头）。 */
    uint16_t m_payloadLen;     /**< EtherCAT 数据报区长度（含各 WKC）。 */
    uint16_t m_lastDLengthAt;  /**< 上一个数据报 dlength 字段在帧内的偏移。 */
    uint8_t  m_count;          /**< 已添加的数据报数。 */
    uint8_t  m_reserved;       /**< 保留。 */
} XEtherCATFrameBuilder;

/**
 * @brief EtherCAT 帧解析器（只读视图，不拷贝数据）。
 */
typedef struct XEtherCATFrameParser {
    const uint8_t* m_buf;      /**< 输入帧（借用）。 */
    uint32_t m_len;            /**< 输入帧长度。 */
    uint32_t m_offset;         /**< 下一个数据报的起始偏移。 */
    uint32_t m_end;            /**< 数据报区结束偏移。 */
} XEtherCATFrameParser;

/* ==================== 组装 ==================== */

/**
 * @brief 初始化帧组装器并写入 Ethernet 头/空 EtherCAT 帧头。
 * @param builder 组装器；不能为 NULL。
 * @param buf 输出缓冲；不能为 NULL。
 * @param cap 缓冲容量；至少 XETHERCAT_ETH_HEADER_LEN + XETHERCAT_FRAME_HEADER_LEN。
 * @param dstMac 目的 MAC（6 字节）；NULL = 广播。
 * @param srcMac 源 MAC（6 字节）；NULL = 全 0。
 * @return 成功 true。
 */
bool XEtherCATFrameBuilder_init(XEtherCATFrameBuilder* builder, uint8_t* buf, uint32_t cap,
                            const uint8_t* dstMac, const uint8_t* srcMac);

/**
 * @brief 追加一个数据报。
 * @param builder 组装器。
 * @param command XEtherCATCommand。
 * @param index 数据报索引（调用方用于对回）。
 * @param adp 地址位置（站地址/自增位置/逻辑地址低 16 位）。
 * @param ado 地址偏移（寄存器偏移/逻辑地址高 16 位）。
 * @param data 数据；只读命令可为 NULL（会清零）。
 * @param dataLen 数据字节数（≤ 0x7FF）。
 * @param outDataOffset 输出该数据报数据在帧内的偏移；可为 NULL。
 * @return 成功 true；容量不足/参数非法 false。
 * @note 后追加的数据报会自动把前一个数据报的 dlength bit15 置 1。
 */
bool XEtherCATFrameBuilder_addDatagram(XEtherCATFrameBuilder* builder, uint8_t command,
                                   uint8_t index, uint16_t adp, uint16_t ado,
                                   const uint8_t* data, uint16_t dataLen,
                                   uint32_t* outDataOffset);

/**
 * @brief 结束组装并回填帧头长度。
 * @param builder 组装器。
 * @param outLen 输出帧总长；可为 NULL。
 * @return 至少有一个数据报时 true。
 */
bool XEtherCATFrameBuilder_finish(XEtherCATFrameBuilder* builder, uint32_t* outLen);

/* ==================== 解析 ==================== */

/**
 * @brief 初始化解析器（校验 Ethernet 头、EtherType 与帧头类型/长度）。
 * @param parser 解析器；不能为 NULL。
 * @param frame 接收帧；不能为 NULL。
 * @param len 帧长度。
 * @return 是合法 EtherCAT 帧 true。
 */
bool XEtherCATFrameParser_init(XEtherCATFrameParser* parser, const uint8_t* frame, uint32_t len);

/**
 * @brief 取下一个数据报。
 * @param parser 解析器。
 * @param out 输出数据报视图；不能为 NULL。
 * @return 还有数据报 true；结束/格式错误 false。
 */
bool XEtherCATFrameParser_next(XEtherCATFrameParser* parser, XEtherCATDatagram* out);

/**
 * @brief 在帧内按命令+索引查找数据报。
 * @param frame 帧。
 * @param len 帧长。
 * @param command 期望命令。
 * @param index 期望索引。
 * @param out 输出视图；不能为 NULL。
 * @return 找到 true。
 */
bool XEtherCATFrameParser_find(const uint8_t* frame, uint32_t len, uint8_t command,
                           uint8_t index, XEtherCATDatagram* out);

/* ==================== 小工具 ==================== */

/** @brief 判断帧是否为 EtherCAT（EtherType + 帧头类型）。 */
bool XEtherCATFrame_isEtherCAT(const uint8_t* frame, uint32_t len);

/** @brief 取帧内 EtherCAT 数据报区长度（帧头 11 位）。 */
uint16_t XEtherCATFrame_payloadLength(const uint8_t* frame, uint32_t len);

/** @brief 取帧的目的 MAC 指针（帧内借用）；非法帧返回 NULL。 */
const uint8_t* XEtherCATFrame_dstMac(const uint8_t* frame, uint32_t len);

/** @brief 取帧的源 MAC 指针（帧内借用）；非法帧返回 NULL。 */
const uint8_t* XEtherCATFrame_srcMac(const uint8_t* frame, uint32_t len);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_FRAME_H */
