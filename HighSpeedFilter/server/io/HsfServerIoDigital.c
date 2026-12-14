/**
 * @file       HsfServerIoDigital.c
 * @brief      服务端数字量站实现（MT3A-IO1632，16DI/16DO，Modbus-TCP）。
 * @details    [2026-12-06 XIoData 第 4 代] 装配顺序：TCP 客户端 + 连接参数 +
 *             超时 → 挂 Hub（addDevice）→ 建声明表（XIoTable：DI/DO 两块，
 *             块带 XModbusBlockAddr；点用 XIO_BIT(i)）→ 组 + 链路（一台从站
 *             一条链路）→ XIoAssembly_mount（登记块与点 + 设调度）→
 *             XIoDataGroup_start（链路订阅 Hub + 质量巡检 + 拉起轮询）→
 *             connectAll（传输层连接；链路不管连接）。
 *
 *             [role 分段] DI 通道 n → role=n（0..15）；DO 通道 n → role=16+n
 *             的旧口径在 32 点时代撞过 DI（见下方宏注释），现为 DI 0..31、
 *             DO 32..63；扩展模块在自己的组里沿用同一段基址。
 *
 *             [写路径] 单点写经 XIoDataGroup_writeBool → 链路 Write →
 *             Hub 单点写（FC05）。核实结论（2026-11-05）：
 *               `XModbusClient.c:buildWriteRequest` 在 valueCount==1 且
 *               type==Coils 时选 **FC05 WriteSingleCoil**，只有 count>1 才
 *               选 FC0F。故**一次只写一个点**即可天然避开 FC0F——这正是
 *               本站（以及电磁阀组）的写口径，绝不能改成整组批量写。
 *               第 4 代再钉一层保险：XModbusLink_setUnitLimits(
 *               m_singleWriteOnly=true) 让 Hub 把脏区间逐字下发，绝不并帧。
 *
 *             [写落定对回] writeDo 受理即返回；落定（writeFinished）只做
 *             失败诊断日志——阀状态以周期轮询的线圈回读为准（既有口径）。
 *
 *             线程模型：单线程事件循环；全部 API 须在 XCoreApplication
 *             事件循环内调用。
 */
#include "HsfServerIoDigital.h"
#include "XMemory.h"
#include "HsfServerConfig.h"   /* HSF_DIG_CHANNELS / HSF_DIG_HOST_EXT 等 */

#include "XModbusHub.h"
#include "XModbusTcpClient.h"
#include "XModbusVirtualClient.h" /* 模拟模型访问器（虚表判类型）。 */
#include "XModbusVirtualModel.h"
#include "XModbusDevice.h"
#include "XModbusClient.h"
#include "XIoDataGroup.h"
#include "XIoCodec.h"
#include "XVariant.h"
#include "XPrintf.h"
#include "XAbstractSocket.h"
#include "XCoreApplication.h"
#include "XEventLoop.h"
#include "XDateTime.h"
#include "XThread.h"
#include <string.h>

/** @brief DI 点 role 段基址（DI 通道 n → role = 0 + n，n=0..31）。 */
#define HSF_DIG_ROLE_DI_BASE   0
/**
 * @brief DO 点 role 段基址（DO 通道 n → role = 32 + n，n=0..31）。
 * @details [2026-11-05 32 点段冲突根修] 原为 16。16 点时代 DI(0..15) 与
 *          DO(16..31) 刚好错开；扩到 32 点后 DI 自己就占满 0..31，DO 基址 16
 *          与 DI 通道 16..31 **role 相撞**——同一 role 在组内只能有一个点，
 *          后建的点会把先建的顶掉（症状：DI 上半区或 DO 前半区整片无数据，
 *          且没有报错）。32 点必须让两段各占 32 个槽：DI 0..31、DO 32..63。
 */
#define HSF_DIG_ROLE_DO_BASE   32

/** @brief 块 id：每个通道组里块 0 = DI（FC02）、块 1 = DO（FC01）。 */
#define HSF_DIG_BLOCK_DI       0
#define HSF_DIG_BLOCK_DO       1

/**
 * @brief 块陈旧判定基线（毫秒）。
 * @details 旧链路 XModbusLink 的缺省门限 XMODBUSLINK_STALE_MS=5000（注入
 *          链路间歇陈旧那口实锅用的同一口径）。第 4 代门限 =
 *          max(本基线, 实际刷新周期 × 3)：200ms 单设备两块（DI+DO 一圈
 *          ≈400ms ⇒ 1200ms）仍取 5000，与历史行为一致。
 */
#define HSF_DIG_STALE_MS       5000u

/* ==================== 静态点名与位描述 ==================== */
/* [为什么用静态串] 点声明里的 m_tag 是借用指针，须覆盖组生命周期——
 * 旧实现把栈上 char tag[24] 借给点，mount 返回后即悬垂（诊断打印读
 * 野指针）。点名是常量集合，直接静态化。 */

/** @brief DI 点名（下标 = 逻辑通道号-1；扩展模块取后半段）。 */
static const char* kDigTagDi[HSF_DIGITAL_CHANNELS] = {
    "DI1",  "DI2",  "DI3",  "DI4",  "DI5",  "DI6",  "DI7",  "DI8",
    "DI9",  "DI10", "DI11", "DI12", "DI13", "DI14", "DI15", "DI16",
    "DI17", "DI18", "DI19", "DI20", "DI21", "DI22", "DI23", "DI24",
    "DI25", "DI26", "DI27", "DI28", "DI29", "DI30", "DI31", "DI32"
};

/** @brief DO 点名（下标 = 逻辑通道号-1；扩展模块取后半段）。 */
static const char* kDigTagDo[HSF_DIGITAL_CHANNELS] = {
    "DO1",  "DO2",  "DO3",  "DO4",  "DO5",  "DO6",  "DO7",  "DO8",
    "DO9",  "DO10", "DO11", "DO12", "DO13", "DO14", "DO15", "DO16",
    "DO17", "DO18", "DO19", "DO20", "DO21", "DO22", "DO23", "DO24",
    "DO25", "DO26", "DO27", "DO28", "DO29", "DO30", "DO31", "DO32"
};

/** @brief 位区点的数据描述（宿主字节内第 i 位），查表免写复合字面量。 */
static const XIoDataDesc kDigBitDesc[8] = {
    XIO_BIT(0), XIO_BIT(1), XIO_BIT(2), XIO_BIT(3),
    XIO_BIT(4), XIO_BIT(5), XIO_BIT(6), XIO_BIT(7)
};

/* ==================== 内部辅助 ==================== */

/**
 * @brief 建连接参数变体并写入设备连接参数表。
 * @return 写入成功返回 true。
 * @note  拷贝语义：value 为借用，设备内深拷贝后不取得所有权，故设完由本
 *        函数释放自建对象。
 */
static bool digitalSetConnParam(XModbusDevice* dev, int param, bool isStr,
                                int i, const char* str)
{
    XVariant* v = isStr ? XVariant_create_utf8_str(str)
                        : XVariant_create_int(i);
    if (!v) return false;
    XModbusDevice_setConnectionParameter(dev,
                                         (XModbusDevice_ConnectionParameter)param, v);
    XClassDelete((XClass*)v);
    return true;
}

/**
 * @brief 探测某台数字量模块是否在线（能否建立 Modbus-TCP 会话）。
 * @param host 模块 IPv4 文本；NULL/空返回 false。
 * @param port TCP 端口。
 * @param timeoutMs 连接超时（毫秒）。
 * @return 在线 true。
 * @details 用一个**临时** XModbusTcpClient 建连接，拿到 Connected 就断开。
 *          为什么不复用主客户端的连接：探测发生在装配前，主客户端此刻还没
 *          建；也不该为了探测先建主连接（会打乱后面的映射/轮询时序）。
 *          为什么不用"读 16 点"当探针：该模块会话槽有限（每建一次连接占
 *          一个，耗尽后连真轮询都会被拒），读点会在模块刚上电时留下半个
 *          会话，代价比一次 connect 大得多。
 *          连接失败的各种原因（不可达/超时/被拒）一律判"不在线"：本函数只
 *          用于决定装 16 点还是 32 点，网络细节不抛给调用方。
 *          [当前现场] HSF_DIG_HOST_EXT 为空 ⇒ 根本不会调用它（也就不会
 *          为探测多占一个会话槽）。
 */
static bool digitalProbeOnline(const char* host, int port, int timeoutMs)
{
    XModbusTcpClient* probe;
    bool ok = false;
    if (!host || !host[0]) return false;
    probe = XModbusTcpClient_create();
    if (!probe) return false;
    digitalSetConnParam((XModbusDevice*)probe,
                        XModbusDevice_NetworkAddressParameter, true, 0, host);
    digitalSetConnParam((XModbusDevice*)probe,
                        XModbusDevice_NetworkPortParameter, false, port, NULL);
    if (!XModbusDevice_connectDevice((XModbusDevice*)probe)) {
        XClassDelete((XClass*)probe);
        return false;
    }
    {
        const uint64_t deadline = XDateTime_currentMSecsSinceEpoch() +
                                 (uint64_t)((timeoutMs > 0) ? timeoutMs : 400);
        while ((uint64_t)XDateTime_currentMSecsSinceEpoch() < deadline) {
            XCoreApplication_processEvents(XEventLoop_AllEvents);
            if (XModbusDevice_state((XModbusDevice*)probe) ==
                XModbusDevice_ConnectedState) {
                ok = true;
                break;
            }
            XThread_msleep(10);
        }
    }
    XModbusDevice_disconnectDevice((XModbusDevice*)probe);
    XClassDelete((XClass*)probe);
    return ok;
}

/**
 * @brief 通道号 → （通道组，role）。
 * @param st 目标站（已装配）。
 * @param channel 逻辑通道号（0..m_channelCount-1）。
 * @param isDo false = DI、true = DO。
 * @param outRole 输出该组内的 role。
 * @return 通道组（借用）；通道越界或对应组未装返回 NULL。
 * @details 逻辑通道 0..perDev-1 落主模块组，perDev.. 落扩展模块组
 *          （32 点聚合的两台模块各自的 0..15 都从远端 startAddr 起读）。
 */
static XIoDataGroup* digitalChannelGroup(const HsfServerIoDigital* st,
                                            int channel, bool isDo,
                                            uint16_t* outRole)
{
    const int base = isDo ? HSF_DIG_ROLE_DO_BASE : HSF_DIG_ROLE_DI_BASE;
    if (!st || !outRole || channel < 0 || channel >= st->m_channelCount)
        return NULL;
    if (channel < st->m_channelsPerDev) {
        if (!st->m_group) return NULL;
        *outRole = (uint16_t)(base + channel);
        return st->m_group;
    }
    if (!st->m_groupExt) return NULL;
    *outRole = (uint16_t)(base + (channel - st->m_channelsPerDev));
    return st->m_groupExt;
}

/**
 * @brief 构建一个通道组的声明表（存放进站结构体；组借用 spec）。
 * @param st 目标站。
 * @param which 0 = 主模块组、1 = 扩展模块组。
 * @param channels 本组覆盖的通道数（每台 ≤ HSF_DIG_CHANNELS）。
 * @param startAddr 远端起始地址（DI/DO 两块同址，实测只能 0）。
 * @param periodMs 块采集周期（毫秒）。
 * @return 无。
 * @details 块 = 一帧能读的连续段：DI 块（FC02 离散输入）、DO 块（FC01 线圈，
 *          供写后回读）。位区每格 1 位 ⇒ byteLen = ceil(channels/8)；
 *          点 n 落在块内第 n 位（字节 n>>3、位 n&7，XIO_BIT 口径与链路的
 *          位打包一致）。陈旧基线取 HSF_DIG_STALE_MS。
 */
static void digitalBuildTable(HsfServerIoDigital* st, int which, int channels,
                              int startAddr, int periodMs)
{
    XModbusBlockAddr* addrs = st->m_blockAddr[which];
    XIoBlockSpec* blocks = st->m_blockSpecs[which];
    XIoPointSpec* points = st->m_pointSpecs[which];
    XIoTable* table = &st->m_table[which];
    const int tagBase = which * st->m_channelsPerDev;  /* 点名取逻辑序号 */
    int i;

    memset(addrs, 0, HSF_DIG_BLOCK_COUNT * sizeof(XModbusBlockAddr));
    memset(blocks, 0, HSF_DIG_BLOCK_COUNT * sizeof(XIoBlockSpec));
    memset(points, 0, (size_t)(2 * HSF_DIGITAL_CHANNELS) * sizeof(XIoPointSpec));

    /* 块 0：离散输入（FC02）——阀到位反馈 / 按钮输入。 */
    addrs[HSF_DIG_BLOCK_DI].m_area = (uint8_t)XModbusDiscreteInputs;
    addrs[HSF_DIG_BLOCK_DI].m_address = (uint16_t)startAddr;
    addrs[HSF_DIG_BLOCK_DI].m_count = (uint16_t)channels;
    blocks[HSF_DIG_BLOCK_DI].m_id = (uint16_t)HSF_DIG_BLOCK_DI;
    blocks[HSF_DIG_BLOCK_DI].m_name = "di";
    blocks[HSF_DIG_BLOCK_DI].m_byteLen = (uint16_t)((channels + 7) / 8);
    blocks[HSF_DIG_BLOCK_DI].m_periodMs = (uint32_t)periodMs;
    blocks[HSF_DIG_BLOCK_DI].m_staleMs = HSF_DIG_STALE_MS;
    blocks[HSF_DIG_BLOCK_DI].m_native = &addrs[HSF_DIG_BLOCK_DI];

    /* 块 1：线圈（FC01 读回显 / FC05 写）——阀与泵的输出。 */
    addrs[HSF_DIG_BLOCK_DO].m_area = (uint8_t)XModbusCoils;
    addrs[HSF_DIG_BLOCK_DO].m_address = (uint16_t)startAddr;
    addrs[HSF_DIG_BLOCK_DO].m_count = (uint16_t)channels;
    blocks[HSF_DIG_BLOCK_DO].m_id = (uint16_t)HSF_DIG_BLOCK_DO;
    blocks[HSF_DIG_BLOCK_DO].m_name = "do";
    blocks[HSF_DIG_BLOCK_DO].m_byteLen = (uint16_t)((channels + 7) / 8);
    blocks[HSF_DIG_BLOCK_DO].m_periodMs = (uint32_t)periodMs;
    blocks[HSF_DIG_BLOCK_DO].m_staleMs = HSF_DIG_STALE_MS;
    blocks[HSF_DIG_BLOCK_DO].m_native = &addrs[HSF_DIG_BLOCK_DO];

    for (i = 0; i < channels; ++i) {
        XIoPointSpec* di = &points[i];
        XIoPointSpec* dos = &points[channels + i];
        di->m_role = (uint16_t)(HSF_DIG_ROLE_DI_BASE + i);
        di->m_blockId = (uint16_t)HSF_DIG_BLOCK_DI;
        di->m_offset = (uint32_t)(i >> 3);
        di->m_access = XIoAccess_Read;
        di->m_desc = kDigBitDesc[i & 7];
        di->m_tag = kDigTagDi[tagBase + i];
        /* DO 可读可写：读 = 线圈周期回读（写后回显），写 = 阀/泵控制。 */
        dos->m_role = (uint16_t)(HSF_DIG_ROLE_DO_BASE + i);
        dos->m_blockId = (uint16_t)HSF_DIG_BLOCK_DO;
        dos->m_offset = (uint32_t)(i >> 3);
        dos->m_access = XIoAccess_ReadWrite;
        dos->m_desc = kDigBitDesc[i & 7];
        dos->m_tag = kDigTagDo[tagBase + i];
    }

    table->m_name = (which == 0) ? "MT3A-IO1632 主模块" : "MT3A-IO1632 扩展模块";
    table->m_blocks = blocks;
    table->m_blockCount = HSF_DIG_BLOCK_COUNT;
    table->m_points = points;
    table->m_pointCount = 2 * channels;
}

/**
 * @brief 给一条链路钉上从站约束：只许单点写（FC05），绝不 FC0F。
 * @param link 目标链路。
 * @return 无。
 * @details [实锅口径] MT3A-IO1632 对 FC0F 回两次相同应答且事务号恒 0，
 *          第二次应答会毒化后续帧序。单点写天然 FC05；再经 Hub 的
 *          singleWriteOnly 把「相邻写并帧」也堵死（脏区间逐字下发）。
 */
static void digitalApplyUnitLimits(XModbusLink* link)
{
    XModbusHubUnitLimits lim;
    memset(&lim, 0, sizeof(lim));       /* 栈上结构体交给框架前先清零。 */
    lim.m_singleWriteOnly = true;
    XModbusLink_setUnitLimits(link, &lim);
}

/**
 * @brief 在途 DO 写登记销账。
 * @param st 目标站。
 * @param reqId 落定的请求号。
 * @param status 落定状态（XIoStatus）。
 * @return 无。
 * @details [主/扩展请求号撞号] 两个组的请求号各自从 1 递增，可能撞号——
 *          销账按「先登记先销」摘第一条命中，极端情况下诊断日志可能把
 *          扩展的落定记到主模块头上。只影响日志归属，不影响功能（阀状态
 *          以轮询回读为准），因此不为此维护按组隔离的登记表。
 */
static void digitalWriteSettle(HsfServerIoDigital* st, uint32_t reqId, int status)
{
    int i;
    for (i = 0; i < HSF_DIG_WRITE_PENDING; ++i) {
        HsfServerIoDigWriteWait* w = &st->m_writeWait[i];
        if (w->m_reqId != reqId) continue;
        if (status != (int)XIoStatus_Ok) {
            XPrintf("HsfServerIoDigital: DO 写落定失败（%s 模块 DO%u 目标=%d，"
                    "状态=%s）——以轮询回读为准\n",
                    w->m_ext ? "扩展" : "主", (unsigned)w->m_channel,
                    (int)w->m_on, XIoStatus_name(status));
        }
        memset(w, 0, sizeof(*w));
        return;
    }
    /* 请求号不在登记里（拆除后迟到的落定等）：静默丢弃，对齐旧口径
     * 「无动作在途的写落定不惊动任何人」。 */
}

/**
 * @brief 组 writeFinished 槽（主/扩展共用，receiver = 本站）。
 * @param receiver 连接的接收者（本站）；**不是**组，禁止按组强转。
 * @param args 信号参数（uint32 reqId, int status, int32 nativeError）。
 * @return 无。
 */
static void digitalOnWriteFinished(XObject* receiver, XVarList* args)
{
    HsfServerIoDigital* st;
    uint32_t reqId;
    int status;
    int32_t nativeError;
    if (!receiver || !args) return;
    XVarList_args_3(args, uint32_t, reqIdArg, int, statusArg, int32_t, errArg);
    reqId = reqIdArg;
    status = statusArg;
    nativeError = errArg;
    st = (HsfServerIoDigital*)receiver;
    if (nativeError != 0 && status != (int)XIoStatus_Ok) {
        /* 原生错误码仅诊断：与状态名一起给出现场排查方向。 */
        XPrintf("HsfServerIoDigital: DO 写落定异常（req=%u 状态=%s 原生码=%ld）\n",
                (unsigned)reqId, XIoStatus_name(status), (long)nativeError);
    }
    digitalWriteSettle(st, reqId, status);
}

/**
 * @brief 组 qualityChanged 槽：块质量跃迁打诊断日志。
 * @param receiver 连接的接收者（本站）。
 * @param args 信号参数（uint16 blockId, int quality）。
 * @param extName 组归属名（"主模块" / "扩展模块"）。
 * @return 无。
 * @details 信号只在跃迁沿发射（非 Good 才有意义），天然限频：现场看
 *          「数据怎么一会儿有一会儿没有」时，这条日志给出链路层的时间线。
 */
static void digitalOnQualityChanged(XObject* receiver, XVarList* args,
                                    const char* extName)
{
    uint16_t blockId;
    int quality;
    if (!receiver || !args) return;
    XVarList_args_2(args, uint16_t, blockIdArg, int, qualityArg);
    blockId = blockIdArg;
    quality = qualityArg;
    if (quality == (int)XIoQuality_Good) return;   /* 恢复正常不必刷屏。 */
    XPrintf("HsfServerIoDigital: %s %s 块质量 → %s\n",
            extName, (blockId == (uint16_t)HSF_DIG_BLOCK_DO) ? "DO" : "DI",
            XIoQuality_name(quality));
}

static void digitalOnQualityMain(XObject* receiver, XVarList* args)
{
    digitalOnQualityChanged(receiver, args, "主模块");
}

static void digitalOnQualityExt(XObject* receiver, XVarList* args)
{
    digitalOnQualityChanged(receiver, args, "扩展模块");
}

/**
 * @brief 订阅一个组的 blockUpdated/qualityChanged 诊断与写落定信号。
 * @param st 目标站。
 * @param group 目标组。
 * @param isExt true = 扩展模块组（选 Ext 版槽函数）。
 * @param outWrite 输出 writeFinished 订阅句柄。
 * @param outQuality 输出 qualityChanged 订阅句柄。
 * @return 全部订阅成功 true。
 * @note 第 4 代数据刷新 = 组把解码后的值放在点上（纯内存读快照），站的
 *       取值函数直接读组即可，**不需要** blockUpdated 缓存；这里只订
 *       writeFinished（写落定对回）与 qualityChanged（质量跃迁诊断）。
 */
static bool digitalConnectSignals(HsfServerIoDigital* st, XIoDataGroup* group,
                                  bool isExt, XConnection** outWrite,
                                  XConnection** outQuality)
{
    *outWrite = XObject_connect((XObject*)group,
                                XSignal(XIoDataGroup_writeFinished_signal),
                                (XObject*)st,
                                digitalOnWriteFinished,
                                XConnectionType_Direct | XConnectionType_RawReceiver);
    *outQuality = XObject_connect((XObject*)group,
                                  XSignal(XIoDataGroup_qualityChanged_signal),
                                  (XObject*)st,
                                  isExt ? digitalOnQualityExt : digitalOnQualityMain,
                                  XConnectionType_Direct | XConnectionType_RawReceiver);
    return (*outWrite && *outQuality);
}

/* ==================== 生命周期 ==================== */

static void VHsfServerIoDigital_deinit(XObject* obj)
{
    HsfServerIoDigital* st = (HsfServerIoDigital*)obj;
    if (!st) return;
    HsfServerIoDigital_unmount(st);
    XClass_Deinit_Parent(XObject, obj);
}

XVtable* HsfServerIoDigital_class_init(void)
{
    XVTABLE_INIT_DEFAULT(HsfServerIoDigital)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VHsfServerIoDigital_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(HsfServerIoDigital);
    return XVTABLE_DEFAULT;
}

void HsfServerIoDigital_init(HsfServerIoDigital* st)
{
    if (!st) return;
    XMemset(st, 0, sizeof(*st));
    XObject_init((XObject*)st);
    XClassGetVtable(st) = HsfServerIoDigital_class_init();
    st->m_devId = -1;
    st->m_devIdExt = -1;
    st->m_channelsPerDev = HSF_DIG_CHANNELS;
    st->m_mounted = false;
}

/* ==================== 装配 ==================== */

/**
 * @brief 装配并启动一个从站组：建声明表 → 组 + 链路 → 装配 → 订阅 → 启动。
 * @param st 目标站。
 * @param which 0 = 主模块、1 = 扩展模块。
 * @param devId 该从站在 Hub 里的设备句柄。
 * @param channels 本组通道数（每台 ≤ HSF_DIG_CHANNELS）。
 * @param startAddr 远端起始地址。
 * @param pollMs 采集周期（毫秒）。
 * @param outGroup 输出通道组。
 * @param outLink 输出链路。
 * @param outWrite 输出 writeFinished 订阅。
 * @param outQuality 输出 qualityChanged 订阅。
 * @return 成功 true。
 * @details [每从站一组一链] XModbusLink 绑定 (Hub, 设备号, 站号)，块的原生
 *          地址里没有设备号 ⇒ 两台模块聚合必须两条链路、两个组。
 */
static bool digitalMountUnit(HsfServerIoDigital* st, int which, int devId,
                             int channels, int startAddr, int pollMs,
                             XIoDataGroup** outGroup, XModbusLink** outLink,
                             XConnection** outWrite, XConnection** outQuality)
{
    XIoDataGroup* group;
    XModbusLink* link;

    digitalBuildTable(st, which, channels, startAddr, pollMs);
    group = XIoDataGroup_create();
    link = XModbusLink_create(st->m_hub, devId, HSF_DIG_UNIT_ID);
    if (!group || !link) {
        XPrintf("HsfServerIoDigital: 组/链路创建失败（%s）\n",
                (which == 0) ? "主模块" : "扩展模块");
        if (group) XClassDelete((XClass*)group);
        if (link) XClassDelete((XClass*)link);
        return false;
    }
    digitalApplyUnitLimits(link);
    /* 装配四步（挂链路 → 登记块 → 登记点 → 按声明周期设调度）一体完成；
     * 失败时已登记的部分随组一起在 unmount 里释放。 */
    if (!XIoAssembly_mount(group, (XIoLink*)link, &st->m_table[which])) {
        XPrintf("HsfServerIoDigital: 声明表装配失败（%s）\n",
                (which == 0) ? "主模块" : "扩展模块");
        XClassDelete((XClass*)group);
        XClassDelete((XClass*)link);
        return false;
    }
    if (!digitalConnectSignals(st, group, which != 0, outWrite, outQuality)) {
        XPrintf("HsfServerIoDigital: 组信号订阅失败（%s）\n",
                (which == 0) ? "主模块" : "扩展模块");
        XClassDelete((XClass*)group);
        XClassDelete((XClass*)link);
        *outWrite = NULL;
        *outQuality = NULL;
        return false;
    }
    /* 启动：链路订阅 Hub 信号 + 质量巡检 + 按已登记调度拉起轮询。 */
    if (!XIoDataGroup_start(group))
        XPrintf("HsfServerIoDigital: 通道组启动失败（%s）\n",
                (which == 0) ? "主模块" : "扩展模块");
    *outGroup = group;
    *outLink = link;
    return true;
}

/**
 * @brief 站装配核心：挂设备 → 逐从站装配组与链路 → 连接建立。
 * @param st 目标站。
 * @param client 主模块客户端（所有权转移给 Hub）。
 * @param extClient 扩展模块客户端（所有权转移给 Hub；NULL=不聚合）。
 * @param channels 对外点数（含扩展；调用方已夹到合法范围）。
 * @param startAddr 远端起始地址（已夹）。
 * @param pollMs 采集周期（已夹）。
 * @return 成功 true；失败时已完成内部清理。
 */
static bool digitalMountCore(HsfServerIoDigital* st, XModbusClient* client,
                             XModbusClient* extClient, int channels,
                             int startAddr, int pollMs)
{
    int perDev = st->m_channelsPerDev;
    int mainChannels;
    int extChannels = 0;

    st->m_hub = XModbusHub_create();
    st->m_client = client;      /* 仅用于诊断查询；所有权在 Hub。 */
    if (!st->m_hub || !client) {
        XPrintf("HsfServerIoDigital: Hub/客户端创建失败\n");
        goto fail;
    }

    /* ---- ① 挂设备（Hub 上只做 addDevice，映射与节拍归链路） ---- */
    st->m_devId = XModbusHub_addDevice_2(st->m_hub, client, "di-do-12");
    if (st->m_devId < 0) {
        XPrintf("HsfServerIoDigital: 主模块挂 Hub 失败\n");
        goto fail;
    }
    if (extClient) {
        st->m_clientExt = extClient;
        st->m_devIdExt = XModbusHub_addDevice_2(st->m_hub, extClient, "di-do-13");
        if (st->m_devIdExt < 0) {
            XPrintf("HsfServerIoDigital: 扩展模块挂 Hub 失败（降级为 16 点）\n");
            st->m_clientExt = NULL;
            XClassDelete((XClass*)extClient);   /* addDevice 失败不接管。 */
        }
    }
    if (st->m_devIdExt >= 0) {
        mainChannels = perDev;
        extChannels = channels - perDev;
        if (extChannels <= 0) {                 /* 点数没过半：用不上扩展。 */
            XModbusHub_removeDevice(st->m_hub, st->m_devIdExt);
            st->m_devIdExt = -1;
            st->m_clientExt = NULL;             /* 所有权随 removeDevice 释放。 */
            mainChannels = channels;
        }
    } else {
        mainChannels = channels;
    }

    /* ---- ② 逐从站装配（一台从站 = 一组一链） ---- */
    if (!digitalMountUnit(st, 0, st->m_devId, mainChannels, startAddr, pollMs,
                          &st->m_group, &st->m_link,
                          &st->m_writeConn, &st->m_qualityConn)) {
        goto fail;
    }
    if (st->m_devIdExt >= 0) {
        if (!digitalMountUnit(st, 1, st->m_devIdExt, extChannels, startAddr,
                              pollMs, &st->m_groupExt, &st->m_linkExt,
                              &st->m_writeConnExt, &st->m_qualityConnExt)) {
            goto fail;
        }
        XPrintf("HsfServerIoDigital: 扩展模块已接入（逻辑点 %d..%d）\n",
                perDev, channels - 1);
    }

    /* ---- ③ 连接建立（传输层动作：链路只管订阅与轮询编排） ---- */
    XModbusHub_connectAll(st->m_hub);

    st->m_channelCount = channels;
    st->m_startAddr = startAddr;
    st->m_mounted = true;
    /* [注入链路：挂自愈看门狗] 节拍此刻才确定（重挂定时器要用它）。
     * 真机装配（mount 建 TCP 客户端）不置 m_injected，行为不变。 */
    if (st->m_injected) {
        const uint64_t nowMs =
            (uint64_t)XDateTime_currentMSecsSinceEpoch();
        HsfServerBusHeal_arm(&st->m_heal, client, pollMs, nowMs);
        if (st->m_devIdExt >= 0 && st->m_clientExt)
            HsfServerBusHeal_arm(&st->m_healExt, st->m_clientExt, pollMs, nowMs);
        XPrintf("HsfServerIoDigital: 注入链路自愈已启用（主模块%s；失联重连 + "
                "数据停滞重挂 %dms 定时器）\n",
                (st->m_devIdExt >= 0 && st->m_clientExt) ? " + 扩展模块" : "",
                pollMs);
    }
    return true;

fail:
    HsfServerIoDigital_unmount(st);
    return false;
}

bool HsfServerIoDigital_mountWithClient(HsfServerIoDigital* st,
                                        struct XModbusClient* client,
                                        int channels, int startAddr,
                                        int pollMs, int timeoutMs)
{
    return HsfServerIoDigital_mountWithClients(st, client, NULL, channels,
                                               startAddr, pollMs, timeoutMs);
}

bool HsfServerIoDigital_mountWithClients(HsfServerIoDigital* st,
                                        struct XModbusClient* client,
                                        struct XModbusClient* extClient,
                                        int channels, int startAddr,
                                        int pollMs, int timeoutMs)
{
    int perDev;
    int maxTotal;

    if (!st || st->m_mounted || !client) return false;
    if (channels <= 0) return false;

    perDev = HSF_DIG_CHANNELS;
    if (perDev > HSF_DIGITAL_CHANNELS) perDev = HSF_DIGITAL_CHANNELS;
    if (startAddr < 0) startAddr = 0;
    /* 扩展模块最多再给一台，合计不超过对外点数上限。 */
    maxTotal = perDev * (extClient ? 2 : 1);
    if (maxTotal > HSF_DIGITAL_CHANNELS) maxTotal = HSF_DIGITAL_CHANNELS;
    if (channels > maxTotal) channels = maxTotal;
    /* 点数没超过单台能力 ⇒ 用不上扩展模块（与真实装配的降级口径一致）。 */
    if (extClient && channels <= perDev) extClient = NULL;
    if (startAddr >= perDev) startAddr = 0;
    if (channels > maxTotal - startAddr) channels = maxTotal - startAddr;
    if (pollMs < 20) pollMs = 20;
    if (timeoutMs < 200) timeoutMs = 200;

    st->m_channelsPerDev = perDev;
    /* [注入链路标记] 本入口的客户端由调用方给（模拟设备/单测），底层可能是
     * 没有任何重连实现的虚拟客户端 ⇒ 装配尾部要挂服务端自愈看门狗。 */
    st->m_injected = true;
    XModbusClient_setTimeout((XModbusClient*)client, (size_t)timeoutMs);
    if (extClient)
        XModbusClient_setTimeout((XModbusClient*)extClient, (size_t)timeoutMs);
    if (!digitalMountCore(st, (XModbusClient*)client,
                          (XModbusClient*)extClient,
                          channels, startAddr, pollMs)) {
        return false;
    }
    XPrintf("HsfServerIoDigital: 装配完成（%d 点 DI+DO，外部客户端%s，"
            "起址 %d，采集 %dms）\n", st->m_channelCount,
            extClient ? "（双模块）" : "", startAddr, pollMs);
    return true;
}

bool HsfServerIoDigital_mount(HsfServerIoDigital* st, const char* host,
                              int port, int unitId, int channels,
                              int startAddr, int pollMs, int timeoutMs)
{
    int perDev;
    bool extOnline = false;

    if (!st || st->m_mounted) return false;
    if (!host || !host[0]) return false;
    if (channels <= 0) return false;
    /* 单台模块的物理点数上限（实测 16 点；读 32 点回 EXC03）。 */
    perDev = HSF_DIG_CHANNELS;
    if (perDev > HSF_DIGITAL_CHANNELS) perDev = HSF_DIGITAL_CHANNELS;
    if (channels > perDev) channels = perDev;
    if (startAddr < 0) startAddr = 0;
    /* [实测硬约束] 起始 + 点数跨出单台 16 点 ⇒ 模块回 EXC03/EXC02。
     * 夹进合法范围，宁可少读也不发非法请求（非法请求会拖慢整条链路：
     * 模块要等超时才释放通道）。 */
    if (startAddr >= perDev) startAddr = 0;
    if (channels > perDev - startAddr) channels = perDev - startAddr;
    if (pollMs < 20) pollMs = 20;
    if (timeoutMs < 200) timeoutMs = 200;

    st->m_channelsPerDev = perDev;

    /* [32 点自动装配] HSF_DIG_HOST_EXT 非空时先探它：在线就两台合成 32 点，
     * 不在线（拆机/断网/上电中）就只读主模块自己的 16 点。
     * 降级必须自动——现场拔掉一台不该让整块 IO 跟着失联。
     * [当前现场] 该宏为空 = 本来就没有扩展模块，直接单台 16 点，
     * 不是"降级"。 */
    if (HSF_DIG_HOST_EXT[0]) {
        extOnline = digitalProbeOnline(HSF_DIG_HOST_EXT, port, 400);
        XPrintf("HsfServerIoDigital: 扩展模块 %s %s\n", HSF_DIG_HOST_EXT,
                extOnline ? "在线（按 32 点装配）" : "不在线（降级为 16 点）");
    } else {
        XPrintf("HsfServerIoDigital: 未配置扩展模块（单台 16 点）\n");
    }

    /* ---- 主模块客户端（HSF_DIG_HOST，当前现场 .13） ---- */
    st->m_client = (struct XModbusClient*)XModbusTcpClient_create();
    if (!st->m_client) {
        XPrintf("HsfServerIoDigital: 客户端创建失败\n");
        return false;
    }
    digitalSetConnParam((XModbusDevice*)st->m_client,
                        XModbusDevice_NetworkAddressParameter, true, 0, host);
    digitalSetConnParam((XModbusDevice*)st->m_client,
                        XModbusDevice_NetworkPortParameter, false, port, NULL);
    /* [超时给足] 该模块应答实测 0.4~0.8s，比其它设备慢一个数量级；
     * 用缺省 1000ms 会偶发假超时（超时后 Hub 会重发，帧序容易乱）。 */
    XModbusClient_setTimeout((XModbusClient*)st->m_client, (size_t)timeoutMs);

    /* ---- 扩展模块（.13）：在线才建客户端（装配由 core 统一完成） ---- */
    {
        XModbusClient* extClient = NULL;
        if (extOnline && channels == perDev) {
            st->m_clientExt = (struct XModbusClient*)XModbusTcpClient_create();
            if (!st->m_clientExt) {
                XPrintf("HsfServerIoDigital: 扩展模块客户端创建失败（降级 16 点）\n");
            } else {
                digitalSetConnParam((XModbusDevice*)st->m_clientExt,
                                    XModbusDevice_NetworkAddressParameter, true, 0,
                                    HSF_DIG_HOST_EXT);
                digitalSetConnParam((XModbusDevice*)st->m_clientExt,
                                    XModbusDevice_NetworkPortParameter, false,
                                    port, NULL);
                XModbusClient_setTimeout((XModbusClient*)st->m_clientExt,
                                         (size_t)timeoutMs);
                extClient = (XModbusClient*)st->m_clientExt;
                channels += perDev;          /* 对外点数变成 32 */
            }
        }

        /* 核心装配：挂设备 → 逐从站装配组与链路 → 连接建立。
         * [unitId 用宏] core 内部按 HSF_DIG_UNIT_ID 建链路；本函数的 unitId
         * 参数保留为兼容既有调用（现场实测恒 1，与宏一致）。 */
        (void)unitId;
        if (!digitalMountCore(st, (XModbusClient*)st->m_client, extClient,
                              channels, startAddr, pollMs)) {
            return false;
        }
    }

    XPrintf("HsfServerIoDigital: 装配完成（%d 点 DI+DO，%s，起址 %d，采集 %dms，超时 %dms）\n",
            st->m_channelCount,
            (st->m_devIdExt >= 0) ? "双模块聚合" : "单模块",
            startAddr, pollMs, timeoutMs);
    return true;
}

void HsfServerIoDigital_unmount(HsfServerIoDigital* st)
{
    if (!st) return;
    /* 看门狗先撤：拆除过程中 Hub/客户端会整体释放，不能再让它碰。 */
    HsfServerBusHeal_disarm(&st->m_heal);
    HsfServerBusHeal_disarm(&st->m_healExt);
    st->m_injected = false;
    /* 先断本站订阅（本站是接收者；组析构也会清，但显式断干净）。 */
    if (st->m_writeConn)   { XObject_disconnect_2(st->m_writeConn);   st->m_writeConn = NULL; }
    if (st->m_qualityConn) { XObject_disconnect_2(st->m_qualityConn); st->m_qualityConn = NULL; }
    if (st->m_writeConnExt)   { XObject_disconnect_2(st->m_writeConnExt);   st->m_writeConnExt = NULL; }
    if (st->m_qualityConnExt) { XObject_disconnect_2(st->m_qualityConnExt); st->m_qualityConnExt = NULL; }
    /* 在途写登记随拆清空：迟到落定不再认领。 */
    memset(st->m_writeWait, 0, sizeof(st->m_writeWait));
    /* 组先停（停巡检 + 停链路 + 在途请求按 Canceled 落定）再删；
     * 组析构会托管释放块与点。链路在组之后删（组析构可能触碰链路）。 */
    if (st->m_group) {
        XIoDataGroup_stop(st->m_group);
        XClassDelete((XClass*)st->m_group);
        st->m_group = NULL;
    }
    if (st->m_link)  { XClassDelete((XClass*)st->m_link);  st->m_link = NULL; }
    if (st->m_groupExt) {
        XIoDataGroup_stop(st->m_groupExt);
        XClassDelete((XClass*)st->m_groupExt);
        st->m_groupExt = NULL;
    }
    if (st->m_linkExt) { XClassDelete((XClass*)st->m_linkExt); st->m_linkExt = NULL; }
    if (st->m_hub) {
        XModbusHub_stopPolling(st->m_hub);
        XModbusHub_disconnectAll(st->m_hub);
        XClassDelete((XClass*)st->m_hub);
        st->m_hub = NULL;
    }
    st->m_client = NULL;      /* 所有权在 Hub，随 Hub 释放。 */
    st->m_clientExt = NULL;   /* 同上。 */
    st->m_devId = -1;
    st->m_devIdExt = -1;
    st->m_channelCount = 0;
    st->m_startAddr = 0;
    st->m_mounted = false;
}

/* ==================== 读写 ==================== */

bool HsfServerIoDigital_readDi(const HsfServerIoDigital* st, uint32_t* outMask,
                               bool* outValid)
{
    int ch;

    if (outValid) *outValid = false;
    if (outMask) *outMask = 0;
    if (!st || !st->m_mounted || !st->m_group || !outMask) return false;

    for (ch = 0; ch < st->m_channelCount; ++ch) {
        XIoDataGroup* group;
        uint16_t role;
        bool on = false;
        group = digitalChannelGroup(st, ch, false, &role);
        if (!group) continue;
        /* 值快照是纯内存读；读到过值（hasValue）即"该路有效"。 */
        if (!XIoDataGroup_valueBool(group, role, &on)) continue;
        if (on) *outMask |= (1u << ch);
        if (outValid) *outValid = true;
    }
    return outValid ? *outValid : true;
}

bool HsfServerIoDigital_readDo(const HsfServerIoDigital* st, uint32_t* outMask,
                               bool* outValid)
{
    int ch;

    if (outValid) *outValid = false;
    if (outMask) *outMask = 0;
    if (!st || !st->m_mounted || !st->m_group || !outMask) return false;

    for (ch = 0; ch < st->m_channelCount; ++ch) {
        XIoDataGroup* group;
        uint16_t role;
        bool on = false;
        group = digitalChannelGroup(st, ch, true, &role);
        if (!group) continue;
        /* DO 点可读：值来自线圈周期回读（FC01）与写入的乐观更新，
         * 二者都落在同一个点上——第 4 代不再分输入/输出两个读入口。 */
        if (!XIoDataGroup_valueBool(group, role, &on)) continue;
        if (on) *outMask |= (1u << ch);
        if (outValid) *outValid = true;
    }
    return outValid ? *outValid : true;
}

bool HsfServerIoDigital_writeDo(HsfServerIoDigital* st, int channel, bool on)
{
    XIoDataGroup* group;
    uint16_t role;
    uint32_t reqId;
    int i;

    if (!st || !st->m_mounted || !st->m_group) return false;
    group = digitalChannelGroup(st, channel, true, &role);
    if (!group) return false;
    /* 单点写 ⇒ FC05（见文件头核实结论 + singleWriteOnly 约束）。绝不批量写。 */
    reqId = XIoDataGroup_writeBool(group, role, on);
    if (reqId == 0u) return false;
    /* 登记在途：writeFinished 到达时按请求号对回（失败打诊断日志）。 */
    for (i = 0; i < HSF_DIG_WRITE_PENDING; ++i) {
        HsfServerIoDigWriteWait* w = &st->m_writeWait[i];
        if (w->m_reqId != 0u) continue;
        w->m_reqId = reqId;
        w->m_channel = (uint16_t)channel;
        w->m_ext = (group == st->m_groupExt) ? 1u : 0u;
        w->m_on = on ? 1u : 0u;
        break;
    }
    return true;
}

bool HsfServerIoDigital_isDiFresh(const HsfServerIoDigital* st, int channel)
{
    XIoDataGroup* group;
    uint16_t role;
    if (!st || !st->m_mounted || !st->m_group) return false;
    group = digitalChannelGroup(st, channel, false, &role);
    if (!group) return false;
    /* 第 4 代新鲜度 = 块质量 Good（门限 = max(声明基线 5000ms, 周期 × 3)，
     * 由通道组统一判；扩展模块掉线只影响自己组里的半区）。 */
    return XIoDataGroup_isGood(group, role);
}

bool HsfServerIoDigital_readDiBit(const HsfServerIoDigital* st, int channel,
                                  bool* outOn)
{
    XIoDataGroup* group;
    uint16_t role;
    if (outOn) *outOn = false;
    if (!st || !st->m_mounted || !st->m_group || !outOn) return false;
    group = digitalChannelGroup(st, channel, false, &role);
    if (!group) return false;
    return XIoDataGroup_valueBool(group, role, outOn);
}

/* ==================== 查询 ==================== */

bool HsfServerIoDigital_isMounted(const HsfServerIoDigital* st)
{
    return st && st->m_mounted;
}

int HsfServerIoDigital_channelCount(const HsfServerIoDigital* st)
{
    return st ? st->m_channelCount : 0;
}

XModbusHub* HsfServerIoDigital_hub(const HsfServerIoDigital* st)
{
    return st ? st->m_hub : NULL;
}

bool HsfServerIoDigital_setPollMs(HsfServerIoDigital* st, int ms)
{
    bool ok = true;
    const uint32_t period = (ms > 0) ? (uint32_t)ms : 0u;
    const bool enabled = (ms > 0);
    if (!st || !st->m_mounted || !st->m_group) return false;
    /* 第 4 代：块级调度 = 唯一节拍入口。DI/DO 两块同拍切换；扩展模块的
     * 两个块与主模块同拍（只切主模块的话 32 点聚合的半区节拍漂移）。 */
    ok &= XIoDataGroup_setSchedule(st->m_group, (uint16_t)HSF_DIG_BLOCK_DI,
                                      period, enabled);
    ok &= XIoDataGroup_setSchedule(st->m_group, (uint16_t)HSF_DIG_BLOCK_DO,
                                      period, enabled);
    if (st->m_groupExt) {
        ok &= XIoDataGroup_setSchedule(st->m_groupExt,
                                          (uint16_t)HSF_DIG_BLOCK_DI,
                                          period, enabled);
        ok &= XIoDataGroup_setSchedule(st->m_groupExt,
                                          (uint16_t)HSF_DIG_BLOCK_DO,
                                          period, enabled);
    }
    return ok;
}

struct XModbusVirtualModel* HsfServerIoDigital_simModel(
    const HsfServerIoDigital* st)
{
    const XModbusVirtualClient* c;
    if (!st || !st->m_client) return NULL;
    /* [必须验虚表] m_client 是 XModbusClient*，真实设备也走这条指针；
     * 直接强转成 XModbusVirtualClient 再读 m_model 是**未定义行为**
     * （读到 TCP 客户端的别的字段当模型指针）。按虚表判断类型。 */
    c = (const XModbusVirtualClient*)st->m_client;
    if (XClassGetVtable(c) != XModbusVirtualClient_class_init()) return NULL;
    return XModbusVirtualClient_model(c);
}

struct XModbusVirtualModel* HsfServerIoDigital_simModelExt(
    const HsfServerIoDigital* st)
{
    const XModbusVirtualClient* c;
    if (!st || !st->m_clientExt) return NULL;
    c = (const XModbusVirtualClient*)st->m_clientExt;
    if (XClassGetVtable(c) != XModbusVirtualClient_class_init()) return NULL;
    return XModbusVirtualClient_model(c);
}

/* ==================== 注入链路自愈 ==================== */

/**
 * @brief 跑一拍自愈检查（主模块 + 扩展模块各一）。
 * @details [病根] 模拟/单测链路注入的是 XModbusVirtualClient：它只有
 *          "改状态字"的 Open/Close，**没有重连实现**，autoReconnect 对它
 *          是空操作。设备一旦被判失联、或轮询定时器被误杀（定时器 id 是
 *          全局槽位，误杀即静默停摆），Hub 的泵就对它永久沉默；通道组按
 *          块判质量 ⇒ 电磁阀那六路的到位反馈一会儿有一会儿没有，最后全变
 *          "不新鲜"。本函数由服务端 tick 每拍调用，策略与 485 两路完全
 *          一致（见 HsfServerBusHeal_step）。
 */
bool HsfServerIoDigital_watchdog(HsfServerIoDigital* st, uint64_t nowMs)
{
    bool acted = false;
    if (!st || !st->m_mounted || !st->m_hub || !st->m_injected) return false;
    if (HsfServerBusHeal_step(&st->m_heal, st->m_hub, st->m_devId,
                              st->m_client, "数字量主模块", nowMs)) {
        acted = true;
    }
    if (st->m_devIdExt >= 0 && st->m_clientExt) {
        if (HsfServerBusHeal_step(&st->m_healExt, st->m_hub, st->m_devIdExt,
                                  st->m_clientExt, "数字量扩展模块", nowMs)) {
            acted = true;
        }
    }
    return acted;
}
