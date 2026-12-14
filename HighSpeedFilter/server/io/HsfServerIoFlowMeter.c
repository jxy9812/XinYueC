
/**
 * @file       HsfServerIoFlowMeter.c
 * @brief      服务端电磁流量计站实现。
 * @details    数据流（XIoData 第 4 代，本站不再自建直通通路）：
 *               XIoAssembly_mount（设备声明表 + Modbus 原生地址）
 *               → XModbusLink 登记 Hub 映射段 / 分配虚拟地址 / 设调度
 *               → Hub 轮询 FC04（22 个寄存器一段；稳定块也发周期心跳）
 *               → 链路拼块字节 → BlockData → 组一次解码进 22 个点
 *               → 一次 blockUpdated → XFlowMeter（32 位拼装 + 单位/报警解析）
 *               → 设备缓存/信号 → 站层经纯内存读出口（values）。
 *
 *             [为什么站层没有采样定时器与 Hub 订阅] 旧实现靠「站内采样拍 +
 *             Hub valueChanged 区间重喂」对抗两件事：组层 feedRole「值未变
 *             则静默」造成的设备陈旧误判，与 22 个 role 的信号风暴。第 4 代
 *             里这两件事都在通道层收口：Hub 对稳定块发周期心跳，链路每来
 *             一拍都发 BlockData（块级「最近成功时刻」持续推进）；块更新
 *             一拍只发一次 blockUpdated。站层只剩装配、启动与纯内存读。
 *
 *             [质量口径] 只问通道组（XIoDataGroup_quality / isGood）：
 *             陈旧门限 = max(块声明基线, 实际刷新周期 × 3)，由组统一判；
 *             链路报不可达即 Offline。站层不再写陈旧定时器、不再问 Hub 的
 *             pointValid——「周期改了阈值跟着改」由门限按实际刷新周期算
 *             天然满足。
 */
#include "HsfServerIoFlowMeter.h"
#include "XMemory.h"

#include "HsfServerConfig.h"
#include "HsfServerBus.h"

#include "XModbusLink.h"     /* XModbusBlockAddr / XModbusLink_*（含 XModbusHub.h）。 */
#include "XIoDataGroup.h" /* 通道组：装配/启动/调度/质量/显式读。 */
#include "XIoTable.h"        /* XIoAssembly_mount。 */
#include "XFlowMeter.h"
#include "XPrintf.h"
#include <string.h>

/* ==================== 内部常量 ==================== */

/** @brief 从站变量区远端起始地址（协议表 2-1：0x1010）。 */
#define HSF_FLOWMETER_REMOTE_START 0x1010u

/** @brief 本站寄存器数量（0x1010~0x1025 共 22 个 = 44 字节一块）。 */
#define HSF_FLOWMETER_REG_COUNT    ((uint32_t)XFlowMeterRole_Count)

/**
 * @brief 从站单帧读寄存器上限。
 * @note  实测 125（协议规范上限）也能一次读回，但本站只需要 22 个；
 *        这里按实际需要声明，避免规划出无意义的大帧。
 */
#define HSF_FLOWMETER_MAX_READ_REGS HSF_FLOWMETER_REG_COUNT

/* ==================== 站侧装配表 ==================== */

/**
 * @brief 本站块的 Modbus 原生地址：输入寄存器 0x1010 起 22 个字（FC04）。
 * @note  设备声明表里块的 m_native 指向 XFlowMeterRegWindow（协议中立的
 *        远端窗口描述），Modbus 链路只认识 XModbusBlockAddr——地址形态是
 *        **总线侧事实**，按 XFlowMeter.h 的指引由装配层（本站）提供。
 */
static const XModbusBlockAddr kFlowModbusAddr = {
    (uint8_t)XModbusInputRegisters,      /**< FC04 输入寄存器区（只读）。 */
    (uint16_t)HSF_FLOWMETER_REMOTE_START,
    (uint16_t)HSF_FLOWMETER_REG_COUNT
};

/**
 * @brief 站侧块行/声明表（mount 时组装，全进程一份）。
 * @details 块行拷设备表（字节数/周期/陈旧基线/块名是**设备侧事实**，拷贝
 *          共用不重抄——单一事实源在 XFlowMeter_ioTable()）、只把 m_native
 *          换成 Modbus 地址；点行直接借用设备表。静态量在 mount 前写入、
 *          之后只读：多站实例（A/B 两路）写入内容恒同，共享安全。
 */
static XIoBlockSpec s_flowBlockSpec;
static XIoTable s_flowTable;

/**
 * @brief 组装站侧声明表（块行换地址 + 借用设备点行）。
 * @return 设备表可用且组装成功 true。
 */
static bool flowMeterBuildTable(void)
{
    const XIoTable* devTab = XFlowMeter_ioTable();
    if (!devTab || !devTab->m_blocks || devTab->m_blockCount != 1) return false;
    if (!devTab->m_points ||
        devTab->m_pointCount != (int)HSF_FLOWMETER_REG_COUNT) return false;
    s_flowBlockSpec = devTab->m_blocks[0];
    s_flowBlockSpec.m_native = &kFlowModbusAddr;   /* 只有地址形态是总线侧事实。 */
    s_flowTable = *devTab;
    s_flowTable.m_blocks = &s_flowBlockSpec;
    return true;
}

/* ==================== 生命周期 ==================== */

static void VHsfServerIoFlowMeter_deinit(XObject* obj);

XVtable* HsfServerIoFlowMeter_class_init(void)
{
    XVTABLE_INIT_DEFAULT(HsfServerIoFlowMeter)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VHsfServerIoFlowMeter_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(HsfServerIoFlowMeter);
    return XVTABLE_DEFAULT;
}

void HsfServerIoFlowMeter_init(HsfServerIoFlowMeter* st)
{
    if (!st) return;
    XMemset(st, 0, sizeof(*st));
    XObject_init((XObject*)st);
    XClassGetVtable(st) = HsfServerIoFlowMeter_class_init();
    st->m_bus = NULL;
    st->m_group = NULL;
    st->m_link = NULL;
    st->m_dev = NULL;
    st->m_unitId = -1;
    st->m_staleMs = 0;
    st->m_mounted = false;
}

HsfServerIoFlowMeter* HsfServerIoFlowMeter_create(void)
{
    HsfServerIoFlowMeter* st = (HsfServerIoFlowMeter*)XMemory_malloc(
        sizeof(HsfServerIoFlowMeter), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!st) return NULL;
    HsfServerIoFlowMeter_init(st);
    Set_Class_Memory(st, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(st, true);
    return st;
}

/* ==================== 装配 ==================== */

bool HsfServerIoFlowMeter_mount(HsfServerIoFlowMeter* st, HsfServerBus* bus,
                                XModbusMapping* map, int unitId,
                                uint16_t vbase, uint32_t staleMs)
{
    XModbusHub* hub;
    int devId;
    XModbusHubUnitLimits limits;

    /* 第 4 代：映射段/虚拟地址/轮询节拍由链路在登记块与设调度时自动完成，
     * map 与 vbase 仅为兼容签名保留。 */
    (void)map;
    (void)vbase;
    if (!st || st->m_mounted) return false;
    if (!bus) return false;
    hub = HsfServerBus_hub(bus);
    devId = HsfServerBus_deviceId(bus);
    if (!hub || devId < 0) {
        XPrintf("HsfServerIoFlowMeter: 总线未就绪\n");
        return false;
    }

    st->m_bus = bus;
    st->m_unitId = unitId;

    /* ① 站侧声明表：设备表块行换 Modbus 原生地址。 */
    if (!flowMeterBuildTable()) {
        XPrintf("HsfServerIoFlowMeter: 设备声明表不可用\n");
        goto fail;
    }
    /* ② 通道组 + 本站链路（一台从站一个链路；映射段随登记块自动完成）。 */
    st->m_group = XIoDataGroup_create();
    st->m_link = XModbusLink_create(hub, devId, (uint8_t)unitId);
    if (!st->m_group || !st->m_link) {
        XPrintf("HsfServerIoFlowMeter: 站组/链路装配失败（站 %d）\n", unitId);
        goto fail;
    }
    /* ③ 从站协议约束（作用域=从站，挂在链路上）：单帧读 22 个 + 一帧不跨
     *    通信组边界 + 只允许单字写（本站只读不写，保持与其它站一致）。
     *    minPollIntervalMs 是初值——链路会按「最小块周期 ÷ 启用块数」重算
     *    覆盖（分级轮询口径），本块周期 1000ms ⇒ 实际下限 1000ms ≥ 本站
     *    旧口径 500ms，从站恢复期不受影响。 */
    XMemset(&limits, 0, sizeof(limits));

    limits.m_maxReadRegisters = (uint16_t)HSF_FLOWMETER_MAX_READ_REGS;
    limits.m_rangeBarrier = true;
    limits.m_singleWriteOnly = true;
    limits.m_minPollIntervalMs = HSF_FLOWMETER_MIN_POLL_MS;
    XModbusLink_setUnitLimits(st->m_link, &limits);
    /* ④ 一次装完：挂链路 + 登记块（同时向链路登记原生地址、分配虚拟段）
     *    + 登记 22 个点 + 按声明周期设调度（周期采集 1000ms）。 */
    if (!XIoAssembly_mount(st->m_group, (XIoLink*)st->m_link, &s_flowTable)) {
        XPrintf("HsfServerIoFlowMeter: 声明表装配失败（站 %d）\n", unitId);
        goto fail;
    }
    /* ⑤ 设备抽象（32 位拼装 + 单位/报警解析），订阅组 blockUpdated/
     *    qualityChanged（一帧一次，替代旧 22 role 信号风暴）。 */
    st->m_dev = XFlowMeter_create();
    if (!st->m_dev) goto fail;
    if (!XFlowMeter_attach(st->m_dev, st->m_group)) {
        XPrintf("HsfServerIoFlowMeter: 设备挂组失败\n");
        goto fail;
    }
    /* ⑥ 陈旧基线：必须在挂接**之后**设——未挂接时设备只记镜像不落组，
     *    旧实现「先 set 后 attach」的顺序在第 4 代不生效。 */
    (void)XFlowMeter_setStaleMs(st->m_dev, staleMs);
    st->m_staleMs = staleMs;
    /* ⑦ 启动采集 + 质量巡检（取代旧 XIoLink_start_base）。链路订阅 Hub
     *    信号在此建立、早于 HsfServerBus_start（初值口径见头文件 mount 注）。 */
    if (!XIoDataGroup_start(st->m_group)) {
        XPrintf("HsfServerIoFlowMeter: 通道组启动失败（站 %d）\n", unitId);
        goto fail;
    }
    st->m_mounted = true;
    XPrintf("HsfServerIoFlowMeter: 站 %d 装配完成（IR 远端 0x%04X × %u 字 = %u 字节，"
            "周期 %ums，陈旧基线 %ums）\n", unitId,
            (unsigned)HSF_FLOWMETER_REMOTE_START,
            (unsigned)HSF_FLOWMETER_REG_COUNT,
            (unsigned)(HSF_FLOWMETER_REG_COUNT * 2u),
            (unsigned)s_flowBlockSpec.m_periodMs,
            (unsigned)staleMs);
    return true;

fail:
    HsfServerIoFlowMeter_unmount(st);
    return false;
}

void HsfServerIoFlowMeter_unmount(HsfServerIoFlowMeter* st)
{
    if (!st) return;
    /* ① 先摘设备（退订组 blockUpdated/qualityChanged）再删。 */
    if (st->m_dev) {
        XFlowMeter_detach(st->m_dev);
        XClassDelete((XClass*)st->m_dev);
        st->m_dev = NULL;
    }
    /* ② 组析构前先解链路借用（链路是借用；悬垂窗口内无人发事件）。 */
    if (st->m_group) {
        (void)XIoDataGroup_setLink(st->m_group, NULL);
        XClassDelete((XClass*)st->m_group);
        st->m_group = NULL;
    }
    /* ③ 删链路：析构里退订 Hub 三信号、在途请求落定、摘本站在 Hub 映射里
     *    的段——须在 Hub 仍存活时（调用方保证 unmount 先于总线释放）。 */
    if (st->m_link) {
        XClassDelete((XClass*)st->m_link);
        st->m_link = NULL;
    }
    st->m_bus = NULL;
    st->m_unitId = -1;
    st->m_mounted = false;
}

static void VHsfServerIoFlowMeter_deinit(XObject* obj)
{
    HsfServerIoFlowMeter* st = (HsfServerIoFlowMeter*)obj;
    if (!st) return;
    HsfServerIoFlowMeter_unmount(st);
    XClass_Deinit_Parent(XObject, obj);
}

/* ==================== 查询 ==================== */

XFlowMeter* HsfServerIoFlowMeter_device(const HsfServerIoFlowMeter* st)
{
    return st ? st->m_dev : NULL;
}

bool HsfServerIoFlowMeter_values(const HsfServerIoFlowMeter* st,
                                 double* outFlow, double* outSpeed,
                                 double* outForwardTotal, double* outReverseTotal,
                                 int* outFlowUnit, int* outTotalUnit,
                                 int* outAlarms, bool* outValid)
{
    bool valid;
    double v = 0.0;
    if (outFlow) *outFlow = 0.0;
    if (outSpeed) *outSpeed = 0.0;
    if (outForwardTotal) *outForwardTotal = 0.0;
    if (outReverseTotal) *outReverseTotal = 0.0;
    if (outFlowUnit) *outFlowUnit = (int)XFlowMeterFlowUnit_Unknown;
    if (outTotalUnit) *outTotalUnit = (int)XFlowMeterTotalUnit_Unknown;
    if (outAlarms) *outAlarms = 0;
    if (outValid) *outValid = false;
    if (!st || !st->m_mounted || !st->m_dev || !st->m_group || !st->m_bus) return false;

    /* 质量：只问通道组（块级）。22 个字一条帧同拍成败，问首字所在块即可
     * 代表整帧。读不到（Never/Stale/Offline）时报警位一律置 0——
     * 「读不到 ≠ 空管」，不把没数据当成空管报警上报。 */
    valid = XIoDataGroup_isGood(st->m_group,
                                   (uint16_t)XFlowMeterRole_InstantFlowHi);
    if (outValid) *outValid = valid;
    if (!valid) return false;

    /* 值：直接取设备层缓存（32 位拼装已由 XFlowMeter 完成）。
     * 用 XFlowMeter_value 而非绕过设备层：拼装与解码逻辑只应有一处。
     * 单位码随数据上行（0x1020 仪表侧可改），设备层已翻译成枚举；
     * 空管报警在 alarms 位 2（0x1024），由调用方按 health 口径分级。 */
    if (XFlowMeter_value(st->m_dev, XFlowMeterQuantity_InstantFlow, &v)) {
        if (outFlow) *outFlow = v;
    }
    if (XFlowMeter_value(st->m_dev, XFlowMeterQuantity_InstantSpeed, &v)) {
        if (outSpeed) *outSpeed = v;
    }
    if (XFlowMeter_value(st->m_dev, XFlowMeterQuantity_ForwardTotal, &v)) {
        if (outForwardTotal) *outForwardTotal = v;
    }
    if (XFlowMeter_value(st->m_dev, XFlowMeterQuantity_ReverseTotal, &v)) {
        if (outReverseTotal) *outReverseTotal = v;
    }
    if (outFlowUnit) *outFlowUnit = (int)XFlowMeter_flowUnit(st->m_dev);
    if (outTotalUnit) *outTotalUnit = (int)XFlowMeter_totalUnit(st->m_dev);
    if (outAlarms) *outAlarms = (int)XFlowMeter_alarms(st->m_dev);
    return true;
}

bool HsfServerIoFlowMeter_isMounted(const HsfServerIoFlowMeter* st)
{
    return st && st->m_mounted;
}

bool HsfServerIoFlowMeter_sampleNow(HsfServerIoFlowMeter* st)
{
    if (!st || !st->m_mounted || !st->m_group) return false;
    /* 第 4 代全异步契约：受理与完成分离。返回值=请求号非 0（受理成功）；
     * 数据经 blockUpdated 到达（点值在下一次事件循环更新），完成另有
     * readFinished。旧口径「喂进了至少一个字」的同步意义已由块质量与
     * 点快照表达，这里不再也不该同步喂值。 */
    return XIoDataGroup_read(st->m_group, s_flowBlockSpec.m_id) != 0u;
}

int HsfServerIoFlowMeter_health(int alarms, bool valid)
{
    /* 只有**系统报警**算设备告警；「空管」在泵停/无流时必然置位，
     * 判成故障会让首页误报「电磁流量计 故障」（Python 侧同口径）。 */
    if (alarms & (int)XFlowMeterAlarm_System) return HsfDeviceHealth_Warning;
    return valid ? HsfDeviceHealth_Ok : HsfDeviceHealth_Stale;
}
