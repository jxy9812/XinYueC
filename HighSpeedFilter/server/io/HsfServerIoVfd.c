/*
 * @file       HsfServerIoVfd.c
 * @brief      服务端变频器站实现（XIoData 第 4 代契约装配）。
 * @details    装配顺序（对齐 GUIDE 3.1 调用方装配范本）：
 *               1) 站通道组 + 站链路：XModbusLink_create(Hub, 设备号, 站号)，
 *                  一台从站一个链路；
 *               2) 从站协议约束（XVfdM512_unitProtocol）翻译成
 *                  XModbusHubUnitLimits 经 XModbusLink_setUnitLimits 交给
 *                  链路（约束挂在链路上，不再直调 Hub）；
 *               3) XVfdDevice_mount(dev, group, link, XVfdM512_ioTable())
 *                  一次装完：挂链路 + 登记块与点 + 设调度（映射段、虚拟
 *                  地址、轮询节拍由链路在登记块时自动完成，本模块不再
 *                  手工建段/建点/绑点）+ 绑语义槽 + 订阅组信号；
 *               4) XIoDataGroup_start 启动采集与质量巡检。
 *             [质量口径] 陈旧/离线由通道组统一判（门限 = max(块声明基线,
 *             实际刷新周期 × 3)）；站层与设备层不再各自写陈旧定时器。
 *             [旧装配口径的订正随删随改] 旧实现按点类型把 DI 换算成离散
 *             输入区、DO 换算成线圈区（2026-11-04 实锅及其修补），且语义
 *             点标度恒 div=1——M512 的 DI/DO 实际是 1007H/1008H 的 16 位
 *             位图寄存器、各遥测点各有自己的除率，第 4 代这些都由品牌
 *             声明表（XVfdM512_Modbus.c 的数据描述）表达，本文件不再有
 *             建点代码，问题随之收口。
 */
#include "HsfServerIoVfd.h"
#include "XMemory.h"

#include "HsfServerBus.h"
#include "HsfServerConfig.h"

#include "XModbusHub.h"
#include "XModbusLink.h"
#include "XIoLink.h"
#include "XIoDataGroup.h"
#include "XIoTable.h"
#include "XVfdDevice.h"
#include "XVfdBind.h"
#include "XVfdM512.h"
#include "XPrintf.h"
#include <string.h>

/* ==================== 内部辅助 ==================== */

/**
 * @brief 品牌从站约束 → 链路的 XModbusHubUnitLimits。
 * @details 第 4 代约束的作用域仍是「从站」，但落点从 Hub 改为**链路**
 *          （一台从站一个链路，约束随链路登记的块生效）；分级节拍口径
 *          照旧（HSF_VFD_MIN_POLL_MS=0 = 占满轮转）。
 * @note  [必须 memset 2026-11-10 实锅] 结构体里本函数没显式填的字段
 *        （m_preTxQuietMs）若留栈垃圾（Debug 构建 = 0xCCCCCCCC ≈ 34 亿
 *        毫秒）⇒ 发帧前静默闸要求 34 亿毫秒总线静默 ⇒ 变频器站的读组
 *        **永远**轮不到。凡是"栈上局部结构体交给框架"的调用点，一律先
 *        memset——本处是当年唯一漏掉的一处，第 4 代落点变了，纪律不变。
 */
static void vfdApplyUnitLimits(HsfServerIoVfd* st)
{
    const XVfdUnitProtocol* proto = XVfdM512_unitProtocol();
    XModbusHubUnitLimits lim;
    if (!st || !st->m_link) return;
    if (!proto) return;                 /* 无约束 = 用链路/Hub 缺省。 */
    memset(&lim, 0, sizeof(lim));
    lim.m_maxReadRegisters = proto->m_maxReadRegisters;
    lim.m_rangeBarrier = proto->m_rangeBarrier;
    lim.m_singleWriteOnly = proto->m_singleWriteOnly;
    lim.m_minPollIntervalMs = HSF_VFD_MIN_POLL_MS;   /* 0=占满轮转。 */
    XModbusLink_setUnitLimits(st->m_link, &lim);
}

/**
 * @brief 数本站周期采集的块数（一圈要轮的读组数；周期 0 的按需块不算）。
 * @details 声明表里主遥测块周期 200ms、只写块与参数块周期 0——只数前者，
 *          它就是旧口径里的「通信组数」（轮转周期 = 组数 × 拍长）。
 */
static int vfdCountPollBlocks(const XIoDataGroup* group)
{
    int i;
    int n = 0;
    if (!group) return 0;
    /* 组没有公开的块枚举入口：按块 id 全域扫描（装配期一次性动作）。 */
    for (i = 0; i < XIO_BLOCK_CAP; ++i) {
        if (XIoDataGroup_periodMs(group, (uint16_t)i) > 0) ++n;
    }
    return n;
}

/**
 * @brief 设备层 emitError → 服务端日志。
 * @details [为什么必须留痕] 动作监督超时/写拒绝这类错误此前无人订阅，
 *          只进设备层 m_lastError——界面上就是"点了没反应"，现场无从
 *          查起。与登录拒绝留痕同口径：至少落一行日志（receiver=设备
 *          自身，打印指针区分 A/B 侧）。
 */
static void VHsfServerIoVfd_onDeviceError(XObject* receiver, XVarList* args)
{
    const char* msg = "";
    if (!args) return;
    XVarList_start(args);
    msg = XVarList_arg(args, const char*);
    XPrintf("HsfServerIoVfd: 设备错误（dev=%p）：%s\n",
            (void*)receiver, (msg && msg[0]) ? msg : "(空)");
}


/* ==================== 生命周期 ==================== */

static void VHsfServerIoVfd_deinit(XObject* obj)
{
    HsfServerIoVfd* st = (HsfServerIoVfd*)obj;
    if (!st) return;
    HsfServerIoVfd_unmount(st);
    XClass_Deinit_Parent(XObject, obj);
}

XVtable* HsfServerIoVfd_class_init(void)
{
    XVTABLE_INIT_DEFAULT(HsfServerIoVfd)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VHsfServerIoVfd_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(HsfServerIoVfd);
    return XVTABLE_DEFAULT;
}

void HsfServerIoVfd_init(HsfServerIoVfd* st)
{
    if (!st) return;
    XMemset(st, 0, sizeof(*st));
    XObject_init((XObject*)st);
    XClassGetVtable(st) = HsfServerIoVfd_class_init();
    st->m_unitId = -1;
    st->m_mounted = false;
}

bool HsfServerIoVfd_mount(HsfServerIoVfd* st, HsfServerBus* bus,
                          XModbusMapping* map, int unitId,
                          int actionTimeoutMs, int statusIntervalMs)
{
    XModbusHub* hub;
    int devId;
    /* 第 4 代：映射段由链路在登记块时自动完成，map 参数仅为兼容签名保留。 */
    (void)map;
    if (!st || st->m_mounted) return false;
    if (!bus) return false;
    hub = HsfServerBus_hub(bus);
    devId = HsfServerBus_deviceId(bus);
    if (!hub || devId < 0) {
        XPrintf("HsfServerIoVfd: 总线未就绪\n");
        return false;
    }
    st->m_bus = bus;
    st->m_unitId = unitId;

    st->m_group = XIoDataGroup_create();
    st->m_link = XModbusLink_create(hub, devId, (uint8_t)unitId);
    if (!st->m_group || !st->m_link) {
        XPrintf("HsfServerIoVfd: 站组/链路装配失败\n");
        goto fail;
    }
    /* 从站协议约束（单帧读上限/组边界/只允许单写/分级节拍——作用域=从站，
     * 第 4 代挂在链路上，随链路登记的块生效）。 */
    vfdApplyUnitLimits(st);
    st->m_dev = XVfdM512_create();
    if (!st->m_dev) goto fail;
    /* 设备错误留痕（见槽函数说明；receiver=设备自身，随设备析构自断）。 */
    XObject_connect((XObject*)st->m_dev,
                      XSignal(XVfdDevice_errorOccurred_signal),
                      (XObject*)st->m_dev, VHsfServerIoVfd_onDeviceError,
                      XConnectionType_Auto);
    /* 一次装完：挂链路 + 登记块点与调度（映射段/虚拟地址由链路自动完成）
     * + 绑语义槽 + 订阅组 blockUpdated/writeFinished/readFinished 信号。 */
    if (!XVfdDevice_mount((XVfdDevice*)st->m_dev, st->m_group,
                          (XIoLink*)st->m_link, XVfdM512_ioTable())) {
        XPrintf("HsfServerIoVfd: 变频器设备挂声明表失败\n");
        goto fail;
    }
    /* 记轮询块数：一圈 = 轮询块数 × 拍长（陈旧基线估算的兜底口径）。 */
    st->m_groupCount = vfdCountPollBlocks(st->m_group);
    /* 启动采集 + 质量巡检（取代旧实现里直接启动链路那一步）。链路订阅 Hub 信号
     * 在 HsfServerBus_start **之前**建立：Hub 的 valueChanged 是「变化才发」，
     * 首拍之后稳定量不再发——订阅晚一拍就拿不到初值（2026-11-04 温湿度
     * 实锅；变频器因状态字每拍都变而侥幸）。 */
    if (!XIoDataGroup_start(st->m_group)) {
        XPrintf("HsfServerIoVfd: 通道组启动失败\n");
        goto fail;
    }
    /* 设备参数：动作监督放宽（多块轮转）、状态周期发布、开控制闸
     *（权限在 XLink 角色层管，服务端设备闸恒开）。 */
    XVfdDevice_setActionTimeout((XVfdDevice*)st->m_dev, actionTimeoutMs);
    XVfdDevice_setStatusInterval((XVfdDevice*)st->m_dev, statusIntervalMs);
    XVfdDevice_setControlEnabled((XVfdDevice*)st->m_dev, true);
    st->m_mounted = true;
    XPrintf("HsfServerIoVfd: 站 %d 装配完成（轮询块 %d）\n",
            unitId, st->m_groupCount);
    return true;

fail:
    HsfServerIoVfd_unmount(st);
    return false;
}

void HsfServerIoVfd_unmount(HsfServerIoVfd* st)
{
    if (!st) return;
    if (st->m_dev) {
        /* 先 detach（退订组信号 + 停定时器 + 清槽）再删设备。 */
        XVfdDevice_detach((XVfdDevice*)st->m_dev);
        XClassDelete((XClass*)st->m_dev);
        st->m_dev = NULL;
    }
    if (st->m_group) {
        /* 契约要求组析构前先解组与链路的借用（setLink(group, NULL)），
         * 链路随后删除，悬垂窗口内无人发事件。 */
        (void)XIoDataGroup_setLink(st->m_group, NULL);
        XClassDelete((XClass*)st->m_group);
        st->m_group = NULL;
    }
    if (st->m_link)  { XClassDelete((XClass*)st->m_link);  st->m_link = NULL; }
    st->m_bus = NULL;
    st->m_unitId = -1;
    st->m_groupCount = 0;
    st->m_staleMs = 0;

    st->m_mounted = false;
}

XVfdM512* HsfServerIoVfd_device(const HsfServerIoVfd* st)
{
    return st ? st->m_dev : NULL;
}

bool HsfServerIoVfd_isMounted(const HsfServerIoVfd* st)
{
    return st && st->m_mounted;
}

/* ==================== 快照陈旧基线（随轮转周期） ==================== */

uint32_t HsfServerIoVfd_applyStaleMs(HsfServerIoVfd* st, int pollMs)
{
    uint32_t roundMs = 0u;
    uint32_t ms;
    int tickMs = pollMs;
    int i;
    if (!st || !st->m_mounted) return 0;
    /* [第 4 代：不问 Hub] 块的实际刷新周期由链路的 BlockPeriod 槽如实回报
     * （= 总线拍长 × 本站读组数，总线轮转已含在内），从通道组取；尚未
     * 回报（首拍前）退回「调用方拍长 × 轮询块数」估算。 */
    for (i = 0; i < XIO_BLOCK_CAP; ++i) {
        const uint32_t p = XIoDataGroup_periodMs(st->m_group, (uint16_t)i);
        if (p > 0) { roundMs = p; break; }
    }
    if (roundMs == 0u && tickMs > 0 && st->m_groupCount > 0) {
        roundMs = (uint32_t)tickMs * (uint32_t)st->m_groupCount;
    }
    ms = HSF_VFD_STALE_MS;
    if (roundMs > 0u) {
        const uint32_t byRound = roundMs * 2u;   /* 容一圈抖动（旧口径保持） */
        if (byRound > ms) ms = byRound;
    }
    st->m_staleMs = ms;
    /* [第 4 代] setStaleMs 的语义已改成「写通道组的块基线」（基线只能把
     * 门限抬长；最终门限 = max(基线, 实际刷新周期 × 3) 由组统一判），
     * 设备层与站层都不再自判陈旧。 */
    if (st->m_dev) XVfdDevice_setStaleMs((XVfdDevice*)st->m_dev, ms);
    XPrintf("HsfServerIoVfd: 陈旧基线 %ums（轮询块=%d 拍长=%dms 轮转=%ums）\n",
            (unsigned)ms, st->m_groupCount, tickMs, (unsigned)roundMs);
    return ms;
}
