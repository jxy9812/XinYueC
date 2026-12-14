/**
 * @file       XCanIoModule.c
 * @brief      中盛 CAN IO 模块驱动实现（组合模式：XObject + 借用 XCanBusDevice）。
 * @details    事件驱动收帧：构造时订阅设备的 framesReceived 信号，按
 *             「功能码 + 地址」过滤本模块帧，更新 48 通道缓存并发射
 *             relayStateChanged / inputStateChanged 信号（主动上传与读响应
 *             共用此链路）。同步便捷读 = 发请求 + 泵事件等缓存版本号前进
 *             （响应帧由订阅槽消费，拷出缓存；超时即失败，阻塞调用线程）。
 *             发送 ID：标准帧 = (功能码<<8)|地址；扩展帧 = (0xAA<<16)|
 *             (功能码<<8)|地址（m_useExtended 选择，收发双向同规则）。
 */
#include "XCanIoModule.h"
#include "XMemory.h"
#include "XVarList.h"
#include "XDateTime.h"
#include "XByteArray.h"
#include "XCoreApplication.h"
#include "XThread.h"
#include <string.h>

/* ==========================================================================
 * 内部辅助
 * ========================================================================== */

/* 标准 / 扩展两种帧 ID 的期望值 */
static uint32_t ioStdId(uint8_t func, uint8_t addr)
{
    return ((uint32_t)func << 8) | addr;
}

static uint32_t ioExtId(uint8_t func, uint8_t addr)
{
    return (0xAAu << 16) | ((uint32_t)func << 8) | addr;
}

/* 帧是否为本模块（func+addr）的报文：标准/扩展帧都认 */
static bool ioFrameMatches(const XCanBusFrame* frame, uint8_t func, uint8_t addr)
{
    uint32_t id = XCanBusFrame_frameId(frame);
    if (XCanBusFrame_hasExtendedFrameFormat(frame))
        return id == ioExtId(func, addr);
    return id == ioStdId(func, addr);
}

/* 构造一帧协议请求（data 为完整 8 数据字节，可为 NULL=全 0） */
static XCanBusFrame* ioMakeFrame(XCanIoModule* self, uint8_t func, const uint8_t data[XCANIOMODULE_DATA_LEN])
{
    XCanBusFrame* frame = XCanBusFrame_create(XCanBusFrame_DataFrame);
    uint8_t payload[XCANIOMODULE_DATA_LEN];
    if (!frame) return NULL;
    XCanBusFrame_setExtendedFrameFormat(frame, self->m_useExtended);
    XCanBusFrame_setFrameId(frame, self->m_useExtended
                                       ? ioExtId(func, self->m_address)
                                       : ioStdId(func, self->m_address));
    XMemset(payload, 0, sizeof(payload));
    if (data) XMemcpy(payload, data, XCANIOMODULE_DATA_LEN);
    XCanBusFrame_setPayload(frame, payload, sizeof(payload));
    return frame;
}

/* 从帧载荷提取 48 通道位图（前 6 字节） */
static void ioExtractBitmap(const XCanBusFrame* frame, XCanIoBitmap* out)
{
    const XByteArray* payload = XCanBusFrame_payload_const(frame);
    size_t i;
    XMemset(out, 0, sizeof(*out));
    if (!payload) return;
    for (i = 0u; i < XCANIOMODULE_CHANNEL_BYTES; ++i) {
        if (i >= XByteArray_size_base(payload)) break;
        out->m_bytes[i] = XByteArray_at_base(payload, i);
    }
}

/* 某功能码对应的缓存版本号（同步读等待"版本号前进"的判据） */
static uint32_t ioCacheSeq(const XCanIoModule* self, uint8_t func)
{
    if (func == 0x03u) return self->m_inputSeq;
    if (func == 0x04u) return self->m_paramSeq;
    return self->m_relaySeq;
}

/* ==========================================================================
 * 位图值类型 API（48 通道 = 6 字节，通道 1 = 字节 0 的 Bit0）
 * ========================================================================== */
void XCanIoBitmap_init(XCanIoBitmap* bitmap)
{
    if (bitmap) XMemset(bitmap, 0, sizeof(*bitmap));
}

bool XCanIoBitmap_setChannel(XCanIoBitmap* bitmap, uint32_t channel, bool on)
{
    uint32_t idx;
    uint8_t bit;
    if (!bitmap || channel < 1u ||
        channel > (uint32_t)(XCANIOMODULE_CHANNEL_BYTES * 8u))
        return false;
    idx = (channel - 1u) / 8u;
    bit = (uint8_t)(1u << ((channel - 1u) % 8u));
    if (on)
        bitmap->m_bytes[idx] = (uint8_t)(bitmap->m_bytes[idx] | bit);
    else
        bitmap->m_bytes[idx] = (uint8_t)(bitmap->m_bytes[idx] & (uint8_t)~bit);
    return true;
}

bool XCanIoBitmap_channel(const XCanIoBitmap* bitmap, uint32_t channel)
{
    if (!bitmap || channel < 1u ||
        channel > (uint32_t)(XCANIOMODULE_CHANNEL_BYTES * 8u))
        return false;
    return (bitmap->m_bytes[(channel - 1u) / 8u] >> ((channel - 1u) % 8u)) & 0x01u;
}

/* ==========================================================================
 * 信号定义（无参形态：状态经成员缓存读取）
 * ========================================================================== */
void* XCanIoModule_relayStateChanged_signal(XCanIoModule* self, const XCanIoBitmap* relays)
{
    (void)relays;
    XEmitSignal(self, XCanIoModule_relayStateChanged_signal, NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XCanIoModule_inputStateChanged_signal(XCanIoModule* self, const XCanIoBitmap* inputs)
{
    (void)inputs;
    XEmitSignal(self, XCanIoModule_inputStateChanged_signal, NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XCanIoModule_errorOccurred_signal(XCanIoModule* self, const char* message)
{
    /* 一期无参形态：错误文本暂不经信号传递（同步 API 返回 false 已表意） */
    (void)message;
    XEmitSignal(self, XCanIoModule_errorOccurred_signal, NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

/* ==========================================================================
 * framesReceived 分发（每设备单消费者）：
 * 同一设备的全部模块连同一个静态 trampoline（ioDispatchSlot）——第一个
 * 运行的槽抽干队列，按 parent-children 遍历把每帧交付给匹配的模块；
 * 后续槽看到空队列自然空转。这是「多模块共享设备互不抢帧」的实现点
 * （各模块各自抽干队列会互相吃帧，2026-12-04 实锅口径）。
 * 版本号随缓存刷新 +1——同步读（ioReadBlocking）以版本号前进为
 * "响应已被槽消费"的判据。
 * ========================================================================== */

/** 单次分发快照的模块数上限（单设备挂 >16 个模块时超出部分等下一帧分发）。 */
#define IO_DISPATCH_CHILD_CAP 16

/* 单帧交付给一个模块：按「功能码+地址+帧格式」过滤后刷新缓存并发信号 */
static void ioProcessFrame(XCanIoModule* self, const XCanBusFrame* frame)
{
    if (!self || !self->m_device) return;
    /* 继电器读响应(0x02)/写回读(0x01)/主动上报 均刷新继电器缓存；
     * 输入读响应(0x03)/主动输入上报 刷新输入缓存；参数响应(0x04) 按
     * 子码刷新地址/波特率码缓存（回环自测时回显字节为 0，不合法，
     * 不采纳——否则地址被清 0 后本模块帧永远匹配不上）。 */
    if (ioFrameMatches(frame, 0x01u, self->m_address) ||
        ioFrameMatches(frame, 0x02u, self->m_address)) {
        ioExtractBitmap(frame, &self->m_relays);
        ++self->m_relaySeq;
        XCanIoModule_relayStateChanged_signal(self, &self->m_relays);
    } else if (ioFrameMatches(frame, 0x03u, self->m_address)) {
        ioExtractBitmap(frame, &self->m_inputs);
        ++self->m_inputSeq;
        XCanIoModule_inputStateChanged_signal(self, &self->m_inputs);
    } else if (ioFrameMatches(frame, 0x04u, self->m_address)) {
        const XByteArray* pl = XCanBusFrame_payload_const(frame);
        if (pl && XByteArray_size_base(pl) > 1u) {
            uint8_t sub = XByteArray_at_base(pl, 0);
            uint8_t value = XByteArray_at_base(pl, 1);
            if (sub == (uint8_t)XCanIoModuleParam_ReadAddress) {
                if (value != 0u) self->m_address = value; /* 0 非法不采纳 */
            } else if (sub == (uint8_t)XCanIoModuleParam_ReadBaud) {
                if (value != 0u) self->m_baudCode = value;
            }
        }
        ++self->m_paramSeq;
    }
}

static void ioDispatchSlot(XObject* receiver, XVarList* args)
{
    /* 槽第一参是「接收者」不是「发送者」（连接为 设备→模块）：receiver 是
     * 本次派发命中的模块对象，设备经模块成员 m_device 取——XCanOpenMaster
     * 收帧槽同款口径。receiver 当设备用 = framesAvailable(垃圾指针) AV
     * （2026-12-04 xcanio 段错误实锅，cdb 栈定位）。 */
    XCanIoModule* self = (XCanIoModule*)receiver;
    XCanBusDevice* dev;
    XCanIoModule* snap[IO_DISPATCH_CHILD_CAP];
    const XVector* kids;
    size_t i, count;
    int n = 0;
    (void)args;
    if (!self || !self->m_device) return;
    dev = self->m_device;
    if (XCanBusDevice_framesAvailable(dev) == 0) return; /* 后续连接的空转出口 */
    kids = XObject_children((XObject*)dev);
    if (!kids) return;
    count = XVector_size_base(kids);
    for (i = 0u; i < count && n < IO_DISPATCH_CHILD_CAP; ++i) {
        XObject* child = *(XObject**)XVector_at_base(kids, i);
        /* 严格同类判定（vtable 指针相等）：只交付 XCanIoModule 实例 */
        if (child && XClassGetVtable(child) == XCanIoModule_class_init())
            snap[n++] = (XCanIoModule*)child;
    }
    while (XCanBusDevice_framesAvailable(dev) > 0) {
        XCanBusFrame* frame = XCanBusDevice_readFrame(dev);
        if (!frame) break;
        for (i = 0u; i < (size_t)n; ++i)
            ioProcessFrame(snap[i], frame);
        XCanBusFrame_delete(frame);
    }
}

/* ==========================================================================
 * 同步便捷读（缓存+版本号机制）：发请求 → 泵事件等 framesReceived 槽把
 * 响应刷进对应缓存（版本号前进 = 响应已被槽消费）→ 拷出缓存。
 * 不经队列取帧：订阅槽会抽干队列刷新缓存，队列侧永远看不到本模块响应帧
 * （2026-12-04 实锅）。阻塞调用线程：等待期间 processEvents 驱动收帧泵。
 */
static bool ioReadBlocking(XCanIoModule* self, uint8_t func, uint8_t reqData,
                           XCanIoBitmap* out, uint8_t* outByte, int32_t timeoutMs)
{
    uint8_t payload[XCANIOMODULE_DATA_LEN] = { reqData, 0, 0, 0, 0, 0, 0, 0 };
    XCanBusFrame* req;
    uint32_t seq0;
    int64_t deadline;
    int64_t lastSendMs;
    if (!self || !self->m_device) return false;
    req = ioMakeFrame(self, func, payload);
    if (!req) return false;
    if (!XCanBusDevice_writeFrame(self->m_device, req)) {
        XCanBusFrame_delete(req);
        return false;
    }
    XCanBusFrame_delete(req);

    seq0 = ioCacheSeq(self, func);
    deadline = XDateTime_currentMSecsSinceEpoch() +
               (timeoutMs < 0 ? (int64_t)0x7FFFFFFF : (int64_t)timeoutMs);
    lastSendMs = XDateTime_currentMSecsSinceEpoch();
    for (;;) {
        if (ioCacheSeq(self, func) != seq0) {
            /* 响应已被槽消费：拷缓存出参 */
            if (out) {
                *out = (func == 0x03u) ? self->m_inputs : self->m_relays;
            }
            if (outByte && func == 0x04u) {
                *outByte = (reqData == (uint8_t)XCanIoModuleParam_ReadAddress)
                               ? self->m_address
                               : self->m_baudCode;
            }
            return true;
        }
        if (XDateTime_currentMSecsSinceEpoch() >= deadline) return false;
        /* [2026-12-05 实机口径] 模块应答间歇性（多帧背靠背时偶发丢失）：
         * 每 600ms 重发一次请求，直到窗口关闭——比单发干等的成功率高出
         * 一个量级（真机 8 路走灯回读全靠它转绿）。 */
        if (XDateTime_currentMSecsSinceEpoch() - lastSendMs >= 600) {
            XCanBusFrame* again = ioMakeFrame(self, func, payload);
            if (again) {
                (void)XCanBusDevice_writeFrame(self->m_device, again);
                XCanBusFrame_delete(again);
            }
            lastSendMs = XDateTime_currentMSecsSinceEpoch();
        }
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        XThread_msleep(5);
    }
}

/* ==========================================================================
 * 类四件套与生命周期
 * ========================================================================== */
XVtable* XCanIoModule_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XCanIoModule)
    XVTABLE_INHERIT_XCLASS(XObject);
    /* 重载析构（XCanOpenMaster 同款）：XClassDelete 经 vtable 调 deinit
     * （解除信号订阅 + 摘父子关系）再释放——不注册则 delete 跳过反初始化，
     * 设备侧残留已释放对象的连接（UAF） */
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, XCanIoModule_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(XCanIoModule);
    return XVTABLE_DEFAULT;
}

void XCanIoModule_init(XCanIoModule* self)
{
    if (!self) return;
    XMemset(((XObject*)self) + 1, 0, sizeof(*self) - sizeof(XObject));
    XObject_init((XObject*)self);
    XClassGetVtable(self) = XCanIoModule_class_init();
    self->m_device = NULL;
    self->m_address = 1u;
    self->m_baudCode = (uint8_t)XCanIoModuleBaud_250k;
    self->m_useExtended = false;
    self->m_connected = false;
}

XCanIoModule* XCanIoModule_create(XCanBusDevice* device, uint8_t address)
{
    XCanIoModule* self;
    if (!device || address == 0u || address > XCANIOMODULE_ADDR_MAX) return NULL;
    self = (XCanIoModule*)XMemory_malloc(sizeof(XCanIoModule), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XCanIoModule_init(self);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, true);
    self->m_device = device;
    self->m_address = address;
    /* 挂为设备子对象：分发的 children 遍历依赖它（Qt 对象树惯例） */
    XObject_setParent((XObject*)self, (XObject*)device);
    /* 订阅设备帧接收信号（连接前后均可订阅；信号连接与设备连接无关）。
     * 所有模块连同一个 ioDispatchSlot——每设备单消费者分发，见其注释。 */
    if (!XObject_connect((XObject*)device,
                         XSignal(XCanBusDevice_framesReceived_signal),
                         (XObject*)self, ioDispatchSlot, XConnectionType_Auto)) {
        XCanIoModule_deinit(self);
        return NULL;
    }
    self->m_connected = true;
    return self;
}

void XCanIoModule_deinit(XCanIoModule* self)
{
    if (!self) return;
    if (self->m_device && self->m_connected) {
        XObject_disconnect((XObject*)self->m_device,
                           XSignal(XCanBusDevice_framesReceived_signal),
                           (XObject*)self, ioDispatchSlot);
        self->m_connected = false;
    }
    XObject_setParent((XObject*)self, NULL);
    /* 基类收尾（XCanBusDevice/XCanOpenMaster 同款）：XClassDeinit 只调最派生
     * 的 EXClass_Deinit 槽、无自动基类链——缺这行则惰性创建的信号槽管理器
     * （首次参与信号连接时簿记建档，含 signalMap/连接表）永不释放，
     * 每对象漏 ~400B 且挂在里面的自连接信号/连接一起漏（2026-12-05 内存
     * 长跑实测：build-delete 循环泄漏 0.4KB/轮，liveHeap 曲线锁定）。 */
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

/* ==========================================================================
 * 协议 API
 * ========================================================================== */
bool XCanIoModule_writeRelays(XCanIoModule* self, const XCanIoBitmap* relays, int32_t timeoutMs)
{
    uint8_t payload8[XCANIOMODULE_DATA_LEN] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    XCanBusFrame* req;
    bool ok;
    (void)timeoutMs;
    if (!self || !self->m_device || !relays) return false;
    XMemcpy(payload8, relays->m_bytes, XCANIOMODULE_CHANNEL_BYTES);
    req = ioMakeFrame(self, 0x01u, payload8);
    if (!req) return false;
    ok = XCanBusDevice_writeFrame(self->m_device, req);
    XCanBusFrame_delete(req);
    if (ok) {
        self->m_relays = *relays;
        ++self->m_relaySeq; /* 本地乐观更新也计版本（与槽刷新同源） */
        XCanIoModule_relayStateChanged_signal(self, &self->m_relays);
    }
    return ok;
}

bool XCanIoModule_writeRelays8(XCanIoModule* self, uint8_t mask, int32_t timeoutMs)
{
    XCanIoBitmap bitmap;
    XCanIoBitmap_init(&bitmap);
    bitmap.m_bytes[0] = mask;
    return XCanIoModule_writeRelays(self, &bitmap, timeoutMs);
}

bool XCanIoModule_readRelays(XCanIoModule* self, XCanIoBitmap* relays, int32_t timeoutMs)
{
    return ioReadBlocking(self, 0x02u, 0x00u, relays, NULL, timeoutMs);
}

bool XCanIoModule_readInputs(XCanIoModule* self, XCanIoBitmap* inputs, int32_t timeoutMs)
{
    return ioReadBlocking(self, 0x03u, 0x00u, inputs, NULL, timeoutMs);
}

bool XCanIoModule_readAddress(XCanIoModule* self, uint8_t* address, int32_t timeoutMs)
{
    return ioReadBlocking(self, 0x04u, 0xA1u, NULL, address, timeoutMs);
}

bool XCanIoModule_readBaudCode(XCanIoModule* self, uint8_t* baudCode, int32_t timeoutMs)
{
    return ioReadBlocking(self, 0x04u, 0xA2u, NULL, baudCode, timeoutMs);
}

bool XCanIoModule_writeAddress(XCanIoModule* self, uint8_t newAddress, int32_t timeoutMs)
{
    uint8_t payload[XCANIOMODULE_DATA_LEN] = { 0xB1u, newAddress, 0, 0, 0, 0, 0, 0 };
    XCanBusFrame* req;
    bool ok;
    (void)timeoutMs;
    if (!self || !self->m_device) return false;
    if (newAddress == 0u || newAddress > XCANIOMODULE_ADDR_MAX) return false;
    req = ioMakeFrame(self, 0x04u, payload);
    if (!req) return false;
    ok = XCanBusDevice_writeFrame(self->m_device, req);
    XCanBusFrame_delete(req);
    if (ok) self->m_address = newAddress;
    return ok;
}

bool XCanIoModule_writeBaudCode(XCanIoModule* self, XCanIoModuleBaud baudCode, int32_t timeoutMs)
{
    uint8_t payload[XCANIOMODULE_DATA_LEN] = { 0xB2u, (uint8_t)baudCode, 0, 0, 0, 0, 0, 0 };
    XCanBusFrame* req;
    bool ok;
    (void)timeoutMs;
    if (!self || !self->m_device) return false;
    req = ioMakeFrame(self, 0x04u, payload);
    if (!req) return false;
    ok = XCanBusDevice_writeFrame(self->m_device, req);
    XCanBusFrame_delete(req);
    return ok;
}

bool XCanIoModule_writeUploadInterval(XCanIoModule* self, uint16_t intervalMs, int32_t timeoutMs)
{
    /* 手册 §2.3.3 示例：10ms = 0x00 0x0A——字节 2=高 8 位、字节 3=低 8 位
     * （大端）。此前按小端发 100ms 实际被模块解释为 25.6s（iofull 实锅）。 */
    uint8_t payload[XCANIOMODULE_DATA_LEN] = {
        0xB3u, (uint8_t)((intervalMs >> 8) & 0xFFu), (uint8_t)(intervalMs & 0xFFu), 0, 0, 0, 0, 0
    };
    XCanBusFrame* req;
    bool ok;
    (void)timeoutMs;
    if (!self || !self->m_device) return false;
    req = ioMakeFrame(self, 0x04u, payload);
    if (!req) return false;
    ok = XCanBusDevice_writeFrame(self->m_device, req);
    XCanBusFrame_delete(req);
    return ok;
}
