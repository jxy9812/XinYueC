/**
 * @file       XMemoryLink.h
 * @brief      进程内内存链路：XIoLink 的参考实现，也是演示与测试共用的假链路。
 * @details    [2026-12-06 XIoData 第 4 代] 一条「总线」就是几块内存缓冲：
 *             显式读从缓冲回数据，写把数据记下来（可选拷回缓冲模拟设备回读）。
 *             它证明了一件事——实现一条链路只需要搬字节，不需要知道任何
 *             协议，也不需要包含 XIoDataGroup.h。
 *
 *             [为什么是它而不是各写各的] 此前客户端离线演示与三处测试各写了
 *             一个假链路（各自重载旧虚槽、各自维护状态）。现在演示与测试都
 *             用本类：往里 push 一块字节就等于「设备上报了一帧」。
 *
 *             [完成时机] 缺省当场完成（写一受理就落定）——这正是全异步契约要
 *             兜住的场景：通道组保证通知仍晚于受理调用返回。需要模拟慢链路时
 *             把 XMemoryLink_setWriteDelayMs 设成非 0。
 *
 *             线程模型：与框架一致单线程事件循环。
 */
#ifndef XMEMORYLINK_H
#define XMEMORYLINK_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XIoLink.h"
#include <stdint.h>
#include <stdbool.h>

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

/** @brief 一块缓冲的最大字节数。 */
#ifndef XMEMORYLINK_MAX_BLOCK_BYTES
#define XMEMORYLINK_MAX_BLOCK_BYTES 256u
#endif

/** @brief 最多保留的写记录条数（超出后最旧的被覆盖）。 */
#ifndef XMEMORYLINK_WRITE_RECORDS
#define XMEMORYLINK_WRITE_RECORDS 32
#endif

XCLASS_DEFINE_BEGING(XMemoryLink)
XCLASS_DEFINE_ENUM(XMemoryLink, Bind) = XCLASS_VTABLE_GET_SIZE(XIoLink),
XCLASS_DEFINE_ENUM(XMemoryLink, Unbind),
XCLASS_DEFINE_ENUM(XMemoryLink, Start),
XCLASS_DEFINE_ENUM(XMemoryLink, Stop),
XCLASS_DEFINE_ENUM(XMemoryLink, Read),
XCLASS_DEFINE_ENUM(XMemoryLink, Write),
XCLASS_DEFINE_ENUM(XMemoryLink, Cancel),
XCLASS_DEFINE_ENUM(XMemoryLink, SetSchedule),
XCLASS_DEFINE_ENUM(XMemoryLink, BlockPeriod),
XCLASS_DEFINE_END(XMemoryLink)

/**
 * @brief 进程内内存链路。
 * @details 成员禁止直接访问，一律经 XMemoryLink_* API。
 */
typedef struct XMemoryLink {
    XIoLink m_base;                      /**< 基类（第一成员）。 */
    void* m_blocks;                      /**< 块缓冲表（实现私有）。 */
    int m_blockCount;                    /**< 已登记块数。 */
    void* m_writes;                      /**< 写记录（实现私有）。 */
    int m_writeCount;                    /**< 累计写次数。 */
    uint8_t m_writeEcho;                 /**< 1 = 写入的数据同时拷回读缓冲。 */
    int m_writeStatus;                   /**< 之后每次写的落定状态（故障注入）。 */
    int32_t m_writeNativeError;          /**< 之后每次写的原生错误码。 */
    uint32_t m_writeDelayMs;             /**< 写落定的延后毫秒；0 = 当场。 */
    int m_readStatus;                    /**< 显式读的结果（故障注入）。 */
    void* m_inFlight;                    /**< 在途请求表（实现私有）。 */
    uint8_t m_started;                   /**< 1 = 已启动。 */
} XMemoryLink;

/* ==================== 构造与析构 ==================== */

/** @brief 初始化 XMemoryLink 类的虚函数表（单例）。 @return 虚表；不可释放。 */
XVtable* XMemoryLink_class_init(void);

/**
 * @brief 栈上初始化（空表、未启动、当场完成）。
 * @param link 目标对象；不能为 NULL。
 * @return 无。
 */
void XMemoryLink_init(XMemoryLink* link);

/**
 * @brief 堆上创建（不再使用时 XClassDelete）。
 * @return 新链路；分配失败返回 NULL。
 */
XMemoryLink* XMemoryLink_create(void);

/* ==================== 注入数据（模拟设备上报） ==================== */

/**
 * @brief 让链路上报一块数据（等价于设备来了一帧）。
 * @param link 链路。
 * @param blockId 块 id。
 * @param data 数据。
 * @param len 字节数；须等于该块声明的字节数。
 * @return 已上报 true；未知块或长度不符返回 false。
 * @note  数据先拷进链路缓冲再发 BlockData；未启动时不发事件只更新缓冲。
 */
bool XMemoryLink_pushBlock(XMemoryLink* link, uint16_t blockId, const uint8_t* data,
                           uint32_t len);

/**
 * @brief 只改写链路缓冲的一段、不通知（之后显式读能读到）。
 * @param link 链路。
 * @param blockId 块 id。
 * @param offset 块内字节偏移。
 * @param data 数据。
 * @param len 字节数。
 * @return 成功 true；未知块或越界返回 false。
 */
bool XMemoryLink_setBlockBytes(XMemoryLink* link, uint16_t blockId, uint32_t offset,
                               const uint8_t* data, uint32_t len);

/**
 * @brief 读链路缓冲（模拟设备侧看到的最后状态）。
 * @param link 链路。
 * @param blockId 块 id。
 * @param offset 块内字节偏移。
 * @param buf 输出缓冲。
 * @param cap 最多读取的字节数。
 * @return 实际读取的字节数；未知块返回 0。
 */
uint32_t XMemoryLink_blockBytes(const XMemoryLink* link, uint16_t blockId, uint32_t offset,
                                uint8_t* buf, uint32_t cap);

/* ==================== 写记录（模拟设备侧收到了什么） ==================== */

/** @brief 累计写次数。@param link 链路；NULL 返回 0。@return 次数。 */
int XMemoryLink_writeCount(const XMemoryLink* link);

/**
 * @brief 取第 index 次写的副本。
 * @param link 链路。
 * @param index 0 基序号（按时间先后；超出保留条数的旧记录已被覆盖）。
 * @param outHeader 输出写单元头；可为 NULL。
 * @param buf 输出数据缓冲；可为 NULL（只取头）。
 * @param cap buf 容量。
 * @return 记录存在返回 true。
 */
bool XMemoryLink_writeAt(const XMemoryLink* link, int index, XIoWriteData* outHeader,
                         uint8_t* buf, uint32_t cap);

/** @brief 清空写记录（计数归零）。@param link 链路。@return 无。 */
void XMemoryLink_clearWrites(XMemoryLink* link);

/* ==================== 行为开关 ==================== */

/** @brief 写入的数据是否同时拷回读缓冲（模拟设备回读）。@param link 链路。@param echo 开关。@return 无。 */
void XMemoryLink_setWriteEcho(XMemoryLink* link, bool echo);
/** @brief 设之后每次写的落定状态（故障注入）。@param link 链路。@param status XIoStatus。@param nativeError 原生错误码。@return 无。 */
void XMemoryLink_setWriteResult(XMemoryLink* link, int status, int32_t nativeError);
/** @brief 设写落定的延后（模拟慢链路）。@param link 链路。@param delayMs 毫秒；0 = 当场。@return 无。 */
void XMemoryLink_setWriteDelayMs(XMemoryLink* link, uint32_t delayMs);
/** @brief 设显式读的结果（故障注入）。@param link 链路。@param status XIoStatus；Ok = 用缓冲回数据。@return 无。 */
void XMemoryLink_setReadResult(XMemoryLink* link, int status);
/** @brief 在途请求数。@param link 链路。@return 数量。 */
int XMemoryLink_inFlightCount(const XMemoryLink* link);

#ifdef __cplusplus
}
#endif

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */

#endif /* XMEMORYLINK_H */
