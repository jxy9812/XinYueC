
/**
 * @file       HsfServerIoTempHum.c
 * @brief      服务端温湿度站实现（XIoData 第 4 代契约装配）。
 * @details    装配顺序（对齐 GUIDE 3.1 调用方装配范本，与变频器站同款）：
 *               1) 站通道组 + 站链路：XModbusLink_create(Hub, 设备号, 站号)，
 *                  一台从站一个链路；
 *               2) 从站协议约束经 XModbusLink_setUnitLimits 交给链路
 *                  （块读上限 20 / 一帧不跨组 / 只允许单写 / 真实节拍）；
 *               3) XIoAssembly_mount(group, link, 表)：挂链路 + 登记块与
 *                  点 + 按声明周期设调度。映射段、虚拟地址、轮询节拍由
 *                  链路在登记块时自动完成，本模块不再手工建段/建点/绑点。
 *               4) 设备抽象挂组 + XIoDataGroup_start 启动采集与质量巡检。
 *             [质量口径] 只问 XIoDataGroup_quality/isGood：门限 =
 *             max(块声明基线, 链路回报的实际刷新周期 × 3)（下限 200ms），
 *             组统一判——旧实现里「站级 Hub 数据新鲜度判一遍 + 设备层
 *             再判一遍」的双层口径收成一层，陈旧阈值随采集周期联动
 *             （2026-11-10 现场"周期改大后界面抖"）由组天然满足。
 *             [负温折返必须留在站层] 温度原生字 raw>=10000 表示负温，折返
 *             是分段映射，数据描述表达不了；值从块的原始字节副本
 *             （XIoBlock_raw，寄存器区高字节在前）解出后经 decodeTemp
 *             折返，对外保持 0.1℃ 定点口径。
 */
#include "HsfServerIoTempHum.h"
#include "XMemory.h"

#include "HsfServerConfig.h"
#include "HsfServerBus.h"

#include "XModbusHub.h"          /* XModbusRegisterType / XModbusHubUnitLimits。 */
#include "XModbusLink.h"
#include "XIoLink.h"
#include "XIoDataGroup.h"
#include "XIoBlock.h"
#include "XIoTable.h"
#include "XTempHumTransmitter.h"
#include "XPrintf.h"
#include <string.h>

/* ==================== 内部常量 ==================== */

/** @brief 从站寄存器 0000H/0001H 的远端地址（固定：手册输入寄存器起始）。 */
#define HSF_TEMPHUM_REMOTE_START   0u

/** @brief 从站单帧读寄存器上限（实测 20，非通用 125）。 */
#define HSF_TEMPHUM_MAX_READ_REGS  20u

/** @brief 负温编码阈值（手册 2.1：raw >= 10000 表示负温度）。 */
#define HSF_TEMPHUM_NEG_BASE       10000u

/** @brief 温度/湿度寄存器在站内的偏移（= 组内 role）。 */
#define HSF_TEMPHUM_OFF_TEMP       0
#define HSF_TEMPHUM_OFF_HUM        1

/** @brief 本站数据块 id（声明表内唯一；单块表恒 0）。 */
#define HSF_TEMPHUM_BLOCK_ID       0u

/** @brief 一帧的字节数（2 个寄存器 × 2 字节，高字节在前）。 */
#define HSF_TEMPHUM_FRAME_BYTES    (HSF_TEMPHUM_REG_COUNT * 2u)

/* ==================== 站声明表（块的原生地址随链路：Modbus） ==================== */

/**
 * @brief 温湿度块在 Modbus 侧的原生地址（输入寄存器 0x0000 × 2）。
 * @details 第 4 代里块的原生地址（XIoBlockSpec.m_native）由链路实现解释，
 *          核心不读；设备导出表里放的是协议无关占位（XTempHumBlockAddr），
 *          接 Modbus 总线时由装配方换成链路的地址对象（地址只出现在
 *          声明表与链路实现两处）——这就是那个替换件。
 */
static const XModbusBlockAddr kTempHumModbusAddr = {
    (uint8_t)XModbusInputRegisters,            /* FC04：输入寄存器。 */
    (uint16_t)HSF_TEMPHUM_REMOTE_START,
    (uint16_t)HSF_TEMPHUM_REG_COUNT
};

/**
 * @brief 温湿度块的站级声明（静态 const，生命周期覆盖通道组）。
 * @details 骨架与设备导出表（XTempHumTransmitter_ioTable 的 4 字节窗口）
 *          同款，只有两处装配事实不同：
 *            - m_periodMs = HSF_TEMPHUM_MIN_POLL_MS（500ms）：该从站的
 *              真实节拍（旧装配口径；远端改周期由 applyCollect 运行期覆盖）；
 *            - m_staleMs = HSF_TEMPHUM_STALE_MS（5000ms）：陈旧基线取旧
 *              设备基线宏（组会按实际刷新周期 × 3 再放大，周期改大不用
 *              改这里——2026-11-10 口径由组实现）。
 *          点声明不复制：直接复用设备表的 role 0/1（温度 S16 ÷10、湿度
 *          U16 ÷10），声明表内块 id（0）与点声明的 m_blockId 对齐。
 */
static const XIoBlockSpec kTempHumBusBlocks[] = {
    { HSF_TEMPHUM_BLOCK_ID, "temphum",
      (uint16_t)HSF_TEMPHUM_FRAME_BYTES,
      (uint32_t)HSF_TEMPHUM_MIN_POLL_MS,
      (uint32_t)HSF_TEMPHUM_STALE_MS,
      &kTempHumModbusAddr },
};

/* ==================== 纯解码助手 ==================== */

int32_t HsfServerIoTempHum_decodeTemp(uint16_t raw)
{
    if (raw >= (uint16_t)HSF_TEMPHUM_NEG_BASE)
        return -(int32_t)((uint32_t)raw - HSF_TEMPHUM_NEG_BASE);
    return (int32_t)raw;
}

int32_t HsfServerIoTempHum_decodeHum(uint16_t raw)
{
    return (int32_t)raw;
}

/* ==================== 质量与取值（组统一口径） ==================== */

/**
 * @brief 本站是否在线（数据可信）。
 * @details 三道闸，全部是通道组的口径：
 *            ① 块在周期采集（scheduled）：逐站停用（applyCollect
 *               enabled=false）后块停采，旧口径里停用的站数据必然过期
 *               ⇒ 未在线；组对停采块不按时间判陈旧（质量冻结在最后一拍），
 *               必须在这里显式排除，否则停用的站会顶着旧值显示"在线"。
 *            ② m_staleMs == 0 的覆盖语义：不判陈旧，收到过即恒有效
 *               （与设备层 setStaleMs(0) 同口径，块 lastOkMs 判"收到过"）。
 *            ③ 其余：XIoDataGroup_isGood（组按块基线与实际刷新周期
 *               统一判 Good/Stale，离线由链路报 Offline）。
 * @return 在线 true。
 */
static bool temphumFresh(const HsfServerIoTempHum* st)
{
    XIoBlock* block;
    if (!st || !st->m_mounted || !st->m_group) return false;
    block = XIoDataGroup_block(st->m_group, HSF_TEMPHUM_BLOCK_ID);
    if (!block) return false;
    if (!XIoBlock_scheduled(block)) return false;
    if (st->m_staleMs == 0u)
        return XIoBlock_lastOkMs(block) != 0u;
    /* 两通道同块，质量一致；按温度 role 问一次即可。 */
    return XIoDataGroup_isGood(st->m_group, HSF_TEMPHUM_ROLE_TEMP);
}

/**
 * @brief 从块的原始字节副本解出本站两个工程值（0.1 单位定点）。
 * @param st 目标站（已装配）。
 * @param outTemp/outHum 输出定点值。
 * @return 块上有完整一帧原始数据返回 true。
 * @note [为什么走原始字节不走点值] 设备声明表把温度描述成 S16 ×1÷10，
 *       点的工程值是整℃（整数除丢小数），表达不了本站对外的 0.1 定点
 *       口径，更表达不了负温折返；块的原始副本（寄存器区高字节在前）是
 *       权威数据（XIoBlock_raw），decodeTemp/decodeHum 在这里保持旧口径。
 */
static bool temphumDecodeFrame(const HsfServerIoTempHum* st,
                               int32_t* outTemp, int32_t* outHum)
{
    XIoBlock* block;
    const uint8_t* raw;
    uint32_t len = 0;
    uint16_t tRaw;
    uint16_t hRaw;

    block = XIoDataGroup_block(st->m_group, HSF_TEMPHUM_BLOCK_ID);
    if (!block) return false;
    raw = XIoBlock_raw(block, &len);
    if (!raw || len < HSF_TEMPHUM_FRAME_BYTES) return false;
    /* Modbus 寄存器区网络序（高字节在前）：字0=温度、字1=湿度。 */
    tRaw = (uint16_t)(((uint16_t)raw[HSF_TEMPHUM_OFF_TEMP * 2u] << 8) |
                       (uint16_t)raw[HSF_TEMPHUM_OFF_TEMP * 2u + 1u]);
    hRaw = (uint16_t)(((uint16_t)raw[HSF_TEMPHUM_OFF_HUM * 2u] << 8) |
                       (uint16_t)raw[HSF_TEMPHUM_OFF_HUM * 2u + 1u]);
    *outTemp = HsfServerIoTempHum_decodeTemp(tRaw);
    *outHum = HsfServerIoTempHum_decodeHum(hRaw);
    return true;
}

/* ==================== 生命周期 ==================== */

static void VHsfServerIoTempHum_deinit(XObject* obj);

XVtable* HsfServerIoTempHum_class_init(void)
{
    XVTABLE_INIT_DEFAULT(HsfServerIoTempHum)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VHsfServerIoTempHum_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(HsfServerIoTempHum);
    return XVTABLE_DEFAULT;
}

void HsfServerIoTempHum_init(HsfServerIoTempHum* st)
{
    if (!st) return;
    XMemset(st, 0, sizeof(*st));
    XObject_init((XObject*)st);
    XClassGetVtable(st) = HsfServerIoTempHum_class_init();
    st->m_bus = NULL;
    st->m_group = NULL;
    st->m_link = NULL;
    st->m_dev = NULL;
    st->m_unitId = -1;
    st->m_staleMs = 0;
    st->m_mounted = false;
}

HsfServerIoTempHum* HsfServerIoTempHum_create(void)
{
    HsfServerIoTempHum* st = (HsfServerIoTempHum*)XMemory_malloc(
        sizeof(HsfServerIoTempHum), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!st) return NULL;
    HsfServerIoTempHum_init(st);
    Set_Class_Memory(st, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(st, true);
    return st;
}

/* ==================== 装配 ==================== */

bool HsfServerIoTempHum_mount(HsfServerIoTempHum* st, HsfServerBus* bus,
                              XModbusMapping* map, int unitId,
                              uint16_t vbase, uint32_t staleMs)
{
    XModbusHub* hub;
    int devId;
    XModbusHubUnitLimits lim;
    const XIoTable* devTable;
    XIoTable busTable;
    /* 第 4 代：映射段/虚拟地址由链路在登记块时自动完成，两个形参仅为
     * 兼容签名保留（编排层调用点零改动）。 */
    (void)map;
    (void)vbase;

    if (!st || st->m_mounted) return false;
    if (!bus) return false;
    hub = HsfServerBus_hub(bus);
    devId = HsfServerBus_deviceId(bus);
    if (!hub || devId < 0) {
        XPrintf("HsfServerIoTempHum: 总线未就绪\n");
        return false;
    }

    st->m_bus = bus;
    st->m_unitId = unitId;

    /* ① 站组 + 站链路（一台从站一个链路）。 */
    st->m_group = XIoDataGroup_create();
    st->m_link = XModbusLink_create(hub, devId, (uint8_t)unitId);
    if (!st->m_group || !st->m_link) {
        XPrintf("HsfServerIoTempHum: 站组/链路装配失败（站 %d）\n", unitId);
        goto fail;
    }
    /* ② 从站协议约束（作用域=从站，第 4 代挂在链路上）：块读上限 20 +
     *    一帧不跨通信组边界 + 只允许单寄存器写（本站无写路径）+ 真实节拍。
     *    [必须 memset] 栈上结构体交给框架前一律清零（m_preTxQuietMs 留
     *    栈垃圾会把静默闸顶成天文数字，分级轮询整站哑掉，2026-11-10 实锅）。 */
    XMemset(&lim, 0, sizeof(lim));
    lim.m_maxReadRegisters = (uint16_t)HSF_TEMPHUM_MAX_READ_REGS;
    lim.m_rangeBarrier = true;
    lim.m_singleWriteOnly = true;
    lim.m_minPollIntervalMs = HSF_TEMPHUM_MIN_POLL_MS;
    XModbusLink_setUnitLimits(st->m_link, &lim);
    /* ③ 声明表装配：块声明用本站的 Modbus 地址（设备导出表里是协议无关
     *    占位），点声明复用设备表（role 0=温度、role 1=湿度）。挂链路 +
     *    登记块与点 + 按声明周期设调度一次完成。 */
    devTable = XTempHumTransmitter_ioTable();
    busTable.m_name = "温湿度(485)";
    busTable.m_blocks = kTempHumBusBlocks;
    busTable.m_blockCount = (int)(sizeof(kTempHumBusBlocks) /
                                  sizeof(kTempHumBusBlocks[0]));
    busTable.m_points = devTable ? devTable->m_points : NULL;
    busTable.m_pointCount = devTable ? devTable->m_pointCount : 0;
    if (!XIoAssembly_mount(st->m_group, (XIoLink*)st->m_link, &busTable)) {
        XPrintf("HsfServerIoTempHum: 声明表装配失败（站 %d）\n", unitId);

        goto fail;
    }
    /* ④ 设备抽象（第二级标度直通）。staleMs 先于 attach 设置：>0 由
     *    attach 转发为所在块的组级基线（基线只能抬长）。 */
    st->m_dev = XTempHumTransmitter_create();
    if (!st->m_dev) goto fail;
    XTempHumTransmitter_setStaleMs(st->m_dev, staleMs);
    st->m_staleMs = staleMs;
    if (!XTempHumTransmitter_attach(st->m_dev, st->m_group,
                                    XIoDataGroup_pointAt(st->m_group,
                                                            HSF_TEMPHUM_ROLE_TEMP),
                                    XIoDataGroup_pointAt(st->m_group,
                                                            HSF_TEMPHUM_ROLE_HUM))) {
        XPrintf("HsfServerIoTempHum: 设备挂组失败（站 %d）\n", unitId);
        goto fail;
    }
    /* ⑤ 启动采集 + 质量巡检（取代旧实现里"链路订阅 Hub + 采样定时器"
     *    那两步；链路与 Hub 的订阅在 XModbusLink_create/Start 建立，仍
     *    先于 HsfServerBus_start——首拍初值口径不变）。 */
    if (!XIoDataGroup_start(st->m_group)) {
        XPrintf("HsfServerIoTempHum: 通道组启动失败（站 %d）\n", unitId);
        goto fail;
    }
    st->m_mounted = true;
    XPrintf("HsfServerIoTempHum: 站 %d 装配完成（IR 远端 0x%04X × %u，"
            "周期 %ums，陈旧基线 %ums）\n",
            unitId, (unsigned)HSF_TEMPHUM_REMOTE_START,
            (unsigned)HSF_TEMPHUM_REG_COUNT,
            (unsigned)HSF_TEMPHUM_MIN_POLL_MS, (unsigned)staleMs);
    return true;

fail:
    HsfServerIoTempHum_unmount(st);
    return false;
}

void HsfServerIoTempHum_unmount(HsfServerIoTempHum* st)
{
    if (!st) return;
    /* ① 先删设备（detach 退订组信号 + 清点槽），组随后删，悬垂窗口内
     *    无人发事件。 */
    if (st->m_dev) {
        (void)XTempHumTransmitter_detach(st->m_dev);
        XClassDelete((XClass*)st->m_dev);
        st->m_dev = NULL;
    }
    /* ② 契约要求组析构前先解组与链路的借用（setLink(group, NULL)）。 */
    if (st->m_group) {
        (void)XIoDataGroup_setLink(st->m_group, NULL);
        XClassDelete((XClass*)st->m_group);
        st->m_group = NULL;
    }
    /* ③ 链路最后删（订阅 Hub 信号；本函数须在 HsfServerBus_stop 之前被调）。 */
    if (st->m_link) {
        XClassDelete((XClass*)st->m_link);
        st->m_link = NULL;
    }
    st->m_bus = NULL;
    st->m_unitId = -1;
    st->m_staleMs = 0;
    st->m_mounted = false;
}

static void VHsfServerIoTempHum_deinit(XObject* obj)
{
    HsfServerIoTempHum* st = (HsfServerIoTempHum*)obj;
    if (!st) return;
    HsfServerIoTempHum_unmount(st);
    XClass_Deinit_Parent(XObject, obj);
}

/* ==================== 运行期调度 ==================== */

bool HsfServerIoTempHum_applyCollect(HsfServerIoTempHum* st, uint32_t periodMs,
                                     bool enabled)
{
    bool ok;
    if (!st || !st->m_mounted || !st->m_group) return false;
    ok = XIoDataGroup_setSchedule(st->m_group, HSF_TEMPHUM_BLOCK_ID,
                                     periodMs, enabled);
    /* [陈旧阈值随采集周期联动 2026-11-10 口径] 站级阈值 = max(基线,
     * 周期×HSF_STALE_FROM_POLL_MULT, 轮转×2)：轮转取链路回报的实际刷新
     * 周期（=拍长×组数）。组层只按 max(块基线, 实际周期×3) 判，站级镜像
     * 值（质量闸与诊断读 HsfServerIoTempHum_staleMs）必须跟着周期重算，
     * 否则远端把周期改大后站层还按装配期基线报「在线」（本站无静默闸，
     * 无第三档）。停采不改阈值。 */
    if (ok && enabled) {
        uint32_t round;
        uint32_t want;
        round = XIoDataGroup_periodMs(st->m_group, HSF_TEMPHUM_BLOCK_ID);
        round *= 2u;
        want = periodMs * HSF_STALE_FROM_POLL_MULT;
        if ((uint32_t)HSF_TEMPHUM_STALE_MS > want) {
            want = (uint32_t)HSF_TEMPHUM_STALE_MS;
        }
        if (round > want) {
            want = round;
        }
        (void)HsfServerIoTempHum_setStaleMs(st, want);
    }
    return ok;
}

bool HsfServerIoTempHum_setStaleMs(HsfServerIoTempHum* st, uint32_t staleMs)
{
    if (!st || !st->m_mounted) return false;
    st->m_staleMs = staleMs;
    /* 经设备转发为所在块的组级基线（>0 抬长；0=设备层"不判陈旧"覆盖，
     * 不动组基线——设备类实现里的口径）。 */
    if (st->m_dev)
        (void)XTempHumTransmitter_setStaleMs(st->m_dev, staleMs);
    return true;
}

/* ==================== 查询 ==================== */

XTempHumTransmitter* HsfServerIoTempHum_device(const HsfServerIoTempHum* st)
{
    return st ? st->m_dev : NULL;
}

bool HsfServerIoTempHum_values(const HsfServerIoTempHum* st,
                               int32_t* outTempC10, int32_t* outHumPct10,
                               bool* outTempValid, bool* outHumValid)
{
    int32_t t = 0;
    int32_t h = 0;
    bool ok;

    if (outTempC10) *outTempC10 = 0;
    if (outHumPct10) *outHumPct10 = 0;
    if (outTempValid) *outTempValid = false;
    if (outHumValid) *outHumValid = false;
    if (!st || !st->m_mounted) return false;

    /* 质量：通道组统一口径（停采/陈旧/离线 ⇒ 不在线）。 */
    ok = temphumFresh(st);
    if (!ok) return false;
    /* 值：块原始字节副本解码（负温折返在站层，见文件头）。 */
    if (!temphumDecodeFrame(st, &t, &h)) return false;
    if (outTempC10) *outTempC10 = t;
    if (outHumPct10) *outHumPct10 = h;
    if (outTempValid) *outTempValid = true;
    if (outHumValid) *outHumValid = true;
    return true;
}

bool HsfServerIoTempHum_isMounted(const HsfServerIoTempHum* st)
{
    return st && st->m_mounted;
}
