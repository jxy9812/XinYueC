/**
 * @file       XIoDataGroup.c
 * @brief      工业通道组实现：链路事件 → 解码/质量 → 延后发射对外信号。
 * @details    [2026-12-06 XIoData 第 4 代] 本文件是通道层的核心，四条职责：
 *
 *             1) 【链路事件入口】经 XIoLink_setSink 登记一个 static 事件函数；
 *                BlockData 解码进点、BlockFailed 只记计数、BlockOffline 置质量、
 *                WriteDone/ReadDone 进完成事件暂存区。事件回调里**绝不**直接
 *                发对外信号。
 *             2) 【延后发射——全异步契约的核心】对外信号统一走「文件内私有
 *                信号的排队自连接」（XConnectionType_Queued，XDateEdit.c 的
 *                构造期自连接同款机制）：事件处理完置一次 m_flushPending 并
 *                发私有信号，下一次事件循环才在 flush 槽里按
 *                blockUpdated → writeFinished/readFinished → qualityChanged
 *                的顺序统一发射。这样进程内当场完成的假链路（XMemoryLink）
 *                与走总线的真链路对上层完全一个样。
 *             3) 【质量只在通道组判一次】200ms 巡检定时器对「周期采集启用且
 *                质量为 Good」的块判陈旧：门限 = max(块基线, 实际周期 × 3)，
 *                下限 200ms；查询函数按同一判据即时返回结果但不落状态、
 *                不发信号（Stale 的落定与通知只归巡检）。
 *             4) 【请求】write/read 受理即返回请求号（0 = 当场拒绝）；受理前
 *                先把在途计数 +1（链路若当场完成，完成事件在受理调用栈内就
 *                到达并把计数 -1，「先加后受理」的顺序对当场/异步完成都算得
 *                对），受理后点值乐观更新。
 */
#include "XIoDataGroup.h"
#include "XIoDataGroup_Protected.h"

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

#include "XCircularQueue.h"
#include "XDateTime.h"
#include "XEvent.h"
#include "XMemory.h"
#include "XPrintf.h"
#include <string.h>

/* ==================== 文件内常量 ==================== */

/** @brief 质量巡检节拍（毫秒）：粗定时器足够——门限本身不小于 200ms。 */
#define XIO_STALE_TICK_MS 200u

/** @brief 完成事件暂存区初始容量；已开自动扩容，此处只防频繁扩。 */
#define XIO_DONE_QUEUE_CAP 64

/** @brief 块脏标记：数据位图/质量位图各一张（块 id 作位下标）。 */
static inline bool groupBitTest(const uint32_t* bits, uint16_t id)
{
    return ((bits[id >> 5u] >> (id & 31u)) & 1u) != 0u;
}

/** @brief 置脏位（id < XIO_BLOCK_CAP，调用方保证）。 */
static inline void groupBitSet(uint32_t* bits, uint16_t id)
{
    bits[id >> 5u] |= (uint32_t)1u << (id & 31u);
}

/** @brief 清脏位（id < XIO_BLOCK_CAP，调用方保证）。 */
static inline void groupBitClear(uint32_t* bits, uint16_t id)
{
    bits[id >> 5u] &= ~((uint32_t)1u << (id & 31u));
}

/**
 * @brief 完成事件暂存元素（WriteDone / ReadDone 的排队载体）。
 * @note  值语义存 XCircularQueue；不含指针，拷贝即快照。
 */
typedef struct XIoDoneEvent {
    uint8_t m_isWrite;       /**< 1 = writeFinished；0 = readFinished。 */
    uint8_t m_reserved[3];   /**< 对齐填充（memset 覆盖）。 */
    uint32_t m_reqId;        /**< 请求号。 */
    uint16_t m_blockId;      /**< 目标块 id。 */
    int32_t m_status;        /**< XIoStatus。 */
    int32_t m_nativeError;   /**< 链路原生错误码（仅诊断）。 */
} XIoDoneEvent;

/* ==================== 前置声明（延后发射机构） ==================== */

static void* s_flushSignal(XIoDataGroup* self);
static void VXIoDataGroup_flush(XObject* obj, XVarList* args);

/* ==================== 内部辅助 ==================== */

/**
 * @brief 当前时刻（毫秒）。质量与时间判定统一走这一处取时。
 * @return 毫秒时间戳。
 */
static uint64_t groupNowMs(void)
{
    return (uint64_t)XDateTime_currentMSecsSinceEpoch();
}

/**
 * @brief 按 role 取点（内部；不做类型校验）。
 * @param self 目标通道组；可为 NULL。
 * @param role 语义槽号。
 * @return 点指针；越界或无点返回 NULL。
 */
static XIoPoint* groupPoint(XIoDataGroup* self, uint16_t role)
{
    if (!self || role >= (uint16_t)XIO_POINT_CAP) return NULL;
    return self->m_points[role];
}

/** @brief const 版本（查询路径）。 */
static const XIoPoint* groupPointConst(const XIoDataGroup* self, uint16_t role)
{
    if (!self || role >= (uint16_t)XIO_POINT_CAP) return NULL;
    return self->m_points[role];
}

/**
 * @brief 分配下一个请求号（跳过 0：0 是「当场拒绝」的哨兵值）。
 * @param self 通道组。
 * @return 非 0 请求号。
 */
static uint32_t groupNextReqId(XIoDataGroup* self)
{
    for (;;) {
        ++self->m_nextReqId;
        if (self->m_nextReqId != 0u) return self->m_nextReqId;
    }
}

/**
 * @brief 判一块是否已过陈旧门限。
 * @param block 块。
 * @param now 当前时刻（毫秒）。
 * @return 已过期 true。
 * @details 门限 = max(块当前陈旧基线, 实际刷新周期 × XIO_STALE_PERIOD_MULT)，
 *          且不小于 XIO_STALE_MIN_MS。基线读块实例的 m_staleMs（初值取声明、
 *          可被 setStaleMs 运行期覆盖）；基线为 0 = 只按周期算。
 */
static bool groupStaleExpired(const XIoBlock* block, uint64_t now)
{
    uint64_t limit;
    uint64_t byPeriod;
    uint64_t lastOk;
    if (!block) return false;
    limit = (uint64_t)block->m_staleMs;
    byPeriod = (uint64_t)XIoBlock_periodMs(block) * (uint64_t)XIO_STALE_PERIOD_MULT;
    if (byPeriod > limit) limit = byPeriod;
    if (limit < (uint64_t)XIO_STALE_MIN_MS) limit = (uint64_t)XIO_STALE_MIN_MS;
    lastOk = XIoBlock_lastOkMs(block);
    if (now <= lastOk) return false;
    return (now - lastOk) > limit;
}

/**
 * @brief 排一次延后发射（幂等：排队期间再来事件不重复排）。
 * @param self 通道组。
 * @return 无。
 * @details 置 m_flushPending 后发一次文件内私有信号；它与自身之间是
 *          XConnectionType_Queued 连接，槽在下一次事件循环执行——对外的
 *          信号因此永远晚于当前调用栈（链路虚槽、write/read 的受理栈）退出。
 */
static void groupScheduleFlush(XIoDataGroup* self)
{
    if (!self || self->m_flushPending) return;
    self->m_flushPending = 1;
    s_flushSignal(self);
}

/**
 * @brief 把一个完成事件（WriteDone/ReadDone）放进暂存区。
 * @param self 通道组。
 * @param event 链路事件。
 * @param isWrite 1 = 写落定；0 = 读结束。
 * @return 无。
 * @details 在途计数在此减一（而不是在发射时）：链路若当场完成（假链路），
 *          事件在受理调用栈内就到达，若受理路径「先加」而这里「等到发射才
 *          减」会把计数算错；「事件到即减」对当场/异步完成都成立。计数减一
 *          不依赖暂存区是否推得进去（扩容失败丢事件只损失一次通知，不损失
 *          计数一致性）。
 */
static void groupQueueDone(XIoDataGroup* self, const XIoLinkEvent* event,
                           uint8_t isWrite)
{
    XIoDoneEvent item;
    if (self->m_inFlight > 0) --self->m_inFlight;
    memset(&item, 0, sizeof(item));
    item.m_isWrite = isWrite;
    item.m_reqId = event->m_reqId;
    item.m_blockId = event->m_blockId;
    item.m_status = (int32_t)event->m_status;
    item.m_nativeError = event->m_nativeError;
    if (!self->m_deferred ||
        !XCircularQueue_push_base((XQueueBase*)self->m_deferred, &item)) {
        /* 暂存区推不进（仅 OOM）：这次落定没有对外通知。留一行日志，不静默。 */
        XPrintf("XIoDataGroup: 完成事件入队失败（reqId=%u）——本次落定无通知\n",
                (unsigned)event->m_reqId);
    }
}

/**
 * @brief BlockData：解码进点 + 质量置 Good + 刷新实际周期 + 标脏。
 * @param self 通道组。
 * @param event 链路事件。
 * @return 无。
 * @details 块必须存在且 m_len 等于块声明的字节数，否则整帧丢弃（长度一致是
 *          链路的义务，这里只防御）。m_data 是借用指针，XIoBlock_setRaw 负责
 *          留副本（位域读改写要用）。
 */
static void groupOnBlockData(XIoDataGroup* self, const XIoLinkEvent* event)
{
    XIoBlock* block;
    uint16_t blockId;
    uint16_t role;
    uint32_t byteLen;
    bool qualityWasGood;
    if (!self || !event || !event->m_data) return;
    blockId = event->m_blockId;
    if (blockId >= (uint16_t)XIO_BLOCK_CAP) return;
    block = self->m_blocks[blockId];
    if (!block) return;
    byteLen = XIoBlock_byteLen(block);
    if (event->m_len != byteLen) return;            /* 长度不符：整帧丢弃。 */

    XIoBlock_setRaw(block, event->m_data, event->m_len);
    /* 只走本块的点链：热路径成本 = O(块内点数)，与点表容量无关
     * （[2026-12-11] 旧实现每帧遍历全 XIO_POINT_CAP 槽，EtherCAT 周期
     * 全量刷新时会成为热点）。 */
    role = self->m_blockFirstPoint[blockId];
    while (role != XIO_POINT_NONE) {
        XIoPoint* pt = self->m_points[role];
        if (!pt) break;                             /* 链被破坏：防御性收口。 */
        if (XIoPoint_readable(pt))
            (void)XIoPoint_decode(pt, event->m_data, event->m_len);
        role = XIoPoint_nextInBlock(pt);
    }
    /* 实际周期以链路回报为准（总线轮转让实际周期大于设定值；陈旧门限按它算） */
    XIoBlock_setSchedule(block,
                         self->m_link ? XIoLink_blockPeriod_base(self->m_link, blockId) : 0u,
                         XIoBlock_scheduled(block));

    qualityWasGood = (XIoBlock_quality(block) == XIoQuality_Good);
    /* setQuality(Good) 本身就刷新 lastOkMs 与成功计数（XIoChannel_Protected.h
     * 的契约）——这里不再重复 noteResult(true)，否则 okCount 每帧加 2。 */
    XIoBlock_setQuality(block, XIoQuality_Good, groupNowMs());
    groupBitSet(self->m_dirtyData, blockId);
    if (!qualityWasGood) groupBitSet(self->m_dirtyQuality, blockId);
}

/**
 * @brief BlockOffline：块（及其上所有点共享的质量）置 Offline。
 * @param self 通道组。
 * @param event 链路事件。
 * @return 无。
 */
static void groupOnBlockOffline(XIoDataGroup* self, const XIoLinkEvent* event)
{
    XIoBlock* block;
    uint16_t blockId;
    if (!self || !event) return;
    blockId = event->m_blockId;
    if (blockId >= (uint16_t)XIO_BLOCK_CAP) return;
    block = self->m_blocks[blockId];
    if (!block) return;
    if (XIoBlock_quality(block) == XIoQuality_Offline) return;   /* 已是 Offline：无变化。 */
    XIoBlock_setQuality(block, XIoQuality_Offline, groupNowMs());
    groupBitSet(self->m_dirtyQuality, blockId);
}

/**
 * @brief 陈旧巡检的一拍：只判「周期采集启用中且质量为 Good」的块。
 * @param self 通道组。
 * @return 无。有质量变化才排延后发射（无变化的拍不产生对外噪声）。
 */
static void groupPatrolStale(XIoDataGroup* self)
{
    uint16_t blockId;
    uint64_t now;
    int changed = 0;
    if (!self) return;
    now = groupNowMs();
    for (blockId = 0; blockId < (uint16_t)XIO_BLOCK_CAP; ++blockId) {
        XIoBlock* block = self->m_blocks[blockId];
        if (!block) continue;
        if (!XIoBlock_scheduled(block) || XIoBlock_periodMs(block) == 0u) continue;
        if (XIoBlock_quality(block) != XIoQuality_Good) continue;
        if (!groupStaleExpired(block, now)) continue;
        XIoBlock_setQuality(block, XIoQuality_Stale, now);
        groupBitSet(self->m_dirtyQuality, blockId);
        changed = 1;
    }
    if (changed) groupScheduleFlush(self);
}

/* ==================== 延后发射（私有信号 + 排队自连接） ==================== */

/**
 * @brief 文件内私有信号：延后发射的排队载体（无参数）。
 * @param self 通道组；NULL 时按信号函数 NULL 契约直接返回自身地址。
 * @return 信号函数地址（即信号 id）。
 * @note  仅本文件使用：init 时以 XConnectionType_Queued 连接到自身的 flush 槽。
 */
static void* s_flushSignal(XIoDataGroup* self)
{
    XEmitSignal(self, s_flushSignal, NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

/**
 * @brief 延后发射槽：一次事件循环内把积累的通知统一发完。
 * @param obj 通道组（接收者）。
 * @param args 私有信号无参数；可为 NULL。
 * @return 无。
 * @details 发射顺序按契约（GUIDE §1.3 / XIoDataGroup.h 的 read 注）：
 *          先按块 id 升序发 dirty 块的 blockUpdated——显式读成功时「点已更新」
 *          必须先于 readFinished 到达；再按到达顺序发 writeFinished /
 *          readFinished；最后按块 id 升序发质量有变化的块的 qualityChanged。
 *          m_flushPending 先清零：发射期间新到的事件会重新排一次延后发射，
 *          不在本槽内追赶（本槽自己的发射不算调用栈内发射——已在事件循环）。
 */
static void VXIoDataGroup_flush(XObject* obj, XVarList* args)
{
    XIoDataGroup* self = (XIoDataGroup*)obj;
    uint16_t blockId;
    (void)args;
    if (!self || !self->m_flushPending) return;
    self->m_flushPending = 0;

    /* ① 块数据先落：订户在槽里读点的值，看到的是这一批的最新解码结果。 */
    for (blockId = 0; blockId < (uint16_t)XIO_BLOCK_CAP; ++blockId) {
        if (!groupBitTest(self->m_dirtyData, blockId)) continue;
        groupBitClear(self->m_dirtyData, blockId);
        XIoDataGroup_blockUpdated_signal(self, blockId);
    }

    /* ② 完成事件按到达顺序。 */
    while (self->m_deferred &&
           XCircularQueue_count_base((const XContainer*)self->m_deferred) > 0u) {
        XIoDoneEvent item;
        int status;
        if (!XCircularQueue_receive_base((XQueueBase*)self->m_deferred, &item)) break;
        status = (int)item.m_status;
        if (item.m_isWrite) {
            int32_t native = item.m_nativeError;
            XIoDataGroup_writeFinished_signal(self, item.m_reqId, status, native);
        } else {
            XIoDataGroup_readFinished_signal(self, item.m_reqId, status);
        }
    }

    /* ③ 质量变化：取块的当前质量（窗口内的多次翻转合并成一次最新值通知）。
     * 块在排脏之后被摘除的理论情形下兜底发 Never（removeBlock 会清脏标记，
     * 正常路径到不了这里）。 */
    for (blockId = 0; blockId < (uint16_t)XIO_BLOCK_CAP; ++blockId) {
        int qualityInt;
        if (!groupBitTest(self->m_dirtyQuality, blockId)) continue;
        groupBitClear(self->m_dirtyQuality, blockId);
        qualityInt = self->m_blocks[blockId]
                         ? (int)XIoBlock_quality(self->m_blocks[blockId])
                         : (int)XIoQuality_Never;
        XIoDataGroup_qualityChanged_signal(self, blockId, qualityInt);
    }
}

/* ==================== 链路事件入口 ==================== */

/**
 * @brief 链路事件接收函数（XIoLink_setSink 登记；setLink 解绑时注销）。
 * @param userData 登记时传入的通道组。
 * @param event 事件；仅在调用期间有效。
 * @return 无。处理完任何事件都排一次延后发射（幂等）。
 */
static void VXIoDataGroup_linkEvent(void* userData, const XIoLinkEvent* event)
{
    XIoDataGroup* self;
    if (!event) return;
    self = (XIoDataGroup*)userData;
    if (!self) return;
    switch (event->m_type) {
    case XIoLinkEvent_BlockData:
        /* 数据路径只在启动后受理：未启动（或已停）时链路缓冲照常收帧，
         * 但核心不解码、不判质量、不发事件——启动也不补发旧帧。
         * （XMemoryLink 侧有自己的 started 闸；这里再挡一道，让「未启动
         * 不产生对外事件」不依赖每个链路实现都自觉。） */
        if (self->m_started) groupOnBlockData(self, event);
        break;
    case XIoLinkEvent_BlockFailed:
        /* 失败只记计数不改质量：是否陈旧由时间判定（一次失败不等于掉线）。 */
        if (self->m_started &&
            event->m_blockId < (uint16_t)XIO_BLOCK_CAP && self->m_blocks[event->m_blockId]) {
            XIoBlock_noteResult(self->m_blocks[event->m_blockId], false);
        }
        break;
    case XIoLinkEvent_BlockOffline:
        if (self->m_started) groupOnBlockOffline(self, event);
        break;
    case XIoLinkEvent_WriteDone:
        /* 完成事件不受启动闸：stop 之后链路把在途请求以 Canceled 落定，
         * 这些通知必须照常送达（见 XIoDataGroup_stop 的注）。 */
        groupQueueDone(self, event, 1);
        break;
    case XIoLinkEvent_ReadDone:
        groupQueueDone(self, event, 0);
        break;
    default:
        break;                     /* 未知类型静默忽略（前向兼容）。 */
    }
    groupScheduleFlush(self);
}

/* ==================== 定时器 ==================== */

/**
 * @brief 定时器事件：200ms 陈旧巡检；未知 id 交父类。
 */
static void VXIoDataGroup_timerEvent(XObject* obj, XTimerEvent* event)
{
    XIoDataGroup* self = (XIoDataGroup*)obj;
    if (!self || !event) goto parent_call;
    XEvent_accept((XEvent*)event);
    if (XTimerEvent_timerId(event) == self->m_tickTimer) {
        groupPatrolStale(self);
        return;
    }
parent_call:
    XClass_Parent(XObject, EXObject_TimerEvent,
                  void (*)(XObject*, XTimerEvent*))(obj, event);
}

/* ==================== 请求 ==================== */

/**
 * @brief 写的公共路径：编码 → 组装写单元 → 受理 → 乐观更新。
 * @param self 通道组。
 * @param role 语义槽号。
 * @param value 工程值；不能为 NULL。
 * @return 请求号；0 = 当场拒绝。
 * @details 两种编码形态（XIoWriteData 的约定）：
 *          - 单位写（Bit 格式，或 Bits 位长为 1）：写块内第
 *            offset×8 + 描述.bitOffset 这一个位，值取一个字节的 bit0；
 *          - 其余：整字节格式直接整体替换；位域不足整字节时从块最近一次
 *            原始副本取宿主字节做读改写——掩码用「位域全 1」的编码结果
 *            （它只在位域对应的位上置 1，不依赖任何字节序约定），把新值的
 *            位域位嵌进宿主字节的其余位。带标度的位域拿不到「未经换算的
 *            全 1」编码 ⇒ 掩码无从构造，拒绝（fail-closed）；块尚无原始
 *            副本时退化为整宿主直写（位域外的位为 0，XIoCodec_encode 的
 *            Bits 契约口径），等下一帧采集进来再走读改写。
 */
static uint32_t groupWriteVariant(XIoDataGroup* self, uint16_t role,
                                  const XVariant* value)
{
    XIoPoint* pt;
    const XIoDataDesc* desc;
    XIoWriteData wd;
    uint32_t offset;
    uint32_t byteCount;
    uint32_t reqId;
    uint8_t format;
    /* [作用域悬挂根修 2026-12-16] wd.m_data 会指向下面这些缓冲，而
     * XIoLink_write_base 在函数末尾才被调——原先声明在分支块内，
     * 写的时候块已关闭（ASan stack-use-after-scope；Linux glibc 表现为
     * 读栈垃圾 → free(): invalid pointer）。全部提升到函数作用域。 */
    uint8_t bitByte = 0u;
    uint8_t host[8];
    uint8_t encoded[8];
    uint8_t mask[8];

    memset(host, 0, sizeof(host));
    memset(encoded, 0, sizeof(encoded));
    memset(mask, 0, sizeof(mask));

    if (!self || !value) return 0;
    pt = groupPoint(self, role);
    if (!pt) return 0;
    if (!XIoPoint_writable(pt)) return 0;
    if (!self->m_link) return 0;
    desc = XIoPoint_desc(pt);
    if (!desc) return 0;
    format = desc->m_format;

    memset(&wd, 0, sizeof(wd));
    wd.m_blockId = XIoPoint_blockId(pt);
    offset = XIoPoint_offset(pt);
    byteCount = XIoPoint_byteCount(pt);

    if (format == (uint8_t)XIoFormat_Bit ||
        (format == (uint8_t)XIoFormat_Bits && desc->m_bitLength == 1u)) {
        /* 单位写：一个位，值 = 工程值的「非 0 即真」（Bit 不允许带标度）。 */
        bitByte = XVariant_toBool(value) ? 1u : 0u;
        wd.m_bitOffset = offset * 8u + (uint32_t)desc->m_bitOffset;
        wd.m_bitLength = 1u;
        wd.m_data = &bitByte;
        wd.m_len = 1u;
    } else {
        uint32_t encodedLen = 0;
        XIoBlock* block = (wd.m_blockId < (uint16_t)XIO_BLOCK_CAP)
                              ? self->m_blocks[wd.m_blockId] : NULL;
        if (!block) return 0;
        if (byteCount == 0u || byteCount > sizeof(host)) return 0;
        if (offset + byteCount > XIoBlock_byteLen(block)) return 0;
        if (!XIoPoint_encode(pt, value, encoded, (uint32_t)sizeof(encoded), &encodedLen)) return 0;
        if (encodedLen != byteCount) return 0;
        if (format == (uint8_t)XIoFormat_Bits &&
            ((desc->m_bitOffset % 8u) != 0u || (desc->m_bitLength % 8u) != 0u)) {
            /* 位域不足整字节：读改写。带标度的位域拿不到「未经换算的全 1」
             * 编码 ⇒ 掩码无从构造，拒绝（fail-closed，不静默写错值）。 */
            const uint8_t* raw = NULL;
            uint32_t rawLen = 0;
            uint32_t i;
            uint32_t maskLen = 0;
            XVariant allOnes;
            uint32_t maskValue;
            if (desc->m_scaleKind != (uint8_t)XIoScale_None) return 0;
            raw = XIoBlock_raw(block, &rawLen);
            if (raw && rawLen >= offset + byteCount) {
                maskValue = (desc->m_bitLength >= 32u)
                                ? 0xFFFFFFFFu
                                : (((uint32_t)1u << desc->m_bitLength) - 1u)
                                      << desc->m_bitOffset;
                XVariant_init(&allOnes, NULL, 0, XVariantType_NULL);
                XVariant_setValue_uint32(&allOnes, maskValue);
                if (!XIoPoint_encode(pt, &allOnes, mask, (uint32_t)sizeof(mask),
                                     &maskLen)) {
                    XClassDeinit((XClass*)&allOnes);
                    return 0;
                }
                XClassDeinit((XClass*)&allOnes);
                if (maskLen != byteCount) return 0;
                memcpy(host, raw + offset, byteCount);
                for (i = 0; i < byteCount; ++i) {
                    host[i] = (uint8_t)(((uint8_t)(host[i] & (uint8_t)~mask[i]))
                                        | (uint8_t)(encoded[i] & mask[i]));
                }
                wd.m_bitOffset = offset * 8u;
                wd.m_bitLength = byteCount * 8u;
                wd.m_data = host;
                wd.m_len = byteCount;
            } else {
                /* 无原始副本：整宿主直写（编码结果位域外本来就该为 0），
                 * 不拒绝——写仍要受理，下一帧采集再建立读改写基线。 */
                wd.m_bitOffset = offset * 8u;
                wd.m_bitLength = byteCount * 8u;
                wd.m_data = encoded;
                wd.m_len = byteCount;
            }
        } else {
            /* 整字节格式（或恰好占满宿主字节的位域）：直接整体替换。 */
            wd.m_bitOffset = offset * 8u;
            wd.m_bitLength = byteCount * 8u;
            wd.m_data = encoded;
            wd.m_len = byteCount;
        }
    }

    /* 受理先 +1：链路若当场完成（假链路），完成事件在本调用栈内就把计数 -1，
     * 「先加后受理」才不会把在途计数算丢。链路拒绝时回滚（之后不会有事件）。 */
    ++self->m_inFlight;
    reqId = groupNextReqId(self);
    if (!XIoLink_write_base(self->m_link, reqId, &wd)) {
        --self->m_inFlight;
        return 0;                    /* 链路拒绝：不改点的值。 */
    }
    XIoPoint_setValue(pt, value);    /* 乐观更新：读回以后续采集为准。 */
    return reqId;
}

/* ==================== 构造与析构 ==================== */

/**
 * @brief 析构：先收口运行态，再释放托管对象，最后走父类链。
 * @details 顺序（收口先于释放，防悬垂回调）：stop（杀巡检定时器 + 停链路 +
 *          有数据的块 Offline）→ 注销链路接收者 → 断开延后发射自连接 →
 *          清空完成事件暂存区 → 按 autoDelete 释放托管的点与块 → 父类
 *          Deinit（它负责清掉本对象尚未派发的 posted 事件，含排队的 flush）。
 */
static void VXIoDataGroup_deinit(XObject* obj)
{
    XIoDataGroup* self = (XIoDataGroup*)obj;
    uint16_t role;
    uint16_t blockId;
    if (!self) return;

    XIoDataGroup_stop(self);
    if (self->m_link) {
        XIoLink_setSink(self->m_link, NULL, NULL);   /* 注销链路接收者；不停链路。 */
        self->m_link = NULL;
    }
    if (self->m_flushConn) {
        XObject_disconnect_2(self->m_flushConn);     /* 断开延后发射自连接。 */
        self->m_flushConn = NULL;
    }
    if (self->m_tickTimer != XTIMER_INVALID_ID) {    /* stop 已杀；防御性再清。 */
        XObject_killTimer((XObject*)self, self->m_tickTimer);
        self->m_tickTimer = XTIMER_INVALID_ID;
    }
    if (self->m_deferred) {
        XClassDelete((XClass*)self->m_deferred);     /* 连缓冲一起回收。 */
        self->m_deferred = NULL;
    }

    for (role = 0; role < (uint16_t)XIO_POINT_CAP; ++role) {
        XIoPoint* pt = self->m_points[role];
        bool autoDel;
        if (!pt) continue;
        /* 先读后清：清槽之后就再也读不到所有权标记了。 */
        autoDel = (pt->m_autoDelete != 0);
        self->m_points[role] = NULL;
        pt->m_autoDelete = 0;
        if (autoDel) XClassDelete((XClass*)pt);
    }
    for (blockId = 0; blockId < (uint16_t)XIO_BLOCK_CAP; ++blockId) {
        XIoBlock* block = self->m_blocks[blockId];
        bool autoDel;
        if (!block) continue;
        autoDel = (block->m_autoDelete != 0);
        self->m_blocks[blockId] = NULL;
        groupBitClear(self->m_dirtyData, blockId);
        groupBitClear(self->m_dirtyQuality, blockId);
        block->m_autoDelete = 0;
        if (autoDel) XClassDelete((XClass*)block);
    }
    memset(self->m_dirtyData, 0, sizeof(self->m_dirtyData));
    memset(self->m_dirtyQuality, 0, sizeof(self->m_dirtyQuality));
    self->m_pointCount = 0;
    self->m_blockCount = 0;
    self->m_inFlight = 0;
    self->m_flushPending = 0;

    XClass_Deinit_Parent(XObject, (XObject*)self);
}

/* ==================== 类初始化 ==================== */

XVtable* XIoDataGroup_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XIoDataGroup)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXIoDataGroup_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXIoDataGroup_timerEvent);
    XCLASS_SHOW_SIZE_DEFAULT(XIoDataGroup);
    return XVTABLE_DEFAULT;
}

void XIoDataGroup_init(XIoDataGroup* obj)
{
    int i;
    if (!obj) return;
    memset(obj, 0, sizeof(*obj));
    XObject_init(&obj->m_class);
    XClassGetVtable(obj) = XIoDataGroup_class_init();
    obj->m_tickTimer = XTIMER_INVALID_ID;
    /* 每块点链头：memset 的 0 是合法 role，必须显式标记为空链。 */
    for (i = 0; i < (int)XIO_BLOCK_CAP; ++i)
        obj->m_blockFirstPoint[i] = XIO_POINT_NONE;
    /* 完成事件暂存区：值语义循环队列；开自动扩容，落定事件一条都不能丢。 */
    obj->m_deferred = XCircularQueue_create(sizeof(XIoDoneEvent), XIO_DONE_QUEUE_CAP);
    if (obj->m_deferred) {
        XCircularQueue_setAutoExpansion((XCircularQueue*)obj->m_deferred, true);
    }
    /* 延后发射：私有信号排队自连自身（发送者 == 接收者；排队语义要求接收者
     * 非 NULL，本组就是真 XObject，满足）。连接失败只损失「延后发射」能力，
     * 不另行补救（退化为不发射，fail-safe 而非 fail-deadly）。 */
    obj->m_flushConn = XObject_connect((XObject*)obj, XSignal(s_flushSignal),
                                       (XObject*)obj, VXIoDataGroup_flush,
                                       XConnectionType_Queued);
}

XIoDataGroup* XIoDataGroup_create(void)
{
    XIoDataGroup* obj = (XIoDataGroup*)XMemory_malloc(
        sizeof(XIoDataGroup), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!obj) return NULL;
    XIoDataGroup_init(obj);
    Set_Class_Memory(obj, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(obj, true);
    return obj;
}

/* ==================== 起停 ==================== */

bool XIoDataGroup_start(XIoDataGroup* self)
{
    if (!self) return false;
    if (self->m_started) return true;                /* 幂等。 */
    if (!self->m_link) return false;
    if (!XIoLink_start_base(self->m_link)) return false;
    self->m_started = 1;
    /* 陈旧巡检：重复型粗定时器，每拍判一次「Good 且在周期采集」的块。
     * 注册失败不回滚启动（链路已在服务；质量查询仍按时间即时判，只是失去
     * 周期巡检与 Stale 通知的主动推送）。 */
    self->m_tickTimer = XObject_startTimer((XObject*)self, XIO_STALE_TICK_MS,
                                           XTimerType_CoarseTimer);
    if (self->m_tickTimer == XTIMER_INVALID_ID) {
        XPrintf("XIoDataGroup: 陈旧巡检定时器注册失败——质量查询仍可用，无周期巡检\n");
    }
    return true;
}

void XIoDataGroup_stop(XIoDataGroup* self)
{
    uint16_t blockId;
    uint64_t now;
    int changed = 0;
    if (!self) return;
    if (self->m_tickTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_tickTimer);
        self->m_tickTimer = XTIMER_INVALID_ID;
    }
    /* 链路 stop 不要求可重入：只在「确实启动过」时停一次。在途请求由链路
     * 以 Canceled 落定（仍经 writeFinished/readFinished 通知）。 */
    if (self->m_started && self->m_link) XIoLink_stop_base(self->m_link);
    now = groupNowMs();
    for (blockId = 0; blockId < (uint16_t)XIO_BLOCK_CAP; ++blockId) {
        XIoBlock* block = self->m_blocks[blockId];
        if (!block) continue;
        /* 「有数据的块」一律 Offline；Never（从未收到过）与已是 Offline 的不动。 */
        if (XIoBlock_quality(block) == XIoQuality_Never) continue;
        if (XIoBlock_quality(block) == XIoQuality_Offline) continue;
        XIoBlock_setQuality(block, XIoQuality_Offline, now);
        groupBitSet(self->m_dirtyQuality, blockId);
        changed = 1;
    }
    self->m_started = 0;
    if (changed) groupScheduleFlush(self);           /* Offline 也走延后发射。 */
}

bool XIoDataGroup_isStarted(const XIoDataGroup* self)
{
    return self ? (self->m_started != 0) : false;
}

/* ==================== 链路 ==================== */

bool XIoDataGroup_setLink(XIoDataGroup* self, XIoLink* link)
{
    if (!self) return false;
    if (self->m_link == link) return true;
    if (self->m_link) XIoLink_setSink(self->m_link, NULL, NULL);   /* 注销旧接收者。 */
    self->m_link = link;
    if (link) XIoLink_setSink(link, VXIoDataGroup_linkEvent, self);
    return true;
}

XIoLink* XIoDataGroup_link(const XIoDataGroup* self)
{
    return self ? self->m_link : NULL;
}

/* ==================== 块 ==================== */

XIoBlock* XIoDataGroup_addBlock(XIoDataGroup* self, const XIoBlockSpec* spec)
{
    XIoBlock* block;
    if (!self || !spec) return NULL;
    if (spec->m_id >= (uint16_t)XIO_BLOCK_CAP) return NULL;
    if (self->m_blocks[spec->m_id]) return NULL;     /* 块 id 已占用：装配错误必须暴露。 */
    if (spec->m_byteLen == 0u) return NULL;
    if (!spec->m_native) return NULL;                /* 链路无从登记。 */
    block = XIoBlock_create(spec);
    if (!block) return NULL;
    XIoBlock_setAutoDelete(block, true);
    /* 未挂链路：块先登记、原生地址待挂链路后的装配流程补绑（正常装配序是
     * 先 setLink 再 addBlock，见 XIoAssembly_mount）；链路在且拒绝则视为
     * 装配错误，整块回滚。 */
    if (self->m_link &&
        !XIoLink_bind_base(self->m_link, spec->m_id, spec->m_native, spec->m_byteLen)) {
        XClassDelete((XClass*)block);                /* 链路拒绝：不登记、不留半套。 */
        return NULL;
    }
    self->m_blocks[spec->m_id] = block;
    self->m_blockFirstPoint[spec->m_id] = XIO_POINT_NONE;  /* 新块：空点链。 */
    ++self->m_blockCount;
    return block;
}

bool XIoDataGroup_removeBlock(XIoDataGroup* self, uint16_t blockId)
{
    XIoBlock* block;
    bool autoDel;
    uint16_t cur;
    if (!self || blockId >= (uint16_t)XIO_BLOCK_CAP) return false;
    block = self->m_blocks[blockId];
    if (!block) return false;
    /* 连带摘除其上的点（块亡则点的取值窗口不再有意义）。按本块点链遍历，
     * 先摘链头再逐个释放，避免摘点路径回头改链（O(块内点数)）。 */
    cur = self->m_blockFirstPoint[blockId];
    self->m_blockFirstPoint[blockId] = XIO_POINT_NONE;
    while (cur != XIO_POINT_NONE) {
        XIoPoint* pt = self->m_points[cur];
        uint16_t next = pt ? XIoPoint_nextInBlock(pt) : XIO_POINT_NONE;
        bool ptAutoDel;
        if (!pt) {
            cur = next;
            continue;
        }
        ptAutoDel = (pt->m_autoDelete != 0);
        self->m_points[cur] = NULL;
        pt->m_autoDelete = 0;
        --self->m_pointCount;
        if (ptAutoDel) XClassDelete((XClass*)pt);
        cur = next;
    }
    if (self->m_link) (void)XIoLink_unbind_base(self->m_link, blockId);
    autoDel = (block->m_autoDelete != 0);
    self->m_blocks[blockId] = NULL;
    groupBitClear(self->m_dirtyData, blockId);       /* 待发通知随块一起作废。 */
    groupBitClear(self->m_dirtyQuality, blockId);
    block->m_autoDelete = 0;
    --self->m_blockCount;
    if (autoDel) XClassDelete((XClass*)block);
    return true;
}

XIoBlock* XIoDataGroup_block(const XIoDataGroup* self, uint16_t blockId)
{
    if (!self || blockId >= (uint16_t)XIO_BLOCK_CAP) return NULL;
    return self->m_blocks[blockId];
}

uint16_t XIoDataGroup_firstPointOfBlock(const XIoDataGroup* self, uint16_t blockId)
{
    if (!self || blockId >= (uint16_t)XIO_BLOCK_CAP) return XIO_POINT_NONE;
    return self->m_blockFirstPoint[blockId];
}

int XIoDataGroup_blockCount(const XIoDataGroup* self)
{
    return self ? self->m_blockCount : 0;
}

bool XIoDataGroup_setSchedule(XIoDataGroup* self, uint16_t blockId,
                                 uint32_t periodMs, bool enabled)
{
    XIoBlock* block;
    uint32_t actual;
    if (!self || blockId >= (uint16_t)XIO_BLOCK_CAP) return false;
    block = self->m_blocks[blockId];
    if (!block || !self->m_link) return false;
    if (!XIoLink_setSchedule_base(self->m_link, blockId, periodMs, enabled)) return false;
    /* 实际周期以链路回报为准；周期为 0 视为未在周期采集（scheduled 归 false，
     * 巡检不会再把它判 Stale）。 */
    actual = XIoLink_blockPeriod_base(self->m_link, blockId);
    XIoBlock_setSchedule(block, actual, enabled && actual > 0u);
    return true;
}

uint32_t XIoDataGroup_periodMs(const XIoDataGroup* self, uint16_t blockId)
{
    if (!self || blockId >= (uint16_t)XIO_BLOCK_CAP) return 0;
    if (!self->m_blocks[blockId]) return 0;
    return XIoBlock_periodMs(self->m_blocks[blockId]);
}

bool XIoDataGroup_setStaleMs(XIoDataGroup* self, uint16_t blockId, uint32_t staleMs)
{
    XIoBlock* block;
    const XIoBlockSpec* spec;
    if (!self || blockId >= (uint16_t)XIO_BLOCK_CAP) return false;
    block = self->m_blocks[blockId];
    if (!block) return false;
    spec = XIoBlock_spec(block);
    /* 0 = 恢复声明值（声明也是 0 ⇒ 基线 0 = 只按周期算，与「自动」口径一致）。 */
    XIoBlock_setStaleMs(block, staleMs ? staleMs : (spec ? spec->m_staleMs : 0u));
    return true;
}

/* ==================== 点 ==================== */

XIoPoint* XIoDataGroup_addPoint(XIoDataGroup* self, const XIoPointSpec* spec)
{
    XIoPoint* pt;
    XIoBlock* block;
    uint32_t byteCount;
    if (!self || !spec) return NULL;
    if (spec->m_role >= (uint16_t)XIO_POINT_CAP) return NULL;
    if (self->m_points[spec->m_role]) return NULL;   /* role 已占用：装配错误必须暴露。 */
    if (spec->m_blockId >= (uint16_t)XIO_BLOCK_CAP) return NULL;
    block = self->m_blocks[spec->m_blockId];
    if (!block) return NULL;                         /* 所在块未登记。 */
    if (!XIoCodec_descValid(&spec->m_desc)) return NULL;
    byteCount = XIoCodec_byteCount(&spec->m_desc);
    if (byteCount == 0u) return NULL;
    if ((uint64_t)spec->m_offset + (uint64_t)byteCount > (uint64_t)XIoBlock_byteLen(block)) {
        return NULL;                                 /* 偏移 + 字节数越过块窗口。 */
    }
    if (spec->m_access == XIoAccess_None) return NULL;
    pt = XIoPoint_create(spec);
    if (!pt) return NULL;
    XIoPoint_setAutoDelete(pt, true);
    self->m_points[spec->m_role] = pt;
    /* 挂进本块点链（头插，O(1)）：块数据到达时按链解码。 */
    XIoPoint_setNextInBlock(pt, self->m_blockFirstPoint[spec->m_blockId]);
    self->m_blockFirstPoint[spec->m_blockId] = spec->m_role;
    ++self->m_pointCount;
    return pt;
}

bool XIoDataGroup_removePoint(XIoDataGroup* self, uint16_t role)
{
    XIoPoint* pt;
    bool autoDel;
    uint16_t cur;
    uint16_t prev = XIO_POINT_NONE;
    uint16_t* head;
    if (!self || role >= (uint16_t)XIO_POINT_CAP) return false;
    pt = self->m_points[role];
    if (!pt) return false;
    /* 从本块点链上摘下来（装配/运行期摘点，链内点数很少；线性找前驱）。 */
    head = &self->m_blockFirstPoint[XIoPoint_blockId(pt)];
    cur = *head;
    while (cur != XIO_POINT_NONE && cur != role) {
        prev = cur;
        cur = self->m_points[cur] ? XIoPoint_nextInBlock(self->m_points[cur])
                                  : XIO_POINT_NONE;
    }
    if (cur == role) {
        if (prev == XIO_POINT_NONE) *head = XIoPoint_nextInBlock(pt);
        else if (self->m_points[prev])
            XIoPoint_setNextInBlock(self->m_points[prev], XIoPoint_nextInBlock(pt));
    }
    autoDel = (pt->m_autoDelete != 0);
    self->m_points[role] = NULL;
    pt->m_autoDelete = 0;
    --self->m_pointCount;
    if (autoDel) XClassDelete((XClass*)pt);
    return true;
}

XIoPoint* XIoDataGroup_pointAt(const XIoDataGroup* self, uint16_t role)
{
    if (!self || role >= (uint16_t)XIO_POINT_CAP) return NULL;
    return self->m_points[role];
}

int XIoDataGroup_pointCount(const XIoDataGroup* self)
{
    return self ? self->m_pointCount : 0;
}

/* ==================== 质量（纯内存读） ==================== */

XIoQuality XIoDataGroup_blockQuality(const XIoDataGroup* self, uint16_t blockId)
{
    const XIoBlock* block;
    if (!self || blockId >= (uint16_t)XIO_BLOCK_CAP) return XIoQuality_Never;
    block = self->m_blocks[blockId];
    if (!block) return XIoQuality_Never;
    /* 查询即判陈旧：只改返回值，不动块状态、不发信号——Stale 的落定与
     * qualityChanged 通知只归巡检定时器，避免查询方悄悄吃掉沿通知。 */
    if (XIoBlock_quality(block) == XIoQuality_Good &&
        XIoBlock_scheduled(block) && XIoBlock_periodMs(block) > 0u &&
        groupStaleExpired(block, groupNowMs())) {
        return XIoQuality_Stale;
    }
    return XIoBlock_quality(block);
}

XIoQuality XIoDataGroup_quality(const XIoDataGroup* self, uint16_t role)
{
    const XIoPoint* pt = groupPointConst(self, role);
    if (!pt) return XIoQuality_Never;
    return XIoDataGroup_blockQuality(self, XIoPoint_blockId(pt));
}

bool XIoDataGroup_isGood(const XIoDataGroup* self, uint16_t role)
{
    return XIoDataGroup_quality(self, role) == XIoQuality_Good;
}

/* ==================== 取值（纯内存读，最近一次快照） ==================== */

const XVariant* XIoDataGroup_value_const(const XIoDataGroup* self, uint16_t role)
{
    const XIoPoint* pt = groupPointConst(self, role);
    return pt ? XIoPoint_value_const(pt) : NULL;
}

bool XIoDataGroup_valueBool(const XIoDataGroup* self, uint16_t role, bool* out)
{
    const XIoPoint* pt = groupPointConst(self, role);
    if (!pt || !out || !XIoPoint_valueIsNumeric(pt)) return false;
    *out = XVariant_toBool(XIoPoint_value_const(pt));
    return true;
}

bool XIoDataGroup_valueInt32(const XIoDataGroup* self, uint16_t role, int32_t* out)
{
    const XIoPoint* pt = groupPointConst(self, role);
    if (!pt || !out || !XIoPoint_valueIsNumeric(pt)) return false;
    *out = XVariant_toInt32(XIoPoint_value_const(pt));
    return true;
}

bool XIoDataGroup_valueDouble(const XIoDataGroup* self, uint16_t role, double* out)
{
    const XIoPoint* pt = groupPointConst(self, role);
    if (!pt || !out || !XIoPoint_valueIsNumeric(pt)) return false;
    *out = XVariant_toDouble(XIoPoint_value_const(pt));
    return true;
}

/* ==================== 请求（受理即返回，结果经信号） ==================== */

uint32_t XIoDataGroup_write(XIoDataGroup* self, uint16_t role, const XVariant* value)
{
    return groupWriteVariant(self, role, value);
}

uint32_t XIoDataGroup_writeBool(XIoDataGroup* self, uint16_t role, bool value)
{
    XVariant v;
    uint32_t reqId;
    XVariant_init(&v, NULL, 0, XVariantType_NULL);
    XVariant_setValue_bool(&v, value);
    reqId = groupWriteVariant(self, role, &v);
    XClassDeinit((XClass*)&v);
    return reqId;
}

uint32_t XIoDataGroup_writeInt32(XIoDataGroup* self, uint16_t role, int32_t value)
{
    XVariant v;
    uint32_t reqId;
    XVariant_init(&v, NULL, 0, XVariantType_NULL);
    XVariant_setValue_int32(&v, value);
    reqId = groupWriteVariant(self, role, &v);
    XClassDeinit((XClass*)&v);
    return reqId;
}

uint32_t XIoDataGroup_writeDouble(XIoDataGroup* self, uint16_t role, double value)
{
    XVariant v;
    uint32_t reqId;
    XVariant_init(&v, NULL, 0, XVariantType_NULL);
    XVariant_setValue_double(&v, value);
    reqId = groupWriteVariant(self, role, &v);
    XClassDeinit((XClass*)&v);
    return reqId;
}

uint32_t XIoDataGroup_writeRaw(XIoDataGroup* self, uint16_t blockId,
                                  uint32_t bitOffset, const uint8_t* data, uint32_t len)
{
    XIoWriteData wd;
    XIoBlock* block;
    uint32_t reqId;
    if (!self || !self->m_link || !data || len == 0u) return 0;
    if (blockId >= (uint16_t)XIO_BLOCK_CAP) return 0;
    block = self->m_blocks[blockId];
    if (!block) return 0;
    if ((uint64_t)bitOffset + (uint64_t)len * 8u > (uint64_t)XIoBlock_byteLen(block) * 8u) {
        return 0;                                    /* 越过块窗口。 */
    }
    memset(&wd, 0, sizeof(wd));
    wd.m_blockId = blockId;
    wd.m_bitOffset = bitOffset;
    wd.m_bitLength = len * 8u;
    wd.m_data = data;
    wd.m_len = len;
    ++self->m_inFlight;                              /* 与 groupWriteVariant 同口径。 */
    reqId = groupNextReqId(self);
    if (!XIoLink_write_base(self->m_link, reqId, &wd)) {
        --self->m_inFlight;
        return 0;
    }
    return reqId;
}

uint32_t XIoDataGroup_read(XIoDataGroup* self, uint16_t blockId)
{
    uint32_t reqId;
    if (!self || !self->m_link) return 0;
    if (blockId >= (uint16_t)XIO_BLOCK_CAP || !self->m_blocks[blockId]) return 0;
    ++self->m_inFlight;                              /* 先加：当场完成也要算对。 */
    reqId = groupNextReqId(self);
    if (!XIoLink_read_base(self->m_link, reqId, blockId)) {
        --self->m_inFlight;
        return 0;
    }
    return reqId;
}

bool XIoDataGroup_cancel(XIoDataGroup* self, uint32_t reqId)
{
    if (!self || !self->m_link) return false;
    /* 在途计数不在取消时减：等链路的 Canceled 落定事件统一收口。 */
    XIoLink_cancel_base(self->m_link, reqId);
    return true;
}

int XIoDataGroup_inFlightCount(const XIoDataGroup* self)
{
    return self ? self->m_inFlight : 0;
}

/* ==================== 信号 ==================== */

void* XIoDataGroup_blockUpdated_signal(XIoDataGroup* self, uint16_t blockId)
{
    XEmitSignal(self, XIoDataGroup_blockUpdated_signal,
        XVarList_Create(XVar(uint16_t, blockId)),
        NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XIoDataGroup_qualityChanged_signal(XIoDataGroup* self, uint16_t blockId,
                                            int quality)
{
    XEmitSignal(self, XIoDataGroup_qualityChanged_signal,
        XVarList_Create(XVar(uint16_t, blockId), XVar(int, quality)),
        NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XIoDataGroup_writeFinished_signal(XIoDataGroup* self, uint32_t reqId,
                                           int status, int32_t nativeError)
{
    XEmitSignal(self, XIoDataGroup_writeFinished_signal,
        XVarList_Create(XVar(uint32_t, reqId), XVar(int, status),
                        XVar(int32_t, nativeError)),
        NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XIoDataGroup_readFinished_signal(XIoDataGroup* self, uint32_t reqId,
                                          int status)
{
    XEmitSignal(self, XIoDataGroup_readFinished_signal,
        XVarList_Create(XVar(uint32_t, reqId), XVar(int, status)),
        NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */
