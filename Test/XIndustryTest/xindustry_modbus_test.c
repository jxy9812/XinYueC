/**
 * @file       xindustry_modbus_test.c
 * @brief      Modbus 链路端到端测试（Hub + 同进程 TCP 虚拟从站 + XModbusLink
 *             + 声明表 + 通道组，XIoData 第 4 代契约）。
 * @details    [2026-12-06 XIoData 第 4 代] 拓扑：XModbusTcpServer（自动端口）
 *             作虚拟从站；Hub 的 TCP 客户端连它；一台从站一条
 *             XModbusLink（Hub 设备号 + 站号构造）；点与块由**声明表**
 *             （XIoTable，块带 XModbusBlockAddr）整表装配进通道组。
 *             地址知识只出现在本文件的声明区（测试夹具=品牌适配同款写法），
 *             断言全部经 role / blockId 与工程值进行。
 *             覆盖：
 *               - 装配：XIoAssembly_mount 登记块/点并向链路登记原生地址，
 *                 XModbusLink_queryBlock 能查到每块的虚拟区间；
 *               - 播种：启动轮询后首拍把从站初值带进通道点；
 *               - 位区（离散输入按位打包 XIO_BIT）：从站翻 DI3 → 点变 true；
 *               - 寄存器字节序：S16 补码（0xFFFF → -1）、F32 字交换
 *                 （CDAB：低字在前、字内大端 → 100.0f）；
 *               - 写落定：write 受理（请求号）→ writeFinished 晚于受理
 *                 到达 → 从站侧读回；受理即乐观更新点值；
 *               - 停采：setSchedule(enabled=false) 的块不被轮询（改从站值
 *                 点不更新），按需 read 仍可达；
 *               - 点表插拔：removePoint 即销毁，摘除后组不再承认该 role。
 *             骨架对齐旧版「通道组 × Hub 端到端」（2026-11-01 通道组重构）
 *             的同进程 TCP 环回先例；进程内零网络路径由
 *             Test/XProtocolTest/xmodbus_virtual_test.c 覆盖。
 */
#include "XIoData/XIoDataGroup.h"
#include "XIoData/XIoTable.h"
#include "XModbus/XModbusLink.h"
#include "XModbusTcpServer.h"
#include "XModbusTcpClient.h"
#include "XModbusHub.h"
#include "XModbusServer.h"
#include "XModbusDataUnit.h"
#include "XTcpServer.h"
#include "XObject.h"
#include "XCoreApplication.h"
#include "XDeviceNetwork.h"
#include "XPrintf.h"
#include <string.h>
#include <stdlib.h>
#include <stdint.h>

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON && XINDUSTRY_MODBUS_ON

/* ==================== 测试辅助 ==================== */

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(desc, cond) \
    do { \
        if (cond) { g_pass++; XPrintf("[PASS] %s\n", desc); } \
        else      { g_fail++; XPrintf("[FAIL] %s\n", desc); } \
    } while (0)

/* 块级信号记录：blockUpdated(blockId) 一拍一次；每块「到过数据」标志。 */
static int      g_blkFlags[XIO_BLOCK_CAP]; /* 轮询等待用（waitBlockValue 消费） */

/* 写完成记录：writeFinished(reqId, status, nativeError) 按请求号对回。 */
static int      g_wfCount = 0;
static uint32_t g_wfLastReq = 0;
static int      g_wfLastStatus = -1;
static int32_t  g_wfLastNative = 0;

static void onGroupBlockUpdated(XObject* sender, XVarList* args)
{
    uint16_t blockId;
    if (!args) return;
    /* 手动解包（发射端 uint16 blockId）：不用 XVarList_args_N 宏——它展开成
     * 「const uint16_t const」双限定符，MSVC C 模式报 C4114（XModbusLink.c
     * 同款口径）。 */
    blockId = XVarList_arg(args, uint16_t);
    (void)sender;
    if (blockId < XIO_BLOCK_CAP) g_blkFlags[blockId] = 1;
}

static void onGroupWriteFinished(XObject* sender, XVarList* args)
{
    uint32_t reqId;
    int status;
    int32_t nativeError;
    if (!args) return;
    /* 手动解包（发射端 uint32 reqId / int status / int32 nativeError）。 */
    reqId = XVarList_arg(args, uint32_t);
    status = XVarList_arg(args, int);
    nativeError = XVarList_arg(args, int32_t);
    (void)sender;
    ++g_wfCount;
    g_wfLastReq = reqId;
    g_wfLastStatus = status;
    g_wfLastNative = nativeError;
    XPrintf("[SIG] writeFinished req=%u status=%s native=%d\n",
            (unsigned)reqId, XIoStatus_name(status), (int)nativeError);
}

/**
 * @brief 泵事件循环直至块上有新数据且点值满足谓词，或超时。
 * @details 全异步契约：通知晚于当前调用栈 ⇒ 不泵事件收不到 blockUpdated；
 *          且「等信号的写法用循环泵事件直到超时」，不假定一次泵就到。
 */
static int waitBlockValue(XIoDataGroup* group, uint16_t blockId,
                          int (*pred)(void*), void* ctx,
                          int timeoutMs)
{
    int waited = 0;
    (void)group;   /* 谓词经 ctx 自带上下文（PredRoleEq 内含 group）。 */
    while (waited < timeoutMs) {
        if (g_blkFlags[blockId] && pred(ctx)) return 1;
        XCoreApplication_processEventsWithMaxTime(0, 10);
        waited += 10;
    }
    return g_blkFlags[blockId] && pred(ctx);
}

/** @brief 泵事件循环直至通用谓词成立或超时（上线等待等）。 */
static int waitPred(int (*pred)(void*), void* ctx, int timeoutMs)
{
    int waited = 0;
    while (!pred(ctx) && waited < timeoutMs) {
        XCoreApplication_processEventsWithMaxTime(0, 10);
        waited += 10;
    }
    return pred(ctx);
}

/* ---- 谓词小件 ---- */

static int predHubOnline(void* ctx) { return XModbusHub_isOnline((XModbusHub*)ctx); }

/** @brief 等 role 的点值 == 期望（int32 工程值口径）。 */
typedef struct { XIoDataGroup* group; uint16_t role; int32_t want; } PredRoleEq;
static int predRoleEq(void* ctx)
{
    PredRoleEq* p = (PredRoleEq*)ctx;
    int32_t v = -1;
    return XIoDataGroup_valueInt32(p->group, p->role, &v) && v == p->want;
}
static int predRoleEqF(void* ctx)
{
    PredRoleEq* p = (PredRoleEq*)ctx;
    double v = -1.0;
    return XIoDataGroup_valueDouble(p->group, p->role, &v) &&
           (v > (double)p->want - 0.001) && (v < (double)p->want + 0.001);
}

/* ==================== 声明表（地址知识只在这里） ==================== */

/* 块的原生地址（Modbus）：区 + 远端起始 + 段长。 */
static const XModbusBlockAddr kBlkDi = {
    (uint8_t)XModbusDiscreteInputs, 0x0000, 16 };   /* 16 位离散输入。 */
static const XModbusBlockAddr kBlkDo = {
    (uint8_t)XModbusCoils,          0x0000, 16 };   /* 16 线圈：只写。 */
static const XModbusBlockAddr kBlkHr = {
    (uint8_t)XModbusHoldingRegisters, 0x0000, 8 };  /* HR0..7：遥测。 */
static const XModbusBlockAddr kBlkSlow = {
    (uint8_t)XModbusHoldingRegisters, 0x0008, 2 };  /* HR8..9：停采用例。 */

static const XIoBlockSpec kBlkSpecs[] = {
    /* id  名      字节           周期  陈旧基线  原生地址 */
    { 0,  "di",   2,   50, 0, &kBlkDi },    /* 16 位 = 2 字节。 */
    { 1,  "do",   2,   0,  0, &kBlkDo },    /* 周期 0：不轮询，只写。 */
    { 2,  "hr",   16,  50, 0, &kBlkHr },    /* 8 寄存器 = 16 字节。 */
    { 3,  "slow", 4,   0,  0, &kBlkSlow },  /* 周期 0：停采，只按需读。 */
};

static const XIoPointSpec kPtSpecs[] = {
    /* role 块  偏移  方向                数据描述                                        名 */
    { 0, 0, 0,  XIoAccess_Read,      XIO_BIT(3),                                     "DI3" },
    { 1, 1, 0,  XIoAccess_Write,     XIO_BIT(0),                                     "DO0" },
    { 2, 2, 0,  XIoAccess_Read,      XIO_DESC(XIoFormat_U16),                        "AI0" },
    { 3, 2, 10, XIoAccess_ReadWrite, XIO_DESC(XIoFormat_U16),                        "AO5" },
    { 4, 2, 2,  XIoAccess_Read,      XIO_DESC(XIoFormat_S16),                        "AI1s" },
    { 5, 2, 4,  XIoAccess_Read,      XIO_DESC_ORDER(XIoFormat_F32, XIoByteOrder_CDAB), "AF32" },
    { 6, 3, 0,  XIoAccess_Read,      XIO_DESC(XIoFormat_U16),                        "HRslow" },
};

#define PT_DI3    0
#define PT_DO0    1
#define PT_AI0    2
#define PT_AO5    3
#define PT_AI1S   4
#define PT_AF32   5
#define PT_HRSLOW 6
#define BLK_DI    0
#define BLK_DO    1
#define BLK_HR    2
#define BLK_SLOW  3

static const XIoTable kTable = {
    "环回三区从站", kBlkSpecs, 4, kPtSpecs, (int)(sizeof(kPtSpecs) / sizeof(kPtSpecs[0])) };

/* ==================== 主用例：链路 × Hub 端到端 ==================== */

static void test_link_hub_e2e(void)
{
    XCoreApplication* app = NULL;
    XModbusTcpServer* slave = NULL;
    XModbusTcpClient* client = NULL;
    XModbusHub* hub = NULL;
    XModbusLink* link = NULL;
    XIoDataGroup* group = NULL;
    XModbusDataUnitMap* smap = NULL;
    XModbusDataUnit* unit = NULL;
    int devId = -1;
    uint16_t port = 0;
    int i = 0;
    bool b = false;
    int32_t eng = -1;
    double dbl = -1.0;
    uint32_t reqDo = 0;
    uint32_t reqAo = 0;
    int hrArea = 0;
    uint16_t hrVStart = 0;
    uint16_t hrCount = 0;
    int diArea = 0, doArea = 0, slowArea = 0;
    uint16_t diVStart = 0, doVStart = 0, slowVStart = 0;
    uint16_t diCount = 0, doCount = 0, slowCount = 0;
    char tblErr[160];
    const int pointCountAll = (int)(sizeof(kPtSpecs) / sizeof(kPtSpecs[0]));
    PredRoleEq pr;

    app = XCoreApplication_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, 0, NULL);
    if (!app) {
        XPrintf("[FAIL] 事件循环创建失败\n");
        return;
    }
    /* [单例所有权] 本函数只借用事件循环，**不在此删除**：XCoreApplication
     * 是进程单例，create 在已有实例时原样返回既有对象，
     * 释放统一由测试入口按 owned 判定收口（见文件尾）。 */

    /* ---- 虚拟从站：DI 0..15 + Coils 0..15 + HR 0..15（XMap 键 static 区） ---- */
    slave = XModbusTcpServer_create();
    {
        static XModbusRegisterType key0 = XModbusDiscreteInputs;
        static XModbusRegisterType key1 = XModbusCoils;
        static XModbusRegisterType key2 = XModbusHoldingRegisters;
        XVariant* a = XVariant_create_utf8_str("127.0.0.1");
        XVariant* p = XVariant_create_int(0);
        XModbusDevice_setConnectionParameter((XModbusDevice*)slave,
            XModbusDevice_NetworkAddressParameter, a);
        XModbusDevice_setConnectionParameter((XModbusDevice*)slave,
            XModbusDevice_NetworkPortParameter, p);
        XClassDelete((XClass*)a);
        XClassDelete((XClass*)p);
        smap = XModbusDataUnitMap_create();
        unit = XModbusDataUnit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                         key0, 0, 16);
        if (unit) { XMap_insert_base((XMapBase*)smap, &key0, unit); XClassDelete(unit); }
        unit = XModbusDataUnit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                         key1, 0, 16);
        if (unit) { XMap_insert_base((XMapBase*)smap, &key1, unit); XClassDelete(unit); }
        unit = XModbusDataUnit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                         key2, 0, 16);
        if (unit) { XMap_insert_base((XMapBase*)smap, &key2, unit); XClassDelete(unit); }
        XModbusServer_setMap_ref_base((XModbusServer*)slave, smap); /* 所有权移交。 */
        /* [播种] 从站侧预置初值：首拍轮询把它们带进通道点（旧版依赖
         * Hub 映射默认值播种，第 4 代默认值由链路登记段时决定、测试
         * 不可指定，播种口径改从从站侧给出——「登记即取初值」意图不变）。 */
        XModbusServer_setData2((XModbusServer*)slave, XModbusHoldingRegisters, 0, 0x1234);
        XModbusServer_setData2((XModbusServer*)slave, XModbusHoldingRegisters, 1, 0xFFFF);
        XModbusServer_setData2((XModbusServer*)slave, XModbusHoldingRegisters, 2, 0x0000);
        XModbusServer_setData2((XModbusServer*)slave, XModbusHoldingRegisters, 3, 0x42C8);
        XModbusServer_setData2((XModbusServer*)slave, XModbusHoldingRegisters, 8, 0x55AA);
        XModbusDevice_connectDevice((XModbusDevice*)slave);
        if (slave->m_tcpServer) port = XTcpServer_serverPort(slave->m_tcpServer);
        CHECK("从站监听", port != 0);
    }

    /* ---- Hub：一台从站一个设备号；映射段由链路登记（不再手工 addRange） ---- */
    client = XModbusTcpClient_create();
    hub = XModbusHub_create();
    CHECK("Hub/客户端创建", client != NULL && hub != NULL);
    if (!client || !hub) goto cleanup;
    {
        XVariant* a = XVariant_create_utf8_str("127.0.0.1");
        XVariant* p = XVariant_create_int((int)port);
        XModbusDevice_setConnectionParameter((XModbusDevice*)client,
            XModbusDevice_NetworkAddressParameter, a);
        XModbusDevice_setConnectionParameter((XModbusDevice*)client,
            XModbusDevice_NetworkPortParameter, p);
        XClassDelete((XClass*)a);
        XClassDelete((XClass*)p);
    }
    XModbusClient_setTimeout((XModbusClient*)client, 500);
    devId = XModbusHub_addDevice_2(hub, (XModbusClient*)client, "slave1");
    CHECK("设备注入", devId > 0);
    if (devId <= 0) goto cleanup;
    XModbusHub_setPollInterval(hub, devId, 50);
    XModbusHub_setPollAreas(hub, (unsigned)(
        (1u << (unsigned)XModbusDiscreteInputs) |
        (1u << (unsigned)XModbusInputRegisters) |
        (1u << (unsigned)XModbusHoldingRegisters)));   /* Coils 不轮询（只写）。 */
    XModbusHub_setUnitBackoff(hub, 1000, 1000); /* 测试免退避干扰。 */

    /* ---- 链路 + 通道组 + 整表装配 ---- */
    link = XModbusLink_create(hub, devId, 1);   /* 一台从站一个链路（unit 1）。 */
    CHECK("链路创建", link != NULL);
    if (!link) goto cleanup;
    group = XIoDataGroup_create();
    CHECK("通道组创建", group != NULL);
    if (!group) goto cleanup;
    memset(g_blkFlags, 0, sizeof(g_blkFlags));
    CHECK("声明表自洽", XIoTable_valid(&kTable, tblErr, (uint32_t)sizeof(tblErr)));
    CHECK("整表装配", XIoAssembly_mount(group, (XIoLink*)link, &kTable));
    CHECK("链路已挂接", XIoDataGroup_link(group) == (XIoLink*)link);
    CHECK("块数=4", XIoDataGroup_blockCount(group) == 4);
    CHECK("点数=7", XIoDataGroup_pointCount(group) == pointCountAll);

    /* ---- queryBlock：块 → 虚拟区间（映射编排已由链路代劳） ---- */
    CHECK("queryBlock(di) 区与段长",
          XModbusLink_queryBlock(link, BLK_DI, &diArea, &diVStart, &diCount) &&
          diArea == (int)XModbusDiscreteInputs && diCount == 16);
    CHECK("queryBlock(do) 区与段长",
          XModbusLink_queryBlock(link, BLK_DO, &doArea, &doVStart, &doCount) &&
          doArea == (int)XModbusCoils && doCount == 16);
    CHECK("queryBlock(hr) 区与段长",
          XModbusLink_queryBlock(link, BLK_HR, &hrArea, &hrVStart, &hrCount) &&
          hrArea == (int)XModbusHoldingRegisters && hrCount == 8);
    CHECK("queryBlock(slow) 区与段长",
          XModbusLink_queryBlock(link, BLK_SLOW, &slowArea, &slowVStart, &slowCount) &&
          slowArea == (int)XModbusHoldingRegisters && slowCount == 2);
    CHECK("链路已登记 4 块", XModbusLink_boundCount(link) == 4);
    CHECK("Hub 映射段可命中（hr 虚拟起点）",
          XModbusMapping_rangeAtVirtual_const(XModbusHub_mapping(hub),
              (XModbusRegisterType)hrArea, hrVStart) != NULL);
    CHECK("两 HR 块虚拟区间不重叠",
          (hrVStart + hrCount <= slowVStart) || (slowVStart + slowCount <= hrVStart));

    XObject_connect_2((XObject*)group, XSignal(XIoDataGroup_blockUpdated_signal),
                      onGroupBlockUpdated);
    XObject_connect_2((XObject*)group, XSignal(XIoDataGroup_writeFinished_signal),
                      onGroupWriteFinished);

    /* ---- ① 启动 + 上线 + 首轮回填（播种） ---- */
    CHECK("组启动（链路服务 + 巡检）", XIoDataGroup_start(group));
    XModbusHub_connectAll(hub);
    CHECK("从站上线", waitPred(predHubOnline, hub, 5000));
    XModbusHub_startPolling(hub);
    /* 播种断言：HR0=0x1234 随首拍回填进 AI0（登记即取初值）。 */
    pr.group = group; pr.role = PT_AI0; pr.want = 0x1234;
    CHECK("AI 首轮回填 0x1234", waitBlockValue(group, BLK_HR, predRoleEq, &pr, 5000));
    CHECK("AI read=0x1234",
          XIoDataGroup_valueInt32(group, PT_AI0, &eng) && eng == 0x1234);

    /* ---- ② DI 翻转：从站 DI3=1 → 块数据到达 → 位区点变 true ----
     * [不比 g_blkLastId] 与旧版「同泵粘性」同款教训：DI 与 HR 两块并行
     * 轮询，泵间隙里最后到达的块不确定——waitBlockValue 为真已蕴含
     * blockUpdated(BLK_DI) 到达过（推送语义足够），不再比对最后一块 id。 */
    XModbusServer_setData2((XModbusServer*)slave, XModbusDiscreteInputs, 3, 1);
    /* [谓词对准 DI3] 等价迁移自旧版「g_hitTargetRole=diPt 的 role、值=1」
     * （HEAD 版 §③）：pr 上一个用例（AI 首轮回填）留下的 role 是 PT_AI0，
     * 只改 want 不改 role 会让谓词去查 AI0==1 恒假——「推送到了但断言查错
     * 点」正是旧注释「同泵粘性」教训的变体，role 必须显式切到 DI3。 */
    pr.role = PT_DI3;
    pr.want = 1;
    CHECK("DI 翻转推送", waitBlockValue(group, BLK_DI, predRoleEq, &pr, 5000));
    CHECK("DI read=1", XIoDataGroup_valueBool(group, PT_DI3, &b) && b);

    /* ---- ③ 按需刷新：经 queryBlock 的虚拟区间 requestRefresh（IR 口径同款） ---- */
    XModbusServer_setData2((XModbusServer*)slave, XModbusHoldingRegisters, 0, 0x0777);
    CHECK("requestRefresh(hr 虚拟区间) 受理",
          XModbusHub_requestRefresh(hub, (XModbusRegisterType)hrArea, hrVStart, hrCount));
    pr.role = PT_AI0;   /* pr 是复用上下文：上一用例（DI 翻转）把 role 切到了 DI3。 */
    pr.want = 0x0777;
    CHECK("AI 刷新推送 0x0777", waitBlockValue(group, BLK_HR, predRoleEq, &pr, 5000));
    CHECK("AI read=0x0777",
          XIoDataGroup_valueInt32(group, PT_AI0, &eng) && eng == 0x0777);

    /* ---- ④ 字节序（寄存器区每格 2 字节、高字节在前 + 描述声明字节序） ---- */
    /* S16：HR1=0xFFFF → 补码 -1。 */
    pr.role = PT_AI1S; pr.want = -1;
    CHECK("S16 补码解码 -1（0xFFFF）", waitBlockValue(group, BLK_HR, predRoleEq, &pr, 5000));
    /* F32 字交换（CDAB = 低字在前、字内大端）：值 100.0f = 0x42C80000，
     * 块字节流 = 00 00 42 C8 ⇔ HR2=0x0000、HR3=0x42C8（已在播种段预置）。 */
    pr.role = PT_AF32; pr.want = 100;
    CHECK("F32 CDAB 字交换解码 100.0", waitBlockValue(group, BLK_HR, predRoleEqF, &pr, 5000));
    CHECK("F32 read=100.0",
          XIoDataGroup_valueDouble(group, PT_AF32, &dbl) && dbl > 99.999 && dbl < 100.001);

    /* ---- ⑤ DO 写：受理（请求号）→ writeFinished 晚于受理 → 从站侧读回 ---- */
    g_wfCount = 0; g_wfLastReq = 0; g_wfLastStatus = -1;
    reqDo = XIoDataGroup_writeBool(group, PT_DO0, true);
    CHECK("DO write 受理（请求号非 0）", reqDo != 0);
    /* [全异步契约] 完成永远晚于受理：受理调用刚返回、事件循环还没转，
     * writeFinished 必然还没发射（哪怕链路当场落定，通道组也延后通知）。 */
    CHECK("写完成延后于受理（受理返回瞬间未发射）", g_wfCount == 0);
    {
        int waited = 0;
        while ((g_wfLastReq != reqDo || g_wfLastStatus != XIoStatus_Ok) &&
               waited < 5000) {
            XCoreApplication_processEventsWithMaxTime(0, 10);
            waited += 10;
        }
    }
    CHECK("writeFinished(reqId, Ok) 按请求号落定",
          g_wfLastReq == reqDo && g_wfLastStatus == XIoStatus_Ok);
    /* 受理即乐观更新（读回以后续采集为准）。 */
    CHECK("DO 点乐观更新为 true", XIoDataGroup_valueBool(group, PT_DO0, &b) && b);
    {
        uint16_t coil = 0;
        CHECK("从站侧 Coil0=1",
              XModbusServer_data2((XModbusServer*)slave, XModbusCoils, 0, &coil) &&
              coil == 1);
    }

    /* ---- ⑥ AO 写（HR5=1000）：落定 + 从站侧读回 + 采集读回一致 ---- */
    reqAo = XIoDataGroup_writeInt32(group, PT_AO5, 1000);
    CHECK("AO write 受理", reqAo != 0);
    {
        int waited = 0;
        while ((g_wfLastReq != reqAo || g_wfLastStatus != XIoStatus_Ok) &&
               waited < 5000) {
            XCoreApplication_processEventsWithMaxTime(0, 10);
            waited += 10;
        }
    }
    CHECK("AO writeFinished(reqId, Ok)",
          g_wfLastReq == reqAo && g_wfLastStatus == XIoStatus_Ok && g_wfCount >= 2);
    {
        uint16_t hr5 = 0;
        CHECK("从站侧 HR5=1000",
              XModbusServer_data2((XModbusServer*)slave, XModbusHoldingRegisters,
                                  5, &hr5) && hr5 == 1000);
    }
    pr.role = PT_AO5; pr.want = 1000;
    CHECK("AO 采集读回 1000", waitBlockValue(group, BLK_HR, predRoleEq, &pr, 5000));

    /* ---- ⑦ 停采的块不被轮询、按需读仍可达 ---- */
    /* 初态：声明周期 0 ⇒ 不轮询（无值、实际周期 0）。 */
    CHECK("停采块初态无值",
          XIoDataGroup_blockQuality(group, BLK_SLOW) == XIoQuality_Never &&
          XIoDataGroup_periodMs(group, BLK_SLOW) == 0);
    /* 启用：开始轮询，从站 HR8=0x55AA（播种段预置）回填。 */
    CHECK("启用停采块受理",
          XIoDataGroup_setSchedule(group, BLK_SLOW, 60, true));
    pr.role = PT_HRSLOW; pr.want = 0x55AA;
    CHECK("启用后轮询有值 0x55AA", waitBlockValue(group, BLK_SLOW, predRoleEq, &pr, 5000));
    CHECK("启用后实际周期 > 0",
          XIoDataGroup_periodMs(group, BLK_SLOW) > 0 &&
          XIoLink_blockPeriod_base((XIoLink*)link, BLK_SLOW) > 0);
    /* 停采：改从站值 ⇒ 无人读它 ⇒ 点保持旧值（块不被轮询的可观测证据）。 */
    CHECK("停采受理", XIoDataGroup_setSchedule(group, BLK_SLOW, 0, false));
    CHECK("停采后实际周期=0",
          XIoDataGroup_periodMs(group, BLK_SLOW) == 0 &&
          XIoLink_blockPeriod_base((XIoLink*)link, BLK_SLOW) == 0);
    XModbusServer_setData2((XModbusServer*)slave, XModbusHoldingRegisters, 8, 0xBEEF);
    for (i = 0; i < 40; ++i) XCoreApplication_processEventsWithMaxTime(0, 10);
    CHECK("停采后轮询不更新（值仍 0x55AA）",
          XIoDataGroup_valueInt32(group, PT_HRSLOW, &eng) && eng == 0x55AA);
    /* 按需读：停采只保留按需读，显式 read 拿最新值。 */
    g_blkFlags[BLK_SLOW] = 0;
    reqAo = XIoDataGroup_read(group, BLK_SLOW);
    CHECK("停采块按需读受理", reqAo != 0);
    pr.want = 0xBEEF;
    CHECK("按需读拿到最新值 0xBEEF", waitBlockValue(group, BLK_SLOW, predRoleEq, &pr, 5000));
    pr.role = PT_HRSLOW; pr.want = 0xBEEF;
    CHECK("按需读后点值=0xBEEF", predRoleEq(&pr));

    /* ---- ⑧ 点表插拔：removePoint 即销毁，摘除后组不再承认 ----
     * [等价迁移] 旧版「remove(autoDelete 点)+记录数查询+非托管点
     * 摘出不销毁」三件套：第 4 代组登记的点全托管、没有「摘出不销毁」
     * 入口——「摘除即销毁」由 pointCount/pointAt 表达，「摘出后组不再
     * 承认」由 pointAt=NULL + 取值拒绝表达，「点表可插拔」由同声明
     * 重复登记/摘除表达。意图逐条保留，条数不减。 */
    CHECK("removePoint(DO0)", XIoDataGroup_removePoint(group, PT_DO0));
    CHECK("摘除后点数=6", XIoDataGroup_pointCount(group) == pointCountAll - 1);
    CHECK("摘除后 pointAt=NULL", XIoDataGroup_pointAt(group, PT_DO0) == NULL);
    CHECK("摘除后取值拒绝", !XIoDataGroup_valueBool(group, PT_DO0, &b));
    CHECK("同声明重新登记成功", XIoDataGroup_addPoint(group, &kPtSpecs[PT_DO0]) != NULL);
    CHECK("重新登记后 pointAt 恢复", XIoDataGroup_pointAt(group, PT_DO0) != NULL);
    CHECK("再次摘除成功", XIoDataGroup_removePoint(group, PT_DO0));
    CHECK("再次摘除后 pointAt=NULL 且取值拒绝",
          XIoDataGroup_pointAt(group, PT_DO0) == NULL &&
          !XIoDataGroup_valueBool(group, PT_DO0, &b));

cleanup:
    memset(g_blkFlags, 0, sizeof(g_blkFlags));
    if (group) {
        XIoDataGroup_stop(group);           /* 停巡检 + 停链路（借用，先停后解）。 */
        XIoDataGroup_setLink(group, NULL);  /* 解绑双向指针再删组。 */
        XClassDelete((XClass*)group);          /* 托管块/点随组释放。 */
    }
    if (link) XClassDelete((XClass*)link);     /* 链路须在 Hub 仍有效时释放。 */
    if (hub) XModbusHub_stopPolling(hub);
    if (hub) XObject_deleteLater((XObject*)hub);
    if (slave) XModbusDevice_disconnectDevice((XModbusDevice*)slave);
    if (slave) XObject_deleteLater((XObject*)slave);
    XCoreApplication_processEvents(0);
    (void)app;   /* 单例不在此释放（见上方所有权说明）。 */
}

/* ==================== 测试入口（收编签名，命令名不变） ==================== */

int XIndustryModbusTest_run(void)
{
    XCoreApplication* app;
    bool owned;
    XDeviceNetwork_ensureInit();

    /* [单例所有权] create 在已有实例时原样返回既有对象。
     * --test 路径下 main 已建实例并负责释放，此处若无条件删除
     * 会二次释放同一对象（旧版实测退出段错误）。故只在本次
     * 真正创建了实例时才释放。 */
    owned = (XCoreApplication_instance() == NULL);
    app = XCoreApplication_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, 0, NULL);
    if (!app) {
        XPrintf("[FAIL] 事件循环创建失败\n");
        return 1;
    }

    test_link_hub_e2e();

    XPrintf("\n===== XIndustryModbusTest: %d passed, %d failed =====\n",
            g_pass, g_fail);
    XCoreApplication_processEvents(0);
    if (owned) XClassDelete(app);
    XDeviceNetwork_cleanup();
    return g_fail == 0 ? 0 : 1;
}

void XIndustryModbusTest(XVariant* data)
{
    const int fails = XIndustryModbusTest_run();
    (void)data;
    XPrintf("=== XIndustryModbusTest: %s（失败 %d 项）===\n",
            fails == 0 ? "PASS" : "FAIL", fails);
    fflush(stdout);
}

#else /* 开关未启用 */

#include "XPrintf.h"
int XIndustryModbusTest_run(void)
{
    XPrintf("XIndustryModbusTest: XINDUSTRY/XCHANNEL/XINDUSTRY_MODBUS 未启用，跳过\n");
    return 0;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON && XINDUSTRY_MODBUS_ON */
