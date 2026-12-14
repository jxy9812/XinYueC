/**
 * @file       XIoBlock.c
 * @brief      工业 IO 块实现（采集单位：调度 + 质量 + 统计 + 原始副本）。
 * @details    [2026-12-06 XIoData 第 4 代] 块是采集与质量判定的单位，本文件
 *             只做「数据簿记」：记调度与质量、数成功失败、留一份原始数据
 *             副本供位域读改写。判陈旧的规则（基线 vs 实际周期 × 3、下限
 *             200 ms、只对周期采集中启用的块按时间判）统一在 XIoDataGroup
 *             一处执行，块自身不持有定时器、不判时间。
 *
 *             [原始副本] 用框架的 XMemory_malloc/free 管理：同长刷新直接
 *             复用旧缓冲（周期采集每拍都到，避免无谓的分配/释放抖动）；
 *             换长度时先分配新副本成功再释放旧的，内存不足时旧副本原样
 *             保留（契约口径：内存不足时旧副本保持不动）。
 *
 *             零遍历：本文件内没有任何按块查找的循环。
 */
#include "XIoBlock.h"

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

#include "XIoDataGroup_Protected.h"
#include "XMemory.h"
#include <string.h>

/* ==================== 虚函数表（无自定义虚槽） ==================== */

/** @brief 析构：释放原始数据副本后走 XClass 父类链。 */
static void VXIoBlock_deinit(XIoBlock* block)
{
    if (!block) return;
    if (block->m_raw) {
        XMemory_free(block->m_raw, XCLASS_DEFAULT_MEMORY_TYPE);
        block->m_raw = NULL;
        block->m_rawLen = 0u;
    }
    XClass_Deinit_Parent(XClass, (XClass*)block);
}

XVtable* XIoBlock_class_init(void)
{
    /* 纯数据容器：虚表只有 XClass 基段，仅重载 Deinit 以释放原始副本。
     * 用 EXTEND_END 生成空扩展表，避免 BEGING/END 组合在无枚举时的空数组问题。 */
    XVTABLE_INIT_DEFAULT(XIoBlock)
    XVTABLE_INHERIT_XCLASS(XClass);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXIoBlock_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(XIoBlock);
    return XVTABLE_DEFAULT;
}

/* ==================== 生命周期 ==================== */

void XIoBlock_init(XIoBlock* block, const XIoBlockSpec* spec)
{
    if (!block || !spec) return;
    /* 整体清零：质量回到 Never、计数清零、副本置空，杜绝栈垃圾泄进新块。 */
    memset(block, 0, sizeof(XIoBlock));
    XClass_init((XClass*)block);
    XClassGetVtable(block) = XIoBlock_class_init();
    /* 声明是借用，须覆盖块的生命周期（声明表通常是静态常量表）。 */
    block->m_spec = spec;
    /* 周期与陈旧基线先取声明值占位：挂链路设调度时由通道组经
     * XIoBlock_setSchedule 用链路回报的实际周期覆盖；
     * m_staleMs = 0 表示「自动」（只按周期算），同样由组侧口径解释。 */
    block->m_periodMs = spec->m_periodMs;
    block->m_staleMs = spec->m_staleMs;
    /* m_scheduled（周期采集启用中）是运行期状态：init 按未启用，
     * 由通道组在登记/设调度时经 XIoBlock_setSchedule 置位。 */
    block->m_scheduled = 0u;
    block->m_quality = XIoQuality_Never;
}

XIoBlock* XIoBlock_create(const XIoBlockSpec* spec)
{
    XIoBlock* block;
    if (!spec) return NULL;
    block = (XIoBlock*)XMemory_malloc(sizeof(XIoBlock), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!block) return NULL;
    XIoBlock_init(block, spec);
    Set_Class_Memory(block, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(block, true);
    return block;
}

/* ==================== 查询 ==================== */

uint16_t XIoBlock_id(const XIoBlock* block)
{
    return (block && block->m_spec) ? block->m_spec->m_id : (uint16_t)0xFFFF;
}

const XIoBlockSpec* XIoBlock_spec(const XIoBlock* block)
{
    return block ? block->m_spec : NULL;
}

const char* XIoBlock_name(const XIoBlock* block)
{
    return (block && block->m_spec) ? block->m_spec->m_name : NULL;
}

uint32_t XIoBlock_byteLen(const XIoBlock* block)
{
    return (block && block->m_spec) ? (uint32_t)block->m_spec->m_byteLen : 0u;
}

uint32_t XIoBlock_periodMs(const XIoBlock* block)
{
    return block ? block->m_periodMs : 0u;
}

bool XIoBlock_scheduled(const XIoBlock* block)
{
    return block ? (block->m_scheduled != 0) : false;
}

XIoQuality XIoBlock_quality(const XIoBlock* block)
{
    return block ? block->m_quality : XIoQuality_Never;
}

uint64_t XIoBlock_lastOkMs(const XIoBlock* block)
{
    return block ? block->m_lastOkMs : 0u;
}

uint32_t XIoBlock_okCount(const XIoBlock* block)
{
    return block ? block->m_okCount : 0u;
}

uint32_t XIoBlock_failCount(const XIoBlock* block)
{
    return block ? block->m_failCount : 0u;
}

const uint8_t* XIoBlock_raw(const XIoBlock* block, uint32_t* outLen)
{
    if (!block) {
        if (outLen) *outLen = 0u;
        return NULL;
    }
    if (outLen) *outLen = block->m_rawLen;
    return block->m_raw;
}

/* ==================== 通道组内部写入入口（XIoDataGroup_Protected.h） ==================== */

void XIoBlock_setAutoDelete(XIoBlock* block, bool autoDelete)
{
    if (!block) return;
    block->m_autoDelete = autoDelete ? 1u : 0u;
}

void XIoBlock_setSchedule(XIoBlock* block, uint32_t periodMs, bool scheduled)
{
    if (!block) return;
    block->m_periodMs = periodMs;
    block->m_scheduled = scheduled ? 1u : 0u;
}

void XIoBlock_setQuality(XIoBlock* block, XIoQuality quality, uint64_t nowMs)
{
    if (!block) return;
    block->m_quality = quality;
    if (quality == XIoQuality_Good) {
        /* Good 即「最近一次成功到达」：同时刷新时刻与成功计数；
         * 陈旧与否由通道组按 nowMs 对门限判，不在这里下结论。 */
        block->m_lastOkMs = nowMs;
        block->m_okCount += 1u;
    }
}

void XIoBlock_setStaleMs(XIoBlock* block, uint32_t staleMs)
{
    if (!block) return;
    block->m_staleMs = staleMs;
}

void XIoBlock_noteResult(XIoBlock* block, bool ok)
{
    if (!block) return;
    /* 只计数不改质量：失败是否把块拖成陈旧由时间判定（组侧口径），
     * 这里记数供诊断与看门狗观察。 */
    if (ok) {
        block->m_okCount += 1u;
    } else {
        block->m_failCount += 1u;
    }
}

void XIoBlock_setRaw(XIoBlock* block, const uint8_t* data, uint32_t len)
{
    uint8_t* copy;
    if (!block || !data || len == 0u) return;
    /* 同长刷新复用旧缓冲：周期采集每拍都到，避免每拍一次分配/释放。 */
    if (block->m_raw && block->m_rawLen == len) {
        memcpy(block->m_raw, data, len);
        return;
    }
    /* 先分配成功再释放旧副本：内存不足时旧副本保持不动（契约口径）。 */
    copy = (uint8_t*)XMemory_malloc(len, XCLASS_DEFAULT_MEMORY_TYPE);
    if (!copy) return;
    memcpy(copy, data, len);
    if (block->m_raw) XMemory_free(block->m_raw, XCLASS_DEFAULT_MEMORY_TYPE);
    block->m_raw = copy;
    block->m_rawLen = len;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */
