/**
 * @file       XIoLink.h
 * @brief      链路抽象基类：把「块」搬进搬出的唯一入口，与协议无关。
 * @details    [2026-12-06 XIoData 第 4 代] 链路只做一件事：按块搬运字节。
 *             它不知道点、不认识语义、不做解码——那些都在通道组和 XIoCodec。
 *             一条链路是**一台设备在一条总线上的接入点**（站号、模块地址、
 *             端口号是链路实例的构造参数），通道组与链路一比一。
 *
 *             [全异步契约，三条]
 *               ① **受理与完成分离**：Read / Write 立即返回「受不受理」。受理
 *                  成功只代表链路接下了这个请求号；结果一律经事件回来。
 *               ② **完成永远晚于受理**：链路可以在任何调用栈里发事件——包括
 *                  在自己的 Write 槽返回之前（进程内假链路就是当场完成）。
 *                  通道组保证对外的信号总是晚于当前调用栈退出才发射，所以
 *                  对上层而言所有链路行为一致，不需要再区分「同步链路」。
 *               ③ **数据流入只有事件**：块数据到达 → 链路发 BlockData →
 *                  通道组解码进点 → 发一次 blockUpdated。查上次快照是纯内存读；
 *                  要最新值就发异步 read。
 *
 *             [链路必须兑现的义务]
 *               - 每个受理的请求号**恰好落定一次**（WriteDone / ReadDone）；
 *               - BlockData 的 m_len 必须等于块声明的字节数；
 *               - Cancel 之后在途请求以 XIoStatus_Canceled 落定；
 *               - Stop 之后所有在途请求落定（Canceled）；
 *               - 槽函数内不得阻塞等待事件循环（不得自泵事件）。
 *
 *             [加一条链路要写什么] 继承本类，重载自己支持的槽（不支持的留给
 *             基类缺省：Read/Write 拒、Bind 拒、Start 空），在 class_init 里用
 *             XVTABLE_OVERLOAD_DEFAULT 登记。签名一律用本文件的 XIoLink*Fn
 *             typedef——虚表槽位只是函数地址，编译器不查签名，写错不会报错，
 *             只会在运行时崩，所以**每个槽的函数指针类型只在这里写一次**。
 *
 *             线程模型：与框架一致单线程事件循环。
 */
#ifndef XIOLINK_H
#define XIOLINK_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XObject.h"
#include "XIoTypes.h"
#include <stdint.h>
#include <stdbool.h>

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

/* ==================== 类定义 ==================== */

XCLASS_DEFINE_BEGING(XIoLink)
XCLASS_DEFINE_ENUM(XIoLink, Bind) = XCLASS_VTABLE_GET_SIZE(XObject),
XCLASS_DEFINE_ENUM(XIoLink, Unbind),
XCLASS_DEFINE_ENUM(XIoLink, Start),
XCLASS_DEFINE_ENUM(XIoLink, Stop),
XCLASS_DEFINE_ENUM(XIoLink, Read),
XCLASS_DEFINE_ENUM(XIoLink, Write),
XCLASS_DEFINE_ENUM(XIoLink, Cancel),
XCLASS_DEFINE_ENUM(XIoLink, SetSchedule),
XCLASS_DEFINE_ENUM(XIoLink, BlockPeriod),
XCLASS_DEFINE_END(XIoLink)

/**
 * @brief 链路抽象基类（XObject 派生）。
 * @details 子类以本结构为第一成员，并持有自己的协议对象（借用或自管）。
 *          事件接收者由通道组在挂接时登记；链路实现经 XIoLink_Protected.h
 *          的 XIoLink_emitEvent 发事件。
 */
typedef struct XIoLink {
    XObject m_class;           /**< 第一成员：基类。 */
    XIoLinkEventFn m_sink;     /**< 事件接收函数（通道组登记）；NULL = 无人接收。 */
    void* m_sinkData;          /**< 接收函数的上下文（即通道组；借用）。 */
} XIoLink;

/* ==================== 虚槽签名（每个槽只在此处写一次） ==================== */
/* 子类的 static 槽实现、class_init 的登记、_base 入口的强转，都用这些类型。 */

/** @brief Bind：登记一块的原生地址（装配期）。 */
typedef bool (*XIoLinkBindFn)(XIoLink* self, uint16_t blockId, const void* native,
                              uint16_t byteLen);
/** @brief Unbind：摘除一块。 */
typedef bool (*XIoLinkUnbindFn)(XIoLink* self, uint16_t blockId);
/** @brief Start：开始服务。 */
typedef bool (*XIoLinkStartFn)(XIoLink* self);
/** @brief Stop：停止服务。 */
typedef void (*XIoLinkStopFn)(XIoLink* self);
/** @brief Read：显式读一块（reqId 由通道组分配，非 0）。 */
typedef bool (*XIoLinkReadFn)(XIoLink* self, uint32_t reqId, uint16_t blockId);
/** @brief Write：写一段数据。 */
typedef bool (*XIoLinkWriteFn)(XIoLink* self, uint32_t reqId, const XIoWriteData* data);
/** @brief Cancel：取消一个在途请求。 */
typedef void (*XIoLinkCancelFn)(XIoLink* self, uint32_t reqId);
/** @brief SetSchedule：设置一块的周期采集。 */
typedef bool (*XIoLinkSetScheduleFn)(XIoLink* self, uint16_t blockId, uint32_t periodMs,
                                     bool enabled);
/** @brief BlockPeriod：读一块的实际刷新周期。 */
typedef uint32_t (*XIoLinkBlockPeriodFn)(const XIoLink* self, uint16_t blockId);

/* ==================== 类初始化 ==================== */

/**
 * @brief 初始化 XIoLink 类的虚函数表（单例）。
 * @return 指向初始化完成的 XVtable；不可释放。
 */
XVtable* XIoLink_class_init(void);

/**
 * @brief 栈上初始化链路（基段初始化 + 设虚表；无接收者）。
 * @param link 目标对象；不能为 NULL。
 * @return 无。
 * @note 与 XClass_Deinit 成对出现。
 */
void XIoLink_init(XIoLink* link);

/**
 * @brief 登记事件接收者（通道组挂接时调用）。
 * @param link 链路；NULL 无操作。
 * @param fn 接收函数；NULL = 注销。
 * @param userData 上下文（借用）。
 * @return 无。
 */
void XIoLink_setSink(XIoLink* link, XIoLinkEventFn fn, void* userData);

/* ==================== 虚槽统一入口 ==================== */
/* 一族虚函数对外只有这组 _base 入口：只做判空 + 查表分派，不含业务。 */

/**
 * @brief 登记一块的原生地址（装配期；不发起任何传输）。
 * @param link 链路。
 * @param blockId 块 id。
 * @param native 协议私有地址（借用；须覆盖链路生命周期）。
 * @param byteLen 块数据窗口字节数。
 * @return 登记成功 true；链路不认识该地址、块已登记或容量满返回 false。
 */
bool XIoLink_bind_base(XIoLink* link, uint16_t blockId, const void* native,
                       uint16_t byteLen);

/**
 * @brief 摘除一块。
 * @param link 链路。
 * @param blockId 块 id。
 * @return 摘除成功 true；未知块返回 false。在途请求照常落定。
 */
bool XIoLink_unbind_base(XIoLink* link, uint16_t blockId);

/**
 * @brief 启动链路服务（订阅底层、按已登记的调度开始采集）。
 * @param link 链路。
 * @return 启动成功 true。幂等：重复调用直接成功。
 */
bool XIoLink_start_base(XIoLink* link);

/**
 * @brief 停止链路服务。
 * @param link 链路。
 * @return 无。所有在途请求须以 XIoStatus_Canceled 落定；不要求可重入。
 */
void XIoLink_stop_base(XIoLink* link);

/**
 * @brief 显式读一块（立即取一次，与周期采集无关）。
 * @param link 链路。
 * @param reqId 请求号（通道组分配，非 0）。
 * @param blockId 块 id。
 * @return 受理 true；之后必有 BlockData + ReadDone 或 ReadDone(失败)。
 *         未受理返回 false，之后不会有任何事件。
 */
bool XIoLink_read_base(XIoLink* link, uint32_t reqId, uint16_t blockId);

/**
 * @brief 写一段数据。
 * @param link 链路。
 * @param reqId 请求号（通道组分配，非 0）。
 * @param data 写单元（m_data 仅在本函数返回前有效）。
 * @return 受理 true；之后必有 WriteDone。未受理返回 false，之后不会有任何事件。
 */
bool XIoLink_write_base(XIoLink* link, uint32_t reqId, const XIoWriteData* data);

/**
 * @brief 取消一个在途请求。
 * @param link 链路。
 * @param reqId 请求号。
 * @return 无。在途者以 XIoStatus_Canceled 落定；已完成或未知的请求号无动作。
 */
void XIoLink_cancel_base(XIoLink* link, uint32_t reqId);

/**
 * @brief 设置一块的周期采集（运行期可反复调用）。
 * @param link 链路。
 * @param blockId 块 id。
 * @param periodMs 目标周期；0 等价于停采。
 * @param enabled false = 停采（只保留按需读）。
 * @return 受理 true；链路不支持调度或未知块返回 false。
 */
bool XIoLink_setSchedule_base(XIoLink* link, uint16_t blockId, uint32_t periodMs,
                              bool enabled);

/**
 * @brief 读一块的实际刷新周期。
 * @param link 链路。
 * @param blockId 块 id。
 * @return 毫秒；未在周期采集或未知块返回 0。
 * @note  总线轮转会让实际周期大于设定值；通道组的陈旧门限按本值算。
 */
uint32_t XIoLink_blockPeriod_base(const XIoLink* link, uint16_t blockId);

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */

#ifdef __cplusplus
}
#endif
#endif /* XIOLINK_H */
