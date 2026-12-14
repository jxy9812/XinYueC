/**
 * @file       XIoLink.c
 * @brief      链路抽象基类实现：9 个虚槽的缺省实现 + 统一查表入口 + 事件发射。
 * @details    [2026-12-06 XIoData 第 4 代] 本文件只有三件事：
 *               1) 给 9 个虚槽一份**保守缺省**：Bind/Unbind/Read/Write/
 *                  SetSchedule 一律拒绝（返回 false）、Start 直接成功、
 *                  Stop/Cancel 空实现、BlockPeriod 返回 0。子类只重载自己
 *                  支持的槽，不支持的留给缺省——上层对「链路不会」的反应
 *                  是统一的拒绝路径，而不是崩溃或未定义行为；
 *               2) 一组 _base 入口：只做判空 + 查表分派，不含任何业务。
 *                  强转全部使用 XIoLink.h 里的 XIoLink*Fn typedef——虚表槽
 *                  只是函数地址，编译器不查签名，签名必须只在头文件写一次；
 *               3) setSink / emitEvent：通道组挂接时登记接收者，链路实现
 *                  （子类）经 XIoLink_Protected.h 的 emitEvent 发事件；
 *                  无接收者时静默丢弃（链路可以先于挂接启动采集）。
 *
 *             [与旧代的差异] 旧代「按点寻址」的虚槽（读/写单个寄存器值、
 *             询问链路是否当场完成、按点问新鲜度）与挂组接口整体作废：
 *             链路不再认识「点」，只按块搬运字节；「同步/异步链路」的区分
 *             也被删除——通道组保证对外信号晚于调用栈（见 XIoLink.h 全
 *             异步契约），上层无需再区分链路是否当场完成。
 */
#include "XIoLink.h"
#include "XIoLink_Protected.h"

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

/* ==================== 缺省虚槽实现 ==================== */
/* 签名逐一对应 XIoLink.h 的 XIoLink*Fn typedef；C 的函数定义不允许直接用
 * typedef 的函数类型声明，只能手写参数列表，改头文件签名时务必同步这里。 */

/** @brief Bind 缺省：拒绝——基类不认识任何协议地址。 */
static bool VXIoLink_bind(XIoLink* self, uint16_t blockId, const void* native,
                          uint16_t byteLen)
{
    (void)self;
    (void)blockId;
    (void)native;
    (void)byteLen;
    return false;
}

/** @brief Unbind 缺省：拒绝——没有登记过任何块。 */
static bool VXIoLink_unbind(XIoLink* self, uint16_t blockId)
{
    (void)self;
    (void)blockId;
    return false;
}

/** @brief Start 缺省：无资源可管，直接成功（幂等）。 */
static bool VXIoLink_start(XIoLink* self)
{
    (void)self;
    return true;
}

/** @brief Stop 缺省：无资源可释放。 */
static void VXIoLink_stop(XIoLink* self)
{
    (void)self;
}

/** @brief Read 缺省：拒绝——之后不会有任何事件。 */
static bool VXIoLink_read(XIoLink* self, uint32_t reqId, uint16_t blockId)
{
    (void)self;
    (void)reqId;
    (void)blockId;
    return false;
}

/** @brief Write 缺省：拒绝——之后不会有任何事件。 */
static bool VXIoLink_write(XIoLink* self, uint32_t reqId, const XIoWriteData* data)
{
    (void)self;
    (void)reqId;
    (void)data;
    return false;
}

/** @brief Cancel 缺省：无在途请求可取消。 */
static void VXIoLink_cancel(XIoLink* self, uint32_t reqId)
{
    (void)self;
    (void)reqId;
}

/** @brief SetSchedule 缺省：拒绝——不支持周期采集。 */
static bool VXIoLink_setSchedule(XIoLink* self, uint16_t blockId, uint32_t periodMs,
                                 bool enabled)
{
    (void)self;
    (void)blockId;
    (void)periodMs;
    (void)enabled;
    return false;
}

/** @brief BlockPeriod 缺省：0——未在周期采集，通道组的陈旧门限按无节拍算。 */
static uint32_t VXIoLink_blockPeriod(const XIoLink* self, uint16_t blockId)
{
    (void)self;
    (void)blockId;
    return 0;
}

/** @brief 析构：清空事件接收者后交还父类（子类资源由子类自己的 deinit 释放）。 */
static void VXIoLink_deinit(XIoLink* self)
{
    if (!self) return;
    self->m_sink = NULL;
    self->m_sinkData = NULL;
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

/* ==================== 类初始化 ==================== */

XVtable* XIoLink_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XIoLink)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Bind, VXIoLink_bind);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Unbind, VXIoLink_unbind);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Start, VXIoLink_start);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Stop, VXIoLink_stop);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Read, VXIoLink_read);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Write, VXIoLink_write);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Cancel, VXIoLink_cancel);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_SetSchedule, VXIoLink_setSchedule);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_BlockPeriod, VXIoLink_blockPeriod);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXIoLink_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(XIoLink);
    return XVTABLE_DEFAULT;
}

void XIoLink_init(XIoLink* link)
{
    if (!link) return;
    XObject_init(&link->m_class);
    XClassGetVtable(link) = XIoLink_class_init();
    link->m_sink = NULL;
    link->m_sinkData = NULL;
}

/* ==================== 接收者登记与事件发射 ==================== */

void XIoLink_setSink(XIoLink* link, XIoLinkEventFn fn, void* userData)
{
    if (!link) return;
    link->m_sink = fn;
    /* 注销（fn == NULL）时把上下文一并清空：不留悬挂借用指针。 */
    link->m_sinkData = fn ? userData : NULL;
}

void XIoLink_emitEvent(XIoLink* link, const XIoLinkEvent* event)
{
    if (!link || !event) return;
    if (!link->m_sink) return;   /* 无接收者：静默丢弃，链路照常运行 */
    link->m_sink(link->m_sinkData, event);
}

/* ==================== 虚槽统一入口 ==================== */
/* 一族虚函数对外只有这组 _base 入口：判空 + 查表分派，不含业务。
 * 查表强转一律用 XIoLink.h 的 XIoLink*Fn typedef（签名只在头文件写一次）。 */

bool XIoLink_bind_base(XIoLink* link, uint16_t blockId, const void* native,
                       uint16_t byteLen)
{
    if (ISNULL(link, "XIoLink") || ISNULL(XClassGetVtable(link), "Vtable"))
        return false;
    return XClassGetVirtualFunc(link, EXIoLink_Bind, XIoLinkBindFn)
        (link, blockId, native, byteLen);
}

bool XIoLink_unbind_base(XIoLink* link, uint16_t blockId)
{
    if (ISNULL(link, "XIoLink") || ISNULL(XClassGetVtable(link), "Vtable"))
        return false;
    return XClassGetVirtualFunc(link, EXIoLink_Unbind, XIoLinkUnbindFn)
        (link, blockId);
}

bool XIoLink_start_base(XIoLink* link)
{
    if (ISNULL(link, "XIoLink") || ISNULL(XClassGetVtable(link), "Vtable"))
        return false;
    return XClassGetVirtualFunc(link, EXIoLink_Start, XIoLinkStartFn)(link);
}

void XIoLink_stop_base(XIoLink* link)
{
    if (!link || !XClassGetVtable(link)) return;
    XClassGetVirtualFunc(link, EXIoLink_Stop, XIoLinkStopFn)(link);
}

bool XIoLink_read_base(XIoLink* link, uint32_t reqId, uint16_t blockId)
{
    if (ISNULL(link, "XIoLink") || ISNULL(XClassGetVtable(link), "Vtable"))
        return false;
    return XClassGetVirtualFunc(link, EXIoLink_Read, XIoLinkReadFn)
        (link, reqId, blockId);
}

bool XIoLink_write_base(XIoLink* link, uint32_t reqId, const XIoWriteData* data)
{
    if (ISNULL(link, "XIoLink") || ISNULL(XClassGetVtable(link), "Vtable"))
        return false;
    return XClassGetVirtualFunc(link, EXIoLink_Write, XIoLinkWriteFn)
        (link, reqId, data);
}

void XIoLink_cancel_base(XIoLink* link, uint32_t reqId)
{
    if (!link || !XClassGetVtable(link)) return;
    XClassGetVirtualFunc(link, EXIoLink_Cancel, XIoLinkCancelFn)(link, reqId);
}

bool XIoLink_setSchedule_base(XIoLink* link, uint16_t blockId, uint32_t periodMs,
                              bool enabled)
{
    if (ISNULL(link, "XIoLink") || ISNULL(XClassGetVtable(link), "Vtable"))
        return false;
    return XClassGetVirtualFunc(link, EXIoLink_SetSchedule, XIoLinkSetScheduleFn)
        (link, blockId, periodMs, enabled);
}

uint32_t XIoLink_blockPeriod_base(const XIoLink* link, uint16_t blockId)
{
    if (ISNULL(link, "XIoLink") || ISNULL(XClassGetVtable(link), "Vtable"))
        return 0;
    return XClassGetVirtualFunc(link, EXIoLink_BlockPeriod, XIoLinkBlockPeriodFn)
        (link, blockId);
}

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */
