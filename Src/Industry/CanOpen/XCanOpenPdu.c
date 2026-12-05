/**
 * @file XCanOpenPdu.c
 * @brief CANopen 报文编解码纯函数实现。
 * @details [XProtocol/XCanOpen] 全部 build/parse 为纯函数：栈数组进出，
 *          **先整组校验再写输出**（任一参数非法返回 false 且不碰输出缓冲，
 *          XModbusPdu.c:658-701 encodeData 同款口径）；小端拆装集中走本文件
 *          顶部原语（readU16/writeU16/readU32/writeU32），协议函数内部不出现
 *          手工移位拼装。SDO 帧负载恒 8 字节（byte4~7 无数据补零）；NMT/SYNC
 *          按各自 DLC 输出。命令字组装口径：枚举（XCanOpenSdoCcs/Scs）=协议
 *          命令规范编码值（ccs/scs，0x01/0x02/0x04），**完整 byte0 = ccs<<5
 *          组合位**——两者不可混用（0x40 是 ccs=2 的移位命令字，不是枚举值）。
 */

#include "XCanOpen_config.h"
#if XPROTOCOL_ON
#if XCAN_ON
#if XCANOPEN_ON

#include "XCanOpenPdu.h"

/******************************************************************************************
 * 内部常量（完整命令字 = ccs/scs 编码值移位组合；单一定义点防散落字面量）
 ******************************************************************************************/

#define XCANOPEN_SDO_CMD_READ_REQ    0x40u /* ccs=2（上传发起请求，无大小指示） */
#define XCANOPEN_SDO_CMD_WRITE_RSP   0x60u /* scs=1，e=1 s=1（下载触发应答） */
#define XCANOPEN_SDO_CMD_ABORT       0x80u /* ccs/scs=4（传输中止） */
#define XCANOPEN_SDO_CMD_SEG_REQ     0x41u /* scs=2，e=0 s=1（分段上传发起，一期 fail-closed） */
#define XCANOPEN_SDO_E_S_BITS        0x03u /* e=1（bit1）+ s=1（bit0）组合位 */

/******************************************************************************************
 * 小端字段原语（字节序集中一处）
 ******************************************************************************************/

uint16_t XCanOpenPdu_readU16(const uint8_t* data)
{
    if (!data) return 0u;
    return (uint16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

void XCanOpenPdu_writeU16(uint8_t* data, uint16_t value)
{
    if (!data) return;
    data[0] = (uint8_t)(value & 0xFFu);
    data[1] = (uint8_t)((value >> 8) & 0xFFu);
}

uint32_t XCanOpenPdu_readU32(const uint8_t* data)
{
    if (!data) return 0u;
    return (uint32_t)data[0]
         | ((uint32_t)data[1] << 8)
         | ((uint32_t)data[2] << 16)
         | ((uint32_t)data[3] << 24);
}

void XCanOpenPdu_writeU32(uint8_t* data, uint32_t value)
{
    if (!data) return;
    data[0] = (uint8_t)(value & 0xFFu);
    data[1] = (uint8_t)((value >> 8) & 0xFFu);
    data[2] = (uint8_t)((value >> 16) & 0xFFu);
    data[3] = (uint8_t)((value >> 24) & 0xFFu);
}

int32_t XCanOpenPdu_readI32(const uint8_t* data)
{
    return (int32_t)XCanOpenPdu_readU32(data);
}

void XCanOpenPdu_writeI32(uint8_t* data, int32_t value)
{
    XCanOpenPdu_writeU32(data, (uint32_t)value);
}

/******************************************************************************************
 * 报文构造/解析（NMT/SYNC/EMCY/心跳）
 ******************************************************************************************/

bool XCanOpenPdu_buildNmt(uint8_t out[8], uint8_t* dlc, XCanOpenNmtCmd cmd, uint8_t nodeId)
{
    /* 先整组校验（含 nodeId≤127，0=广播合法），通过后才写输出。 */
    if (!out || !dlc) return false;
    if (nodeId > XCANOPEN_NODE_ID_MAX) return false;

    out[0] = (uint8_t)cmd;
    out[1] = nodeId;
    *dlc = 2u;
    return true;
}

bool XCanOpenPdu_buildSync(uint8_t out[8], uint8_t* dlc, uint8_t counter)
{
    if (!out || !dlc) return false;

    if (counter == 0u) {
        *dlc = 0u; /* 无计数器：空 SYNC 帧（CiA301 缺省形态） */
    } else {
        out[0] = counter;
        *dlc = 1u;
    }
    return true;
}

bool XCanOpenPdu_parseEmcy(const uint8_t data[8], uint8_t dlc, uint16_t* errorCode,
                           uint8_t* errorRegister, const uint8_t** manufacturer5)
{
    if (!data || !errorCode || !errorRegister) return false;
    if (dlc < 3u) return false;

    *errorCode = XCanOpenPdu_readU16(data);
    *errorRegister = data[2];
    /* 厂商附加域为可选借用输出：整 8 字节帧才有 5 字节厂商域；调用方传 NULL 跳过 */
    if (manufacturer5) {
        if (dlc >= 8u) {
            *manufacturer5 = &data[3];
        } else {
            *manufacturer5 = NULL;
        }
    }
    return true;
}

bool XCanOpenPdu_parseHeartbeat(const uint8_t data[8], uint8_t dlc, XCanOpenNmtState* state)
{
    if (!data || !state) return false;
    if (dlc < 1u) return false;

    *state = (XCanOpenNmtState)data[0];
    return true;
}

/******************************************************************************************
 * SDO expedited（一期；segmented/block 二期预留）
 ******************************************************************************************/

bool XCanOpenPdu_buildSdoReadRequest(uint8_t out[8], uint16_t index, uint8_t subIndex)
{
    int i;
    if (!out) return false;

    out[0] = XCANOPEN_SDO_CMD_READ_REQ; /* 0x40：ccs=2，无大小指示 */
    XCanOpenPdu_writeU16(&out[1], index);
    out[3] = subIndex;
    for (i = 4; i < (int)XCANOPEN_SDO_FRAME_DLC; ++i) out[i] = 0u;
    return true;
}

bool XCanOpenPdu_parseSdoReadResponse(const uint8_t data[8], uint8_t dlc, uint16_t* index,
                                      uint8_t* subIndex, uint8_t outData[4], uint8_t* dataLen,
                                      bool* isSegmented)
{
    uint8_t scs;
    uint8_t expedited;
    uint8_t nnn;
    uint8_t len;
    int i;

    /* 先整组校验（参数 + DLC + 命令字族），通过后才开始写输出 */
    if (!data || !index || !subIndex || !outData || !dataLen || !isSegmented) return false;
    if (dlc < XCANOPEN_SDO_FRAME_DLC) return false;

    scs = (uint8_t)(data[0] >> 5);
    if (scs != (uint8_t)XCanOpenSdoScs_InitiateUploadResponse) return false;

    expedited = (uint8_t)((data[0] >> 1) & 1u);
    if (expedited == 0u && data[0] != XCANOPEN_SDO_CMD_SEG_REQ) {
        /* e=0 且 s=0（0x40：无大小指示的分段上传发起，CiA301 合法应答）：
         * 一期不支持分段，与 0x41 一并 fail-closed 拒绝（行为不变，仅订正
         * 注释——原「0x40 是请求命令字」说法不准确，2026-12-04 复核） */
        return false;
    }

    *index = XCanOpenPdu_readU16(&data[1]);
    *subIndex = data[3];

    if (expedited == 0u) {
        /* 0x41 分段上传发起：byte4~7 为总长（一期 fail-closed，不拆数据） */
        *isSegmented = true;
        *dataLen = 0u;
        return true;
    }

    /* expedited：0x43/0x47/0x4B/0x4F 族（nnn=4-len；数据靠左小端） */
    *isSegmented = false;
    nnn = (uint8_t)((data[0] >> 2) & 7u);
    if (nnn > 3u) return false; /* 保留 nnn 值防御 */
    len = (uint8_t)(4u - nnn);
    for (i = 0; i < (int)len; ++i) outData[i] = data[4 + i];
    *dataLen = len;
    return true;
}

bool XCanOpenPdu_buildSdoWriteRequest(uint8_t out[8], uint16_t index, uint8_t subIndex,
                                      const uint8_t* data, uint8_t dataLen)
{
    uint8_t cmd;
    int i;

    /* 先整组校验（dataLen 1..4 越界返回 false 且不改 out） */
    if (!out || !data) return false;
    if (dataLen < 1u || dataLen > 4u) return false;

    /* 0x23/0x27/0x2B/0x2F：ccs=1（下载发起）+ e=1 s=1 + nnn=4-len */
    cmd = (uint8_t)((uint8_t)((uint8_t)XCanOpenSdoCcs_InitiateDownload << 5)
                    | (uint8_t)((uint8_t)(4u - dataLen) << 2)
                    | XCANOPEN_SDO_E_S_BITS);
    out[0] = cmd;
    XCanOpenPdu_writeU16(&out[1], index);
    out[3] = subIndex;
    for (i = 0; i < (int)dataLen; ++i) out[4 + i] = data[i]; /* 小端靠左原样字节 */
    for (i = (int)(4u + dataLen); i < (int)XCANOPEN_SDO_FRAME_DLC; ++i) out[i] = 0u;
    return true;
}

bool XCanOpenPdu_parseSdoWriteResponse(const uint8_t data[8], uint8_t dlc, uint16_t* index,
                                       uint8_t* subIndex)
{
    if (!data || !index || !subIndex) return false;
    if (dlc < XCANOPEN_SDO_FRAME_DLC) return false;
    if (data[0] != XCANOPEN_SDO_CMD_WRITE_RSP) return false; /* 写应答恒 0x60 */

    *index = XCanOpenPdu_readU16(&data[1]);
    *subIndex = data[3];
    return true;
}

bool XCanOpenPdu_buildSdoAbort(uint8_t out[8], uint16_t index, uint8_t subIndex, uint32_t code)
{
    if (!out) return false;

    out[0] = XCANOPEN_SDO_CMD_ABORT; /* 0x80：ccs/scs=4（传输中止） */
    XCanOpenPdu_writeU16(&out[1], index);
    out[3] = subIndex;
    XCanOpenPdu_writeU32(&out[4], code); /* 终止码小端 */
    return true;
}

bool XCanOpenPdu_parseSdoAbort(const uint8_t data[8], uint8_t dlc, uint16_t* index,
                               uint8_t* subIndex, uint32_t* code)
{
    if (!data || !index || !subIndex || !code) return false;
    if (dlc < XCANOPEN_SDO_FRAME_DLC) return false;
    if (data[0] != XCANOPEN_SDO_CMD_ABORT) return false;

    *index = XCanOpenPdu_readU16(&data[1]);
    *subIndex = data[3];
    *code = XCanOpenPdu_readU32(&data[4]);
    return true;
}

/******************************************************************************************
 * abort 文案表（文本映射，无协议逻辑；与 XCanOpenAbortCode 全表逐条对应）
 ******************************************************************************************/

const char* XCanOpenPdu_abortText(uint32_t code)
{
    switch (code) {
    case XCanOpenAbortCode_ToggleNotAlternated:       return "触发位未交替";
    case XCanOpenAbortCode_SdoTimeout:                return "SDO 超时";
    case XCanOpenAbortCode_InvalidClientCommand:      return "无效的客户端命令字";
    case XCanOpenAbortCode_InvalidAccess:             return "不支持的访问方式";
    case XCanOpenAbortCode_ObjectNotExist:            return "对象不存在";
    case XCanOpenAbortCode_NotPdoMappable:            return "对象不可 PDO 映射";
    case XCanOpenAbortCode_MapLengthExceeded:         return "PDO 映射长度超限";
    case XCanOpenAbortCode_GeneralParamIncompat:      return "一般参数不兼容";
    case XCanOpenAbortCode_GeneralInternalIncompat:   return "一般内部不兼容";
    case XCanOpenAbortCode_HardwareError:             return "访问导致硬件错误";
    case XCanOpenAbortCode_TypeMismatch:              return "对象类型不匹配";
    case XCanOpenAbortCode_TooHigh:                   return "值超出上限";
    case XCanOpenAbortCode_TooLow:                    return "值低于下限";
    case XCanOpenAbortCode_MaxLessThanMin:            return "上限小于下限";
    case XCanOpenAbortCode_ResourceUnavailable:       return "资源不可用";
    case XCanOpenAbortCode_SubIndexNotExist:          return "子索引不存在";
    case XCanOpenAbortCode_ValueRangeExceeded:        return "值范围超限";
    case XCanOpenAbortCode_ValueTooHigh:              return "写入值超上限";
    case XCanOpenAbortCode_ValueTooLow:               return "写入值低于下限";
    case XCanOpenAbortCode_MaxLessThanMinValue:       return "上限小于下限（值域）";
    case XCanOpenAbortCode_GeneralError:              return "一般错误";
    case XCanOpenAbortCode_CannotStore:               return "数据无法保存";
    case XCanOpenAbortCode_DevStateBlocked:           return "设备状态拒绝该对象访问";
    case XCanOpenAbortCode_NoObjectMapExists:         return "对象映射不存在";
    case XCanOpenAbortCode_NoDataAvailable:           return "无数据可用";
    default:                                          return "未知 SDO abort 码";
    }
}

/******************************************************************************************
 * COB-ID 归类（预定义连接集段匹配 + 节点号反解）
 ******************************************************************************************/

XCanOpenCobKind XCanOpenPdu_classifyCob(uint16_t cobId, uint8_t* nodeIdOut)
{
    uint16_t rel;
    uint16_t off;
    uint8_t node = 0u;
    XCanOpenCobKind kind = XCanOpenCobKind_Unknown;

    /* 单值段（无节点号，反解写 0） */
    if (cobId == XCANOPEN_COB_NMT) {
        kind = XCanOpenCobKind_Nmt;
    }
    if (cobId == XCANOPEN_COB_SYNC) {
        kind = XCanOpenCobKind_Sync;
    }
    if (cobId == XCANOPEN_COB_TIME) {
        kind = XCanOpenCobKind_Time;
    }
    /* EMCY：0x081..0x0FF（0x080 本身是 SYNC，不在 EMCY 段） */
    if (cobId > XCANOPEN_COB_EMCY_BASE
        && cobId <= (uint16_t)(XCANOPEN_COB_EMCY_BASE + XCANOPEN_NODE_ID_MAX)) {
        kind = XCanOpenCobKind_Emcy;
        node = (uint8_t)(cobId - XCANOPEN_COB_EMCY_BASE);
    }
    /* TPDO1~4：基 0x180/0x280/0x380/0x480，段内偏移（低 8 位）1..127 才是合法
     * 节点号；段基址 0 号与段间空洞一律 Unknown。各段合法位与 RPDO 段互斥
     * （0x180 与 0x200 同余 mod 0x100，同偏移地址差恒 0x80 非整段，不可能
     * 同落两段合法位）。 */
    if (cobId >= XCANOPEN_COB_TPDO1_BASE
        && cobId < (uint16_t)(XCANOPEN_COB_TPDO1_BASE + 0x400u)) {
        rel = (uint16_t)(cobId - XCANOPEN_COB_TPDO1_BASE);
        off = (uint16_t)(rel & 0xFFu);
        if (off >= XCANOPEN_NODE_ID_MIN && off <= XCANOPEN_NODE_ID_MAX) {
            kind = XCanOpenCobKind_Tpdo;
            node = (uint8_t)off;
        }
    }
    /* RPDO1~4：基 0x200/0x300/0x400/0x500，段内偏移 1..127。 */
    if (cobId >= XCANOPEN_COB_RPDO1_BASE
        && cobId < (uint16_t)(XCANOPEN_COB_RPDO1_BASE + 0x400u)) {
        rel = (uint16_t)(cobId - XCANOPEN_COB_RPDO1_BASE);
        off = (uint16_t)(rel & 0xFFu);
        if (off >= XCANOPEN_NODE_ID_MIN && off <= XCANOPEN_NODE_ID_MAX) {
            kind = XCanOpenCobKind_Rpdo;
            node = (uint8_t)off;
        }
    }
    /* SDO 应答：0x581..0x5FF（0x580 基址 0 号非法） */
    if (cobId > XCANOPEN_COB_SDO_TX_BASE
        && cobId <= (uint16_t)(XCANOPEN_COB_SDO_TX_BASE + XCANOPEN_NODE_ID_MAX)) {
        kind = XCanOpenCobKind_SdoTx;
        node = (uint8_t)(cobId - XCANOPEN_COB_SDO_TX_BASE);
    }
    /* SDO 请求：0x601..0x67F */
    if (cobId > XCANOPEN_COB_SDO_RX_BASE
        && cobId <= (uint16_t)(XCANOPEN_COB_SDO_RX_BASE + XCANOPEN_NODE_ID_MAX)) {
        kind = XCanOpenCobKind_SdoRx;
        node = (uint8_t)(cobId - XCANOPEN_COB_SDO_RX_BASE);
    }
    /* 心跳/启动：0x701..0x77F */
    if (cobId > XCANOPEN_COB_HB_BASE
        && cobId <= (uint16_t)(XCANOPEN_COB_HB_BASE + XCANOPEN_NODE_ID_MAX)) {
        kind = XCanOpenCobKind_Heartbeat;
        node = (uint8_t)(cobId - XCANOPEN_COB_HB_BASE);
    }

    if (nodeIdOut) *nodeIdOut = node;
    return kind;
}

#endif /* XCANOPEN_ON */
#endif /* XCAN_ON */
#endif /* XPROTOCOL_ON */
