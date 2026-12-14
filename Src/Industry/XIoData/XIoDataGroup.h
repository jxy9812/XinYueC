/**
 * @file       XIoDataGroup.h
 * @brief      工业通道组：管点与块、挂一条链路、解码、判质量、发信号。
 * @details    [2026-12-06 XIoData 第 4 代] 通道组是设备层唯一面对的对象，
 *             也是全组唯一的 XObject。它做四件事：
 *               1) 持有点表（按 role 下标）与块表（按块 id 下标）；
 *               2) 挂一条链路（借用），把链路事件变成点值与对外信号；
 *               3) **统一判质量**：陈旧门限 = max(块声明基线, 实际刷新周期 × 3)，
 *                  超过没再成功即 Stale，链路报不可达即 Offline；
 *               4) 把上层的写/读变成带请求号的异步请求。
 *
 *             [全异步契约] 上层只做两种事：纯内存读（value_* / quality_*，立即
 *             返回上次快照），和发请求（write / read，立即返回请求号，0 = 当场
 *             拒绝）。结果一律经信号回来，且**永远晚于发请求的那次调用返回**：
 *             链路事件先进通道组的暂存区，下一次事件循环才统一发射。这样进程内
 *             的假链路（当场就完成）和要走总线的真链路对上层完全一个样。
 *
 *             [质量只在通道组判一次] 旧设计里点有 m_valid、链路有 roleFresh、
 *             设备各有陈旧定时器、HSF 各站再判一遍——五套口径。现在设备层
 *             只问 XIoDataGroup_quality；它要的「采集周期改了阈值跟着改」
 *             由「门限随实际刷新周期算」天然满足。
 *
 *             [所有权] 经 XIoAssembly / addPoint / addBlock 建的点与块由组托管，
 *             摘除/析构时释放。链路是**借用**：由调用方创建并保证生命周期覆盖
 *             本组（析构前先 XIoDataGroup_setLink(group, NULL) 或先停后删）。
 *
 *             线程模型：与框架一致单线程事件循环。
 */
#ifndef XIOCHANNELGROUP_H
#define XIOCHANNELGROUP_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XObject.h"
#include "XIoBlock.h"
#include "XIoCodec.h"
#include "XIoLink.h"
#include "XIoPoint.h"
#include "XVariant.h"
#include <stdint.h>
#include <stdbool.h>

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

/** @brief 一个通道组最多容纳的块数（块 id 作下标 ⇒ 块 id 须小于本值）。 */
#ifndef XIO_BLOCK_CAP
#define XIO_BLOCK_CAP 128
#endif

/** @brief 块级脏标记位图的字长（每块 1 位，XIO_BLOCK_CAP 块）。 */
#define XIO_DIRTY_WORDS (((XIO_BLOCK_CAP) + 31) / 32)

/** @brief 陈旧门限相对实际刷新周期的倍数（允许连丢两拍）。 */
#ifndef XIO_STALE_PERIOD_MULT
#define XIO_STALE_PERIOD_MULT 3u
#endif

/** @brief 陈旧门限的下限（毫秒）：周期极快的块也要给它至少这么长的余量。 */
#ifndef XIO_STALE_MIN_MS
#define XIO_STALE_MIN_MS 200u
#endif

/* ==================== 类定义 ==================== */

XCLASS_DEFINE_BEGING(XIoDataGroup)
XCLASS_DEFINE_EXTEND_END(XIoDataGroup, XObject)

/**
 * @brief 工业通道组。
 * @details 成员禁止直接访问，一律经 XIoDataGroup_* API。
 */
typedef struct XIoDataGroup {
    XObject m_class;                        /**< 第一成员：基类 XObject。 */
    XIoPoint* m_points[XIO_POINT_CAP];      /**< 点表（role 作下标；NULL = 空位）。 */
    XIoBlock* m_blocks[XIO_BLOCK_CAP];      /**< 块表（块 id 作下标；NULL = 空位）。 */
    /**
     * @brief 每块的点链头（role；XIO_POINT_NONE = 该块没有点）。
     * @details [2026-12-11 解码热路径] 块数据到达时只走本块的点链，
     *          不再遍历全部 XIO_POINT_CAP 个点槽（高频总线下的每帧成本
     *          从 O(点表容量) 降到 O(块内点数)）。链在 addPoint/removePoint
     *          时维护。
     */
    uint16_t m_blockFirstPoint[XIO_BLOCK_CAP];
    XIoLink* m_link;                        /**< 挂接的链路（借用；NULL = 未挂接）。 */
    int m_pointCount;                       /**< 已登记点数。 */
    int m_blockCount;                       /**< 已登记块数。 */
    uint32_t m_nextReqId;                   /**< 下一个请求号（0 跳过）。 */
    int m_inFlight;                         /**< 在途请求数（写 + 显式读）。 */
    uint8_t m_started;                      /**< 1 = 已启动。 */
    uint8_t m_flushPending;                 /**< 1 = 已有一次延后发射在排队。 */
    /* [脏标记位图 2026-12-11] 原「每块 1 字节两标记」= XIO_BLOCK_CAP 字节；
     * 改成两个按块的位图各 XIO_DIRTY_WORDS 个字（128 块 ⇒ 各 16 字节，
     * 合计 32 字节，省 96 字节/组）。 */
    uint32_t m_dirtyData[XIO_DIRTY_WORDS];     /**< 有待发 blockUpdated 的块位图。 */
    uint32_t m_dirtyQuality[XIO_DIRTY_WORDS];  /**< 有待发 qualityChanged 的块位图。 */
    void* m_deferred;                       /**< 完成事件暂存区（XCircularQueue*）。 */
    XTimerId m_tickTimer;                   /**< 陈旧巡检定时器；XTIMER_INVALID_ID = 未起。 */
    XConnection* m_flushConn;               /**< 延后发射用的排队自连接。 */
} XIoDataGroup;

/* ==================== 构造与析构 ==================== */

/** @brief 初始化 XIoDataGroup 类的虚函数表（单例）。 @return 虚表；不可释放。 */
XVtable* XIoDataGroup_class_init(void);

/**
 * @brief 栈上初始化通道组（空表、未启动）。
 * @param obj 目标对象；不能为 NULL，可为未初始化内存。
 * @return 无。
 */
void XIoDataGroup_init(XIoDataGroup* obj);

/**
 * @brief 堆上创建通道组（不再使用时 XClassDelete）。
 * @return 新通道组；分配失败返回 NULL。
 */
XIoDataGroup* XIoDataGroup_create(void);

/* ==================== 起停 ==================== */

/**
 * @brief 启动：启动链路服务 + 起陈旧巡检。
 * @param self 通道组。
 * @return 启动成功 true（未挂链路返回 false）。幂等。
 */
bool XIoDataGroup_start(XIoDataGroup* self);

/**
 * @brief 停止：停陈旧巡检 + 停链路；所有有数据的块置为 Offline。
 * @param self 通道组。
 * @return 无。在途请求由链路以 Canceled 落定（仍经信号通知）。
 */
void XIoDataGroup_stop(XIoDataGroup* self);

/** @brief 是否已启动。@param self 通道组；NULL 返回 false。@return 已启动 true。 */
bool XIoDataGroup_isStarted(const XIoDataGroup* self);

/* ==================== 链路 ==================== */

/**
 * @brief 挂接链路（借用）。
 * @param self 通道组。
 * @param link 链路；NULL = 解绑。
 * @return 成功 true。
 * @note 换链路前须先 stop。解绑只清双向指针，不停链路（生命周期归调用方）。
 */
bool XIoDataGroup_setLink(XIoDataGroup* self, XIoLink* link);

/** @brief 读挂接的链路（借用）。@param self 通道组。@return 链路；未挂接返回 NULL。 */
XIoLink* XIoDataGroup_link(const XIoDataGroup* self);

/* ==================== 块 ==================== */

/**
 * @brief 登记一块（托管；重复的块 id 返回 false）。
 * @param self 通道组。
 * @param spec 块声明（借用，须覆盖组的生命周期）；不能为 NULL。
 * @return 新块；声明非法或块 id 已占用返回 NULL。
 * @note 同时向链路登记原生地址（链路拒绝则不登记）。不改变调度。
 */
XIoBlock* XIoDataGroup_addBlock(XIoDataGroup* self, const XIoBlockSpec* spec);

/**
 * @brief 摘除一块（其上的点一并摘除并释放）。
 * @param self 通道组。
 * @param blockId 块 id。
 * @return 成功 true；未知块返回 false。
 */
bool XIoDataGroup_removeBlock(XIoDataGroup* self, uint16_t blockId);

/** @brief 按块 id 取块（借用）。@param self 通道组。@return 块；无返回 NULL。 */
XIoBlock* XIoDataGroup_block(const XIoDataGroup* self, uint16_t blockId);

/**
 * @brief 取一块上点链的第一个点 role（诊断/遍历；XIO_POINT_NONE = 无点）。
 * @param self 通道组；NULL 返回 XIO_POINT_NONE。
 * @param blockId 块 id。
 * @return 第一个点的 role；后续点用 XIoPoint_nextInBlock 依次走。
 * @note  遍历写法（防"链断/漏挂"回归锁同款）：
 *          role = XIoDataGroup_firstPointOfBlock(g, id);
 *          while (role != XIO_POINT_NONE) {
 *              const XIoPoint* pt = XIoDataGroup_pointAt(g, role);
 *              ...
 *              role = XIoPoint_nextInBlock(pt);
 *          }
 */
uint16_t XIoDataGroup_firstPointOfBlock(const XIoDataGroup* self, uint16_t blockId);

/** @brief 已登记块数。@param self 通道组；NULL 返回 0。@return 块数。 */
int XIoDataGroup_blockCount(const XIoDataGroup* self);

/**
 * @brief 设置一块的周期采集（运行期可调，如远端改采集周期/停用一台设备）。
 * @param self 通道组。
 * @param blockId 块 id。
 * @param periodMs 目标周期；0 等价于停采。
 * @param enabled false = 停采（只保留按需读）。
 * @return 成功 true；无链路、未知块或链路拒绝返回 false。
 */
bool XIoDataGroup_setSchedule(XIoDataGroup* self, uint16_t blockId,
                                 uint32_t periodMs, bool enabled);

/** @brief 块的实际刷新周期。@param self 通道组。@return 毫秒；未在周期采集返回 0。 */
uint32_t XIoDataGroup_periodMs(const XIoDataGroup* self, uint16_t blockId);

/**
 * @brief 运行期覆盖一块的陈旧判定基线。
 * @param self 通道组。
 * @param blockId 块 id。
 * @param staleMs 基线（毫秒）；0 = 恢复为块声明里的值。
 * @return 成功 true；未知块返回 false。
 * @note  最终门限仍按「max(基线, 实际刷新周期 × 3)」算——基线只能把门限抬长，
 *        抬不短。设备层需要「随总线节拍调整阈值」时用本函数，不要自己再判一遍。
 */
bool XIoDataGroup_setStaleMs(XIoDataGroup* self, uint16_t blockId, uint32_t staleMs);

/* ==================== 点 ==================== */

/**
 * @brief 登记一个点（托管）。
 * @param self 通道组。
 * @param spec 点声明（借用，须覆盖组的生命周期）；不能为 NULL。
 * @return 新点；下列任一情形返回 NULL：role 越界或已占用；所在块未登记；
 *         数据描述非法；偏移 + 字节数越过块窗口；没有读写方向。
 */
XIoPoint* XIoDataGroup_addPoint(XIoDataGroup* self, const XIoPointSpec* spec);

/**
 * @brief 按 role 摘除并释放一个点。
 * @param self 通道组。
 * @param role 语义槽号。
 * @return 成功 true；该 role 无点返回 false。
 * @warning 点随即销毁，调用方手里的指针悬垂。
 */
bool XIoDataGroup_removePoint(XIoDataGroup* self, uint16_t role);

/** @brief 按 role 取点（借用）。@param self 通道组。@return 点；无返回 NULL。 */
XIoPoint* XIoDataGroup_pointAt(const XIoDataGroup* self, uint16_t role);

/** @brief 已登记点数。@param self 通道组；NULL 返回 0。@return 点数。 */
int XIoDataGroup_pointCount(const XIoDataGroup* self);

/* ==================== 质量（纯内存读） ==================== */

/**
 * @brief 读块的当前质量（先按时间判一次陈旧）。
 * @param self 通道组。
 * @param blockId 块 id。
 * @return 质量；未知块返回 XIoQuality_Never。
 */
XIoQuality XIoDataGroup_blockQuality(const XIoDataGroup* self, uint16_t blockId);

/** @brief 读点所在块的质量。@param self 通道组。@param role 语义槽号。@return 质量；无点返回 Never。 */
XIoQuality XIoDataGroup_quality(const XIoDataGroup* self, uint16_t role);

/** @brief 点的值现在是否可信（质量为 Good）。@param self 通道组。@param role 语义槽号。@return Good 返回 true。 */
bool XIoDataGroup_isGood(const XIoDataGroup* self, uint16_t role);

/* ==================== 取值（纯内存读，最近一次快照） ==================== */

/** @brief 读点的当前工程值（借用，与点同生命周期）。@param self 通道组。@param role 语义槽号。@return 变体；无点或无值返回 NULL。 */
const XVariant* XIoDataGroup_value_const(const XIoDataGroup* self, uint16_t role);

/**
 * @name 按类型取值（role → 值一步）
 * @brief 数值类型的值可互相转换取出；无值/非数值返回 false 且不动 out。
 * @note  点层不提供按类型入口：拿到点指针后走
 *        `XIoPoint_valueIsNumeric` + `XIoPoint_value_const` + `XVariant_to*`
 *        （理由见 XIoPoint.h 的 valueIsNumeric 注：XVariant_to* 无失败信号）。
 * @{
 */
bool XIoDataGroup_valueBool(const XIoDataGroup* self, uint16_t role, bool* out);
bool XIoDataGroup_valueInt32(const XIoDataGroup* self, uint16_t role, int32_t* out);
bool XIoDataGroup_valueDouble(const XIoDataGroup* self, uint16_t role, double* out);
/** @} */

/* ==================== 请求（受理即返回，结果经信号） ==================== */

/**
 * @brief 写一个点（按数据描述编码后交给链路）。
 * @param self 通道组。
 * @param role 语义槽号。
 * @param value 工程值；不能为 NULL。
 * @return 请求号（非 0）；无点、不可写、值不可编码、无链路或链路拒绝返回 0。
 * @note  受理后点的值立即更新为写入值（乐观更新），读回以后续采集为准；
 *         落定经 writeFinished 通知。位域点写的是整个宿主整数（其它位取自
 *         最近一次原始数据），单位写（一个位）由链路负责读改写。
 */
uint32_t XIoDataGroup_write(XIoDataGroup* self, uint16_t role, const XVariant* value);

/** @brief 写布尔值的便捷入口（同 XIoDataGroup_write）。@return 请求号；0 = 拒绝。 */
uint32_t XIoDataGroup_writeBool(XIoDataGroup* self, uint16_t role, bool value);
/** @brief 写 int32 值的便捷入口（同 XIoDataGroup_write）。@return 请求号；0 = 拒绝。 */
uint32_t XIoDataGroup_writeInt32(XIoDataGroup* self, uint16_t role, int32_t value);
/** @brief 写 double 值的便捷入口（同 XIoDataGroup_write）。@return 请求号；0 = 拒绝。 */
uint32_t XIoDataGroup_writeDouble(XIoDataGroup* self, uint16_t role, double value);

/**
 * @brief 直接写一块里的一段字节（不经点与数据描述）。
 * @param self 通道组。
 * @param blockId 块 id。
 * @param bitOffset 块内起始位（单字节对齐或单位写，见 XIoWriteData）。
 * @param data 数据；单位写时取 data[0] 的 bit0。
 * @param len 字节数。
 * @return 请求号；0 = 拒绝。
 */
uint32_t XIoDataGroup_writeRaw(XIoDataGroup* self, uint16_t blockId,
                                  uint32_t bitOffset, const uint8_t* data, uint32_t len);

/**
 * @brief 显式读一块（要最新值时用）。
 * @param self 通道组。
 * @param blockId 块 id。
 * @return 请求号；0 = 拒绝。
 * @note  成功时先发 blockUpdated（点已更新）再发 readFinished。
 */
uint32_t XIoDataGroup_read(XIoDataGroup* self, uint16_t blockId);

/**
 * @brief 取消一个在途请求。
 * @param self 通道组。
 * @param reqId 请求号。
 * @return 成功 true；无链路返回 false。之后仍会收到 Canceled 的落定信号。
 */
bool XIoDataGroup_cancel(XIoDataGroup* self, uint32_t reqId);

/** @brief 在途请求数（写 + 显式读）。@param self 通道组。@return 数量。 */
int XIoDataGroup_inFlightCount(const XIoDataGroup* self);

/* ==================== 信号 ==================== */

/**
 * @brief blockUpdated：一块新数据已解码进点。
 * @param self 发射者；经 XSignal() 宏取地址连接，禁止直调。
 * @param blockId 块 id。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 * @note  一拍数据到齐只发一次；值变没变都发（「数据是这一拍读回来的」本身就是
 *        信息）。永远不在 write / read / cancel 的调用栈内发射。
 */
void* XIoDataGroup_blockUpdated_signal(XIoDataGroup* self, uint16_t blockId);

/**
 * @brief qualityChanged：一块的质量变了。
 * @param self 发射者。
 * @param blockId 块 id。
 * @param quality 新质量（XIoQuality）。
 * @return 信号函数地址。
 */
void* XIoDataGroup_qualityChanged_signal(XIoDataGroup* self, uint16_t blockId,
                                            int quality);

/**
 * @brief writeFinished：一次写落定。
 * @param self 发射者。
 * @param reqId 请求号（XIoDataGroup_write* 的返回值）。
 * @param status XIoStatus。
 * @param nativeError 链路原生错误码（仅诊断；0 = 无）。
 * @return 信号函数地址。
 */
void* XIoDataGroup_writeFinished_signal(XIoDataGroup* self, uint32_t reqId,
                                           int status, int32_t nativeError);

/**
 * @brief readFinished：一次显式读结束。
 * @param self 发射者。
 * @param reqId 请求号（XIoDataGroup_read 的返回值）。
 * @param status XIoStatus。
 * @return 信号函数地址。
 */
void* XIoDataGroup_readFinished_signal(XIoDataGroup* self, uint32_t reqId,
                                          int status);

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */

#ifdef __cplusplus
}
#endif
#endif /* XIOCHANNELGROUP_H */
