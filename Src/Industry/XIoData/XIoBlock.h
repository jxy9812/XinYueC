/**
 * @file       XIoBlock.h
 * @brief      工业 IO 块：一次事务取回的一段连续字节，及其采集节拍与数据质量。
 * @details    [2026-12-06 XIoData 第 4 代] 块是采集、质量判定和完成通知的单位：
 *             链路一拍取回一整块，块上的所有点一起刷新、一起判陈旧、一起发
 *             一次 blockUpdated。旧设计里「点各自有效、链路各自判陈旧、设备
 *             各自再判一遍」的五套机制在这里收成一套（判据在 XIoDataGroup）。
 *
 *             [声明与实例] XIoBlockSpec 是设备型号的静态声明（原生地址对核心
 *             不透明）；XIoBlock 是它挂到某个通道组之后的运行期实例，另带
 *             实际刷新周期、质量、统计和最近一次原始数据。
 *
 *             [所有权] 由 XIoAssembly_mount / XIoDataGroup_addBlock 创建，
 *             通道组托管并在摘除/析构时释放。
 *
 *             线程模型：与框架一致单线程事件循环。
 */
#ifndef XIOBLOCK_H
#define XIOBLOCK_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XClass.h"
#include "XIoTypes.h"
#include <stdint.h>

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

/**
 * @brief 块的静态声明（放在设备型号的声明表里，见 XIoTable.h）。
 */
typedef struct XIoBlockSpec {
    uint16_t m_id;             /**< 块 id：一张声明表内唯一，从 0 起连续，须 < XIO_BLOCK_CAP。 */
    const char* m_name;        /**< 块名（借用，仅日志/诊断）；可为 NULL。 */
    uint16_t m_byteLen;        /**< 块数据窗口的字节数（> 0）。 */
    uint32_t m_periodMs;       /**< 期望刷新周期（毫秒）；0 = 不周期采集，只按需读。 */
    uint32_t m_staleMs;        /**< 陈旧判定基线（毫秒）；0 = 自动（只按周期算）。 */
    const void* m_native;      /**< 协议私有地址（借用；由链路实现解释，核心不读）。 */
} XIoBlockSpec;

/* 类虚表声明：纯数据容器，无自定义虚槽。 */
XCLASS_DEFINE_BEGING(XIoBlock)
XCLASS_DEFINE_EXTEND_END(XIoBlock, XClass)

/**
 * @brief 块的运行期实例。
 * @details 成员禁止直接访问，一律经 XIoBlock_* API。
 */
typedef struct XIoBlock {
    XClass m_class;            /**< 第一成员：继承 XClass。 */
    const XIoBlockSpec* m_spec;     /**< 声明（借用）。 */
    uint32_t m_periodMs;            /**< 实际刷新周期（链路回报；0 = 未在周期采集）。 */
    uint32_t m_staleMs;             /**< 陈旧判定基线（初值取声明；可被运行期覆盖）。 */
    uint8_t m_scheduled;            /**< 1 = 周期采集已启用。 */
    uint8_t m_autoDelete;           /**< 内存交由通道组释放。 */
    uint8_t m_reserved[2];
    XIoQuality m_quality;           /**< 当前质量。 */
    uint64_t m_lastOkMs;            /**< 最近一次成功到达的时刻（毫秒）。 */
    uint32_t m_okCount;             /**< 累计成功到达次数。 */
    uint32_t m_failCount;           /**< 累计采集失败次数。 */
    uint8_t* m_raw;                 /**< 最近一次原始数据副本（位域读改写用）；NULL = 尚无。 */
    uint32_t m_rawLen;              /**< 副本字节数。 */
} XIoBlock;

/* ==================== 构造与析构 ==================== */

/** @brief 初始化 XIoBlock 类的虚函数表（单例）。 @return 虚表；不可释放。 */
XVtable* XIoBlock_class_init(void);

/**
 * @brief 栈上初始化一个块。
 * @param block 目标块；不能为 NULL，可为未初始化内存。
 * @param spec 块声明（借用，须覆盖块的生命周期）；不能为 NULL。
 * @return 无。
 * @note 与 XClass_Deinit 成对出现。
 */
void XIoBlock_init(XIoBlock* block, const XIoBlockSpec* spec);

/**
 * @brief 堆上创建一个块（不再使用时 XClassDelete）。
 * @param spec 块声明（借用）；不能为 NULL。
 * @return 新块；分配失败返回 NULL。
 */
XIoBlock* XIoBlock_create(const XIoBlockSpec* spec);

/* ==================== 查询 ==================== */

/** @brief 读块 id。@param block 块；NULL 返回 0xFFFF。@return 块 id。 */
uint16_t XIoBlock_id(const XIoBlock* block);
/** @brief 读块声明（借用）。@param block 块；NULL 返回 NULL。@return 声明指针。 */
const XIoBlockSpec* XIoBlock_spec(const XIoBlock* block);
/** @brief 读块名。@param block 块。@return 名称；未声明返回 NULL。 */
const char* XIoBlock_name(const XIoBlock* block);
/** @brief 读块数据窗口字节数。@param block 块；NULL 返回 0。@return 字节数。 */
uint32_t XIoBlock_byteLen(const XIoBlock* block);
/** @brief 读实际刷新周期。@param block 块；NULL 返回 0。@return 毫秒；0 = 未在周期采集。 */
uint32_t XIoBlock_periodMs(const XIoBlock* block);
/** @brief 周期采集是否启用。@param block 块；NULL 返回 false。@return 启用 true。 */
bool XIoBlock_scheduled(const XIoBlock* block);
/** @brief 读当前质量。@param block 块；NULL 返回 XIoQuality_Never。@return 质量。 */
XIoQuality XIoBlock_quality(const XIoBlock* block);
/** @brief 最近一次成功到达的时刻。@param block 块；NULL 返回 0。@return 毫秒时间戳；从未到达返回 0。 */
uint64_t XIoBlock_lastOkMs(const XIoBlock* block);
/** @brief 累计成功到达次数。@param block 块。@return 次数。 */
uint32_t XIoBlock_okCount(const XIoBlock* block);
/** @brief 累计采集失败次数。@param block 块。@return 次数。 */
uint32_t XIoBlock_failCount(const XIoBlock* block);
/**
 * @brief 读最近一次原始数据副本（借用）。
 * @param block 块。
 * @param outLen 输出字节数；可为 NULL。
 * @return 数据指针；尚无数据返回 NULL。
 */
const uint8_t* XIoBlock_raw(const XIoBlock* block, uint32_t* outLen);

#ifdef __cplusplus
}
#endif

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */

#endif /* XIOBLOCK_H */
