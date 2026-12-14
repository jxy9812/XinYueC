/**
 * @file       xvfd_harness.h
 * @brief      变频器端到端测试/演示装配脚手架（头文件内联，仅 Test 域使用）。
 * @details    [2026-12-06 XIoData 第 4 代] 装配流程收窄为五步，脚手架不再
 *             持有任何地址知识（旧版的手工映射段登记 / 虚拟地址 bump 分配 /
 *             逐点绑定全部删除）：
 *               1) Hub：XModbusHub_create + addDevice（每从站一条客户端）；
 *               2) 链路：**每台从站一个 XModbusLink**（构造参数
 *                  hub + deviceId + unitId），各自挂一条独立通道组——role 是
 *                  组内下标，多站共用一组必然冲突（两台变频器都有 StatusWord）；
 *               3) 声明表：品牌 ioTable（XVfdM512_ioTable / XVfdAtv61_ioTable），
 *                  块地址（XModbusBlockAddr）与采集周期全在表里；
 *               4) 装配：XVfdDevice_mount(dev, group, link, table) 一次装完
 *                  （内部做 XIoAssembly_mount + 全部语义槽绑定）。参数点已
 *                  **全部预声明**在表里（role = XVFD_PARAM_ROLE_BASE + paramId，
 *                  落在周期为 0 的按需块），不再惰性挂载；从站约束经
 *                  XModbusLink_setUnitLimits 下发（品牌 XVfdUnitProtocol 逐字段
 *                  翻译成 XModbusHubUnitLimits）；
 *               5) 启动：XIoDataGroup_start（起链路服务与陈旧巡检）。
 *             Hub 的映射 / 轮询区 / 轮询周期不再由脚手架设置——XModbusLink 在
 *             登记块与设调度时自动完成。虚拟地址由链路在 Hub 统一虚拟空间里
 *             分配；需要知道「某块落在哪个虚拟区间」用 XModbusLink_queryBlock。
 *             依赖方向：本脚手架可 include XModbus（测试域特权），XVfd 库本身
 *             不 include 任何 XModbus 头。
 */
#ifndef XVFD_HARNESS_H
#define XVFD_HARNESS_H

#include "CXinYueConfig.h"
#include "XMemory.h"
#include "XIndustry_config.h"
#include "XModbus_config.h"

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON && XINDUSTRY_MODBUS_ON && XMODBUS_HUB_ON

#include <string.h>
#include "XModbusHub.h"
#include "XPrintf.h"
#include "XIoData/XIoDataGroup.h"
#include "XIoData/XIoTable.h"
#include "XModbus/XModbusLink.h"
#include "XVfd/XVfdDevice.h"
#include "XVfd/XVfdBind.h"

/** @brief 单脚手架可挂从站数上限。 */
#define XVFD_HARNESS_STATION_CAP 8

/**
 * @brief 单站的装配上下文（一个通道组 + 一条链路 + 一张声明表）。
 */
typedef struct XvfdHarnessStation {
    XIoDataGroup* m_group;        /**< 本站独立通道组（role 在组内唯一） */
    XModbusLink* m_link;             /**< 本站独立链路（每台从站一个；共用 Hub） */
    XModbusClient* m_client;         /**< 本站客户端（借用；所有权归 Hub） */
    int m_devId;                     /**< 设备句柄（-1=槽位空闲） */
    int m_unitId;                    /**< 从站地址 */
    const XIoTable* m_table;         /**< 品牌声明表（借用；mount 时记下） */
} XvfdHarnessStation;

/**
 * @brief 装配脚手架。
 */
typedef struct XvfdHarness {
    XModbusHub* m_hub;              /**< 聚合设备（映射由 XModbusLink 登记） */
    XvfdHarnessStation m_stations[XVFD_HARNESS_STATION_CAP]; /**< 各站上下文 */
    int m_stationCount;             /**< 已注入站数 */
} XvfdHarness;

/**
 * @brief 初始化脚手架（只建 Hub；组与链路随 AddStation 建立）。
 * @param h 脚手架；不能为 NULL。
 * @return 成功返回 true。
 */
static bool xvfdHarnessInit(XvfdHarness* h)
{
    int i;
    if (!h) return false;
    memset(h, 0, sizeof(*h));
    h->m_hub = XModbusHub_create();
    for (i = 0; i < XVFD_HARNESS_STATION_CAP; ++i) {
        h->m_stations[i].m_devId = -1;   /* 站上下文槽位空闲标记 */
    }
    return (h->m_hub != NULL);
}

/**
 * @brief 找站上下文（按设备句柄）。
 * @param h 脚手架。
 * @param devId 设备句柄。
 * @return 站上下文；未找到返回 NULL。
 */
static XvfdHarnessStation* xvfdHarnessStation(XvfdHarness* h, int devId)
{
    int i;
    if (!h) return NULL;
    for (i = 0; i < h->m_stationCount; ++i) {
        if (h->m_stations[i].m_devId == devId) return &h->m_stations[i];
    }
    return NULL;
}

/**
 * @brief 注入一条总线上的从站（同一 client 可挂多站号），并建好本站的
 *        独立通道组与链路（每台从站一个 XModbusLink）。
 * @param h 脚手架。
 * @param client Modbus 客户端（借用）。
 * @param unitId 从站地址。
 * @param name 设备名（借用）。
 * @return 设备句柄（>0）；失败返回 -1。
 * @note [2026-11-02 多站] 每站独立一个通道组 + 一个链路：role 是组内下标，
 *       多站共用一组会因同名语义槽（StatusWord 等）直接冲突；链路可共用 Hub，
 *       但从站约束与块登记必须各从站一份。
 */
static int xvfdHarnessAddStation(XvfdHarness* h, XModbusClient* client, int unitId,
                                 const char* name)
{
    int devId;
    XvfdHarnessStation* st;
    if (!h || !client || !h->m_hub) return -1;
    if (h->m_stationCount >= XVFD_HARNESS_STATION_CAP) return -1;
    devId = XModbusHub_addDevice_2(h->m_hub, client, name);
    if (devId <= 0) return -1;
    st = &h->m_stations[h->m_stationCount];
    memset(st, 0, sizeof(*st));
    st->m_devId = devId;
    st->m_unitId = unitId;
    st->m_client = client;
    st->m_group = XIoDataGroup_create();
    st->m_link = XModbusLink_create(h->m_hub, devId, (uint8_t)unitId);
    if (!st->m_group || !st->m_link) return -1;
    XIoDataGroup_setLink(st->m_group, (XIoLink*)st->m_link);
    ++h->m_stationCount;
    return devId;
}

/**
 * @brief 按品牌声明表装配一个从站：从站约束下发 + XVfdDevice_mount 一次装完。
 * @param h 脚手架。
 * @param dev 设备（XVfdDevice 派生；mount 内部完成挂接与语义槽绑定）。
 * @param devId 设备句柄（addStation 返回）。
 * @param unitId 从站地址。
 * @param table 品牌声明表（XVfdM512_ioTable / XVfdAtv61_ioTable；静态 const）。
 * @param protocol 品牌从站约束（XVfdM512_unitProtocol / XVfdAtv61_unitProtocol）；
 *                 可为 NULL（不登记约束）。
 * @return 全部成功返回 true；任一步失败返回 false。
 * @details 参数点**不再惰性挂载**：品牌表已把全部参数点预声明在周期为 0 的
 *          按需块里（role = XVFD_PARAM_ROLE_BASE + paramId），mount 一并绑定。
 *          虚拟地址由 XModbusLink 在登记块时自动分配；采集周期由表里的
 *          m_periodMs 经 XIoAssembly 设调度。
 */
static bool xvfdHarnessMount(XvfdHarness* h, XVfdDevice* dev, int devId, int unitId,
                             const XIoTable* table, const XVfdUnitProtocol* protocol)

{
    XvfdHarnessStation* st;
    if (!h || !dev || !table) return false;
    st = xvfdHarnessStation(h, devId);
    if (!st || !st->m_group || !st->m_link || st->m_unitId != unitId) return false;
    /* 从站协议约束（品牌层中立表达 → 链路从站约束，逐字段翻译不靠布局巧合）。
     * 必须在登记块（mount）之前下发，块表规划才能按约束执行。 */
    if (protocol) {
        XModbusHubUnitLimits lim;
        /* [2026-11-05 实锅：调试填充值卡死轮询] 凡"逐字段赋值"的结构体必须
         * 先清零：漏一个字段的代价随该字段语义放大（m_minPollIntervalMs 曾
         * 留成 0xCCCCCCCC ⇒ 34 亿毫秒 ⇒ 该从站整站哑掉）。 */
        XMemset(&lim, 0, sizeof(lim));

        lim.m_maxReadRegisters = protocol->m_maxReadRegisters;
        lim.m_rangeBarrier = protocol->m_rangeBarrier;
        lim.m_singleWriteOnly = protocol->m_singleWriteOnly;
        lim.m_minPollIntervalMs = 0;   /* 脚手架不降频。 */
        lim.m_preTxQuietMs = 0;        /* 测试从站不发前静默闸。 */
        XModbusLink_setUnitLimits(st->m_link, &lim);
    }
    st->m_table = table;
    /* 一次装完：XIoAssembly_mount（块+点+调度）+ 全部语义槽绑定（含参数点），
     * 并挂接通道组、订阅组信号、起快照发布定时器。 */
    if (!XVfdDevice_mount(dev, st->m_group, (XIoLink*)st->m_link, table)) {
        XPrintf("[xvfd-harness] mount(devId=%d unit=%d) 失败\n", devId, unitId);
        return false;
    }
    return true;
}

/**
 * @brief 启动（装配完成后调用一次）：起各站通道组采集，再连总线客户端。
 * @param h 脚手架。
 * @return 无。
 * @note [2026-12-06 第 4 代] 映射提交与轮询参数（轮询区/轮询周期）不再由
 *       脚手架设置——XModbusLink 在登记块与设调度时自动完成；这里只保留
 *       两个与链路无关的总线级行为开关（写合并窗口、从站退避），然后
 *       XIoDataGroup_start + connectAll。
 */
static void xvfdHarnessStart(XvfdHarness* h)
{
    int i;
    if (!h || !h->m_hub) return;
    /* 命令字同址连写（如 CiA402 序列 0x0006→0x0007→0x000F）不允许被
     * 写合并窗口折叠，关闭合并（受理即下发）。 */
    XModbusHub_setWriteCoalesceMs(h->m_hub, 0);
    XModbusHub_setUnitBackoff(h->m_hub, 1000, 1000); /* 测试免退避干扰 */
    /* [2026-12-06 设备节拍兜底] 设备节拍由 XModbusLink 按「期望周期 ÷ 本
     * 从站读组数」自动算出（xmodbusLinkWantMs），**只有当链路存在启用
     * 块时才非 0**；一旦算出 0，Hub 就沿用缺省 1000ms/拍 ⇒ 27 个读组要
     * 27 秒才转完一圈，测试的 2.5~3s 等待窗口连十分之一圈都盖不住
     * （实证：xvfd-bus485 的 hubDumpStallDiag 里大量「最后回填=从未」）。
     * 这里给缺省值兜底（旧版脚手架同样显式 setPollIntervalDefault(50)），
     * 链路自己的 recalcBus 若算出更小值仍会覆盖它。 */
    XModbusHub_setPollIntervalDefault(h->m_hub, 20);
    for (i = 0; i < h->m_stationCount; ++i) {
        XvfdHarnessStation* st = &h->m_stations[i];
        if (!st->m_group) continue;
        /* [2026-12-06] setPollIntervalDefault 只影响**之后**加入的设备；
         * 本脚手架的设备在 AddStation 阶段就按当时的缺省（1000ms）落了
         * pollIntervalMs ⇒ 必须逐设备显式设回，否则 27 组要 27 秒才转完
         * 一圈（链路 recalcBus 若算出更小值仍会再覆盖）。 */
        if (st->m_devId > 0) {
            (void)XModbusHub_setPollInterval(h->m_hub, st->m_devId, 20);
        }
        if (!XIoDataGroup_start(st->m_group)) {
            XPrintf("[xvfd-harness] 站 dev=%d 通道组启动失败\n", st->m_devId);
        }
        /* 未连接设备补连（拓扑段已连的不重复 open，见下方注释）。 */
        if (st->m_client &&
            XModbusDevice_state((XModbusDevice*)st->m_client) !=
                XModbusDevice_ConnectedState) {
            (void)XModbusDevice_connectDevice((XModbusDevice*)st->m_client);
        }
    }
    /* [2026-12-06 二次 open 根修] 保留说明：不要改回无条件
     * XModbusHub_connectAll——拓扑段已对每站 client 调过 connectDevice，
     * 而 TcpClient 的 open 是无条件 `connectToHost`（不判是否已连接），
     * 二次 open 会在已连上的 socket 上再发一次连接请求 ⇒ 服务端侧连接
     * 被替换/半开 ⇒ 请求照发、应答进不来（症状：组全可发却从未回填、
     * 失败计数停在 0）。 */
}

/**
 * @brief 拆除脚手架（先停并摘各组链路 → 删组与链路 → 收 Hub）。
 * @param h 脚手架。
 * @return 无。
 * @note 设备（XVfdDevice）由调用方先 detach：它借用通道组，组删除前必须解挂。
 */
static void xvfdHarnessDestroy(XvfdHarness* h)
{
    int i;
    if (!h) return;
    for (i = 0; i < XVFD_HARNESS_STATION_CAP; ++i) {
        XvfdHarnessStation* st = &h->m_stations[i];
        if (st->m_group) {
            /* 组持有 link 的借用指针：先停组（起陈旧巡检/在途收口），
             * 摘 link，再删组，最后删 link。装配失败的组可能从未 Start，
             * 对未启动的组跳过 Stop（Stop 契约不要求可重入）。 */
            if (XIoDataGroup_isStarted(st->m_group)) {
                XIoDataGroup_stop(st->m_group);
            }
            XIoDataGroup_setLink(st->m_group, NULL);
            XClassDelete((XClass*)st->m_group);
            st->m_group = NULL;
        }
        if (st->m_link) {
            XClassDelete((XClass*)st->m_link);
            st->m_link = NULL;
        }
        st->m_devId = -1;
        st->m_table = NULL;
    }
    h->m_stationCount = 0;
    if (h->m_hub) {
        XModbusHub_stopPolling(h->m_hub);
        XObject_deleteLater((XObject*)h->m_hub);
        h->m_hub = NULL;
    }
}

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON && XINDUSTRY_MODBUS_ON && XMODBUS_HUB_ON */
#endif /* XVFD_HARNESS_H */
