#include "XMultiPool.h"
#include "XMemory.h"
#include "XMemory_config.h"
#include "XMutex.h"
#include <string.h>

#if XMEMORY_MULTIPOOL_ON

/* ============================================================================
 * 内部常量
 * ============================================================================ */

typedef size_t pool_index_t;
#define POOL_INDEX_SIZE sizeof(pool_index_t)

#ifndef XMULTIPOOL_DEFAULT_CAPACITY
#define XMULTIPOOL_DEFAULT_CAPACITY 16
#endif

/* ============================================================================
 * 内部辅助函数（从 user ptr 读/写 pool_index）
 * ============================================================================ */

static inline size_t calculate_required_subpool_size(size_t user_request_size) {
    return XFIXEDPOOL_ALIGN_UP(user_request_size + POOL_INDEX_SIZE, sizeof(void*));
}

static void* get_final_user_ptr(void* raw_block) {
    return (char*)raw_block + POOL_INDEX_SIZE;
}

static void* get_raw_block_for_fixed_pool(void* user_ptr) {
    return (char*)user_ptr - POOL_INDEX_SIZE;
}

static pool_index_t read_pool_index(void* user_ptr) {
    return *(pool_index_t*)((char*)user_ptr - POOL_INDEX_SIZE);
}

static void write_pool_index(void* raw_block, pool_index_t index) {
    *(pool_index_t*)raw_block = index;
}

/* ============================================================================
 * 手动数组操作辅助（替代 XVector）
 * ============================================================================ */

static bool ensure_capacity(XMultiPool* mp, size_t needed) {
    if (mp->sub_pool_capacity >= needed) return true;
    /* 仅堆模式可扩展 */
    if (mp->owns_memory) {
        size_t new_cap = mp->sub_pool_capacity ? mp->sub_pool_capacity * 2 : XMULTIPOOL_DEFAULT_CAPACITY;
        if (new_cap < needed) new_cap = needed;
        XFixedPool** new_arr = (XFixedPool**)XMalloc_System(new_cap * sizeof(XFixedPool*));
        if (!new_arr) return false;
        if (mp->sub_pools) {
            XMemcpy(new_arr, mp->sub_pools, mp->sub_pool_count * sizeof(XFixedPool*));
            XFree_System(mp->sub_pools);
        }
        mp->sub_pools = new_arr;
        mp->sub_pool_capacity = new_cap;
        return true;
    }
    return false;
}

static bool array_insert(XMultiPool* mp, size_t pos, XFixedPool* pool) {
    size_t n = mp->sub_pool_count;
    if (n >= mp->sub_pool_capacity) return false;
    XMemmove(&mp->sub_pools[pos + 1], &mp->sub_pools[pos], (n - pos) * sizeof(XFixedPool*));
    mp->sub_pools[pos] = pool;
    mp->sub_pool_count++;
    return true;
}

static bool array_push_back(XMultiPool* mp, XFixedPool* pool) {
    return array_insert(mp, mp->sub_pool_count, pool);
}

/* ============================================================================
 * 二分查找（手动实现，替代 XVector 版本）
 * ============================================================================ */

static size_t find_insert_position(XMultiPool* mp, size_t new_user_block_size) {
    size_t left = 0, right = mp->sub_pool_count;
    while (left < right) {
        size_t mid = left + (right - left) / 2;
        if (mp->sub_pools[mid]->user_block_size < new_user_block_size)
            left = mid + 1;
        else
            right = mid;
    }
    return left;
}

static int32_t find_suitable_pool_index(XMultiPool* mp, size_t size) {
    if (mp->sub_pool_count == 0) return -1;
    size_t left = 0, right = mp->sub_pool_count;
    while (left < right) {
        size_t mid = left + (right - left) / 2;
        if (mp->sub_pools[mid]->user_block_size < size)
            left = mid + 1;
        else
            right = mid;
    }
    return (left < mp->sub_pool_count) ? (int32_t)left : -1;
}

static int32_t compute_pool_index(size_t required_size, size_t initial_size, size_t growth_multiplier) {
    if (required_size <= initial_size) return 0;
    size_t current = initial_size;
    int32_t index = 0;
    while (current < required_size) {
        if (current > SIZE_MAX / growth_multiplier) { index++; break; }
        current *= growth_multiplier;
        index++;
    }
    return index;
}

/* ============================================================================
 * 核心 API 实现
 * ============================================================================ */

bool XMultiPool_enable_power_of_two_mode(XMultiPool* mp, size_t initial_size, size_t multiplier) {
    if (!mp || initial_size == 0 || multiplier <= 1) return false;
    if (mp->sub_pool_count > 0) return false;
    mp->is_power_of_two_mode = true;
    mp->initial_size = initial_size;
    mp->next_expected_size = initial_size;
    mp->growth_multiplier = multiplier;
    return true;
}

size_t XMultiPool_getMaxUserSize(XMultiPool* mp, void* ptr) {
    if (!ptr) return 0;
    if (!mp) { mp = XMultiPool_global(); if (!mp) return 0; }
    if (!XMultiPool_is_from_pool(mp, ptr)) return 0;
    pool_index_t idx = read_pool_index(ptr);
    if (idx >= mp->sub_pool_count) return 0;
    return mp->sub_pools[idx]->user_block_size - POOL_INDEX_SIZE;
}

void* XMultiPool_malloc(XMultiPool* mp, size_t size) {
    if (!mp || size == 0) return NULL;
    size_t required_size = calculate_required_subpool_size(size);
    int32_t start_idx;
    if (mp->is_power_of_two_mode)
        start_idx = compute_pool_index(required_size, mp->initial_size, mp->growth_multiplier);
    else
        start_idx = find_suitable_pool_index(mp, required_size);
    if (start_idx < 0 || (size_t)start_idx >= mp->sub_pool_count) return NULL;

    for (size_t i = (size_t)start_idx; i < mp->sub_pool_count; ++i) {
        XFixedPool* pool = mp->sub_pools[i];
        if (pool->user_block_size < required_size) continue;
        void* raw = XFixedPool_malloc(pool);
        if (raw) {
            write_pool_index(raw, (pool_index_t)i);
            void* user = get_final_user_ptr(raw);
            size_t alloc_sz = pool->user_block_size - POOL_INDEX_SIZE;
            XAtomic_fetch_sub_size_t(&mp->free_user_size, alloc_sz, XAtomic_MemoryOrder_Release);
            return user;
        }
    }
    XERROR_PRINTF("XMultiPool,所有池子都耗尽了,当前请求块大小:%d\n", size);
    return NULL;
}

void* XMultiPool_calloc(XMultiPool* mp, size_t count, size_t size) {
    if (!mp) return NULL;
    if (count == 0 || size == 0) return NULL;
    if (count > SIZE_MAX / size) return NULL;
    size_t total = count * size;
    void* ptr = XMultiPool_malloc(mp, total);
    if (ptr) XMemset(ptr, 0, total);
    return ptr;
}

void* XMultiPool_realloc(XMultiPool* mp, void* ptr, size_t new_size) {
    if (!mp) return NULL;
    if (new_size == 0) { XMultiPool_free(mp, ptr); return NULL; }
    if (!ptr) return XMultiPool_malloc(mp, new_size);
    if (!XMultiPool_is_from_pool(mp, ptr)) return NULL;

    pool_index_t idx = read_pool_index(ptr);
    size_t old_user_size = mp->sub_pools[idx]->user_block_size - POOL_INDEX_SIZE;
    if (new_size <= old_user_size) return ptr;

    void* new_ptr = XMultiPool_malloc(mp, new_size);
    if (!new_ptr) return NULL;
    XMemcpy(new_ptr, ptr, old_user_size);
    XMultiPool_free(mp, ptr);
    return new_ptr;
}

void XMultiPool_free(XMultiPool* mp, void* ptr) {
    if (!mp || !ptr) return;
    /* [2026-12-13 空闲记账根修] 先验证指针属于本池再读前缀索引——系统堆/
     * 外部指针没有 POOL_INDEX 前缀，直接读取会越界（ASan）；XFixedPool_free
     * 对「不属于池/越界/重复归还」fail-closed 返回 false，只有**真正归还**
     * 才累加 free_user_size。旧代码无论归还是否发生都记账 ⇒ 一次双重释放
     * 就把 free_user_size 记成大于 total_user_size ⇒ `mem` 命令误报
     * 「全局 XMultiPool 不可用」（2026-12-12/13 menu sweep 实测）。 */
    if (!XMultiPool_is_from_pool(mp, ptr)) return;
    pool_index_t idx = read_pool_index(ptr);
    if (idx >= mp->sub_pool_count) return;
    XFixedPool* pool = mp->sub_pools[idx];
    void* raw = get_raw_block_for_fixed_pool(ptr);
    if (!XFixedPool_free(pool, raw)) return;
    size_t freed_sz = pool->user_block_size - POOL_INDEX_SIZE;
    XAtomic_fetch_add_size_t(&mp->free_user_size, freed_sz, XAtomic_MemoryOrder_Release);
}

/* ============================================================================
 * 动态模式
 * ============================================================================ */

XMultiPool* XMultiPool_create(void) {
    XMultiPool* mp = (XMultiPool*)XMalloc_System(sizeof(XMultiPool));
    if (!mp) return NULL;
    XMemset(mp, 0, sizeof(XMultiPool));
    mp->sub_pools = (XFixedPool**)XMalloc_System(XMULTIPOOL_DEFAULT_CAPACITY * sizeof(XFixedPool*));
    if (!mp->sub_pools) { XFree_System(mp); return NULL; }
    mp->sub_pool_capacity = XMULTIPOOL_DEFAULT_CAPACITY;
    mp->owns_memory = true;
    XAtomic_init(mp->free_user_size, 0);
    return mp;
}

void XMultiPool_delete(XMultiPool* mp) {
    if (!mp) return;
    if (mp->owns_memory) {
        for (size_t i = 0; i < mp->sub_pool_count; ++i) {
            XFixedPool* p = mp->sub_pools[i];
            if (p) XFixedPool_delete(p);
        }
        if (mp->sub_pools) XFree_System(mp->sub_pools);
        XFree_System(mp);
    }
}

bool XMultiPool_add_pool(XMultiPool* mp, XFixedPool* sub_pool) {
    if (!mp || !sub_pool) return false;
    /* 堆模式自动扩容 */
    if (mp->owns_memory && !ensure_capacity(mp, mp->sub_pool_count + 1)) {
        /* 所有权已随调用转移（XMultiPool.h @param pool），注册失败的
           子池由属主就地释放，避免调用方失去指针后无人释放 */
        XFixedPool_delete(sub_pool);
        return false;
    }

    if (mp->is_power_of_two_mode) {
        if (sub_pool->user_block_size != mp->next_expected_size) {
            XFixedPool_delete(sub_pool);/* 同上：失败出口释放已接管的子池 */
            return false;
        }
        mp->next_expected_size *= mp->growth_multiplier;
        if (!array_push_back(mp, sub_pool)) {
            XFixedPool_delete(sub_pool);
            return false;
        }
    } else {
        size_t pos = find_insert_position(mp, sub_pool->user_block_size);
        if (!array_insert(mp, pos, sub_pool)) {
            XFixedPool_delete(sub_pool);
            return false;
        }
    }

    size_t pool_user_size = (sub_pool->user_block_size - POOL_INDEX_SIZE) * sub_pool->num_blocks;
    mp->total_user_size += pool_user_size;
    XAtomic_fetch_add_size_t(&mp->free_user_size, pool_user_size, XAtomic_MemoryOrder_Release);
    return true;
}

/* ============================================================================
 * 静态/栈模式
 * ============================================================================ */

bool XMultiPool_init(XMultiPool* mp) {
    if (!mp) return false;
    XMemset(mp, 0, sizeof(XMultiPool));
    mp->sub_pools = NULL;
    mp->sub_pool_capacity = 0;
    mp->owns_memory = false;
    XAtomic_init(mp->free_user_size, 0);
    return true;
}

void XMultiPool_deinit(XMultiPool* mp) {
    if (!mp || mp->owns_memory) return;
    /* add_pool 按契约接收了子池所有权（XMultiPool.h @param pool），
       静态模式 deinit 须兑现"清理对象拥有的动态资源"（XMultiPool.h
       @note）：经 XFixedPool_delete 释放堆上子池结构体，并按子池自身
       owns_memory 释放其 raw_memory；调用方提供的 sub_pools 数组存储
       仍由调用方负责，不在释放范围。 */
    for (size_t i = 0; i < mp->sub_pool_count; ++i) {
        XFixedPool* p = mp->sub_pools[i];
        if (p) XFixedPool_delete(p);
    }
    mp->sub_pool_count = 0;
}

bool XMultiPool_is_from_pool(const XMultiPool* mp, const void* ptr) {
    size_t i;
    const void* raw;
    if (!mp || !ptr) return false;
    /*
     * 不能先读取 ptr 前面的池索引：系统堆指针或外部指针并没有
     * XMultiPool 的前缀，直接读取会在 AddressSanitizer 下越界。
     * XMultiPool 用户指针前面还有一个池索引，先用整数地址计算出固定池
     * 用户指针，再由 XFixedPool_is_from_pool 检查地址范围和块边界。
     */
    raw = (const void*)((uintptr_t)ptr - POOL_INDEX_SIZE);
    for (i = 0; i < mp->sub_pool_count; ++i) {
        if (mp->sub_pools[i] && XFixedPool_is_from_pool(mp->sub_pools[i], raw))
            return true;
    }
    return false;
}

/* ============================================================================
 * 全局池（静态模式 + XFixedPool_create 子池）
 * ============================================================================ */

/* 全局池容量宏：默认 5（桌面原值）；平台档案可覆盖（ESP8266=8）。 */
#ifndef XMP_GLOBAL_SUB_POOL_CAPACITY
#define XMP_GLOBAL_SUB_POOL_CAPACITY 5
#endif

#ifdef XMP_GLOBAL_INIT_CUSTOM
/* 平台自实现装配模式：骨架容量经 XMP_GLOBAL_SUB_POOL_CAPACITY 参数化，
 * 档位由平台函数（XMP_GLOBAL_INIT_CUSTOM，签名 void fn(XMultiPool*)）
 * 经公共 API 装配。 */
XMULTIPOOL_STATIC_DEFINE(global_pool, XMP_GLOBAL_SUB_POOL_CAPACITY);
static bool global_pool_inited = false;

static void XMultiPool_initGlobal(void) {
    if (global_pool_inited) return;
    XMULTIPOOL_STATIC_INIT(global_pool, XMP_GLOBAL_SUB_POOL_CAPACITY);
    XMP_GLOBAL_INIT_CUSTOM(global_pool);
    global_pool_inited = true;
}
#else
XMULTIPOOL_STATIC_DEFINE(global_pool, XMP_GLOBAL_SUB_POOL_CAPACITY);
static bool global_pool_inited = false;

static void XMultiPool_initGlobal(void) {
    if (global_pool_inited) return;
    XMULTIPOOL_STATIC_INIT(global_pool, XMP_GLOBAL_SUB_POOL_CAPACITY);
    XMultiPool_enable_power_of_two_mode(global_pool,
                                        XMP_GLOBAL_INITIAL_SIZE,
                                        XMP_GLOBAL_GROWTH_MULTIPLIER);

    /* 全局池块数可配置（桌面默认 256/256/256；嵌入式经编译选项缩小，
     * 否则小容量 FreeRTOS 堆在首个 XCoreApplication 初始化即耗尽）。
     * add_pool 失败时子池已由其内部按所有权就地释放，此处检查返回值
     * 仅记录失败：档位/容量配置不匹配会使对应档位的分配返回 NULL。 */
    /* 块数为 0 = 该档位在本平台显式关闭（如 ESP8266 裁剪档 XMP_GLOBAL_C512=0，
     * 省下 8×~520B arena），不是错误：跳过建池即可，不要打失败日志。 */
    if (XMP_GLOBAL_C32  && !XMultiPool_add_pool(global_pool, XFixedPool_create(32,  XMP_GLOBAL_C32)))
        XERROR_PRINTF("XMultiPool,全局池32B档注册失败\n");
    if (XMP_GLOBAL_C64  && !XMultiPool_add_pool(global_pool, XFixedPool_create(64,  XMP_GLOBAL_C64)))
        XERROR_PRINTF("XMultiPool,全局池64B档注册失败\n");
    if (XMP_GLOBAL_C128 && !XMultiPool_add_pool(global_pool, XFixedPool_create(128, XMP_GLOBAL_C128)))
        XERROR_PRINTF("XMultiPool,全局池128B档注册失败\n");
    if (XMP_GLOBAL_C256 && !XMultiPool_add_pool(global_pool, XFixedPool_create(256, XMP_GLOBAL_C256)))
        XERROR_PRINTF("XMultiPool,全局池256B档注册失败\n");
    if (XMP_GLOBAL_C512 && !XMultiPool_add_pool(global_pool, XFixedPool_create(512, XMP_GLOBAL_C512)))
        XERROR_PRINTF("XMultiPool,全局池512B档注册失败\n");
    //XMultiPool_add_pool(global_pool, XFixedPool_create(1024, 32));
    //XMultiPool_add_pool(global_pool, XFixedPool_create(2048, 32));
    //XMultiPool_add_pool(global_pool, XFixedPool_create(4096, 16));
    //XMultiPool_add_pool(global_pool, XFixedPool_create(8192, 8));

    global_pool_inited = true;
}
#endif

XMultiPool* XMultiPool_global(void) {
    if (!global_pool_inited) XMultiPool_initGlobal();
    return global_pool;
}

bool XMultiPool_global_isInited(void) {
    return global_pool_inited;
}

void* XMultiPool_global_malloc(size_t size) {
    if (!global_pool_inited) XMultiPool_initGlobal();
    return XMultiPool_malloc(global_pool, size);
}

void* XMultiPool_global_calloc(size_t count, size_t size) {
    if (!global_pool_inited) XMultiPool_initGlobal();
    return XMultiPool_calloc(global_pool, count, size);
}

void* XMultiPool_global_realloc(void* ptr, size_t size) {
    if (!global_pool_inited) XMultiPool_initGlobal();
    return XMultiPool_realloc(global_pool, ptr, size);
}

void XMultiPool_global_free(void* ptr) {
    if (!global_pool_inited) return;
    XMultiPool_free(global_pool, ptr);
}

/* ============================================================================
 * 内存统计
 * ============================================================================ */

size_t XMultiPool_freeSize(XMultiPool* mp) {
    if (!mp) return 0;
    return XAtomic_load_size_t(&mp->free_user_size, XAtomic_MemoryOrder_Relaxed);
}

size_t XMultiPool_totalSize(XMultiPool* mp) {
    if (!mp) return 0;
    return mp->total_user_size;
}

size_t XMultiPool_subPoolCount(const XMultiPool* mp) {
    return mp ? mp->sub_pool_count : 0;
}

const XFixedPool* XMultiPool_subPoolAt(const XMultiPool* mp, size_t index) {
    if (!mp || index >= mp->sub_pool_count || !mp->sub_pools) return NULL;
    return mp->sub_pools[index];
}

#else /* XMEMORY_MULTIPOOL_ON == 0 */

/* 裁剪后的空编译单元，避免 ISO C 对空翻译单元的移植性疑虑 */
typedef int xmultipool_trimmed_unused_t;

#endif /* XMEMORY_MULTIPOOL_ON */
