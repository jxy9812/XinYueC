/**
 * @file       HsfServerIoTurbidity.c
 * @brief      服务端浊度仪站实现（XIoData 第 4 代契约装配）。
 * @details    装配顺序（对齐 GUIDE 3.1 调用方装配范本，与变频器站同款）：
 *               1) 站通道组 + 站链路：XModbusLink_create(Hub, 设备号, 站号)，
 *                  一台从站一个链路——两台浊度仪是两台独立设备，各站对象
 *                  各建各的组与链路；
 *               2) 从站约束经 XModbusLink_setUnitLimits 交给链路（单帧读
 *                  本站寄存器数 / 一帧不跨组 / 只允许单写 / 真实节拍 /
 *                  发帧前静默期）；
 *               3) XIoAssembly_mount(group, link, 设备导出表)：挂链路 +
 *                  登记块与点 + 按声明周期设调度。映射段、虚拟地址、
 *                  轮询节拍由链路自动完成；
 *               4) 设备挂组 + XIoDataGroup_start 启动采集与质量巡检。
 *             [两张表怎么选] 字序/寄存器数第 4 代起都在声明表里：站 1 表
 *             （4 字节、float32 CDAB、仅浊度）与站 3 表（8 字节、float32
 *             DCBA、浊度+水温同刻）。本站按 regCount 选表：2 → 站 1 表、
 *             4 → 站 3 表；wordOrder 仅作设备层口径记录（解码由表决定，
 *             换口径=换表）。
 *             [浊度表原生地址可直接装配的原因] 设备类导出表的块定位
 *             （XTurbidityMeterBlockAddr：区编号、远端起点、段长）与
 *             Modbus 链路的地址对象（XModbusBlockAddr）字段序/宽度/取值
 *             约定一致（区编号 4 = XModbusHoldingRegisters），装配方无需
 *             替换 m_native 即可挂 Modbus 链路；温湿度站没有这层巧合
 *             （占位是两字段结构），必须浅拷贝换地址——两站做法不同是
 *             设备表形态决定的，不是口径漂移。
 *             [质量口径] 只问 XIoDataGroup_quality/isGood（组统一判：
 *             门限 = max(块声明基线, 链路回报的实际刷新周期 × 3)）。
 *             旧实现里「站级 Hub 数据新鲜度判一遍 + 设备层再判一遍 +
 *             采样定时器刷时刻」的口径全部拆除。
 */
#include "HsfServerIoTurbidity.h"
#include "XMemory.h"

#include "HsfServerConfig.h"
#include "HsfServerBus.h"

#include "XModbusHub.h"          /* XModbusHubUnitLimits。 */
#include "XModbusLink.h"
#include "XIoLink.h"
#include "XIoDataGroup.h"
#include "XIoBlock.h"
#include "XIoTable.h"
#include "XTurbidityMeter.h"
#include "XPrintf.h"
#include <string.h>

/* ==================== 内部常量 ==================== */

/**
 * @brief 浊度仪寄存器所在的 Modbus 区（仅装配诊断与文档口径用）。
 * @note 手册 4.3.10.2：01 03 = FC03 = 读保持寄存器。第 4 代里区号在设备
 *       导出表的块定位里（XTURBIDITY_METER_AREA_DATA=4 =
 *       XModbusHoldingRegisters），由链路解释；本常量不再参与映射段登记。
 */
#define HSF_TURB_AREA   XModbusHoldingRegisters

/** @brief 本站数据块 id（设备导出表内唯一；单块表恒 0）。 */
#define HSF_TURB_BLOCK_ID  0u

/** @brief 浊度 role（设备导出表：role 0=浊度、role 2=水温[仅站 3 表]）。 */
#define HSF_TURB_ROLE_NTU  0u

/**
 * @brief 字序枚举值 → 装配日志短名（诊断用；与 XTurbidityMeterWordOrder 对齐）。
 */
static const char* wordOrderString(int order)
{
    switch (order) {
    case (int)XTurbidityMeterWordOrder_LowHigh: return "CDAB";
    case (int)XTurbidityMeterWordOrder_HighLow: return "ABCD";
    case (int)XTurbidityMeterWordOrder_Dcba:    return "DCBA";
    default: return "?";
    }
}

/* ==================== 质量判定（组统一口径） ==================== */

/**
 * @brief 本台是否在线（数据可信）。
 * @details 三道闸，全部是通道组的口径：
 *            ① 块在周期采集：逐台停用（applyCollect enabled=false）后
 *               停采；组对停采块不按时间判陈旧（质量冻结在最后一拍），
 *               必须显式排除，否则停用的台会顶着旧值显示"在线"。
 *            ② m_staleMs == 0 的覆盖语义：不判陈旧，收到过即恒有效。
 *            ③ 其余：XIoDataGroup_isGood（组按块基线与实际刷新周期
 *               统一判 Good/Stale；离线由链路报 Offline）。
 * @return 在线 true。
 */
static bool turbFresh(const HsfServerIoTurbidity* st)
{
    XIoBlock* block;
    if (!st || !st->m_mounted || !st->m_group) return false;
    block = XIoDataGroup_block(st->m_group, HSF_TURB_BLOCK_ID);
    if (!block) return false;
    if (!XIoBlock_scheduled(block)) return false;
    if (st->m_staleMs == 0u)
        return XIoBlock_lastOkMs(block) != 0u;
    return XIoDataGroup_isGood(st->m_group, HSF_TURB_ROLE_NTU);
}

/* ==================== 组信号槽 ==================== */

/**
 * @brief 组块更新槽：只认本站块，供「温度首拍一次性日志」用。
 * @param receiver 连接的接收者（即本站对象）；**不是**组，禁止直接强转。
 * @param args 信号参数（uint16_t blockId）。
 * @return 无。
 * @note [为什么站层还订一条] 数据刷新本体由设备抽象订阅（attach 内订
 *       blockUpdated/qualityChanged），站层不重复消费数据；唯一要站层
 *       出面的是温度首拍的一次性日志（现场核对"浊度+温度同刻"确实在
 *       工作），只记一条、不刷屏（m_tempLogged）。周期性遥测值不进日志
 *       ——日志页要能按页翻。
 */
static void VHsfServerIoTurbidity_onBlockUpdated(XObject* receiver,
                                                 XVarList* args)
{
    HsfServerIoTurbidity* st;
    uint16_t blockId = 0;

    if (!receiver || !args) return;
    st = (HsfServerIoTurbidity*)receiver;
    /* 手动解包（同族旧代码用法）：XVarList_args_N 宏的 const const 展开
     * 会报 C4114，这里按类型逐个取参，不引入编译告警。 */
    XVarList_start(args);
    blockId = XVarList_arg(args, uint16_t);
    if (!st->m_mounted || !st->m_group || !st->m_dev) return;
    if (blockId != HSF_TURB_BLOCK_ID) return;
    if (st->m_tempLogged) return;
    {
        double c = 0.0;
        if (XTurbidityMeter_temperature(st->m_dev, &c)) {
            st->m_tempLogged = true;
            XPrintf("HsfServerIoTurbidity: 浊度仪%d 温度首拍 %.2f℃"
                    "（0x0000×4 同刻快照）\n", st->m_index + 1, c);
        }
    }
}

/* ==================== 生命周期 ==================== */

static void VHsfServerIoTurbidity_deinit(XObject* obj);

XVtable* HsfServerIoTurbidity_class_init(void)
{
    XVTABLE_INIT_DEFAULT(HsfServerIoTurbidity)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VHsfServerIoTurbidity_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(HsfServerIoTurbidity);
    return XVTABLE_DEFAULT;
}

void HsfServerIoTurbidity_init(HsfServerIoTurbidity* st)
{
    if (!st) return;
    XMemset(st, 0, sizeof(*st));
    XObject_init((XObject*)st);
    XClassGetVtable(st) = HsfServerIoTurbidity_class_init();
    st->m_bus = NULL;
    st->m_group = NULL;
    st->m_link = NULL;
    st->m_dev = NULL;
    st->m_conn = NULL;
    st->m_unitId = -1;
    st->m_index = -1;
    st->m_staleMs = 0;
    st->m_regCount = 0;
    st->m_tempLogged = false;
    st->m_mounted = false;
}

HsfServerIoTurbidity* HsfServerIoTurbidity_create(void)
{
    HsfServerIoTurbidity* st = (HsfServerIoTurbidity*)XMemory_malloc(
        sizeof(HsfServerIoTurbidity), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!st) return NULL;
    HsfServerIoTurbidity_init(st);
    Set_Class_Memory(st, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(st, true);
    return st;
}

/* ==================== 装配 ==================== */

bool HsfServerIoTurbidity_mount(HsfServerIoTurbidity* st, HsfServerBus* bus,
                                XModbusMapping* map, int unitId,
                                int index, uint16_t vbase, uint32_t staleMs,
                                int regCount, int wordOrder, uint32_t txQuietMs)
{
    XModbusHub* hub;
    int devId;
    XModbusHubUnitLimits lim;
    const XIoTable* table;
    XConnection* conn;
    int area = 0;
    uint16_t vStart = 0;
    uint16_t vCount = 0;
    /* 第 4 代：映射段/虚拟地址由链路在登记块时自动完成，map/vbase 仅为
     * 兼容签名保留（编排层调用点零改动）。 */
    (void)map;
    (void)vbase;

    if (!st || st->m_mounted) return false;
    if (!bus) return false;
    /* 寄存器数合法域 {2,4}：2=仅浊度（站 1 表）、4=浊度+温度同刻（站 3 表）。
     * 表按它选，乱值等于静默改写协议口径，早失败（旧口径的 [2,4] 收紧：
     * 3 字帧没有对应导出表）。 */
    if (regCount != 2 && regCount != 4) return false;
    hub = HsfServerBus_hub(bus);
    devId = HsfServerBus_deviceId(bus);
    if (!hub || devId < 0) {
        XPrintf("HsfServerIoTurbidity: 总线未就绪\n");
        return false;
    }

    st->m_bus = bus;
    st->m_unitId = unitId;
    st->m_index = index;
    st->m_regCount = regCount;
    st->m_tempLogged = false;

    /* ① 站组 + 站链路（两台浊度仪各站各的，互不拖累）。 */
    st->m_group = XIoDataGroup_create();
    st->m_link = XModbusLink_create(hub, devId, (uint8_t)unitId);
    if (!st->m_group || !st->m_link) {
        XPrintf("HsfServerIoTurbidity: 站组/链路装配失败（站 %d）\n", unitId);
        goto fail;
    }
    /* ② 从站约束（作用域=从站，第 4 代挂在链路上）：单帧读本站寄存器数 +
     *    一帧不跨通信组边界 + 只允许单寄存器写（本站无写路径）+ 真实节拍
     *    + 发帧前总线静默期（站 1=200ms：流量计 49 字节长帧后的恢复期，
     *    ttyS4 实测 §8；站 3 免疫=0）。
     *    [必须 memset] 栈上结构体交给框架前一律清零（m_preTxQuietMs 留
     *    栈垃圾 = 静默闸顶成天文数字 ⇒ 读组永远轮不到，2026-11-10 实锅）。 */
    XMemset(&lim, 0, sizeof(lim));
    lim.m_maxReadRegisters = (uint16_t)regCount;
    lim.m_rangeBarrier = true;
    lim.m_singleWriteOnly = true;
    lim.m_minPollIntervalMs = HSF_TURBIDITY_MIN_POLL_MS;
    lim.m_preTxQuietMs = txQuietMs;
    XModbusLink_setUnitLimits(st->m_link, &lim);
    /* ③ 声明表装配（设备导出表整表挂上；表的原生地址与 Modbus 链路的
     *    地址对象同形同值，见文件头说明——无需替换 m_native）。 */
    table = (regCount >= 4) ? XTurbidityMeter_ioTableStation3()
                            : XTurbidityMeter_ioTableStation1();
    if (!XIoAssembly_mount(st->m_group, (XIoLink*)st->m_link, table)) {
        XPrintf("HsfServerIoTurbidity: 声明表装配失败（站 %d，regCount=%d）\n",
                unitId, regCount);

        goto fail;
    }
    /* ④ 设备抽象（先配字序口径记录再 attach：attach 里的播种重算与质量
     *    转发就会用对口径）。staleMs 经 attach 转发为所在块的组级基线。 */
    st->m_dev = XTurbidityMeter_create();
    if (!st->m_dev) goto fail;
    XTurbidityMeter_setStaleMs(st->m_dev, staleMs);
    st->m_staleMs = staleMs;
    if (!XTurbidityMeter_setWordOrder(st->m_dev,
                                      (XTurbidityMeterWordOrder)wordOrder)) {
        XPrintf("HsfServerIoTurbidity: 字序配置非法（站 %d，order=%d）\n",
                unitId, wordOrder);
        goto fail;
    }
    if (!XTurbidityMeter_attach(st->m_dev, st->m_group)) {
        XPrintf("HsfServerIoTurbidity: 设备挂组失败（站 %d）\n", unitId);
        goto fail;
    }
    /* ⑤ 站层订一条组块事件（温度首拍一次性日志用；见槽函数说明）。
     *    契约惯用法：Direct + RawReceiver（数据拍从组来，不再订 Hub）。 */
    conn = XObject_connect((XObject*)st->m_group,
                           XSignal(XIoDataGroup_blockUpdated_signal),
                           (XObject*)st, VHsfServerIoTurbidity_onBlockUpdated,
                           XConnectionType_Direct | XConnectionType_RawReceiver);
    if (!conn) {
        XPrintf("HsfServerIoTurbidity: 组信号订阅失败（站 %d）\n", unitId);
        goto fail;
    }
    st->m_conn = conn;
    /* ⑥ 启动采集 + 质量巡检（链路与 Hub 的订阅在 XModbusLink 的
     *    Start 槽建立，仍先于 HsfServerBus_start——首拍初值口径不变）。 */
    if (!XIoDataGroup_start(st->m_group)) {
        XPrintf("HsfServerIoTurbidity: 通道组启动失败（站 %d）\n", unitId);
        goto fail;
    }
    st->m_mounted = true;
    /* 装配事实（链路分配的虚拟区间）从链路查出来打日志，替代旧 vbase
     * 口径——第 4 代里虚拟地址不归装配方编排，查到的才是真实登记。 */
    if (XModbusLink_queryBlock(st->m_link, HSF_TURB_BLOCK_ID,
                               &area, &vStart, &vCount)) {
        XPrintf("HsfServerIoTurbidity: 浊度仪%d 装配完成（站 %d，HR 远端"
                " 0x%04X × %d → 虚拟 0x%04X × %u（区 %d），FC%02d，"
                "字序 %s，静默 %ums，陈旧基线 %ums）\n",
                index + 1, unitId,
                (unsigned)HSF_TURBIDITY_REMOTE_ADDR, regCount,
                (unsigned)vStart, (unsigned)vCount, area,
                HSF_TURBIDITY_FUNCTION,
                wordOrderString(wordOrder),
                (unsigned)txQuietMs,
                (unsigned)staleMs);
    } else {
        XPrintf("HsfServerIoTurbidity: 浊度仪%d 装配完成（站 %d，HR 远端"
                " 0x%04X × %d，FC%02d，字序 %s，静默 %ums，陈旧基线 %ums；"
                "链路块查询不可用）\n",
                index + 1, unitId,
                (unsigned)HSF_TURBIDITY_REMOTE_ADDR, regCount,
                HSF_TURBIDITY_FUNCTION,
                wordOrderString(wordOrder),
                (unsigned)txQuietMs,
                (unsigned)staleMs);
    }
    return true;

fail:
    HsfServerIoTurbidity_unmount(st);
    return false;
}

void HsfServerIoTurbidity_unmount(HsfServerIoTurbidity* st)
{
    if (!st) return;
    /* ① 先退订组块事件（订阅挂在组上；组须仍存活）。
     *    用 XObject_disconnect_2(连接句柄) 而不是按四元组反查——连接对象
     *    自己知道两端（旧站同款）。 */
    if (st->m_conn) {
        XObject_disconnect_2(st->m_conn);
        st->m_conn = NULL;
    }
    /* ② 删设备（detach 退订组信号 + 清点槽）。 */
    if (st->m_dev) {
        (void)XTurbidityMeter_detach(st->m_dev);
        XClassDelete((XClass*)st->m_dev);
        st->m_dev = NULL;
    }
    /* ③ 契约要求组析构前先解组与链路的借用（setLink(group, NULL)）。 */
    if (st->m_group) {
        (void)XIoDataGroup_setLink(st->m_group, NULL);
        XClassDelete((XClass*)st->m_group);
        st->m_group = NULL;
    }
    /* ④ 链路最后删（订阅 Hub 信号；本函数须在 HsfServerBus_stop 之前被调）。 */
    if (st->m_link) {
        XClassDelete((XClass*)st->m_link);
        st->m_link = NULL;
    }
    st->m_bus = NULL;
    st->m_unitId = -1;
    st->m_index = -1;
    st->m_staleMs = 0;
    st->m_regCount = 0;
    st->m_tempLogged = false;
    st->m_mounted = false;
}

static void VHsfServerIoTurbidity_deinit(XObject* obj)
{
    HsfServerIoTurbidity* st = (HsfServerIoTurbidity*)obj;
    if (!st) return;
    HsfServerIoTurbidity_unmount(st);
    XClass_Deinit_Parent(XObject, obj);
}

/* ==================== 运行期调度 ==================== */

bool HsfServerIoTurbidity_applyCollect(HsfServerIoTurbidity* st, uint32_t periodMs,
                                       bool enabled)
{
    bool ok;
    if (!st || !st->m_mounted || !st->m_group) return false;
    ok = XIoDataGroup_setSchedule(st->m_group, HSF_TURB_BLOCK_ID,
                                     periodMs, enabled);
    /* [陈旧阈值随采集周期联动 2026-11-10 口径] 站级阈值 = max(基线,
     * 周期×HSF_STALE_FROM_POLL_MULT, (轮转+静默)×2)：轮转取链路回报的
     * 实际刷新周期（=拍长×组数，组按装配事实算），静默取 Hub 从站约束里
     * 登记的 m_preTxQuietMs（站 1=200、站 3=0——逐台各算各的）。第 4 代
     * 组层只按 max(块基线, 实际周期×3) 判，覆盖不了「静默闸把首帧顶到
     * 轮转之外」的站（2026-11-11 浊度偶发「数据过期」根修），故站级
     * 阈值必须在这里跟着周期重算并回灌块基线。停采不改阈值（无新数据，
     * 门限冻结即可）。 */
    if (ok && enabled) {
        XModbusHubUnitLimits lim;
        uint32_t round;
        uint32_t want;
        uint64_t roundQuiet;
        memset(&lim, 0, sizeof(lim));
        round = XIoDataGroup_periodMs(st->m_group, HSF_TURB_BLOCK_ID);
        if (st->m_bus &&
            XModbusHub_getUnitLimits(HsfServerBus_hub(st->m_bus),
                                     HsfServerBus_deviceId(st->m_bus),
                                     st->m_unitId, &lim)) {
            roundQuiet = (uint64_t)round + lim.m_preTxQuietMs;
        } else {
            roundQuiet = (uint64_t)round;
        }
        roundQuiet *= 2u;
        want = periodMs * HSF_STALE_FROM_POLL_MULT;
        if ((uint32_t)HSF_TURBIDITY_STALE_MS > want) {
            want = (uint32_t)HSF_TURBIDITY_STALE_MS;
        }
        if (roundQuiet > (uint64_t)want) {
            want = (uint32_t)roundQuiet;
        }
        (void)HsfServerIoTurbidity_setStaleMs(st, want);
    }
    return ok;
}

bool HsfServerIoTurbidity_setStaleMs(HsfServerIoTurbidity* st, uint32_t staleMs)
{
    if (!st || !st->m_mounted) return false;
    st->m_staleMs = staleMs;
    /* 经设备转发为所在块的组级基线（>0 抬长；0=设备层"不判陈旧"覆盖，
     * 不动组基线——设备类实现里的口径）。 */
    if (st->m_dev)
        (void)XTurbidityMeter_setStaleMs(st->m_dev, staleMs);
    return true;
}

/* ==================== 查询 ==================== */

bool HsfServerIoTurbidity_ntu(const HsfServerIoTurbidity* st, double* outNtu)
{
    if (outNtu) *outNtu = 0.0;
    if (!st || !st->m_dev) return false;
    /* 质量口径取通道组（见 turbFresh 说明），而不是设备层自算的陈旧。 */
    if (!turbFresh(st)) {
        double v = 0.0;
        (void)XTurbidityMeter_value(st->m_dev, &v);
        if (outNtu) *outNtu = v;    /* 值仍带出（可能是最后一次有效值）。 */
        return false;
    }
    return XTurbidityMeter_value(st->m_dev, outNtu);
}

bool HsfServerIoTurbidity_tempC(const HsfServerIoTurbidity* st, double* outC)
{
    if (outC) *outC = 0.0;
    if (!st || !st->m_dev) return false;
    /* 与 ntu 同一道闸：通道组质量。机型无温度（站 1 表无 role 2 点）时
     * 设备层恒 false，这里自然返回 false。 */
    if (!turbFresh(st)) return false;
    return XTurbidityMeter_temperature(st->m_dev, outC);
}

bool HsfServerIoTurbidity_raw(const HsfServerIoTurbidity* st, uint32_t* outBits)
{
    if (outBits) *outBits = 0;
    if (!st || !st->m_dev) return false;
    return XTurbidityMeter_rawWords(st->m_dev, outBits);
}

bool HsfServerIoTurbidity_isOnline(const HsfServerIoTurbidity* st)
{
    return turbFresh(st);
}

bool HsfServerIoTurbidity_isMounted(const HsfServerIoTurbidity* st)
{
    if (!st) return false;
    return st->m_mounted;
}

int HsfServerIoTurbidity_unitId(const HsfServerIoTurbidity* st)
{
    if (!st) return -1;
    return st->m_unitId;
}

uint32_t HsfServerIoTurbidity_staleMs(const HsfServerIoTurbidity* st)
{
    if (!st) return 0;
    return st->m_staleMs;
}

int HsfServerIoTurbidity_index(const HsfServerIoTurbidity* st)
{
    if (!st) return -1;
    return st->m_index;
}

XIoDataGroup* HsfServerIoTurbidity_group(const HsfServerIoTurbidity* st)
{
    if (!st) return NULL;
    return st->m_group;
}

XTurbidityMeter* HsfServerIoTurbidity_device(const HsfServerIoTurbidity* st)
{
    if (!st) return NULL;
    return st->m_dev;
}
