/**
 * @file       xiodata_test.c
 * @brief      XIoData 第 4 代核心回归测试（进程内自跑，不依赖传输层）。
 * @details    [2026-12-06 XIoData 第 4 代配套重写] 旧版 138 条断言查的是第 3 代
 *             「点类型 / 逐点喂值 / Modbus 链路手工映射」那套接口；第 4 代把
 *             形状收进 XIoDataDesc、把数据流收成「块 + 全异步 + 质量单一口径」，
 *             本文件按新契约整文件重写，入口（XIoDataTest_run）与打印风格不变。
 *
 *             旧 138 条的映射口径（每条旧断言去哪儿了）：
 *               ① 点容器 role/type/tag/有效值     -> 段② 点容器（声明式 spec，
 *                  类型信息进 desc/access；无值时不返回值等价保留）
 *               ①b/②/③ 旧模拟量点子类的标度与符号 -> 段① 编解码向量
 *                  （NumDen/FactorOffset/负数/向零取整/钳位全部在 codec 一处验）
 *               ③b 数字/模拟拆分守门（sizeof/isa）-> 设计已删除（不再有子类拆分），
 *                  保留「基类句柄多态删除不崩溃」精神于段②
 *               ④ 链路缺省虚槽                    -> 段⑩（槽名换成第 4 代九槽）
 *               ⑤ 假链路虚槽分派                  -> 段⑩（手搓假链路换成
 *                  XMemoryLink + 本文件内最小子类 XChanV4Link）
 *               ⑥ 组基础（addPoint 拒绝/计数/remove）-> 段④
 *               ⑥b 逐点喂值接口                  -> 段⑥（数据流入只有事件：
 *                  pushBlock 一帧发一次 blockUpdated）
 *               ⑦⑧ Modbus 链路手工映射/订阅计数 -> 不在本文件迁移：查询接口已换
 *                  XModbusLink_queryBlock 且必须挂真 Hub（XModbusLink_create 的 hub
 *                  参数不可为 NULL），该职责随 xmodbus_virtual_test.c 一线的迁移走；
 *                  本文件以 XMemoryLink 覆盖块登记/调度等价面
 *               ⑨ 旧装配器                        -> 段③（XIoTable_valid +
 *                  XIoAssembly_mount/mountPoint/unmount）
 *
 *             新契约重点覆盖（工作单清单）：
 *               1 编解码：每格式 x 每字节序已知向量（期望值手算，见各断言注释）、
 *                 NumDen/FactorOffset 标度（负数、向零取整、偏移）、Bits 跨字节、
 *                 descValid 全部非法情形、编解码互逆、失败不改输出
 *               2 声明表与装配（valid 错误 / mount / mountPoint 惰性 / unmount）
 *               3 点与块生命周期（addPoint 拒绝 / removeBlock 连带摘点）
 *               4 全异步契约（调用深度标志 / 请求号 / 拒绝路径零信号）
 *               5 数据流入只有事件（pushBlock -> 恰好一次 blockUpdated）
 *               6 质量单一口径（Never/Good/Stale/Offline + setStaleMs + 下限 200ms）
 *               7 显式读与取消（先 blockUpdated 后 readFinished / Timeout / inFlight）
 *               8 写的乐观更新与编码（writeAt 与手工编码一致 / 位域读改写）
 *               9 链路基类缺省槽 + 派生类 _base 分派
 *
 *             退出码 = 失败用例数。
 */
#include <stdio.h>
#include <string.h>

#include "XCoreApplication.h"
#include "XDateTime.h"
#include "XThread.h"
#include "XIoData/XIoDataGroup.h"
#include "XIoData/XIoTable.h"
#include "XIoData/XMemoryLink.h"

#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON

/* ==================== 断言与事件泵辅助（与旧文件同款口径） ==================== */

static int g_pass = 0;
static int g_fail = 0;

/**
 * @brief 记录一条断言。
 * @param cond 条件（true=通过）。
 * @param desc 用例描述（静态字符串）。
 * @return 无。
 */
static void check(bool cond, const char* desc)
{
    if (cond) {
        ++g_pass;
        printf("  [OK] %s\n", desc);
    } else {
        ++g_fail;
        fprintf(stderr, "  [FAIL] %s\n", desc);
    }
}

/** @brief 事件泵：循环处理事件直到指定毫秒用完（信号/巡检定时器都要靠它派发）。 */
static void spinMs(int64_t ms)
{
    int64_t t0 = XDateTime_currentMSecsSinceEpoch();
    while (XDateTime_currentMSecsSinceEpoch() - t0 < ms) {
        XCoreApplication_processEvents(0);
        XThread_msleep(2);
    }
}

/**
 * @brief 循环泵事件直到计数器达到目标值或超时（等信号一律这样写，不假定一泵就到）。
 * @param counter 目标计数器（信号槽递增的全局量）。
 * @param target 期望达到的值。
 * @param timeoutMs 超时毫秒。
 * @return 达成 true；超时 false。
 */
static bool waitForCount(volatile const int* counter, int target, int timeoutMs)
{
    int64_t t0 = XDateTime_currentMSecsSinceEpoch();
    while (*counter < target) {
        if (XDateTime_currentMSecsSinceEpoch() - t0 >= timeoutMs) return false;
        XCoreApplication_processEvents(0);
        XThread_msleep(2);
    }
    return true;
}

/**
 * @brief 循环泵事件直到块质量达到目标值或超时。
 * @param group 通道组。
 * @param blockId 块 id。
 * @param q 目标质量。
 * @param timeoutMs 超时毫秒。
 * @return 达成 true；超时 false。
 */
static bool waitForQuality(const XIoDataGroup* group, uint16_t blockId,
                           XIoQuality q, int timeoutMs)
{
    int64_t t0 = XDateTime_currentMSecsSinceEpoch();
    while (XIoDataGroup_blockQuality(group, blockId) != q) {
        if (XDateTime_currentMSecsSinceEpoch() - t0 >= timeoutMs) return false;
        XCoreApplication_processEvents(0);
        XThread_msleep(2);
    }
    return true;
}

/** @brief 两个 double 是否足够近（浮点向量断言用）。 */
static bool dblNear(double a, double b)
{
    double d = a - b;
    return (d < 0.0 ? -d : d) < 1e-6;
}

/* ==================== 信号汇聚槽（四信号的唯一记录点） ==================== */

/** @brief 单条写落定记录（按请求号回查用）。 */
typedef struct ChanDoneRec {
    uint32_t m_req;            /**< 请求号。 */
    int m_status;              /**< XIoStatus。 */
    int32_t m_native;          /**< 原生错误码。 */
} ChanDoneRec;

/** @brief 信号汇聚器：所有用例共享，用例开始时 resetSink 归零。 */
typedef struct ChanSink {
    int blockUpdated;              /**< blockUpdated 总次数。 */
    uint16_t lastBlockId;          /**< 最近一次 blockUpdated 的块 id。 */
    int perBlock[16];              /**< 按块计数（本测试块 id 都 < 16）。 */
    int qChanged[16];              /**< 按块的 qualityChanged 次数。 */
    int qChangedTotal;             /**< qualityChanged 总次数。 */
    int lastQuality;               /**< 最近一次质量值。 */
    int writeFinished;             /**< writeFinished 总次数。 */
    uint32_t lastWriteReq;         /**< 最近一次写的请求号。 */
    int lastWriteStatus;           /**< 最近一次写的状态。 */
    int32_t lastWriteNative;       /**< 最近一次写的原生错误码。 */
    ChanDoneRec writes[32];        /**< 写落定记录（超出丢弃）。 */
    int writesN;                   /**< 记录条数。 */
    int readFinished;              /**< readFinished 总次数。 */
    uint32_t lastReadReq;          /**< 最近一次读的请求号。 */
    int lastReadStatus;            /**< 最近一次读的状态。 */
    long seq;                      /**< 事件全局序号（验先后顺序）。 */
    long blockUpdatedSeq;          /**< 最近一次 blockUpdated 的序号。 */
    long readFinishedSeq;          /**< 最近一次 readFinished 的序号。 */
    int inWriteCall;               /**< 测试置 1 = 正处在 write 调用栈里。 */
    int writeRanInsideCall;        /**< 槽在受理调用栈内被执行（违约标志）。 */
    int inReadCall;                /**< 测试置 1 = 正处在 read 调用栈里。 */
    int readRanInsideCall;         /**< 槽在受理调用栈内被执行（违约标志）。 */
} ChanSink;

static ChanSink g_sink;

/** @brief 归零汇聚器（每个用例开始时调用）。 */
static void resetSink(void)
{
    memset(&g_sink, 0, sizeof(g_sink));
}

/** @brief blockUpdated 槽。 */
static void chan_onBlockUpdated(XObject* receiver, XVarList* args)
{
    uint16_t blockId = 0;
    (void)receiver;
    if (!args) return;
    /* 手工解包（XVarList_args_N 宏会展开成 const T const 双限定符，MSVC 报 C4114）。 */
    XVarList_start(args);
    blockId = XVarList_arg(args, uint16_t);
    ++g_sink.blockUpdated;
    g_sink.lastBlockId = blockId;
    if (blockId < 16) ++g_sink.perBlock[blockId];
    g_sink.blockUpdatedSeq = ++g_sink.seq;
}

/** @brief qualityChanged 槽。 */
static void chan_onQualityChanged(XObject* receiver, XVarList* args)
{
    uint16_t blockId = 0;
    int quality = 0;
    (void)receiver;
    if (!args) return;
    XVarList_start(args);
    blockId = XVarList_arg(args, uint16_t);
    quality = XVarList_arg(args, int);
    if (blockId < 16) ++g_sink.qChanged[blockId];
    ++g_sink.qChangedTotal;
    g_sink.lastQuality = quality;
}

/** @brief writeFinished 槽（顺带抓「在受理调用栈内被调」的违约）。 */
static void chan_onWriteFinished(XObject* receiver, XVarList* args)
{
    uint32_t reqId = 0;
    int status = 0;
    int32_t nativeError = 0;
    (void)receiver;
    if (!args) return;
    XVarList_start(args);
    reqId = XVarList_arg(args, uint32_t);
    status = XVarList_arg(args, int);
    nativeError = XVarList_arg(args, int32_t);
    ++g_sink.writeFinished;
    g_sink.lastWriteReq = reqId;
    g_sink.lastWriteStatus = status;
    g_sink.lastWriteNative = nativeError;
    if (g_sink.writesN < 32) {
        g_sink.writes[g_sink.writesN].m_req = reqId;
        g_sink.writes[g_sink.writesN].m_status = status;
        g_sink.writes[g_sink.writesN].m_native = nativeError;
        ++g_sink.writesN;
    }
    if (g_sink.inWriteCall) g_sink.writeRanInsideCall = 1;
    ++g_sink.seq;
}

/** @brief readFinished 槽。 */
static void chan_onReadFinished(XObject* receiver, XVarList* args)
{
    uint32_t reqId = 0;
    int status = 0;
    (void)receiver;
    if (!args) return;
    XVarList_start(args);
    reqId = XVarList_arg(args, uint32_t);
    status = XVarList_arg(args, int);
    ++g_sink.readFinished;
    g_sink.lastReadReq = reqId;
    g_sink.lastReadStatus = status;
    if (g_sink.inReadCall) g_sink.readRanInsideCall = 1;
    g_sink.readFinishedSeq = ++g_sink.seq;
}

/** @brief 在写落定记录里找某请求号的最后一条状态；没找到返回 -1。 */
static int findWriteStatus(uint32_t reqId)
{
    int i;
    int found = -1;
    for (i = 0; i < g_sink.writesN; ++i) {
        if (g_sink.writes[i].m_req == reqId) found = g_sink.writes[i].m_status;
    }
    return found;
}

/** @brief 把四个信号都连到汇聚槽（GUIDE 同款：Direct + RawReceiver）。 */
static void sinkConnect(XIoDataGroup* group)
{
    XObject* o = (XObject*)group;
    XObject_connect(o, XSignal(XIoDataGroup_blockUpdated_signal), o,
                    chan_onBlockUpdated,
                    XConnectionType_Direct | XConnectionType_RawReceiver);
    XObject_connect(o, XSignal(XIoDataGroup_qualityChanged_signal), o,
                    chan_onQualityChanged,
                    XConnectionType_Direct | XConnectionType_RawReceiver);
    XObject_connect(o, XSignal(XIoDataGroup_writeFinished_signal), o,
                    chan_onWriteFinished,
                    XConnectionType_Direct | XConnectionType_RawReceiver);
    XObject_connect(o, XSignal(XIoDataGroup_readFinished_signal), o,
                    chan_onReadFinished,
                    XConnectionType_Direct | XConnectionType_RawReceiver);
}

/* ==================== 夹具（组 + 内存链路成对起落） ==================== */

/**
 * @brief 起一套夹具：建组 + 建内存链路 + 挂接 + 连信号。
 * @param outGroup 输出通道组。
 * @param outLink 输出内存链路。
 * @return 无。用例结束必须 fixEnd。
 */
static void fixBegin(XIoDataGroup** outGroup, XMemoryLink** outLink)
{
    *outGroup = XIoDataGroup_create();
    *outLink = XMemoryLink_create();
    resetSink();
    if (*outGroup && *outLink) {
        (void)XIoDataGroup_setLink(*outGroup, (XIoLink*)*outLink);
        sinkConnect(*outGroup);
    }
}

/**
 * @brief 收一套夹具：停组、解链、析构（链路是借用，先解后删）。
 * @param group 通道组；可为 NULL。
 * @param link 内存链路；可为 NULL。
 * @return 无。
 */
static void fixEnd(XIoDataGroup* group, XMemoryLink* link)
{
    if (group) {
        XIoDataGroup_stop(group);
        (void)XIoDataGroup_setLink(group, NULL);
        XClassDelete((XClass*)group);
    }
    if (link) {
        XClassDelete((XClass*)link);
    }
}

/* ==================== 编解码辅助（向量断言的省样板封装） ==================== */

/**
 * @brief 解码一段字节并按 int32 取出（数值类型互转取出）。
 * @param desc 数据描述。
 * @param data 块数据。
 * @param len 可读字节数。
 * @param out 输出值；失败时不动。
 * @return 解码成功 true。
 */
static bool decInt(const XIoDataDesc* desc, const uint8_t* data, uint32_t len,
                   int32_t* out)
{
    XVariant v;
    bool ok;
    XVariant_init(&v, NULL, 0, XVariantType_NULL);
    ok = XIoCodec_decode(desc, data, len, &v);
    if (ok) *out = XVariant_toInt32(&v);
    XClassDeinit((XClass*)&v);
    return ok;
}

/**
 * @brief 解码一段字节并按 double 取出。
 * @param desc 数据描述。
 * @param data 块数据。
 * @param len 可读字节数。
 * @param out 输出值；失败时不动。
 * @return 解码成功 true。
 */
static bool decDouble(const XIoDataDesc* desc, const uint8_t* data, uint32_t len,
                      double* out)
{
    XVariant v;
    bool ok;
    XVariant_init(&v, NULL, 0, XVariantType_NULL);
    ok = XIoCodec_decode(desc, data, len, &v);
    if (ok) *out = XVariant_toDouble(&v);
    XClassDeinit((XClass*)&v);
    return ok;
}

/**
 * @brief 解码一段字节并按 bool 取出。
 * @param desc 数据描述。
 * @param data 块数据。
 * @param len 可读字节数。
 * @param out 输出值；失败时不动。
 * @return 解码成功 true。
 */
static bool decBool(const XIoDataDesc* desc, const uint8_t* data, uint32_t len,
                    bool* out)
{
    XVariant v;
    bool ok;
    XVariant_init(&v, NULL, 0, XVariantType_NULL);
    ok = XIoCodec_decode(desc, data, len, &v);
    if (ok) *out = XVariant_toBool(&v);
    XClassDeinit((XClass*)&v);
    return ok;
}

/**
 * @brief 把一个 double 工程值按描述编码成字节。
 * @param desc 数据描述。
 * @param value 工程值。
 * @param out 输出缓冲。
 * @param cap 缓冲容量。
 * @param outLen 输出字节数；可为 NULL。
 * @return 编码成功 true。
 */
static bool encDouble(const XIoDataDesc* desc, double value, uint8_t* out,
                      uint32_t cap, uint32_t* outLen)
{
    XVariant v;
    bool ok;
    XVariant_init(&v, NULL, 0, XVariantType_NULL);
    XVariant_setValue_double(&v, value);
    ok = XIoCodec_encode(desc, &v, out, cap, outLen);
    XClassDeinit((XClass*)&v);
    return ok;
}

/* ==================== 编解码向量用的静态描述（宏初始化，契约同款） ==================== */

static const XIoDataDesc kDscU8      = XIO_DESC(XIoFormat_U8);
static const XIoDataDesc kDscS8      = XIO_DESC(XIoFormat_S8);
static const XIoDataDesc kDscU16     = XIO_DESC(XIoFormat_U16);
static const XIoDataDesc kDscS16     = XIO_DESC(XIoFormat_S16);
static const XIoDataDesc kDscU32     = XIO_DESC(XIoFormat_U32);
static const XIoDataDesc kDscS32     = XIO_DESC(XIoFormat_S32);
static const XIoDataDesc kDscF32     = XIO_DESC(XIoFormat_F32);
static const XIoDataDesc kDscF64     = XIO_DESC(XIoFormat_F64);
static const XIoDataDesc kDscBit3    = XIO_BIT(3);
static const XIoDataDesc kDscBit7    = XIO_BIT(7);
static const XIoDataDesc kDscBits6_4  = XIO_BITS(6, 4);
static const XIoDataDesc kDscBits0_8  = XIO_BITS(0, 8);
static const XIoDataDesc kDscBits16_8 = XIO_BITS(16, 8);
static const XIoDataDesc kDscBits4_12 = XIO_BITS(4, 12);
static const XIoDataDesc kDscBits0_32 = XIO_BITS(0, 32);
static const XIoDataDesc kDscBits31_1 = XIO_BITS(31, 1);
static const XIoDataDesc kDscBits2_3  = XIO_BITS(2, 3);
static const XIoDataDesc kDscBits20_12 = XIO_BITS(20, 12);
static const XIoDataDesc kDscDiv10S16 = XIO_DESC_NUMDEN(XIoFormat_S16, 1, 10, 0);
static const XIoDataDesc kDscDiv10U16 = XIO_DESC_NUMDEN(XIoFormat_U16, 1, 10, 0);
static const XIoDataDesc kDscDiv1000U16 = XIO_DESC_NUMDEN(XIoFormat_U16, 1, 1000, 0);
/* 带偏移的标度：NumDen 与 FactorOffset 在描述里共享一对 double 存储
 * （2026-12-11 紧凑布局）⇒ NumDen 不再带偏移，带偏移的用例改用
 * FactorOffset 表达（factor=1.0 + offset=100 与旧断言数值等价）。 */
static const XIoDataDesc kDscOff100 = XIO_DESC_FACTOR(XIoFormat_S16, 1.0, 100.0);
static const XIoDataDesc kDscNum100   = XIO_DESC_NUMDEN(XIoFormat_U16, 100, 10000, 0);
static const XIoDataDesc kDscF01      = XIO_DESC_FACTOR(XIoFormat_U16, 0.1, 0.0);
static const XIoDataDesc kDscF05Off15 = XIO_DESC_FACTOR(XIoFormat_S16, 0.5, -1.5);
static const XIoDataDesc kDscF32x2    = XIO_DESC_FACTOR(XIoFormat_F32, 2.0, 1.0);
static const XIoDataDesc kDscF01Off3  = XIO_DESC_FACTOR(XIoFormat_U16, 0.1, -3.0);
static const XIoDataDesc kDscU16CDAB  = XIO_DESC_ORDER(XIoFormat_U16, XIoByteOrder_CDAB);
static const XIoDataDesc kDscU16BADC  = XIO_DESC_ORDER(XIoFormat_U16, XIoByteOrder_BADC);
static const XIoDataDesc kDscU16DCBA  = XIO_DESC_ORDER(XIoFormat_U16, XIoByteOrder_DCBA);
static const XIoDataDesc kDscS16DCBA  = XIO_DESC_ORDER(XIoFormat_S16, XIoByteOrder_DCBA);
static const XIoDataDesc kDscU32CDAB  = XIO_DESC_ORDER(XIoFormat_U32, XIoByteOrder_CDAB);
static const XIoDataDesc kDscU32BADC  = XIO_DESC_ORDER(XIoFormat_U32, XIoByteOrder_BADC);
static const XIoDataDesc kDscU32DCBA  = XIO_DESC_ORDER(XIoFormat_U32, XIoByteOrder_DCBA);
static const XIoDataDesc kDscF32CDAB  = XIO_DESC_ORDER(XIoFormat_F32, XIoByteOrder_CDAB);
static const XIoDataDesc kDscF32BADC  = XIO_DESC_ORDER(XIoFormat_F32, XIoByteOrder_BADC);
static const XIoDataDesc kDscF32DCBA  = XIO_DESC_ORDER(XIoFormat_F32, XIoByteOrder_DCBA);
static const XIoDataDesc kDscF64DCBA  = XIO_DESC_ORDER(XIoFormat_F64, XIoByteOrder_DCBA);

/* ==================== ① 编解码：字节序已知向量 / 标度 / 位域 / 互逆 ==================== */

static void test_codec_byteCount(void)
{
    printf("-- ①a XIoCodec_byteCount --\n");
    check(XIoCodec_byteCount(NULL) == 0, "byteCount(NULL) = 0");
    check(XIoCodec_byteCount(&kDscU8) == 1, "byteCount(U8) = 1");
    check(XIoCodec_byteCount(&kDscS8) == 1, "byteCount(S8) = 1");
    check(XIoCodec_byteCount(&kDscBit3) == 1, "byteCount(Bit) = 1（宿主字节）");
    check(XIoCodec_byteCount(&kDscU16) == 2, "byteCount(U16) = 2");
    check(XIoCodec_byteCount(&kDscS16) == 2, "byteCount(S16) = 2");
    check(XIoCodec_byteCount(&kDscU32) == 4, "byteCount(U32) = 4");
    check(XIoCodec_byteCount(&kDscF32) == 4, "byteCount(F32) = 4");
    check(XIoCodec_byteCount(&kDscF64) == 8, "byteCount(F64) = 8");
    check(XIoCodec_byteCount(&kDscBits2_3) == 1, "byteCount(Bits(2,3)) = 1（位 2..4 在首字节）");
    check(XIoCodec_byteCount(&kDscBits6_4) == 2, "byteCount(Bits(6,4)) = 2（位 6..9 跨字节）");
    check(XIoCodec_byteCount(&kDscBits20_12) == 4, "byteCount(Bits(20,12)) = 4（位 20..31）");
    check(XIoCodec_byteCount(&kDscBits31_1) == 4, "byteCount(Bits(31,1)) = 4");
    {
        XIoDataDesc d = XIO_DESC(XIoFormat_None);
        check(XIoCodec_byteCount(&d) == 0, "byteCount(非法描述) = 0");
    }
}

static void test_codec_descValid_ok(void)
{
    printf("-- ①b XIoCodec_descValid 合法面 --\n");
    check(XIoCodec_descValid(&kDscU16), "U16 网络序合法");
    check(XIoCodec_descValid(&kDscS8), "S8 合法");
    check(XIoCodec_descValid(&kDscU32), "U32 合法");
    check(XIoCodec_descValid(&kDscF32), "F32 ABCD 合法");
    {
        XIoDataDesc d = XIO_DESC_ORDER(XIoFormat_F32, XIoByteOrder_CDAB);
        check(XIoCodec_descValid(&d), "F32 CDAB 合法（字交换）");
    }
    check(XIoCodec_descValid(&kDscF64DCBA), "F64 DCBA 合法");
    check(XIoCodec_descValid(&kDscBit3), "Bit(3) 合法");
    check(XIoCodec_descValid(&kDscBit7), "Bit(7) 合法（位偏移上限）");
    check(XIoCodec_descValid(&kDscBits0_32), "Bits(0,32) 合法（整 32 位）");
    check(XIoCodec_descValid(&kDscBits31_1), "Bits(31,1) 合法（最高位）");
    {
        XIoDataDesc d = XIO_DESC_NUMDEN(XIoFormat_S16, 1, 10, 0);
        check(XIoCodec_descValid(&d), "NumDen 标度合法");
    }
    {
        XIoDataDesc d = XIO_DESC_FACTOR(XIoFormat_F32, 0.5, -100.0);
        check(XIoCodec_descValid(&d), "FactorOffset 标度（带负偏移）合法");
    }
    check(XIoCodec_descValid(&kDscBits6_4), "Bits(6,4) 合法（跨字节位域）");
}

static void test_codec_descValid_bad(void)
{
    printf("-- ①c XIoCodec_descValid 非法面（逐条情形） --\n");
    check(!XIoCodec_descValid(NULL), "descValid(NULL) 非法");
    {
        XIoDataDesc d = XIO_DESC(XIoFormat_None);
        check(!XIoCodec_descValid(&d), "格式 None 非法");
    }
    {
        XIoDataDesc d = XIO_BITS(0, 0);
        check(!XIoCodec_descValid(&d), "Bits 位长 0 非法");
    }
    {
        XIoDataDesc d = XIO_BITS(0, 33);
        check(!XIoCodec_descValid(&d), "Bits 位长 33 非法（大于 32）");
    }
    {
        XIoDataDesc d = XIO_BITS(28, 8);
        check(!XIoCodec_descValid(&d), "Bits(28,8) 非法（位域越过宿主 32 位）");
    }
    {
        XIoDataDesc d = XIO_DESC(XIoFormat_U16);
        d.m_bitLength = 4;
        check(!XIoCodec_descValid(&d), "非 Bits 格式带位长非法");
    }
    {
        XIoDataDesc d = XIO_BIT(8);
        check(!XIoCodec_descValid(&d), "Bit 位偏移 8 非法（上限 7）");
    }
    {
        XIoDataDesc d = XIO_DESC_ORDER(XIoFormat_F64, XIoByteOrder_CDAB);
        check(!XIoCodec_descValid(&d), "F64 用 CDAB 非法（8 字节只许 ABCD/DCBA）");
    }
    {
        XIoDataDesc d = XIO_DESC_ORDER(XIoFormat_F64, XIoByteOrder_BADC);
        check(!XIoCodec_descValid(&d), "F64 用 BADC 非法");
    }
    {
        XIoDataDesc d = XIO_DESC_FACTOR(XIoFormat_U16, 0.5, 0.0);
        d.m_scale.m_fo.m_factor = 0.0;
        check(!XIoCodec_descValid(&d), "FactorOffset 系数为 0 非法");
    }
    {
        XIoDataDesc d = XIO_DESC_NUMDEN(XIoFormat_U16, 1, 10, 0);
        d.m_scale.m_nd.m_num = 0.0;
        check(!XIoCodec_descValid(&d), "NumDen 分子为 0 非法");
    }
    {
        XIoDataDesc d = XIO_DESC_NUMDEN(XIoFormat_U16, 1, 10, 0);
        d.m_scale.m_nd.m_den = 0.0;
        check(!XIoCodec_descValid(&d), "NumDen 分母为 0 非法");
    }
    {
        XIoDataDesc d = XIO_BIT(3);
        d.m_scaleKind = XIoScale_FactorOffset;
        d.m_scale.m_fo.m_factor = 2.0;
        check(!XIoCodec_descValid(&d), "Bit 带标度非法");
    }
    {
        XIoDataDesc d = XIO_DESC(XIoFormat_U16);
        d.m_reserved = 1u;
        check(!XIoCodec_descValid(&d), "保留位非 0 非法");
    }
    {
        XIoDataDesc d = XIO_BITS(6, 4);
        d.m_scaleKind = XIoScale_FactorOffset;
        d.m_scale.m_fo.m_factor = 2.0;
        check(!XIoCodec_descValid(&d), "Bits 带小数标度非法（位域解码为整数）");
    }
}

static void test_codec_decode_1byte(void)
{
    int32_t v = 0;
    printf("-- ①d 解码：1 字节格式（字节序忽略，4 种序同值） --\n");
    check(decInt(&kDscU8, (const uint8_t*)"\xA5", 1, &v) && v == 165,
          "U8 0xA5 -> 165");
    {
        XIoDataDesc d = kDscU8;
        d.m_order = XIoByteOrder_DCBA;
        check(decInt(&d, (const uint8_t*)"\xA5", 1, &v) && v == 165,
              "U8 1 字节格式忽略字节序（DCBA 同值 165）");
    }
    check(decInt(&kDscS8, (const uint8_t*)"\x80", 1, &v) && v == -128,
          "S8 0x80 -> -128（补码下界）");
    check(decInt(&kDscS8, (const uint8_t*)"\x7F", 1, &v) && v == 127,
          "S8 0x7F -> 127");
    check(decInt(&kDscS8, (const uint8_t*)"\xFF", 1, &v) && v == -1,
          "S8 0xFF -> -1");
}

static void test_codec_decode_2byte(void)
{
    int32_t v = 0;
    /* 手算：字节 {0x12,0x34}。2 字节格式 ABCD/CDAB = 高字节在前 -> 0x1234；
       BADC/DCBA = 低字节在前 -> 0x3412 = 13330。 */
    printf("-- ①e 解码：2 字节格式 x 4 字节序 --\n");
    check(decInt(&kDscU16, (const uint8_t*)"\x12\x34", 2, &v) && v == 0x1234,
          "U16 {12 34} ABCD -> 0x1234");
    check(decInt(&kDscU16CDAB, (const uint8_t*)"\x12\x34", 2, &v) && v == 0x1234,
          "U16 {12 34} CDAB -> 0x1234（高字节在前）");
    check(decInt(&kDscU16BADC, (const uint8_t*)"\x12\x34", 2, &v) && v == 0x3412,
          "U16 {12 34} BADC -> 0x3412=13330（低字节在前）");
    check(decInt(&kDscU16DCBA, (const uint8_t*)"\x12\x34", 2, &v) && v == 0x3412,
          "U16 {12 34} DCBA -> 0x3412（低字节在前）");
    /* 手算：{0xFF,0xF6}。高字节在前 -> 0xFFF6 = -10；低字节在前 -> 0xF6FF = -2305。 */
    check(decInt(&kDscS16, (const uint8_t*)"\xFF\xF6", 2, &v) && v == -10,
          "S16 {FF F6} ABCD -> -10");
    check(decInt(&kDscS16DCBA, (const uint8_t*)"\xFF\xF6", 2, &v) && v == -2305,
          "按 DCBA 摆放的 S16 {FF F6} -> 0xF6FF = -2305");
    check(decInt(&kDscS16, (const uint8_t*)"\x80\x00", 2, &v) && v == -32768,
          "S16 0x8000 -> -32768（补码下界）");
    check(decInt(&kDscS16, (const uint8_t*)"\x7F\xFF", 2, &v) && v == 32767,
          "S16 0x7FFF -> 32767");
}

static void test_codec_decode_4byte(void)
{
    int32_t v = 0;
    double d = 0.0;
    /* 手算：目标值 0x12345678。ABCD={12 34 56 78}；CDAB（低字在前、字内大端）
       ={56 78 12 34}；BADC（高字在前、字内小端）={34 12 78 56}；DCBA={78 56 34 12}。 */
    printf("-- ①f 解码：4 字节格式 x 4 字节序 --\n");
    check(decInt(&kDscU32, (const uint8_t*)"\x12\x34\x56\x78", 4, &v) && v == 0x12345678,
          "U32 ABCD {12 34 56 78} -> 0x12345678");
    check(decInt(&kDscU32CDAB, (const uint8_t*)"\x56\x78\x12\x34", 4, &v) && v == 0x12345678,
          "U32 CDAB {56 78 12 34} -> 0x12345678");
    check(decInt(&kDscU32BADC, (const uint8_t*)"\x34\x12\x78\x56", 4, &v) && v == 0x12345678,
          "U32 BADC {34 12 78 56} -> 0x12345678");
    check(decInt(&kDscU32DCBA, (const uint8_t*)"\x78\x56\x34\x12", 4, &v) && v == 0x12345678,
          "U32 DCBA {78 56 34 12} -> 0x12345678");
    /* 手算：1.0f = 0x3F800000。ABCD={3F 80 00 00}、CDAB={00 00 3F 80}、
       BADC={80 3F 00 00}、DCBA={00 00 80 3F}。 */
    check(decDouble(&kDscF32, (const uint8_t*)"\x3F\x80\x00\x00", 4, &d) && dblNear(d, 1.0),
          "F32 ABCD {3F 80 00 00} -> 1.0");
    check(decDouble(&kDscF32CDAB, (const uint8_t*)"\x00\x00\x3F\x80", 4, &d) && dblNear(d, 1.0),
          "F32 CDAB {00 00 3F 80} -> 1.0");
    check(decDouble(&kDscF32BADC, (const uint8_t*)"\x80\x3F\x00\x00", 4, &d) && dblNear(d, 1.0),
          "F32 BADC {80 3F 00 00} -> 1.0");
    check(decDouble(&kDscF32DCBA, (const uint8_t*)"\x00\x00\x80\x3F", 4, &d) && dblNear(d, 1.0),
          "F32 DCBA {00 00 80 3F} -> 1.0");
    check(decInt(&kDscS32, (const uint8_t*)"\xFF\xFF\xFF\xF6", 4, &v) && v == -10,
          "S32 0xFFFFFFF6 -> -10");
}

static void test_codec_decode_8byte(void)
{
    double d = 0.0;
    /* 手算：1.0 = 0x3FF0000000000000。ABCD={3F F0 00...}；DCBA 逐字节倒排；
       -7.25 = 0xC01D000000000000。 */
    printf("-- ①g 解码：8 字节浮点（ABCD/DCBA 两种） --\n");
    check(decDouble(&kDscF64, (const uint8_t*)"\x3F\xF0\x00\x00\x00\x00\x00\x00", 8, &d)
              && dblNear(d, 1.0),
          "F64 ABCD -> 1.0");
    check(decDouble(&kDscF64DCBA, (const uint8_t*)"\x00\x00\x00\x00\x00\x00\xF0\x3F", 8, &d)
              && dblNear(d, 1.0),
          "F64 DCBA -> 1.0");
    check(decDouble(&kDscF64, (const uint8_t*)"\xC0\x1D\x00\x00\x00\x00\x00\x00", 8, &d)
              && dblNear(d, -7.25),
          "F64 ABCD {C0 1D ...} -> -7.25");
}

static void test_codec_decode_bit_bits(void)
{
    bool b = false;
    int32_t v = 0;
    printf("-- ①h 解码：位与位域（含跨字节边界） --\n");
    check(decBool(&kDscBit3, (const uint8_t*)"\x08", 1, &b) && b,
          "Bit(3) 0x08 -> true（0x08 = 1<<3）");
    check(decBool(&kDscBit3, (const uint8_t*)"\x04", 1, &b) && !b,
          "Bit(3) 0x04 -> false（该位为 0）");
    check(decBool(&kDscBit7, (const uint8_t*)"\xFF", 1, &b) && b,
          "Bit(7) 0xFF -> true");
    check(decBool(&kDscBit3, (const uint8_t*)"\x80", 1, &b) && !b,
          "Bit(3) 0x80 -> false（只有 bit7）");
    /* 手算：位域宿主整数按 ABCD（高字节在前）拼：{01 02} -> 0x0102 = 258 =
       0b0000_0001_0000_0010。Bits(6,4) 取位 6..9：(258>>6)&0xF = 0b0100 = 4。 */
    check(decInt(&kDscBits6_4, (const uint8_t*)"\x01\x02", 2, &v) && v == 4,
          "Bits(6,4) {01 02} -> 4（位 8 = 1 落在域内第 2 位）");
    /* 手算：(258>>4)&0xFFF = 0x010 = 16。 */
    check(decInt(&kDscBits4_12, (const uint8_t*)"\x01\x02", 2, &v) && v == 16,
          "Bits(4,12) {01 02} -> 16（跨字节边界前）");
    check(decInt(&kDscBits0_8, (const uint8_t*)"\xA5\x5A", 2, &v) && v == 0xA5,
          "Bits(0,8) {A5 ..} -> 165（域即首字节）");
    /* 手算：{12 34 56 78} 按 ABCD 拼成宿主 0x12345678；位 16..23 是从低位数
     * 起的第 3 个字节 = 0x34（0x56 在位 8..15——帧的第 3 字节是宿主的位 8..15，
     * 那是 Bits(8,8) 的域；契约口径「先拼宿主整数、再按 LSB 取位域」）。 */
    check(decInt(&kDscBits16_8, (const uint8_t*)"\x12\x34\x56\x78", 4, &v) && v == 0x34,
          "Bits(16,8) {12 34 56 78} -> 0x34（宿主 0x12345678 的位 16..23）");
    check(decInt(&kDscBits0_32, (const uint8_t*)"\xFF\xFF\xFF\xFF", 4, &v) && v == -1,
          "Bits(0,32) 全 1 -> 0xFFFFFFFF（经 int32 取出为 -1）");
}

static void test_codec_scale_numden(void)
{
    int32_t v = 0;
    printf("-- ①i 标度：NumDen（整数、向零取整、偏移、负数） --\n");
    /* 公式：工程值 = raw * num / den + offset（整数运算、向零取整）。 */
    check(decInt(&kDscDiv10S16, (const uint8_t*)"\x09\xC4", 2, &v) && v == 250,
          "NumDen(1/10)：2500 -> 250");
    check(decInt(&kDscDiv10S16, (const uint8_t*)"\xFF\xF1", 2, &v) && v == -1,
          "NumDen(1/10)：-15 -> -1（向零取整，不是向下取整）");
    check(decInt(&kDscDiv10U16, (const uint8_t*)"\x00\x45", 2, &v) && v == 6,
          "NumDen(1/10)：69 -> 6（整数截断）");
    check(decInt(&kDscOff100, (const uint8_t*)"\x00\x05", 2, &v) && v == 105,
          "NumDen 带偏移：5 + 100 -> 105");
    check(decInt(&kDscOff100, (const uint8_t*)"\xFF\xFD", 2, &v) && v == 97,
          "NumDen 负数带偏移：-3 + 100 -> 97");
    check(decInt(&kDscDiv10S16, (const uint8_t*)"\xF8\x30", 2, &v) && v == -200,
          "NumDen(1/10)：-2000 -> -200（负数标度）");
    check(decInt(&kDscNum100, (const uint8_t*)"\x1A\xF4", 2, &v) && v == 69,
          "NumDen(100/10000)：6900 -> 69（num 不为 1）");
    check(decInt(&kDscDiv1000U16, (const uint8_t*)"\x04\xD2", 2, &v) && v == 1,
          "NumDen(1/1000)：1234 -> 1（正数向零取整）");
}

static void test_codec_scale_factor(void)
{
    double d = 0.0;
    printf("-- ①j 标度：FactorOffset（小数、负数、偏移） --\n");
    /* 公式：工程值 = raw * factor + offset（double）。 */
    check(decDouble(&kDscF01, (const uint8_t*)"\x00\x64", 2, &d) && dblNear(d, 10.0),
          "Factor(0.1)：100 -> 10.0");
    check(decDouble(&kDscF05Off15, (const uint8_t*)"\xFF\xEC", 2, &d) && dblNear(d, -11.5),
          "Factor(0.5,-1.5)：-20 -> -11.5（负数 + 负偏移）");
    check(decDouble(&kDscF32x2, (const uint8_t*)"\x40\x20\x00\x00", 4, &d) && dblNear(d, 6.0),
          "Factor(2,+1)：2.5 -> 6.0（浮点原生值也过标度）");
    check(decDouble(&kDscF01Off3, (const uint8_t*)"\x00\x00", 2, &d) && dblNear(d, -3.0),
          "Factor(0.1,-3)：0 -> -3.0");
}

static void test_codec_encode_basic(void)
{
    uint8_t out[8];
    uint32_t len = 0;
    printf("-- ①k 编码：基础向量与范围截断 --\n");
    check(encDouble(&kDscU16, 4660.0, out, 8, &len) && len == 2 &&
          out[0] == 0x12 && out[1] == 0x34,
          "编码 U16 4660 -> {12 34}（ABCD 高字节在前，len=2）");
    check(encDouble(&kDscS16, -1.0, out, 8, &len) &&
          out[0] == 0xFF && out[1] == 0xFF,
          "编码 S16 -1 -> {FF FF}");
    check(encDouble(&kDscS16, -2000.0, out, 8, &len) &&
          out[0] == 0xF8 && out[1] == 0x30,
          "编码 S16 -2000 -> {F8 30}（负数补码）");
    check(encDouble(&kDscU16, -1.0, out, 8, &len) &&
          out[0] == 0x00 && out[1] == 0x00,
          "编码无符号格式：-1 钳 0 -> {00 00}");
    check(encDouble(&kDscU16, 70000.0, out, 8, &len) &&
          out[0] == 0xFF && out[1] == 0xFF,
          "编码无符号格式：70000 钳 65535 -> {FF FF}");
    check(encDouble(&kDscU16, 30000.0, out, 8, &len) &&
          out[0] == 0x75 && out[1] == 0x30,
          "编码无符号格式：30000 原样 -> {75 30}");
    check(encDouble(&kDscS16, 40000.0, out, 8, &len) &&
          out[0] == 0x7F && out[1] == 0xFF,
          "编码 S16：40000 钳 32767 -> {7F FF}");
    check(encDouble(&kDscS16, -40000.0, out, 8, &len) &&
          out[0] == 0x80 && out[1] == 0x00,
          "编码 S16：-40000 钳 -32768 -> {80 00}");
    check(encDouble(&kDscS8, -200.0, out, 8, &len) && out[0] == 0x80,
          "编码 S8：-200 钳 -128 -> 0x80");
    check(encDouble(&kDscU8, 300.0, out, 8, &len) && out[0] == 0xFF,
          "编码 U8：300 钳 255 -> 0xFF");
    /* 四舍五入：25.4 / 0.1 = 254（double 下为 253.99...，四舍五入仍 254 = 0xFE）。 */
    check(encDouble(&kDscF01, 25.4, out, 8, &len) &&
          out[0] == 0x00 && out[1] == 0xFE,
          "编码 Factor(0.1)：25.4 四舍五入回 raw 254 -> {00 FE}");
    check(encDouble(&kDscBit3, 0.7, out, 8, &len) && len == 1 && out[0] == 0x08,
          "编码 Bit：0.7 视为真 -> 字节 0x08");
    check(encDouble(&kDscBit3, 0.0, out, 8, &len) && out[0] == 0x00,
          "编码 Bit：0 视为假 -> 字节 0x00");
}

static void test_codec_encode_bits_order(void)
{
    uint8_t out[8];
    uint32_t len = 0;
    printf("-- ①l 编码：位域整宿主写出与字节序回写 --\n");
    /* Bits 编码 = 整个宿主整数、域外位 0：值 4 放位 6..9 -> 宿主 4<<6 = 0x0100。 */
    check(encDouble(&kDscBits6_4, 4.0, out, 8, &len) && len == 2 &&
          out[0] == 0x01 && out[1] == 0x00,
          "编码 Bits(6,4)=4 -> 宿主 {01 00}（域外位 0，高字节在前）");
    check(encDouble(&kDscBits0_8, 165.0, out, 8, &len) && len == 1 && out[0] == 0xA5,
          "编码 Bits(0,8)=165 -> {A5}");
    check(encDouble(&kDscU32CDAB, 0x12345678, out, 8, &len) && len == 4 &&
          out[0] == 0x56 && out[1] == 0x78 && out[2] == 0x12 && out[3] == 0x34,
          "编码 U32 CDAB 0x12345678 -> {56 78 12 34}");
    check(encDouble(&kDscF32DCBA, 1.0, out, 8, &len) && len == 4 &&
          out[0] == 0x00 && out[1] == 0x00 && out[2] == 0x80 && out[3] == 0x3F,
          "编码 F32 DCBA 1.0 -> {00 00 80 3F}");
    check(encDouble(&kDscF64, -7.25, out, 8, &len) && len == 8 && out[0] == 0xC0 &&
          out[1] == 0x1D,
          "编码 F64 -7.25 -> {C0 1D ...}（ABCD）");
}

static void test_codec_roundtrip(void)
{
    uint8_t out[8];
    uint32_t len = 0;
    int32_t v = 0;
    double d = 0.0;
    bool b = false;
    printf("-- ①m 编解码互逆 --\n");
    check(encDouble(&kDscU16, 4660.0, out, 8, &len) &&
          decInt(&kDscU16, out, len, &v) && v == 4660,
          "互逆 U16：4660 -> 字节 -> 4660");
    check(encDouble(&kDscS16, -1234.0, out, 8, &len) &&
          decInt(&kDscS16, out, len, &v) && v == -1234,
          "互逆 S16：-1234 -> 字节 -> -1234");
    check(encDouble(&kDscS8, -99.0, out, 8, &len) &&
          decInt(&kDscS8, out, len, &v) && v == -99,
          "互逆 S8：-99 -> 字节 -> -99");
    check(encDouble(&kDscF32, 2.5, out, 8, &len) &&
          decDouble(&kDscF32, out, len, &d) && dblNear(d, 2.5),
          "互逆 F32：2.5 -> 字节 -> 2.5");
    check(encDouble(&kDscF64, -7.25, out, 8, &len) &&
          decDouble(&kDscF64, out, len, &d) && dblNear(d, -7.25),
          "互逆 F64：-7.25 -> 字节 -> -7.25");
    check(encDouble(&kDscF32DCBA, 1.0, out, 8, &len) &&
          decDouble(&kDscF32DCBA, out, len, &d) && dblNear(d, 1.0),
          "互逆 F32 DCBA：1.0 -> 字节 -> 1.0");
    /* 整数标度取整值才能无损往返：-12 -> raw -120 -> -12。 */
    check(encDouble(&kDscDiv10S16, -12.0, out, 8, &len) &&
          decInt(&kDscDiv10S16, out, len, &v) && v == -12,
          "互逆 NumDen(1/10)：-12 -> raw -120 -> -12");
    check(encDouble(&kDscBit3, 1.0, out, 8, &len) &&
          decBool(&kDscBit3, out, len, &b) && b,
          "互逆 Bit：true -> 字节 0x08 -> true");
    /* 字节级互逆：decode 出的值 encode 回去得到同样的字节。 */
    check(decInt(&kDscU16, (const uint8_t*)"\x12\x34", 2, &v) && v == 4660 &&
          encDouble(&kDscU16, 4660.0, out, 8, &len) && len == 2 &&
          out[0] == 0x12 && out[1] == 0x34,
          "字节级互逆 U16：{12 34} -> 4660 -> {12 34}");
}

static void test_codec_fail_no_touch(void)
{
    uint8_t out[8];
    uint32_t len = 0;
    int32_t v = 0;
    double d = 0.0;
    printf("-- ①n 失败不改输出 --\n");
    /* decode 失败时契约明确「不动 out」：先放哨兵值再验。 */
    v = 7777;
    check(!decInt(&kDscU16, (const uint8_t*)"\x12", 1, &v) && v == 7777,
          "decode 字节不足（1<2）返回 false 且不改 out");
    d = -55.5;
    check(!decDouble(&kDscU16, (const uint8_t*)"\x12", 1, &d) && dblNear(d, -55.5),
          "decode 失败不改 double out");
    v = 8888;
    check(!decInt(&kDscBits16_8, (const uint8_t*)"\x01\x02\x03", 3, &v) && v == 8888,
          "decode 位域字节不足（3<4）返回 false 且不改 out");
    v = 9999;
    check(!decInt(&kDscU16, NULL, 2, &v) && v == 9999,
          "decode data=NULL 返回 false 且不改 out");
    v = 1111;
    check(!decInt(NULL, (const uint8_t*)"\x12\x34", 2, &v) && v == 1111,
          "decode desc=NULL 返回 false 且不改 out");
    {
        XIoDataDesc bad = XIO_DESC(XIoFormat_None);
        v = 2222;
        check(!decInt(&bad, (const uint8_t*)"\x12\x34", 2, &v) && v == 2222,
              "decode 描述非法（None）返回 false 且不改 out");
    }
    /* encode 失败：cap 不足 / 值非法 / 描述非法。 */
    memset(out, 0x5A, sizeof(out));
    check(!encDouble(&kDscU16, 4660.0, out, 1, &len),
          "encode cap 不足（1<2）返回 false");
    check(out[0] == 0x5A && out[1] == 0x5A && out[2] == 0x5A,
          "encode cap 不足不写输出缓冲");
    {
        XVariant vNull;
        XVariant_init(&vNull, NULL, 0, XVariantType_NULL);
        memset(out, 0x5A, sizeof(out));
        check(!XIoCodec_encode(&kDscU16, NULL, out, 8, &len),
              "encode value=NULL 返回 false");
        check(!XIoCodec_encode(&kDscU16, &vNull, out, 8, &len),
              "encode 空变体（NULL 型）返回 false");
        XClassDeinit((XClass*)&vNull);
    }
    {
        XIoDataDesc bad = XIO_DESC(XIoFormat_None);
        check(!encDouble(&bad, 1.0, out, 8, &len), "encode 描述非法返回 false");
    }
    check(XIoCodec_byteCount(&kDscU16) == 2, "失败后 byteCount 仍可用（纯函数无状态）");
}

static void test_codec_names(void)
{
    printf("-- ①o 诊断名 --\n");
    check(XIoStatus_name(XIoStatus_Ok) != NULL &&
          strcmp(XIoStatus_name(XIoStatus_Ok), "Unknown") != 0,
          "状态名 Ok 有名");
    check(strcmp(XIoStatus_name(99), "Unknown") == 0, "未知状态名 -> Unknown");
    check(XIoQuality_name(XIoQuality_Stale) != NULL &&
          strcmp(XIoQuality_name(XIoQuality_Stale), "Unknown") != 0,
          "质量名 Stale 有名");
    check(strcmp(XIoQuality_name(-1), "Unknown") == 0, "未知质量名 -> Unknown");
    check(XIoFormat_name(XIoFormat_U16) != NULL &&
          strcmp(XIoFormat_name(XIoFormat_U16), "Unknown") != 0,
          "格式名 U16 有名");
    check(strcmp(XIoFormat_name(200), "Unknown") == 0, "未知格式名 -> Unknown");
}

/* ==================== ② 点容器（XIoPoint 声明式自管实例） ==================== */

static void test_point_container(void)
{
    XIoPoint pt;
    XIoPoint* hp = NULL;
    static const XIoBlockSpec blk = { 0, "ptblk", 8, 0, 0, (const void*)1 };
    static const XIoPointSpec spec =
        { 7, 0, 2, XIoAccess_ReadWrite,
          XIO_DESC_NUMDEN(XIoFormat_S16, 1, 10, 0), "PT7" };

    printf("-- ② XIoPoint 纯数据容器（声明式） --\n");
    XIoPoint_init(&pt, &spec);
    check(XIoPoint_role(&pt) == 7, "点 role 取自声明");
    check(XIoPoint_blockId(&pt) == 0, "点所在块取自声明");
    check(XIoPoint_access(&pt) == XIoAccess_ReadWrite, "访问方向取自声明");
    check(XIoPoint_writable(&pt) && XIoPoint_readable(&pt), "ReadWrite 两向可操作");
    check(XIoPoint_offset(&pt) == 2, "块内偏移取自声明");
    check(XIoPoint_byteCount(&pt) == 2, "点字节数 = 描述宽度（S16 -> 2）");
    check(XIoPoint_tag(&pt) != NULL && strcmp(XIoPoint_tag(&pt), "PT7") == 0,
          "点 tag 取自声明");
    check(XIoPoint_desc(&pt) != NULL &&
          XIoPoint_desc(&pt)->m_format == (uint8_t)XIoFormat_S16 &&
          XIoPoint_desc(&pt)->m_scale.m_nd.m_num == 1.0 &&
          XIoPoint_desc(&pt)->m_scale.m_nd.m_den == 10.0,
          "数据描述被完整拷进点");
    check(!XIoPoint_hasValue(&pt), "新点无值");
    check(XIoPoint_value_const(&pt) == NULL, "无值时 value_const = NULL");
    check(!XIoPoint_valueIsNumeric(&pt),
          "无值时数值判定 false（不提供按类型取值）");
    check(XIoPoint_timestampMs(&pt) == 0, "无值时时间戳 = 0");

    /* 访问方向矩阵（声明什么就是什么）。 */
    {
        static const XIoPointSpec ro =
            { 1, 0, 0, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "RO" };
        static const XIoPointSpec wo =
            { 2, 0, 0, XIoAccess_Write, XIO_DESC(XIoFormat_U16), "WO" };
        static const XIoPointSpec na =
            { 3, 0, 0, XIoAccess_None, XIO_DESC(XIoFormat_U16), "NA" };
        XIoPoint p2;
        XIoPoint_init(&p2, &ro);
        check(XIoPoint_readable(&p2) && !XIoPoint_writable(&p2), "Read 只读不可写");
        XIoPoint_init(&p2, &wo);
        check(XIoPoint_writable(&p2) && !XIoPoint_readable(&p2), "Write 只写不可读");
        XIoPoint_init(&p2, &na);
        check(!XIoPoint_writable(&p2) && !XIoPoint_readable(&p2), "None 两向皆无");
        XClassDeinit((XClass*)&p2);
    }

    /* 堆创建 + 经基类句柄删除（旧 ③b 的精神：容器无虚槽、删除不崩）。 */
    hp = XIoPoint_create(&spec);
    check(hp != NULL && XIoPoint_role(hp) == 7, "堆创建点身份一致");
    if (hp) {
        XClassDelete((XClass*)hp);
        check(true, "基类句柄删除堆点不崩溃");
    }
    XClassDeinit((XClass*)&pt);
    check(true, "栈点 Deinit 后用例收口");
}

/* ==================== ③ 声明表与装配（XIoTable / XIoAssembly） ==================== */

/* 表 A：两块周期采集 + 一块按需；点覆盖 U16 / S16 标度 / 位。 */
static const XIoBlockSpec kTaBlocks[] = {
    { 0, "ai",  4, 100, 0, (const void*)1 },   /* 周期 100ms -> 门限 max(300,200)=300 */
    { 1, "di",  2, 10,  0, (const void*)2 },   /* 快块 -> 门限撞 200ms 下限 */
    { 2, "od",  4, 0,   0, (const void*)3 }    /* 按需块（周期 0） */
};
static const XIoPointSpec kTaPoints[] = {
    { 10, 0, 0, XIoAccess_Read,      XIO_DESC(XIoFormat_U16), "u16_0" },
    { 11, 0, 2, XIoAccess_Read,      XIO_DESC_NUMDEN(XIoFormat_S16, 1, 10, 0), "s16_div10" },
    { 12, 1, 0, XIoAccess_Read,      XIO_BIT(0), "di0" },
    { 13, 1, 0, XIoAccess_Read,      XIO_BIT(3), "di3" },
    { 20, 2, 0, XIoAccess_ReadWrite, XIO_DESC(XIoFormat_U16), "rw0" },
    { 21, 2, 2, XIoAccess_Write,     XIO_DESC(XIoFormat_S16), "wo2" }
};
static const XIoTable kTaTable = { "表A", kTaBlocks, 3, kTaPoints, 6 };

/* 表 B：独立块 3 + 点 role 30（惰性挂载用；声明了周期但挂载不调度）。 */
static const XIoBlockSpec kTbBlocks[] = {
    { 3, "param", 2, 500, 0, (const void*)4 }
};
static const XIoPointSpec kTbPoints[] = {
    { 30, 3, 0, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "param0" }
};
static const XIoTable kTbTable = { "表B", kTbBlocks, 1, kTbPoints, 1 };

/* 表 C：复用块 0 的布局，另加一个点（验 mountPoint 不动已登记块的调度）。 */
static const XIoBlockSpec kTcBlocks[] = {
    { 0, "ai", 4, 100, 0, (const void*)1 }
};
static const XIoPointSpec kTcPoints[] = {
    { 40, 0, 0, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "extra0" }
};
static const XIoTable kTcTable = { "表C", kTcBlocks, 1, kTcPoints, 1 };

/** @brief 把表 A 的声明拷进可写数组（错误路径就地改一个字段）。 */
static void buildTableCopy(XIoBlockSpec* bl, int blN, XIoPointSpec* pl, int plN)
{
    memcpy(bl, kTaBlocks, (size_t)blN * sizeof(XIoBlockSpec));
    memcpy(pl, kTaPoints, (size_t)plN * sizeof(XIoPointSpec));
}

static void test_table_queries(void)
{
    printf("-- ③a XIoTable 查询 --\n");
    check(XIoTable_block(&kTaTable, 0) == &kTaBlocks[0], "按 id 查块命中");
    check(XIoTable_block(&kTaTable, 9) == NULL, "查无此块返回 NULL");
    check(XIoTable_point(&kTaTable, 11) == &kTaPoints[1], "按 role 查点命中");
    check(XIoTable_point(&kTaTable, 99) == NULL, "查无此点返回 NULL");
    check(XIoTable_pointIndex(&kTaTable, 12) == 2, "pointIndex 返回数组下标");
    check(XIoTable_pointIndex(&kTaTable, 99) == -1, "pointIndex 查无返回 -1");
}

static void test_table_valid(void)
{
    char err[128];
    XIoBlockSpec bl[3];
    XIoPointSpec pl[6];
    XIoTable t;

    printf("-- ③b XIoTable_valid 错误路径 --\n");
    check(XIoTable_valid(&kTaTable, NULL, 0), "合法表通过");
    check(!XIoTable_valid(NULL, err, sizeof(err)), "table=NULL 非法");

    memset(err, 0, sizeof(err));
    buildTableCopy(bl, 3, pl, 6);
    bl[1].m_id = 0;                                   /* 块 id 重复 */
    t.m_name = "dup"; t.m_blocks = bl; t.m_blockCount = 3;
    t.m_points = pl; t.m_pointCount = 6;
    check(!XIoTable_valid(&t, err, sizeof(err)), "块 id 重复非法");
    check(err[0] != '\0', "块 id 重复时 errBuf 有说明");

    buildTableCopy(bl, 3, pl, 6);
    bl[0].m_id = (uint16_t)XIO_BLOCK_CAP;             /* 块 id 越界（= 容量） */
    t.m_blocks = bl;
    check(!XIoTable_valid(&t, NULL, 0), "块 id 越过 XIO_BLOCK_CAP 非法");

    buildTableCopy(bl, 3, pl, 6);
    bl[2].m_byteLen = 0;
    t.m_blocks = bl;
    check(!XIoTable_valid(&t, NULL, 0), "块字节数 0 非法");

    buildTableCopy(bl, 3, pl, 6);
    bl[2].m_native = NULL;
    t.m_blocks = bl;
    check(!XIoTable_valid(&t, NULL, 0), "块原生地址 NULL 非法");

    buildTableCopy(bl, 3, pl, 6);
    pl[1].m_role = 10;                                /* 点 role 重复 */
    t.m_blocks = bl; t.m_points = pl;
    check(!XIoTable_valid(&t, NULL, 0), "点 role 重复非法");

    buildTableCopy(bl, 3, pl, 6);
    pl[0].m_role = (uint16_t)XIO_POINT_CAP;           /* 点 role 越界 */
    t.m_points = pl;
    check(!XIoTable_valid(&t, NULL, 0), "点 role 越过 XIO_POINT_CAP 非法");

    buildTableCopy(bl, 3, pl, 6);
    pl[0].m_blockId = 50;                             /* 所在块不存在 */
    t.m_points = pl;
    check(!XIoTable_valid(&t, NULL, 0), "点所在块不存在非法");

    buildTableCopy(bl, 3, pl, 6);
    pl[0].m_desc.m_format = (uint8_t)XIoFormat_None;  /* 描述非法 */
    t.m_points = pl;
    check(!XIoTable_valid(&t, NULL, 0), "点数据描述非法");

    buildTableCopy(bl, 3, pl, 6);
    pl[1].m_offset = 4;                               /* S16 at 4：4+2 > 块窗口 4 */
    t.m_points = pl;
    check(!XIoTable_valid(&t, NULL, 0), "偏移+字节数越过块窗口非法");

    buildTableCopy(bl, 3, pl, 6);
    pl[0].m_access = XIoAccess_None;                  /* 无读写方向 */
    t.m_points = pl;
    check(!XIoTable_valid(&t, NULL, 0), "点无读写方向非法");
}

static void test_assembly_mount(void)
{
    XIoDataGroup* group = NULL;
    XMemoryLink* link = NULL;
    XIoPoint* p = NULL;

    printf("-- ③c XIoAssembly_mount --\n");
    fixBegin(&group, &link);
    check(group != NULL && link != NULL, "组与内存链路创建");

    check(!XIoAssembly_mount(group, NULL, &kTaTable), "link=NULL 装配失败");
    check(!XIoAssembly_mount(group, (XIoLink*)link, NULL), "table=NULL 装配失败");

    check(XIoAssembly_mount(group, (XIoLink*)link, &kTaTable), "装配 3 块 6 点成功");
    check(XIoDataGroup_link(group) == (XIoLink*)link, "mount 挂上了链路");
    check(XIoDataGroup_blockCount(group) == 3, "组内块数 = 3");
    check(XIoDataGroup_pointCount(group) == 6, "组内点数 = 6");
    check(XIoDataGroup_pointAt(group, 20) != NULL, "按需块上的点已登记");

    /* 装配出的点身份/描述与声明一致。 */
    p = XIoDataGroup_pointAt(group, 11);
    check(p != NULL && XIoPoint_access(p) == XIoAccess_Read, "role11 方向 = Read");
    check(p != NULL && XIoPoint_tag(p) != NULL &&
          strcmp(XIoPoint_tag(p), "s16_div10") == 0, "role11 tag 来自声明表");
    check(p != NULL && XIoPoint_desc(p) != NULL &&
          XIoPoint_desc(p)->m_scaleKind == XIoScale_NumDen,
          "role11 标度 = NumDen（声明表直达点）");

    check(!XIoDataGroup_isStarted(group), "mount 不启动");
    check(XIoDataGroup_start(group), "启动成功");
    check(XIoDataGroup_isStarted(group), "启动后 isStarted = true");
    check(XIoDataGroup_periodMs(group, 0) == 100, "块 0 实际周期 = 声明 100ms");
    check(XIoDataGroup_periodMs(group, 2) == 0, "按需块周期 = 0");
    check(XIoBlock_scheduled(XIoDataGroup_block(group, 0)), "块 0 已调度");

    /* 已启动时装配另一张表：契约要求未启动状态。 */
    check(!XIoAssembly_mount(group, (XIoLink*)link, &kTbTable), "已启动时装配失败");
    XIoDataGroup_stop(group);
    check(!XIoDataGroup_isStarted(group), "停止后 isStarted = false");

    /* 重复装配（role 已被占）：必须失败而不是静默，且组内点表不变。 */
    check(!XIoAssembly_mount(group, (XIoLink*)link, &kTaTable), "重复装配失败");
    check(XIoDataGroup_pointCount(group) == 6, "失败装配不改变点表");

    fixEnd(group, link);
}

static void test_assembly_mountPoint(void)
{
    XIoDataGroup* group = NULL;
    XMemoryLink* link = NULL;

    printf("-- ③d XIoAssembly_mountPoint（惰性挂载） --\n");
    fixBegin(&group, &link);
    check(XIoAssembly_mount(group, (XIoLink*)link, &kTaTable), "先整装表 A");

    check(!XIoAssembly_mountPoint(group, (XIoLink*)link, &kTaTable, 99),
          "声明表里没有该 role 拒绝");
    check(XIoAssembly_mountPoint(group, (XIoLink*)link, &kTbTable, 30),
          "惰性挂载 role30 成功");
    check(XIoDataGroup_pointAt(group, 30) != NULL, "惰性点已登记");
    check(XIoDataGroup_block(group, 3) != NULL, "点所在块被一并登记");
    check(XIoDataGroup_periodMs(group, 3) == 0, "惰性块不调度（周期 0）");
    check(!XIoBlock_scheduled(XIoDataGroup_block(group, 3)),
          "惰性块 scheduled = false");
    check(!XIoAssembly_mountPoint(group, (XIoLink*)link, &kTbTable, 30),
          "重复惰性挂载失败");

    /* 已登记块保持原调度：mountPoint 落在块 0 上，周期 100 不变。 */
    check(XIoAssembly_mountPoint(group, (XIoLink*)link, &kTcTable, 40),
          "挂到已登记块的新点成功");
    check(XIoDataGroup_pointAt(group, 40) != NULL, "新点已登记");
    check(XIoDataGroup_periodMs(group, 0) == 100, "已登记块的调度保持不变");

    fixEnd(group, link);
}

static void test_assembly_unmount(void)
{
    XIoDataGroup* group = NULL;
    XMemoryLink* link = NULL;

    printf("-- ③e XIoAssembly_unmount --\n");
    fixBegin(&group, &link);
    check(XIoAssembly_mount(group, (XIoLink*)link, &kTaTable), "装配成功");
    check(XIoDataGroup_start(group), "启动成功");

    XIoAssembly_unmount(group);
    check(XIoDataGroup_blockCount(group) == 0, "unmount 后块全摘");
    check(XIoDataGroup_pointCount(group) == 0, "unmount 后点全摘");
    check(XIoDataGroup_pointAt(group, 10) == NULL, "点取不到了");
    check(XIoDataGroup_link(group) == (XIoLink*)link, "unmount 后链路保持挂接");
    check(XIoAssembly_mount(group, (XIoLink*)link, &kTaTable), "unmount 后可重装");
    check(XIoDataGroup_pointCount(group) == 6, "重装后点数恢复");

    fixEnd(group, link);
}

/* ==================== ④ 块与点生命周期（组直加，不走声明表） ==================== */

static void test_group_blocks(void)
{
    XIoDataGroup* group = NULL;
    XMemoryLink* link = NULL;
    XIoBlock* blk = NULL;
    XIoBlockSpec b0, b1, bad;
    uint32_t rawLen = 0;

    printf("-- ④a 块生命周期 --\n");
    fixBegin(&group, &link);
    memset(&b0, 0, sizeof(b0));
    b0.m_id = 0; b0.m_name = "b0"; b0.m_byteLen = 4;
    b0.m_periodMs = 0; b0.m_staleMs = 0; b0.m_native = (const void*)1;
    memset(&b1, 0, sizeof(b1));
    b1.m_id = 1; b1.m_name = "b1"; b1.m_byteLen = 4;
    b1.m_periodMs = 0; b1.m_staleMs = 0; b1.m_native = (const void*)2;

    blk = XIoDataGroup_addBlock(group, &b0);
    check(blk != NULL, "addBlock 成功");
    check(XIoDataGroup_block(group, 0) == blk, "按 id 取块命中");
    check(XIoBlock_id(blk) == 0 && XIoBlock_byteLen(blk) == 4, "块 id/字节数来自声明");
    check(XIoBlock_name(blk) != NULL && strcmp(XIoBlock_name(blk), "b0") == 0,
          "块名来自声明");
    check(XIoBlock_spec(blk) == &b0, "块声明为借用（指针原样）");
    check(XIoBlock_periodMs(blk) == 0 && !XIoBlock_scheduled(blk), "新块未调度");
    check(XIoBlock_quality(blk) == XIoQuality_Never, "新块质量 Never");
    check(XIoBlock_lastOkMs(blk) == 0 && XIoBlock_okCount(blk) == 0 &&
          XIoBlock_failCount(blk) == 0, "新块无统计");
    check(XIoBlock_raw(blk, &rawLen) == NULL, "新块无原始数据");

    check(XIoDataGroup_addBlock(group, &b0) == NULL, "重复块 id 被拒");
    check(XIoDataGroup_addBlock(group, NULL) == NULL, "spec=NULL 被拒");
    bad = b0;
    bad.m_byteLen = 0;
    check(XIoDataGroup_addBlock(group, &bad) == NULL, "字节数 0 的块被拒");
    bad = b0;
    bad.m_id = (uint16_t)XIO_BLOCK_CAP;
    check(XIoDataGroup_addBlock(group, &bad) == NULL, "块 id 越过容量被拒");
    check(XIoDataGroup_blockCount(group) == 1, "被拒的块不计数");

    check(XIoDataGroup_removeBlock(group, 0), "摘块成功");
    check(XIoDataGroup_block(group, 0) == NULL, "摘后取不到");
    check(!XIoDataGroup_removeBlock(group, 0), "重复摘块失败");
    check(!XIoDataGroup_removeBlock(group, 77), "未知块摘除失败");

    /* 调度（运行期改周期/停采的入口）。 */
    check(XIoDataGroup_addBlock(group, &b1) != NULL, "再登记块 1");
    check(XIoDataGroup_setSchedule(group, 1, 500, true), "设调度成功");
    check(XIoDataGroup_periodMs(group, 1) == 500, "周期生效");
    check(XIoBlock_scheduled(XIoDataGroup_block(group, 1)), "调度标志生效");
    check(XIoDataGroup_setSchedule(group, 1, 0, false), "停采成功");
    check(XIoDataGroup_periodMs(group, 1) == 0, "停采后周期归 0");
    check(!XIoDataGroup_setSchedule(group, 66, 100, true), "未知块设调度失败");
    check(XIoDataGroup_setStaleMs(group, 1, 800), "setStaleMs 已知块成功");
    check(!XIoDataGroup_setStaleMs(group, 66, 800), "setStaleMs 未知块失败");

    fixEnd(group, link);
}

static void test_group_points(void)
{
    XIoDataGroup* group = NULL;
    XMemoryLink* link = NULL;
    XIoPoint* p = NULL;
    XIoBlockSpec b0;
    XIoPointSpec sp;

    printf("-- ④b 点生命周期：addPoint 各拒绝 + removeBlock 连带摘点 --\n");
    fixBegin(&group, &link);
    memset(&b0, 0, sizeof(b0));
    b0.m_id = 0; b0.m_name = "b0"; b0.m_byteLen = 4;
    b0.m_periodMs = 0; b0.m_staleMs = 0; b0.m_native = (const void*)1;
    check(XIoDataGroup_addBlock(group, &b0) != NULL, "登记块 0");

    /* 成功登记一条。 */
    memset(&sp, 0, sizeof(sp));
    sp.m_role = 5; sp.m_blockId = 0; sp.m_offset = 0;
    sp.m_access = XIoAccess_ReadWrite;
    sp.m_desc = kDscU16;
    sp.m_tag = "p5";
    p = XIoDataGroup_addPoint(group, &sp);
    check(p != NULL, "addPoint 成功（托管）");
    check(XIoDataGroup_pointAt(group, 5) == p, "pointAt 按 role 命中");
    check(XIoDataGroup_pointCount(group) == 1, "点计数 = 1");

    /* 各拒绝条件（每条一个用例）。 */
    {
        XIoPointSpec dup = sp;
        dup.m_offset = 2;
        check(XIoDataGroup_addPoint(group, &dup) == NULL, "role 已占用被拒");
    }
    {
        XIoPointSpec miss = sp;
        miss.m_role = 6;
        miss.m_blockId = 9;                            /* 未登记的块 */
        check(XIoDataGroup_addPoint(group, &miss) == NULL, "所在块未登记被拒");
    }
    {
        XIoPointSpec badDesc = sp;
        badDesc.m_role = 6;
        badDesc.m_desc.m_format = (uint8_t)XIoFormat_None;
        check(XIoDataGroup_addPoint(group, &badDesc) == NULL, "描述非法被拒");
    }
    {
        XIoPointSpec over = sp;
        over.m_role = 6;
        over.m_offset = 3;                             /* U16 at 3：3+2 > 4 */
        over.m_desc = kDscU16;
        check(XIoDataGroup_addPoint(group, &over) == NULL, "越过块窗口被拒");
    }
    {
        XIoPointSpec na = sp;
        na.m_role = 6;
        na.m_access = XIoAccess_None;
        check(XIoDataGroup_addPoint(group, &na) == NULL, "无读写方向被拒");
    }
    {
        XIoPointSpec big = sp;
        big.m_role = (uint16_t)XIO_POINT_CAP;          /* role 越界 */
        check(XIoDataGroup_addPoint(group, &big) == NULL, "role 越界被拒");
    }
    check(XIoDataGroup_addPoint(group, NULL) == NULL, "spec=NULL 被拒");
    check(XIoDataGroup_pointCount(group) == 1, "被拒的点不计数");

    /* removePoint。 */
    check(XIoDataGroup_removePoint(group, 5), "摘点成功");
    check(XIoDataGroup_pointAt(group, 5) == NULL, "摘后取不到");
    check(XIoDataGroup_pointCount(group) == 0, "摘后计数归 0");
    check(!XIoDataGroup_removePoint(group, 5), "重复摘点失败");
    check(!XIoDataGroup_removePoint(group, 999), "越界 role 摘点失败");

    /* removeBlock 连带摘点：点随块一起消失。 */
    {
        XIoBlockSpec b1;
        XIoPointSpec sp8;
        memset(&b1, 0, sizeof(b1));
        b1.m_id = 1; b1.m_name = "b1"; b1.m_byteLen = 2;
        b1.m_periodMs = 0; b1.m_staleMs = 0; b1.m_native = (const void*)2;
        check(XIoDataGroup_addBlock(group, &b1) != NULL, "登记块 1");
        memset(&sp8, 0, sizeof(sp8));
        sp8.m_role = 8; sp8.m_blockId = 1; sp8.m_offset = 0;
        sp8.m_access = XIoAccess_Read;
        sp8.m_desc = kDscU16;
        sp8.m_tag = "p8";
        check(XIoDataGroup_addPoint(group, &sp8) != NULL, "块 1 上登记点 8");
        check(XIoDataGroup_blockCount(group) == 2 &&
              XIoDataGroup_pointCount(group) == 1, "摘除前 2 块 1 点");
        check(XIoDataGroup_removeBlock(group, 1), "摘块成功");
        check(XIoDataGroup_pointAt(group, 8) == NULL, "块上的点连带摘除");
        check(XIoDataGroup_pointCount(group) == 0, "连带摘除后点计数归 0");
        check(XIoDataGroup_blockCount(group) == 1, "块计数减 1");
    }

    fixEnd(group, link);
}

/* ==================== ⑤ 全异步写契约（受理与完成分离） ==================== */

/* 读写混合表：块 0 按需（显式读/写），块 1 周期 100ms。 */
static const XIoBlockSpec kWrBlocks[] = {
    { 0, "wr0", 4, 0,   0, (const void*)1 },
    { 1, "wr1", 4, 100, 0, (const void*)2 }
};
static const XIoPointSpec kWrPoints[] = {
    { 10, 0, 0, XIoAccess_ReadWrite, XIO_BITS(0, 4),          "bits0_3" },
    { 11, 0, 0, XIoAccess_ReadWrite, XIO_BITS(4, 4),          "bits4_7" },
    { 12, 0, 2, XIoAccess_ReadWrite, XIO_DESC(XIoFormat_U16), "u16rw" },
    { 13, 1, 0, XIoAccess_Read,      XIO_DESC(XIoFormat_U16), "u16ro" },
    { 14, 1, 2, XIoAccess_Write,     XIO_DESC(XIoFormat_S16), "s16wo" },
    { 15, 1, 3, XIoAccess_Write,     XIO_BIT(2),              "bitwo" }
};
static const XIoTable kWrTable = { "读写表", kWrBlocks, 2, kWrPoints, 6 };

static void test_write_async_path(void)
{
    XIoDataGroup* group = NULL;
    XMemoryLink* link = NULL;
    uint32_t req = 0;
    uint32_t req2 = 0;

    printf("-- ⑤a 写：受理即返回，完成经信号（全异步） --\n");
    fixBegin(&group, &link);
    check(group != NULL && link != NULL, "夹具创建");
    check(XIoAssembly_mount(group, (XIoLink*)link, &kWrTable), "装配成功");
    check(XIoDataGroup_start(group), "启动成功");

    g_sink.inWriteCall = 1;
    req = XIoDataGroup_writeInt32(group, 12, 0x1234);
    g_sink.inWriteCall = 0;
    check(req != 0, "write 返回非 0 请求号");
    check(g_sink.writeFinished == 0, "受理当场无信号（计数仍 0）");
    check(!g_sink.writeRanInsideCall, "完成槽不在 write 调用栈内（调用深度标志未置位）");
    check(XMemoryLink_writeCount(link) == 1, "链路已受理写（记录 1 条）");

    check(waitForCount(&g_sink.writeFinished, 1, 2000), "泵事件后收到落定信号");
    check(g_sink.writeFinished == 1, "恰好落定一次");
    check(g_sink.lastWriteReq == req, "请求号一致");
    check(g_sink.lastWriteStatus == (int)XIoStatus_Ok, "落定状态 Ok");
    check(g_sink.lastWriteNative == 0, "无原生错误码");
    check(XIoDataGroup_inFlightCount(group) == 0, "落定后在途归零");

    /* 便捷入口各自带请求号、各落定一次。 */
    req = XIoDataGroup_writeBool(group, 15, true);
    check(req != 0, "writeBool 返回请求号");
    req2 = XIoDataGroup_writeDouble(group, 14, -12.0);
    check(req2 != 0 && req2 != req, "writeDouble 返回另一请求号");
    check(waitForCount(&g_sink.writeFinished, 3, 2000), "两笔写都落定");
    check(findWriteStatus(req) == (int)XIoStatus_Ok, "writeBool 落定 Ok");
    check(findWriteStatus(req2) == (int)XIoStatus_Ok, "writeDouble 落定 Ok");

    /* writeRaw：直接写字节段（块 0 第 2 字节起 2 字节）。 */
    {
        const uint8_t raw[2] = { 0xAB, 0xCD };
        req = XIoDataGroup_writeRaw(group, 0, 16, raw, 2);
        check(req != 0, "writeRaw 返回请求号");
        check(waitForCount(&g_sink.writeFinished, 4, 2000), "writeRaw 落定");
        check(findWriteStatus(req) == (int)XIoStatus_Ok, "writeRaw 落定 Ok");
    }
    check(XIoDataGroup_writeRaw(group, 77, 0, (const uint8_t*)"\x00", 1) == 0,
          "writeRaw 未知块被拒");

    fixEnd(group, link);
}

static void test_write_reject_paths(void)
{
    XIoDataGroup* group = NULL;
    XMemoryLink* link = NULL;
    XIoDataGroup* g2 = NULL;
    XMemoryLink* l2 = NULL;
    int baseW = 0;

    printf("-- ⑤b 写拒绝路径（返回 0 且之后零信号） --\n");
    fixBegin(&group, &link);
    check(group != NULL && link != NULL, "夹具创建");
    check(XIoAssembly_mount(group, (XIoLink*)link, &kWrTable), "装配成功");
    check(XIoDataGroup_start(group), "启动成功");
    baseW = g_sink.writeFinished;

    check(XIoDataGroup_writeInt32(group, 13, 1) == 0, "只读点写被拒（返回 0）");
    check(XIoDataGroup_writeInt32(group, 55, 1) == 0, "无点 role 写被拒");
    check(XIoDataGroup_write(group, 12, NULL) == 0, "value=NULL 写被拒");

    /* 拒绝后泵一段事件：不得冒出任何信号。 */
    spinMs(60);
    check(g_sink.writeFinished == baseW && g_sink.blockUpdated == 0 &&
          g_sink.readFinished == 0,
          "拒绝路径之后没有任何信号");

    /* 未启动：挂了链路但未 start，写被拒（工作单口径）。 */
    fixBegin(&g2, &l2);
    check(g2 != NULL && l2 != NULL, "第二套夹具创建");
    check(XIoAssembly_mount(g2, (XIoLink*)l2, &kWrTable), "第二套夹具装配成功");
    check(!XIoDataGroup_isStarted(g2), "第二套未启动");
    check(XIoDataGroup_writeInt32(g2, 12, 1) == 0, "未启动时写被拒（返回 0）");
    fixEnd(g2, l2);

    /* 无链路：先停再解绑（换链路前须 stop），写被拒。 */
    XIoDataGroup_stop(group);
    check(XIoDataGroup_setLink(group, NULL), "解绑链路成功");
    check(XIoDataGroup_link(group) == NULL, "链路已解绑");
    check(XIoDataGroup_writeInt32(group, 12, 1) == 0, "无链路时写被拒");
    check(!XIoDataGroup_cancel(group, 5), "无链路时取消返回 false");
    spinMs(40);
    check(g_sink.writeFinished == baseW, "无链路写也没有信号");
    fixEnd(group, link);
}

/* ==================== ⑥ 数据流入只有事件（pushBlock -> blockUpdated） ==================== */

static const XIoBlockSpec kFwBlocks[] = {
    { 0, "f0", 4, 100, 0, (const void*)1 },
    { 1, "f1", 2, 100, 0, (const void*)2 }
};
static const XIoPointSpec kFwPoints[] = {
    { 10, 0, 0, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "f_u16" },
    { 11, 0, 2, XIoAccess_Read, XIO_DESC_NUMDEN(XIoFormat_S16, 1, 10, 0), "f_div10" },
    { 12, 1, 0, XIoAccess_Read, XIO_BIT(5), "f_bit5" }
};
static const XIoTable kFwTable = { "流入表", kFwBlocks, 2, kFwPoints, 3 };

static void test_data_in_events(void)
{
    XIoDataGroup* group = NULL;
    XMemoryLink* link = NULL;
    XIoDataGroup* g2 = NULL;
    XMemoryLink* l2 = NULL;
    int32_t iv = 0;
    bool bv = false;
    double dv = 0.0;
    XIoBlock* blk = NULL;
    uint32_t rawLen = 0;
    /* 手算：{12 34 FF 9C}：U16@0 -> 0x1234 = 4660；S16@2 -> 0xFF9C = -100，
       ÷10 标度 -> -10。 */
    static const uint8_t frame0[4] = { 0x12, 0x34, 0xFF, 0x9C };

    printf("-- ⑥ 数据流入只有事件 --\n");
    fixBegin(&group, &link);
    check(XIoAssembly_mount(group, (XIoLink*)link, &kFwTable), "装配成功");
    check(XIoDataGroup_start(group), "启动成功");

    /* 无数据时读不到值（旧「无数据读 DI/AI 返回 false」的等价）。 */
    check(!XIoDataGroup_valueInt32(group, 10, &iv), "无数据时取值 false");
    check(!XIoDataGroup_valueBool(group, 12, &bv), "无数据时取布尔 false");

    check(XMemoryLink_pushBlock(link, 0, frame0, 4), "推一帧成功");
    check(g_sink.blockUpdated == 0, "未泵事件前收不到 blockUpdated");
    check(waitForCount(&g_sink.blockUpdated, 1, 2000), "泵事件后收到");
    check(g_sink.blockUpdated == 1, "一帧恰好一次");
    check(g_sink.lastBlockId == 0, "块 id 正确");
    check(XIoDataGroup_valueInt32(group, 10, &iv) && iv == 4660,
          "U16 点解码 4660");
    check(XIoDataGroup_valueInt32(group, 11, &iv) && iv == -10,
          "S16÷10 点解码 -100 -> -10（标度在链路数据上生效）");
    check(XIoDataGroup_valueDouble(group, 10, &dv) && dblNear(dv, 4660.0),
          "整数值可按 double 取出（互转）");

    /* 值未变的第二帧：仍然再发一次（「这一拍读回来了」本身就是信息）。 */
    check(XMemoryLink_pushBlock(link, 0, frame0, 4), "同值第二帧推入成功");
    check(waitForCount(&g_sink.blockUpdated, 2, 2000), "第二帧也通知");
    check(g_sink.perBlock[0] == 2, "块 0 计数 = 2");

    /* 另一块各发一次：按块订阅、槽里过滤块 id。 */
    {
        const uint8_t frame1[2] = { 0x20, 0x00 };      /* bit5 = 1 */
        check(XMemoryLink_pushBlock(link, 1, frame1, 2), "块 1 推帧成功");
        check(waitForCount(&g_sink.perBlock[1], 1, 2000), "块 1 收到一次");
        check(g_sink.perBlock[1] == 1 && g_sink.perBlock[0] == 2,
              "两块各自计数、互不串");
        check(XIoDataGroup_valueBool(group, 12, &bv) && bv,
              "位点解码 bit5 -> true");
    }

    /* 块运行期数据可查：okCount / 原始副本 / 时间戳。 */
    blk = XIoDataGroup_block(group, 0);
    check(blk != NULL && XIoBlock_okCount(blk) == 2, "块 okCount = 2");
    check(blk != NULL && XIoBlock_raw(blk, &rawLen) != NULL && rawLen == 4 &&
          memcmp(XIoBlock_raw(blk, &rawLen), frame0, 4) == 0,
          "块保存最近一次原始数据副本");
    check(blk != NULL && XIoBlock_lastOkMs(blk) > 0, "块最近成功时刻已记");
    check(XIoPoint_timestampMs(XIoDataGroup_pointAt(group, 10)) > 0,
          "点值时间戳已记");
    check(blk != NULL && XIoBlock_failCount(blk) == 0, "无失败计数");

    /* 链路侧拒绝：未知块 / 长度不符。 */
    check(!XMemoryLink_pushBlock(link, 99, frame0, 4), "未知块推帧被拒");
    check(!XMemoryLink_pushBlock(link, 0, frame0, 3), "长度不符推帧被拒");

    /* 未启动：只更新缓冲不发事件（启动也不补发）。
     * 注意 fixBegin 里 resetSink 归零了汇聚器：本段断言的参照系是 0，
     * 不是上一套夹具留下的 2。 */
    fixBegin(&g2, &l2);
    check(XIoAssembly_mount(g2, (XIoLink*)l2, &kFwTable), "第二套装配成功");
    check(XMemoryLink_pushBlock(l2, 0, frame0, 4), "未启动推帧（缓冲更新）");
    spinMs(40);
    check(g_sink.perBlock[0] == 0, "未启动时不发事件（计数不动）");
    check(XIoDataGroup_start(g2), "启动");
    spinMs(40);
    check(g_sink.perBlock[0] == 0, "启动不补发旧帧");
    check(XMemoryLink_pushBlock(l2, 0, frame0, 4), "启动后推帧");
    check(waitForCount(&g_sink.perBlock[0], 1, 2000), "启动后数据照常流入");
    fixEnd(g2, l2);

    fixEnd(group, link);
}

/* ==================== ⑦ 质量单一口径（Never/Good/Stale/Offline） ==================== */

static const XIoBlockSpec kQBlocks[] = {
    { 0, "q0", 2, 100, 0, (const void*)1 },   /* 门限 = max(100x3,200) = 300ms */
    { 1, "q1", 2, 10,  0, (const void*)2 },   /* 门限 = max(30,200) = 200ms（下限） */
    { 2, "q2", 2, 100, 0, (const void*)3 },   /* setStaleMs 抬长用 */
    { 3, "q3", 2, 100, 0, (const void*)4 },   /* setStaleMs 恢复用 */
    { 4, "q4", 2, 100, 0, (const void*)5 },   /* 停采后不判陈旧 */
    { 5, "q5", 2, 0,   0, (const void*)6 }    /* 从不来数据的按需块 */
};
static const XIoPointSpec kQPoints[] = {
    { 30, 0, 0, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "q0p" },
    { 31, 1, 0, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "q1p" },
    { 32, 2, 0, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "q2p" },
    { 33, 3, 0, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "q3p" },
    { 34, 4, 0, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "q4p" },
    { 35, 5, 0, XIoAccess_Read, XIO_DESC(XIoFormat_U16), "q5p" }
};
static const XIoTable kQTable = { "质量表", kQBlocks, 6, kQPoints, 6 };

static void test_quality_rules(void)
{
    XIoDataGroup* group = NULL;
    XMemoryLink* link = NULL;
    const uint8_t frame[2] = { 0x01, 0x00 };

    printf("-- ⑦ 质量单一口径 --\n");
    fixBegin(&group, &link);
    check(XIoAssembly_mount(group, (XIoLink*)link, &kQTable), "装配成功");
    check(XIoDataGroup_start(group), "启动成功");

    /* 新块 Never。 */
    check(XIoDataGroup_blockQuality(group, 0) == XIoQuality_Never, "新块 Never（块级）");
    check(XIoDataGroup_quality(group, 30) == XIoQuality_Never, "新块 Never（点级）");
    check(!XIoDataGroup_isGood(group, 30), "Never 时 isGood = false");
    check(XIoDataGroup_blockQuality(group, 5) == XIoQuality_Never,
          "按需块同样从 Never 起步");

    /* 来数据 -> Good，三套口径一致。 */
    check(XMemoryLink_pushBlock(link, 0, frame, 2), "块 0 来帧");
    check(waitForQuality(group, 0, XIoQuality_Good, 2000), "块 0 变 Good");
    check(XIoDataGroup_blockQuality(group, 0) == XIoQuality_Good, "blockQuality = Good");
    check(XIoDataGroup_quality(group, 30) == XIoQuality_Good,
          "quality(role) 与块级一致");
    check(XIoDataGroup_isGood(group, 30), "isGood = true");
    /* qualityChanged 走延后发射（晚于当前调用栈）：waitForQuality 只等块状态，
     * 信号计数要自己泵到位再判「恰好一次」。 */
    check(waitForCount(&g_sink.qChanged[0], 1, 2000) && g_sink.qChanged[0] == 1,
          "Never->Good 发一次 qualityChanged");

    /* 快块（周期 10ms）Good，供下限验证。 */
    check(XMemoryLink_pushBlock(link, 1, frame, 2), "块 1 来帧");
    check(waitForQuality(group, 1, XIoQuality_Good, 2000), "块 1 变 Good");

    /* 抬长门限的块先 Good。 */
    check(XMemoryLink_pushBlock(link, 2, frame, 2), "块 2 来帧");
    check(waitForQuality(group, 2, XIoQuality_Good, 2000), "块 2 变 Good");
    check(XIoDataGroup_setStaleMs(group, 2, 1200), "setStaleMs 抬到 1200");
    spinMs(500);
    check(XIoDataGroup_blockQuality(group, 2) == XIoQuality_Good,
          "setStaleMs 抬长生效：500ms（超缺省 300）仍 Good");

    /* 恢复声明值（0）：块 3 抬长后再恢复，随后按声明口径变 Stale。 */
    check(XMemoryLink_pushBlock(link, 3, frame, 2), "块 3 来帧");
    check(waitForQuality(group, 3, XIoQuality_Good, 2000), "块 3 变 Good");
    check(XIoDataGroup_setStaleMs(group, 3, 2000), "块 3 门限抬到 2000");
    spinMs(450);
    check(XIoDataGroup_blockQuality(group, 3) == XIoQuality_Good,
          "块 3 抬长后 450ms 仍 Good");
    check(XIoDataGroup_setStaleMs(group, 3, 0), "setStaleMs(0) 恢复声明");
    spinMs(150);
    check(XIoDataGroup_blockQuality(group, 3) == XIoQuality_Stale,
          "恢复后按声明门限（300ms）变 Stale");

    /* 停采的块不再按时间判陈旧（「只有周期采集启用中的块按时间判」）。 */
    check(XMemoryLink_pushBlock(link, 4, frame, 2), "块 4 来帧");
    check(waitForQuality(group, 4, XIoQuality_Good, 2000), "块 4 变 Good");
    check(XIoDataGroup_setSchedule(group, 4, 0, false), "块 4 停采");
    check(XIoDataGroup_periodMs(group, 4) == 0, "块 4 周期归 0");
    spinMs(400);
    check(XIoDataGroup_blockQuality(group, 4) == XIoQuality_Good,
          "停采后不判 Stale（保持最后质量）");

    /* 块 0：不再来数据，超过 300ms 门限 -> Stale，恰好一次变化。 */
    spinMs(300);
    check(XIoDataGroup_blockQuality(group, 0) == XIoQuality_Stale, "块 0 超 300ms 变 Stale");
    check(XIoDataGroup_quality(group, 30) == XIoQuality_Stale, "点级同为 Stale");
    check(!XIoDataGroup_isGood(group, 30), "Stale 时 isGood = false");
    check(g_sink.qChanged[0] == 2, "Good->Stale 恰好一次 qualityChanged");
    spinMs(220);
    check(g_sink.qChanged[0] == 2, "已 Stale 后不重复发变化");

    /* 快块的下限：自推帧起已远超 200ms -> Stale（若门限只有 30ms 早就该变了）。 */
    check(XIoDataGroup_blockQuality(group, 1) == XIoQuality_Stale,
          "快块按 200ms 下限变 Stale");
    check(g_sink.qChanged[1] == 2, "快块变化恰好一次");
    /* 抬长块：此时累计已过 1200ms。 */
    check(XIoDataGroup_blockQuality(group, 2) == XIoQuality_Stale,
          "抬长块按 1200ms 门限变 Stale");

    /* 停组：有数据的块一律 Offline。 */
    XIoDataGroup_stop(group);
    spinMs(60);
    check(!XIoDataGroup_isStarted(group), "停止后 isStarted = false");
    check(XIoDataGroup_blockQuality(group, 0) == XIoQuality_Offline,
          "stop 后有数据的块 Offline");
    check(XIoDataGroup_quality(group, 30) == XIoQuality_Offline, "点级 Offline");
    check(!XIoDataGroup_isGood(group, 30), "Offline 时 isGood = false");
    check(g_sink.qChanged[0] == 3, "Stale->Offline 发一次变化（共 3 次）");
    check(XIoDataGroup_blockQuality(group, 5) == XIoQuality_Never,
          "从无数据的块 stop 后保持 Never");

    fixEnd(group, link);
}

/* ==================== ⑧ 显式读与取消 ==================== */

static void test_read_and_cancel(void)
{
    XIoDataGroup* group = NULL;
    XMemoryLink* link = NULL;
    uint32_t req = 0;
    uint32_t w1 = 0;
    uint32_t w2 = 0;
    int32_t iv = 0;
    const uint8_t preset[4] = { 0x56, 0x78, 0x12, 0x34 };

    printf("-- ⑧ 显式读与取消 --\n");
    fixBegin(&group, &link);
    check(XIoAssembly_mount(group, (XIoLink*)link, &kWrTable), "装配成功");
    check(XIoDataGroup_start(group), "启动成功");

    /* 预置链路缓冲（设备侧现状），再显式读。 */
    check(XMemoryLink_setBlockBytes(link, 0, 0, preset, 4), "预置链路缓冲成功");
    g_sink.inReadCall = 1;
    req = XIoDataGroup_read(group, 0);
    g_sink.inReadCall = 0;
    check(req != 0, "read 返回非 0 请求号");
    check(g_sink.blockUpdated == 0 && g_sink.readFinished == 0,
          "受理当场无信号");
    check(waitForCount(&g_sink.readFinished, 1, 2000), "读落定信号到达");
    check(g_sink.readFinished == 1 && g_sink.lastReadReq == req, "读请求号一致");
    check(g_sink.lastReadStatus == (int)XIoStatus_Ok, "读落定 Ok");
    check(g_sink.blockUpdated == 1 && g_sink.lastBlockId == 0,
          "成功读先发一次 blockUpdated");
    check(g_sink.blockUpdatedSeq < g_sink.readFinishedSeq,
          "顺序：先 blockUpdated 后 readFinished");
    check(XIoDataGroup_valueInt32(group, 12, &iv) && iv == 0x1234,
          "显式读回填点值");
    check(XIoDataGroup_valueInt32(group, 10, &iv) && iv == 0x6,
          "位域点也随读回填（0x56 低 4 位 = 6）");

    /* 注入超时：只有 readFinished(Timeout)，无 blockUpdated。 */
    XMemoryLink_setReadResult(link, XIoStatus_Timeout);
    {
        int bu = g_sink.blockUpdated;
        int rf = g_sink.readFinished;
        req = XIoDataGroup_read(group, 0);
        check(req != 0, "超时注入后 read 仍受理");
        check(waitForCount(&g_sink.readFinished, rf + 1, 2000), "超时落定到达");
        check(g_sink.lastReadReq == req &&
              g_sink.lastReadStatus == (int)XIoStatus_Timeout,
              "readFinished(Timeout) 请求号与状态正确");
        check(g_sink.blockUpdated == bu, "超时读没有 blockUpdated");
    }
    XMemoryLink_setReadResult(link, XIoStatus_Ok);
    check(XIoDataGroup_read(group, 77) == 0, "未知块读被拒");

    /* 在途计数与取消：用延迟写制造真实在途窗口。 */
    XMemoryLink_setWriteDelayMs(link, 200);
    w1 = XIoDataGroup_writeInt32(group, 12, 1);
    check(w1 != 0 && XIoDataGroup_inFlightCount(group) == 1,
          "受理后在途 +1");
    w2 = XIoDataGroup_writeInt32(group, 12, 2);
    check(w2 != 0 && XIoDataGroup_inFlightCount(group) == 2,
          "第二笔受理后在途 +1 = 2");
    check(XIoDataGroup_cancel(group, w1), "取消在途请求返回 true");
    {
        int64_t t0 = XDateTime_currentMSecsSinceEpoch();
        while (findWriteStatus(w1) < 0 &&
               XDateTime_currentMSecsSinceEpoch() - t0 < 2000) {
            XCoreApplication_processEvents(0);
            XThread_msleep(2);
        }
        check(findWriteStatus(w1) == (int)XIoStatus_Canceled,
              "被取消的请求以 Canceled 落定");
        check(XIoDataGroup_inFlightCount(group) == 1, "取消后在途 -1");
    }
    check(waitForCount(&g_sink.writeFinished, g_sink.writeFinished + 1, 2000) &&
          findWriteStatus(w2) == (int)XIoStatus_Ok,
          "未被取消的写照常 Ok 落定");
    check(XIoDataGroup_inFlightCount(group) == 0, "全部落定后在途归零");
    XMemoryLink_setWriteDelayMs(link, 0);

    fixEnd(group, link);
}

/* ==================== ⑨ 写的乐观更新与编码一致性 ==================== */

static void test_write_optimistic_encode(void)
{
    XIoDataGroup* group = NULL;
    XMemoryLink* link = NULL;
    uint32_t req = 0;
    int32_t iv = 0;
    XIoWriteData hdr;
    uint8_t buf[16];
    uint8_t expect[16];
    uint32_t expectLen = 0;
    /* 手算：0xA5 = 1010_0101：BITS(0,4) = 0x5，BITS(4,4) = 0xA。 */
    static const uint8_t frameA[4] = { 0xA5, 0x00, 0x12, 0x34 };
    static const uint8_t frameB[4] = { 0x5A, 0x00, 0x00, 0x00 };

    printf("-- ⑨ 写的乐观更新与编码一致性 --\n");
    fixBegin(&group, &link);
    check(XIoAssembly_mount(group, (XIoLink*)link, &kWrTable), "装配成功");
    check(XIoDataGroup_start(group), "启动成功");

    /* 无原始数据时写位域：域外位取 0 -> 宿主字节 = 0x03。 */
    req = XIoDataGroup_writeInt32(group, 10, 0x3);
    check(req != 0, "无数据时位域写仍受理");
    check(XMemoryLink_writeAt(link, 0, &hdr, buf, sizeof(buf)) &&
          hdr.m_len == 1 && buf[0] == 0x03,
          "无原始数据时位域写宿主 = 0x03（域外位 0）");
    check(waitForCount(&g_sink.writeFinished, 1, 2000), "写落定");
    check(XIoDataGroup_valueInt32(group, 10, &iv) && iv == 0x3,
          "乐观更新：写后立刻读到写入值");

    /* 来一帧：采集值覆盖乐观值。 */
    check(XMemoryLink_pushBlock(link, 0, frameA, 4), "推帧成功");
    check(waitForCount(&g_sink.blockUpdated, 1, 2000), "帧通知到达");
    check(XIoDataGroup_valueInt32(group, 10, &iv) && iv == 0x5,
          "采集覆盖乐观值：位域 0..3 = 5");
    check(XIoDataGroup_valueInt32(group, 11, &iv) && iv == 0xA,
          "位域 4..7 = 0xA");
    check(XIoDataGroup_valueInt32(group, 12, &iv) && iv == 0x1234,
          "U16 点 = 0x1234");

    /* 位域读改写：写 bits0..3 = 3，其它位（含 4..7 的 0xA）保持。 */
    XMemoryLink_clearWrites(link);
    req = XIoDataGroup_writeInt32(group, 10, 0x3);
    check(req != 0, "位域写受理");
    check(XIoDataGroup_valueInt32(group, 10, &iv) && iv == 0x3,
          "位域写乐观更新");
    check(XIoDataGroup_valueInt32(group, 11, &iv) && iv == 0xA,
          "同宿主的其它位域点不被牵连");
    check(waitForCount(&g_sink.writeFinished, 2, 2000), "位域写落定");
    check(XMemoryLink_writeAt(link, 0, &hdr, buf, sizeof(buf)) &&
          hdr.m_len == 1 && buf[0] == 0xA3,
          "位域读改写：链路收到整宿主 0xA3（0xA5 低 4 位换成 3）");
    check(hdr.m_blockId == 0, "写单元块 id 正确");

    /* 普通整数点：链路收到的字节与手工编码一致（含块内位段头）。 */
    XMemoryLink_clearWrites(link);
    check(encDouble(&kDscU16, 0x1234, expect, sizeof(expect), &expectLen) &&
          expectLen == 2, "手工编码基准生成");
    req = XIoDataGroup_writeInt32(group, 12, 0x1234);
    check(req != 0, "U16 点写受理");
    check(waitForCount(&g_sink.writeFinished, 3, 2000), "U16 写落定");
    check(XMemoryLink_writeAt(link, 0, &hdr, buf, sizeof(buf)) &&
          hdr.m_blockId == 0 && hdr.m_bitOffset == 16 && hdr.m_bitLength == 16 &&
          hdr.m_len == 2 && memcmp(buf, expect, 2) == 0,
          "链路收到的写单元与手工编码逐字节一致（块内第 2 字节起 2 字节）");

    /* 负数走 S16 只写点。 */
    XMemoryLink_clearWrites(link);
    req = XIoDataGroup_writeInt32(group, 14, -2000);
    check(req != 0, "只写点（S16）受理");
    check(waitForCount(&g_sink.writeFinished, 4, 2000), "只写点落定");
    check(XMemoryLink_writeAt(link, 0, &hdr, buf, sizeof(buf)) &&
          hdr.m_len == 2 && buf[0] == 0xF8 && buf[1] == 0x30,
          "S16 -2000 编码 {F8 30} 送链路（补码）");

    /* 单位写（一个位）：bitOffset = 3x8+2 = 26、长度 1。 */
    XMemoryLink_clearWrites(link);
    req = XIoDataGroup_writeBool(group, 15, true);
    check(req != 0, "位点写受理");
    check(waitForCount(&g_sink.writeFinished, 5, 2000), "位点写落定");
    check(XMemoryLink_writeAt(link, 0, &hdr, buf, sizeof(buf)) &&
          hdr.m_blockId == 1 && hdr.m_bitOffset == 26 && hdr.m_bitLength == 1 &&
          hdr.m_len == 1 && (buf[0] & 0x01) == 0x01,
          "单位写：块内第 26 位、数据 bit0 = 1");

    /* 故障注入：受理成功但落定失败，状态与原生码透传。 */
    XMemoryLink_setWriteResult(link, XIoStatus_Rejected, 42);
    XMemoryLink_clearWrites(link);
    req = XIoDataGroup_writeInt32(group, 12, 7);
    check(req != 0, "故障注入下写仍受理（请求号非 0）");
    check(waitForCount(&g_sink.writeFinished, 6, 2000), "失败落定到达");
    check(findWriteStatus(req) == (int)XIoStatus_Rejected, "落定状态 = Rejected");
    check(g_sink.lastWriteNative == 42, "原生错误码透传");
    check(XIoDataGroup_valueInt32(group, 12, &iv) && iv == 7,
          "乐观值保留（失败后仍显示写入值，读回以后续采集为准）");
    XMemoryLink_setWriteResult(link, XIoStatus_Ok, 0);

    /* 后续采集把乐观值冲回真值。 */
    check(XMemoryLink_pushBlock(link, 0, frameB, 4), "新帧推入");
    check(waitForCount(&g_sink.blockUpdated, 2, 2000), "新帧通知到达");
    check(XIoDataGroup_valueInt32(group, 12, &iv) && iv == 0,
          "新帧覆盖乐观值（帧 U16@2 = 0）");

    fixEnd(group, link);
}

/* ==================== ⑩ 链路基类缺省槽 + 派生类 _base 分派 ==================== */

/* 最小 XIoLink 子类（测试文件内定义，GUIDE 惯用法与契约自检同款）。 */
XCLASS_DEFINE_BEGING(XChanV4Link)
XCLASS_DEFINE_EXTEND_END(XChanV4Link, XIoLink)

/** @brief 记录型子类：每个槽计数并记参，验证 _base 入口分派到派生实现。 */
typedef struct XChanV4Link {
    XIoLink m_base;            /**< 基类（第一成员）。 */
    int m_bindCount;           /**< Bind 成功次数。 */
    int m_unbindCount;         /**< Unbind 调用次数。 */
    int m_startCount;          /**< Start 成功次数（幂等只计一次）。 */
    int m_stopCount;           /**< Stop 调用次数。 */
    int m_readCount;           /**< Read 受理次数。 */
    int m_writeCount;          /**< Write 受理次数。 */
    int m_cancelCount;         /**< Cancel 调用次数。 */
    int m_schedCount;          /**< SetSchedule 受理次数。 */
    uint16_t m_lastBlockId;    /**< 最近一次槽里看到的块 id。 */
    uint32_t m_lastReqId;      /**< 最近一次槽里看到的请求号。 */
    uint32_t m_lastPeriod;     /**< 最近一次 SetSchedule 的周期。 */
    bool m_lastEnabled;        /**< 最近一次 SetSchedule 的开关。 */
    uint32_t m_period;         /**< BlockPeriod 的返回值。 */
} XChanV4Link;

static bool VChanV4Link_bind(XIoLink* self, uint16_t blockId, const void* native,
                             uint16_t byteLen)
{
    XChanV4Link* l = (XChanV4Link*)self;
    (void)native;
    (void)byteLen;
    if (!l) return false;
    if (blockId != 1) return false;                 /* 只认块 1：可验拒绝分派 */
    ++l->m_bindCount;
    l->m_lastBlockId = blockId;
    return true;
}

static bool VChanV4Link_unbind(XIoLink* self, uint16_t blockId)
{
    XChanV4Link* l = (XChanV4Link*)self;
    if (!l) return false;
    ++l->m_unbindCount;
    l->m_lastBlockId = blockId;
    return blockId == 1;                            /* 只有块 1 登记过 */
}

static bool VChanV4Link_start(XIoLink* self)
{
    XChanV4Link* l = (XChanV4Link*)self;
    if (!l) return false;
    if (l->m_startCount == 0) ++l->m_startCount;    /* 幂等：只计第一次 */
    return true;
}

static void VChanV4Link_stop(XIoLink* self)
{
    XChanV4Link* l = (XChanV4Link*)self;
    if (!l) return;
    ++l->m_stopCount;
}

static bool VChanV4Link_read(XIoLink* self, uint32_t reqId, uint16_t blockId)
{
    XChanV4Link* l = (XChanV4Link*)self;
    if (!l) return false;
    ++l->m_readCount;
    l->m_lastReqId = reqId;
    l->m_lastBlockId = blockId;
    return true;
}

static bool VChanV4Link_write(XIoLink* self, uint32_t reqId, const XIoWriteData* data)
{
    XChanV4Link* l = (XChanV4Link*)self;
    if (!l || !data) return false;
    ++l->m_writeCount;
    l->m_lastReqId = reqId;
    l->m_lastBlockId = data->m_blockId;
    return true;
}

static void VChanV4Link_cancel(XIoLink* self, uint32_t reqId)
{
    XChanV4Link* l = (XChanV4Link*)self;
    if (!l) return;
    ++l->m_cancelCount;
    l->m_lastReqId = reqId;
}

static bool VChanV4Link_setSchedule(XIoLink* self, uint16_t blockId, uint32_t periodMs,
                                    bool enabled)
{
    XChanV4Link* l = (XChanV4Link*)self;
    if (!l) return false;
    ++l->m_schedCount;
    l->m_lastBlockId = blockId;
    l->m_lastPeriod = periodMs;
    l->m_lastEnabled = enabled;
    return true;
}

static uint32_t VChanV4Link_blockPeriod(const XIoLink* self, uint16_t blockId)
{
    const XChanV4Link* l = (const XChanV4Link*)self;
    (void)blockId;
    return l ? l->m_period : 0u;
}

static XVtable* XChanV4Link_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XChanV4Link)
    XVTABLE_INHERIT_XCLASS(XIoLink);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Bind, VChanV4Link_bind);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Unbind, VChanV4Link_unbind);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Start, VChanV4Link_start);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Stop, VChanV4Link_stop);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Read, VChanV4Link_read);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Write, VChanV4Link_write);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Cancel, VChanV4Link_cancel);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_SetSchedule, VChanV4Link_setSchedule);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_BlockPeriod, VChanV4Link_blockPeriod);
    XCLASS_SHOW_SIZE_DEFAULT(XChanV4Link);
    return XVTABLE_DEFAULT;
}

/** @brief 栈上构造派生链路（清零 + 基段 init + 挂虚表）。 */
static void chanV4LinkInit(XChanV4Link* l)
{
    memset(l, 0, sizeof(*l));
    XIoLink_init(&l->m_base);
    XClassGetVtable(l) = XChanV4Link_class_init();
}

static void test_link_base_defaults(void)
{
    XIoLink base;
    XIoWriteData wd;
    uint8_t bytes[2] = { 0x00, 0x00 };

    printf("-- ⑩a 链路基类缺省槽 --\n");
    memset(&wd, 0, sizeof(wd));
    wd.m_blockId = 0;
    wd.m_bitOffset = 0;
    wd.m_bitLength = 16;
    wd.m_data = bytes;
    wd.m_len = 2;

    XIoLink_init(&base);
    check(!XIoLink_bind_base(&base, 0, (const void*)1, 4), "缺省 Bind 返回 false");
    check(!XIoLink_unbind_base(&base, 0), "缺省 Unbind 返回 false");
    check(!XIoLink_read_base(&base, 1, 0), "缺省 Read 返回 false");
    check(!XIoLink_write_base(&base, 1, &wd), "缺省 Write 返回 false");
    check(!XIoLink_setSchedule_base(&base, 0, 100, true), "缺省 SetSchedule 返回 false");
    check(XIoLink_blockPeriod_base(&base, 0) == 0, "缺省 BlockPeriod 返回 0");
    check(XIoLink_start_base(&base), "缺省 Start 返回 true");
    XIoLink_cancel_base(&base, 1);
    check(true, "缺省 Cancel 不崩溃");
    XIoLink_stop_base(&base);
    check(true, "缺省 Stop 不崩溃");
    XClassDeinit((XClass*)&base);
    check(true, "基类栈对象 Deinit 收口");
}

static void test_link_derived_dispatch(void)
{
    XChanV4Link l;
    XIoWriteData wd;
    uint8_t bytes[2] = { 0xAB, 0xCD };

    printf("-- ⑩b 派生链路 _base 分派 --\n");
    memset(&wd, 0, sizeof(wd));
    wd.m_blockId = 1;
    wd.m_bitOffset = 0;
    wd.m_bitLength = 16;
    wd.m_data = bytes;
    wd.m_len = 2;

    chanV4LinkInit(&l);
    check(XIoLink_bind_base(&l.m_base, 1, (const void*)1, 4) && l.m_bindCount == 1,
          "Bind 分派到派生实现（计数 1）");
    check(l.m_lastBlockId == 1, "派生槽收到块 id");
    check(!XIoLink_bind_base(&l.m_base, 2, (const void*)2, 4) && l.m_bindCount == 1,
          "派生 Bind 的拒绝逻辑生效（只认块 1）");
    check(XIoLink_unbind_base(&l.m_base, 1) && l.m_unbindCount == 1,
          "Unbind 分派：已登记块 true");
    check(!XIoLink_unbind_base(&l.m_base, 42), "Unbind 分派：未知块 false");
    check(XIoLink_read_base(&l.m_base, 9, 1) && l.m_readCount == 1 && l.m_lastReqId == 9,
          "Read 分派并带请求号");
    check(XIoLink_write_base(&l.m_base, 8, &wd) && l.m_writeCount == 1 &&
          l.m_lastReqId == 8 && l.m_lastBlockId == 1,
          "Write 分派并收到写单元");
    l.m_period = 250;
    check(XIoLink_blockPeriod_base(&l.m_base, 1) == 250, "BlockPeriod 分派到派生返回值");
    check(XIoLink_setSchedule_base(&l.m_base, 1, 500, true) && l.m_schedCount == 1 &&
          l.m_lastPeriod == 500 && l.m_lastEnabled,
          "SetSchedule 分派并收到周期/开关");
    check(XIoLink_start_base(&l.m_base) && l.m_startCount == 1, "Start 分派（计数 1）");
    check(XIoLink_start_base(&l.m_base) && l.m_startCount == 1,
          "Start 幂等（重复调不重复计数）");
    XIoLink_cancel_base(&l.m_base, 8);
    check(l.m_cancelCount == 1 && l.m_lastReqId == 8, "Cancel 分派并带请求号");
    XIoLink_stop_base(&l.m_base);
    check(l.m_stopCount == 1, "Stop 分派");
    XClassDeinit((XClass*)&l);
    check(true, "派生链路栈对象 Deinit 收口");
}

static void test_memory_link_api(void)
{
    XMemoryLink* ml = NULL;
    XIoWriteData wd;
    XIoWriteData hdr;
    uint8_t bytes[2] = { 0xAB, 0xCD };
    uint8_t buf[8];
    const uint8_t patch[2] = { 0x11, 0x22 };

    printf("-- ⑩c XMemoryLink（进程内假链路）API 面 --\n");
    memset(&wd, 0, sizeof(wd));
    wd.m_blockId = 0;
    wd.m_bitOffset = 0;
    wd.m_bitLength = 16;
    wd.m_data = bytes;
    wd.m_len = 2;

    ml = XMemoryLink_create();
    check(ml != NULL, "内存链路创建");
    if (!ml) return;

    check(XIoLink_start_base((XIoLink*)ml), "内存链路 Start 成功");
    check(!XIoLink_unbind_base((XIoLink*)ml, 0), "未登记块 Unbind false");
    check(XIoLink_bind_base((XIoLink*)ml, 0, (const void*)1, 4), "Bind 登记成功");
    check(!XIoLink_bind_base((XIoLink*)ml, 0, (const void*)1, 4), "重复 Bind 被拒");
    check(XMemoryLink_blockBytes(ml, 0, 0, buf, sizeof(buf)) == 4,
          "登记后块缓冲可读（4 字节窗口）");
    check(XMemoryLink_blockBytes(ml, 9, 0, buf, sizeof(buf)) == 0, "未知块读缓冲 0");

    check(!XMemoryLink_pushBlock(ml, 9, buf, 4), "未知块推帧被拒");
    check(!XMemoryLink_pushBlock(ml, 0, buf, 3), "长度不符推帧被拒");
    check(XMemoryLink_pushBlock(ml, 0, buf, 4), "长度匹配推帧成功");

    check(XMemoryLink_setBlockBytes(ml, 0, 1, patch, 2), "改写缓冲段成功");
    check(XMemoryLink_blockBytes(ml, 0, 0, buf, sizeof(buf)) == 4 &&
          buf[1] == 0x11 && buf[2] == 0x22,
          "缓冲段改写生效（偏移 1 起 2 字节）");
    check(!XMemoryLink_setBlockBytes(ml, 0, 3, patch, 2), "越界改写被拒");
    check(!XMemoryLink_setBlockBytes(ml, 7, 0, patch, 2), "未知块改写被拒");

    check(XMemoryLink_writeCount(ml) == 0, "初始写计数 0");
    check(!XMemoryLink_writeAt(ml, 0, &hdr, buf, sizeof(buf)), "无记录时取写失败");
    check(XIoLink_write_base((XIoLink*)ml, 5, &wd), "直调 Write 槽受理");
    check(XMemoryLink_writeCount(ml) == 1, "写计数 1");
    check(XMemoryLink_writeAt(ml, 0, &hdr, buf, sizeof(buf)) &&
          hdr.m_blockId == 0 && hdr.m_len == 2 &&
          buf[0] == 0xAB && buf[1] == 0xCD,
          "写记录头与数据副本一致");
    XMemoryLink_clearWrites(ml);
    check(XMemoryLink_writeCount(ml) == 0, "清空后写计数归 0");
    check(XMemoryLink_inFlightCount(ml) == 0, "无在途（当场完成）");

    /* 回读开关：写同时拷回读缓冲（模拟设备回读）。 */
    XMemoryLink_setWriteEcho(ml, true);
    check(XIoLink_write_base((XIoLink*)ml, 6, &wd), "回读开的写受理");
    check(XMemoryLink_blockBytes(ml, 0, 0, buf, sizeof(buf)) == 4 &&
          buf[0] == 0xAB && buf[1] == 0xCD,
          "回读开：写入拷回读缓冲");
    XMemoryLink_setWriteEcho(ml, false);

    XClassDelete((XClass*)ml);
}

/* ==================== 主入口 ==================== */

/**
 * @brief 跑全部用例。
 * @return 失败用例数（0 = 全绿）。
 */
int XIoDataTest_run(void)
{
    XCoreApplication* app;
    bool owned = false;

    g_pass = 0;
    g_fail = 0;

    app = XCoreApplication_instance();
    if (!app) {
        app = XCoreApplication_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, 0, NULL);
        owned = true;
    }

    printf("=== XIoData 第 4 代核心回归测试 ===\n");
    /* [紧凑布局锁 2026-12-11] 描述用位域 + union 压到 24 字节（x64；
     * ARM 4 对齐可能 20）。头里的负数组断言已在编译期锁住同类改动，
     * 这里再给回归输出一条可观测证据。 */
    check(sizeof(XIoDataDesc) <= 24u,
          "XIoDataDesc 紧凑布局 ≤ 24 字节（位域 + union）");

    printf("-- ① XIoCodec 编解码（向量/标度/位域/互逆） --\n");
    test_codec_byteCount();
    test_codec_descValid_ok();
    test_codec_descValid_bad();
    test_codec_decode_1byte();
    test_codec_decode_2byte();
    test_codec_decode_4byte();
    test_codec_decode_8byte();
    test_codec_decode_bit_bits();
    test_codec_scale_numden();
    test_codec_scale_factor();
    test_codec_encode_basic();
    test_codec_encode_bits_order();
    test_codec_roundtrip();
    test_codec_fail_no_touch();
    test_codec_names();

    printf("-- ② XIoPoint 点容器 --\n");
    test_point_container();

    printf("-- ③ 声明表与装配 --\n");
    test_table_queries();
    test_table_valid();
    test_assembly_mount();
    test_assembly_mountPoint();
    test_assembly_unmount();

    printf("-- ④ 块与点生命周期 --\n");
    test_group_blocks();
    test_group_points();

    printf("-- ⑤ 全异步写契约 --\n");
    test_write_async_path();
    test_write_reject_paths();

    printf("-- ⑥ 数据流入只有事件 --\n");
    test_data_in_events();

    printf("-- ⑦ 质量单一口径 --\n");
    test_quality_rules();

    printf("-- ⑧ 显式读与取消 --\n");
    test_read_and_cancel();

    printf("-- ⑨ 写的乐观更新与编码一致性 --\n");
    test_write_optimistic_encode();

    printf("-- ⑩ 链路基类与派生 --\n");
    test_link_base_defaults();
    test_link_derived_dispatch();
    test_memory_link_api();

    printf("\n===== XIoDataTest: %d passed, %d failed =====\n", g_pass, g_fail);
    fflush(stdout);
    if (owned) XClassDelete((XClass*)app);
    return g_fail;
}

/**
 * @brief 测试命令包装（与旧文件同款：打印总述，退出码语义同 run）。
 * @param data 命令参数（未用）。
 * @return 无。
 */
void XIoDataTest(XVariant* data)
{
    const int fails = XIoDataTest_run();
    (void)data;
    printf("=== XIoDataTest: %s（失败 %d 项）===\n", fails == 0 ? "PASS" : "FAIL", fails);
    fflush(stdout);
}

#else /* !XINDUSTRY_ON || !XINDUSTRY_CHANNEL_ON */

int XIoDataTest_run(void)
{
    printf("XIoDataTest: XINDUSTRY/XCHANNEL 未启用，跳过\n");
    return 0;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON */
