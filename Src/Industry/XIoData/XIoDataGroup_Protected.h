/**
 * @file       XIoDataGroup_Protected.h
 * @brief      通道核心内部写入入口（仅 XIoDataGroup.c 及模块内实现包含）。
 * @details    [2026-12-06 XIoData 第 4 代] 点值、块质量、原始数据副本只允许
 *             通道组在处理链路事件时写入。设备层、HSF、链路实现都不得包含本头：
 *              - 设备层要值走 XIoDataGroup_value_* / XIoPoint_value_*；
 *              - 要让数据进来，去驱动链路（真总线或 XMemoryLink_pushBlock）。
 */
#ifndef XIOCHANNEL_PROTECTED_H
#define XIOCHANNEL_PROTECTED_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XIoDataGroup.h"
#include <stdint.h>
#include <stdbool.h>

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

/* ==================== 点 ==================== */

/** @brief 设置自动释放标记。@param point 点。@param autoDelete true = 通道组托管释放。@return 无。 */
void XIoPoint_setAutoDelete(XIoPoint* point, bool autoDelete);

/**
 * @brief 设置同块点链的下一个 role（XIO_POINT_NONE=链尾）。
 * @param point 点；不能为 NULL。
 * @param nextRole 下一个 role。
 * @return 无。仅供通道组装/摘点与清理块时维护链，其它层不得调用。
 */
void XIoPoint_setNextInBlock(XIoPoint* point, uint16_t nextRole);

/**
 * @brief 写入一个工程值（原地改值，不拷贝点）。
 * @param point 点；不能为 NULL。
 * @param value 新值；不能为 NULL（内容被拷进点的内嵌变体）。
 * @return 无。同时更新时间戳与「有值」标记。
 */
void XIoPoint_setValue(XIoPoint* point, const XVariant* value);

/**
 * @brief 从块数据解出本点的值并写入。
 * @param point 点；不能为 NULL。
 * @param blockData 块数据起始地址。
 * @param len 块数据字节数。
 * @return 成功 true；字节不够或描述非法返回 false（点的旧值保持不动）。
 */
bool XIoPoint_decode(XIoPoint* point, const uint8_t* blockData, uint32_t len);

/**
 * @brief 把工程值编成块内字节（点的数据描述）。
 * @param point 点；不能为 NULL。
 * @param value 工程值；不能为 NULL。
 * @param out 输出缓冲。
 * @param cap 容量（字节）。
 * @param outLen 输出字节数；可为 NULL。
 * @return 成功 true；值不可编码或缓冲不够返回 false。
 */
bool XIoPoint_encode(const XIoPoint* point, const XVariant* value, uint8_t* out,
                     uint32_t cap, uint32_t* outLen);

/* ==================== 块 ==================== */

/** @brief 设置自动释放标记。@param block 块。@param autoDelete true = 通道组托管释放。@return 无。 */
void XIoBlock_setAutoDelete(XIoBlock* block, bool autoDelete);

/**
 * @brief 记录调度状态。
 * @param block 块。
 * @param periodMs 实际刷新周期；0 = 未在周期采集。
 * @param scheduled 周期采集是否启用。
 * @return 无。
 */
void XIoBlock_setSchedule(XIoBlock* block, uint32_t periodMs, bool scheduled);

/**
 * @brief 更新质量。
 * @param block 块。
 * @param quality 新质量。
 * @param nowMs 当前时刻（毫秒）。
 * @return 无。quality 为 Good 时同时刷新「最近一次成功到达」与成功计数。
 */
void XIoBlock_setQuality(XIoBlock* block, XIoQuality quality, uint64_t nowMs);

/**
 * @brief 设置陈旧判定基线（覆盖或恢复块声明里的值）。
 * @param block 块。
 * @param staleMs 基线（毫秒）。
 * @return 无。
 */
void XIoBlock_setStaleMs(XIoBlock* block, uint32_t staleMs);

/**
 * @brief 记一次采集结果。
 * @param block 块。
 * @param ok 成功 true；失败计入失败计数。
 * @return 无。不改质量（失败是否导致陈旧由时间判定）。
 */
void XIoBlock_noteResult(XIoBlock* block, bool ok);

/**
 * @brief 保存一块原始数据的副本（位域读改写用）。
 * @param block 块。
 * @param data 数据。
 * @param len 字节数；等于块窗口大小。
 * @return 无。内存不足时旧副本保持不动。
 */
void XIoBlock_setRaw(XIoBlock* block, const uint8_t* data, uint32_t len);

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */

#ifdef __cplusplus
}
#endif

#endif /* XIOCHANNEL_PROTECTED_H */
