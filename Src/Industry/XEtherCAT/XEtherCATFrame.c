/**
 * @file       XEtherCATFrame.c
 * @brief      EtherCAT 二层帧组装/解析实现。
 */
#include "XEtherCATFrame.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON

#include <string.h>

/* ==================== 组装 ==================== */

bool XEtherCATFrameBuilder_init(XEtherCATFrameBuilder* builder, uint8_t* buf, uint32_t cap,
                            const uint8_t* dstMac, const uint8_t* srcMac)
{
    static const uint8_t broadcast[6] = XETHERCAT_BROADCAST_MAC;

    if (!builder || !buf || cap < XETHERCAT_ETH_HEADER_LEN + XETHERCAT_FRAME_HEADER_LEN)
        return false;
    memset(builder, 0, sizeof(*builder));
    builder->m_buf = buf;
    builder->m_cap = cap;
    builder->m_len = XETHERCAT_ETH_HEADER_LEN + XETHERCAT_FRAME_HEADER_LEN;
    builder->m_payloadLen = 0u;
    builder->m_lastDLengthAt = 0u;
    builder->m_count = 0u;

    memset(buf, 0, XETHERCAT_ETH_HEADER_LEN + XETHERCAT_FRAME_HEADER_LEN);
    if (dstMac)
        memcpy(buf, dstMac, 6u);
    else
        memcpy(buf, broadcast, 6u);
    if (srcMac)
        memcpy(buf + 6u, srcMac, 6u);
    /* EtherType（大端！）：以太网头的协议号在**线上是大端**（0x88A4 →
     * 字节 88 A4），EtherCAT 数据报内部字段才是小端。原先按小端写出 ⇒
     * 线上字节 a4 88 = 0xA488——进程内（虚拟网段/软件 ESC 同款小端读）
     * 自洽、回归全绿，一到真内核/NIC（AF_PACKET 按 0x88A4 收帧）协议号
     * 就对不上。XDeviceEth AF_PACKET 真内核 L2 复验 2026-12-16 实抓。 */
    buf[12] = (uint8_t)(((uint32_t)XETHERCAT_ETHERTYPE >> 8) & 0xFFu);
    buf[13] = (uint8_t)((uint32_t)XETHERCAT_ETHERTYPE & 0xFFu);
    /* 空 EtherCAT 帧头：长度 0，类型 1（bit12-15） */
    XEtherCAT_writeU16(buf + XETHERCAT_ETH_HEADER_LEN,
                   (uint16_t)(XETHERCAT_FRAME_TYPE_ETHERCAT & 0xF000u));
    return true;
}

bool XEtherCATFrameBuilder_addDatagram(XEtherCATFrameBuilder* builder, uint8_t command,
                                   uint8_t index, uint16_t adp, uint16_t ado,
                                   const uint8_t* data, uint16_t dataLen,
                                   uint32_t* outDataOffset)
{
    uint32_t start;
    uint32_t need;
    uint8_t* p;

    if (!builder || !builder->m_buf || dataLen > XETHERCAT_DATAGRAM_LEN_MASK)
        return false;
    /* 只读命令的数据区由组装器清零，允许 data == NULL；写命令必须给数据。 */
    if (dataLen > 0u && !data &&
        command != (uint8_t)XEtherCATCommand_APRD &&
        command != (uint8_t)XEtherCATCommand_FPRD &&
        command != (uint8_t)XEtherCATCommand_BRD &&
        command != (uint8_t)XEtherCATCommand_LRD)
        return false;

    /* 前一数据报的 dlength 置 "后续还有" 标志 */
    if (builder->m_count > 0u) {
        if (builder->m_lastDLengthAt + 2u > builder->m_cap)
            return false;
        p = builder->m_buf + builder->m_lastDLengthAt;
        XEtherCAT_writeU16(p, (uint16_t)(XEtherCAT_readU16(p) | XETHERCAT_DATAGRAM_FOLLOWS));
    }

    start = XETHERCAT_ETH_HEADER_LEN + XETHERCAT_FRAME_HEADER_LEN + builder->m_payloadLen;
    need = start + XETHERCAT_DATAGRAM_HEADER_LEN + (uint32_t)dataLen + XETHERCAT_WKC_LEN;
    if (need > builder->m_cap)
        return false;

    p = builder->m_buf + start;
    memset(p, 0, XETHERCAT_DATAGRAM_HEADER_LEN + (uint32_t)dataLen + XETHERCAT_WKC_LEN);
    p[0] = command;
    p[1] = index;
    /* ADP / ADO 都是小端 */
    XEtherCAT_writeU16(p + 2u, adp);
    XEtherCAT_writeU16(p + 4u, ado);
    XEtherCAT_writeU16(p + 6u, dataLen);
    XEtherCAT_writeU16(p + 8u, 0u); /* interrupt */
    if (dataLen > 0u) {
        /* 只读命令的数据区必须清零（DMA/线上残留会让从站看到垃圾） */
        if (command == (uint8_t)XEtherCATCommand_APRD ||
            command == (uint8_t)XEtherCATCommand_FPRD ||
            command == (uint8_t)XEtherCATCommand_BRD ||
            command == (uint8_t)XEtherCATCommand_LRD) {
            memset(p + XETHERCAT_DATAGRAM_HEADER_LEN, 0, dataLen);
        } else {
            memcpy(p + XETHERCAT_DATAGRAM_HEADER_LEN, data, dataLen);
        }
    }
    if (outDataOffset)
        *outDataOffset = start + XETHERCAT_DATAGRAM_HEADER_LEN;

    builder->m_lastDLengthAt = start + 6u;
    builder->m_payloadLen = (uint16_t)(builder->m_payloadLen +
                                       XETHERCAT_DATAGRAM_HEADER_LEN +
                                       (uint32_t)dataLen + XETHERCAT_WKC_LEN);
    builder->m_len = XETHERCAT_ETH_HEADER_LEN + XETHERCAT_FRAME_HEADER_LEN +
                     (uint32_t)builder->m_payloadLen;
    if (builder->m_count < 0xFFu)
        ++builder->m_count;

    /* 回填帧头：长度 11 位 + 类型 4 位 */
    p = builder->m_buf + XETHERCAT_ETH_HEADER_LEN;
    XEtherCAT_writeU16(p, (uint16_t)((builder->m_payloadLen & XETHERCAT_DATAGRAM_LEN_MASK) |
                                 XETHERCAT_FRAME_TYPE_ETHERCAT));
    return true;
}

bool XEtherCATFrameBuilder_finish(XEtherCATFrameBuilder* builder, uint32_t* outLen)
{
    if (!builder || builder->m_count == 0u)
        return false;
    if (outLen)
        *outLen = builder->m_len;
    return true;
}

/* ==================== 解析 ==================== */

bool XEtherCATFrameParser_init(XEtherCATFrameParser* parser, const uint8_t* frame, uint32_t len)
{
    uint16_t header;
    uint16_t payload;

    if (!parser)
        return false;
    memset(parser, 0, sizeof(*parser));
    if (!frame || len < XETHERCAT_ETH_HEADER_LEN + XETHERCAT_FRAME_HEADER_LEN)
        return false;
    if (((uint16_t)((uint16_t)frame[12] << 8) | (uint16_t)frame[13]) !=
        (uint16_t)XETHERCAT_ETHERTYPE) /* EtherType 大端（见 builder 注释） */
        return false;
    header = XEtherCAT_readU16(frame + XETHERCAT_ETH_HEADER_LEN);
    if ((header & 0xF000u) != (XETHERCAT_FRAME_TYPE_ETHERCAT & 0xF000u))
        return false;
    payload = (uint16_t)(header & XETHERCAT_DATAGRAM_LEN_MASK);
    if ((uint32_t)XETHERCAT_ETH_HEADER_LEN + XETHERCAT_FRAME_HEADER_LEN + (uint32_t)payload > len)
        return false;

    parser->m_buf = frame;
    parser->m_len = len;
    parser->m_offset = XETHERCAT_ETH_HEADER_LEN + XETHERCAT_FRAME_HEADER_LEN;
    parser->m_end = XETHERCAT_ETH_HEADER_LEN + XETHERCAT_FRAME_HEADER_LEN + (uint32_t)payload;
    return true;
}

bool XEtherCATFrameParser_next(XEtherCATFrameParser* parser, XEtherCATDatagram* out)
{
    const uint8_t* p;
    uint16_t dlength;
    uint16_t dataLen;
    uint32_t start;
    uint32_t wkcPos;

    if (!parser || !out || !parser->m_buf)
        return false;
    start = parser->m_offset;
    if (start + XETHERCAT_DATAGRAM_HEADER_LEN + XETHERCAT_WKC_LEN > parser->m_end)
        return false;

    p = parser->m_buf + start;
    dlength = XEtherCAT_readU16(p + 6u);
    dataLen = (uint16_t)(dlength & XETHERCAT_DATAGRAM_LEN_MASK);
    wkcPos = start + XETHERCAT_DATAGRAM_HEADER_LEN + (uint32_t)dataLen;
    if (wkcPos + XETHERCAT_WKC_LEN > parser->m_end)
        return false;

    memset(out, 0, sizeof(*out));
    out->m_command = p[0];
    out->m_index = p[1];
    out->m_adp = XEtherCAT_readU16(p + 2u);
    out->m_ado = XEtherCAT_readU16(p + 4u);
    out->m_dataLen = dataLen;
    out->m_interrupt = XEtherCAT_readU16(p + 8u);
    out->m_data = p + XETHERCAT_DATAGRAM_HEADER_LEN;
    out->m_wkc = XEtherCAT_readU16(parser->m_buf + wkcPos);

    if ((dlength & XETHERCAT_DATAGRAM_FOLLOWS) != 0u)
        parser->m_offset = wkcPos + XETHERCAT_WKC_LEN;
    else
        parser->m_offset = parser->m_end; /* 最后一个数据报；忽略尾部填充 */
    return true;
}

bool XEtherCATFrameParser_find(const uint8_t* frame, uint32_t len, uint8_t command,
                           uint8_t index, XEtherCATDatagram* out)
{
    XEtherCATFrameParser parser;
    XEtherCATDatagram dg;

    if (!out || !XEtherCATFrameParser_init(&parser, frame, len))
        return false;
    while (XEtherCATFrameParser_next(&parser, &dg)) {
        if (dg.m_command == command && dg.m_index == index) {
            *out = dg;
            return true;
        }
    }
    return false;
}

/* ==================== 小工具 ==================== */

bool XEtherCATFrame_isEtherCAT(const uint8_t* frame, uint32_t len)
{
    XEtherCATFrameParser parser;
    return XEtherCATFrameParser_init(&parser, frame, len);
}

uint16_t XEtherCATFrame_payloadLength(const uint8_t* frame, uint32_t len)
{
    if (!frame || len < XETHERCAT_ETH_HEADER_LEN + XETHERCAT_FRAME_HEADER_LEN)
        return 0u;
    if (((uint16_t)((uint16_t)frame[12] << 8) | (uint16_t)frame[13]) !=
        (uint16_t)XETHERCAT_ETHERTYPE) /* EtherType 大端（见 builder 注释） */
        return 0u;
    return (uint16_t)(XEtherCAT_readU16(frame + XETHERCAT_ETH_HEADER_LEN) &
                      XETHERCAT_DATAGRAM_LEN_MASK);
}

const uint8_t* XEtherCATFrame_dstMac(const uint8_t* frame, uint32_t len)
{
    if (!frame || len < XETHERCAT_ETH_HEADER_LEN)
        return NULL;
    return frame;
}

const uint8_t* XEtherCATFrame_srcMac(const uint8_t* frame, uint32_t len)
{
    if (!frame || len < XETHERCAT_ETH_HEADER_LEN)
        return NULL;
    return frame + 6u;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON */
