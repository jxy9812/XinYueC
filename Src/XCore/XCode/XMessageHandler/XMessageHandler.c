/**
 * @file       XMessageHandler.c
 * @brief      框架级消息处理器安装设施实现（对标 Qt 6.8
 *             qInstallMessageHandler / qt_message_print）。
 * @details    全局处理器指针与 userData 成对存放在同一临界区（懒创建的互斥锁，
 *             与 XSignalSlot 全局连接锁同款写法），因此 install 与 notify
 *             并发时不会读到「新处理器 + 旧 userData」的错配组合。默认路径
 *             （未安装处理器）只做一次原子标志读、**不进临界区**——XPrintf
 *             每写一行都会调用 notify，零处理器时不能引入互斥锁开销。
 *             处理器调用期间用 TLS 深度闸防重入（对标 qt_message_print 的
 *             grabMessageHandler/ungrabMessageHandler）：处理器内部再写日志
 *             只会走原输出，不会再次进入处理器。
 * @note       本文件不依赖任何 GUI 模块；XErrorMessage::qtHandler 在此之上
 *             安装自己的处理器。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "XMessageHandler.h"

#include "XPrintf.h"
#include "XMemory.h"
#include "XAtomic.h"
#include "XMutex.h"
#include "XStringUtils.h"

#include <stdio.h>

/* ==================== 全局处理器对 ==================== */

/** @brief 全局处理器锁（懒创建；进程级常驻，与 XSignalSlot 全局连接锁同款）。 */
static XAtomic_Uintptr g_xmhMutex = { 0 };

/** @brief 取全局处理器锁；创建失败返回 NULL（退化为无锁直读）。 */
static XMutex* xmh_mutex(void)
{
    XMutex* mutex = (XMutex*)XAtomic_load_uintptr_t(&g_xmhMutex,
                                                    XAtomic_MemoryOrder_Acquire);
    if (mutex)
        return mutex;
    {
        XMutex* created = XMutex_create(XLock_NonRecursive);
        if (created) {
            uintptr_t expected = 0;
            if (XAtomic_compare_exchange_strong_uintptr_t(
                    &g_xmhMutex, &expected, (uintptr_t)created,
                    XAtomic_MemoryOrder_AcqRel, XAtomic_MemoryOrder_Acquire))
                return created;
            XMutex_delete(created); /* 竞态失败：另一线程已创建，释放本次冗余。 */
            return (XMutex*)expected;
        }
    }
    return NULL;
}

/** @brief 已安装处理器（守护于 g_xmhMutex；NULL=未安装）。 */
static XMessageHandlerFn g_xmhHandler = NULL;
/** @brief 与已安装处理器绑定的调用方上下文（守护于 g_xmhMutex）。 */
static void* g_xmhUserData = NULL;
/** @brief 「有处理器」原子标志：默认路径免加锁的快速判空（1=已安装）。 */
static XAtomic_Int32 g_xmhInstalled = { 0 };

/** @brief 本线程正在执行处理器时的重入深度（>0 表示处理器链内再写日志）。 */
static XATOMIC_THREAD_LOCAL int g_xmhDispatchDepth;
/** @brief 本线程正在执行的处理器所绑定的 userData（转发链用）。 */
static XATOMIC_THREAD_LOCAL void* g_xmhActiveUserData;
/** @brief g_xmhActiveUserData 是否有效（避免把 NULL 上下文误当成「有值」）。 */
static XATOMIC_THREAD_LOCAL int g_xmhActiveUserDataValid;

/** @brief 成对读取当前处理器与 userData（加锁快照）。
 *  @details 默认路径（未安装处理器）只做一次原子读，**不加锁**——XPrintf
 *           每写一行都会调用 notify，零处理器时不能引入互斥锁开销。
 *           原子标志非 0 时才进临界区读成对快照；若并发卸载/flush 到读时
 *           已为空，按未安装处理。 */
static void xmh_current(XMessageHandlerFn* handler, void** userData)
{
    if (XAtomic_load_int32(&g_xmhInstalled, XAtomic_MemoryOrder_Acquire) == 0) {
        if (handler) *handler = NULL;
        if (userData) *userData = NULL;
        return;
    }
    {
        XMutex* mutex = xmh_mutex();
        if (mutex) XMutex_lock(mutex);
        if (handler) *handler = g_xmhHandler;
        if (userData) *userData = g_xmhUserData;
        if (mutex) XMutex_unlock(mutex);
    }
}

/** @brief 调用处理器并维护 TLS 上下文/重入深度。
 *  @note  只改 TLS，不碰全局已安装处理器；转发链（XMessageHandler_invoke）
 *         与正常派发共用本函数，保证处理器内 XMessageHandler_userData()
 *         读到的始终是**自己**安装时的上下文。 */
static void xmh_call(XMessageHandlerFn handler, void* userData,
                     XMessageHandlerType type,
                     const XMessageHandlerContext* context,
                     const char* message)
{
    void* previousUserData;
    int previousValid;

    if (!handler) return;
    previousUserData = g_xmhActiveUserData;
    previousValid = g_xmhActiveUserDataValid;
    g_xmhActiveUserData = userData;
    g_xmhActiveUserDataValid = 1;
    ++g_xmhDispatchDepth;
    handler(type, context, message);
    --g_xmhDispatchDepth;
    g_xmhActiveUserData = previousUserData;
    g_xmhActiveUserDataValid = previousValid;
}

/* ==================== 上下文 ==================== */

void XMessageHandlerContext_init(XMessageHandlerContext* ctx, const char* file,
                                 int line, const char* function,
                                 const char* category)
{
    if (!ctx) return;
    ctx->m_version = XMESSAGEHANDLER_CONTEXT_VERSION;
    ctx->m_line = line;
    ctx->m_file = file;
    ctx->m_function = function;
    ctx->m_category = category;
}

/* ==================== 安装/查询 ==================== */

XMessageHandlerFn XMessageHandler_install_2(XMessageHandlerFn handler,
                                            void* userData,
                                            void** previousUserData)
{
    XMessageHandlerFn previous;
    XMutex* mutex = xmh_mutex();

    if (mutex) XMutex_lock(mutex);
    previous = g_xmhHandler;
    /* 旧「处理器 + 上下文」在同一临界区内读出并回填：调用方拿到的一对
     * 必定是同一代安装，不会与并发换手错配。 */
    if (previousUserData)
        *previousUserData = previous ? g_xmhUserData : NULL;
    /* 安装与卸载都在同一临界区里成对改写：g_xmhHandler 非 NULL 时
     * g_xmhUserData 必定是同一代人登记的上下文。原子标志最后发布，
     * 读侧看到 1 时临界区内的成对值已经就绪。 */
    g_xmhHandler = handler;
    g_xmhUserData = handler ? userData : NULL;
    XAtomic_store_int32(&g_xmhInstalled, handler ? 1 : 0,
                        XAtomic_MemoryOrder_Release);
    if (mutex) XMutex_unlock(mutex);
    return previous;
}

XMessageHandlerFn XMessageHandler_install(XMessageHandlerFn handler,
                                          void* userData)
{
    return XMessageHandler_install_2(handler, userData, NULL);
}

XMessageHandlerFn XMessageHandler_handler(void)
{
    XMessageHandlerFn handler = NULL;
    xmh_current(&handler, NULL);
    return handler;
}

void* XMessageHandler_userData(void)
{
    void* userData = NULL;

    if (g_xmhActiveUserDataValid)
        return g_xmhActiveUserData;
    xmh_current(NULL, &userData);
    return userData;
}

/* ==================== 派发 ==================== */

void XMessageHandler_notify(XMessageHandlerType type,
                            const XMessageHandlerContext* context,
                            const char* message)
{
    XMessageHandlerFn handler = NULL;
    void* userData = NULL;

    if (!message) return;
    /* 重入闸：处理器内部写日志不再回到处理器（对标 Qt grabMessageHandler）。 */
    if (g_xmhDispatchDepth > 0) return;
    xmh_current(&handler, &userData);
    if (!handler) return;
    xmh_call(handler, userData, type, context, message);
}

void XMessageHandler_dispatchText(XMessageHandlerType type,
                                  const XMessageHandlerContext* context,
                                  const char* message)
{
    XMessageHandlerFn handler = NULL;
    void* userData = NULL;

    if (!message) return;
    if (g_xmhDispatchDepth > 0) {
        /* 重入：直接走默认输出（对标 Qt「重入消息交给 stderr 处理器」）。
         * XPrintf 的镜像钩子会因深度闸静默，不会二次派发。 */
        XPrintf("%s", message);
        return;
    }
    xmh_current(&handler, &userData);
    if (!handler) {
        /* 未安装处理器：回落默认输出（本库默认行为与安装前逐字一致）。 */
        XPrintf("%s", message);
        return;
    }
    xmh_call(handler, userData, type, context, message);
}

void XMessageHandler_dispatch(XMessageHandlerType type, const char* format, ...)
{
    va_list args;
    va_list argsCopy;
    int length;
    char* buffer;

    if (!format) return;
    va_start(args, format);
    va_copy(argsCopy, args);
    length = vsnprintf(NULL, 0, format, argsCopy);
    va_end(argsCopy);
    if (length < 0) {
        va_end(args);
        return;
    }
    buffer = (char*)XMalloc_System((size_t)length + 1u);
    if (!buffer) {
        va_end(args);
        return;
    }
    vsnprintf(buffer, (size_t)length + 1u, format, args);
    va_end(args);
    XMessageHandler_dispatchText(type, NULL, buffer);
    XFree_System(buffer);
}

void XMessageHandler_invoke(XMessageHandlerFn handler, void* userData,
                            XMessageHandlerType type,
                            const XMessageHandlerContext* context,
                            const char* message)
{
    if (!handler || !message) return;
    xmh_call(handler, userData, type, context, message);
}

const char* XMessageHandlerType_name(XMessageHandlerType type)
{
    switch (type) {
    case XMessageHandlerType_Debug:    return "debug";
    case XMessageHandlerType_Warning:  return "warning";
    case XMessageHandlerType_Critical: return "critical";
    case XMessageHandlerType_Fatal:    return "fatal";
    case XMessageHandlerType_Info:     return "info";
    }
    return "unknown";
}
