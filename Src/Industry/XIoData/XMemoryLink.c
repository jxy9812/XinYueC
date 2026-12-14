/**
 * @file       XMemoryLink.c
 * @brief      进程内内存链路实现：XIoLink 的参考实现（只搬字节）。
 * @details    [2026-12-06 XIoData 第 4 代] 一条「总线」就是几块内存缓冲：
 *             Bind 登记一块缓冲；Read 从缓冲回数据；Write 把数据记进写记录
 *             环（可选拷回缓冲模拟设备回读）；SetSchedule 只记录周期不做
 *             任何采集。它证明实现一条链路不需要任何协议知识，也不需要
 *             include XIoDataGroup.h——链路与核心的唯一通道是
 *             XIoLink_emitEvent 发事件（见 XIoLink_Protected.h）。
 *
 *             [完成时机] 缺省当场完成（Write 槽返回前就发 WriteDone）——
 *             这是全异步契约要兜住的场景：通道组保证对外的信号仍晚于受理
 *             调用返回。XMemoryLink_setWriteDelayMs 非 0 时起一次性定时器
 *             延后落定（XObject_startTimer 是重复型，槽里先 killTimer）。
 *             起不来定时器也必须兑现「每个受理的请求号恰好落定一次」：
 *             退化为当场落定。
 *
 *             [虚槽登记] 分派是平表按索引取函数：XIoLink_*_base 入口查的是
 *             EXIoLink_* 槽位，所以本类在 class_init 里重载父类槽位
 *             （同 XIoContractCheck.c 里 XDummyLink 的惯用法）。头文件里
 *             重锚定的 EXMemoryLink_* 枚举只用于计算栈表容量，不用于分派。
 *
 *             线程模型：与框架一致单线程事件循环。
 */
#include "XMemoryLink.h"

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

#include <string.h>
#include "XIoLink_Protected.h"
#include "XVector.h"
#include "XDateTime.h"

/* ==================== 内部数据结构 ==================== */

/** @brief 一条已登记的块：缓冲 + SetSchedule 记录的调度口径。 */
typedef struct XMemoryLinkBlock {
    uint16_t m_id;                            /**< 块 id。 */
    uint16_t m_byteLen;                       /**< 块字节数（Bind 时定死）。 */
    uint32_t m_periodMs;                      /**< 记录的刷新周期（不驱动采集）。 */
    uint8_t m_scheduled;                      /**< 1 = 周期采集已启用（只记录）。 */
    uint8_t m_buf[XMEMORYLINK_MAX_BLOCK_BYTES]; /**< 块缓冲。 */
} XMemoryLinkBlock;

/** @brief 一条写记录：头 + 数据副本。槽位预分配，地址恒定。 */
typedef struct XMemoryLinkWriteRec {
    XIoWriteData m_head;                      /**< 写单元头；m_data 指向本记录 m_data。 */
    uint8_t m_data[XMEMORYLINK_MAX_BLOCK_BYTES]; /**< 数据副本（受理时的 m_data 只在槽返回前有效）。 */
} XMemoryLinkWriteRec;

/** @brief 一个在途请求：延迟落定的写。 */
typedef struct XMemoryLinkInFlight {
    uint32_t m_reqId;                         /**< 请求号。 */
    uint16_t m_blockId;                       /**< 目标块 id（落定事件要带上）。 */
    XTimerId m_timerId;                       /**< 一次性定时器；落定/取消/停链路时注销。 */
} XMemoryLinkInFlight;

/* ==================== 内部辅助 ==================== */

/**
 * @brief XVector 元素数。
 * @note  XVector_size 宏展开到 XContainer_size_base(const XContainer*)，
 *        直接传 XVector* 会吃 C4133；这里统一做显式上行转换。
 */
static size_t memLinkVecSize(const XVector* v)
{
    if (!v) return 0u;
    return XVector_size_base((const XContainer*)v);
}

/**
 * @brief 按块 id 找块条目。
 * @param self 链路（内部一律用非 const 视图；公开查询 API 的 const 只是契约口径）。
 * @param blockId 块 id。
 * @return 块条目指针（借用，指向块表内）；未知块返回 NULL。
 */
static XMemoryLinkBlock* memLinkBlockAt(XMemoryLink* self, uint16_t blockId)
{
    XVector* table;
    size_t i;
    size_t n;

    if (!self) return NULL;
    table = (XVector*)self->m_blocks;
    if (!table) return NULL;
    n = memLinkVecSize(table);
    for (i = 0; i < n; ++i) {
        XMemoryLinkBlock* b = (XMemoryLinkBlock*)XVector_at_base(table, (int64_t)i);
        if (b && b->m_id == blockId) return b;
    }
    return NULL;
}

/**
 * @brief 发一块 BlockData 事件：m_len 恒等于块声明字节数（链路义务）。
 * @note  m_data 借用块缓冲，接收方要留自己拷；发完即可复用缓冲。
 */
static void memLinkEmitBlockData(XMemoryLink* self, const XMemoryLinkBlock* b)
{
    XIoLinkEvent ev;

    if (!self || !b) return;
    memset(&ev, 0, sizeof(ev));
    ev.m_type = XIoLinkEvent_BlockData;
    ev.m_blockId = b->m_id;
    ev.m_status = (int)XIoStatus_Ok;
    ev.m_data = b->m_buf;
    ev.m_len = (uint32_t)b->m_byteLen;
    ev.m_timestampMs = (uint64_t)XDateTime_currentMSecsSinceEpoch();
    XIoLink_emitEvent(&self->m_base, &ev);
}

/** @brief 发一次写落定事件。 */
static void memLinkEmitWriteDone(XMemoryLink* self, uint32_t reqId, uint16_t blockId,
                                 int status, int32_t nativeError)
{
    XIoLinkEvent ev;

    if (!self) return;
    memset(&ev, 0, sizeof(ev));
    ev.m_type = XIoLinkEvent_WriteDone;
    ev.m_reqId = reqId;
    ev.m_blockId = blockId;
    ev.m_status = status;
    ev.m_nativeError = nativeError;
    XIoLink_emitEvent(&self->m_base, &ev);
}

/** @brief 发一次显式读结束事件（数据已先经 BlockData 送达）。 */
static void memLinkEmitReadDone(XMemoryLink* self, uint32_t reqId, uint16_t blockId, int status)
{
    XIoLinkEvent ev;

    if (!self) return;
    memset(&ev, 0, sizeof(ev));
    ev.m_type = XIoLinkEvent_ReadDone;
    ev.m_reqId = reqId;
    ev.m_blockId = blockId;
    ev.m_status = status;
    XIoLink_emitEvent(&self->m_base, &ev);
}

/**
 * @brief 写窗口校验：只认契约的两种形态，其余一律不受理（fail-closed）。
 * @param b 目标块条目。
 * @param d 写单元。
 * @return 受理 true。
 */
static bool memLinkWriteFits(const XMemoryLinkBlock* b, const XIoWriteData* d)
{
    if (!b || !d) return false;
    if (!d->m_data || d->m_len == 0u) return false;
    if (d->m_len > (uint32_t)XMEMORYLINK_MAX_BLOCK_BYTES) return false;
    if (d->m_bitLength == 0u) return false;
    /* 位窗口必须整个落在块内 */
    if ((uint64_t)d->m_bitOffset + (uint64_t)d->m_bitLength >
        (uint64_t)b->m_byteLen * 8u) {
        return false;
    }
    if (d->m_bitLength == 1u) return true;   /* 单位写：写块内第 m_bitOffset 位 */
    /* 整段写：位偏移与位长都是 8 的倍数，且位长 == 字节数 × 8 */
    if ((d->m_bitOffset % 8u) != 0u) return false;
    if ((d->m_bitLength % 8u) != 0u) return false;
    if (d->m_len != d->m_bitLength / 8u) return false;
    return true;
}

/**
 * @brief 把写单元应用到块缓冲（m_writeEcho 开启时模拟设备收到写）。
 * @note  单位写只改那一位；整段写整块拷。窗口合法性已由 memLinkWriteFits 保证。
 */
static void memLinkApplyWrite(XMemoryLinkBlock* b, const XIoWriteData* d)
{
    uint32_t byteIdx;
    uint8_t mask;

    if (!b || !d) return;
    if (d->m_bitLength == 1u) {
        byteIdx = d->m_bitOffset / 8u;
        mask = (uint8_t)(1u << (d->m_bitOffset % 8u));
        if (d->m_data[0] & 0x01u)
            b->m_buf[byteIdx] = (uint8_t)(b->m_buf[byteIdx] | mask);
        else
            b->m_buf[byteIdx] = (uint8_t)(b->m_buf[byteIdx] & (uint8_t)~mask);
        return;
    }
    memcpy(b->m_buf + d->m_bitOffset / 8u, d->m_data, d->m_len);
}

/**
 * @brief 落定在途表第 index 条：注销定时器、发 WriteDone、摘表。
 * @note  落定状态与原生错误码由调用方给（延迟到点时取当前注入值）。
 */
static void memLinkSettleAt(XMemoryLink* self, size_t index, int status, int32_t nativeError)
{
    XMemoryLinkInFlight* fl;

    if (!self || !self->m_inFlight) return;
    fl = (XMemoryLinkInFlight*)XVector_at_base((XVector*)self->m_inFlight, (int64_t)index);
    if (!fl) return;
    if (fl->m_timerId != XTIMER_INVALID_ID) {
        /* XObject_startTimer 是重复型：一次性落定必须先注销 */
        XObject_killTimer((XObject*)self, fl->m_timerId);
    }
    memLinkEmitWriteDone(self, fl->m_reqId, fl->m_blockId, status, nativeError);
    XVector_removeAt_base((XVector*)self->m_inFlight, (int64_t)index);
}

/**
 * @brief 所有在途请求以给定状态落定（Stop 用；延迟定时器一并注销）。
 * @note  从表尾倒着收口：摘最后一个不移动其余条目，不踩边发边删的坑。
 */
static void memLinkSettleAll(XMemoryLink* self, int status, int32_t nativeError)
{
    if (!self) return;
    while (self->m_inFlight && memLinkVecSize((XVector*)self->m_inFlight) > 0u)
        memLinkSettleAt(self, memLinkVecSize((XVector*)self->m_inFlight) - 1u,
                        status, nativeError);
}

/* ==================== 虚槽实现（签名一律用 XIoLink.h 的 typedef） ==================== */

/** @brief Bind：登记一块缓冲。原生地址对内存链路无意义，忽略。 */
static bool VXMemoryLink_bind(XIoLink* base, uint16_t blockId, const void* native,
                              uint16_t byteLen)
{
    XMemoryLink* self = (XMemoryLink*)base;
    XMemoryLinkBlock rec;

    (void)native;   /* 内存链路不解释原生地址 */
    if (!self || !self->m_blocks) return false;
    if (byteLen == 0u || byteLen > XMEMORYLINK_MAX_BLOCK_BYTES) return false;
    if (memLinkBlockAt(self, blockId)) return false;   /* 块已登记 */
    memset(&rec, 0, sizeof(rec));
    rec.m_id = blockId;
    rec.m_byteLen = byteLen;
    if (!XVector_push_back_1_base((XVector*)self->m_blocks, &rec)) return false;
    self->m_blockCount = (int)memLinkVecSize((XVector*)self->m_blocks);
    return true;
}

/** @brief Unbind：摘除一块。在途请求照常落定（落定事件只带 id，不碰块表）。 */
static bool VXMemoryLink_unbind(XIoLink* base, uint16_t blockId)
{
    XMemoryLink* self = (XMemoryLink*)base;
    XVector* table;
    size_t i;
    size_t n;

    if (!self) return false;
    table = (XVector*)self->m_blocks;
    if (!table) return false;
    n = memLinkVecSize(table);
    for (i = 0; i < n; ++i) {
        XMemoryLinkBlock* b = (XMemoryLinkBlock*)XVector_at_base(table, (int64_t)i);
        if (b && b->m_id == blockId) {
            XVector_removeAt_base(table, (int64_t)i);
            self->m_blockCount = (int)memLinkVecSize(table);
            return true;
        }
    }
    return false;
}

/** @brief Start：置已启动位。幂等。 */
static bool VXMemoryLink_start(XIoLink* base)
{
    XMemoryLink* self = (XMemoryLink*)base;

    if (!self) return false;
    self->m_started = 1u;
    return true;
}

/** @brief Stop：所有在途请求以 Canceled 落定（定时器一并注销），清启动位。 */
static void VXMemoryLink_stop(XIoLink* base)
{
    XMemoryLink* self = (XMemoryLink*)base;

    if (!self) return;
    memLinkSettleAll(self, (int)XIoStatus_Canceled, 0);
    self->m_started = 0u;
}

/**
 * @brief Read：受理后用当前缓冲发 BlockData，再发 ReadDone。
 * @note  注入的读结果不是 Ok 时只发 ReadDone（不发数据）。完成发生在本槽
 *        返回之前——通道组负责把通知延后到下一次事件循环。
 */
static bool VXMemoryLink_read(XIoLink* base, uint32_t reqId, uint16_t blockId)
{
    XMemoryLink* self = (XMemoryLink*)base;
    XMemoryLinkBlock* b;

    if (!self || !self->m_started) return false;
    b = memLinkBlockAt(self, blockId);
    if (!b) return false;
    if (self->m_readStatus == (int)XIoStatus_Ok)
        memLinkEmitBlockData(self, b);
    memLinkEmitReadDone(self, reqId, blockId, self->m_readStatus);
    return true;
}

/**
 * @brief Write：记写记录环（最多 XMEMORYLINK_WRITE_RECORDS 条，覆盖最旧），
 *        可选拷回块缓冲；缺省当场落定，延迟模式起一次性定时器。
 * @note  受理 != 成功：注入的失败状态经 WriteDone 回去，槽本身仍返回 true。
 */
static bool VXMemoryLink_write(XIoLink* base, uint32_t reqId, const XIoWriteData* data)
{
    XMemoryLink* self = (XMemoryLink*)base;
    XMemoryLinkBlock* b;
    XMemoryLinkWriteRec* rec;
    XMemoryLinkInFlight fl;
    size_t slot;
    XTimerId timerId;

    if (!self || !self->m_started || !data) return false;
    b = memLinkBlockAt(self, data->m_blockId);
    if (!b) return false;
    if (!memLinkWriteFits(b, data)) return false;

    /* 1) 写记录环：绝对序号取模映射，槽位在 init 时已铺满，绝不 push/pop，
     *    记录头里指向自身副本的 m_data 不会悬空。 */
    if (self->m_writes && memLinkVecSize((XVector*)self->m_writes) > 0u) {
        slot = (size_t)(self->m_writeCount % XMEMORYLINK_WRITE_RECORDS) %
               memLinkVecSize((XVector*)self->m_writes);
        rec = (XMemoryLinkWriteRec*)XVector_at_base((XVector*)self->m_writes, (int64_t)slot);
        if (rec) {
            memset(rec, 0, sizeof(*rec));
            rec->m_head = *data;
            memcpy(rec->m_data, data->m_data, data->m_len);
            rec->m_head.m_data = rec->m_data;   /* 头指向自己的副本（借用） */
        }
    }
    self->m_writeCount++;

    /* 2) 回读拷贝：模拟设备收到写（单位写只改那一位）。 */
    if (self->m_writeEcho)
        memLinkApplyWrite(b, data);

    /* 3) 落定：0 = 当场（Write 槽返回之前就发，全异步契约由通道组兜住）；
     *    非 0 = 一次性定时器延后发。 */
    if (self->m_writeDelayMs == 0u || !self->m_inFlight) {
        memLinkEmitWriteDone(self, reqId, data->m_blockId,
                             self->m_writeStatus, self->m_writeNativeError);
        return true;
    }
    timerId = XObject_startTimer((XObject*)self, self->m_writeDelayMs,
                                 XTimerType_CoarseTimer);
    if (timerId == XTIMER_INVALID_ID) {
        /* 起不来定时器也必须「恰好落定一次」：退化为当场落定 */
        memLinkEmitWriteDone(self, reqId, data->m_blockId,
                             self->m_writeStatus, self->m_writeNativeError);
        return true;
    }
    memset(&fl, 0, sizeof(fl));
    fl.m_reqId = reqId;
    fl.m_blockId = data->m_blockId;
    fl.m_timerId = timerId;
    if (!XVector_push_back_1_base((XVector*)self->m_inFlight, &fl)) {
        XObject_killTimer((XObject*)self, timerId);
        memLinkEmitWriteDone(self, reqId, data->m_blockId,
                             self->m_writeStatus, self->m_writeNativeError);
    }
    return true;
}

/** @brief Cancel：在途请求以 Canceled 落定（延迟定时器注销）；不在途无动作。 */
static void VXMemoryLink_cancel(XIoLink* base, uint32_t reqId)
{
    XMemoryLink* self = (XMemoryLink*)base;
    XVector* table;
    size_t i;
    size_t n;

    if (!self) return;
    table = (XVector*)self->m_inFlight;
    if (!table) return;
    n = memLinkVecSize(table);
    for (i = 0; i < n; ++i) {
        XMemoryLinkInFlight* fl = (XMemoryLinkInFlight*)XVector_at_base(table, (int64_t)i);
        if (fl && fl->m_reqId == reqId) {
            memLinkSettleAt(self, i, (int)XIoStatus_Canceled, 0);
            return;
        }
    }
}

/** @brief SetSchedule：只记录周期，不做任何后台采集。未知块不受理。 */
static bool VXMemoryLink_setSchedule(XIoLink* base, uint16_t blockId, uint32_t periodMs,
                                     bool enabled)
{
    XMemoryLink* self = (XMemoryLink*)base;
    XMemoryLinkBlock* b;

    if (!self) return false;
    b = memLinkBlockAt(self, blockId);
    if (!b) return false;
    b->m_periodMs = periodMs;
    b->m_scheduled = enabled ? 1u : 0u;
    return true;
}

/** @brief BlockPeriod：返回记录的周期；未启用或未知块返回 0。 */
static uint32_t VXMemoryLink_blockPeriod(const XIoLink* base, uint16_t blockId)
{
    XMemoryLink* self = (XMemoryLink*)base;
    const XMemoryLinkBlock* b;

    if (!self) return 0u;
    b = memLinkBlockAt(self, blockId);
    if (!b || !b->m_scheduled) return 0u;
    return b->m_periodMs;
}

/**
 * @brief 定时器事件：延迟写的到点落定。
 * @note  一次性语义在这里收口：先注销定时器（XObject_startTimer 是重复型）
 *        再发事件；落定状态与原生错误码取**当前**注入值。不是我们的定时器
 *        交父类，不吞。
 */
static void VXMemoryLink_timerEvent(XObject* object, XTimerEvent* event)
{
    XMemoryLink* self = (XMemoryLink*)object;
    XVector* table;
    XTimerId id;
    size_t i;
    size_t n;

    if (!self || !event) return;
    id = XTimerEvent_timerId(event);
    table = (XVector*)self->m_inFlight;
    if (table) {
        n = memLinkVecSize(table);
        for (i = 0; i < n; ++i) {
            XMemoryLinkInFlight* fl = (XMemoryLinkInFlight*)XVector_at_base(table, (int64_t)i);
            if (fl && fl->m_timerId == id) {
                memLinkSettleAt(self, i, self->m_writeStatus, self->m_writeNativeError);
                return;
            }
        }
    }
    XClass_Parent(XObject, EXObject_TimerEvent,
                  void (*)(XObject*, XTimerEvent*))((XObject*)object, event);
}

/** @brief 析构：定时器清干净后释放容器，再走父类链。 */
static void VXMemoryLink_deinit(XIoLink* base)
{
    XMemoryLink* self = (XMemoryLink*)base;
    XVector* table;

    if (!self) return;
    /* 定时器先清干净：防止析构后到点打在死对象上。析构路径不发落定事件
     * （接收者可能已在拆除）；「Stop 落定在途」的义务由 Stop 槽兑现。 */
    table = (XVector*)self->m_inFlight;
    if (table) {
        size_t i;
        size_t n = memLinkVecSize(table);
        for (i = 0; i < n; ++i) {
            XMemoryLinkInFlight* fl = (XMemoryLinkInFlight*)XVector_at_base(table, (int64_t)i);
            if (fl && fl->m_timerId != XTIMER_INVALID_ID)
                XObject_killTimer((XObject*)self, fl->m_timerId);
        }
        XClassDelete((XClass*)table);
        self->m_inFlight = NULL;
    }
    if (self->m_blocks) {
        XClassDelete((XClass*)self->m_blocks);
        self->m_blocks = NULL;
    }
    if (self->m_writes) {
        XClassDelete((XClass*)self->m_writes);
        self->m_writes = NULL;
    }
    XClass_Deinit_Parent(XIoLink, base);
}

/* ==================== 类初始化 ==================== */

XVtable* XMemoryLink_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XMemoryLink)
    XVTABLE_INHERIT_XCLASS(XIoLink);
    /* 重载父类槽位：XIoLink_*_base 入口按 EXIoLink_* 索引分派（见文件头说明） */
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Bind, VXMemoryLink_bind);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Unbind, VXMemoryLink_unbind);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Start, VXMemoryLink_start);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Stop, VXMemoryLink_stop);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Read, VXMemoryLink_read);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Write, VXMemoryLink_write);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Cancel, VXMemoryLink_cancel);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_SetSchedule, VXMemoryLink_setSchedule);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_BlockPeriod, VXMemoryLink_blockPeriod);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXMemoryLink_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXMemoryLink_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(XMemoryLink);
    return XVTABLE_DEFAULT;
}

void XMemoryLink_init(XMemoryLink* link)
{
    XMemoryLinkWriteRec empty;
    size_t i;

    if (!link) return;
    memset(link, 0, sizeof(*link));
    XObject_init((XObject*)link);
    XClassSetVtable(link, XMemoryLink);
    link->m_blocks = XVector_create(sizeof(XMemoryLinkBlock));
    link->m_writes = XVector_create(sizeof(XMemoryLinkWriteRec));
    link->m_inFlight = XVector_create(sizeof(XMemoryLinkInFlight));
    /* 写记录环一次性铺满：之后只按序号取模覆盖，槽位地址恒定 */
    if (link->m_writes) {
        memset(&empty, 0, sizeof(empty));
        for (i = 0; i < (size_t)XMEMORYLINK_WRITE_RECORDS; ++i)
            XVector_push_back_1_base((XVector*)link->m_writes, &empty);
    }
    /* 缺省口径（头文件）：当场完成、读写成功、不回读拷贝 */
    link->m_readStatus = (int)XIoStatus_Ok;
    link->m_writeStatus = (int)XIoStatus_Ok;
}

XMemoryLink* XMemoryLink_create(void)
{
    XMemoryLink* link = (XMemoryLink*)XMemory_calloc(
        1, sizeof(XMemoryLink), XCLASS_DEFAULT_MEMORY_TYPE);

    if (!link) return NULL;
    XMemoryLink_init(link);
    Set_Class_IsHeap(link, true);
    return link;
}

/* ==================== 注入数据（模拟设备上报） ==================== */

bool XMemoryLink_pushBlock(XMemoryLink* link, uint16_t blockId, const uint8_t* data,
                           uint32_t len)
{
    XMemoryLinkBlock* b;

    if (!link || !data) return false;
    b = memLinkBlockAt(link, blockId);
    if (!b || len != (uint32_t)b->m_byteLen) return false;
    /* 先拷进链路缓冲再发事件；未启动只更新缓冲不发事件 */
    memcpy(b->m_buf, data, len);
    if (link->m_started)
        memLinkEmitBlockData(link, b);
    return true;
}

bool XMemoryLink_setBlockBytes(XMemoryLink* link, uint16_t blockId, uint32_t offset,
                               const uint8_t* data, uint32_t len)
{
    XMemoryLinkBlock* b;

    if (!link || !data) return false;
    b = memLinkBlockAt(link, blockId);
    if (!b) return false;
    if ((uint64_t)offset + (uint64_t)len > (uint64_t)b->m_byteLen) return false;
    if (len > 0u)
        memcpy(b->m_buf + offset, data, len);
    return true;
}

uint32_t XMemoryLink_blockBytes(const XMemoryLink* link, uint16_t blockId, uint32_t offset,
                                uint8_t* buf, uint32_t cap)
{
    const XMemoryLinkBlock* b;
    uint32_t avail;
    uint32_t n;

    if (!link || !buf || cap == 0u) return 0u;
    b = memLinkBlockAt((XMemoryLink*)link, blockId);
    if (!b || offset >= (uint32_t)b->m_byteLen) return 0u;
    avail = (uint32_t)b->m_byteLen - offset;
    n = avail < cap ? avail : cap;
    memcpy(buf, b->m_buf + offset, n);
    return n;
}

/* ==================== 写记录（模拟设备侧收到了什么） ==================== */

int XMemoryLink_writeCount(const XMemoryLink* link)
{
    return link ? link->m_writeCount : 0;
}

bool XMemoryLink_writeAt(const XMemoryLink* link, int index, XIoWriteData* outHeader,
                         uint8_t* buf, uint32_t cap)
{
    const XMemoryLinkWriteRec* rec;
    int64_t slot;
    uint32_t n;

    if (!link || index < 0 || index >= link->m_writeCount) return false;
    if (!link->m_writes) return false;
    /* 超出保留条数的旧记录已被覆盖 */
    if (link->m_writeCount - index > XMEMORYLINK_WRITE_RECORDS) return false;
    slot = (int64_t)(index % XMEMORYLINK_WRITE_RECORDS);
    rec = (const XMemoryLinkWriteRec*)XVector_at_base((XVector*)link->m_writes, slot);
    if (!rec) return false;
    if (outHeader) {
        /* m_data 指向环内副本：随该记录存活，下一条覆盖同槽位前有效 */
        *outHeader = rec->m_head;
    }
    if (buf) {
        n = rec->m_head.m_len;
        if (n > cap) n = cap;
        memcpy(buf, rec->m_data, n);
    }
    return true;
}

void XMemoryLink_clearWrites(XMemoryLink* link)
{
    if (!link) return;
    link->m_writeCount = 0;   /* 环槽位保留，之后的新写按序号继续覆盖 */
}

/* ==================== 行为开关 ==================== */

void XMemoryLink_setWriteEcho(XMemoryLink* link, bool echo)
{
    if (!link) return;
    link->m_writeEcho = echo ? 1u : 0u;
}

void XMemoryLink_setWriteResult(XMemoryLink* link, int status, int32_t nativeError)
{
    if (!link) return;
    link->m_writeStatus = status;
    link->m_writeNativeError = nativeError;
}

void XMemoryLink_setWriteDelayMs(XMemoryLink* link, uint32_t delayMs)
{
    if (!link) return;
    link->m_writeDelayMs = delayMs;
}

void XMemoryLink_setReadResult(XMemoryLink* link, int status)
{
    if (!link) return;
    link->m_readStatus = status;
}

int XMemoryLink_inFlightCount(const XMemoryLink* link)
{
    if (!link || !link->m_inFlight) return 0;
    return (int)memLinkVecSize((XVector*)link->m_inFlight);
}

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */
