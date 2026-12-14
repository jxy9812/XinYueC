#include"XMemory.h"
#include<string.h>
#include<stdlib.h>
#if defined(__GLIBC__) && defined(__linux__)
#include <malloc.h> /* mallopt：平台堆参数，仅允许在本适配层使用 */
#endif
#include"XMultiPool.h"
#include"XAtomic.h"
#include"XMemory_config.h"
/* [2026-12-08 FIX-REALLOC 复核修复] stdlib.h 提到文件头：下方
 * xmemory_system_* 桌面系统槽包装（本文件无条件编译段）调用
 * malloc/free/realloc/calloc，此前声明在桌面平台臂内的
 * #include<stdlib.h>（原 :265）位于这些函数**之后** ⇒ 全臂 9 条
 * implicit-declaration 警告（gcc 靠内建原型侥幸运行正确，按 C 标准
 * 属 UB：-fno-builtin 或无内建补偿的工具链会把返回指针按 int 截断
 * ⇒ 堆损坏）。文件头已无条件包含 string.h（各臂同编译），stdlib.h
 * 同口径提升，桌面臂内原 include 移除（include 守卫使其本就幂等）。 */
// ============ 组合内存池（HYBRID）内部函数 ============
// 小于等于阈值走 MULTIPOOL 槽位（池被裁剪时按回落链自动换装），大于走系统堆
#if XMEMORY_HYBRID_ON
static void* hybrid_calloc(size_t count, size_t size);
static void* hybrid_realloc(void* ptr, size_t size);
static void hybrid_free(void* ptr);
static void* hybrid_malloc(size_t size);
#endif

/* ============================================================================
 * 全局内存统计（分发层按类型记账 + 池聚合）
 * ============================================================================ */

/* 系统槽请求尺寸头（16 字节，置于用户指针**之前**）：free/realloc 侧
   回查不到「请求字节数」，历史实现按分配器**可用字节数**记账——同一块
   在分配/释放两侧虽一致，但**绝对值随分配器内部状态跳变**：glibc 在
   「切分后剩余不足 MINSIZE(32)」时**不切分**，把整块（最多多 31 字节）
   交给调用方 ⇒ 同一请求（如 1120 字节）的可用字节数在 1128 / 1144 之间
   跳 ⇒ 框架堆计数出现 **±16 字节记账抖动**（非泄漏：边界字节数不变，
   只是分配到的块尺寸不同）。
   后果（2026-11-18 实测）：qt-align 泄漏门（容差 0）偶发假红——
   XToolTip.showHideLifecycle「首遍 +16 字节且复核遍仍增长」；
   XComboBox.sizeAdjustPolicyRepeatedRoundsNoLeak 的 ±16 抖动带偶发越界
   （实测 ±32）。
   修法：分配时在用户指针前留 16 字节头存**请求字节数**，释放/重分配侧
   从头部回查 ⇒ 记账恒等于请求字节数（分配/释放两侧同源同值），堆计数
   不再受分配器切分策略影响。
   16 字节头 ⇒ 返回指针仍 16 字节对齐（malloc 对齐 16，前移 16 不变），
   且用户数据区紧邻头部、越界写不会破坏头部字段。
   注：本头只在**桌面系统槽**（本文件的 xmemory_system_* 包装）生效；
   FreeRTOS/裸机的系统槽走 pvPortMalloc/可变池，不经此包装。 */
#define XMEMORY_SYSTEM_HEADER 16

#if XMEMORY_STATISTICS_ON

/* 系统口径记账条件：统计宏开启 + 桌面平台（系统槽由本文件的
   xmemory_system_* 包装，记账随分配/释放同源）；记账在
   XMemory_malloc/free/realloc/calloc 分发层完成，使用库内跨平台原子
   变量（XAtomic），全部受本宏约束。非桌面平台（FreeRTOS/裸机）系统槽
   走 pvPortMalloc/可变池，无头部可言 ⇒ 不编译系统口径记账，
   systemBytes 恒为 0（池口径不受影响）。 */
#if XMEMORY_STATISTICS_ON && \
    (defined(_WIN32) || defined(__linux__) || defined(__APPLE__) || defined(__BSD__))
#define XMEMORY_STAT_TRACK_SYSTEM 1
static bool xmemory_stat_enabled = true;
/* 静态零初始化等价 XAtomic_init(var, 0)，免去运行期初始化时序问题 */
static XAtomic_SizeT xmemory_stat_systemBytes = { 0 };
static XAtomic_SizeT xmemory_stat_systemPeak = { 0 };

static void xmemory_stat_updatePeak(void)
{
	size_t current = XAtomic_load_size_t(&xmemory_stat_systemBytes, XAtomic_MemoryOrder_Relaxed);
	size_t peak = XAtomic_load_size_t(&xmemory_stat_systemPeak, XAtomic_MemoryOrder_Relaxed);
	while (current > peak &&
	       !XAtomic_compare_exchange_strong_size_t(&xmemory_stat_systemPeak, &peak,
	                                               current, XAtomic_MemoryOrder_Release,
	                                               XAtomic_MemoryOrder_Relaxed)) {
		/* expected 已被刷新为最新峰值，循环直至峰值不小于当前值 */
	}
}
#endif

#ifndef XMEMORY_STAT_TRACK_SYSTEM
#define XMEMORY_STAT_TRACK_SYSTEM 0
#endif

void XMemory_setStatisticsEnabled(bool enabled)
{
#if XMEMORY_STAT_TRACK_SYSTEM
	xmemory_stat_enabled = enabled;
#else
	(void)enabled;
#endif
}

bool XMemory_statisticsEnabled(void)
{
#if XMEMORY_STAT_TRACK_SYSTEM
	return xmemory_stat_enabled;
#else
	return false;
#endif
}

XMemoryStatistics XMemory_statistics_2(XMemoryType type)
{
	XMemoryStatistics stats;
	XMemset(&stats, 0, sizeof(stats));
	if (type < XMEMORY_TYPE_SYSTEM || type >= XMEMORY_TYPE_COUNT)
		return stats;
#if XMEMORY_STAT_TRACK_SYSTEM
	if (type == XMEMORY_TYPE_SYSTEM || type == XMEMORY_TYPE_HYBRID) {
		stats.systemBytes = XAtomic_load_size_t(&xmemory_stat_systemBytes, XAtomic_MemoryOrder_Relaxed);
		stats.systemPeakBytes = XAtomic_load_size_t(&xmemory_stat_systemPeak, XAtomic_MemoryOrder_Relaxed);
	}
#endif
	/* 池未惰性创建时不触发创建，避免统计读取自身改变内存布局 */
#if XMEMORY_MULTIPOOL_ON
	if ((type == XMEMORY_TYPE_MULTIPOOL || type == XMEMORY_TYPE_HYBRID) &&
	    XMultiPool_global_isInited()) {
		XMultiPool* pool = XMultiPool_global();
		stats.poolTotalBytes = XMultiPool_totalSize(pool);
		stats.poolUsedBytes = stats.poolTotalBytes - XMultiPool_freeSize(pool);
	}
#endif
#if XMEMORY_VARIABLEPOOL_ON
	if (type == XMEMORY_TYPE_VARIABLEPOOL && XVariablePool_global_isInited()) {
		XVariablePool* pool = XVariablePool_global();
		stats.poolTotalBytes = XVariablePool_totalSize(pool);
		stats.poolUsedBytes = stats.poolTotalBytes - XVariablePool_freeSize(pool);
	}
#endif
	return stats;
}

/* 与 _2 同口径：使能开关只门控记账，快照读取不受 XMemory_setStatisticsEnabled
   影响；此前统计开启分支缺失本符号（仅 OFF 分支有定义），此处补齐。 */
XMemoryStatistics XMemory_statistics(XMemoryType type)
{
	return XMemory_statistics_2(type);
}

#else /* XMEMORY_STATISTICS_ON == 0 */

void XMemory_setStatisticsEnabled(bool enabled)
{
	(void)enabled;
}

bool XMemory_statisticsEnabled(void)
{
	return false;
}

XMemoryStatistics XMemory_statistics(XMemoryType type)
{
	XMemoryStatistics stats;
	XMemset(&stats, 0, sizeof(stats));
	(void)type;
	return stats;
}

#endif /* XMEMORY_STATISTICS_ON */

#if XMEMORY_STAT_TRACK_SYSTEM

static void xmemory_stat_alloc(size_t block)
{
	XAtomic_fetch_add_size_t(&xmemory_stat_systemBytes, block, XAtomic_MemoryOrder_Release);
	xmemory_stat_updatePeak();
}

static void xmemory_stat_release(size_t block)
{
	if (block)
		XAtomic_fetch_sub_size_t(&xmemory_stat_systemBytes, block, XAtomic_MemoryOrder_Release);
}

static void xmemory_stat_realloc(size_t oldBlock, size_t newBlock)
{
	if (newBlock >= oldBlock)
		XAtomic_fetch_add_size_t(&xmemory_stat_systemBytes, newBlock - oldBlock, XAtomic_MemoryOrder_Release);
	else
		XAtomic_fetch_sub_size_t(&xmemory_stat_systemBytes, oldBlock - newBlock, XAtomic_MemoryOrder_Release);
	xmemory_stat_updatePeak();
}

#endif /* XMEMORY_STAT_TRACK_SYSTEM */

/* 槽位表函数内嵌记账/清账（设计：分配函数内嵌记账、释放函数内嵌清账）——
 * 任何调用路径（XMemory_free 封装、XClass 直调 method->free、其他裸
 * method->free）账目自动对称；自定义表未内嵌记账，两侧直调同样对称。
 *
 * 请求尺寸头（XMEMORY_SYSTEM_HEADER）：用户指针**前**留 16 字节存本次
 * 请求字节数，释放/重分配侧从头部回查 ⇒ 记账按请求字节数同源同值。 */
static inline size_t* xmemory_system_req(void* userPtr)
{
	return (size_t*)((char*)userPtr - XMEMORY_SYSTEM_HEADER);
}

static void* xmemory_system_malloc(size_t size)
{
	char* base;
	void* ptr;
	if (size > (size_t)-1 - XMEMORY_SYSTEM_HEADER) return NULL;
	base = (char*)malloc(size + XMEMORY_SYSTEM_HEADER);
	if (!base) return NULL;
	*(size_t*)base = size;
	ptr = base + XMEMORY_SYSTEM_HEADER;
#if XMEMORY_STAT_TRACK_SYSTEM
	if (xmemory_stat_enabled)
		xmemory_stat_alloc(size);
#endif
	return ptr;
}
static void* xmemory_system_realloc(void* ptr, size_t size)
{
	char* base;
	size_t oldReq;
	if (!ptr) return xmemory_system_malloc(size);
	base = (char*)ptr - XMEMORY_SYSTEM_HEADER;
	oldReq = *(size_t*)base;
	/* realloc(ptr, 0)：释放原块并返回 NULL（与 libc 同语义）。 */
	if (size == 0) {
		free(base);
#if XMEMORY_STAT_TRACK_SYSTEM
		if (xmemory_stat_enabled)
			xmemory_stat_release(oldReq);
#endif
		return NULL;
	}
	if (size > (size_t)-1 - XMEMORY_SYSTEM_HEADER) return NULL;
	base = (char*)realloc(base, size + XMEMORY_SYSTEM_HEADER);
	/* 失败（返回 NULL 且 size 非零）时原块保持有效，不调整计数。 */
	if (!base) return NULL;
	*(size_t*)base = size;
#if XMEMORY_STAT_TRACK_SYSTEM
	if (xmemory_stat_enabled)
		xmemory_stat_realloc(oldReq, size);
#endif
	return base + XMEMORY_SYSTEM_HEADER;
}
static void* xmemory_system_calloc(size_t count, size_t size)
{
	size_t total;
	char* base;
	void* ptr;
	/* 溢出防护：count*size + 头部不得回绕。 */
	if (size != 0 && count > ((size_t)-1 - XMEMORY_SYSTEM_HEADER) / size)
		return NULL;
	total = count * size;
	base = (char*)calloc(1, total + XMEMORY_SYSTEM_HEADER);
	if (!base) return NULL;
	*(size_t*)base = total;
	ptr = base + XMEMORY_SYSTEM_HEADER;
#if XMEMORY_STAT_TRACK_SYSTEM
	if (xmemory_stat_enabled)
		xmemory_stat_alloc(total);
#endif
	return ptr;
}
static void xmemory_system_free(void* ptr)
{
	if (!ptr) return;
#if XMEMORY_STAT_TRACK_SYSTEM
	if (xmemory_stat_enabled)
		xmemory_stat_release(*xmemory_system_req(ptr));
#endif
	free((char*)ptr - XMEMORY_SYSTEM_HEADER);
}

/* 平台堆治理（malloc_trim 等 libc 专有 API 的**唯一**落点）。
 * 业务/模块代码统一调 XMemory_systemTrim()；非 glibc 平台空操作，
 * 避免调用点各自写 #if 把平台差异散到产品层（XGuiServer 会话回收处
 * 原先直接 extern malloc_trim —— 本轮收口到此处）。 */
void XMemory_systemTrim(void)
{
#if defined(__GLIBC__) && defined(__linux__)
	(void)malloc_trim(0);
#endif
}

/* 平台堆参数配置（mallopt 类 API 的唯一落点）。业务/测试代码统一调
 * 本函数；参数 <=0 表示不改该项，非 glibc 平台空操作。 */
void XMemory_systemConfigureArena(size_t trimThreshold, size_t mmapThreshold)
{
#if defined(__GLIBC__) && defined(__linux__)
	if (trimThreshold > 0)
		(void)mallopt(M_TRIM_THRESHOLD, (int)trimThreshold);
	if (mmapThreshold > 0)
		(void)mallopt(M_MMAP_THRESHOLD, (int)mmapThreshold);
#else
	(void)trimThreshold;
	(void)mmapThreshold;
#endif
}

/* ============================================================================
 * 分发槽位表（global_Memory[type]，索引即 XMemoryType 枚举值）
 * 各槽位入口由 XMemory_config.h 裁剪开关决定：被裁掉的池按回落链换装
 * （可变池→系统槽），保证表内无空函数指针。唯一例外：裸机且可变池也被
 * 裁时系统槽无堆可用（malloc/free 为 NULL），需固件经 XMemory_setMethod
 * 接入自定义后端。
 * ============================================================================ */
#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__) || defined(__BSD__)
/* 桌面：系统槽 = libc malloc 族（统计包装版；stdlib.h 已提升至文件头，
 * 见文件头部 [2026-12-08 FIX-REALLOC 复核修复] 注记） */
#define XMEMORY_SLOT_SYSTEM {xmemory_system_malloc,xmemory_system_free,xmemory_system_realloc,xmemory_system_calloc}
#elif defined(__FreeRTOS__)
#include"FreeRTOS.h"
/* 2 参槽包装：ReallocMethod/CallocMethod 是 2 参函数指针，而 isMalloc 实现为
 * 3 参（末参 type）。经 2 参槽直接调 3 参实现时，xtensa 窗口化尾调用（jx）
 * 会把 type 所在的 a4 复用为跳转目标寄存器 → isMalloc 读到垃圾 type →
 * global_Memory[type] 越界 → 野指针跳转（ESP8266 真机：Fatal exception 0
 * IllegalInstructionCause epc1=0xbaa9e7b8）。calloc 槽仍按此口径以普通
 * call 显式 3 参直调 isMalloc，type 正确经 a4 传递。
 * [2026-12-08 FIX-REALLOC] FreeRTOS 槽不支持 realloc 语义：isMalloc 族
 * 拿不到旧块尺寸，扩容时按新尺寸 memcpy 会越过旧块末尾读（未定义行为）
 * ⇒ realloc 槽 fail-closed 返回 NULL。pvPortMalloc/vPortFree（heap_1~5）
 * 没有「回查旧块尺寸」的公开接口，本槽内无法安全实现 realloc；所有调用
 * 方（XContainer_realloc / XRealloc_* / 分发层）均有 NULL 分支，按「扩容
 * 失败」处理而不是越界读。需要 realloc 的 FreeRTOS 固件请经
 * XMemory_setMethod 换装自带尺寸记账的后端（参照 Drive/STM32/
 * ShenzhouF407/app/board_mem.c 的 board_sys_realloc：heap_4 块头回查旧
 * 可用尺寸后 malloc+按旧尺寸拷贝+free）。 */
static void* __attribute__((unused)) xmemory_realloc_slot(void* ptr, size_t size)
{
	(void)ptr;
	(void)size;
	return NULL;
}
static void* __attribute__((unused)) xmemory_calloc_slot(size_t count, size_t size)
{
	return XMemory_calloc_isMalloc(count, size, XMEMORY_TYPE_SYSTEM);
}
/* FreeRTOS：系统槽 = RTOS 堆（pvPortMalloc/vPortFree，heap_1~5 五选一提供实现） */
#define XMEMORY_SLOT_SYSTEM { pvPortMalloc,vPortFree,xmemory_realloc_slot,xmemory_calloc_slot }
#else//裸机环境
#if XMEMORY_VARIABLEPOOL_ON
/* 裸机：无 RTOS 堆，系统槽默认接入全局可变池（.bss 静态 arena，零堆依赖），
 * XMalloc_System/XNew 等既有调用开箱即用；仍可经 XMemory_setMethod 换装
 * 自定义后端。 */
#define XMEMORY_SLOT_SYSTEM {XVariablePool_global_malloc,XVariablePool_global_free,XVariablePool_global_realloc,XVariablePool_global_calloc}
#else
/* 裸机且可变池被裁：系统级分配不可用，固件需经 XMemory_setMethod 接入
 * 自定义后端（按槽位类型选择）。 */
#define XMEMORY_SLOT_SYSTEM { NULL,NULL,xmemory_realloc_slot,xmemory_calloc_slot }
#endif
#endif

/* MULTIPOOL 槽位：XMultiPool → 裁剪时回落全局可变池 → 再回落系统槽 */
#if XMEMORY_MULTIPOOL_ON
#define XMEMORY_SLOT_MULTIPOOL {XMultiPool_global_malloc,XMultiPool_global_free,XMultiPool_global_realloc,XMultiPool_global_calloc}
#elif XMEMORY_VARIABLEPOOL_ON
#define XMEMORY_SLOT_MULTIPOOL {XVariablePool_global_malloc,XVariablePool_global_free,XVariablePool_global_realloc,XVariablePool_global_calloc}
#else
#define XMEMORY_SLOT_MULTIPOOL XMEMORY_SLOT_SYSTEM
#endif

/* VARIABLEPOOL 槽位：全局 TLSF 池 → 裁剪时回落系统槽 */
#if XMEMORY_VARIABLEPOOL_ON
#define XMEMORY_SLOT_VARIABLEPOOL {XVariablePool_global_malloc,XVariablePool_global_free,XVariablePool_global_realloc,XVariablePool_global_calloc}
#else
#define XMEMORY_SLOT_VARIABLEPOOL XMEMORY_SLOT_SYSTEM
#endif

/* HYBRID 槽位：混合分派 → 裁剪时回落系统槽 */
#if XMEMORY_HYBRID_ON
#define XMEMORY_SLOT_HYBRID {hybrid_malloc,hybrid_free,hybrid_realloc,hybrid_calloc}
#else
#define XMEMORY_SLOT_HYBRID XMEMORY_SLOT_SYSTEM
#endif

/* ============================================================================
 * 分配尺寸直方图（XM_HISTO_ON，默认 0 = 不编译，零开销）
 * ============================================================================
 * 分档按多级池的块尺寸走（32/64/128/256/512/1024/+），溢出并入 "big" 桶。
 * 只统计「申请次数」与「申请字节数」，不做 per-pointer 记账，因此不需要与
 * free 侧对称，也就不干扰 XMemory 自身的账本。 */
#ifndef XM_HISTO_ON
#define XM_HISTO_ON 0
#endif

#if XM_HISTO_ON
/* 末位桶 = >1024B */
#define XMEMORY_HISTO_BINS 6
static unsigned long xmemory_histo_count[XMEMORY_HISTO_BINS];
static unsigned long xmemory_histo_bytes[XMEMORY_HISTO_BINS];
static unsigned long xmemory_histo_fail[XMEMORY_HISTO_BINS];
static size_t xmemory_histo_big = (size_t)-1;
static unsigned long xmemory_histo_big_count;
static unsigned long xmemory_histo_big_fail;

/* 求档（溢出并入 XMEMORY_HISTO_BINS 这个「末位桶」下标）。成功与失败记账
 * 共用同一函数，故失败必然落在与成功相同的档。 */
static unsigned xmemory_histogram_bin(size_t size)
{
	unsigned b = 0;
	size_t cap = 32;
	while (cap < size && b + 1 < XMEMORY_HISTO_BINS) { cap <<= 1; ++b; }
	return (cap < size) ? XMEMORY_HISTO_BINS : b;
}

static void xmemory_histogram_bump(size_t size)
{
	unsigned b = xmemory_histogram_bin(size);
	if (b >= XMEMORY_HISTO_BINS) { xmemory_histo_big_count++; xmemory_histo_big += size; return; }
	xmemory_histo_count[b]++;
	xmemory_histo_bytes[b] += size;
}

/* 分配失败计数。XMultiPool_malloc 找不到档位或档位耗尽时直接 return NULL
 * 且【不回退】可变池（XMultiPool.c:145-159），可变池 arena 用尽时同理。
 * 不打这个计数就分不清「GUI 逐拍重绘失败」是池被打空还是别的原因。 */
static void xmemory_histogram_bump_fail(size_t size)
{
	unsigned b = xmemory_histogram_bin(size);
	if (b >= XMEMORY_HISTO_BINS) { xmemory_histo_big_fail++; return; }
	xmemory_histo_fail[b]++;
}

/* 释放侧直方图（2026-10-19 泄漏定位）：free 路径拿不到原始 size，但
 * XMultiPool/XVariablePool 都能回查块的实际大小，于是
 * 「申请数 - 释放数」按尺寸档相减 = 每个尺寸档的净泄漏。
 * 只有 XM_HISTO_ON 打开时才有额外开销。 */
static unsigned long xmemory_histo_free_count[XMEMORY_HISTO_BINS];
static unsigned long xmemory_histo_free_bytes[XMEMORY_HISTO_BINS];
static unsigned long xmemory_histo_big_free_count;

static void xmemory_histogram_bump_free(size_t size)
{
	unsigned b = xmemory_histogram_bin(size);
	if (b >= XMEMORY_HISTO_BINS) { xmemory_histo_big_free_count++; return; }
	xmemory_histo_free_count[b]++;
	xmemory_histo_free_bytes[b] += size;
}

bool XMemory_histogram(unsigned int bin, unsigned long* outCount, unsigned long* outBytes)
{
	if (outCount) *outCount = 0;
	if (outBytes) *outBytes = 0;
	if (bin >= XMEMORY_HISTO_BINS) return false;
	if (outCount) *outCount = xmemory_histo_count[bin];
	if (outBytes) *outBytes = xmemory_histo_bytes[bin];
	return xmemory_histo_count[bin] != 0;
}

unsigned long XMemory_histogram_fail(unsigned int bin)
{
	if (bin >= XMEMORY_HISTO_BINS) return xmemory_histo_big_fail;
	return xmemory_histo_fail[bin];
}

bool XMemory_histogram_big(unsigned long* outCount, unsigned long* outBytes)
{
	if (outCount) *outCount = 0;
	if (outBytes) *outBytes = 0;
	if (outCount) *outCount = xmemory_histo_big_count;
	if (outBytes) *outBytes = (unsigned long)xmemory_histo_big;
	return xmemory_histo_big_count != 0;
}

bool XMemory_histogram_free(unsigned int bin, unsigned long* outCount, unsigned long* outBytes)
{
	if (outCount) *outCount = 0;
	if (outBytes) *outBytes = 0;
	if (bin >= XMEMORY_HISTO_BINS) return false;
	if (outCount) *outCount = xmemory_histo_free_count[bin];
	if (outBytes) *outBytes = xmemory_histo_free_bytes[bin];
	return xmemory_histo_free_count[bin] != 0;
}
#else /* XM_HISTO_ON == 0 */

bool XMemory_histogram(unsigned int bin, unsigned long* outCount, unsigned long* outBytes)
{
	(void)bin;
	if (outCount) *outCount = 0;
	if (outBytes) *outBytes = 0;
	return false;
}

unsigned long XMemory_histogram_fail(unsigned int bin)
{
	(void)bin;
	return 0;
}

bool XMemory_histogram_big(unsigned long* outCount, unsigned long* outBytes)
{
	if (outCount) *outCount = 0;
	if (outBytes) *outBytes = 0;
	return false;
}

bool XMemory_histogram_free(unsigned int bin, unsigned long* outCount, unsigned long* outBytes)
{
	(void)bin;
	if (outCount) *outCount = 0;
	if (outBytes) *outBytes = 0;
	return false;
}
#endif /* XM_HISTO_ON */

static XMemory global_Memory[] = {
	XMEMORY_SLOT_SYSTEM,         /* [0] XMEMORY_TYPE_SYSTEM      */
	XMEMORY_SLOT_MULTIPOOL,      /* [1] XMEMORY_TYPE_MULTIPOOL   */
	XMEMORY_SLOT_HYBRID,         /* [2] XMEMORY_TYPE_HYBRID      */
	XMEMORY_SLOT_VARIABLEPOOL    /* [3] XMEMORY_TYPE_VARIABLEPOOL */
};

/* 记账/清账已内嵌于槽位表函数本体（上方 xmemory_system_* 系列）——
 * 封装层保持纯直通：若此处再挂钩子，与表函数内嵌账本叠加即双重记账/
 * 双重清账（账本只能挂在一层）。 */
void* XMemory_malloc(size_t size, XMemoryType type)
{
#if XM_HISTO_ON
	/* 一次性尺寸直方图（默认 0 不编译）：分发层是全部 XMalloc_* 槽位的
	 * 唯一收口，挂在这一层即可覆盖框架对象、lwip 与裸 malloc 的所有申请。
	 * 固件侧用 XMemory_histogram_dump() 在启动后打一次，用真实分布回头调
	 * XMP_GLOBAL_C32/C64/C128 的块数。 */
	xmemory_histogram_bump(size);
#endif
	{
		/* 槽位可能为空：裸机且可变池也被裁、未经 XMemory_setMethod 接入自定义
		 * 后端时系统槽无堆可用（槽位表注释所述的唯一例外）。判空返回 NULL，
		 * 让调用方走自己的兜底，而不是空函数指针跳转。 */
		MallocMethod method = global_Memory[type].malloc;
		void* p = method ? method(size) : NULL;
#if XM_HISTO_ON
		if (!p)
			xmemory_histogram_bump_fail(size);
#endif
		return p;
	}
}
void* XMemory_realloc(void* ptr, size_t size, XMemoryType type)
{
	ReallocMethod method = global_Memory[type].realloc;
	return method ? method(ptr, size) : NULL;
}

void* XMemory_calloc(size_t count, size_t size, XMemoryType type)
{
	CallocMethod method = global_Memory[type].calloc;
	return method ? method(count, size) : NULL;
}

void XMemory_free(void* ptr, XMemoryType type)
{
	FreeMethod method = global_Memory[type].free;
	if (method) {
		method(ptr);
	}
}
void* XMalloc_System(size_t size)
{
	return XMemory_malloc(size, XMEMORY_TYPE_SYSTEM);
}
void* XMalloc_MultiPool(size_t size)
{
	return XMemory_malloc(size, XMEMORY_TYPE_MULTIPOOL);
}
void* XMalloc_Hybrid(size_t size)
{
	return XMemory_malloc(size, XMEMORY_TYPE_HYBRID);
}
void* XMalloc_VariablePool(size_t size)
{
	return XMemory_malloc(size, XMEMORY_TYPE_VARIABLEPOOL);
}
void* XAlignedMalloc_System(size_t size, size_t alignment)
{
	if (alignment < sizeof(void*))
		alignment = sizeof(void*);
	if ((alignment & (alignment - 1)) != 0)
		return NULL;

	size_t overhead = alignment - 1 + sizeof(void*);
	if (size > SIZE_MAX - overhead)
		return NULL;

	void* allocation = XMalloc_System(size + overhead);
	if (!allocation)
		return NULL;

	uintptr_t address = (uintptr_t)allocation + sizeof(void*);
	uintptr_t aligned = (address + alignment - 1) & ~(uintptr_t)(alignment - 1);
	((void**)aligned)[-1] = allocation;
	return (void*)aligned;
}
void XAlignedFree_System(void* ptr)
{
	if (ptr)
		XFree_System(((void**)ptr)[-1]);
}
void XFree_System(void* ptr)
{
	XFree(ptr, XMEMORY_TYPE_SYSTEM);
}
void XFree_MultiPool(void* ptr)
{
	XFree(ptr, XMEMORY_TYPE_MULTIPOOL);
}
void XFree_Hybrid(void* ptr)
{
	XFree(ptr, XMEMORY_TYPE_HYBRID);
}
void XFree_VariablePool(void* ptr)
{
	XFree(ptr, XMEMORY_TYPE_VARIABLEPOOL);
}
void* XRealloc_System(void* ptr, size_t size)
{
	return XMemory_realloc(ptr, size, XMEMORY_TYPE_SYSTEM);
}
void* XRealloc_MultiPool(void* ptr, size_t size)
{
	return XMemory_realloc(ptr, size, XMEMORY_TYPE_MULTIPOOL);
}
void* XRealloc_Hybrid(void* ptr, size_t size)
{
	return XMemory_realloc(ptr, size, XMEMORY_TYPE_HYBRID);
}
void* XRealloc_VariablePool(void* ptr, size_t size)
{
	return XMemory_realloc(ptr, size, XMEMORY_TYPE_VARIABLEPOOL);
}
void* XCalloc_System(size_t count, size_t size)
{
	return XMemory_calloc(count, size, XMEMORY_TYPE_SYSTEM);
}
void* XCalloc_MultiPool(size_t count, size_t size)
{
	return XMemory_calloc(count, size, XMEMORY_TYPE_MULTIPOOL);
}
void* XCalloc_Hybrid(size_t count, size_t size)
{
	return  XMemory_calloc(count, size, XMEMORY_TYPE_HYBRID);
}
void* XCalloc_VariablePool(size_t count, size_t size)
{
	return  XMemory_calloc(count, size, XMEMORY_TYPE_VARIABLEPOOL);
}
void XMemory_setMethod(const XMemory* method, XMemoryType type)
{
	if(method)
		global_Memory[type] = *method;
}
XMemory* XMemory_method(XMemoryType type)
{
	return global_Memory+(int)type ;
}
void XMemory_setMallocMethod(MallocMethod method, XMemoryType type)
{
	global_Memory[type].malloc = method;
}
void XMemory_setReallocMethod(ReallocMethod method, XMemoryType type)
{
	global_Memory[type].realloc = method;
}
void XMemory_setCallocMethod(CallocMethod method, XMemoryType type)
{
	global_Memory[type].calloc = method;
}

void XMemory_setFreeMethod(FreeMethod method, XMemoryType type)
{
	global_Memory[type].free = method;
}


bool XMemory_realloc_isNULL(XMemoryType type)
{
	return global_Memory[type].realloc==NULL;
}

bool XMemory_read_data(const uint8_t* src, XByteOrder readOrder, uint8_t* out, size_t size)
{
	// 参数合法性检查：输入/输出指针为空或数据长度为0时返回失败
	if (src == NULL || out == NULL || size == 0)
		return false;

	// 根据当前系统字节序和输入数据字节序判断是否需要转换
#if IS_BIG_ENDIAN  // 当前系统是大端字节序
	// 若输入数据是小端字节序，则需要转换（大端 <-> 小端）
	if (readOrder == XBYTE_ORDER_LITTLE_ENDIAN)
#else  // 当前系统是小端字节序（默认分支）
	// 若输入数据是大端字节序，则需要转换（小端 <-> 大端）
	if (readOrder == XBYTE_ORDER_BIG_ENDIAN)
#endif
	{
		// 字节序转换：反转字节顺序（低地址字节与高地址字节互换）
		// 例：输入 [0x12, 0x34, 0x56]（3字节）-> 输出 [0x56, 0x34, 0x12]
		for (size_t i = 0; i < size; i++)
		{
			out[i] = src[size - 1 - i];  // 第i个位置存储原数据的倒数第i个字节
		}
	}
	else
	{
		// 无需转换：输入数据字节序与当前系统一致，直接拷贝
		memcpy(out, src, size);
	}

	return true;
}

bool XMemory_write_data(uint8_t* write, XByteOrder writeOrder, const uint8_t* in, size_t size)
{
	// 参数合法性检查：输入/输出指针为空或数据长度为0时返回失败
	if (write == NULL || in == NULL || size == 0)
		return false;

	// 根据当前系统字节序和输入数据字节序判断是否需要转换
#if IS_BIG_ENDIAN  // 当前系统是大端字节序
	// 若输入数据是小端字节序，则需要转换（大端 <-> 小端）
	if (readOrder == XBYTE_ORDER_LITTLE_ENDIAN)
#else  // 当前系统是小端字节序（默认分支）
	// 若输入数据是大端字节序，则需要转换（小端 <-> 大端）
	if (writeOrder == XBYTE_ORDER_BIG_ENDIAN)
#endif
	{
		// 字节序转换：反转字节顺序（低地址字节与高地址字节互换）
		// 例：输入 [0x12, 0x34, 0x56]（3字节）-> 输出 [0x56, 0x34, 0x12]
		for (size_t i = 0; i < size; i++)
		{
			write[size - 1 - i]=in[i];  // 第i个位置存储原数据的倒数第i个字节
		}
	}
	else
	{
		// 无需转换：输入数据字节序与当前系统一致，直接拷贝
		memcpy(write,in, size);
	}

	return true;
}
void* XMemcpy(void* dest, const void* src, size_t n)
{
	return memcpy(dest, src, n);
}
void* XMemset(void* dest, int value, size_t n)
{
	return memset(dest, value, n);
}

void* XMemmove(void* dest, const void* src, size_t n)
{
	return memmove(dest, src, n);
}

int XMemcmp(const void* lhs, const void* rhs, size_t n)
{
	return memcmp(lhs, rhs, n);
}

void* XMemory_realloc_isMalloc(void* ptr, size_t size, XMemoryType type)
{
	/* [2026-12-08 FIX-REALLOC] isMalloc 族拿不到旧块尺寸（这正是它与真
	 * realloc 的区别），不可能安全实现「已有块的重分配」：旧实现在此
	 * XMalloc(新尺寸) 后按**新尺寸** memcpy(newPtr, ptr, size) —— 扩容时
	 * size > 旧块尺寸 ⇒ 越过旧块末尾读（未定义行为；碰巧能跑只是因为
	 * malloc 块通常有余量）。收缩方向虽然读 newSize 字节不越界，但本函数
	 * 无从得知 size 与旧尺寸的大小关系 ⇒ 对「已有块的重分配」一律
	 * fail-closed 返回 NULL，原块保持有效（与 libc realloc 失败同语义），
	 * 调用方按分配失败分支处理，不得当作已扩容继续使用。
	 * 仅保留两条不涉及旧块数据、语义明确的安全分支（与 libc realloc 同
	 * 口径）：ptr == NULL 等价 malloc（无旧块，不存在越界读）；size == 0
	 * 等价 free 并返回 NULL。
	 * 需要真正的扩容语义：走 XMemory_realloc 槽位（桌面 libc realloc 带
	 * 16 字节请求尺寸头可回查旧尺寸 / 池分配器自记块尺寸 / 板级包装），或
	 * 在调用点用 malloc + memcpy(旧尺寸) + free（既有做法见
	 * Src/XGui/Widget/XItemEditorFactory.c 的 xievp_ensureCapacity）。
	 * Qt 依据：Qt 容器增长从不「按新尺寸 memcpy 旧块」——QByteArray::
	 * reallocData / QVector 扩容走 QArrayData::reallocateUnaligned
	 * （qtbase src/corelib/tools/qarraydata.cpp），由分配器的 realloc
	 * 保留旧块并以 QArrayData 头中的 alloc（旧容量）回查尺寸；本函数没有
	 * 这条信息，Qt 侧亦无「无旧尺寸的搬迁式 realloc」对应用法。 */
	if (ptr == NULL)
		return XMalloc(size, type);
	if (size == 0)
	{
		XFree(ptr, type);
		return NULL;
	}
	return NULL;
}

void* XMemory_calloc_isMalloc(size_t count, size_t size, XMemoryType type)
{
	void* ptr = XMalloc(count*size, type);
	if (ptr)
		memset(ptr,0,count*size);
	return ptr;
}

#if XMEMORY_HYBRID_ON
static void* hybrid_malloc(size_t size) {
#if XMEMORY_MULTIPOOL_ON
	if (size <= XMEMORY_HYBRID_THRESHOLD) {
		void* ptr = XMemory_malloc(size, XMEMORY_TYPE_MULTIPOOL);
		// 快路径没命中（档位缺失或该档耗尽）时回退变量池：池化本该是加速，
		// 不能因为池满就让分配硬失败（嵌入式小内存平台上这一条能直接掐死应用链）
		if (ptr != NULL) {
			return ptr;
		}
	}
#endif
	return XMalloc_System(size);
}

static void hybrid_free(void* ptr)
{
	if (ptr == NULL) return;

#if XMEMORY_MULTIPOOL_ON
	// 利用 XMultiPool_is_from_pool 来判断指针来源
	// 注意: 这里传入了全局池实例
	if (XMultiPool_is_from_pool(XMultiPool_global(), ptr)) {
#if XM_HISTO_ON
		/* 释放侧直方图：回查块大小以定位净泄漏的尺寸档 */
		xmemory_histogram_bump_free(XMultiPool_getMaxUserSize(XMultiPool_global(), ptr));
#endif
		XFree_MultiPool(ptr);
		return;
	}
#endif
#if XMEMORY_VARIABLEPOOL_ON
	// MULTIPOOL 槽位被裁时小块可能来自全局可变池；不触发惰性创建——
	// 池未初始化则不可能是其块
	if (XVariablePool_global_isInited() &&
	    XVariablePool_is_from_pool(XVariablePool_global(), ptr)) {
#if XM_HISTO_ON
		xmemory_histogram_bump_free(XVariablePool_getMaxUserSize(XVariablePool_global(), ptr));
#endif
		XFree_VariablePool(ptr);
		return;
	}
#endif
	XFree_System(ptr);
}

static void* hybrid_realloc(void* ptr, size_t size)
{
	if (ptr == NULL) {
		return hybrid_malloc(size);
	}
	if (size == 0) {
		hybrid_free(ptr);
		return NULL;
	}

#if XMEMORY_MULTIPOOL_ON
	{
		XMultiPool* global_pool = XMultiPool_global();
		if (XMultiPool_is_from_pool(global_pool, ptr)) {
			if (size <= XMEMORY_HYBRID_THRESHOLD) {
				// 原块和新块都适合 XMultiPool
				void* new_ptr = XMultiPool_global_realloc(ptr, size);
				if (new_ptr != NULL) {
					return new_ptr;
				}
				// 池内 realloc 失败（耗尽）→ 回退变量池并搬运，原块释放
				size_t old_user_size = XMultiPool_getMaxUserSize(global_pool, ptr);
				new_ptr = XMalloc_System(size);
				if (new_ptr != NULL) {
					memcpy(new_ptr, ptr, (old_user_size < size) ? old_user_size : size);
					XFree_MultiPool(ptr);
				}
				return new_ptr;
			}
			else {
				// 原块来自 XMultiPool，但新块太大，需要迁移到系统堆
				void* new_ptr = XMalloc_System(size);
				if (new_ptr != NULL) {
					// 使用公开 API XMultiPool_getMaxUserSize 回查原块可用大小
					size_t old_user_size = XMultiPool_getMaxUserSize(global_pool, ptr);
					memcpy(new_ptr, ptr, (old_user_size < size) ? old_user_size : size);
					XFree_MultiPool(ptr);
				}
				return new_ptr;
			}
		}
	}
#endif
#if XMEMORY_VARIABLEPOOL_ON
	{
		// 原块可能来自全局可变池（MULTIPOOL 槽位回落或 VARIABLEPOOL 直配）
		XVariablePool* global_pool = XVariablePool_global_isInited() ? XVariablePool_global() : NULL;
		if (global_pool && XVariablePool_is_from_pool(global_pool, ptr)) {
			if (size <= XMEMORY_HYBRID_THRESHOLD) {
				// 原块和新块都留在可变池
				void* new_ptr = XVariablePool_global_realloc(ptr, size);
				if (new_ptr != NULL) {
					return new_ptr;
				}
				// 可变池 realloc 失败 → 回退系统堆并搬运，原块释放
				size_t old_user_size = XVariablePool_getMaxUserSize(global_pool, ptr);
				new_ptr = XMalloc_System(size);
				if (new_ptr != NULL) {
					memcpy(new_ptr, ptr, (old_user_size < size) ? old_user_size : size);
					XFree_VariablePool(ptr);
				}
				return new_ptr;
			}
			else {
				// 原块来自可变池，但新块太大，需要迁移到系统堆
				void* new_ptr = XMalloc_System(size);
				if (new_ptr != NULL) {
					size_t old_user_size = XVariablePool_getMaxUserSize(global_pool, ptr);
					memcpy(new_ptr, ptr, (old_user_size < size) ? old_user_size : size);
					XFree_VariablePool(ptr);
				}
				return new_ptr;
			}
		}
	}
#endif
	{
		// 原块来自系统堆
		if (size <= XMEMORY_HYBRID_THRESHOLD) {
			// 分配一个池块并复制数据
			void* new_ptr = XMemory_malloc(size, XMEMORY_TYPE_MULTIPOOL);
			if (new_ptr != NULL) {
				// 对于系统堆的指针，无法知道确切大小，这是一个已知限制。
				memcpy(new_ptr, ptr, size);
				XFree_System(ptr);
				return new_ptr;
			}
			// 池不可用 → 留在系统堆 realloc，不能丢原块后返回 NULL
			return XRealloc_System(ptr, size);
		}
		else {
			// 原块和新块都适合系统堆
			return XRealloc_System(ptr, size);
		}
	}
}

static void* hybrid_calloc(size_t count, size_t size) {
	if (count == 0 || size == 0) return NULL;
	if (count > SIZE_MAX / size) return NULL; // 防止溢出

	size_t total_size = count * size;
#if XMEMORY_MULTIPOOL_ON
	if (total_size <= XMEMORY_HYBRID_THRESHOLD) {
		void* ptr = XMemory_calloc(count, size, XMEMORY_TYPE_MULTIPOOL);
		if (ptr != NULL) {
			return ptr;
		}
		// 同 hybrid_malloc：池不可用时走慢路径，而不是返回 NULL
	}
#endif
	return XCalloc_System(count, size);
}
#endif /* XMEMORY_HYBRID_ON */
