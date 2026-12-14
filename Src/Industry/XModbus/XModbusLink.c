/**
 * @file       XModbusLink.c
 * @brief      Modbus 链路实现：XIoLink 的 Modbus 后端（一台从站一个链路）。
 * @details    [2026-12-06 XIoData 第 4 代] 本文件只做四件事，不含任何设备语义：
 *               1) Bind：解析声明表里的 XModbusBlockAddr，在本 Hub 的统一映射
 *                  （XModbusMapping）里为该块分配一段虚拟地址并登记
 *                  XModbusMapRange（deviceId/unitId/remoteStart = 块地址），
 *                  然后让 Hub 重新规划读组（refreshMapping）。
 *               2) 数据上行：Hub valueChanged 命中本链路的块，用
 *                  XModbusHub_values 读缓存拼成块字节（寄存器区每格 2 字节
 *                  高字节在前；位区按位打包，块内第 i 位 = 区内第 i 个点）
 *                  发 BlockData。Hub 对稳定块也发周期心跳，每来一次都发
 *                  （心跳 = 「这一段是本拍读回来的」，去重会让上层陈旧判定
 *                  误杀稳定量——2026-11-05 板端变频器遥测塌 0 实锅口径）。
 *               3) 写下行：单位写走 XModbusHub_writeValue（寄存器区的单位写
 *                  按通道组契约做半字读改写：其它位取自最近一次原始数据），
 *                  整段写走 XModbusHub_writeValues；受理后在途表登记请求号
 *                  与虚拟区间，等 writeCompleted（发射粒度 = 映射段）对回，
 *                  第一次命中即落定（契约：每个受理请求号恰好落定一次）。
 *               4) 调度：块停采/恢复、设备节拍与轮询区掩码都由本模块自动
 *                  完成，调用方（HSF、测试）不再 setMapping / setPollAreas /
 *                  setPollInterval / setUnitLimits / startPolling。
 *
 *             [停采用哪种 Hub 机制] 单块停采用的是 XModbusMapRange_WriteOnly
 *             段标志（removeRange + addRangeEx 重登记）：Hub 重建块表时
 *             「合并块里全部段都是只写才算只写块」，只写块不进读组 ⇒ 不
 *             轮询；写路径与缓存保留，输出上线对齐照旧按映射段下发。这是
 *             Hub 现成的唯一「单块粒度排除轮询」机制；区掩码是区粒度、
 *             pollInterval 是设备粒度、minPollIntervalMs 是从站粒度，都会
 *             误伤同区/同设备/同从站的其它块。
 *
 *             [停采块的按需读] 只写块不进读组，requestRefresh 对它标脏后
 *             没有读组会消费（refreshRequested 只在读组的发送判定里被检查）
 *             ⇒ 停采块的显式 read 按「临时放开 + 读完收回」实现：Read 槽
 *             先把该块段临时恢复成普通段（refreshMapping），再
 *             requestRefresh；数据到达（valueChanged）或超时/取消落定后，
 *             若块仍处于停采态再把段收回成 WriteOnly。停采是低频运行期
 *             操作，一次按需读多两次映射重建可接受；换来的是「停采只停
 *             周期采集、按需读照常」的契约原样兑现。
 *
 *             [每个 Hub 一份的共享上下文] 映射对象由 Hub 持有（setMapping
 *             转移所有权）：本 Hub 的第一个链路创建并注入，后来的链路经
 *             XModbusHub_mapping 取借用往同一张映射里加段。虚拟地址分配
 *             游标与轮询区掩码不存状态：分配时扫映射段表现算（段按
 *             virtualStart 升序，最大段尾即游标）；掩码在重算时对「本 Hub
 *             全部链路的启用块区并集」取或（只增不减，防止多链路互相覆盖）。
 *             本模块维护一张静态注册表（按 Hub 指针索引）枚举链路，节拍
 *             汇总与掩码并集都靠它。
 *
 *             [设备节拍怎么算] Hub 每拍只发一个读组、groupCursor 轮转：
 *             一圈 = 读组数 × 拍长，块的真实刷新周期 = 一圈时间。要让某块
 *             达到期望周期 P，需要拍长 ≤ P ÷ 一圈组数。本模块：
 *               - 从站读组数用「本链路启用块数」估计（Hub 可能把远端连续
 *                 段合并成更少组 ⇒ 估计值 ≥ 实际 ⇒ 算出的节拍 ≤ 精确值
 *                 ⇒ 从站最多略快于期望，绝不会慢于期望——宁可快不可慢）；
 *               - 设备轮询间隔 = 本 Hub 同一设备上所有链路
 *                 「最小启用块周期 ÷ 该链路启用块数」的最小值；
 *               - 从站级 m_minPollIntervalMs = 本链路自己的该值（慢从站
 *                 的帧间隔下限，不被快从站的节拍拖快——分级轮询口径）；
 *               - BlockPeriod 如实读回：XModbusHub_pollInterval ×
 *                 XModbusHub_readGroupCount（设备总组数 = 一圈，保守口径，
 *                 通道组的陈旧门限按它算）。
 *
 *             [Bind 与采集的关系] SetSchedule 是采集启用的唯一入口：Bind
 *             只登记地址（段以普通段登记，但不启动 Hub 轮询）；从未
 *             SetSchedule 的块不产生任何节拍需求。装配层（XIoAssembly_mount）
 *             会对每个块按声明周期调 SetSchedule，周期为 0 的块（只写命令
 *             字区）由此落成 WriteOnly 不轮询。
 *
 *             线程模型：与框架一致单线程事件循环。
 */
#include "XModbusLink.h"

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON && XINDUSTRY_MODBUS_ON && XMODBUS_HUB_ON

#include "XIoLink_Protected.h"
#include "XMemory.h"
#include "XDateTime.h"
#include <string.h>

/* ==================== 私有常量 ==================== */

/** @brief 一条链路最多登记的块数（对齐 XIO_BLOCK_CAP 的量级）。 */
#define XMODBUSLINK_MAX_BLOCKS       128
/** @brief 全进程最多同时存在的 Modbus 链路数（静态注册表容量）。 */
#define XMODBUSLINK_MAX_LINKS        32
/** @brief 在途请求表容量。Modbus 写单飞（同一设备同时只有一笔写在途），
 *         显式读按块并发；超出的请求不受理（返回 false，之后不会有任何
 *         事件——契约的安全拒绝路径）。 */
#define XMODBUSLINK_INFLIGHT_CAP     64
/** @brief 显式读的兜底超时（毫秒）。必须晚于 Hub 的在途收口时限
 *         （缺省 1000 + 宽限 200），否则 Hub 还没放弃就先判 Timeout。 */
#define XMODBUSLINK_READ_TIMEOUT_MS  3000u
/** @brief 读超时巡检定时器的周期（毫秒）。 */
#define XMODBUSLINK_SCAN_MS          250u
/** @brief 写拼装缓冲的栈上格数上限；更大的整段写临时走堆。 */
#define XMODBUSLINK_STACK_WORDS      128u

/* ==================== 私有数据结构 ==================== */

/** @brief 块表条目：一块的本链路视图（虚拟区间 + 采集状态 + 拼装缓冲）。 */
typedef struct XModbusLinkBlock {
    uint16_t m_id;             /**< 块 id（通道组口径）。 */
    uint16_t m_vStart;         /**< 本 Hub 统一空间里的虚拟起始地址。 */
    uint16_t m_count;          /**< 段长：寄存器区字数 / 位区位数。 */
    uint16_t m_byteLen;        /**< 块字节长（与 m_count 按区自洽）。 */
    uint16_t m_remote;         /**< 远端起始地址（停采/放开重登记段时原样带回）。 */
    uint16_t m_onDemand;       /**< 停采块按需读窗口引用计数（0 = 窗口关闭）。 */
    uint8_t  m_scheduled;      /**< 1 = 周期采集启用中。 */
    uint8_t  m_flags;          /**< 段当前标志（0 / XModbusMapRange_WriteOnly）。 */
    uint8_t  m_demandPending;  /**< 1 = 窗口已关、段待收回 WriteOnly（延后到
                                     巡检定时器栈执行——valueChanged 槽内
                                     禁止 refreshMapping，见
                                     xmodbusDemandClose 注释）。 */
    uint8_t  m_pad[1];         /**< 对齐填充。 */
    int      m_type;           /**< XModbusRegisterType（1..4）。 */
    uint32_t m_periodMs;       /**< 期望周期（最近一次 SetSchedule；0 = 未设）。 */
    uint8_t* m_buf;            /**< BlockData 拼装缓冲（事件借用指针）。 */
    uint16_t* m_regs;          /**< Hub 缓存读出缓冲（m_count 格）。 */
} XModbusLinkBlock;

/** @brief 块表（定容；含读超时巡检定时器）。 */
typedef struct XModbusLinkBlocks {
    XTimerId m_scanTimer;      /**< 读超时巡检定时器；XTIMER_INVALID_ID = 未起。 */
    int m_count;               /**< 已登记块数。 */
    XModbusLinkBlock m_items[XMODBUSLINK_MAX_BLOCKS];
} XModbusLinkBlocks;

/** @brief 在途请求类别。 */
enum {
    XMODBUSLINK_INFLIGHT_READ = 1,   /**< 显式读：等 valueChanged 或超时。 */
    XMODBUSLINK_INFLIGHT_WRITE = 2   /**< 写：等 writeCompleted 对回。 */
};

/** @brief 在途请求条目。 */
typedef struct XModbusLinkInFlight {
    uint32_t m_reqId;          /**< 通道组分配的请求号（非 0）。 */
    uint16_t m_blockId;        /**< 目标块。 */
    uint8_t  m_kind;           /**< XMODBUSLINK_INFLIGHT_*。 */
    uint8_t  m_pad[3];         /**< 对齐填充。 */
    int      m_type;           /**< 寄存器区（writeCompleted 对回用）。 */
    uint16_t m_vStart;         /**< 区间起点（位区=位，寄存器区=字）。 */
    uint16_t m_count;          /**< 区间点数。 */
    uint64_t m_deadlineMs;     /**< 读请求的超时点（毫秒）；写不用。 */
} XModbusLinkInFlight;

/** @brief 在途请求表（定容）。 */
typedef struct XModbusLinkInFlights {
    int m_count;
    XModbusLinkInFlight m_items[XMODBUSLINK_INFLIGHT_CAP];
} XModbusLinkInFlights;

/** @brief 静态注册表：全进程的 Modbus 链路（节拍汇总/掩码并集按 Hub 枚举）。 */
static XModbusLink* s_xmodbusLinks[XMODBUSLINK_MAX_LINKS];

/* ==================== 区助手 ==================== */

/** @brief XModbusRegisterType 是否合法（1..4）。 */
static bool xmodbusTypeValid(int type)
{
    return type >= (int)XModbusDiscreteInputs && type <= (int)XModbusHoldingRegisters;
}

/** @brief 该区是否位区（离散输入/线圈按位打包；输入/保持寄存器每格 2 字节）。 */
static bool xmodbusTypeIsBits(int type)
{
    return type == (int)XModbusDiscreteInputs || type == (int)XModbusCoils;
}

/** @brief 块字节长与段长按区自洽：寄存器区 count×2；位区 (count+7)/8。 */
static bool xmodbusByteLenMatches(int type, uint16_t count, uint16_t byteLen)
{
    uint32_t expect = xmodbusTypeIsBits(type)
        ? (uint32_t)((count + 7u) / 8u)
        : (uint32_t)count * 2u;
    return (uint32_t)byteLen == expect;
}

/* ==================== 块表/在途表小助手 ==================== */

static XModbusLinkBlock* xmodbusBlockById(XModbusLink* self, uint16_t blockId)
{
    XModbusLinkBlocks* blocks;
    int i;
    if (!self) return NULL;
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    if (!blocks) return NULL;
    for (i = 0; i < blocks->m_count; ++i) {
        if (blocks->m_items[i].m_id == blockId) return &blocks->m_items[i];
    }
    return NULL;
}

static const XModbusLinkBlock* xmodbusBlockByIdConst(const XModbusLink* self,
                                                     uint16_t blockId)
{
    XModbusLinkBlocks* blocks;
    int i;
    if (!self) return NULL;
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    if (!blocks) return NULL;
    for (i = 0; i < blocks->m_count; ++i) {
        if (blocks->m_items[i].m_id == blockId) return &blocks->m_items[i];
    }
    return NULL;
}

static XModbusLinkInFlight* xmodbusInFlightFind(XModbusLink* self, uint32_t reqId)
{
    XModbusLinkInFlights* table;
    int i;
    if (!self) return NULL;
    table = (XModbusLinkInFlights*)self->m_inFlight;
    if (!table) return NULL;
    for (i = 0; i < table->m_count; ++i) {
        if (table->m_items[i].m_reqId == reqId) return &table->m_items[i];
    }
    return NULL;
}

/** @brief 在途登记；表满返回 NULL（调用方按「不受理」处理）。 */
static XModbusLinkInFlight* xmodbusInFlightAdd(XModbusLink* self, uint32_t reqId,
                                               uint16_t blockId, uint8_t kind,
                                               int type, uint16_t vStart,
                                               uint16_t count, uint64_t nowMs)
{
    XModbusLinkInFlights* table;
    XModbusLinkInFlight* f;
    if (!self) return NULL;
    table = (XModbusLinkInFlights*)self->m_inFlight;
    if (!table) return NULL;
    if (table->m_count >= XMODBUSLINK_INFLIGHT_CAP) return NULL;
    f = &table->m_items[table->m_count++];
    f->m_reqId = reqId;
    f->m_blockId = blockId;
    f->m_kind = kind;
    f->m_type = type;
    f->m_vStart = vStart;
    f->m_count = count;
    f->m_deadlineMs = (kind == XMODBUSLINK_INFLIGHT_READ)
        ? nowMs + (uint64_t)XMODBUSLINK_READ_TIMEOUT_MS : (uint64_t)0;
    return f;
}

/** @brief 摘除在途条目（swap 尾部；表无序）。 */
static void xmodbusInFlightRemove(XModbusLink* self, XModbusLinkInFlight* f)
{
    XModbusLinkInFlights* table;
    int idx;
    if (!self || !f) return;
    table = (XModbusLinkInFlights*)self->m_inFlight;
    if (!table) return;
    idx = (int)(f - &table->m_items[0]);
    if (idx < 0 || idx >= table->m_count) return;
    table->m_items[idx] = table->m_items[table->m_count - 1];
    --table->m_count;
}

/* ==================== 静态注册表 ==================== */

/** @brief 链路登记（构造时）；表满静默丢弃（只损失节拍汇总精度）。 */
static void xmodbusRegAdd(XModbusLink* link)
{
    int i;
    if (!link || !link->m_hub) return;
    for (i = 0; i < XMODBUSLINK_MAX_LINKS; ++i) {
        if (s_xmodbusLinks[i] == NULL) {
            s_xmodbusLinks[i] = link;
            return;
        }
    }
}

/** @brief 链路注销（析构时）。 */
static void xmodbusRegRemove(XModbusLink* link)
{
    int i;
    if (!link) return;
    for (i = 0; i < XMODBUSLINK_MAX_LINKS; ++i) {
        if (s_xmodbusLinks[i] == link) {
            s_xmodbusLinks[i] = NULL;
            return;
        }
    }
}

/* ==================== 映射（每个 Hub 一张，Hub 持有） ==================== */

/**
 * @brief 确保本 Hub 有映射管理器：第一个链路创建并注入（所有权随 setMapping
 *        转移给 Hub），后续链路直接借用。调用方不再自己 setMapping。
 */
static bool xmodbusMappingEnsure(XModbusLink* self)
{
    XModbusMapping* map;
    if (!self->m_hub) return false;
    map = XModbusHub_mapping(self->m_hub);
    if (map) return true;
    map = XModbusMapping_create();
    if (!map) return false;
    XModbusHub_setMapping(self->m_hub, map);   /* 所有权转移 Hub。 */
    return true;
}

/** @brief 本 Hub 的映射（借用）；无则 NULL。 */
static XModbusMapping* xmodbusMappingOf(const XModbusLink* self)
{
    return (self && self->m_hub) ? XModbusHub_mapping(self->m_hub) : NULL;
}

/**
 * @brief 在统一空间为本区分配一段不重叠的虚拟区间。
 * @details 游标现算：段表按 virtualStart 升序，最大段尾即下一可用起点；
 *          跨越 0xFFFF 回绕则拒绝（映射层同样拒绝回绕段）。
 */
static bool xmodbusAllocVirtual(const XModbusMapping* map, int type, uint16_t count,
                                uint16_t* outStart)
{
    size_t i;
    size_t n;
    uint32_t end = 0;
    if (!map || !outStart || count == 0) return false;
    n = XModbusMapping_rangeCount_const(map, (XModbusRegisterType)type);
    for (i = 0; i < n; ++i) {
        const XModbusMapRange* r =
            XModbusMapping_rangeAt_const(map, (XModbusRegisterType)type, i);
        uint32_t e;
        if (!r) continue;
        e = (uint32_t)r->virtualStart + (uint32_t)r->count;
        if (e > end) end = e;
    }
    if (end + (uint32_t)count > 0x10000u) return false;   /* 16 位空间放不下。 */
    *outStart = (uint16_t)end;
    return true;
}

/**
 * @brief 切换一块映射段的只写标志（停采/恢复、按需读窗口开/关的唯一落点）。
 * @param writeOnly true = 停采（段标 WriteOnly，不进读组）；false = 放开。
 * @return 成功 true；幂等：段标志已是目标态时直接成功（避免无谓的
 *         refreshMapping 重建整表）。
 */
static bool xmodbusApplyFlags(XModbusLink* self, XModbusLinkBlock* b, bool writeOnly)
{
    XModbusMapping* map = xmodbusMappingOf(self);
    const uint8_t target = writeOnly ? (uint8_t)XModbusMapRange_WriteOnly : (uint8_t)0;
    if (!map || !b) return false;
    if (b->m_flags == target) return true;
    if (!XModbusMapping_removeRange(map, (XModbusRegisterType)b->m_type, b->m_vStart))
        return false;
    if (!XModbusMapping_addRangeEx(map, (XModbusRegisterType)b->m_type,
                                   b->m_vStart, b->m_count,
                                   self->m_deviceId, (int)self->m_unit,
                                   b->m_remote, 0, target)) {
        /* 重登记失败：段已摘除。按最安全口径登记回只写（不轮询不误写），
         * 并把失败如实上交（Bind/SetSchedule 调用点拿 false）。 */
        b->m_flags = (uint8_t)XModbusMapRange_WriteOnly;
        b->m_scheduled = 0;
        XModbusHub_refreshMapping(self->m_hub);
        return false;
    }
    b->m_flags = target;
    XModbusHub_refreshMapping(self->m_hub);
    return true;
}

/** @brief 从映射里摘掉一块的段（Unbind/析构；段不存在时无害）。 */
static void xmodbusMappingDrop(XModbusLink* self, const XModbusLinkBlock* b)
{
    XModbusMapping* map = xmodbusMappingOf(self);
    if (!map || !b) return;
    if (XModbusMapping_removeRange(map, (XModbusRegisterType)b->m_type, b->m_vStart))
        XModbusHub_refreshMapping(self->m_hub);
}

/* ==================== 停采块的按需读窗口 ==================== */

/* 前向声明：DemandClose 归还窗口时要确保巡检定时器在跑（延后收回）。 */
static void xmodbusEnsureScan(XModbusLink* self);

/**
 * @brief 为一次按需读打开窗口：轮询块本就可达；停采块把段临时放开成普通段。
 * @return 放开失败 false（调用方拒绝受理）。
 */
static bool xmodbusDemandOpen(XModbusLink* self, XModbusLinkBlock* b)
{
    if (!b) return false;
    if (b->m_scheduled) return true;             /* 轮询块无需窗口。 */
    if (b->m_onDemand == 0 && b->m_flags != 0) {
        if (!xmodbusApplyFlags(self, b, false)) return false;
    }
    ++b->m_onDemand;
    return true;
}

/**
 * @brief 一次读落定后归还窗口；引用归零且仍停采时把段收回 WriteOnly。
 * @details 收回动作**延后**到巡检定时器栈执行（只置 m_demandPending 并确保
 *          定时器在跑）：本函数会被 valueChanged 信号槽调用，而 Hub 的回填
 *          循环在发射 valueChanged 之后还要继续写块对象（lastOkMs /
 *          refreshRequested 等）——在槽内 refreshMapping 会重建并释放 Hub
 *          的块表，让 Hub 回填循环摸到已释放内存。上层调用栈（Read/
 *          Cancel/SetSchedule/Stop）不受此限，但统一延后路径最简单。
 */
static void xmodbusDemandClose(XModbusLink* self, XModbusLinkBlock* b)
{
    if (!b || b->m_scheduled || b->m_onDemand == 0) return;
    --b->m_onDemand;
    if (b->m_onDemand == 0 && b->m_flags == 0) {
        b->m_demandPending = 1;
        xmodbusEnsureScan(self);
    }
}

/* ==================== 事件发射 ==================== */

/** @brief 统一的事件装填与发射（无接收者时 XIoLink_emitEvent 内静默丢弃）。 */
static void xmodbusEmit(XModbusLink* self, int type, uint32_t reqId, uint16_t blockId,
                        int status, int32_t nativeError, const uint8_t* data,
                        uint32_t len, uint64_t tsMs)
{
    XIoLinkEvent ev;
    if (!self) return;
    memset(&ev, 0, sizeof(ev));
    ev.m_type = type;
    ev.m_reqId = reqId;
    ev.m_blockId = blockId;
    ev.m_status = status;
    ev.m_nativeError = nativeError;
    ev.m_data = data;
    ev.m_len = len;
    ev.m_timestampMs = tsMs;
    XIoLink_emitEvent(&self->m_base, &ev);
}

/* ==================== 在途落定 ==================== */

/**
 * @brief 在途请求落定：发对应完成事件并摘表。
 * @note  不处理按需读窗口——Stop/Unbind 的批量落定不能碰块（Unbind 随后
 *        整块摘除、Stop 之后窗口单独收回），窗口归还是常规路径专属。
 */
static void xmodbusInFlightSettleCore(XModbusLink* self, XModbusLinkInFlight* f,
                                      int status, int32_t nativeError)
{
    int evType;
    if (!self || !f) return;
    evType = (f->m_kind == XMODBUSLINK_INFLIGHT_WRITE)
        ? XIoLinkEvent_WriteDone : XIoLinkEvent_ReadDone;
    xmodbusEmit(self, evType, f->m_reqId, f->m_blockId, status, nativeError,
                NULL, 0, (uint64_t)0);
    xmodbusInFlightRemove(self, f);
}

/** @brief 读请求落定 + 归还按需读窗口（数据到达/超时/取消的常规路径）。 */
static void xmodbusSettleRead(XModbusLink* self, XModbusLinkInFlight* f, int status)
{
    XModbusLinkBlock* b;
    if (!self || !f) return;
    b = xmodbusBlockById(self, f->m_blockId);
    xmodbusInFlightSettleCore(self, f, status, 0);
    if (b) xmodbusDemandClose(self, b);
}

/** @brief 全部在途以 Canceled 落定（Stop 契约；不碰块）。 */
static void xmodbusSettleAllCanceled(XModbusLink* self)
{
    XModbusLinkInFlights* table;
    if (!self) return;
    table = (XModbusLinkInFlights*)self->m_inFlight;
    if (!table) return;
    while (table->m_count > 0) {
        xmodbusInFlightSettleCore(self, &table->m_items[table->m_count - 1],
                                  XIoStatus_Canceled, 0);
    }
}

/* ==================== 读超时兜底 ==================== */

/** @brief 起读超时巡检定时器（重复型；无在读在途时在巡检里自停）。 */
static void xmodbusEnsureScan(XModbusLink* self)
{
    XModbusLinkBlocks* blocks;
    if (!self) return;
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    if (!blocks || blocks->m_scanTimer != XTIMER_INVALID_ID) return;
    blocks->m_scanTimer = XObject_startTimer((XObject*)self,
                                             (uint64_t)XMODBUSLINK_SCAN_MS,
                                             XTimerType_CoarseTimer);
}

static void xmodbusStopScan(XModbusLink* self)
{
    XModbusLinkBlocks* blocks;
    if (!self) return;
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    if (!blocks || blocks->m_scanTimer == XTIMER_INVALID_ID) return;
    XObject_killTimer((XObject*)self, blocks->m_scanTimer);
    blocks->m_scanTimer = XTIMER_INVALID_ID;
}

/**
 * @brief 巡检：收回待收回的停采块窗口 + 过期的显式读落定 Timeout。
 * @return 还有待办（在读在途或待收回块）true。
 * @note  本函数跑在定时器事件栈（非 Hub 回调栈），refreshMapping 安全。
 */
static bool xmodbusScanOnce(XModbusLink* self)
{
    XModbusLinkBlocks* blocks;
    XModbusLinkInFlights* table;
    uint64_t now = 0;
    int i;
    bool busy = false;
    if (!self) return false;
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    table = (XModbusLinkInFlights*)self->m_inFlight;
    /* ① 停采块窗口的延后收回（见 xmodbusDemandClose 注释）。 */
    if (blocks) {
        for (i = 0; i < blocks->m_count; ++i) {
            XModbusLinkBlock* b = &blocks->m_items[i];
            if (!b->m_demandPending) continue;
            b->m_demandPending = 0;
            if (!b->m_scheduled && b->m_onDemand == 0 && b->m_flags == 0)
                (void)xmodbusApplyFlags(self, b, true);
        }
    }
    /* ② 读超时兜底。 */
    if (table) {
        now = (uint64_t)XDateTime_currentMSecsSinceEpoch();
        /* 倒序扫：落定用 swap 尾摘，倒序不会跳条目。 */
        for (i = table->m_count - 1; i >= 0; --i) {
            XModbusLinkInFlight* f = &table->m_items[i];
            if (f->m_kind != XMODBUSLINK_INFLIGHT_READ) continue;
            if (now < f->m_deadlineMs) continue;
            xmodbusSettleRead(self, f, XIoStatus_Timeout);
        }
        for (i = 0; i < table->m_count; ++i) {
            if (table->m_items[i].m_kind == XMODBUSLINK_INFLIGHT_READ) {
                busy = true;
                break;
            }
        }
    }
    if (blocks) {
        for (i = 0; i < blocks->m_count; ++i) {
            if (blocks->m_items[i].m_demandPending) {
                busy = true;
                break;
            }
        }
    }
    return busy;
}

/* ==================== 节拍与轮询（自动完成，调用方不再配置 Hub） ==================== */

/**
 * @brief 本链路的节拍候选值：最小启用块周期 ÷ 启用块数（毫秒）；无启用块 0。
 * @note  分母是从站读组数的估计值（Hub 合并远端连续段只会让实际组数更少
 *        ⇒ 估计 ≥ 实际 ⇒ 结果 ≤ 精确节拍 ⇒ 从站最多略快，绝不慢于期望）。
 */
static uint32_t xmodbusLinkWantMs(XModbusLink* self)
{
    XModbusLinkBlocks* blocks;
    uint32_t minP = 0;
    int k = 0;
    int i;
    if (!self) return 0;
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    if (!blocks) return 0;
    for (i = 0; i < blocks->m_count; ++i) {
        const XModbusLinkBlock* b = &blocks->m_items[i];
        if (!b->m_scheduled || b->m_periodMs == 0) continue;
        ++k;
        if (minP == 0 || b->m_periodMs < minP) minP = b->m_periodMs;
    }
    if (k == 0 || minP == 0) return 0;
    return minP / (uint32_t)k;
}

/** @brief 本链路是否有启用块。 */
static bool xmodbusHasScheduled(XModbusLink* self)
{
    XModbusLinkBlocks* blocks;
    int i;
    if (!self) return false;
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    if (!blocks) return false;
    for (i = 0; i < blocks->m_count; ++i) {
        if (blocks->m_items[i].m_scheduled) return true;
    }
    return false;
}

/**
 * @brief 重算总线侧的一切节拍配置（Bind/SetSchedule/Start/Unbind 后调用）。
 * @details ① 设备轮询间隔 = 本 Hub 同一设备上所有链路节拍候选的最小值
 *          （链路只管自己的从站，汇总在注册表上做）；② 本从站
 *          m_minPollIntervalMs = 本链路候选值（慢从站帧间隔下限，不被
 *          快节拍拖快——分级轮询口径；其它约束字段取装配层 SetUnitLimits
 *          的值原样带上）；③ 轮询区掩码 = Hub 现有掩码 ∪ 本 Hub 全部链路
 *          启用块的区（只增不减，防多链路互相覆盖）；④ 已启动且有启用块
 *          时确保 Hub 轮询在跑。全部尽力而为：Hub 侧各调用自带拒绝，
 *          失败静默（下一次重算会再试）。
 */
static void xmodbusRecalcBus(XModbusLink* self)
{
    XModbusHub* hub;
    uint32_t want;
    uint32_t best;
    unsigned mask;
    int i;
    if (!self || !self->m_hub) return;
    hub = self->m_hub;
    want = xmodbusLinkWantMs(self);

    /* ① 设备节拍：同 Hub 同设备全部链路取最小；**全部链路都无启用块 ⇒ 0
     *   （停该设备的轮询定时器）**。
     * [2026-12-06 第 4 代根修] **节拍没变就不重设**：XModbusHub_setPollInterval
     * 在 Hub 已轮询时会 killTimer + 重新 startTimer，定时器相位被清零。
     * SetSchedule 每个块调用一次（M512 单站 27 块 ⇒ 27 次重算），无条件重设
     * 会把该设备的轮询定时器反复重置 ⇒ 该设备永远等不到下一拍、读组发出
     * 第一批后彻底停摆（现场：多站共 Hub 时第二站"轮询停滞 成功=0 失败=0"）。
     * 只在目标节拍与当前值真正不同时才调。
     * [2026-12-10 停采停机] 旧实现 best==0 时跳过 ⇒ 全部块停采后设备定时器
     * 仍按旧节拍空转（N7「停采 ⇒ 设备节拍 0」红）。目标值为 0 就要下发 0
     * （hub 侧 0 = 该设备不轮询、定时器停）。 */
    best = want;
    for (i = 0; i < XMODBUSLINK_MAX_LINKS; ++i) {
        XModbusLink* other = s_xmodbusLinks[i];
        uint32_t w;
        if (!other || other == self || other->m_hub != hub) continue;
        if (other->m_deviceId != self->m_deviceId) continue;
        w = xmodbusLinkWantMs(other);
        if (w > 0 && (best == 0 || w < best)) best = w;
    }
    if ((uint32_t)XModbusHub_pollInterval(hub, self->m_deviceId) != best) {
        (void)XModbusHub_setPollInterval(hub, self->m_deviceId, best);
    }

    /* ② 从站帧间隔下限（分级轮询）。 */
    if (want > 0) {
        XModbusHubUnitLimits lim = self->m_limits;   /* 值拷贝；init 已清零。 */
        lim.m_minPollIntervalMs = want;
        (void)XModbusHub_setUnitLimits(hub, self->m_deviceId,
                                       (int)self->m_unit, &lim);
    }

    /* ③ 轮询区掩码并集（含 Hub 现有掩码，只增不减）。 */
    mask = hub->m_pollAreas;
    for (i = 0; i < XMODBUSLINK_MAX_LINKS; ++i) {
        XModbusLink* other = s_xmodbusLinks[i];
        XModbusLinkBlocks* blocks;
        int j;
        if (!other || other->m_hub != hub) continue;
        blocks = (XModbusLinkBlocks*)other->m_blocks;
        if (!blocks) continue;
        for (j = 0; j < blocks->m_count; ++j) {
            if (!blocks->m_items[j].m_scheduled) continue;
            mask |= (1u << blocks->m_items[j].m_type);
        }
    }
    XModbusHub_setPollAreas(hub, mask);   /* 内部同值早退，无谓重建不发生。 */

    /* ④ 确保轮询在跑（幂等；未启动的链路不动 Hub——Start 时再来）。 */
    if (self->m_started && xmodbusHasScheduled(self) && !XModbusHub_isPolling(hub))
        XModbusHub_startPolling(hub);
}

/* ==================== 数据上行：块字节拼装 ==================== */

/**
 * @brief 读 Hub 缓存把一块拼成字节并发 BlockData。
 * @details 寄存器区每格 2 字节高字节在前（网络序，声明表用
 *          XIO_DESC(U16/S16) 即大端）；位区按位打包，块内第 i 位 = 区内
 *          第 i 个点（声明表用 XIO_BIT(i)）。区间有洞（不该发生：块=段
 *          一一对应）时该格是 0xFFFF 哨兵，照拼——数据缺失由 BlockOffline
 *          / 读超时路径兜底，不在拼装处伪造值。
 */
static void xmodbusEmitBlockData(XModbusLink* self, XModbusLinkBlock* b)
{
    uint64_t now;
    if (!self || !self->m_hub || !b) return;
    if (!b->m_buf || !b->m_regs) return;
    (void)XModbusHub_values(self->m_hub, (XModbusRegisterType)b->m_type,
                            b->m_vStart, b->m_count, b->m_regs);
    memset(b->m_buf, 0, (size_t)b->m_byteLen);
    if (xmodbusTypeIsBits(b->m_type)) {
        uint16_t i;
        for (i = 0; i < b->m_count; ++i) {
            if (b->m_regs[i] & 1u) b->m_buf[i >> 3] |= (uint8_t)(1u << (i & 7u));
        }
    } else {
        uint16_t i;
        for (i = 0; i < b->m_count; ++i) {
            b->m_buf[(uint32_t)i * 2u] = (uint8_t)(b->m_regs[i] >> 8);
            b->m_buf[(uint32_t)i * 2u + 1u] = (uint8_t)(b->m_regs[i] & 0xFFu);
        }
    }
    now = (uint64_t)XDateTime_currentMSecsSinceEpoch();
    xmodbusEmit(self, XIoLinkEvent_BlockData, 0u, b->m_id, XIoStatus_Ok, 0,
                b->m_buf, (uint32_t)b->m_byteLen, now);
}

/** @brief 值变化/心跳到达：落定该块上的显式读在途（先数据后完成）。 */
static void xmodbusSettleReadsOfBlock(XModbusLink* self, uint16_t blockId)
{
    XModbusLinkInFlights* table;
    int i;
    if (!self) return;
    table = (XModbusLinkInFlights*)self->m_inFlight;
    if (!table) return;
    for (i = table->m_count - 1; i >= 0; --i) {
        XModbusLinkInFlight* f = &table->m_items[i];
        if (f->m_kind != XMODBUSLINK_INFLIGHT_READ) continue;
        if (f->m_blockId != blockId) continue;
        xmodbusSettleRead(self, f, XIoStatus_Ok);
    }
}

/* ==================== Hub 信号槽（Start 建、Stop 断） ==================== */

/**
 * @brief Hub valueChanged：命中本链路的块，发 BlockData + 落定在途读。
 * @param receiver 连接的接收者（即本链路），不是 Hub——RawReceiver 口径，
 *        禁止按 Hub 强转。
 */
static void VXModbusLink_onValueChanged(XObject* receiver, XVarList* args)
{
    XModbusLink* self;
    XModbusLinkBlocks* blocks;
    int type;
    int vStart;
    int count;
    int i;
    if (!receiver || !args) return;
    self = (XModbusLink*)receiver;
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    if (!blocks) return;
    /* 手动解包（Hub 发射端 int type / int vStart / int count）；
     * 不用 XVarList_args_N 宏——它展开成「const int const」双限定符，
     * MSVC C 模式报 C4114。
     * [2026-12-08 多链路共用一帧的游标复位] XVarList_arg 每读一个参数就把
     * args 内部的读取游标前移，游标随 args 对象走。同一 Hub 的**多条链路**
     * 都直连 valueChanged 时，一帧广播按快照顺序逐个直调槽：第一条链路读
     * 完游标已到尾，第二条链路读到的是越界垃圾 ⇒ 参数校验不过 ⇒ 该链路
     * 永远收不到 BlockData（现场：多站共 Hub 时第二站整体无数据、动作
     * 全部监督超时）。解包前必须 XVarList_start 复位游标——本框架多订阅者
     * 直连同一信号的固定姿势（XVfdDevice 的信号槽同款）。 */
    XVarList_start(args);
    type = XVarList_arg(args, int);
    vStart = XVarList_arg(args, int);
    count = XVarList_arg(args, int);
    if (!xmodbusTypeValid(type) || vStart < 0 || count <= 0) return;
    for (i = 0; i < blocks->m_count; ++i) {
        XModbusLinkBlock* b = &blocks->m_items[i];
        uint32_t s0 = (uint32_t)b->m_vStart;
        uint32_t e0 = s0 + (uint32_t)b->m_count;
        uint32_t s1 = (uint32_t)vStart;
        uint32_t e1 = s1 + (uint32_t)count;
        if (b->m_type != type) continue;
        if (s1 >= e0 || s0 >= e1) continue;   /* 区间不相交。 */
        /* 停采且无按需读窗口的块：不发 BlockData、不结算显式读（此时必无
         * 在读在途——Read 受理必先开窗口、SetSchedule 停采/Stop/Unbind 都
         * 强制清算在途与窗口，见各自实现）。为什么：Hub 的缓存块按「同区
         * 同从站远端连续」合并、读组整块下发（Hub 重建块表：全部段只写才
         * 算只写块），停采段的远端恰好与启用段连续时，总线会把停采段一起
         * 读回并按段切片发 valueChanged——那不是这块的采集，不能伪装成
         * 「块数据到达」（否则停采块初态就有值、停采后点值跟着总线走，
         * 「停采只停周期采集」的契约被总线合并粒度击穿）。按需读窗口开着
         * 时例外：窗口内的读正是要拿这段数据。 */
        if (!b->m_scheduled && b->m_onDemand == 0) continue;
        xmodbusEmitBlockData(self, b);
        xmodbusSettleReadsOfBlock(self, b->m_id);
    }
}

/**
 * @brief Hub writeCompleted：与在途写请求的区间相交即落定。
 * @details Hub 收口按映射段逐段发射（发射粒度=映射段），请求的子区间
 *          落在段内，相交即命中。ok=false 是失败沿（每意图至多一次），
 *          第一次命中即落定——契约要求每个受理请求恰好落定一次。
 */
static void VXModbusLink_onWriteCompleted(XObject* receiver, XVarList* args)
{
    XModbusLink* self;
    XModbusLinkInFlights* table;
    int type;
    int vStart;
    int count;
    bool ok;
    int i;
    if (!receiver || !args) return;
    self = (XModbusLink*)receiver;
    table = (XModbusLinkInFlights*)self->m_inFlight;
    if (!table) return;
    /* 手动解包（Hub 发射端 int type / int vStart / int count / bool ok）。
     * [2026-12-08] 解包前 XVarList_start 复位游标：多链路直连同一信号时，
     * args 的读取游标被前一个槽共享消耗（详见 onValueChanged 内的根因注）。 */
    XVarList_start(args);
    type = XVarList_arg(args, int);
    vStart = XVarList_arg(args, int);
    count = XVarList_arg(args, int);
    ok = XVarList_arg(args, bool);
    if (!xmodbusTypeValid(type) || vStart < 0 || count <= 0) return;
    for (i = table->m_count - 1; i >= 0; --i) {
        XModbusLinkInFlight* f = &table->m_items[i];
        uint32_t s0;
        uint32_t e0;
        uint32_t s1 = (uint32_t)vStart;
        uint32_t e1 = s1 + (uint32_t)count;
        if (f->m_kind != XMODBUSLINK_INFLIGHT_WRITE) continue;
        if (f->m_type != type) continue;
        s0 = (uint32_t)f->m_vStart;
        e0 = s0 + (uint32_t)f->m_count;
        if (s1 >= e0 || s0 >= e1) continue;
        xmodbusInFlightSettleCore(self, f,
                                  ok ? XIoStatus_Ok : XIoStatus_Failed, 0);
    }
}

/**
 * @brief Hub unitLost：本从站失联 ⇒ 本链路所有块各发一次 BlockOffline。
 * @note  unitAlive 不发事件（契约：下一拍数据到达自然回 Good）。
 */
static void VXModbusLink_onUnitLost(XObject* receiver, XVarList* args)
{
    XModbusLink* self;
    XModbusLinkBlocks* blocks;
    int deviceId;
    int unitId;
    int i;
    if (!receiver || !args) return;
    self = (XModbusLink*)receiver;
    /* 手动解包（Hub 发射端 int deviceId / int unitId）。
     * [2026-12-08] 解包前 XVarList_start 复位游标（根因注见 onValueChanged）。 */
    XVarList_start(args);
    deviceId = XVarList_arg(args, int);
    unitId = XVarList_arg(args, int);
    if (deviceId != self->m_deviceId || unitId != (int)self->m_unit) return;
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    if (!blocks) return;
    for (i = 0; i < blocks->m_count; ++i) {
        xmodbusEmit(self, XIoLinkEvent_BlockOffline, 0u, blocks->m_items[i].m_id,
                    XIoStatus_Offline, 0, NULL, 0, (uint64_t)0);
    }
}

/* ==================== 虚槽实现（签名 = XIoLink.h 的 XIoLink*Fn） ==================== */

/**
 * @brief Bind：解析 XModbusBlockAddr、分配虚拟段、登记映射、让 Hub 重排读组。
 * @details 段以普通段（flags=0）登记；周期采集由 SetSchedule 显式启用——
 *          Bind 只登记地址不启用采集（Start 之前本模块不会 startPolling）。
 *          byteLen 与区/段长不自洽（寄存器区非 count×2、位区非
 *          (count+7)/8）即拒绝：块字节窗口是解码的边界，错了整块是垃圾。
 */
static bool VXModbusLink_Bind(XIoLink* base, uint16_t blockId, const void* native,
                              uint16_t byteLen)
{
    XModbusLink* self = (XModbusLink*)base;
    const XModbusBlockAddr* addr;
    XModbusMapping* map;
    XModbusLinkBlocks* blocks;
    XModbusLinkBlock* slot;
    uint16_t vStart = 0;
    uint8_t* buf;
    uint16_t* regs;
    int i;
    if (!self || !self->m_hub || !native || byteLen == 0) return false;
    addr = (const XModbusBlockAddr*)native;
    if (!xmodbusTypeValid((int)addr->m_area)) return false;
    if (addr->m_count == 0) return false;
    if (!xmodbusByteLenMatches((int)addr->m_area, addr->m_count, byteLen)) return false;
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    if (!blocks) return false;
    for (i = 0; i < blocks->m_count; ++i) {
        if (blocks->m_items[i].m_id == blockId) return false;   /* 块已登记。 */
    }
    if (blocks->m_count >= XMODBUSLINK_MAX_BLOCKS) return false;
    if (!xmodbusMappingEnsure(self)) return false;
    map = xmodbusMappingOf(self);
    if (!map) return false;
    if (!xmodbusAllocVirtual(map, (int)addr->m_area, addr->m_count, &vStart)) return false;
    if (!XModbusMapping_addRangeEx(map, (XModbusRegisterType)addr->m_area,
                                   vStart, addr->m_count,
                                   self->m_deviceId, (int)self->m_unit,
                                   addr->m_address, 0, 0)) return false;
    /* 缓冲分配失败要回滚映射段（失败路径零副作用）。 */
    buf = (uint8_t*)XMemory_malloc((size_t)byteLen, XCLASS_DEFAULT_MEMORY_TYPE);
    regs = (uint16_t*)XMemory_malloc((size_t)addr->m_count * sizeof(uint16_t),
                                     XCLASS_DEFAULT_MEMORY_TYPE);
    if (!buf || !regs) {
        if (buf) XMemory_free(buf, XCLASS_DEFAULT_MEMORY_TYPE);
        if (regs) XMemory_free(regs, XCLASS_DEFAULT_MEMORY_TYPE);
        (void)XModbusMapping_removeRange(map, (XModbusRegisterType)addr->m_area, vStart);
        XModbusHub_refreshMapping(self->m_hub);
        return false;
    }
    slot = &blocks->m_items[blocks->m_count++];
    slot->m_id = blockId;
    slot->m_vStart = vStart;
    slot->m_count = addr->m_count;
    slot->m_byteLen = byteLen;
    slot->m_remote = addr->m_address;
    slot->m_onDemand = 0;
    slot->m_scheduled = 0;
    slot->m_flags = 0;
    slot->m_demandPending = 0;
    slot->m_periodMs = 0;
    slot->m_type = (int)addr->m_area;
    slot->m_buf = buf;
    slot->m_regs = regs;
    XModbusHub_refreshMapping(self->m_hub);   /* 让 Hub 重排块表/视图/读组。 */
    return true;
}

/**
 * @brief Unbind：摘块表、摘映射段、重算节拍。
 * @details 块的在途请求立即以 Failed 落定并摘除：段已从映射移除，Hub 不会
 *          再为它发任何完成事件，等下去只会悬挂（契约要求每个受理请求
 *          恰好落定一次）。显式读本有超时兜底，提前落定只是更快。
 */
static bool VXModbusLink_Unbind(XIoLink* base, uint16_t blockId)
{
    XModbusLink* self = (XModbusLink*)base;
    XModbusLinkBlocks* blocks;
    XModbusLinkInFlights* table;
    XModbusLinkBlock* b = NULL;
    int idx = -1;
    int i;
    if (!self) return false;
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    table = (XModbusLinkInFlights*)self->m_inFlight;
    if (!blocks) return false;
    for (i = 0; i < blocks->m_count; ++i) {
        if (blocks->m_items[i].m_id == blockId) {
            b = &blocks->m_items[i];
            idx = i;
            break;
        }
    }
    if (!b) return false;
    /* 在途请求先落定（不碰按需读窗口——段马上整块摘除）。 */
    if (table) {
        for (i = table->m_count - 1; i >= 0; --i) {
            if (table->m_items[i].m_blockId == blockId)
                xmodbusInFlightSettleCore(self, &table->m_items[i],
                                          XIoStatus_Failed, 0);
        }
    }
    xmodbusMappingDrop(self, b);
    if (b->m_buf) XMemory_free(b->m_buf, XCLASS_DEFAULT_MEMORY_TYPE);
    if (b->m_regs) XMemory_free(b->m_regs, XCLASS_DEFAULT_MEMORY_TYPE);
    blocks->m_items[idx] = blocks->m_items[blocks->m_count - 1];
    --blocks->m_count;
    xmodbusRecalcBus(self);   /* 启用块可能变少：节拍/掩码重算（幂等）。 */
    return true;
}

/**
 * @brief Start：订阅 Hub 三信号（Direct | RawReceiver）+ 自动接通轮询。
 * @note  幂等：已启动直接成功。任一订阅失败回滚已建立的，保持一致状态。
 */
static bool VXModbusLink_Start(XIoLink* base)
{
    XModbusLink* self = (XModbusLink*)base;
    if (!self || !self->m_hub) return false;
    if (self->m_started) return true;
    self->m_valueConn =
        XObject_connect((XObject*)self->m_hub,
                        XSignal(XModbusHub_valueChanged_signal),
                        (XObject*)self, VXModbusLink_onValueChanged,
                        XConnectionType_Direct | XConnectionType_RawReceiver);
    self->m_doneConn =
        XObject_connect((XObject*)self->m_hub,
                        XSignal(XModbusHub_writeCompleted_signal),
                        (XObject*)self, VXModbusLink_onWriteCompleted,
                        XConnectionType_Direct | XConnectionType_RawReceiver);
    self->m_lostConn =
        XObject_connect((XObject*)self->m_hub,
                        XSignal(XModbusHub_unitLost_signal),
                        (XObject*)self, VXModbusLink_onUnitLost,
                        XConnectionType_Direct | XConnectionType_RawReceiver);
    if (!self->m_valueConn || !self->m_doneConn || !self->m_lostConn) {
        if (self->m_valueConn) {
            XObject_disconnect_2(self->m_valueConn);
            self->m_valueConn = NULL;
        }
        if (self->m_doneConn) {
            XObject_disconnect_2(self->m_doneConn);
            self->m_doneConn = NULL;
        }
        if (self->m_lostConn) {
            XObject_disconnect_2(self->m_lostConn);
            self->m_lostConn = NULL;
        }
        return false;
    }
    self->m_started = 1;
    xmodbusRecalcBus(self);   /* 掩码并集 + 节拍 + startPolling。 */
    return true;
}

/**
 * @brief Stop：断订阅 + 全部在途 Canceled 落定 + 停巡检定时器。
 * @note  不停 Hub 轮询：Hub 是共享总线（同设备可能还有别的链路活着），
 *        轮询生命周期归「有启用块的链路集合」整体。停采块的按需读窗口
 *        一并收回，避免停掉的块在窗口里继续被轮询。
 */
static void VXModbusLink_Stop(XIoLink* base)
{
    XModbusLink* self = (XModbusLink*)base;
    XModbusLinkBlocks* blocks;
    int i;
    if (!self) return;
    if (self->m_valueConn) {
        XObject_disconnect_2(self->m_valueConn);
        self->m_valueConn = NULL;
    }
    if (self->m_doneConn) {
        XObject_disconnect_2(self->m_doneConn);
        self->m_doneConn = NULL;
    }
    if (self->m_lostConn) {
        XObject_disconnect_2(self->m_lostConn);
        self->m_lostConn = NULL;
    }
    xmodbusSettleAllCanceled(self);
    xmodbusStopScan(self);
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    if (blocks) {
        for (i = 0; i < blocks->m_count; ++i) {
            XModbusLinkBlock* b = &blocks->m_items[i];
            /* Stop 跑在上层调用栈：窗口（含待收回态）直接收，不走延后。 */
            if (b->m_scheduled) continue;
            if (b->m_onDemand == 0 && !b->m_demandPending) continue;
            b->m_onDemand = 0;
            b->m_demandPending = 0;
            if (b->m_flags == 0) (void)xmodbusApplyFlags(self, b, true);
        }
    }
    self->m_started = 0;
}

/**
 * @brief Read：显式读一块（未在轮询里的块也要能读）。
 * @details 对块的虚拟区间 requestRefresh（下一拍优先读 + 立即泵设备）；
 *          valueChanged 到达后发 BlockData + ReadDone(Ok)。XObject 定时器
 *          兜底超时发 ReadDone(Timeout)（时限必须晚于 Hub 的在途收口，
 *          见 XMODBUSLINK_READ_TIMEOUT_MS）。停采块先临时放开段（见文件头
 *          「停采块的按需读」），数据到达后收回。
 * @note  [同步完成竞态 2026-12-10] 注入式虚拟客户端的应答是**同调用栈**
 *        的：requestRefresh 内部就地 hubPumpDevice ⇒ valueChanged 可能在
 *        本函数返回前就发射。在途**必须先登记再 requestRefresh**，否则
 *        完成事件因查无在途被丢弃 ⇒ 显式读永远等满超时才落定（服务端
 *        参数读实测 100% 复现）。requestRefresh 未命中（未受理）时把登记
 *        撤销、不发完成事件。
 */
static bool VXModbusLink_Read(XIoLink* base, uint32_t reqId, uint16_t blockId)
{
    XModbusLink* self = (XModbusLink*)base;
    XModbusLinkBlock* b;
    XModbusLinkInFlight* f;
    bool hit;
    if (!self || !self->m_hub) return false;
    b = xmodbusBlockById(self, blockId);
    if (!b) return false;
    if (!xmodbusDemandOpen(self, b)) return false;
    f = xmodbusInFlightAdd(self, reqId, blockId, XMODBUSLINK_INFLIGHT_READ,
                           b->m_type, b->m_vStart, b->m_count,
                           (uint64_t)XDateTime_currentMSecsSinceEpoch());
    if (!f) {
        xmodbusDemandClose(self, b);
        return false;   /* 在途表满：不受理，之后不会有任何事件（契约）。 */
    }
    hit = XModbusHub_requestRefresh(self->m_hub, (XModbusRegisterType)b->m_type,
                                    b->m_vStart, b->m_count);
    if (!hit) {
        xmodbusInFlightRemove(self, f);  /* 未受理：撤销登记（不发完成事件）。 */
        xmodbusDemandClose(self, b);     /* 未命中：归还窗口。 */
        return false;
    }
    xmodbusEnsureScan(self);
    return true;
}

/**
 * @brief 写请求受理：**先登记在途，再交 Hub**（同步完成竞态的口径）。
 * @return 登记成功 true；在途表满 false（调用方按不受理处理）。
 * @note  [2026-12-10 服务端 sim 实锅] 注入式虚拟客户端的应答是**同调用栈**
 *        的：服务端 Hub 的写合并窗口为 0 ⇒ writeValues 内部就地
 *        hubPumpDevice ⇒ 客户端同步回帧 ⇒ writeCompleted 在
 *        XModbusHub_writeValues 返回前就发射。若登记晚于 Hub 调用，
 *        完成事件会因「查无在途」被丢弃 ⇒ 请求永不落定 ⇒ 设备层
 *        m_busy 永挂，后续全部动作报「设备忙」（§S 实测：首个
 *        P0.02 切源写挂死，S1 整段连锁红）。Hub 拒绝受理时调用方用
 *        xmodbusWriteAbort 撤销登记、不发完成事件。
 */
static bool xmodbusWriteBegin(XModbusLink* self, uint32_t reqId,
                              uint16_t blockId, int type,
                              uint16_t start, uint16_t count,
                              XModbusLinkInFlight** out)
{
    XModbusLinkInFlight* f = xmodbusInFlightAdd(
        self, reqId, blockId, XMODBUSLINK_INFLIGHT_WRITE, type, start, count,
        (uint64_t)0);
    if (!f) return false;
    if (out) *out = f;
    return true;
}

/** @brief Hub 拒绝受理时撤销登记（未受理就没有落定事件）。 */
static void xmodbusWriteAbort(XModbusLink* self, XModbusLinkInFlight* f)
{
    xmodbusInFlightRemove(self, f);
}

/**
 * @brief Write：单位写 / 整段写。
 * @details 单位写（m_bitLength==1）写块内第 m_bitOffset 位：位区直接
 *          writeValue 单点；寄存器区按通道组契约做半字读改写（其它位取
 *          自 Hub 缓存最近值）。整段写要求位偏移与位长均为 8 的倍数：
 *          寄存器区字节两两拼字（高字节在前）批量写；位区按位展开成
 *          0/1 数组批量写。Hub 把脏区间合并成 FC15/FC16 下发，
 *          m_singleWriteOnly 从站自动逐字 FC06（经 SetUnitLimits 透传）。
 *          只读区（离散输入/输入寄存器）拒绝。
 */
static bool VXModbusLink_Write(XIoLink* base, uint32_t reqId, const XIoWriteData* data)
{
    XModbusLink* self = (XModbusLink*)base;
    XModbusLinkBlock* b;
    XModbusLinkInFlight* f;
    bool ok = false;
    int reqType;
    uint16_t reqStart = 0;
    uint16_t reqCount = 0;
    if (!self || !self->m_hub || !data) return false;
    b = xmodbusBlockById(self, data->m_blockId);
    if (!b) return false;
    if (b->m_type == (int)XModbusDiscreteInputs ||
        b->m_type == (int)XModbusInputRegisters) return false;   /* 只读区。 */
    reqType = b->m_type;

    if (data->m_bitLength == 1u) {
        /* ---- 单位写 ---- */
        uint32_t bit = data->m_bitOffset;
        const uint16_t value =
            (data->m_len > 0u && (data->m_data[0] & 1u)) ? 1u : 0u;
        if (xmodbusTypeIsBits(b->m_type)) {
            if (bit >= (uint32_t)b->m_count) return false;
            reqStart = (uint16_t)((uint32_t)b->m_vStart + bit);
            reqCount = 1u;
            if (!xmodbusWriteBegin(self, reqId, data->m_blockId, reqType,
                                   reqStart, reqCount, &f)) return false;
            ok = XModbusHub_writeValue(self->m_hub, (XModbusRegisterType)b->m_type,
                                       reqStart, value);
            if (!ok) {
                xmodbusWriteAbort(self, f);
                return false;
            }
        } else {
            /* 寄存器区：位偏移落进某个半字，读改写那半个字（其它位取
             * Hub 缓存最近值——通道组「位域其它位取最近原始数据」口径）。 */
            uint32_t byteOff = bit / 8u;
            uint32_t wordOff = byteOff / 2u;
            uint32_t bitInHalf = ((byteOff & 1u) ? 0u : 8u) + (bit % 8u);
            uint16_t wordOffAbs = (uint16_t)((uint32_t)b->m_vStart + wordOff);
            uint16_t cur = 0u;
            uint16_t regs[1];
            if (bit >= (uint32_t)b->m_count * 2u * 8u) return false;
            if ((uint32_t)b->m_vStart + wordOff > 0xFFFFu) return false;
            (void)XModbusHub_value(self->m_hub, (XModbusRegisterType)b->m_type,
                                   wordOffAbs, &cur);
            /* 先清目标位再落值：OR 写不清 0。 */
            regs[0] = (uint16_t)((cur & (uint16_t)~(1u << bitInHalf))
                                 | (uint16_t)(value << bitInHalf));
            reqStart = wordOffAbs;
            reqCount = 1u;
            if (!xmodbusWriteBegin(self, reqId, data->m_blockId, reqType,
                                   reqStart, reqCount, &f)) return false;
            ok = XModbusHub_writeValues(self->m_hub, (XModbusRegisterType)b->m_type,
                                        wordOffAbs, 1u, regs);
            if (!ok) {
                xmodbusWriteAbort(self, f);
                return false;
            }
        }
    } else if ((data->m_bitOffset % 8u) == 0u &&
               data->m_bitLength == (uint32_t)data->m_len * 8u &&
               data->m_len > 0u) {
        /* ---- 整段写 ---- */
        uint32_t byteOff = data->m_bitOffset / 8u;
        if (xmodbusTypeIsBits(b->m_type)) {
            uint32_t bits = (uint32_t)data->m_len * 8u;
            uint32_t start = (uint32_t)b->m_vStart + byteOff * 8u;
            uint16_t* vals;
            uint16_t stackBuf[XMODBUSLINK_STACK_WORDS];
            uint32_t i;
            if (start + bits > 0x10000u ||
                byteOff * 8u + bits > (uint32_t)b->m_count) return false;
            vals = (bits > XMODBUSLINK_STACK_WORDS)
                ? (uint16_t*)XMemory_malloc((size_t)bits * sizeof(uint16_t),
                                            XCLASS_DEFAULT_MEMORY_TYPE)
                : stackBuf;
            if (!vals) return false;
            for (i = 0; i < bits; ++i) {
                vals[i] = (uint16_t)((data->m_data[i >> 3] >> (i & 7u)) & 1u);
            }
            reqStart = (uint16_t)start;
            reqCount = (uint16_t)bits;
            if (!xmodbusWriteBegin(self, reqId, data->m_blockId, reqType,
                                   reqStart, reqCount, &f)) {
                if (vals != stackBuf) XMemory_free(vals, XCLASS_DEFAULT_MEMORY_TYPE);
                return false;
            }
            ok = XModbusHub_writeValues(self->m_hub, (XModbusRegisterType)b->m_type,
                                        reqStart, reqCount, vals);
            if (!ok) xmodbusWriteAbort(self, f);
            if (vals != stackBuf) XMemory_free(vals, XCLASS_DEFAULT_MEMORY_TYPE);
            if (!ok) return false;
        } else {
            uint32_t words = (uint32_t)data->m_len / 2u;
            uint32_t wordStart = (uint32_t)b->m_vStart + byteOff / 2u;
            uint16_t* vals;
            uint16_t stackBuf[XMODBUSLINK_STACK_WORDS];
            uint32_t i;
            if ((data->m_len & 1u) || (byteOff & 1u)) return false;  /* 半字对齐。 */
            if (words == 0u ||
                wordStart + words > (uint32_t)b->m_vStart + (uint32_t)b->m_count)
                return false;
            vals = (words > XMODBUSLINK_STACK_WORDS)
                ? (uint16_t*)XMemory_malloc((size_t)words * sizeof(uint16_t),
                                            XCLASS_DEFAULT_MEMORY_TYPE)
                : stackBuf;
            if (!vals) return false;
            for (i = 0; i < words; ++i) {
                vals[i] = (uint16_t)(((uint16_t)data->m_data[i * 2u] << 8)
                                     | (uint16_t)data->m_data[i * 2u + 1u]);
            }
            reqStart = (uint16_t)wordStart;
            reqCount = (uint16_t)words;
            if (!xmodbusWriteBegin(self, reqId, data->m_blockId, reqType,
                                   reqStart, reqCount, &f)) {
                if (vals != stackBuf) XMemory_free(vals, XCLASS_DEFAULT_MEMORY_TYPE);
                return false;
            }
            ok = XModbusHub_writeValues(self->m_hub, (XModbusRegisterType)b->m_type,
                                        reqStart, reqCount, vals);
            if (!ok) xmodbusWriteAbort(self, f);
            if (vals != stackBuf) XMemory_free(vals, XCLASS_DEFAULT_MEMORY_TYPE);
            if (!ok) return false;
        }
    } else {
        return false;   /* 既非单位写也非整段形态：拒绝。 */
    }

    /* 各分支都已在 Hub 调用**之前**登记在途（同步完成也在登记之后发射）；
     * 走到这里即受理成立。 */
    return true;
}

/**
 * @brief Cancel：在途请求以 Canceled 落定并摘表；读请求归还按需读窗口。
 * @note  已完成或未知的请求号无动作（契约）。
 */
static void VXModbusLink_Cancel(XIoLink* base, uint32_t reqId)
{
    XModbusLink* self = (XModbusLink*)base;
    XModbusLinkInFlight* f;
    if (!self) return;
    f = xmodbusInFlightFind(self, reqId);
    if (!f) return;
    if (f->m_kind == XMODBUSLINK_INFLIGHT_READ)
        xmodbusSettleRead(self, f, XIoStatus_Canceled);
    else
        xmodbusInFlightSettleCore(self, f, XIoStatus_Canceled, 0);
}

/**
 * @brief SetSchedule：块的周期采集开关。
 * @details periodMs==0 或 enabled==false → 停采：映射段切 WriteOnly（Hub
 *          读组规划跳过只写块 ⇒ 不轮询；写路径与按需读保留，见文件头）。
 *          启用 → 段恢复普通段。随后重算本设备节拍与轮询掩码，已启动且
 *          有启用块时确保 Hub 轮询在跑。幂等：状态不变时不重建映射。
 */
static bool VXModbusLink_SetSchedule(XIoLink* base, uint16_t blockId,
                                     uint32_t periodMs, bool enabled)
{
    XModbusLink* self = (XModbusLink*)base;
    XModbusLinkBlock* b;
    bool wantSched;
    if (!self) return false;
    b = xmodbusBlockById(self, blockId);
    if (!b) return false;
    b->m_periodMs = periodMs;
    wantSched = (periodMs > 0u) && enabled;
    if (wantSched == (b->m_scheduled != 0)) {
        xmodbusRecalcBus(self);   /* 状态没变也重算一次（幂等，节拍可能已变）。 */
        return true;
    }
    if (!wantSched && (b->m_onDemand > 0 || b->m_demandPending)) {
        /* 按需读窗口开着（或待收回）时停采：在途读立即以 Failed 落定（不
         * 归还窗口），引用与待收回标记清零后段一次切到位——否则归还路径
         * 会把引用减穿 0 再判空，或巡检重复收回。SetSchedule 跑在上层
         * 调用栈，直接重建映射安全。 */
        XModbusLinkInFlights* table = (XModbusLinkInFlights*)self->m_inFlight;
        int i;
        if (table) {
            for (i = table->m_count - 1; i >= 0; --i) {
                XModbusLinkInFlight* f = &table->m_items[i];
                if (f->m_kind == XMODBUSLINK_INFLIGHT_READ &&
                    f->m_blockId == blockId)
                    xmodbusInFlightSettleCore(self, f, XIoStatus_Failed, 0);
            }
        }
        b->m_onDemand = 0;
        b->m_demandPending = 0;
    }
    if (!xmodbusApplyFlags(self, b, !wantSched)) return false;
    b->m_scheduled = wantSched ? 1u : 0u;
    xmodbusRecalcBus(self);
    return true;
}

/**
 * @brief BlockPeriod：实际刷新周期 = Hub 每拍间隔 × 设备读组总数（一圈）。
 * @details 总线轮转让实际周期大于设定值（头文件契约）；用
 *          XModbusHub_pollInterval 与 XModbusHub_readGroupCount 读回真实
 *          值（设备总组数 ≥ 本从站组数 ⇒ 偏保守，陈旧门限只会更宽不会
 *          误杀）。未在周期采集或未知块返回 0。
 */
static uint32_t VXModbusLink_BlockPeriod(const XIoLink* base, uint16_t blockId)
{
    const XModbusLink* self = (const XModbusLink*)base;
    const XModbusLinkBlock* b;
    uint64_t period;
    size_t tick;
    int groups;
    if (!self) return 0;
    b = xmodbusBlockByIdConst(self, blockId);
    if (!b || !b->m_scheduled || !self->m_hub) return 0;
    tick = XModbusHub_pollInterval(self->m_hub, self->m_deviceId);
    groups = XModbusHub_readGroupCount(self->m_hub, self->m_deviceId);
    if (tick == 0 || groups <= 0) return 0;
    period = (uint64_t)tick * (uint64_t)(uint32_t)groups;
    if (period > (uint64_t)0xFFFFFFFFu) return 0xFFFFFFFFu;
    return (uint32_t)period;
}

/**
 * @brief 定时器事件：读超时巡检（XObject 定时器是重复型，无在读在途即自停）。
 */
static void VXModbusLink_TimerEvent(XObject* base, XTimerEvent* event)
{
    XModbusLink* self = (XModbusLink*)base;
    XModbusLinkBlocks* blocks;
    XTimerId id;
    if (!self || !event) return;
    id = XTimerEvent_timerId(event);
    XEvent_accept((XEvent*)event);   /* XTimerEvent 的 m_base 是第一成员。 */
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    if (!blocks || id != blocks->m_scanTimer) {
        /* 不是我们的定时器：交父类处理（规范要求，不吞）。 */
        XClass_Parent(XObject, EXObject_TimerEvent,
                      void (*)(XObject*, XTimerEvent*))((XObject*)self, event);
        return;
    }
    if (xmodbusScanOnce(self)) xmodbusEnsureScan(self);   /* 重复型：有活续期。 */
    else xmodbusStopScan(self);
}

/**
 * @brief 析构：先 Stop（断订阅 + 在途落定 + 窗口收回），再摘全部映射段、
 *        释放块表与在途表、注销注册表，最后走父类链。
 */
static void VXModbusLink_deinit(XModbusLink* self)
{
    XModbusLinkBlocks* blocks;
    if (!self) return;
    VXModbusLink_Stop(&self->m_base);
    blocks = (XModbusLinkBlocks*)self->m_blocks;
    if (blocks) {
        XModbusMapping* map = xmodbusMappingOf(self);
        bool dropped = false;
        int i;
        for (i = 0; i < blocks->m_count; ++i) {
            XModbusLinkBlock* b = &blocks->m_items[i];
            if (map &&
                XModbusMapping_removeRange(map, (XModbusRegisterType)b->m_type,
                                           b->m_vStart)) {
                dropped = true;   /* 末块摘完统一 refreshMapping，避免逐块重建。 */
            }
            if (b->m_buf) XMemory_free(b->m_buf, XCLASS_DEFAULT_MEMORY_TYPE);
            if (b->m_regs) XMemory_free(b->m_regs, XCLASS_DEFAULT_MEMORY_TYPE);
        }
        if (dropped && self->m_hub) XModbusHub_refreshMapping(self->m_hub);
        XMemory_free(blocks, XCLASS_DEFAULT_MEMORY_TYPE);
        self->m_blocks = NULL;
    }
    if (self->m_inFlight) {
        XMemory_free(self->m_inFlight, XCLASS_DEFAULT_MEMORY_TYPE);
        self->m_inFlight = NULL;
    }
    xmodbusRegRemove(self);
    self->m_hub = NULL;
    XClass_Deinit_Parent(XIoLink, (XIoLink*)self);
}

/* ==================== 类初始化 / 生命周期 ==================== */

XVtable* XModbusLink_class_init(void)
{
    /* 签名自检：9 个槽实现必须能赋给 XIoLink.h 的 XIoLink*Fn typedef——
     * 虚表槽只是函数地址，XVTABLE_OVERLOAD 不查签名，写错只能在这里暴露。 */
    {
        XIoLinkBindFn pBind = VXModbusLink_Bind;                 (void)pBind;
        XIoLinkUnbindFn pUnbind = VXModbusLink_Unbind;           (void)pUnbind;
        XIoLinkStartFn pStart = VXModbusLink_Start;              (void)pStart;
        XIoLinkStopFn pStop = VXModbusLink_Stop;                 (void)pStop;
        XIoLinkReadFn pRead = VXModbusLink_Read;                 (void)pRead;
        XIoLinkWriteFn pWrite = VXModbusLink_Write;              (void)pWrite;
        XIoLinkCancelFn pCancel = VXModbusLink_Cancel;           (void)pCancel;
        XIoLinkSetScheduleFn pSched = VXModbusLink_SetSchedule;  (void)pSched;
        XIoLinkBlockPeriodFn pPeriod = VXModbusLink_BlockPeriod; (void)pPeriod;
    }
    XVTABLE_INIT_DEFAULT(XModbusLink)
    XVTABLE_INHERIT_XCLASS(XIoLink);
    /* 重载父类槽位必须用【基类】槽枚举 EXIoLink_*：XIoLink_*_base 入口按
     * EXIoLink_* 索引查表分派，槽位落在继承区。本类的 EXModbusLink_* 枚举
     * 数值 = EXIoLink_END_SIZE 起（继承区之后的新增区），拿它登记只会写进
     * 无人分派的死区——槽静默落空（Bind/Read/Write/SetSchedule 全走基类
     * 缺省的「拒绝」路径，BlockPeriod 恒 0），编译期毫无征兆。范本见
     * XMemoryLink.c 的 class_init（同名注释）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Bind, VXModbusLink_Bind);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Unbind, VXModbusLink_Unbind);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Start, VXModbusLink_Start);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Stop, VXModbusLink_Stop);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Read, VXModbusLink_Read);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Write, VXModbusLink_Write);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Cancel, VXModbusLink_Cancel);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_SetSchedule, VXModbusLink_SetSchedule);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_BlockPeriod, VXModbusLink_BlockPeriod);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXModbusLink_TimerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXModbusLink_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(XModbusLink);
    return XVTABLE_DEFAULT;
}

void XModbusLink_init(XModbusLink* link, XModbusHub* hub, int deviceId, uint8_t unitId)
{
    XModbusLinkBlocks* blocks;
    XModbusLinkInFlights* inFlight;
    if (!link) return;
    /* 先整体清零再 init 基类：m_limits 留栈垃圾会让静默闸按 34 亿毫秒
     * 静默（AGENTS 实锅口径：栈上结构体交给框架前一律先清零）。 */
    memset(link, 0, sizeof(XModbusLink));
    XIoLink_init(&link->m_base);
    XClassGetVtable(link) = XModbusLink_class_init();
    link->m_hub = hub;
    link->m_deviceId = deviceId;
    link->m_unit = unitId;
    blocks = (XModbusLinkBlocks*)XMemory_malloc(sizeof(XModbusLinkBlocks),
                                                XCLASS_DEFAULT_MEMORY_TYPE);
    inFlight = (XModbusLinkInFlights*)XMemory_malloc(sizeof(XModbusLinkInFlights),
                                                     XCLASS_DEFAULT_MEMORY_TYPE);
    if (blocks) {
        memset(blocks, 0, sizeof(XModbusLinkBlocks));
        /* 0 是合法定时器 id（fd 池从 0 起），无效值是 -1，必须显式置。 */
        blocks->m_scanTimer = XTIMER_INVALID_ID;
    }
    if (inFlight) memset(inFlight, 0, sizeof(XModbusLinkInFlights));
    /* 任一分配失败保持 NULL：各访问点判空，安全退化成「无块/无在途」。 */
    link->m_blocks = blocks;
    link->m_inFlight = inFlight;
    xmodbusRegAdd(link);
}

XModbusLink* XModbusLink_create(XModbusHub* hub, int deviceId, uint8_t unitId)
{
    XModbusLink* link;
    /* hub 允许 NULL（契约自检的调用形态）：对象照建，Hub 相关操作全部
     * 安全退化（各访问点判空）；头注释的「不能为 NULL」是使用约束。 */
    link = (XModbusLink*)XMemory_malloc(sizeof(XModbusLink),
                                        XCLASS_DEFAULT_MEMORY_TYPE);
    if (!link) return NULL;
    XModbusLink_init(link, hub, deviceId, unitId);
    Set_Class_Memory(link, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(link, true);
    return link;
}

/* ==================== 查询与配置 ==================== */

XModbusHub* XModbusLink_hub(const XModbusLink* link)
{
    return link ? link->m_hub : NULL;
}

int XModbusLink_deviceId(const XModbusLink* link)
{
    return link ? link->m_deviceId : -1;
}

uint8_t XModbusLink_unit(const XModbusLink* link)
{
    return link ? link->m_unit : (uint8_t)0;
}

void XModbusLink_setUnitLimits(XModbusLink* link, const XModbusHubUnitLimits* limits)
{
    if (!link) return;
    if (!limits) {
        /* 清除：回 Hub 缺省（该从站无约束）。 */
        link->m_limitsSet = 0;
        memset(&link->m_limits, 0, sizeof(link->m_limits));
        if (link->m_hub)
            (void)XModbusHub_setUnitLimits(link->m_hub, link->m_deviceId,
                                           (int)link->m_unit, NULL);
        return;
    }
    link->m_limits = *limits;
    link->m_limitsSet = 1;
    if (link->m_hub) {
        /* 约束原样透传（m_maxReadRegisters / m_rangeBarrier /
         * m_singleWriteOnly / m_preTxQuietMs）；minPoll 会在下一次
         * xmodbusRecalcBus（SetSchedule/Start/Unbind）按期望周期覆盖。 */
        (void)XModbusHub_setUnitLimits(link->m_hub, link->m_deviceId,
                                       (int)link->m_unit, &link->m_limits);
    }
}

bool XModbusLink_queryBlock(const XModbusLink* link, uint16_t blockId, int* outArea,
                            uint16_t* outVirtualStart, uint16_t* outCount)
{
    const XModbusLinkBlock* b;
    if (!link) return false;
    b = xmodbusBlockByIdConst(link, blockId);
    if (!b) return false;
    if (outArea) *outArea = b->m_type;
    if (outVirtualStart) *outVirtualStart = b->m_vStart;
    if (outCount) *outCount = b->m_count;
    return true;
}

int XModbusLink_boundCount(const XModbusLink* link)
{
    XModbusLinkBlocks* blocks;
    if (!link) return 0;
    blocks = (XModbusLinkBlocks*)link->m_blocks;
    return blocks ? blocks->m_count : 0;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON && XINDUSTRY_MODBUS_ON && XMODBUS_HUB_ON */
