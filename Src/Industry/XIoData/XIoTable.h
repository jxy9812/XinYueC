/**
 * @file       XIoTable.h
 * @brief      设备型号的声明表 + 装配：把声明表装到通道组与链路上。
 * @details    [2026-12-06 XIoData 第 4 代] 声明表是**某一型号设备**的静态事实：
 *             有哪些块、每块的原生地址与期望周期、每个语义点落在哪块的第几个
 *             字节、是什么编码。它是全框架里唯一「地址 → 点」的翻译处。
 *
 *             [谁写声明表] 设备型号的品牌适配文件（如某型号变频器的寄存器
 *             知识表）。设备类本身只认 role，不包含声明表。
 *
 *             [原生地址不透明] XIoBlockSpec.m_native 对核心只是一个指针：它的
 *             类型由写表的人与对应链路的实现约定（例如 Modbus 链路与
 *             Modbus 声明表约定一种地址结构）。核心不读、不解释。
 *
 *             [装配] XIoAssembly_mount 做四步：挂链路 → 每块登记进组并向链路
 *             登记原生地址 → 每点登记进组 → 按 m_periodMs 设调度。启动
 *             （XIoDataGroup_start）由调用方决定。
 *
 *             线程模型：与框架一致单线程事件循环。
 */
#ifndef XIOTABLE_H
#define XIOTABLE_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XIoDataGroup.h"
#include "XIoLink.h"
#include <stdint.h>
#include <stdbool.h>

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

/**
 * @brief 设备型号的声明表（静态 const，借用）。
 */
typedef struct XIoTable {
    const char* m_name;             /**< 型号名（仅日志/诊断）；可为 NULL。 */
    const XIoBlockSpec* m_blocks;   /**< 块声明数组。 */
    int m_blockCount;               /**< 块声明条数。 */
    const XIoPointSpec* m_points;   /**< 点声明数组。 */
    int m_pointCount;               /**< 点声明条数。 */
} XIoTable;

/* ==================== 查询 ==================== */

/** @brief 按块 id 查块声明。@param table 声明表。@param blockId 块 id。@return 声明；无返回 NULL。 */
const XIoBlockSpec* XIoTable_block(const XIoTable* table, uint16_t blockId);
/** @brief 按 role 查点声明。@param table 声明表。@param role 语义槽号。@return 声明；无返回 NULL。 */
const XIoPointSpec* XIoTable_point(const XIoTable* table, uint16_t role);
/** @brief 按 role 查点声明的数组下标。@param table 声明表。@param role 语义槽号。@return 下标；无返回 -1。 */
int XIoTable_pointIndex(const XIoTable* table, uint16_t role);

/**
 * @brief 校验声明表自洽。
 * @param table 声明表；不能为 NULL。
 * @param errBuf 输出首个错误的说明；可为 NULL。
 * @param cap errBuf 容量。
 * @return 自洽 true。
 * @details 检查：块 id 唯一且 < XIO_BLOCK_CAP、字节数 > 0、原生地址非 NULL；
 *          点 role 唯一且 < XIO_POINT_CAP、所在块存在、数据描述合法、
 *          偏移 + 字芽数不越过块窗口、有读写方向。
 */
bool XIoTable_valid(const XIoTable* table, char* errBuf, uint32_t cap);

/* ==================== 装配 ==================== */

/**
 * @brief 把一张声明表装到通道组与链路上。
 * @param group 通道组（不能为 NULL；须为未启动状态）。
 * @param link 链路（不能为 NULL；须与声明表的原生地址类型相配）。
 * @param table 声明表。
 * @return 全部成功 true；声明表不自洽或链路拒绝某块返回 false（已登记的部分保留）。
 */
bool XIoAssembly_mount(XIoDataGroup* group, XIoLink* link, const XIoTable* table);

/**
 * @brief 惰性装配一个点（如低频参数点）。
 * @param group 通道组（须已挂接链路）。
 * @param link 与通道组挂接的同一链路。
 * @param table 点所在的声明表。
 * @param role 点的语义槽号。
 * @return 成功 true；点已存在、声明表里没有该 role 或校验失败返回 false。
 * @note  点所在的块若尚未登记则一并登记，但**不设调度**（只按需读）；
 *        已登记的块保持原调度不变。
 */
bool XIoAssembly_mountPoint(XIoDataGroup* group, XIoLink* link, const XIoTable* table,
                            uint16_t role);

/**
 * @brief 拆除整张表：停采、摘除全部点与块，并解绑链路。
 * @param group 通道组。
 * @return 无。
 */
void XIoAssembly_unmount(XIoDataGroup* group);

#ifdef __cplusplus
}
#endif

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */

#endif /* XIOTABLE_H */
