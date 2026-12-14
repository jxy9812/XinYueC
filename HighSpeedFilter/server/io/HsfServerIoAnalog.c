
/**
 * @file       HsfServerIoAnalog.c
 * @brief      服务端模拟量站实现（8 路 4-20mA，Modbus-TCP）。
 * @details    [2026-12-06 XIoData 第 4 代] 装配顺序：TCP 客户端 + 连接参数 →
 *             挂 Hub（addDevice）→ 建声明表（XIoTable：一块 IR 连续段，
 *             块带 XModbusBlockAddr；点 = μA 定点标度 XIO_DESC_NUMDEN）→
 *             组 + 链路 → XIoAssembly_mount → XIoDataGroup_start →
 *             connectAll。映射段/虚拟地址/轮询节拍全由链路自动完成。
 *             TCP 连不上不算装配失败（Hub 重连自愈）。
 *
 *             [标度逐位等价] 旧 int32 定点标度（num=1000、den=shunt、
 *             offset=0）的公式 eng = raw × 1000 ÷ shunt + 0（int64 域、
 *             向零取整）与 XIoCodec 的 NumDen 标度逐位一致；shunt 是装配
 *             期参数 ⇒ 声明表在 mount 时构建、存放在站结构体（组借用 spec
 *             须覆盖组生命周期）。
 */
#include "HsfServerIoAnalog.h"
#include "XMemory.h"

#include "XModbusHub.h"
#include "XModbusTcpClient.h"
#include "XModbusDevice.h"
#include "XModbusClient.h"
#include "XIoDataGroup.h"
#include "XIoCodec.h"
#include "XVariant.h"
#include "XPrintf.h"
#include "XDateTime.h"
#include <string.h>

/** @brief 块 id：整个站只有一块（全部通道的 IR 连续段）。 */
#define HSF_ANALOG_BLOCK_AI     0

/**
 * @brief 块陈旧判定基线（毫秒）。
 * @details 旧链路缺省门限 XMODBUSLINK_STALE_MS=5000。第 4 代门限 =
 *          max(本基线, 实际刷新周期 × 3)：200ms 采集 ⇒ 600ms，仍取 5000，
 *          与历史行为一致。
 */
#define HSF_ANALOG_STALE_MS     5000u

/* ==================== 静态点名 ==================== */

/** @brief AI 点名（下标 = 通道号；m_tag 是借用，必须静态串）。 */
static const char* kAnalogTagAi[HSF_ANALOG_MAX_CHANNELS] = {
    "AI1", "AI2", "AI3", "AI4", "AI5", "AI6", "AI7", "AI8"
};

/* ==================== 内部辅助 ==================== */

/**
 * @brief 建连接参数变体并写入设备连接参数表。
 * @return 写入成功返回 true。
 */
static bool analogSetConnParam(XModbusDevice* dev, int param, bool isStr,
                               int i, const char* str)
{
    XVariant* v = isStr ? XVariant_create_utf8_str(str)
                        : XVariant_create_int(i);
    if (!v) return false;
    /* 拷贝语义：value 为借用，设备内深拷贝后不取得所有权，故设完由本函数
       释放自建对象；该 API 无返回值，参数非法时设备保持不变。 */
    XModbusDevice_setConnectionParameter(dev,
                                         (XModbusDevice_ConnectionParameter)param, v);
    XClassDelete((XClass*)v);
    return true;
}

/**
 * @brief 构建声明表（存放进站结构体；组借用 spec）。
 * @param st 目标站。
 * @param channels 通道数（已夹 1..HSF_ANALOG_MAX_CHANNELS）。
 * @param shunt 采样电阻整数欧姆（已夹 >=1；作 NumDen 分母，非 0 合法）。
 * @param pollMs 采集周期（毫秒）。
 * @return 无。
 * @details 一块 = 一帧读回的连续 IR 段：远端 0 起、count = 通道数（与旧
 *          映射段 remoteStart=0 一致）；寄存器每格 2 字节、高字节在前 ⇒
 *          点 n 落在块内偏移 2n，描述 XIO_DESC_NUMDEN(U16, 1000, shunt, 0)。
 */
static void analogBuildTable(HsfServerIoAnalog* st, int channels, int shunt,
                             int pollMs)
{
    int i;
    memset(&st->m_blockAddr, 0, sizeof(st->m_blockAddr));
    memset(&st->m_blockSpec, 0, sizeof(st->m_blockSpec));
    memset(st->m_pointSpecs, 0, sizeof(st->m_pointSpecs));
    memset(&st->m_table, 0, sizeof(st->m_table));

    st->m_blockAddr.m_area = (uint8_t)XModbusInputRegisters;
    st->m_blockAddr.m_address = 0u;                    /* 远端 0 起。 */
    st->m_blockAddr.m_count = (uint16_t)channels;

    st->m_blockSpec.m_id = (uint16_t)HSF_ANALOG_BLOCK_AI;
    st->m_blockSpec.m_name = "ai";
    st->m_blockSpec.m_byteLen = (uint16_t)(channels * 2);   /* 每格 2 字节。 */
    st->m_blockSpec.m_periodMs = (uint32_t)pollMs;
    st->m_blockSpec.m_staleMs = HSF_ANALOG_STALE_MS;
    st->m_blockSpec.m_native = &st->m_blockAddr;

    for (i = 0; i < channels; ++i) {
        XIoPointSpec* p = &st->m_pointSpecs[i];
        p->m_role = (uint16_t)i;                       /* role = 通道号。 */
        p->m_blockId = (uint16_t)HSF_ANALOG_BLOCK_AI;
        p->m_offset = (uint32_t)(i * 2);
        p->m_access = XIoAccess_Read;
        /* μA 定点：eng = raw × 1000 ÷ shunt + 0（与旧 int32 定点标度
         * 逐位等价：int64 域、向零取整；U16 高字节在前即大端）。
         * [紧凑描述 2026-12-11] 标度参数走 union 的 NumDen 视图（double
         * 存储 int32 值，精确）；其余字段已由上方 memset 归零。 */
        p->m_desc.m_format = (uint8_t)XIoFormat_U16;
        p->m_desc.m_order = (uint8_t)XIoByteOrder_ABCD;
        p->m_desc.m_scaleKind = (uint8_t)XIoScale_NumDen;
        p->m_desc.m_scale.m_nd.m_num = 1000.0;
        p->m_desc.m_scale.m_nd.m_den = (double)shunt;
        p->m_tag = kAnalogTagAi[i];
    }

    st->m_table.m_name = "中盛 8 路 4-20mA";
    st->m_table.m_blocks = &st->m_blockSpec;
    st->m_table.m_blockCount = 1;
    st->m_table.m_points = st->m_pointSpecs;
    st->m_table.m_pointCount = channels;
}

/**
 * @brief 组 qualityChanged 槽：块质量跃迁打诊断日志。
 * @param receiver 连接的接收者（本站）；**不是**组，禁止按组强转。
 * @param args 信号参数（uint16 blockId, int quality）。
 * @return 无。
 * @details 信号只在跃迁沿发射，天然限频；现场「8 路一起变 --」时这条
 *          日志给出链路层时间线。
 */
static void analogOnQualityChanged(XObject* receiver, XVarList* args)
{
    uint16_t blockId;
    int quality;
    if (!receiver || !args) return;
    XVarList_args_2(args, uint16_t, blockIdArg, int, qualityArg);
    blockId = blockIdArg;
    quality = qualityArg;
    if (quality == (int)XIoQuality_Good) return;   /* 恢复正常不必刷屏。 */
    XPrintf("HsfServerIoAnalog: AI 块（id=%u）质量 → %s\n",
            (unsigned)blockId, XIoQuality_name(quality));
}

/* ==================== 生命周期 ==================== */

static void VHsfServerIoAnalog_deinit(XObject* obj)
{
    HsfServerIoAnalog* st = (HsfServerIoAnalog*)obj;
    if (!st) return;
    HsfServerIoAnalog_unmount(st);
    XClass_Deinit_Parent(XObject, obj);
}

XVtable* HsfServerIoAnalog_class_init(void)
{
    XVTABLE_INIT_DEFAULT(HsfServerIoAnalog)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VHsfServerIoAnalog_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(HsfServerIoAnalog);
    return XVTABLE_DEFAULT;
}

void HsfServerIoAnalog_init(HsfServerIoAnalog* st)
{
    if (!st) return;
    XMemset(st, 0, sizeof(*st));
    XObject_init((XObject*)st);
    XClassGetVtable(st) = HsfServerIoAnalog_class_init();
    st->m_devId = -1;
    st->m_mounted = false;
}

/* ==================== 装配 ==================== */

/**
 * @brief 站装配核心：客户端已建好 → 挂 Hub → 建表装配 → 订阅 → 启动。
 * @param st 目标站。
 * @param client 客户端（**所有权转移给 Hub**）。
 * @param unitId 从站 Unit ID（链路从站号）。
 * @param channels 通道数（已夹到 1..8）。
 * @param shunt 采样电阻整数欧姆（已夹到 >=1）。
 * @param pollMs 采集周期。
 * @return 成功 true；失败时已完成内部清理。
 */
static bool analogMountCore(HsfServerIoAnalog* st, XModbusClient* client,
                            int unitId, int channels, int shunt, int pollMs)
{
    XIoDataGroup* group;
    XModbusLink* link;

    st->m_hub = XModbusHub_create();
    st->m_client = client;              /* 仅用于诊断查询；所有权在 Hub。 */
    if (!st->m_hub || !client) {
        XPrintf("HsfServerIoAnalog: Hub/客户端创建失败\n");
        goto fail;
    }
    /* Hub 上只做 addDevice：映射段、虚拟地址、节拍全部由链路自动完成。 */
    st->m_devId = XModbusHub_addDevice_2(st->m_hub, client, "ai-8ch");
    if (st->m_devId < 0) {
        XPrintf("HsfServerIoAnalog: 客户端挂 Hub 失败\n");
        return false;                   /* addDevice 失败不接管客户端。 */
    }

    analogBuildTable(st, channels, shunt, pollMs);
    group = XIoDataGroup_create();
    link = XModbusLink_create(st->m_hub, st->m_devId, (uint8_t)unitId);
    if (!group || !link) {
        XPrintf("HsfServerIoAnalog: 站组/链路装配失败\n");
        if (group) XClassDelete((XClass*)group);
        if (link) XClassDelete((XClass*)link);
        goto fail;
    }
    st->m_group = group;
    st->m_link = link;
    /* 装配四步（挂链路 → 登记块 → 登记点 → 按声明周期设调度）一体完成。 */
    if (!XIoAssembly_mount(st->m_group, (XIoLink*)st->m_link, &st->m_table)) {
        XPrintf("HsfServerIoAnalog: 声明表装配失败\n");
        goto fail;
    }
    /* 质量跃迁诊断订阅（本站只读不写，无 writeFinished 可对）。 */
    st->m_qualityConn =
        XObject_connect((XObject*)st->m_group,
                        XSignal(XIoDataGroup_qualityChanged_signal),
                        (XObject*)st, analogOnQualityChanged,
                        XConnectionType_Direct | XConnectionType_RawReceiver);
    if (!st->m_qualityConn) {
        XPrintf("HsfServerIoAnalog: 组信号订阅失败\n");
        goto fail;
    }
    /* 启动：链路订阅 Hub 信号 + 质量巡检 + 按已登记调度拉起轮询。 */
    if (!XIoDataGroup_start(st->m_group))
        XPrintf("HsfServerIoAnalog: 通道组启动失败\n");
    /* 连接建立（传输层动作；链路只管订阅与轮询编排）。 */
    XModbusHub_connectAll(st->m_hub);
    st->m_channelCount = channels;
    st->m_shuntOhm = shunt;
    st->m_mounted = true;
    /* [注入链路：挂自愈看门狗] 真机装配（mount 建 TCP 客户端）不置
     * m_injected，行为与历史一致。 */
    if (st->m_injected) {
        HsfServerBusHeal_arm(&st->m_heal, client, pollMs,
                             (uint64_t)XDateTime_currentMSecsSinceEpoch());
        XPrintf("HsfServerIoAnalog: 注入链路自愈已启用（失联重连 + 数据停滞"
                "重挂 %dms 定时器）\n", pollMs);
    }
    return true;

fail:
    HsfServerIoAnalog_unmount(st);
    return false;
}

bool HsfServerIoAnalog_mount(HsfServerIoAnalog* st, const char* host, int port,
                             int unitId, int channels, double shuntOhm,
                             int pollMs)
{
    XModbusTcpClient* client;
    int shunt = (int)(shuntOhm + 0.5);

    if (!st || st->m_mounted) return false;
    if (!host || !host[0]) return false;
    if (channels <= 0) return false;
    if (channels > HSF_ANALOG_MAX_CHANNELS) channels = HSF_ANALOG_MAX_CHANNELS;
    if (shunt <= 0) shunt = 1;

    client = XModbusTcpClient_create();
    if (!client) {
        XPrintf("HsfServerIoAnalog: 客户端创建失败\n");
        return false;
    }
    analogSetConnParam((XModbusDevice*)client,
                       XModbusDevice_NetworkAddressParameter, true, 0, host);
    analogSetConnParam((XModbusDevice*)client,
                       XModbusDevice_NetworkPortParameter, false, port, NULL);
    if (!analogMountCore(st, (XModbusClient*)client, unitId, channels, shunt,
                         pollMs)) {
        return false;
    }
    XPrintf("HsfServerIoAnalog: %s:%d 装配完成（%d 路，采集 %dms）\n",
            host, port, channels, pollMs);
    return true;
}

bool HsfServerIoAnalog_mountWithClient(HsfServerIoAnalog* st,
                                       struct XModbusClient* client,
                                       int unitId, int channels,
                                       double shuntOhm, int pollMs)
{
    int shunt = (int)(shuntOhm + 0.5);

    if (!st || st->m_mounted || !client) return false;
    if (channels <= 0) return false;
    if (channels > HSF_ANALOG_MAX_CHANNELS) channels = HSF_ANALOG_MAX_CHANNELS;
    if (shunt <= 0) shunt = 1;

    /* [注入链路标记] 客户端由调用方给（模拟设备/单测），底层可能是没有
     * 任何重连实现的虚拟客户端 ⇒ 装配尾部要挂服务端自愈看门狗。 */
    st->m_injected = true;
    if (!analogMountCore(st, (XModbusClient*)client, unitId, channels, shunt,
                         pollMs)) {
        return false;
    }
    XPrintf("HsfServerIoAnalog: 装配完成（%d 路，注入客户端，采集 %dms）\n",
            channels, pollMs);
    return true;
}

void HsfServerIoAnalog_unmount(HsfServerIoAnalog* st)
{
    if (!st) return;
    /* 看门狗先撤：下面会把 Hub/客户端整体释放。 */
    HsfServerBusHeal_disarm(&st->m_heal);
    st->m_injected = false;
    if (st->m_qualityConn) {
        XObject_disconnect_2(st->m_qualityConn);
        st->m_qualityConn = NULL;
    }
    /* 组先停（停巡检 + 停链路 + 在途请求落定）再删；块与点由组托管释放。
     * 链路在组之后删（组析构可能触碰链路）。 */
    if (st->m_group) {
        XIoDataGroup_stop(st->m_group);
        XClassDelete((XClass*)st->m_group);
        st->m_group = NULL;
    }
    if (st->m_link)  { XClassDelete((XClass*)st->m_link);  st->m_link = NULL; }
    if (st->m_hub)   {
        XModbusHub_stopPolling(st->m_hub);
        XModbusHub_disconnectAll(st->m_hub);
        XClassDelete((XClass*)st->m_hub);
        st->m_hub = NULL;
    }
    st->m_client = NULL;      /* 所有权在 Hub，随 Hub 释放。 */
    st->m_devId = -1;
    st->m_channelCount = 0;
    st->m_mounted = false;
}

/* ==================== 查询 ==================== */

int HsfServerIoAnalog_values(const HsfServerIoAnalog* st, double* outMA,
                             bool* outValid, int maxCount)
{
    int ch;
    int n;
    if (!st || !st->m_mounted || !st->m_group || !outMA) return 0;
    n = maxCount < st->m_channelCount ? maxCount : st->m_channelCount;
    for (ch = 0; ch < n; ++ch) {
        int32_t eng = 0;
        /* 值快照是纯内存读；读到过值（hasValue）即"该通道有效"。 */
        bool valid = XIoDataGroup_valueInt32(st->m_group, (uint16_t)ch, &eng);
        outMA[ch] = valid ? ((double)eng / 1000.0) : 0.0;   /* μA → mA。 */
        if (outValid) outValid[ch] = valid;
    }
    return n;
}

int HsfServerIoAnalog_rawValues(const HsfServerIoAnalog* st, int32_t* outRaw,
                                bool* outValid, int maxCount)
{
    int ch;
    int n;
    if (!st || !st->m_mounted || !st->m_group || !outRaw) return 0;
    n = maxCount < st->m_channelCount ? maxCount : st->m_channelCount;
    for (ch = 0; ch < n; ++ch) {
        int32_t eng = 0;
        bool valid = XIoDataGroup_valueInt32(st->m_group, (uint16_t)ch, &eng);
        /* 原始毫伏值反推：raw = eng × shunt / 1000（标度逆运算）。
         * [旧实现写死 249.0，与缺省采样电阻恰好相等；按成员值反推才与
         * mount 的 shuntOhm 参数自洽，缺省装配下数值不变。] */
        outRaw[ch] = valid
            ? (int32_t)((double)eng * (double)st->m_shuntOhm / 1000.0)
            : 0;
        if (outValid) outValid[ch] = valid;
    }
    return n;
}

XModbusHub* HsfServerIoAnalog_hub(const HsfServerIoAnalog* st)
{
    return st ? st->m_hub : NULL;
}

bool HsfServerIoAnalog_setPollMs(HsfServerIoAnalog* st, int ms)
{
    if (!st || !st->m_mounted || !st->m_group) return false;
    /* 第 4 代：块级调度 = 唯一节拍入口（<=0 = 停采，写回正常周期即恢复）。 */
    return XIoDataGroup_setSchedule(st->m_group,
                                       (uint16_t)HSF_ANALOG_BLOCK_AI,
                                       (uint32_t)((ms > 0) ? ms : 0),
                                       ms > 0);
}

bool HsfServerIoAnalog_isMounted(const HsfServerIoAnalog* st)
{
    return st && st->m_mounted;
}

/* ==================== 注入链路自愈 ==================== */

/**
 * @brief 跑一拍自愈检查（与 485 两路/数字量站同一套策略）。
 * @details [为什么需要] 模拟链路注入的 XModbusVirtualClient 没有重连实现，
 *          设备一旦被判失联或轮询定时器被误杀，8 路模拟量就永久陈旧
 *          （现场同款故障已见于温湿度/流量计/阀反馈）。真机装配不启用。
 */
bool HsfServerIoAnalog_watchdog(HsfServerIoAnalog* st, uint64_t nowMs)
{
    if (!st || !st->m_mounted || !st->m_hub || !st->m_injected) return false;
    return HsfServerBusHeal_step(&st->m_heal, st->m_hub, st->m_devId,
                                 st->m_client, "模拟量站", nowMs);
}
