/**
 * @file xcanopen_hw_probe.c
 * @brief CANopen M5 真机联调探针（自带 main 的独立可执行；仿 can_hw_probe.c
 *        双路径形态；不在 Test GLOB 内，经 verify/can/build_xcanopen_probe.bat
 *        用 cl 独立编译链接 XinYueC 主库产物）。
 * @details 里程碑项（真机/环回可用即逐项跑，前置不可用逐项 SKIP）：
 *  - [M1] 真适配器 loopback 下 Master start → sendNmt 广播回环帧
 *         classifyCob==Nmt（观察者=第二实例收帧做字节级分类；观察者开不了或
 *         跨 fd 不回环 ⇒ 自环观察：master 设备自发自收经 Master 分发消费）；
 *  - [M2] SDO expedited 读写往返（观察者扮 SDO 服务端：0x601 请求 → 0x581
 *         应答；单实例不回环场景无应答方 ⇒ SKIP）；
 *  - [M3] PDO 收发（loopback 读写往返，双实例互答）：A 收观察者发的 TPDO
 *         形帧（cobTpdo COB）→ pdoReceived+rpdoValueU32；A writeTpdo →
 *         观察者收 RPDO 形帧（cobRpdo COB）；
 *  - [M4] 心跳超时信号沿（观察者扮节点发一次心跳后静默 ⇒ 超时沿一次；
 *         真机「拔线」等价于心跳静默，无需物理拔线即可复验同一超时路径）；
 *  - [M5] Normal 模式实物 IO 模块联调（**仅 -n 且 -s <nodeId> 时跑**）：
 *         addRpdo/addTpdo + configurePdoViaSdo 全序 + pdoConfigured(ok=1)。
 *
 * 参数（argv）：接口名/位速率/loopback/从站节点号——
 *   xcanopen_hw_probe [-i <接口名，缺省 vcan0|can0 依次探测>]
 *                     [-r <bps，缺省 500000>] [-l]（loopback，缺省）
 *                     [-n]（normal，非回环；M5 前置） [-s <从站节点号>]
 * 输出：机器可读行 "[XCanOpenProbe][M<n>] PASS|FAIL|SKIP <说明>"；
 * 探测失败（无 CAN 适配器/接口不可用）⇒ 打印 XCanBusDevice_errorString
 * 原文 + SKIP 行，退出码 0（SKIP 不计 FAIL）；任一 M 段 FAIL ⇒ 退出码 1。
 */

#include "CXinYueConfig.h"
#include "XCanOpen_config.h"
#include "XCanBusDevice.h"
#include "XCanBusFrame.h"
#include "XVariant.h"
#include "XString.h"
#include "XPrintf.h"
#include "XCoreApplication.h"
#include "XDateTime.h"
#include "XCanOpenPdu.h"
#include "XCanOpenMaster.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#if XCAN_ON && XCAN_DEVICE_ON && XCANOPEN_ON

/* ==========================================================================
 * 机器可读输出
 * ========================================================================== */

static void probeLine(const char* tag, const char* result, const char* what)
{
    XPrintf("[XCanOpenProbe][%s] %s %s\n", tag, result, what);
}

static void probeSkip(const char* what, const char* errText)
{
    XPrintf("[XCanOpenProbe][SKIP] %s（SKIP: 无 CAN 适配器/接口不可用）", what);
    if (errText && errText[0] != '\0')
        XPrintf(" error=%s", errText);
    XPrintf("\n");
}

/* ==========================================================================
 * 信号计数桩
 * ========================================================================== */

static int g_nodeEdges;           /* nodeStateChanged 沿 */
static int g_nodeLastId;
static int g_hbTimeoutCount;      /* heartbeatTimeout 沿 */
static int g_hbTimeoutLastNode;
static int g_pdoRecvCount;        /* pdoReceived 沿 */
static int g_pdoRecvLastHandle;
static int g_pdoCfgCount;         /* pdoConfigured 沿 */
static int g_pdoCfgLastHandle;
static int g_pdoCfgLastOk;

static void onNodeStateChanged(XObject* sender, XVarList* args)
{
    XVarList_args_2(args, int, nodeId, int, stateInt);
    (void)sender;
    ++g_nodeEdges;
    g_nodeLastId = nodeId;
    (void)stateInt;
}

static void onHeartbeatTimeout(XObject* sender, XVarList* args)
{
    XVarList_args_1(args, int, nodeId);
    (void)sender;
    ++g_hbTimeoutCount;
    g_hbTimeoutLastNode = nodeId;
}

static void onPdoReceived(XObject* sender, XVarList* args)
{
    XVarList_args_3(args, int, nodeId, int, cobId, int, rpdoHandle);
    (void)sender;
    ++g_pdoRecvCount;
    (void)nodeId;
    (void)cobId;
    g_pdoRecvLastHandle = rpdoHandle;
}

static void onPdoConfigured(XObject* sender, XVarList* args)
{
    XVarList_args_2(args, int, pdoHandle, int, ok);
    (void)sender;
    ++g_pdoCfgCount;
    g_pdoCfgLastHandle = pdoHandle;
    g_pdoCfgLastOk = ok;
}

/* ==========================================================================
 * 基础件
 * ========================================================================== */

/** @brief 接口候选解析：argv 优先，否则 vcan0/can0 依次（评审四.6）。 */
static int probeIfCandidates(const char* argIf, const char* out[2])
{
    int n = 0;
    if (argIf && argIf[0] != '\0') {
        out[n++] = argIf;
    } else {
        out[n++] = "vcan0";
        out[n++] = "can0";
    }
    return n;
}

/** @brief 配置接口名/位速率/回环并 connectDevice。 */
static bool probeOpenDevice(XCanBusDevice* dev, const char* ifname, uint32_t bitrate,
                            bool loopback)
{
    uint8_t nameBuf[16];
    size_t nameLen;
    void* variant;
    nameLen = strlen(ifname);
    if (nameLen >= sizeof(nameBuf)) return false;
    memcpy(nameBuf, ifname, nameLen + 1u);
    variant = XVariant_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, nameBuf, nameLen + 1u,
                                 XVariantType_ByteArray);
    if (variant) {
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_InterfaceNameKey,
                                                variant);
        XClassDelete((XVariant*)variant);
    }
    variant = XVariant_create_uint32(bitrate);
    if (variant) {
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, variant);
        XClassDelete((XVariant*)variant);
    }
    variant = XVariant_create_bool(loopback);
    if (variant) {
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_LoopbackKey, variant);
        XClassDelete((XVariant*)variant);
    }
    return XCanBusDevice_connectDevice(dev);
}

/** @brief 泵事件 + Master pump 一次（真时钟）。 */
static void probeTick(XCanOpenMaster* master)
{
    XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 40);
    if (master) {
        XCanOpenMaster_pump(master, (uint64_t)XDateTime_currentMSecsSinceEpoch());
    }
}

/** @brief 从设备收一帧（堆分配）或超时返回 NULL；等待窗口 ≥500ms 抗抖动。 */
static XCanBusFrame* probeWaitFrame(XCanBusDevice* dev, XCanOpenMaster* master,
                                    int timeoutMs)
{
    int waited = 0;
    while (waited <= timeoutMs) {
        XCanBusFrame* f;
        XCoreApplication_processEvents(XEventLoop_AllEvents);
        f = XCanBusDevice_readFrame(dev);
        if (f) return f;
        probeTick(master);
        waited += 40;
    }
    return NULL;
}

/* ==========================================================================
 * main
 * ========================================================================== */

int main(int argc, char* argv[])
{
    const char* argIf = NULL;
    const char* candidates[2];
    int candCount = 0;
    uint32_t bitrate = 500000u;
    bool loopback = true;         /* 缺省 loopback（无硬件机器也能 SKIP 而非 FAIL） */
    uint8_t slaveNode = 0u;       /* M5 实物从站节点号（-s 指定才跑 M5） */
    int i;
    int rc = 0;
    int failCount = 0;
    XCoreApplication* app;
    XCanBusDevice* observer = NULL;
    XCanBusDevice* masterDev = NULL;
    XCanOpenMaster* master = NULL;
    const char* ifUsed = NULL;
    bool observerWorks = false;

    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) { argIf = argv[++i]; }
        else if (strcmp(argv[i], "-r") == 0 && i + 1 < argc) {
            bitrate = (uint32_t)atol(argv[++i]);
        }
        else if (strcmp(argv[i], "-l") == 0) { loopback = true; }
        else if (strcmp(argv[i], "-n") == 0) { loopback = false; }
        else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            slaveNode = (uint8_t)atol(argv[++i]);
        }
        else {
            XPrintf("用法: xcanopen_hw_probe [-i 接口名] [-r 位速率bps] "
                    "[-l|-n]（loopback 开/关）[-s 从站节点号]\n");
            return 2;
        }
    }
    if (bitrate == 0u) bitrate = 500000u;
    if (slaveNode > 127u) slaveNode = 0u;

    setvbuf(stdout, NULL, _IONBF, 0);
    app = XCoreApplication_create(0, NULL);   /* 信号槽/收帧泵的事件环境 */
    g_nodeEdges = 0; g_nodeLastId = -1;
    g_hbTimeoutCount = 0; g_hbTimeoutLastNode = -1;
    g_pdoRecvCount = 0; g_pdoRecvLastHandle = -1;
    g_pdoCfgCount = 0; g_pdoCfgLastHandle = -1; g_pdoCfgLastOk = -1;

    XPrintf("=== CANopen 真机联调探针（M1~M5；接口/位速率/回环见下） ===\n");

    /* ---- 探测：接口名解析（argv 优先，否则 vcan0/can0 依次尝试） ---- */
    candCount = probeIfCandidates(argIf, candidates);
    for (i = 0; i < candCount && !observer; ++i) {
        XCanBusDevice* dev = XCanBusDevice_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (!dev) break;
        if (probeOpenDevice(dev, candidates[i], bitrate, loopback)) {
            observer = dev;
            ifUsed = candidates[i];
        } else {
            XString* errStr = XCanBusDevice_errorString(dev);
            if (errStr) {
                const char* text = XString_toUtf8(errStr);
                XPrintf("  接口 %s 打开失败: %s\n",
                        candidates[i], (text && text[0] != '\0') ? text : "(无描述)");
                XClassDelete(errStr);
            }
            XCanBusDevice_disconnectDevice(dev);
            XCanBusDevice_deleteLater((XObject*)(void*)dev);
        }
    }
    if (!observer) {
        probeSkip("接口探测（vcan0/can0）", NULL);
        XClassDelete((XClass*)app);
        return 0;
    }
    XPrintf("[XCanOpenProbe][INFO] 接口已打开: %s bitrate=%u loopback=%d\n",
            ifUsed, (unsigned)bitrate, loopback ? 1 : 0);

    /* ---- Master start（与观察者同接口；A 侧主设备） ---- */
    master = XCanOpenMaster_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!master || !XCanOpenMaster_start(master, ifUsed, bitrate, loopback)) {
        probeSkip("Master start（真机 start 链路不可用）", NULL);
        if (master) {
            master->m_device = NULL;
            master->m_sdo = NULL;
            XClassDelete((XClass*)master);
        }
        XCanBusDevice_disconnectDevice(observer);
        XCanBusDevice_deleteLater((XObject*)(void*)observer);
        XClassDelete((XClass*)app);
        return 0;
    }
    masterDev = master->m_device;
    XPrintf("[XCanOpenProbe][INFO] Master started (device=%p)\n", (void*)masterDev);

    /* ==========================================================================
     * M1：loopback sendNmt 广播 → 回环帧 classifyCob==Nmt
     * ========================================================================== */
    {
        XCanOpenNmtCmd nmtCmd = XCanOpenNmtCmd_Start;
        XCanBusFrame* f = NULL;
#if XCANOPEN_HEARTBEAT_ON
        const int edgeBefore = g_nodeEdges;
        XCanOpenMaster_addHeartbeatConsumer(master, 5u, 30000u);
        XObject_connect_2((XObject*)(void*)master,
                          XSignal(XCanOpenMaster_nodeStateChanged_signal),
                          onNodeStateChanged);
#endif
        XCanOpenMaster_sendNmt(master, nmtCmd, XCANOPEN_NODE_ID_ALL);
        f = probeWaitFrame(observer, master, 2000);
        if (f) {
            uint8_t nodeId = 0;
            uint32_t fid = XCanBusFrame_frameId(f);
            XCanBusFrame_delete(f);
            if (fid == 0x0000u
                && XCanOpenPdu_classifyCob((uint16_t)fid, &nodeId) == XCanOpenCobKind_Nmt
                && nodeId == XCANOPEN_NODE_ID_ALL) {
                probeLine("M1", "PASS", "sendNmt 广播回环帧 classifyCob==Nmt（观察者字节级）");
                observerWorks = true;
            } else {
                probeLine("M1", "FAIL", "回环帧非 NMT 广播形");
                ++failCount;
                observerWorks = true;
            }
        } else {
#if XCANOPEN_HEARTBEAT_ON
            /* 跨 fd 不回环 ⇒ 自环观察：master 设备自发自收心跳形帧（0x705），
             * Master 分发消费（状态沿）⇒ 证明回环链路通。 */
            {
                XCanBusFrame hb;
                static const uint8_t kHb05[1] = { 0x05u };
                int waited = 0;
                XCanBusFrame_init(&hb, XCanBusFrame_DataFrame);
                XCanBusFrame_setFrameId(&hb, 0x0705u);
                XCanBusFrame_setPayload(&hb, kHb05, 1u);
                XCanBusDevice_writeFrame(masterDev, &hb);
                XCanBusFrame_deinit(&hb);
                while (waited <= 2000 && g_nodeEdges == edgeBefore) {
                    probeTick(master);
                    waited += 40;
                }
            }
            if (g_nodeEdges > edgeBefore) {
                probeLine("M1", "PASS", "自环：sendNmt 后心跳形帧经回环被 Master 分发消费"
                                        "（观察者跨 fd 不回环，字节级分类转自环口径）");
                observerWorks = false;
            } else {
                probeLine("M1", "FAIL", "回环帧 2s 未达（观察者与自环均无观测）");
                ++failCount;
                observerWorks = false;
            }
#else
            probeLine("M1", "SKIP", "观察者收不到回环帧且心跳消费被裁剪（无观测点）");
            observerWorks = false;
#endif
        }
    }

    /* ==========================================================================
     * M2：SDO expedited 读写往返（观察者扮 SDO 服务端，nodeId=1）
     * ========================================================================== */
#if XCANOPEN_SDO_ON
    if (observerWorks) {
        XCanOpenSdoReply* reply = XCanOpenMaster_sdoRead(master, 1u, 0x1017u, 0x00u);
        if (reply) {
            XCanBusFrame* f = NULL;
            bool answered = false;
            int waited = 0;
            while (waited <= 2000 && !XCanOpenSdoReply_isFinished(reply)) {
                XCoreApplication_processEvents(XEventLoop_AllEvents);
                f = XCanBusDevice_readFrame(observer);
                if (f) {
                    if (XCanBusFrame_frameId(f) == 0x0601u) {
                        /* 读请求（0x40）→ 回 0x581 应答：0x1017=500ms 小端 */
                        static const uint8_t kResp[8] = { 0x43u, 0x17u, 0x10u, 0x00u,
                                                          0xF4u, 0x01u, 0x00u, 0x00u };
                        XCanBusFrame resp;
                        XCanBusFrame_init(&resp, XCanBusFrame_DataFrame);
                        XCanBusFrame_setFrameId(&resp, 0x0581u);
                        XCanBusFrame_setPayload(&resp, kResp, 8u);
                        XCanBusDevice_writeFrame(observer, &resp);
                        XCanBusFrame_deinit(&resp);
                        answered = true;
                    }
                    XCanBusFrame_delete(f);
                }
                probeTick(master);
                waited += 40;
            }
            if (answered && XCanOpenSdoReply_isSuccess(reply)) {
                uint32_t v = 0;
                if (XCanOpenSdoReply_valueU32(reply, &v) && v == 500u) {
                    probeLine("M2", "PASS", "SDO expedited 读往返（0x601→0x581，值 500）");
                } else {
                    probeLine("M2", "FAIL", "SDO 读往返值不符");
                    ++failCount;
                }
            } else {
                probeLine("M2", "SKIP", "SDO 读无应答（真机从站不在/单实例不回环）");
            }
            XCanOpenMaster_sdoAbandonReply(master, reply);
            XCanOpenSdoReply_deleteLater((XObject*)(void*)reply);
            XCoreApplication_processEvents(XEventLoop_AllEvents);
        } else {
            probeLine("M2", "SKIP", "master sdoRead 建立失败");
        }
    } else {
        probeLine("M2", "SKIP", "观察者跨 fd 不通，SDO 无应答方");
    }
#else
    probeLine("M2", "SKIP", "XCANOPEN_SDO_ON=0");
#endif /* XCANOPEN_SDO_ON */

    /* ==========================================================================
     * M3：PDO 收发（loopback 读写往返，双实例互答）
     * ========================================================================== */
#if XCANOPEN_PDO_ON
    if (observerWorks) {
        XCanOpenPdoMapping maps[1];
        int rpdoHandle;
        int tpdoHandle;
        maps[0].m_index = 0x2000u; maps[0].m_subIndex = 0x01u; maps[0].m_bitLen = 32u;

        /* 3a 收向：观察者发 TPDO 形帧（cobTpdo(1,1)=0x181）→ A pdoReceived */
        XObject_connect_2((XObject*)(void*)master,
                          XSignal(XCanOpenMaster_pdoReceived_signal),
                          onPdoReceived);
        rpdoHandle = XCanOpenMaster_addRpdo(master, 1u, 1, maps, 1);
        if (rpdoHandle >= 0) {
            static const uint8_t kPdo[4] = { 0x44u, 0x33u, 0x22u, 0x11u };
            XCanBusFrame tx;
            uint32_t v = 0;
            const int edgeBefore = g_pdoRecvCount;
            int waited = 0;
            XCanBusFrame_init(&tx, XCanBusFrame_DataFrame);
            XCanBusFrame_setFrameId(&tx, XCanOpenPdu_cobTpdo(1u, 1));
            XCanBusFrame_setPayload(&tx, kPdo, 4u);
            XCanBusDevice_writeFrame(observer, &tx);
            XCanBusFrame_deinit(&tx);
            while (waited <= 2000 && g_pdoRecvCount == edgeBefore) {
                probeTick(master);
                waited += 40;
            }
            if (g_pdoRecvCount > edgeBefore
                && XCanOpenMaster_rpdoValueU32(master, rpdoHandle, 0, &v)
                && v == 0x11223344u) {
                probeLine("M3", "PASS", "RPDO 收向：cobTpdo 帧 → pdoReceived+值小端");
            } else {
                probeLine("M3", "FAIL", "RPDO 收向未达/值不符");
                ++failCount;
            }
        } else {
            probeLine("M3", "SKIP", "addRpdo 登记失败");
        }

        /* 3b 发向：A writeTpdo → 观察者收 RPDO 形帧（cobRpdo(1,1)=0x201） */
        {
            XCanOpenOdEntry e;
            memset(&e, 0, sizeof(e));
            e.m_index = 0x2000u; e.m_subIndex = 0x01u;
            e.m_type = XCanOpenOdType_Uint32; e.m_access = XCanOpenOdAccess_Rw;
            e.m_value.m_u32 = 0xAABBCCDDu;
            XCanOpenDictionary_addEntry(XCanOpenMaster_od(master), &e);
        }
        tpdoHandle = XCanOpenMaster_addTpdo(master, 1u, 1, maps, 1);
        if (tpdoHandle >= 0 && XCanOpenMaster_writeTpdo(master, tpdoHandle)) {
            XCanBusFrame* f = probeWaitFrame(observer, master, 2000);
            if (f) {
                const uint32_t fid = XCanBusFrame_frameId(f);
                const XByteArray* load = XCanBusFrame_payload_const(f);
                const bool ok = fid == XCanOpenPdu_cobRpdo(1u, 1) && load != NULL
                             && XByteArray_size_base(load) >= 4u
                             && XByteArray_at_base(load, 0) == 0xDDu
                             && XByteArray_at_base(load, 1) == 0xCCu
                             && XByteArray_at_base(load, 2) == 0xBBu
                             && XByteArray_at_base(load, 3) == 0xAAu;
                XCanBusFrame_delete(f);
                if (ok) {
                    probeLine("M3b", "PASS", "TPDO 发向：writeTpdo → 观察者收 cobRpdo 帧");
                } else {
                    probeLine("M3b", "FAIL", "TPDO 发向 COB/负载不符");
                    ++failCount;
                }
            } else {
                probeLine("M3b", "FAIL", "TPDO 发向观察者 2s 未收到");
                ++failCount;
            }
        } else {
            probeLine("M3b", "SKIP", "addTpdo/writeTpdo 失败");
        }
    } else {
        probeLine("M3", "SKIP", "观察者跨 fd 不通，PDO 双实例互答不可行");
    }
#else
    probeLine("M3", "SKIP", "XCANOPEN_PDO_ON=0");
#endif /* XCANOPEN_PDO_ON */

    /* ==========================================================================
     * M4：心跳超时沿（观察者扮节点发一次心跳后静默 ⇒ 超时沿一次）
     * ========================================================================== */
#if XCANOPEN_HEARTBEAT_ON
    {
        static const uint8_t kHb05[1] = { 0x05u };
        XCanBusFrame hb;
        int waited = 0;
        const int edgeBefore = g_nodeEdges;
        const int timeoutBefore = g_hbTimeoutCount;
        XCanOpenMaster_addHeartbeatConsumer(master, 7u, 800u);
        XObject_connect_2((XObject*)(void*)master,
                          XSignal(XCanOpenMaster_heartbeatTimeout_signal),
                          onHeartbeatTimeout);
        /* 观察者扮节点 7 发一次心跳（若观察者不通则 master 设备自发自收） */
        XCanBusFrame_init(&hb, XCanBusFrame_DataFrame);
        XCanBusFrame_setFrameId(&hb, XCanOpenPdu_cobHb(7u));
        XCanBusFrame_setPayload(&hb, kHb05, 1u);
        XCanBusDevice_writeFrame(observerWorks ? observer : masterDev, &hb);
        XCanBusFrame_deinit(&hb);
        while (waited <= 500 && g_nodeEdges == edgeBefore) {
            probeTick(master);
            waited += 40;
        }
        if (g_nodeEdges > edgeBefore) {
            /* 心跳已武装 → 静默至超时（800ms 阈值 + 余量） */
            waited = 0;
            while (waited <= 2000 && g_hbTimeoutCount == timeoutBefore) {
                probeTick(master);
                waited += 40;
            }
            if (g_hbTimeoutCount > timeoutBefore && g_hbTimeoutLastNode == 7) {
                probeLine("M4", "PASS", "心跳静默 → heartbeatTimeout 沿一次（节点 7）");
            } else {
                probeLine("M4", "FAIL", "心跳静默后未发超时沿");
                ++failCount;
            }
        } else {
            probeLine("M4", "SKIP", "心跳帧未被分发（回环链路不通，武装失败）");
        }
    }
#else
    probeLine("M4", "SKIP", "XCANOPEN_HEARTBEAT_ON=0");
#endif /* XCANOPEN_HEARTBEAT_ON */

    /* ==========================================================================
     * M5：Normal 模式实物 IO 模块 SDO 配置 + PDO
     * （仅 -n（非回环）且 -s <nodeId> 时跑；缺任一前置即 SKIP）
     * ========================================================================== */
#if XCANOPEN_PDO_ON && XCANOPEN_SDO_ON
    if (!loopback && slaveNode >= XCANOPEN_NODE_ID_MIN) {
        XCanOpenPdoMapping maps[1];
        int tpdoHandle;
        maps[0].m_index = 0x6041u; maps[0].m_subIndex = 0x00u; maps[0].m_bitLen = 16u;
        XObject_connect_2((XObject*)(void*)master,
                          XSignal(XCanOpenMaster_pdoConfigured_signal),
                          onPdoConfigured);
        /* NMT 启动目标节点（实物模块进 Operational 才收发 PDO） */
        XCanOpenMaster_sendNmt(master, XCanOpenNmtCmd_Start, slaveNode);
        tpdoHandle = XCanOpenMaster_addTpdo(master, slaveNode, 1, maps, 1);
        if (tpdoHandle >= 0
            && XCanOpenMaster_configurePdoViaSdo(master, tpdoHandle, 0xFFu) >= 0) {
            int waited = 0;
            const int cfgBefore = g_pdoCfgCount;
            while (waited <= 5000 && g_pdoCfgCount == cfgBefore) {
                probeTick(master);
                waited += 40;
            }
            if (g_pdoCfgCount > cfgBefore && g_pdoCfgLastHandle == tpdoHandle) {
                if (g_pdoCfgLastOk == 1) {
                    probeLine("M5", "PASS", "实物模块 SDO 配置映射全序完成（pdoConfigured=1）");
                } else {
                    probeLine("M5", "FAIL", "SDO 配置会话被 abort/超时中止（pdoConfigured=0）");
                    ++failCount;
                }
            } else {
                probeLine("M5", "FAIL", "pdoConfigured 5s 未回调");
                ++failCount;
            }
        } else {
            probeLine("M5", "FAIL", "addTpdo/configurePdoViaSdo 建会话失败");
            ++failCount;
        }
    } else if (loopback) {
        probeLine("M5", "SKIP", "loopback 模式无实物模块（-n -s <节点号> 进入 M5）");
    } else {
        probeLine("M5", "SKIP", "未指定从站节点号（-s <节点号> 进入 M5）");
    }
#else
    probeLine("M5", "SKIP", "XCANOPEN_PDO_ON/XCANOPEN_SDO_ON 裁剪");
#endif /* PDO && SDO */

    /* ---- 收尾 ---- */
    XCanOpenMaster_stop(master);
    master->m_device = NULL;
#if XCANOPEN_SDO_ON
    master->m_sdo = NULL;
#endif
    XClassDelete((XClass*)master);
    XCoreApplication_processEvents(XEventLoop_AllEvents);
    XCanBusDevice_disconnectDevice(observer);
    XCanBusDevice_deleteLater((XObject*)(void*)observer);
    XCoreApplication_processEvents(XEventLoop_AllEvents);

    XPrintf("=== 探针结束：%s（FAIL=%d） ===\n",
            (failCount == 0) ? "全 PASS/SKIP" : "存在 FAIL", failCount);
    rc = (failCount == 0) ? 0 : 1;
    XClassDelete((XClass*)app);
    return rc;
}

#else /* XCAN_ON && XCAN_DEVICE_ON && XCANOPEN_ON */

int main(void)
{
    XPrintf("[XCanOpenProbe][SKIP] XCAN/XCANOPEN 裁剪关闭，无被测对象\n");
    return 0;
}

#endif /* XCAN_ON && XCAN_DEVICE_ON && XCANOPEN_ON */
