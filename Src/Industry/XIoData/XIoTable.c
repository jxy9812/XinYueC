/**
 * @file       XIoTable.c
 * @brief      设备型号声明表查询与装配实现：把静态声明装到通道组与链路上。
 * @details    [2026-12-06 XIoData 第 4 代] 装配是一次性的启动动作，本模块
 *             对声明表允许线性扫描（查重的两两比较也只发生在装配期）；
 *             运行期数据路径与这里无关——点按 role 下标、块按块 id 下标
 *             存放在通道组里，取值与判质量都是 O(1) 纯内存读。
 *
 *             [mount 四步] 挂链路 → 逐块登记进组（组同时把原生地址登记给
 *             链路）→ 逐点登记进组 → 逐块按声明周期设调度（周期 0 的块是
 *             只写命令区，显式下发停采调度）。组必须处于未启动状态（契约
 *             口径，启动中装配直接 false）；任一步失败立即返回 false，
 *             已登记的部分保留不回滚；要拆干净重来可调 XIoAssembly_unmount
 *             后再 mount。
 *
 *             [mountPoint] 惰性装配单个点（典型：低频参数点）。点已存在、
 *             声明表里没有该 role、或声明表不自洽都直接 false；点所在块
 *             尚未登记时一并登记并显式下发停采调度（只保留按需读），
 *             已登记的块保持原调度不动——惰性挂载绝不偷偷改变既有采集节拍。
 *
 *             [unmount] 先停组（回到未启动状态，unmount 后可直接重装），
 *             再遍历组里全部可能的块 id（上限 XIO_BLOCK_CAP）摘块
 *             （removeBlock 把块上的点连带摘除并释放）。链路**保持挂接**：
 *             解绑是调用方的显式动作（setLink(group, NULL)），链路对象
 *             生命周期仍归调用方。
 */
#include "XIoTable.h"

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

#include "XIoCodec.h"
#include <stdarg.h>
#include <stdio.h>

/* ==================== 内部辅助 ==================== */

/**
 * @brief 把格式化的错误说明写进 errBuf。
 * @param errBuf 输出缓冲；可 NULL（静默）。
 * @param cap 缓冲容量；0 视为无缓冲。
 * @note  只在 valid 的诊断路径上使用，不在数据路径上。
 */
static void tableSetErr(char* errBuf, uint32_t cap, const char* fmt, ...)
{
    va_list args;
    if (!errBuf || cap == 0) return;
    va_start(args, fmt);
    vsnprintf(errBuf, cap, fmt, args);
    va_end(args);
    errBuf[cap - 1] = '\0'; /* vsnprintf 保证截断后 NUL 结尾，此处防御性兜底 */
}

/* ==================== 查询 ==================== */

const XIoBlockSpec* XIoTable_block(const XIoTable* table, uint16_t blockId)
{
    int i;
    if (!table || !table->m_blocks || table->m_blockCount <= 0) return NULL;
    for (i = 0; i < table->m_blockCount; ++i) {
        if (table->m_blocks[i].m_id == blockId) return &table->m_blocks[i];
    }
    return NULL;
}

int XIoTable_pointIndex(const XIoTable* table, uint16_t role)
{
    int i;
    if (!table || !table->m_points || table->m_pointCount <= 0) return -1;
    for (i = 0; i < table->m_pointCount; ++i) {
        if (table->m_points[i].m_role == role) return i;
    }
    return -1;
}

const XIoPointSpec* XIoTable_point(const XIoTable* table, uint16_t role)
{
    int idx = XIoTable_pointIndex(table, role);
    if (idx < 0) return NULL;
    return &table->m_points[idx];
}

/**
 * @brief 校验声明表自洽。
 * @details 检查口径见 XIoTable.h：块 id 唯一且小于上限、字节数大于 0、原生
 *          地址非 NULL；点 role 唯一且小于上限、所在块存在、数据描述合法、
 *          偏移与字节数不越过块窗口、有读写方向。查重用两两比较——装配是
 *          一次性动作，表规模有上限（128 块、256 点），不值得引入排序。
 */
bool XIoTable_valid(const XIoTable* table, char* errBuf, uint32_t cap)
{
    int i, j;

    if (errBuf && cap > 0) errBuf[0] = '\0';

    if (!table) {
        tableSetErr(errBuf, cap, "声明表指针为空");
        return false;
    }
    /* 空块表大概率是调用方忘了填数组：按不自洽处理，不让装配静默空跑。 */
    if (!table->m_blocks || table->m_blockCount <= 0) {
        tableSetErr(errBuf, cap, "块声明为空");
        return false;
    }
    if (table->m_pointCount < 0 ||
        (table->m_pointCount > 0 && !table->m_points)) {
        tableSetErr(errBuf, cap, "点声明非法");
        return false;
    }

    /* 块：id 在上限内、字节数大于 0、原生地址非 NULL、id 表内唯一。 */
    for (i = 0; i < table->m_blockCount; ++i) {
        const XIoBlockSpec* b = &table->m_blocks[i];
        if (b->m_id >= (uint16_t)XIO_BLOCK_CAP) {
            tableSetErr(errBuf, cap, "块 %u 的 id 越界（须小于 %d）",
                        (unsigned)b->m_id, (int)XIO_BLOCK_CAP);
            return false;
        }
        if (b->m_byteLen == 0) {
            tableSetErr(errBuf, cap, "块 %u 的字节数为 0", (unsigned)b->m_id);
            return false;
        }
        if (!b->m_native) {
            tableSetErr(errBuf, cap, "块 %u 缺原生地址", (unsigned)b->m_id);
            return false;
        }
        for (j = i + 1; j < table->m_blockCount; ++j) {
            if (table->m_blocks[j].m_id == b->m_id) {
                tableSetErr(errBuf, cap, "块 id %u 重复", (unsigned)b->m_id);
                return false;
            }
        }
    }

    /* 点：role 在上限内且唯一、所在块存在、描述合法、窗口内、有方向。 */
    for (i = 0; i < table->m_pointCount; ++i) {
        const XIoPointSpec* p = &table->m_points[i];
        const XIoBlockSpec* b;
        uint32_t bytes;
        if (p->m_role >= (uint16_t)XIO_POINT_CAP) {
            tableSetErr(errBuf, cap, "点 %u 的 role 越界（须小于 %d）",
                        (unsigned)p->m_role, (int)XIO_POINT_CAP);
            return false;
        }
        b = XIoTable_block(table, p->m_blockId);
        if (!b) {
            tableSetErr(errBuf, cap, "点 %u 所在块 %u 未声明",
                        (unsigned)p->m_role, (unsigned)p->m_blockId);
            return false;
        }
        if (!XIoCodec_descValid(&p->m_desc)) {
            tableSetErr(errBuf, cap, "点 %u 的数据描述非法", (unsigned)p->m_role);
            return false;
        }
        bytes = XIoCodec_byteCount(&p->m_desc);
        /* 先减后比：避免 offset 与 bytes 相加无符号回绕把越界漏判成合法。 */
        if (p->m_offset > (uint32_t)b->m_byteLen ||
            bytes > (uint32_t)b->m_byteLen - p->m_offset) {
            tableSetErr(errBuf, cap, "点 %u 偏移 %u 加 %u 字节越过块 %u 的窗口 %u",
                        (unsigned)p->m_role, (unsigned)p->m_offset, (unsigned)bytes,
                        (unsigned)b->m_id, (unsigned)b->m_byteLen);
            return false;
        }
        if (p->m_access == XIoAccess_None) {
            tableSetErr(errBuf, cap, "点 %u 未声明访问方向", (unsigned)p->m_role);
            return false;
        }
        for (j = i + 1; j < table->m_pointCount; ++j) {
            if (table->m_points[j].m_role == p->m_role) {
                tableSetErr(errBuf, cap, "点 role %u 重复", (unsigned)p->m_role);
                return false;
            }
        }
    }
    return true;
}

/* ==================== 装配 ==================== */

bool XIoAssembly_mount(XIoDataGroup* group, XIoLink* link, const XIoTable* table)
{
    int i;

    if (!group || !link || !table) return false;
    /* 契约（XIoTable.h）：装配须在未启动状态。运行期换表会让「登记/设调度」
     * 与在跑的采集互相踩，必须显式暴露为失败而不是静默半装。 */
    if (XIoDataGroup_isStarted(group)) return false;
    /* 声明表不自洽直接 false：不让坏表把组装配成半成品。 */
    if (!XIoTable_valid(table, NULL, 0)) return false;
    /* 第 1 步：挂链路（借用；组与链路互设指针）。 */
    if (!XIoDataGroup_setLink(group, link)) return false;
    /* 第 2 步：逐块登记；组同时向链路登记原生地址，链路拒绝即失败。 */
    for (i = 0; i < table->m_blockCount; ++i) {
        if (!XIoDataGroup_addBlock(group, &table->m_blocks[i])) return false;
    }
    /* 第 3 步：逐点登记（valid 已挡掉越界/越窗/无方向，这里防御失败即可）。 */
    for (i = 0; i < table->m_pointCount; ++i) {
        if (!XIoDataGroup_addPoint(group, &table->m_points[i])) return false;
    }
    /* 第 4 步：逐块按声明周期设调度；周期 0 = 不周期采集，只按需读。 */
    for (i = 0; i < table->m_blockCount; ++i) {
        const XIoBlockSpec* b = &table->m_blocks[i];
        if (!XIoDataGroup_setSchedule(group, b->m_id, b->m_periodMs,
                                         b->m_periodMs > 0)) {
            return false;
        }
    }
    return true;
}

bool XIoAssembly_mountPoint(XIoDataGroup* group, XIoLink* link, const XIoTable* table,
                            uint16_t role)
{
    const XIoPointSpec* spec;
    const XIoBlockSpec* blockSpec;

    if (!group || !link || !table) return false;
    /* 点已存在：惰性挂载不覆盖，直接拒绝。 */
    if (XIoDataGroup_pointAt(group, role)) return false;
    /* 声明表里没有该 role。 */
    spec = XIoTable_point(table, role);
    if (!spec) return false;
    /* 表不自洽（含点所在块缺失、描述非法、越窗）一律拒绝。 */
    if (!XIoTable_valid(table, NULL, 0)) return false;
    blockSpec = XIoTable_block(table, spec->m_blockId);
    if (!blockSpec) return false; /* valid 已保证，防御性兜底 */

    /* 所在块尚未登记：登记并显式停采（只按需读）；已登记则不动其调度。 */
    if (!XIoDataGroup_block(group, spec->m_blockId)) {
        if (!XIoDataGroup_addBlock(group, blockSpec)) return false;
        if (!XIoDataGroup_setSchedule(group, spec->m_blockId, 0, false)) return false;
    }
    return XIoDataGroup_addPoint(group, spec) != NULL;
}

void XIoAssembly_unmount(XIoDataGroup* group)
{
    int id;
    if (!group) return;
    /* 先停：摘表后要回到「未启动、空表」状态（mount 契约要求未启动，
     * 这样 unmount 后才能直接重装）。stop 把链路一并停、在途请求以
     * Canceled 落定；链路对象本身不动（生命周期归调用方）。 */
    XIoDataGroup_stop(group);
    /* 组没有公开的块枚举入口：按块 id 全域扫描（上限 128，一次性动作）。 */
    for (id = 0; id < XIO_BLOCK_CAP; ++id) {
        if (!XIoDataGroup_block(group, (uint16_t)id)) continue;
        /* removeBlock 把块上的点连带摘除并释放（已停采，无需再设调度）。 */
        (void)XIoDataGroup_removeBlock(group, (uint16_t)id);
    }
    /* 链路保持挂接（回归口径「unmount 后链路保持挂接」）：解绑是调用方的
     * 显式动作（XIoDataGroup_setLink(group, NULL)），unmount 只拆表，
     * 不动组与链路的挂接关系——换链路、彻底拆除由调用方自己收口。 */
}

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */
