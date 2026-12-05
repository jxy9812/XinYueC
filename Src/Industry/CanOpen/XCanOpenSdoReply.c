/**
 * @file XCanOpenSdoReply.c
 * @brief SDO 回复实现。
 * @details [XProtocol/XCanOpen] 生命周期（全指针显式置 NULL 含
 *          m_errorString）+ 查询 API + 信号发射（XEmitSignal，枚举形参
 *          转 int 打包）+ Protected 迁移收口全落地。收口契约照
 *          XModbusReply.c:218-291：setState 进三终态（Finished/Timeout/
 *          Aborted）联动 m_finished 上升沿发 finished（一次）；终态后
 *          setState 一律拒绝（终态不复活兜底）；setAbort = abort 码 +
 *          文案深拷贝（XString assign 复用旧串）→ errorOccurred →
 *          setState(Aborted) 一次终结。
 */

#include "XCanOpen_config.h"
#if XPROTOCOL_ON
#if XCAN_ON
#if XCANOPEN_ON
#if XCANOPEN_SDO_ON

#include "XCanOpenSdoReply.h"
#include "XCanOpenSdoReply_Protected.h"
#include "XMemory.h"
#include "XVariant.h"

// 虚函数重载
static void VXCanOpenSdoReply_deinit(XCanOpenSdoReply* reply);

XVtable* XCanOpenSdoReply_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XCanOpenSdoReply)

    // 继承 XObject
    XVTABLE_INHERIT_XCLASS(XObject);
    // 重载析构函数
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXCanOpenSdoReply_deinit);

    XCLASS_SHOW_SIZE_DEFAULT(XCanOpenSdoReply);
    return XVTABLE_DEFAULT;
}

XCanOpenSdoReply* XCanOpenSdoReply_create_ex(XMemoryType memory, bool isWrite, uint8_t nodeId,
                                             uint16_t index, uint8_t subIndex)
{
    XCanOpenSdoReply* reply =
        (XCanOpenSdoReply*)XMemory_malloc(sizeof(XCanOpenSdoReply), memory);
    if (reply) {
        XCanOpenSdoReply_init(reply, isWrite, nodeId, index, subIndex);
        Set_Class_Memory(reply, memory);
        Set_Class_IsHeap(reply, true);
    }
    return reply;
}

void XCanOpenSdoReply_init(XCanOpenSdoReply* reply, bool isWrite, uint8_t nodeId,
                           uint16_t index, uint8_t subIndex)
{
    if (!reply) return;
    // 初始化基类
    XObject_init((XObject*)reply);
    XClassGetVtable(reply) = XCanOpenSdoReply_class_init();

    // 初始化成员（全指针显式置 NULL 含 m_errorString）
    reply->m_state = (uint8_t)XCanOpenSdoReply_State_No_Started;
    reply->m_finished = 0u;
    reply->m_isWrite = isWrite ? 1u : 0u;
    reply->m_nodeId = nodeId;
    reply->m_index = index;
    reply->m_subIndex = subIndex;
    reply->m_abortCode = 0u;
    reply->m_errorString = NULL;
    reply->m_data[0] = 0u; reply->m_data[1] = 0u;
    reply->m_data[2] = 0u; reply->m_data[3] = 0u;
    reply->m_dataLen = 0u;
    reply->m_startMs = 0u;
    reply->m_retryCount = 0u;
    reply->m_isSegmented = 0u;
    reply->m_expectTotalLen = 0u;
    reply->m_abandoned = 0u;
}

static void VXCanOpenSdoReply_deinit(XCanOpenSdoReply* reply)
{
    if (!reply) return;
    // 逐成员释放并置 NULL（含 m_errorString）
    if (reply->m_errorString) {
        XClassDelete(reply->m_errorString);
        reply->m_errorString = NULL;
    }
    // 调用基类析构
    XClass_Deinit_Parent(XObject, (XObject*)reply);
}

// =============== 查询 API ===============
XCanOpenSdoReply_State XCanOpenSdoReply_state(const XCanOpenSdoReply* reply)
{
    return reply ? (XCanOpenSdoReply_State)reply->m_state : XCanOpenSdoReply_State_No_Started;
}

bool XCanOpenSdoReply_isFinished(const XCanOpenSdoReply* reply)
{
    return reply && reply->m_finished != 0u;
}

bool XCanOpenSdoReply_isSuccess(const XCanOpenSdoReply* reply)
{
    return reply && reply->m_finished != 0u
        && reply->m_state == (uint8_t)XCanOpenSdoReply_State_Finished
        && reply->m_abortCode == 0u;
}

uint32_t XCanOpenSdoReply_abortCode(const XCanOpenSdoReply* reply)
{
    return reply ? reply->m_abortCode : 0u;
}

const uint8_t* XCanOpenSdoReply_data_const(const XCanOpenSdoReply* reply)
{
    return reply ? reply->m_data : NULL;
}

uint8_t XCanOpenSdoReply_dataLen(const XCanOpenSdoReply* reply)
{
    return reply ? reply->m_dataLen : 0u;
}

bool XCanOpenSdoReply_valueU32(const XCanOpenSdoReply* reply, uint32_t* out)
{
    if (!reply || !out) return false;
    if (reply->m_dataLen < 4u) return false; /* fail-closed：短数据不按宽读取 */
    *out = (uint32_t)reply->m_data[0]
         | ((uint32_t)reply->m_data[1] << 8)
         | ((uint32_t)reply->m_data[2] << 16)
         | ((uint32_t)reply->m_data[3] << 24);
    return true;
}

const char* XCanOpenSdoReply_errorText_const(const XCanOpenSdoReply* reply)
{
    if (!reply || !reply->m_errorString) return "";
    return XString_toUtf8(reply->m_errorString);
}

// =============== 信号接口（XModbusReply.c:314-333 同款 XEmitSignal 收口） ===============
void* XCanOpenSdoReply_finished_signal(XCanOpenSdoReply* reply)
{
    XEmitSignal(reply, XCanOpenSdoReply_finished_signal, NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XCanOpenSdoReply_stateChanged_signal(XCanOpenSdoReply* reply, XCanOpenSdoReply_State state)
{
    int stateInt = (int)state; /* 发射侧转 int 局部量打包（槽侧 int 取参口径）。 */
    XEmitSignal(reply, XCanOpenSdoReply_stateChanged_signal,
                XVarList_Create(XVar(int, stateInt)), NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XCanOpenSdoReply_errorOccurred_signal(XCanOpenSdoReply* reply, uint32_t abortCode)
{
    XEmitSignal(reply, XCanOpenSdoReply_errorOccurred_signal,
                XVarList_Create(XVar(uint32_t, abortCode)), NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

// =============== Protected 内部迁移接口（XModbusReply.c:218-291 同款收口契约） ===============
void XCanOpenSdoReply_setState(XCanOpenSdoReply* reply, XCanOpenSdoReply_State state)
{
    bool wasFinished;
    if (!reply) return;
    /* 同态幂等（无迁移无信号）。 */
    if ((XCanOpenSdoReply_State)reply->m_state == state) return;
    /* 终态不复活（回合不变式②兜底）：三终态之后任何迁移一律拒绝——
     * 迟到帧不得改写已终结回合的状态（client 侧摘手保证为主，此处双保险）。 */
    if (reply->m_finished != 0u) return;

    wasFinished = reply->m_finished != 0u;
    reply->m_state = (uint8_t)state;
    /* 进终态（Finished/Timeout/Aborted）联动 m_finished；非终态保持未终结。 */
    if (state == XCanOpenSdoReply_State_Finished
        || state == XCanOpenSdoReply_State_Timeout
        || state == XCanOpenSdoReply_State_Aborted) {
        reply->m_finished = 1u;
    } else {
        reply->m_finished = 0u;
    }
    XCanOpenSdoReply_stateChanged_signal(reply, state);
    /* finished 三终结路径一次上升沿。 */
    if (reply->m_finished != 0u && !wasFinished)
        XCanOpenSdoReply_finished_signal(reply);
}

void XCanOpenSdoReply_fillResult(XCanOpenSdoReply* reply, const uint8_t* data, uint8_t dataLen)
{
    uint8_t i;
    if (!reply || !data) return;
    /* expedited 数据至多 4 字节：越界夹到 4（深拷贝小端靠左）。 */
    if (dataLen > 4u) dataLen = 4u;
    for (i = 0u; i < dataLen; ++i)
        reply->m_data[i] = data[i];
    reply->m_dataLen = dataLen;
}

void XCanOpenSdoReply_setAbort(XCanOpenSdoReply* reply, uint32_t code, const char* text)
{
    if (!reply) return;
    reply->m_abortCode = code;
    /* 错误文案深拷贝存 m_errorString（XModbusReply.h:72 同款；先建/assign
     * 复用旧串——XModbusReply.c:253-257 同口径，函数内深拷贝入参可随即释放）。 */
    if (text) {
        if (reply->m_errorString)
            XString_assign_fmt_utf8(reply->m_errorString, "%s", text);
        else
            reply->m_errorString = XString_create_fmt_utf8("%s", text);
    }
    /* 一次终结：errorOccurred 紧跟 finished（Aborted 上升沿）。 */
    XCanOpenSdoReply_errorOccurred_signal(reply, code);
    XCanOpenSdoReply_setState(reply, XCanOpenSdoReply_State_Aborted);
}

#endif /* XCANOPEN_SDO_ON */
#endif /* XCANOPEN_ON */
#endif /* XCAN_ON */
#endif /* XPROTOCOL_ON */
