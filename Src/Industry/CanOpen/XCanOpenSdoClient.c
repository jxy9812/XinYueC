/**
 * @file XCanOpenSdoClient.c
 * @brief SDO expedited 异步客户端实现。
 * @details [XProtocol/XCanOpen] 请求/帧注入/节拍/摘手全部落地：read/write
 *          按节点单飞 + 栈帧发送（COB=m_txBase+nodeId）+ 入在途表；
 *          processFrame 按 scs 精确分派（0x60 写应答 / 0x40 族读应答
 *          expedited 收口、0x41 分段发起 fail-closed abort、0x80 abort 走
 *          Pdu 全码表文案）；pump 时刻注入扫描在途表（首拍锚定 + 超时
 *          重发 + 耗尽 Timeout 终结出表）；abandonReply/inflightTake 摘手。
 *
 * @par 回合状态机四不变式（本文件实现口径）
 * ① **先摘引用再置错**：对 Reply 做终结操作前先把它的引用从在途表摘除
 *    （sdoClientFinish / processFrame 三处错误收口都摘手在先）；
 * ② **终态不复活**：Reply 已进三终态后任何迟到帧不得改其状态
 *    （XCanOpenSdoReply_setState 的终态兜底 + 摘手后不再触碰双层保证）；
 * ③ **出队即不回队，恰好一次终态**：Reply 从在途表移除后至多一次终结
 *    路径（Finished/Timeout/Aborted 任一）；
 * ④ **超时收口不留永挂**：pump 扫描表内全部在途，超时未耗尽重发、耗尽
 *    Timeout 终结+出表；析构对残余在途逐项 Timeout 收口。
 *
 * @par 时刻注入纪律（XPollScheduler 同款）
 * read/write 内不取系统时刻：m_startMs=0 表示「尚未锚定」，pump 首见该项
 * 以注入的 nowMs 锚定超时窗——测试假时钟由此可对拍（生产路径由 Master
 * pump 传入 XDateTime_currentMSecsSinceEpoch()）。
 */

#include "XCanOpen_config.h"
#if XPROTOCOL_ON
#if XCAN_ON
#if XCANOPEN_ON
#if XCANOPEN_SDO_ON

#include <string.h>
#include "XCanOpenSdoClient.h"
#include "XCanOpenSdoClient_Protected.h"
#include "XCanOpenPdu.h"
#include "XCanOpenSdoReply_Protected.h"
#include "XCanBusFrame.h"
#include "XMemory.h"
#include "XString.h"

/* 一期收到 SDO 分段上传发起（0x41）的 fail-closed 文案（C8 断言 errorText
 * 含「二期」；abort 码 0x06010000=不支持的访问方式）。 */
#define XCANOPEN_SDO_SEGMENTED_TEXT "SDO segmented 二期支持"

// =============== 虚函数前置声明 ===============
static void VXCanOpenSdoClient_deinit(XCanOpenSdoClient* client);
static bool VXCanOpenSdoClient_processFrame(XCanOpenSdoClient* client, uint8_t nodeId,
                                            const uint8_t data[8]);
static bool VXCanOpenSdoClient_abandonReply(XCanOpenSdoClient* client, XCanOpenSdoReply* reply);

// =============== 类初始化（XModbusClient.c:38-57 同款顺序） ===============
XVtable* XCanOpenSdoClient_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XCanOpenSdoClient)

    // 继承 XObject
    XVTABLE_INHERIT_XCLASS(XObject);

    void* table[] = {
        VXCanOpenSdoClient_processFrame,
        VXCanOpenSdoClient_abandonReply
    };
    XVTABLE_ADD_FUNC_LIST_DEFAULT(table);

    // 重载析构与虚槽
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXCanOpenSdoClient_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXCanOpenSdoClient_ProcessFrame, VXCanOpenSdoClient_processFrame);
    XVTABLE_OVERLOAD_DEFAULT(EXCanOpenSdoClient_AbandonReply, VXCanOpenSdoClient_abandonReply);

    XCLASS_SHOW_SIZE_DEFAULT(XCanOpenSdoClient);
    return XVTABLE_DEFAULT;
}

// =============== 创建/初始化 ===============
bool XCanOpenSdoClient_init(XCanOpenSdoClient* client, XCanBusDevice* device)
{
    if (!client) return false;

    // 初始化基类
    XObject_init((XObject*)client);
    XClassGetVtable(client) = XCanOpenSdoClient_class_init();

    // 初始化成员（device 借用不拥有）
    client->m_device = device;
    client->m_inflight = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                           sizeof(XCanOpenSdoReply*), true);
    client->m_timeoutMs = 1000u;
    client->m_numberOfRetries = 3u;
    client->m_txBase = XCANOPEN_COB_SDO_RX_BASE;

    return client->m_inflight != NULL;
}

static void VXCanOpenSdoClient_deinit(XCanOpenSdoClient* client)
{
    if (!client) return;

    // 释放在途表：先逐项 Timeout 终态收口再清表——活性契约：析构不留
    // 永挂在途引用（调用方必收 finished；四不变式④）。
    if (client->m_inflight) {
        int64_t i;
        int64_t count =
            (int64_t)XVector_size_base((const XContainer*)(const void*)client->m_inflight);
        for (i = 0; i < count; ++i) {
            XCanOpenSdoReply* reply = XVector_At_Base(client->m_inflight, i, XCanOpenSdoReply*);
            if (reply)
                XCanOpenSdoReply_setState(reply, XCanOpenSdoReply_State_Timeout);
        }
        XVector_clear_base((XContainer*)(void*)client->m_inflight);
        XClassDelete(client->m_inflight);
        client->m_inflight = NULL;
    }
    client->m_device = NULL;

    // 调用基类析构
    XClass_Deinit_Parent(XObject, (XObject*)client);
}

// =============== 内部：构造并发送一帧 SDO 请求（读/写共用，重发同路） ===============
/* COB = m_txBase + nodeId（缺省 0x600+nodeId，CiA301 预定义连接集）；
 * 负载恒 8 字节（XCANOPEN_SDO_FRAME_DLC）。数据取自 reply（写请求的
 * 待写数据在 write() 时已深拷贝进 m_data/m_dataLen）。 */
static bool sdoClientSendRequest(XCanOpenSdoClient* client, const XCanOpenSdoReply* reply)
{
    XCanBusFrame frame;
    uint8_t payload[XCANOPEN_SDO_FRAME_DLC];
    bool ok;
    if (!client || !client->m_device || !reply) return false;
    XMemset(payload, 0, sizeof(payload));
    if (reply->m_isWrite != 0u)
        ok = XCanOpenPdu_buildSdoWriteRequest(payload, reply->m_index, reply->m_subIndex,
                                              reply->m_data, reply->m_dataLen);
    else
        ok = XCanOpenPdu_buildSdoReadRequest(payload, reply->m_index, reply->m_subIndex);
    if (!ok) return false;

    XCanBusFrame_init(&frame, XCanBusFrame_DataFrame);
    XCanBusFrame_setFrameId(&frame, (uint32_t)client->m_txBase + (uint32_t)reply->m_nodeId);
    XCanBusFrame_setPayload(&frame, payload, XCANOPEN_SDO_FRAME_DLC);
    ok = XCanBusDevice_writeFrame(client->m_device, &frame);
    XCanBusFrame_deinit(&frame);
    return ok;
}

/* 内部：终结收口（四不变式①：先摘引用再置错）。摘手失败（不在表）返回
 * false——调用方不得再触碰该 Reply（可能已被 abandon/终结）。 */
static bool sdoClientFinish(XCanOpenSdoClient* client, XCanOpenSdoReply* reply,
                            XCanOpenSdoReply_State state)
{
    if (!XCanOpenSdoClient_inflightTake(client, reply)) return false;
    XCanOpenSdoReply_setState(reply, state);
    return true;
}

// =============== 请求 API ===============
XCanOpenSdoReply* XCanOpenSdoClient_read(XCanOpenSdoClient* client, uint8_t nodeId,
                                         uint16_t index, uint8_t subIndex)
{
    XCanOpenSdoReply* reply;
    XCanOpenSdoReply* slot;
    if (!client || !client->m_inflight) return NULL;
    if (nodeId < XCANOPEN_NODE_ID_MIN || nodeId > XCANOPEN_NODE_ID_MAX) return NULL;
    /* 按节点单飞：同节点已有在途一律拒（C5）。 */
    if (XCanOpenSdoClient_inflightFind(client, nodeId) != NULL) return NULL;

    reply = XCanOpenSdoReply_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, false, nodeId, index, subIndex);
    if (!reply) return NULL;
    if (!sdoClientSendRequest(client, reply)) {
        /* 从未入表、未发任何信号：直接释放（无 UAF 风险）。 */
        XClassDelete(reply);
        return NULL;
    }
    /* 先入表再迁状态：Requesting/Waiting 信号发出时摘手通道已就绪。 */
    slot = reply;
    if (!XVector_push_back_1_base(client->m_inflight, &slot)) {
        XClassDelete(reply);
        return NULL;
    }
    /* m_startMs=0 = 尚未锚定；pump 首见本项时以注入的 nowMs 锚定
     * （时刻一律经 pump 注入——XPollScheduler 纪律，read 内不取系统时刻）。 */
    XCanOpenSdoReply_setState(reply, XCanOpenSdoReply_State_Requesting);
    XCanOpenSdoReply_setState(reply, XCanOpenSdoReply_State_Waiting);
    return reply;
}

XCanOpenSdoReply* XCanOpenSdoClient_write(XCanOpenSdoClient* client, uint8_t nodeId,
                                          uint16_t index, uint8_t subIndex,
                                          const uint8_t* data, uint8_t dataLen)
{
    XCanOpenSdoReply* reply;
    XCanOpenSdoReply* slot;
    uint8_t i;
    if (!client || !client->m_inflight) return NULL;
    if (nodeId < XCANOPEN_NODE_ID_MIN || nodeId > XCANOPEN_NODE_ID_MAX) return NULL;
    /* expedited 写仅 1~4 字节；data 必须非 NULL（dataLen==0 属非法参数）。 */
    if (dataLen < 1u || dataLen > 4u) return NULL;
    if (!data) return NULL;
    if (XCanOpenSdoClient_inflightFind(client, nodeId) != NULL) return NULL;

    reply = XCanOpenSdoReply_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, true, nodeId, index, subIndex);
    if (!reply) return NULL;
    /* 待写数据深拷贝进 reply（小端靠左原样字节）：重发路径从 reply 取数。 */
    for (i = 0u; i < dataLen; ++i)
        reply->m_data[i] = data[i];
    reply->m_dataLen = dataLen;

    if (!sdoClientSendRequest(client, reply)) {
        XClassDelete(reply);
        return NULL;
    }
    slot = reply;
    if (!XVector_push_back_1_base(client->m_inflight, &slot)) {
        XClassDelete(reply);
        return NULL;
    }
    XCanOpenSdoReply_setState(reply, XCanOpenSdoReply_State_Requesting);
    XCanOpenSdoReply_setState(reply, XCanOpenSdoReply_State_Waiting);
    return reply;
}

XCanOpenSdoReply* XCanOpenSdoClient_writeU32(XCanOpenSdoClient* client, uint8_t nodeId,
                                             uint16_t index, uint8_t subIndex, uint32_t value)
{
    uint8_t payload[4];
    payload[0] = (uint8_t)(value & 0xFFu);
    payload[1] = (uint8_t)((value >> 8) & 0xFFu);
    payload[2] = (uint8_t)((value >> 16) & 0xFFu);
    payload[3] = (uint8_t)((value >> 24) & 0xFFu);
    return XCanOpenSdoClient_write(client, nodeId, index, subIndex, payload, 4);
}

// =============== 帧注入（按 scs 精确分派，XCanOpenPdu.h SCS 枚举口径） ===============
static bool VXCanOpenSdoClient_processFrame(XCanOpenSdoClient* client, uint8_t nodeId,
                                            const uint8_t* data)
{
    XCanOpenSdoReply* reply;
    uint8_t cmd;
    if (!client || !client->m_inflight || !data) return false;
    if (nodeId < XCANOPEN_NODE_ID_MIN || nodeId > XCANOPEN_NODE_ID_MAX) return false;

    /* 应答错位防护：nodeId 无匹配在途即丢弃（C7）。 */
    reply = XCanOpenSdoClient_inflightFind(client, nodeId);
    if (!reply) return false;

    cmd = data[0];
    if (cmd == 0x80u) {
        /* 服务器 abort：先摘手（不变式①），setAbort 一次终结（文案=Pdu 全码表）。 */
        uint16_t idx = 0u;
        uint8_t sub = 0u;
        uint32_t code = 0u;
        if (!XCanOpenPdu_parseSdoAbort(data, XCANOPEN_SDO_FRAME_DLC, &idx, &sub, &code)) return false;
        if (idx != reply->m_index || sub != reply->m_subIndex) return false;
        if (!XCanOpenSdoClient_inflightTake(client, reply)) return false;
        XCanOpenSdoReply_setAbort(reply, code, XCanOpenPdu_abortText(code));
        return true;
    }
    if (cmd == 0x60u) {
        /* 写触发应答 0x60：仅写回合收口。 */
        uint16_t idx = 0u;
        uint8_t sub = 0u;
        if (!XCanOpenPdu_parseSdoWriteResponse(data, XCANOPEN_SDO_FRAME_DLC, &idx, &sub)) return false;
        if (reply->m_isWrite == 0u) return false;
        if (idx != reply->m_index || sub != reply->m_subIndex) return false;
        return sdoClientFinish(client, reply, XCanOpenSdoReply_State_Finished);
    }
    if ((cmd & 0xE0u) == 0x40u) {
        /* 读应答族 0x40..0x5F：expedited 0x43/0x47/0x4B/0x4F（nnn=4-len）收口；
         * 0x41（分段上传发起）fail-closed：Aborted+0x06010000+「二期」文案。 */
        uint16_t idx = 0u;
        uint8_t sub = 0u;
        uint8_t rdata[4];
        uint8_t rlen = 0u;
        bool isSegmented = false;
        if (!XCanOpenPdu_parseSdoReadResponse(data, XCANOPEN_SDO_FRAME_DLC, &idx, &sub, rdata,
                                              &rlen, &isSegmented))
            return false;
        if (reply->m_isWrite != 0u) return false;
        if (idx != reply->m_index || sub != reply->m_subIndex) return false;
        /* 先摘手再置错（不变式①）。 */
        if (!XCanOpenSdoClient_inflightTake(client, reply)) return false;
        if (isSegmented) {
            /* 一期收到分段发起 ⇒ fail-closed 收口（不假成功、不永挂）。 */
            XCanOpenSdoReply_setAbort(reply, (uint32_t)XCanOpenAbortCode_InvalidAccess,
                                      XCANOPEN_SDO_SEGMENTED_TEXT);
            return true;
        }
        XCanOpenSdoReply_fillResult(reply, rdata, rlen);
        XCanOpenSdoReply_setState(reply, XCanOpenSdoReply_State_Finished);
        return true;
    }
    /* 其余命令字（0x20/0x30 分段下载应答、0x00 分段上传应答、未知）：
     * 一期不支持，丢弃——回合由 pump 超时兜底收口（不变式④）。 */
    return false;
}

bool XCanOpenSdoClient_processFrame(XCanOpenSdoClient* client, uint8_t nodeId, const uint8_t data[8])
{
    if (!client || !data) return false;
    bool (*func)(XCanOpenSdoClient*, uint8_t, const uint8_t*) =
        XClassGetVirtualFunc(client, EXCanOpenSdoClient_ProcessFrame,
            bool(*)(XCanOpenSdoClient*, uint8_t, const uint8_t*));
    if (func) {
        return func(client, nodeId, data);
    }
    return false;
}

// =============== 节拍泵（时刻经参数注入；四不变式④：不留永挂） ===============
void XCanOpenSdoClient_pump(XCanOpenSdoClient* client, uint64_t nowMs)
{
    int64_t i;
    int64_t count;
    if (!client || !client->m_inflight) return;
    /* 倒序遍历：Timeout/失败收口会摘手移除元素（removeAt 使后续元素前移）。 */
    count = (int64_t)XVector_size_base((const XContainer*)(const void*)client->m_inflight);
    for (i = count - 1; i >= 0; --i) {
        XCanOpenSdoReply* reply =
            XVector_At_Base(client->m_inflight, i, XCanOpenSdoReply*);
        if (!reply) continue;
        /* 首拍锚定：m_startMs==0 表示请求入表后尚未经过任何 pump 拍。 */
        if (reply->m_startMs == 0u) {
            reply->m_startMs = nowMs;
            continue;
        }
        if (nowMs - reply->m_startMs < (uint64_t)client->m_timeoutMs) continue; /* 未到期 */

        if (reply->m_retryCount < client->m_numberOfRetries) {
            /* 未耗尽：重发。状态回 Requesting（「请求帧已发出」，C4 契约：
             * 重发后处于在途 Requesting 态；耗尽才 Timeout）。 */
            ++reply->m_retryCount;
            if (sdoClientSendRequest(client, reply)) {
                reply->m_startMs = nowMs; /* 重锚定本回合超时窗。 */
                XCanOpenSdoReply_setState(reply, XCanOpenSdoReply_State_Requesting);
            } else {
                /* 发送通道已坏：立即 Timeout 终结（出队即不回队，不变式③）。 */
                sdoClientFinish(client, reply, XCanOpenSdoReply_State_Timeout);
            }
        } else {
            /* 重试耗尽：Timeout 终结 + 出表（调用方收 finished）。 */
            sdoClientFinish(client, reply, XCanOpenSdoReply_State_Timeout);
        }
    }
}

static bool VXCanOpenSdoClient_abandonReply(XCanOpenSdoClient* client, XCanOpenSdoReply* reply)
{
    if (!client || !reply) return false;
    /* 幂等摘手（每 Reply 一次 true）：首次摘手恒 true——在途则同时出表；
     * 已终结出表（Finished/Timeout/Aborted）也算摘手成功——「deleteLater
     * 前先摘手」契约对终结 Reply 同样成立（D8/E2 断言）；已摘手再摘 false
     * （C6/D8 二次摘手断言）。 */
    if (reply->m_abandoned != 0u) return false;
    reply->m_abandoned = 1u;
    (void)XCanOpenSdoClient_inflightTake(client, reply);
    return true;
}

bool XCanOpenSdoClient_abandonReply(XCanOpenSdoClient* client, XCanOpenSdoReply* reply)
{
    if (!client || !reply) return false;
    bool (*func)(XCanOpenSdoClient*, XCanOpenSdoReply*) =
        XClassGetVirtualFunc(client, EXCanOpenSdoClient_AbandonReply,
            bool(*)(XCanOpenSdoClient*, XCanOpenSdoReply*));
    if (func) {
        return func(client, reply);
    }
    return false;
}

// =============== 参数与查询 ===============
void XCanOpenSdoClient_setTimeoutMs(XCanOpenSdoClient* client, uint32_t timeoutMs)
{
    if (!client) return;
    client->m_timeoutMs = timeoutMs;
}

void XCanOpenSdoClient_setNumberOfRetries(XCanOpenSdoClient* client, uint8_t retries)
{
    if (!client) return;
    client->m_numberOfRetries = retries;
}

int XCanOpenSdoClient_inflightCount(const XCanOpenSdoClient* client)
{
    const XVector* inflight;
    if (!client || !client->m_inflight) return 0;
    inflight = client->m_inflight;
    return (int)XVector_size_base((const XContainer*)(const void*)inflight);
}

// =============== Protected 在途表操作（线性查找/指针匹配摘手） ===============
XCanOpenSdoReply* XCanOpenSdoClient_inflightFind(XCanOpenSdoClient* client, uint8_t nodeId)
{
    int64_t i;
    int64_t count;
    if (!client || !client->m_inflight) return NULL;
    /* 按节点单飞判据：每节点至多一条在途（表内本就不该出现同节点两条，
     * read/write 的单飞闸保证；此处返回首个命中）。 */
    count = (int64_t)XVector_size_base((const XContainer*)(const void*)client->m_inflight);
    for (i = 0; i < count; ++i) {
        XCanOpenSdoReply* reply = XVector_At_Base(client->m_inflight, i, XCanOpenSdoReply*);
        if (reply && reply->m_nodeId == nodeId) return reply;
    }
    return NULL;
}

bool XCanOpenSdoClient_inflightTake(XCanOpenSdoClient* client, XCanOpenSdoReply* reply)
{
    int64_t i;
    int64_t count;
    if (!client || !client->m_inflight || !reply) return false;
    count = (int64_t)XVector_size_base((const XContainer*)(const void*)client->m_inflight);
    for (i = 0; i < count; ++i) {
        XCanOpenSdoReply* item = XVector_At_Base(client->m_inflight, i, XCanOpenSdoReply*);
        if (item == reply) {
            /* 指针匹配移除（摘手不释放）；此后迟到应答/超时都不再触碰该
             * Reply（AbandonReply 契约的基座）。 */
            XVector_removeAt_base(client->m_inflight, i);
            return true;
        }
    }
    return false;
}

#endif /* XCANOPEN_SDO_ON */
#endif /* XCANOPEN_ON */
#endif /* XCAN_ON */
#endif /* XPROTOCOL_ON */
