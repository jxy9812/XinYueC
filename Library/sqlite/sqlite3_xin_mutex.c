/******************************************************************************
 * @file       sqlite3_xin_mutex.c
 * @brief      SQLite 互斥层统一桥接——SQLITE_MUTEX_APPDEF + XMutex。
 * @details    取代 mutex_unix（pthread）/mutex_w（Win32）两套平台自调
 *             API：全平台经 sqlite3_config(SQLITE_CONFIG_MUTEX) 安装
 *             本桥接，SQLite 的动态/静态互斥统一落在库内跨平台
 *             XMutex 上（桌面/裸机同一代码路径，裸机由 Drive/FreeRTOS
 *             的 XMutexFreeRTOS 后端承接）。
 *
 *             必须在 sqlite3_initialize() 之前调用 XSqliteMutex_install()
 *             ——见 sqlite3_xin_memory.c 的统一初始化链。
 *
 *             SQLITE_MUTEX_FAST     → XMutex_create(XLock_NonRecursive)
 *             SQLITE_MUTEX_RECURSIVE→ XMutex_create(XLock_Recursive)
 *             SQLITE_MUTEX_STATIC_* → xMutexInit 时一次性创建的静态实例
 *             xMutexHeld/xMutexNoitemHeld 恒返回 1（不提供持有断言；
 *             与多数精简移植口径一致，持有违规由 XMutex 自身的等待/
 *             递归语义兜底）。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "sqlite3.h"

#include "XMutex.h"
#include "XAtomic.h"
#include <string.h>

/* SQLITE_MUTEX_STATIC_MASTER..SQLITE_MUTEX_STATIC_APP3 = id 2..10。 */
#define XSQLITE_MUTEX_STATIC_FIRST 2
#define XSQLITE_MUTEX_STATIC_LAST  10
#define XSQLITE_MUTEX_STATIC_COUNT (XSQLITE_MUTEX_STATIC_LAST - XSQLITE_MUTEX_STATIC_FIRST + 1)

static XMutex* g_xsqlite_staticMutexes[XSQLITE_MUTEX_STATIC_COUNT];

/* xMutexInit 的幂等状态：0=未初始化 / 1=初始化中 / 2=已完成。
 * SQLite 契约（sqlite3.h:8284-8287）：xMutexInit 必须线程安全，且在同一
 * 进程内没有 xMutexEnd 间隔时**重复调用必须是 no-op**（"Second and
 * subsequent calls to xMutexInit() must be no-ops"）。内核的
 * sqlite3_initialize 存在文档化的**递归**调用（sqlite3.c:181768 的
 * sqlite3MutexInit 在 sqlite3_initialize 入口，而 initialize 会经
 * sqlite3OsInit → sqlite3_os_init → sqlite3_vfs_register 再递归回到
 * sqlite3_initialize，见 sqlite3.c:181780-181846 的递归说明），每次进入
 * 都会调 xMutexInit。旧实现无守卫 ⇒ 每次调用都重新分配 9 个静态 XMutex
 * 并覆盖 g_xsqlite_staticMutexes，前一套指针当场丢失 ⇒ ASan 报
 * 60 分配/3840B（2026-12-11 hsf-leak2 基线）。按契约做幂等后只建一套，
 * 由本文件静态数组引用（LSan 根可达，不再计为泄漏）。 */
static XAtomic_Int32 g_xsqlite_mutexInitState;

static int xsqlite_mutex_init(void)
{
    size_t index;
    int32_t state;
    /* 线程安全闸：胜出者负责建静态互斥，其余等待其落定（xMutexInit 不得
     * 用 SQLite 内存分配，故用自旋而非 XMutex——初始化只含 9 次系统分配，
     * 窗口极短；竞争失败回到循环重试，避免把一次竞争记成初始化失败）。 */
    for (;;) {
        state = XAtomic_load_int32(&g_xsqlite_mutexInitState,
                                   XAtomic_MemoryOrder_Acquire);
        if (state == 2)
            return SQLITE_OK;   /* 重复调用：no-op（契约要求） */
        if (state == 0) {
            int32_t expected = 0;
            if (XAtomic_compare_exchange_strong_int32(
                    &g_xsqlite_mutexInitState, &expected, 1,
                    XAtomic_MemoryOrder_AcqRel, XAtomic_MemoryOrder_Acquire))
                break;          /* 本线程负责初始化 */
            continue;           /* 竞争失败：重新判状态 */
        }
        /* state == 1：另一线程在初始化，自旋等它落定（2 或回退 0）。 */
        while ((state = XAtomic_load_int32(&g_xsqlite_mutexInitState,
                                           XAtomic_MemoryOrder_Acquire)) == 1)
            XAtomic_memory_barrier();
    }
    for (index = 0; index < XSQLITE_MUTEX_STATIC_COUNT; ++index) {
        g_xsqlite_staticMutexes[index] = XMutex_create(XLock_NonRecursive);
        if (!g_xsqlite_staticMutexes[index]) {
            /* 失败回滚已建实例并放开状态，下次 init 重试。 */
            while (index > 0) {
                --index;
                XMutex_delete(g_xsqlite_staticMutexes[index]);
                g_xsqlite_staticMutexes[index] = NULL;
            }
            XAtomic_store_int32(&g_xsqlite_mutexInitState, 0,
                                XAtomic_MemoryOrder_Release);
            return SQLITE_NOMEM;
        }
    }
    XAtomic_store_int32(&g_xsqlite_mutexInitState, 2,
                        XAtomic_MemoryOrder_Release);
    return SQLITE_OK;
}

static int xsqlite_mutex_end(void)
{
    size_t index;
    /* 契约（sqlite3.h:8270-8276）：xMutexEnd 恰好对应一次 xMutexInit 的资源
     * 释放；释放完必须把幂等状态放开，让后续 sqlite3_initialize 能重新建立。 */
    for (index = 0; index < XSQLITE_MUTEX_STATIC_COUNT; ++index) {
        if (g_xsqlite_staticMutexes[index]) {
            XMutex_delete(g_xsqlite_staticMutexes[index]);
            g_xsqlite_staticMutexes[index] = NULL;
        }
    }
    XAtomic_store_int32(&g_xsqlite_mutexInitState, 0,
                        XAtomic_MemoryOrder_Release);
    return SQLITE_OK;
}

static int xsqlite_mutex_isStatic(sqlite3_mutex* mutex)
{
    size_t index;
    for (index = 0; index < XSQLITE_MUTEX_STATIC_COUNT; ++index) {
        if ((sqlite3_mutex*) g_xsqlite_staticMutexes[index] == mutex) return 1;
    }
    return 0;
}

static sqlite3_mutex* xsqlite_mutex_alloc(int id)
{
    if (id <= SQLITE_MUTEX_RECURSIVE) {
        XMutex* mutex = XMutex_create(
            id == SQLITE_MUTEX_RECURSIVE ? XLock_Recursive : XLock_NonRecursive);
        return (sqlite3_mutex*) mutex;
    }
    /* 静态互斥：由 xMutexInit 预建；init 未跑（配置缺失）时返回 NULL，
     * sqlite3MutexInit 的调用方按 SQLITE_ERROR 处理。 */
    if (id <= XSQLITE_MUTEX_STATIC_LAST) {
        return (sqlite3_mutex*)
            g_xsqlite_staticMutexes[id - XSQLITE_MUTEX_STATIC_FIRST];
    }
    return NULL;
}

static void xsqlite_mutex_free(sqlite3_mutex* mutex)
{
    if (mutex && !xsqlite_mutex_isStatic(mutex)) {
        XMutex_delete((XMutex*) mutex);
    }
}

static void xsqlite_mutex_enter(sqlite3_mutex* mutex)
{
    if (mutex) XMutex_lock((XMutex*) mutex);
}

static int xsqlite_mutex_try(sqlite3_mutex* mutex)
{
    if (!mutex) return SQLITE_OK;
    return XMutex_tryLock((XMutex*) mutex) ? SQLITE_OK : SQLITE_BUSY;
}

static void xsqlite_mutex_leave(sqlite3_mutex* mutex)
{
    if (mutex) XMutex_unlock((XMutex*) mutex);
}

static int xsqlite_mutex_held(sqlite3_mutex* mutex)
{
    (void)mutex;
    return 1; /* 不做持有断言，见文件头说明。 */
}

static int xsqlite_mutex_noitem(sqlite3_mutex* mutex)
{
    (void)mutex;
    return 1;
}

int XSqliteMutex_install(void)
{
    static const sqlite3_mutex_methods methods = {
        xsqlite_mutex_init,
        xsqlite_mutex_end,
        xsqlite_mutex_alloc,
        xsqlite_mutex_free,
        xsqlite_mutex_enter,
        xsqlite_mutex_try,
        xsqlite_mutex_leave,
        xsqlite_mutex_held,
        xsqlite_mutex_noitem
    };
    int result = sqlite3_config(SQLITE_CONFIG_MUTEX, &methods);
    /* 重复安装（MISUSE）视为成功：幂等语义，与内存配置同口径。 */
    return (result == SQLITE_OK || result == SQLITE_MISUSE) ? SQLITE_OK
                                                            : result;
}
