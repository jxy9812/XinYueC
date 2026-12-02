#include "XModbus_config.h"
#if XPROTOCOL_ON
#if XMODBUS_ON
#if XMODBUS_CLIENT_ON
#include "XModbusClient.h"
#include "XModbusClient_Protected.h"
#include "XMemory.h"
#include "XString.h"
#include "XVariant.h"
#include "XByteArray.h"
#include "XHashMap.h"
#include "XPrintf.h"
#include <string.h>

// 虚函数重载声明
static void VXModbusClient_deinit(XModbusClient* client);
static bool VXModbusClient_processResponse(XModbusClient* client, const XModbusResponse* response, XModbusDataUnit* data);
static bool VXModbusClient_processPrivateResponse(XModbusClient* client, const XModbusResponse* response, XModbusDataUnit* data);
static XModbusReply* VXModbusClient_sendRawRequest(XModbusClient* client, const XModbusRequest* request, int serverAddress, XFuncParamType type);
static bool VXModbusClient_abandonReply(XModbusClient* client, XModbusReply* reply);

// =============== 字节序辅助函数 ===============
// 从大端序数据读取uint16
static inline uint16_t readUint16BE(const uint8_t* data, size_t offset)
{
    uint16_t value;
    XMemory_read_data(data + offset, XBYTE_ORDER_BIG_ENDIAN, (uint8_t*)&value, sizeof(uint16_t));
    return value;
}

// 写入uint16到大端序数据
static inline void writeUint16BE(uint8_t* data, size_t offset, uint16_t value)
{
    XMemory_write_data(data + offset, XBYTE_ORDER_BIG_ENDIAN, (const uint8_t*)&value, sizeof(uint16_t));
}

// ================== 虚表初始化 ==================
XVtable* XModbusClient_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XModbusClient)
        // 继承 XModbusDevice
        XVTABLE_INHERIT_XCLASS(XModbusDevice);

    void* table[] = {
        VXModbusClient_processResponse,
        VXModbusClient_processPrivateResponse,
        VXModbusClient_sendRawRequest,
        VXModbusClient_abandonReply
    };
    XVTABLE_ADD_FUNC_LIST_DEFAULT(table);

    // 重载析构
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXModbusClient_deinit);

    XCLASS_SHOW_SIZE_DEFAULT(XModbusClient);
    return XVTABLE_DEFAULT;
}

// ================== 构造/析构 ==================
XModbusClient* XModbusClient_create_ex(XMemoryType memory) {
    XModbusClient* client = (XModbusClient*)XMemory_malloc(sizeof(XModbusClient), memory);
    if (client) {
        XModbusClient_init(client);
        Set_Class_Memory(client, memory); Set_Class_IsHeap(client, true);
    }
    return client;
}

void XModbusClient_init(XModbusClient* client) {
    if (!client) return;

    // 初始化基类
    XModbusDevice_init((XModbusDevice*)client);
    XClassGetVtable(client) = XModbusClient_class_init();

    // 初始化成员变量
    client->m_timeout = 1000; // 对齐 Qt QModbusClient 默认 1000 毫秒
    client->m_serialTransactions = false;
    /* 发送队列常驻（双优先：普通 + 高优先），供 RTU 恒串行与 TCP 单事务模式共用 */
    /* 容量 64：覆盖原 RTU 私有队列深度 50（统一后不缩水） */
    /* 发送等待队列（XVector，创建时预留默认容量；元素为 POD，不启用 COW） */
    client->m_serialQueue = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
        sizeof(struct XModbusSerialSend), false);
    if (client->m_serialQueue) XVector_reserve_base(client->m_serialQueue, 64);
    client->m_numberOfRetries = 3; // 默认3次
    client->m_timeoutTimer= XTIMER_INVALID_ID;
    client->m_poolMap = NULL;

    // 初始化自动重连配置
    client->m_autoReconnect = false;       // 默认关闭
    client->m_reconnectInterval = 1000;    // 默认1秒
    client->m_maxReconnectAttempts = -1;   // 默认无限次
    client->m_reconnectAttempts = 0;       // 当前重连次数
    client->m_reconnectTimer = XTIMER_INVALID_ID;
}

static void VXModbusClient_deinit(XModbusClient* client) {
    if (!client) return;

    // 停止重连定时器
    XModbusClient_timeoutTimerStop(client);
    if (client->m_reconnectTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)client, client->m_reconnectTimer);
        client->m_reconnectTimer = XTIMER_INVALID_ID;
    }
    if (client->m_poolMap)
    {
        /* [A7 复核根修] 池内是 pollRawRequest 注册的重复型定时器：原实现直接
         * 删容器不逐条 killTimer，定时器随事件循环存活到对象销毁才统一回收，
         * 违反定时器纪律（kill 后 id 复位 XTIMER_INVALID_ID）。 */
        for_each_iterator(client->m_poolMap, XHashMap, it)
        {
            XPair* pair = XHashMap_iterator_data(&it);
            XTimerId* pollTimer = &XPair_First(pair, XTimerId);
            if (pollTimer && *pollTimer != XTIMER_INVALID_ID) {
                XObject_killTimer((XObject*)client, *pollTimer);
                *pollTimer = XTIMER_INVALID_ID;
            }
        }
        XHashMap_clear_base(client->m_poolMap);
        XClassDelete(client->m_poolMap);
        client->m_poolMap = NULL;
    }
    /* 释放发送队列（元素为借用指针，不逐个析构——Reply 由其所有者回收） */
    if (client->m_serialQueue) {
        XClassDelete((XClass*)client->m_serialQueue);
        client->m_serialQueue = NULL;
    }
    // 调用基类析构
    XClass_Deinit_Parent(XModbusDevice, client);
}

// ================== 辅助函数：根据XModbusDataUnit构建请求PDU ==================
static XModbusRequest* buildReadRequest(const XModbusDataUnit* unit) {
    if (!unit || !XModbusDataUnit_isValid(unit)) return NULL;

    XModbusPdu_FunctionCode code;
    switch (unit->m_type) {
    case XModbusCoils: code = XModbusPdu_ReadCoils; break;
    case XModbusDiscreteInputs: code = XModbusPdu_ReadDiscreteInputs; break;
    case XModbusInputRegisters: code = XModbusPdu_ReadInputRegisters; break;
    case XModbusHoldingRegisters: code = XModbusPdu_ReadHoldingRegisters; break;
    default: return NULL;
    }

    uint16_t startAddress = (uint16_t)XModbusDataUnit_startAddress(unit);
    uint16_t quantity = (uint16_t)XModbusDataUnit_valueCount(unit);

    // 检查数量是否在有效范围内
    if (quantity == 0 || quantity > 2000) return NULL;

    uint8_t data[4];
    writeUint16BE(data, 0, startAddress);
    writeUint16BE(data, 2, quantity);

    XModbusRequest* req = XModbusRequest_create();
    if (!req) return NULL;
    XModbusPdu_setFunctionCode(req, code);
    XModbusPdu_setData(req, data, 4);
    return req;
}

static XModbusRequest* buildWriteRequest(const XModbusDataUnit* unit) {
    if (!unit || !XModbusDataUnit_isValid(unit)) return NULL;

    size_t count = XModbusDataUnit_valueCount(unit);
    if (count == 0) return NULL;

    XModbusPdu_FunctionCode code;
    XModbusRequest* req = XModbusRequest_create();
    if (!req) return NULL;
    XByteArray* payload = ((XModbusPdu*)req)->m_data;

    if (count == 1) {
        // Single Write
        if (unit->m_type == XModbusCoils) {
            code = XModbusPdu_WriteSingleCoil;
        }
        else if (unit->m_type == XModbusHoldingRegisters) {
            code = XModbusPdu_WriteSingleRegister;
        }
        else {
            XClassDelete(req);
            return NULL;
        }

        uint16_t address = (uint16_t)XModbusDataUnit_startAddress(unit);
        uint16_t value = (uint16_t)XModbusDataUnit_value(unit, 0);
        if (unit->m_type == XModbusCoils) {
            value = value ? 0xFF00 : 0x0000; // Coils use 0xFF00 for ON
        }

        uint8_t data[4];
        writeUint16BE(data, 0, address);
        writeUint16BE(data, 2, value);
        XByteArray_push_back_2(payload, data, 4);
    }
    else {
        // Multiple Write
        if (unit->m_type == XModbusCoils) {
            code = XModbusPdu_WriteMultipleCoils;
        }
        else if (unit->m_type == XModbusHoldingRegisters) {
            code = XModbusPdu_WriteMultipleRegisters;
        }
        else {
            XClassDelete(req);
            return NULL;
        }

        uint16_t address = (uint16_t)XModbusDataUnit_startAddress(unit);
        /* [2026-11-01 byteCount 根修] 字节计数按区取法：线圈=ceil(count/8)
         *（位打包），寄存器=count×2（每寄存器 2 字节）。原先寄存器误用
         * 线圈公式，FC16 请求 byteCount 与数据长度不符——严格服务端按
         * IllegalDataValue 回异常，写恒失败并经写优先泵饿死轮询。 */
        uint16_t byteCount;
        if (unit->m_type == XModbusCoils)
            byteCount = (uint16_t)((count % 8 == 0) ? (count / 8)
                                                    : (count / 8 + 1));
        else
            byteCount = (uint16_t)(count * 2);

        uint8_t header[5];
        writeUint16BE(header, 0, address);
        writeUint16BE(header, 2, count);
        header[4] = byteCount;
        XByteArray_push_back_2(payload, header, 5);

        // Pack coils into bytes
        if (unit->m_type == XModbusCoils) {
            uint8_t coilByte = 0;
            for (size_t i = 0; i < count; i++) {
                if (XModbusDataUnit_value(unit, i)) {
                    coilByte |= (1 << (i % 8));
                }
                if ((i % 8) == 7 || i == count - 1) {
                    XByteArray_push_back_1(payload, coilByte);
                    coilByte = 0;
                }
            }
        }
        else {
            // Holding Registers - 大端序
            for (size_t i = 0; i < count; i++) {
                uint16_t val = (uint16_t)XModbusDataUnit_value(unit, i);
                uint8_t valBytes[2];
                XMemory_write_data(valBytes, XBYTE_ORDER_BIG_ENDIAN, (const uint8_t*)&val, 2);
                XByteArray_push_back_2(payload, valBytes, 2);
            }
        }
    }
    XModbusPdu_setFunctionCode(req, code);
    return req;
}

static XModbusRequest* buildReadWriteRequest(const XModbusDataUnit* readUnit, const XModbusDataUnit* writeUnit) {
    if (!readUnit || !writeUnit ||
        !XModbusDataUnit_isValid(readUnit) || !XModbusDataUnit_isValid(writeUnit)) {
        return NULL;
    }
    XModbusRequest* req = XModbusRequest_create();
    if (!req) return NULL;

    // 只支持保持寄存器
    if (readUnit->m_type != XModbusHoldingRegisters || writeUnit->m_type != XModbusHoldingRegisters) {
        XClassDelete(req);
        return NULL;
    }

    size_t readCount = XModbusDataUnit_valueCount(readUnit);
    size_t writeCount = XModbusDataUnit_valueCount(writeUnit);

    if (readCount == 0 || readCount > 125 || writeCount == 0 || writeCount > 121) {
        XClassDelete(req);
        return NULL;  // Modbus规范限制
    }

    uint16_t readStartAddr = (uint16_t)XModbusDataUnit_startAddress(readUnit);
    uint16_t writeStartAddr = (uint16_t)XModbusDataUnit_startAddress(writeUnit);
    uint8_t writeByteCount = (uint8_t)(writeCount * 2);

    size_t dataSize = 9 + writeByteCount;
    XByteArray* pdu = ((XModbusPdu*)req)->m_data;
    XByteArray_resize_base(pdu, dataSize);
    uint8_t* data = XContainerDataAddr(pdu);

    // 大端序写入各字段
    writeUint16BE(data, 0, readStartAddr);
    writeUint16BE(data, 2, readCount);
    writeUint16BE(data, 4, writeStartAddr);
    writeUint16BE(data, 6, writeCount);
    data[8] = writeByteCount;

    // 写入数据（大端序）
    for (size_t i = 0; i < writeCount; i++) {
        uint16_t val = (uint16_t)XModbusDataUnit_value(writeUnit, i);
        writeUint16BE(data, 9 + i * 2, val);
    }

    XModbusPdu_setFunctionCode(req, XModbusPdu_ReadWriteMultipleRegisters);
    return req;
}

// ================== Public API ==================
XModbusReply* XModbusClient_sendReadRequest(XModbusClient* client, const XModbusDataUnit* read,
                                          int serverAddress, XModbusRequestPriority priority) {
    /* [诊断 2026-11-10] 客户端侧入口诊断（env 门控，正式诊断手段）：
     * 请求进到客户端了吗？构建 PDU 成功了吗？虚函数受理了吗？
     * 与 Hub 侧的 "-> sendReadRequest" 一行配对使用：
     *   · Hub 打了、这里没打 ⇒ 请求没进客户端（Hub 侧早退/参数不合法）；
     *   · 这里打了 "build ok"、没打 "vtable" ⇒ 卡在请求构造；
     *   · 两行都打 ⇒ 到了从站应答路径（此时没回应答才是从站的问题）。
     * 用法：XMODBUS_VIRTUAL_TRACE=1 */
    {
        const char* env = getenv("XMODBUS_VIRTUAL_TRACE");
        if (env && env[0] && env[0] != '0') {
            static int s_n;
            if (s_n < 12) {
                ++s_n;
                XPrintf("[vsim] client=%p unit=%d read=%p\n",
                        (void*)client, serverAddress, (const void*)read);
            }
        }
    }
    if (!client || !read || serverAddress < 0) {
        return NULL;
    }
    XModbusRequest* request = buildReadRequest(read);
    if (!request) {
        return NULL;
    }
    {
        const char* env = getenv("XMODBUS_VIRTUAL_TRACE");
        if (env && env[0] && env[0] != '0') {
            static int s_b;
            if (s_b < 12) {
                ++s_b;
                XPrintf("[vsim] client=%p unit=%d build ok req=%p -> vtable\n",
                        (void*)client, serverAddress, (void*)request);
            }
        }
    }
    request->m_priority = (uint8_t)priority;
    XModbusReply* reply = XModbusClient_sendRawRequest_ref_base(client, request, serverAddress);
    if (!reply) {
        XClassDelete(request);   // 失败时所有权退回调用方（成功路径由 reply 释放）
        /* [2026-11-11 双重释放根修配套] Ref 型下若客户端在"Reply 已建又
         * 内部丢弃"的分支返回 NULL（XModbusVirtualClient 的空应答/恢复期
         * 丢弃），reply 的析构已把 m_request 解除接管（m_request=NULL），
         * 这里的删除就是**唯一一次**删除；若客户端未建 Reply 就返回 NULL，
         * request 从未被接管，也由这里删——两条 NULL 路径都不重不漏。 */
    }
    return reply;
}

XModbusReply* XModbusClient_pollReadRequest(XModbusClient* client, const XModbusDataUnit* read, int serverAddress, int pollIntervalMs)
{
    if (!client || !read || serverAddress < 0) {
        return NULL;
    }
    XModbusRequest* request = buildReadRequest(read);
    if (!request) {
        return NULL;
    }
    XModbusReply* reply = XModbusClient_pollRawRequest_ref(client, request, serverAddress, pollIntervalMs);
    if (!reply) XClassDelete(request);   // 失败时所有权退回调用方（成功路径由 reply 释放）
    return reply;
}

XModbusReply* XModbusClient_sendWriteRequest(XModbusClient* client, const XModbusDataUnit* write,
                                           int serverAddress, XModbusRequestPriority priority) {
    if (!client || !write || serverAddress < 0) {
        return NULL;
    }
    XModbusRequest* request = buildWriteRequest(write);
    if (!request) {
        return NULL;
    }
    request->m_priority = (uint8_t)priority;
    XModbusReply* reply = XModbusClient_sendRawRequest_ref_base(client, request, serverAddress);
    if (!reply) XClassDelete(request);   // 失败时所有权退回调用方（成功路径由 reply 释放）
    return reply;
}

XModbusReply* XModbusClient_pollWriteRequest(XModbusClient* client, const XModbusDataUnit* write, int serverAddress, int pollIntervalMs)
{
    if (!client || !write || serverAddress < 0) {
        return NULL;
    }
    XModbusRequest* request = buildWriteRequest(write);
    if (!request) {
        return NULL;
    }
    XModbusReply* reply = XModbusClient_pollRawRequest_ref(client, request, serverAddress, pollIntervalMs);
    if (!reply) XClassDelete(request);   // 失败时所有权退回调用方（成功路径由 reply 释放）
    return reply;
}

XModbusReply* XModbusClient_sendReadWriteRequest(XModbusClient* client, const XModbusDataUnit* read, const XModbusDataUnit* write, int serverAddress) {
    if (!client || !read || !write || serverAddress < 0) {
        return NULL;
    }

    XModbusRequest* request = buildReadWriteRequest(read, write);
    if (!request) {
        return NULL;
    }

    XModbusReply* reply = XModbusClient_sendRawRequest_ref_base(client, request, serverAddress);
    if (!reply) XClassDelete(request);   // 失败时所有权退回调用方（成功路径由 reply 释放）
    return reply;
}

XModbusReply* XModbusClient_pollReadWriteRequest(XModbusClient* client, const XModbusDataUnit* read, const XModbusDataUnit* write, int serverAddress, int pollIntervalMs)
{
    if (!client || !read || !write || serverAddress < 0) {
        return NULL;
    }

    XModbusRequest* request = buildReadWriteRequest(read, write);
    if (!request) {
        return NULL;
    }

    XModbusReply* reply = XModbusClient_pollRawRequest_ref(client, request, serverAddress, pollIntervalMs);
    if (!reply) XClassDelete(request);   // 失败时所有权退回调用方（成功路径由 reply 释放）
    return reply;
}

// ================== sendRawRequest 虚函数实现 ==================

/**
 * @brief 默认的 sendRawRequest 实现
 * @note 基类不提供实际发送功能，子类必须重写此函数
 */
static XModbusReply* VXModbusClient_sendRawRequest(XModbusClient* client, const XModbusRequest* request, int serverAddress,XFuncParamType type) {
    // 基类是抽象的，不提供默认实现
    (void)client; (void)request; (void)serverAddress;
    return NULL;
}

/**
 * @brief 默认的 abandonReply 实现：基类没有在途表 ⇒ 无事可做。
 * @note RTU/TCP 子类各自重写（RTU 清 m_currentReply；TCP 摘在途表项）。
 */
static bool VXModbusClient_abandonReply(XModbusClient* client, XModbusReply* reply) {
    (void)client; (void)reply;
    return false;
}

/**
 * @brief 放弃在途应答（传输层摘手；Reply 本身不释放）。
 * @details 上层（Hub 超时收口）释放 Reply **之前**必须先调本函数：
 *          否则传输层仍持有该 Reply，迟到的应答/超时回调会解引用已释放
 *          对象（UAF ⇒ 实测板端 SEGV）。
 */
bool XModbusClient_abandonReply(XModbusClient* client, XModbusReply* reply) {
    if (!client || !reply || !XClassGetVtable(client)) return false;
    return XClassGetVirtualFunc(client, EXModbusClient_AbandonReply,
                                bool (*)(XModbusClient*, XModbusReply*))(client, reply);
}

/**
 * @brief 通过虚函数表调用 sendRawRequest
 */
XModbusReply* XModbusClient_sendRawRequest_base(XModbusClient* client, const XModbusRequest* request, int serverAddress) {
    if (!client || !XClassGetVtable(client)) return NULL;
    return  XClassGetVirtualFunc(client, EXModbusClient_SendRawRequest,XModbusReply * (*)(XModbusClient*, const XModbusRequest*, int, XFuncParamType))(client, request, serverAddress, XFuncParamType_Copy);
}

XModbusReply* XModbusClient_sendRawRequest_move_base(XModbusClient* client, const XModbusRequest* request, int serverAddress)
{
    if (!client || !XClassGetVtable(client)) return NULL;
    return  XClassGetVirtualFunc(client, EXModbusClient_SendRawRequest, XModbusReply * (*)(XModbusClient*, const XModbusRequest*, int, XFuncParamType))(client, request, serverAddress, XFuncParamType_Move);
}

XModbusReply* XModbusClient_sendRawRequest_ref_base(XModbusClient* client, const XModbusRequest* request, int serverAddress)
{
    if (!client || !XClassGetVtable(client)) return NULL;
    /* [诊断 2026-11-10] 虚函数解析诊断（env 门控，正式诊断手段）：解析到的
     * 槽位指针是谁？表容量/表长够不够？槽位为空 ⇒ 派发到野指针（现场表现
     * 为"发出去就没动静"——请求卡在派发里，既不报错也不返回）。
     * 用法：XMODBUS_VIRTUAL_TRACE=1 */
    {
        const char* env = getenv("XMODBUS_VIRTUAL_TRACE");
        if (env && env[0] && env[0] != '0') {
            static int s_v;
            if (s_v < 6) {
                ++s_v;
                XPrintf("[vsim] vtable=%p size=%u cap=%u slot=%u func=%p\n",
                        (void*)XClassGetVtable(client),
                        (unsigned)XClassGetVtable(client)->m_size,
                        (unsigned)XClassGetVtable(client)->m_capacity,
                        (unsigned)EXModbusClient_SendRawRequest,
                        (void*)(uintptr_t)XVtableGetFunc(XClassGetVtable(client),
                            EXModbusClient_SendRawRequest, void*));
            }
        }
    }
    return  XClassGetVirtualFunc(client, EXModbusClient_SendRawRequest, XModbusReply * (*)(XModbusClient*, const XModbusRequest*, int, XFuncParamType))(client, request, serverAddress, XFuncParamType_Ref);
}

XModbusReply* XModbusClient_pollRawRequest(XModbusClient* client, const XModbusRequest* request, int serverAddress, int pollIntervalMs)
{
    if (!client || !request || serverAddress < 0) {
        return NULL;
    }
    XModbusRequest* req = XModbusRequest_create_copy(request);
    if (!req)return NULL;
    XModbusReply* reply = XModbusClient_pollRawRequest_ref(client, req, serverAddress, pollIntervalMs);
    if (!reply)XClassDelete(req);
    return reply;
}

XModbusReply* XModbusClient_pollRawRequest_move(XModbusClient* client, const XModbusRequest* request, int serverAddress, int pollIntervalMs)
{
    if (!client || !request || serverAddress < 0) {
        return NULL;
    }
    XModbusRequest* req=XModbusRequest_create_move(request);
    if (!req)return NULL;
    XModbusReply* reply=XModbusClient_pollRawRequest_ref(client, req, serverAddress, pollIntervalMs);
    if (!reply)XClassDelete(req);
    return reply;
}

XModbusReply* XModbusClient_pollRawRequest_ref(XModbusClient* client, XModbusRequest* request, int serverAddress, int pollIntervalMs)
{
    if (!client || !request || serverAddress < 0) {
        return NULL;
    }
    XModbusReply* reply = XModbusClient_createReply_ref(client, request, serverAddress);
    if (!reply) {
        return NULL;
    }
    XTimerId id = XObject_startTimer(client, pollIntervalMs, XTimerType_CoarseTimer);
    if (id == XTIMER_INVALID_ID)
    {
        reply->m_request = NULL; // 解除接管：失败时request交还调用者释放，避免与deleteLater双重释放
        XModbusReply_deleteLater(reply);
        return NULL;
    }
    if (!client->m_poolMap)
    {
        client->m_poolMap = XHashMap_Create(XTimerId, XModbusReply*, Xsize_t_compare);
    }
    XHashMap_insert_base(client->m_poolMap, &id, &reply);
    return reply;
}

/**
 * @brief 辅助函数：创建并初始化 Reply 对象
 */
XModbusReply* XModbusClient_createReply(XModbusClient* client, const XModbusRequest* request, int serverAddress) {
    if (!client || !request || serverAddress < 0) {
        return NULL;
    }
    XModbusRequest* req = XModbusRequest_create_copy(request);
    if (!req) return NULL;
    XModbusReply* reply = XModbusClient_createReply_ref(client, req, serverAddress);
    if (!reply)
        XClassDelete(req);
    return reply;
}

XModbusReply* XModbusClient_createReply_move(XModbusClient* client, XModbusRequest* request, int serverAddress)
{
    if (!client || !request || serverAddress < 0) {
        return NULL;
    }
    XModbusRequest* req = XModbusRequest_create_move(request);
    if (!req)return NULL;
    XModbusReply* reply = XModbusClient_createReply_ref(client, req, serverAddress);
    if (!reply)
        XClassDelete(req);
    return reply;
}

XModbusReply* XModbusClient_createReply_ref(XModbusClient* client, XModbusRequest* request, int serverAddress)
{
    if (!client || !request || serverAddress < 0) {
        return NULL;
    }

    // 确定回复类型
    XModbusReply_ReplyType type = XModbusReply_Raw;
    XModbusPdu_FunctionCode fc = XModbusPdu_functionCode((const XModbusPdu*)request);

    if (fc == XModbusPdu_ReadCoils ||
        fc == XModbusPdu_ReadDiscreteInputs ||
        fc == XModbusPdu_ReadInputRegisters ||
        fc == XModbusPdu_ReadHoldingRegisters ||
        fc == XModbusPdu_WriteSingleCoil ||
        fc == XModbusPdu_WriteSingleRegister ||
        fc == XModbusPdu_WriteMultipleCoils ||
        fc == XModbusPdu_WriteMultipleRegisters ||
        fc == XModbusPdu_ReadWriteMultipleRegisters) {
        type = XModbusReply_Common;
    }

    // 创建 Reply 对象
    XModbusReply* reply = XModbusReply_create(type, serverAddress);
    if (!reply) return NULL;
    reply->m_request = request;
    return reply;
}

bool XModbusClient_cancelPoll(XModbusClient* client, XModbusReply* reply)
{
    if (!client || !reply ||!client->m_poolMap) {
        return false;
    }
    for_each_iterator(client->m_poolMap,XHashMap,it)
    {
        XPair* pair = XHashMap_iterator_data(&it);
        if (reply == XPair_Second(pair, XModbusReply*))
        {
            XObject_killTimer(client, XPair_First(pair, XTimerId));
            XHashMap_erase_base(client->m_poolMap, &it, NULL);
            return true;
        }
    }
    return false;
}

// --- Configuration Getters/Setters ---
size_t XModbusClient_timeout(const XModbusClient* client) {
    return client ? client->m_timeout : 1000;
}

void XModbusClient_setTimeout(XModbusClient* client, size_t newTimeout) {
    if (!client || client->m_timeout == newTimeout) return;
    client->m_timeout = newTimeout;
    XModbusClient_timeoutChanged_signal(client, newTimeout);
}

void XModbusClient_setSerialTransactions(XModbusClient* client, bool enable)
{
    if (!client || client->m_serialTransactions == enable) return;
    client->m_serialTransactions = enable;
    if (enable) {
        /* 队列仅在单事务模式开启期间存在（按需分配），关闭即销毁释放。 */
        /* 队列改为常驻（init 创建 / deinit 释放）：RTU 主站恒串行也复用本队列，
         * 不再依赖"单事务开关开启"才具备队列。开关只决定是否启用排队语义。 */
    } else {
        XModbusClient_serialQueueClear(client,
            XModbusDevice_TimeoutError, "single-transaction disabled");
        if (client->m_serialQueue) XVector_clear_base(client->m_serialQueue);
    }
}

bool XModbusClient_serialQueuePush(XModbusClient* client,
    struct XModbusRequest* ownedRequest, struct XModbusReply* reply,
    int serverAddress, XModbusRequestPriority priority)
{
    struct XModbusSerialSend item;
    size_t count;
    size_t i;
    size_t pos;
    if (!client || !client->m_serialQueue) return false;
    count = XVector_size_base(client->m_serialQueue);
    if (count >= XMODBUS_SERIAL_QUEUE_CAPACITY) return false;
    /* 有序插入（对齐 Qt QEventQueue::postEvent）：按优先级降序排列，
     * 同优先级保持 FIFO（插入到同优先级元素之后）。队列深度小，O(n) 定位可接受。 */
    pos = count;
    for (i = 0; i < count; ++i) {
        const struct XModbusSerialSend* e =
            (const struct XModbusSerialSend*)XVector_at_base(client->m_serialQueue, (int64_t)i);
        if (e && e->priority < priority) { pos = i; break; }
    }
    item.request = ownedRequest;
    item.reply = reply;
    item.serverAddress = serverAddress;
    item.priority = priority;
    return XVector_insert_2(client->m_serialQueue, (int64_t)pos, &item);
}

bool XModbusClient_serialQueuePop(XModbusClient* client,
    struct XModbusRequest** outRequest, struct XModbusReply** outReply,
    int* outServerAddress)
{
    struct XModbusSerialSend* slot;
    if (!client || !client->m_serialQueue) return false;
    if (XVector_size_base(client->m_serialQueue) <= 0) return false;
    /* 队头即最高优先级（同优先级 FIFO 由入队有序插入保证） */
    slot = (struct XModbusSerialSend*)XVector_front_base(client->m_serialQueue);
    if (!slot) return false;
    if (outRequest) *outRequest = slot->request;
    if (outReply) *outReply = slot->reply;
    if (outServerAddress) *outServerAddress = slot->serverAddress;
    slot->request = NULL;
    slot->reply = NULL;
    XVector_remove_base(client->m_serialQueue, 0, 1);
    return true;
}

int XModbusClient_serialQueueCount(const XModbusClient* client)
{
    if (!client || !client->m_serialQueue) return 0;
    return (int)XVector_size_base(client->m_serialQueue);
}

void XModbusClient_serialQueueClear(XModbusClient* client,
    XModbusDevice_Error error, const char* errorMsg)
{
    size_t count;
    size_t i;
    if (!client || !client->m_serialQueue) return;
    count = XVector_size_base(client->m_serialQueue);
    for (i = 0; i < count; ++i) {
        struct XModbusSerialSend* slot =
            (struct XModbusSerialSend*)XVector_at_base(client->m_serialQueue, (int64_t)i);
        if (!slot) continue;
        if (slot->reply) {
            XModbusReply_setError_2(slot->reply, error, errorMsg);
            XModbusReply_setState(slot->reply, XModbusReply_State_Timeout);
        }
        if (slot->request) XClassDelete(slot->request);
        slot->request = NULL;
        slot->reply = NULL;
    }
    XVector_clear_base(client->m_serialQueue);
}

bool XModbusClient_serialTransactions(const XModbusClient* client)
{
    return client ? client->m_serialTransactions != false : false;
}

int16_t XModbusClient_numberOfRetries(const XModbusClient* client) {
    return client ? client->m_numberOfRetries : 3;
}

void XModbusClient_setNumberOfRetries(XModbusClient* client, uint8_t number) {
    if (!client) return;
    client->m_numberOfRetries = number;
}
// ================== 自动重连配置 API ==================
bool XModbusClient_autoReconnect(const XModbusClient* client) {
    return client ? client->m_autoReconnect : false;
}
void XModbusClient_setAutoReconnect(XModbusClient* client, bool enabled) {
    if (!client) return;
    client->m_autoReconnect = enabled;

    // 如果禁用自动重连，停止正在进行的重连定时器
    if (!enabled && client->m_reconnectTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)client, client->m_reconnectTimer);
        client->m_reconnectTimer = XTIMER_INVALID_ID;
    }
}
size_t XModbusClient_reconnectInterval(const XModbusClient* client) {
    return client ? client->m_reconnectInterval : 1000;
}
void XModbusClient_setReconnectInterval(XModbusClient* client, size_t interval) {
    if (!client) return;
    client->m_reconnectInterval = interval;
}
int16_t XModbusClient_maxReconnectAttempts(const XModbusClient* client) {
    return client ? client->m_maxReconnectAttempts : -1;
}
void XModbusClient_setMaxReconnectAttempts(XModbusClient* client, int16_t attempts) {
    if (!client) return;
    client->m_maxReconnectAttempts = attempts;
}
int16_t XModbusClient_reconnectAttempts(const XModbusClient* client) {
    return client ? client->m_reconnectAttempts : 0;
}

// ================== 受保护的API实现（供子类调用）==================

bool XModbusClient_processResponse_base(XModbusClient* client, const XModbusResponse* response, XModbusDataUnit* data)
{
    if (!client || !XClassGetVtable(client))
        return false;
    return XClassGetVirtualFunc(client, EXModbusClient_ProcessResponse,
        bool(*)(XModbusClient*, const XModbusResponse*, XModbusDataUnit*))(client, response, data);
}

bool XModbusClient_processPrivateResponse_base(XModbusClient* client, const XModbusResponse* response, XModbusDataUnit* data)
{
    if (!client || !XClassGetVtable(client))
        return false;
    return XClassGetVirtualFunc(client, EXModbusClient_ProcessPrivateResponse,
        bool(*)(XModbusClient*, const XModbusResponse*, XModbusDataUnit*))(client, response, data);
}

// ================== 虚函数默认实现 ==================

 /**
  * @brief 默认 ProcessResponse 实现 - 处理标准Modbus响应
  */
static bool VXModbusClient_processResponse(XModbusClient* client, const XModbusResponse* response, XModbusDataUnit* data)
{
    (void)client;
    if (!response || !data) return false;

    XModbusPdu_FunctionCode fc = XModbusPdu_functionCode(&response->m_base);
    bool isException = XModbusPdu_isException(&response->m_base);

    // 处理异常响应
    if (isException) {
        return false;
    }

    const uint8_t* respData = XContainerDataAddr(((XModbusPdu*)response)->m_data);
    size_t respSize = XByteArray_size_base(((XModbusPdu*)response)->m_data);

    // =============== 读线圈响应 (FC 01) ===============
    if (fc == XModbusPdu_ReadCoils) {
        if (respSize < 1) return false;

        uint8_t byteCount = respData[0];
        if (byteCount == 0 || (size_t)(byteCount + 1) > respSize) return false;

        data->m_type = XModbusCoils;

        size_t bitCount = byteCount * 8;
        XModbusDataUnit_setValueCount(data, bitCount);

        size_t count = XModbusDataUnit_valueCount(data);
        size_t bitIndex = 0;
        for (int i = 1; i <= byteCount && bitIndex < count; i++) {
            uint8_t byteVal = respData[i];
            for (int j = 0; j < 8 && bitIndex < count; j++) {
                XModbusDataUnit_setValue(data, bitIndex, (byteVal >> j) & 1);
                bitIndex++;
            }
        }
        return true;
    }

    // =============== 读离散输入响应 (FC 02) ===============
    if (fc == XModbusPdu_ReadDiscreteInputs) {
        if (respSize < 1) return false;

        uint8_t byteCount = respData[0];
        if (byteCount == 0 || (size_t)(byteCount + 1) > respSize) return false;

        data->m_type = XModbusDiscreteInputs;

        size_t bitCount = byteCount * 8;
        XModbusDataUnit_setValueCount(data, bitCount);

        size_t count = XModbusDataUnit_valueCount(data);
        size_t bitIndex = 0;
        for (int i = 1; i <= byteCount && bitIndex < count; i++) {
            uint8_t byteVal = respData[i];
            for (int j = 0; j < 8 && bitIndex < count; j++) {
                XModbusDataUnit_setValue(data, bitIndex, (byteVal >> j) & 1);
                bitIndex++;
            }
        }
        return true;
    }

    // =============== 读保持寄存器响应 (FC 03) ===============
    if (fc == XModbusPdu_ReadHoldingRegisters) {
        if (respSize < 1) return false;

        uint8_t byteCount = respData[0];
        if (byteCount % 2 != 0 || (size_t)(byteCount + 1) > respSize) return false;

        data->m_type = XModbusHoldingRegisters;

        size_t regCount = byteCount / 2;
        XModbusDataUnit_setValueCount(data, regCount);

        for (size_t i = 0; i < regCount; i++) {
            uint16_t reg = readUint16BE(respData, 1 + i * 2);
            XModbusDataUnit_setValue(data, i, reg);
        }
        return true;
    }

    // =============== 读输入寄存器响应 (FC 04) ===============
    if (fc == XModbusPdu_ReadInputRegisters) {
        if (respSize < 1) return false;

        uint8_t byteCount = respData[0];
        if (byteCount % 2 != 0 || (size_t)(byteCount + 1) > respSize) return false;

        data->m_type = XModbusInputRegisters;

        size_t regCount = byteCount / 2;
        XModbusDataUnit_setValueCount(data, regCount);

        for (size_t i = 0; i < regCount; i++) {
            uint16_t reg = readUint16BE(respData, 1 + i * 2);
            XModbusDataUnit_setValue(data, i, reg);
        }
        return true;
    }

    // =============== 写单个线圈响应 (FC 05) ===============
    if (fc == XModbusPdu_WriteSingleCoil) {
        // 标准响应：Address(2) + Value(2)，共 4 字节
        // 简化响应：Address(2) + Value(1)，共 3 字节
        if (respSize < 3) return false;

        uint16_t address = readUint16BE(respData, 0);
        uint16_t value;

        if (respSize >= 4) {
            // 标准响应
            value = readUint16BE(respData, 2);
        }
        else {
            // 简化响应：1 字节 Value
            value = (respData[2] == 0xFF) ? 0xFF00 : 0x0000;
        }

        data->m_type = XModbusCoils;
        XModbusDataUnit_setStartAddress(data, address);
        XModbusDataUnit_setValueCount(data, 1);
        XModbusDataUnit_setValue(data, 0, (value == 0xFF00) ? 1 : 0);
        return true;
    }

    // =============== 写单个寄存器响应 (FC 06) ===============
    if (fc == XModbusPdu_WriteSingleRegister) {
        if (respSize < 4) return false;

        uint16_t address = readUint16BE(respData, 0);
        uint16_t value = readUint16BE(respData, 2);

        data->m_type = XModbusHoldingRegisters;
        XModbusDataUnit_setStartAddress(data, address);
        XModbusDataUnit_setValueCount(data, 1);
        XModbusDataUnit_setValue(data, 0, value);
        return true;
    }

    // =============== 写多个线圈响应 (FC 15) ===============
    if (fc == XModbusPdu_WriteMultipleCoils) {
        if (respSize < 4) return false;

        uint16_t address = readUint16BE(respData, 0);
        uint16_t quantity = readUint16BE(respData, 2);

        data->m_type = XModbusCoils;
        XModbusDataUnit_setStartAddress(data, address);
        XModbusDataUnit_setValueCount(data, quantity);
        return true;
    }

    // =============== 写多个寄存器响应 (FC 16) ===============
    if (fc == XModbusPdu_WriteMultipleRegisters) {
        if (respSize < 4) return false;

        uint16_t address = readUint16BE(respData, 0);
        uint16_t quantity = readUint16BE(respData, 2);

        data->m_type = XModbusHoldingRegisters;
        XModbusDataUnit_setStartAddress(data, address);
        XModbusDataUnit_setValueCount(data, quantity);
        return true;
    }

    // =============== 读写多个寄存器响应 (FC 23) ===============
    if (fc == XModbusPdu_ReadWriteMultipleRegisters) {
        if (respSize < 1) return false;

        uint8_t byteCount = respData[0];
        if (byteCount % 2 != 0 || (size_t)(byteCount + 1) > respSize) return false;

        data->m_type = XModbusHoldingRegisters;

        size_t regCount = byteCount / 2;
        XModbusDataUnit_setValueCount(data, regCount);

        for (size_t i = 0; i < regCount; i++) {
            uint16_t reg = readUint16BE(respData, 1 + i * 2);
            XModbusDataUnit_setValue(data, i, reg);
        }
        return true;
    }

    // =============== 非标准功能码，委托给私有响应处理 ===============
    return XModbusClient_processPrivateResponse_base(client, response, data);
}

/**
 * @brief 默认 ProcessPrivateResponse 实现 - 处理自定义/私有功能码
 */
static bool VXModbusClient_processPrivateResponse(XModbusClient* client, const XModbusResponse* response, XModbusDataUnit* data)
{
    (void)client; (void)response; (void)data;
    // 基类不处理私有响应
    return false;
}

// ================== 信号 ==================
void* XModbusClient_timeoutChanged_signal(XModbusClient* client, int newTimeout) {
    XEmitSignal(client, XModbusClient_timeoutChanged_signal,
        XVarList_Create(XVar(int, newTimeout)),
        NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void XModbusClient_timeoutTimerStop(XModbusClient* client)
{
    if (!client)return;
    if (client->m_timeoutTimer != XTIMER_INVALID_ID) 
    {
        XObject_killTimer((XObject*)client, client->m_timeoutTimer);
        client->m_timeoutTimer = XTIMER_INVALID_ID;
    }
}

void XModbusClient_timeoutTimerStart(XModbusClient* client)
{
    if (!client)return;
    XModbusClient_timeoutTimerStop(client);
    client->m_timeoutTimer = XObject_startTimer((XObject*)client,
        XModbusClient_timeout(client), XTimerType_CoarseTimer);
    /* [485 长稳 2026-12-01] 注册失败（fd 表/时间轮资源耗尽）必须显式留痕：
     * 调用方（RTU 的 startRequestReply）据此把在途 reply 立即收口，避免
     * 「已写上线、永不超时」的单飞永久卡死。 */
    if (client->m_timeoutTimer == XTIMER_INVALID_ID)
        XPrintf("[XModbusClient] 请求超时定时器注册失败（定时器资源耗尽）\n");
}

void XModbusClient_reconnectTimerStop(XModbusClient* client)
{
    if (!client)return;
    if (client->m_reconnectTimer != XTIMER_INVALID_ID)
    {
        XObject_killTimer((XObject*)client, client->m_reconnectTimer);
        client->m_reconnectTimer = XTIMER_INVALID_ID;
    }
}

void XModbusClient_reconnectTimerStart(XModbusClient* client)
{
    if (!client)return;
    XModbusClient_reconnectTimerStop(client);
    client->m_reconnectTimer = XObject_startTimer((XObject*)client,
        XModbusClient_reconnectInterval(client), XTimerType_CoarseTimer);
    //XPrintf("reconnectTimer:%d\n", client->m_reconnectTimer);
}

#endif /* XMODBUS_CLIENT_ON */
#endif /* XMODBUS_ON */
#endif /* XPROTOCOL_ON */
