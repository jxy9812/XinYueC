/**
 * @file XCanOpenMaster.c
 * @brief CANopen 主站组合层实现（对标 XModbusHub）。
 * @details [XProtocol/XCanOpen] 传输挂接：start 自建 XCanBusDevice 实例并
 *          独占（一期不与 XCanIoModule 共享同一设备对象），五实参 connect
 *          framesReceived/errorOccurred（XModbusRtuSerialClient.c:288-298
 *          同款），发送走 XCanBusDevice_writeFrame 异步；无 dispatcher 的
 *          裸环境由 tick 泵兜底抽干接收队列（framesAvailable>0）。
 *
 * @par 帧分发口径（classifyCob 单点归类）
 * SdoTx → SdoClient_processFrame（在途匹配在 SdoClient 内，不匹配即丢弃）；
 * Heartbeat → 节点表状态机（未登记不消费；首帧武装；状态沿发
 * nodeStateChanged；boot-up 0x00 映射 PreOperational 并重武装——CiA301
 * 收到 0x00 = 节点刚重启）；Emcy → parseEmcy + emcyReceived；Tpdo → 按
 * m_rpdos 登记监听 COB（cobTpdo，0x180 基）匹配拆包 + pdoReceived；
 * Nmt/Sync/Rpdo/SdoRx/Time/Unknown 忽略（主站不消费；回环自见帧同口径）。
 *
 * @par configurePdoViaSdo 会话（考察报告3 §3.5 协议序，D10 逐帧断言口径）
 * 步序（Tpdo 为例，comm=0x1800+(n-1)、map=0x1A00+(n-1)；Rpdo 用
 * 0x1400+/0x1600+，COB 写 cobRpdo）：step0 comm sub1=cob|bit31 禁用 →
 * step1 map sub0=0 → step2..(1+count) map sub(1+i)=mapEntry →
 * step(2+count) map sub0=count → step(3+count) comm sub1=cob 启用 →
 * step(4+count) comm sub2=transferType。每步一条 SdoClient_writeU32，
 * Reply finished 槽推进；任一步 abort/超时（!isSuccess）⇒ 会话中止 +
 * pdoConfigured(handle,0)，全序完成 ⇒ pdoConfigured(handle,1)。
 * 会话 Reply 归 Master：setParent(master) 归属（XModbusHub.c:1404 同款）+
 * connect_2 finished 槽；终结路径一律 abandonReply 摘手 → deleteLater。
 *
 * @par stop 在途终态收口（评审四.5）
 * killTimer → 按 nodeId 扫 inflightFind 逐个：inflightTake 摘手出表 →
 * setState(Timeout)（先摘引用再置错不变式；调用方必收 finished，会话
 * Reply 的 finished 槽同步走 abort 收口发 pdoConfigured(handle,0)）→
 * 清会话表 → SdoClient/device 逐个 deleteLater。幂等（未启动空操作）。
 *
 * @par emit 纪律
 * 枚举形参发射侧转 int 局部量打包（XModbusHub.c:3365 口径）；沿语义：
 * nodeStateChanged 同值不发、heartbeatTimeout 静默期不重复（收到新心跳
 * 解除并重新武装）、pdoConfigured 每会话恰好一次。
 */

#include "XCanOpen_config.h"
#if XPROTOCOL_ON
#if XCAN_ON
#if XCANOPEN_ON

#include "XCanOpenMaster.h"
#include "XCanBusFrame.h"
#include "XVariant.h"
#include "XMemory.h"
#include "XDateTime.h"
#include "XPrintf.h"
#include <string.h>

#if XCANOPEN_SDO_ON
#include "XCanOpenSdoClient_Protected.h"
#include "XCanOpenSdoReply_Protected.h"
#endif

// =============== 虚函数与槽前置声明 ===============
static void VXCanOpenMaster_deinit(XCanOpenMaster* master);
static void VXCanOpenMaster_timerEvent(XObject* obj, XTimerEvent* event);
static void VXCanOpenMaster_onFramesReceived(XObject* receiver, XVarList* args);
static void VXCanOpenMaster_onDeviceError(XObject* receiver, XVarList* args);
#if XCANOPEN_SDO_ON
static void VXCanOpenMaster_onSdoReplyFinished(XObject* sender, XVarList* args);
#endif
#if XCANOPEN_PDO_ON
#if XCANOPEN_SDO_ON
static void VXCanOpenMaster_onPdoCfgFinished(XObject* sender, XVarList* args);
#endif

/**
 * @brief 经 SDO 配置映射的进行中会话（值语义存 m_cfgSessions；
 *        布局不进公共头——会话依赖 SDO 通道与协议序，公共头只持容器）。
 */
typedef struct XCanOpenMasterPdoCfg {
    int m_pdoHandle;                           /**< 登记句柄（pdoConfigured 信号原样携带） */
    uint8_t m_isTpdo;                          /**< 1=Tpdo 句柄（写 0x1800/0x1A00）0=Rpdo（0x1400/0x1600） */
    uint8_t m_nodeId;                          /**< 从站节点号（1~127） */
    uint8_t m_pdoNum;                          /**< PDO 编号（1~4） */
    uint16_t m_commCob;                        /**< 写入从站通信参数 sub1 的 COB-ID */
    uint8_t m_transferType;                    /**< 末步写入的传输类型（sub2） */
    uint8_t m_mapCount;                        /**< 映射条数 */
    uint8_t m_step;                            /**< 当前步（0 基） */
    uint8_t m_totalSteps;                      /**< 总步数（=5+mapCount） */
    void* m_reply;                             /**< 当前在途 Reply（借用；SDO 子域开时为 XCanOpenSdoReply*） */
    uint32_t m_mapEntries[XCANOPEN_PDO_MAX_MAPS]; /**< 映射条目值（会话开始时快照） */
} XCanOpenMasterPdoCfg;
#endif /* XCANOPEN_PDO_ON */

static void masterDrainFrames(XCanOpenMaster* master, uint64_t nowMs);
static void masterDispatchFrame(XCanOpenMaster* master, const XCanBusFrame* frame,
                                uint64_t nowMs);

// =============== 类初始化 ===============
XVtable* XCanOpenMaster_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XCanOpenMaster)

    // 继承 XObject
    XVTABLE_INHERIT_XCLASS(XObject);

    // 重载析构与定时器事件（XModbusHub 同款；帧分发经设备信号槽驱动）
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXCanOpenMaster_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXCanOpenMaster_timerEvent);

    XCLASS_SHOW_SIZE_DEFAULT(XCanOpenMaster);
    return XVTABLE_DEFAULT;
}

// =============== 创建/初始化 ===============
XCanOpenMaster* XCanOpenMaster_create_ex(XMemoryType memory)
{
    XCanOpenMaster* master = (XCanOpenMaster*)XMemory_malloc(sizeof(XCanOpenMaster), memory);
    if (master) {
        XCanOpenMaster_init(master);
        Set_Class_Memory(master, memory);
        Set_Class_IsHeap(master, true);
    }
    return master;
}

void XCanOpenMaster_init(XCanOpenMaster* master)
{
    if (!master) return;

    // 初始化基类
    XObject_init((XObject*)master);
    XClassGetVtable(master) = XCanOpenMaster_class_init();

    // 恒在成员
    master->m_device = NULL;
    XCanOpenDictionary_init(&master->m_od);
    master->m_tickTimerId = XTIMER_INVALID_ID;
    master->m_tickMs = 10u;

#if XCANOPEN_SDO_ON
    master->m_sdo = NULL;
#endif
#if XCANOPEN_PDO_ON
    master->m_rpdos = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                        sizeof(XCanOpenMasterRPdo), false);
    master->m_tpdos = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                        sizeof(XCanOpenMasterTPdo), false);
    master->m_cfgSessions = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                              sizeof(XCanOpenMasterPdoCfg), false);
#endif
#if XCANOPEN_HEARTBEAT_ON
    master->m_nodes = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                        sizeof(XCanOpenMasterNode), true);
#endif
#if XCANOPEN_SYNC_ON
    master->m_syncPeriodMs = 0u;
    master->m_syncCounterOverflow = 0u;
    master->m_syncCounter = 0u;
    master->m_lastSyncMs = 0u;
#endif
}

static void VXCanOpenMaster_deinit(XCanOpenMaster* master)
{
    if (!master) return;

    /* 析构前先 stop 兜底（幂等）：杀节拍 + 在途 Reply 终态收口 +
     * SdoClient/device 释放——不留永挂在途引用与僵尸设备。 */
    XCanOpenMaster_stop(master);

    XCanOpenDictionary_deinit(&master->m_od);
#if XCANOPEN_PDO_ON
    if (master->m_rpdos) {
        XClassDelete(master->m_rpdos);
        master->m_rpdos = NULL;
    }
    if (master->m_tpdos) {
        XClassDelete(master->m_tpdos);
        master->m_tpdos = NULL;
    }
    if (master->m_cfgSessions) {
        XClassDelete(master->m_cfgSessions);
        master->m_cfgSessions = NULL;
    }
#endif
#if XCANOPEN_HEARTBEAT_ON
    if (master->m_nodes) {
        XClassDelete(master->m_nodes);
        master->m_nodes = NULL;
    }
#endif

    // 调用基类析构
    XClass_Deinit_Parent(XObject, (XObject*)master);
}

// =============== 发帧辅助 ===============
/**
 * @brief 组帧并经 XCanBusDevice_writeFrame 异步发送（栈帧写后 deinit）。
 * @return 设备在位且已连接且写入成功 true；其余 false
 */
static bool masterSendFrame(XCanOpenMaster* master, uint16_t cobId,
                            const uint8_t* data, uint8_t dlc)
{
    XCanBusFrame frame;
    bool ok;
    if (!master || !master->m_device) return false;
    if (XCanBusDevice_state(master->m_device) != XCanBusDevice_ConnectedState) return false;
    XCanBusFrame_init(&frame, XCanBusFrame_DataFrame);
    XCanBusFrame_setFrameId(&frame, (uint32_t)cobId);
    XCanBusFrame_setPayload(&frame, data, (size_t)dlc);
    ok = XCanBusDevice_writeFrame(master->m_device, &frame);
    XCanBusFrame_deinit(&frame);
    return ok;
}

// =============== 生命周期 ===============
bool XCanOpenMaster_start(XCanOpenMaster* master, const char* interfaceName,
                          uint32_t bitrate, bool loopback)
{
    XCanBusDevice* dev;
    if (!master) return false;
    if (master->m_device) return false; /* 已启动拒绝 */

    dev = XCanBusDevice_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!dev) return false;

    /* 配置键（open 缺省实现消费，XCanBusDevice.c:152-212）：
     * BitRateKey=U32 / LoopbackKey=bool（标量类型，拷贝走 memcpy 安全）；
     * 键不设=设备缺省（bitrate 500000、普通模式、接口名 "can0"）。
     * InterfaceNameKey 一期不传（见下方 242-246 根因注释：ByteArray 打包
     * 会在深拷贝链解引用裸缓冲；设备走缺省接口名）。 */
    if (bitrate != 0u) {
        XVariant* v = XVariant_create_uint32(bitrate);
        if (v) {
            XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, v);
            XClassDelete(v);
        }
    }
    {
        XVariant* v = XVariant_create_bool(loopback);
        if (v) {
            XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_LoopbackKey, v);
            XClassDelete(v);
        }
    }
    /* 接口名不传配置键（2026-12-04）：XVariantType_ByteArray 类型的变体
     * 内部数据是裸字节缓冲，而 ByteArray 的 ops->copy=XClass_copy_base 期望
     * 数据为 XByteArray 对象——setConfigurationParameter 的深拷贝链
     * （XVariant_create_copy→VXVariant_copy）会对裸缓冲解引用“虚表”而 AV。
     * 设备缺省接口名 "can0" 一期够用。 */

    XObject_setParent((XObject*)dev, (XObject*)master);
    master->m_device = dev;

    if (!XCanBusDevice_connectDevice(dev)) {
        XPrintf("XCanOpenMaster: CAN 设备 connectDevice 失败（error=%d 接口=%s）"
                "——主站启动中止\n",
                (int)XCanBusDevice_error(dev),
                (interfaceName && interfaceName[0] != '\0') ? interfaceName : "can0");
        XClassDelete(dev); /* 已建设备就地销毁 */
        master->m_device = NULL;
        return false;
    }

    /* 五实参 connect（槽第一参=receiver=master）：帧到达驱动分发；设备错误留痕 */
    XObject_connect((XObject*)dev, XSignal(XCanBusDevice_framesReceived_signal),
                    (XObject*)master, VXCanOpenMaster_onFramesReceived,
                    XConnectionType_Auto);
    XObject_connect((XObject*)dev, XSignal(XCanBusDevice_errorOccurred_signal),
                    (XObject*)master, VXCanOpenMaster_onDeviceError,
                    XConnectionType_Auto);

#if XCANOPEN_SDO_ON
    /* 组合 SdoClient（拥有）：XCanOpenSdoClient 无 create 系 API，按四件套
     * 惯例就地 malloc+init+标记堆属性（XCanOpenMaster_create_ex 同款）。 */
    master->m_sdo = (XCanOpenSdoClient*)XMemory_malloc(sizeof(XCanOpenSdoClient),
                                                       XCLASS_DEFAULT_MEMORY_TYPE);
    if (master->m_sdo) {
        const bool inited = XCanOpenSdoClient_init(master->m_sdo, dev);
        Set_Class_Memory(master->m_sdo, XCLASS_DEFAULT_MEMORY_TYPE);
        Set_Class_IsHeap(master->m_sdo, true);
        if (!inited) {
            XClassDelete(master->m_sdo);
            master->m_sdo = NULL;
        }
    }
    if (!master->m_sdo) {
        XPrintf("XCanOpenMaster: SdoClient 创建失败——主站启动中止\n");
        XCanBusDevice_disconnectDevice(dev);
        XClassDelete(dev); /* 就地销毁（设备尚未 deleteLater，无二次释放） */
        master->m_device = NULL;
        return false;
    }
#endif

    /* 节拍定时器（缺省 10ms CoarseTimer；注册失败打印留痕——
     * XModbusHub.c:2586-2590 纪律；此处再 fail-closed：没有节拍就没有
     * 活性——SYNC 生产/心跳超时/SDO 超时收口全部依赖 tick） */
    master->m_tickTimerId = XObject_startTimer((XObject*)master,
                                               (uint64_t)master->m_tickMs,
                                               XTimerType_CoarseTimer);
    if (master->m_tickTimerId == XTIMER_INVALID_ID) {
        XPrintf("XCanOpenMaster: 节拍定时器注册失败（间隔 %u ms）——主站启动中止\n",
                (unsigned)master->m_tickMs);
        XCanOpenMaster_stop(master);
        return false;
    }
    return true;
}

void XCanOpenMaster_stop(XCanOpenMaster* master)
{
    if (!master) return;

    /* 1) 节拍先停（防收口过程中 tick 重入） */
    if (master->m_tickTimerId != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)master, master->m_tickTimerId);
        master->m_tickTimerId = XTIMER_INVALID_ID;
    }

#if XCANOPEN_SDO_ON
    /* 2) 在途终态收口（活性契约：在途必有超时收口，stop 即收口点）：
     *    先摘手出表（inflightTake）再 setState(Timeout)——先摘引用再置错
     *    不变式；finished 一次上升沿，调用方必收。会话 Reply 同样在途，
     *    其 finished 槽（onPdoCfgFinished）同步走 abort 收口发
     *    pdoConfigured(handle,0)。 */
    if (master->m_sdo) {
        uint8_t nodeId;
        for (nodeId = XCANOPEN_NODE_ID_MIN; nodeId <= XCANOPEN_NODE_ID_MAX; ++nodeId) {
            XCanOpenSdoReply* reply = XCanOpenSdoClient_inflightFind(master->m_sdo, nodeId);
            if (!reply) continue;
            (void)XCanOpenSdoClient_inflightTake(master->m_sdo, reply);
            XCanOpenSdoReply_setState(reply, XCanOpenSdoReply_State_Timeout);
        }
    }
#endif

#if XCANOPEN_PDO_ON
    /* 3) 会话表清空（各会话 Reply 已在上面的收口里终结并经槽移除；
     *    此处兜底清残）。 */
    if (master->m_cfgSessions) {
        XVector_clear_base((XContainer*)(void*)master->m_cfgSessions);
    }
#endif

#if XCANOPEN_SDO_ON
    /* 4) SdoClient 释放（摘手后的 Reply 全部归调用方，表已空）。 */
    if (master->m_sdo) {
        XObject_deleteLater((XObject*)master->m_sdo);
        master->m_sdo = NULL;
    }
#endif

    /* 5) 设备断链 + 释放（帧分发槽随对象析构失效；迟到的分发事件因
     *    m_device 已置 NULL 在槽内早退）。 */
    if (master->m_device) {
        XCanBusDevice_disconnectDevice(master->m_device);
        XObject_deleteLater((XObject*)master->m_device);
        master->m_device = NULL;
    }

#if XCANOPEN_SYNC_ON
    /* 6) SYNC 对拍复位（配置保留；重启后下一拍即重新对拍生产）。 */
    master->m_lastSyncMs = 0u;
#endif
}

// =============== NMT 下发 ===============
#if XCANOPEN_NMT_ON
bool XCanOpenMaster_sendNmt(XCanOpenMaster* master, XCanOpenNmtCmd cmd, uint8_t nodeId)
{
    uint8_t payload[XCANOPEN_PDU_MAX];
    uint8_t dlc = 0u;
    if (!master) return false;
    if (!XCanOpenPdu_buildNmt(payload, &dlc, cmd, nodeId)) return false;
    return masterSendFrame(master, XCANOPEN_COB_NMT, payload, dlc);
}
#endif /* XCANOPEN_NMT_ON */

// =============== 心跳消费（节点状态表） ===============
#if XCANOPEN_HEARTBEAT_ON

/** @brief 节点表线性查找（可变借用；未登记返回 NULL）。 */
static XCanOpenMasterNode* masterNodeFind(XCanOpenMaster* master, uint8_t nodeId)
{
    size_t i;
    size_t n;
    if (!master || !master->m_nodes) return NULL;
    n = XVector_size_base((const XContainer*)(const void*)master->m_nodes);
    for (i = 0u; i < n; ++i) {
        XCanOpenMasterNode* node =
            (XCanOpenMasterNode*)XVector_at_base(master->m_nodes, (int64_t)i);
        if (node && node->m_nodeId == nodeId) return node;
    }
    return NULL;
}

bool XCanOpenMaster_addHeartbeatConsumer(XCanOpenMaster* master, uint8_t nodeId, uint32_t timeoutMs)
{
    XCanOpenMasterNode* exist;
    if (!master || !master->m_nodes || !master->m_device) return false; /* 未启动拒绝 */
    if (nodeId < XCANOPEN_NODE_ID_MIN || nodeId > XCANOPEN_NODE_ID_MAX) return false;
    if (timeoutMs == 0u) timeoutMs = XCANOPEN_MASTER_HB_TIMEOUT_DEF;
    exist = masterNodeFind(master, nodeId);
    if (exist) {
        exist->m_hbTimeoutMs = timeoutMs; /* 已存在仅更新超时阈值 */
        return true;
    }
    {
        XCanOpenMasterNode node;
        XMemset(&node, 0, sizeof(node));
        node.m_nodeId = nodeId;
        /* 初态取 BootUp 位形（0）：boot-up/真实心跳（0x04/0x05/0x7F）都与之
         * 不同 ⇒ 首帧必发状态沿；boot-up 首帧会被映射为 PreOperational。 */
        node.m_state = (uint8_t)XCanOpenNmtState_BootUp;
        node.m_monitored = 1u;
        node.m_hbTimeoutMs = timeoutMs;
        node.m_lastHeartbeatMs = 0u; /* 0=未武装（首个心跳/boot-up 才开始计时） */
        node.m_lost = 0u;
        return XVector_push_back_1_base(master->m_nodes, &node);
    }
}

bool XCanOpenMaster_removeHeartbeatConsumer(XCanOpenMaster* master, uint8_t nodeId)
{
    size_t i;
    size_t n;
    if (!master || !master->m_nodes) return false;
    n = XVector_size_base((const XContainer*)(const void*)master->m_nodes);
    for (i = 0u; i < n; ++i) {
        XCanOpenMasterNode* node =
            (XCanOpenMasterNode*)XVector_at_base(master->m_nodes, (int64_t)i);
        if (node && node->m_nodeId == nodeId) {
            XVector_removeAt_base(master->m_nodes, (int64_t)i);
            return true;
        }
    }
    return false;
}

const XCanOpenMasterNode* XCanOpenMaster_node_const(XCanOpenMaster* master, uint8_t nodeId)
{
    return masterNodeFind(master, nodeId);
}

/** @brief 心跳超时段（pump 调用）：武装且未丢失且到期 ⇒ 沿一次。 */
static void masterPumpHeartbeat(XCanOpenMaster* master, uint64_t nowMs)
{
    size_t i;
    size_t n;
    if (!master || !master->m_nodes) return;
    n = XVector_size_base((const XContainer*)(const void*)master->m_nodes);
    for (i = 0u; i < n; ++i) {
        XCanOpenMasterNode* node =
            (XCanOpenMasterNode*)XVector_at_base(master->m_nodes, (int64_t)i);
        if (!node || !node->m_monitored) continue;
        if (node->m_lastHeartbeatMs == 0u) continue; /* 未武装 */
        if (node->m_lost) continue;                  /* 静默期不重复发 */
        if ((nowMs - node->m_lastHeartbeatMs) < (uint64_t)node->m_hbTimeoutMs) continue;
        node->m_lost = 1u;
        XCanOpenMaster_heartbeatTimeout_signal(master, (int)node->m_nodeId);
    }
}
#endif /* XCANOPEN_HEARTBEAT_ON */

// =============== SYNC 生产 ===============
#if XCANOPEN_SYNC_ON
bool XCanOpenMaster_setSyncProduction(XCanOpenMaster* master, uint16_t periodMs, uint8_t counterOverflow)
{
    if (!master) return false;
    /* fail-closed：CiA301 0x1019 计数溢出值域 0（不带计数）/1~240，越界拒 */
    if (counterOverflow > 240u) return false;
    master->m_syncPeriodMs = periodMs;
    master->m_syncCounterOverflow = counterOverflow;
    master->m_syncCounter = 0u;
    master->m_lastSyncMs = 0u; /* 0=立即对拍：配置生效后下一拍即生产第一帧 */
    return true;
}

/** @brief SYNC 生产段（pump 调用）：到期组帧下发（DLC=0 或 1 计数）。 */
static void masterPumpSync(XCanOpenMaster* master, uint64_t nowMs)
{
    uint8_t payload[XCANOPEN_PDU_MAX];
    uint8_t dlc = 0u;
    bool due;
    if (!master || master->m_syncPeriodMs == 0u) return;
    if (!master->m_device
        || XCanBusDevice_state(master->m_device) != XCanBusDevice_ConnectedState) {
        return;
    }
    due = (master->m_lastSyncMs == 0u)
          || ((nowMs - master->m_lastSyncMs) >= (uint64_t)master->m_syncPeriodMs);
    if (!due) return;
    if (master->m_syncCounterOverflow != 0u) {
        master->m_syncCounter++; /* 计数 1..overflow 回绕（D7 口径） */
        if (master->m_syncCounter > master->m_syncCounterOverflow) {
            master->m_syncCounter = 1u;
        }
    } else {
        master->m_syncCounter = 0u; /* 不带计数器字节 */
    }
    if (!XCanOpenPdu_buildSync(payload, &dlc, master->m_syncCounter)) return;
    (void)masterSendFrame(master, XCANOPEN_COB_SYNC, payload, dlc);
    /* 失败也推进对拍：写入失败时按周期节流重试，不让 10ms tick 连发风暴
     * （XDeviceCan_send 满队列阻塞路径被周期 pacing 挡住） */
    master->m_lastSyncMs = nowMs;
}
#endif /* XCANOPEN_SYNC_ON */

// =============== PDO 收发登记 ===============
#if XCANOPEN_PDO_ON

/** @brief 位长掩码（bitLen>=32 全宽）。 */
static uint32_t masterPdoMask(uint8_t bitLen)
{
    if (bitLen >= 32u) return 0xFFFFFFFFu;
    return (uint32_t)((1u << bitLen) - 1u);
}

/**
 * @brief 映射表登记校验+快照（writeTpdo/rpdoValue 逐位共用）。
 * @return 校验通过 true；条数越界/位长非法（0、64 拒登）/总位长超 64 位
 *         （按字节对齐布局 ceil(bitLen/8) 累计）返回 false（不改输出）
 */
static bool masterPdoValidateMaps(const XCanOpenPdoMapping* maps, int mapCount,
                                  XCanOpenPdoMapping* outMaps, uint8_t* outCount,
                                  uint16_t* outBits)
{
    int i;
    unsigned totalBits = 0u;
    if (mapCount < 0 || mapCount > XCANOPEN_PDO_MAX_MAPS) return false;
    if (mapCount > 0 && !maps) return false;
    for (i = 0; i < mapCount; ++i) {
        const uint8_t bitLen = maps[i].m_bitLen;
        if (bitLen == 0u || bitLen >= 64u) return false; /* 64 位一期拒登 */
        totalBits += (8u * ((bitLen + 7u) / 8u));        /* 字节对齐布局累计 */
        if (totalBits > 64u) return false;               /* 经典 CAN 一帧 8 字节 */
        if (outMaps) outMaps[i] = maps[i];
    }
    if (outCount) *outCount = (uint8_t)mapCount;
    if (outBits) *outBits = (uint16_t)totalBits;
    return true;
}

/** @brief RPDO 表重复登记检查：(nodeId, pdoNum) 已存在返回下标，否则 -1。 */
static int masterRpdoFind(XVector* table, uint8_t nodeId, int pdoNum)
{
    size_t i;
    size_t n;
    if (!table) return -1;
    n = XVector_size_base((const XContainer*)(const void*)table);
    for (i = 0u; i < n; ++i) {
        const XCanOpenMasterRPdo* e =
            (const XCanOpenMasterRPdo*)XVector_at_base(table, (int64_t)i);
        if (e && e->m_nodeId == nodeId && (int)e->m_pdoNum == pdoNum) return (int)i;
    }
    return -1;
}

/** @brief TPDO 表重复登记检查（口径同 masterRpdoFind；两表条目类型不同，
 *        各自按本类型查找，不做跨类型指针双关）。 */
static int masterTpdoFind(XVector* table, uint8_t nodeId, int pdoNum)
{
    size_t i;
    size_t n;
    if (!table) return -1;
    n = XVector_size_base((const XContainer*)(const void*)table);
    for (i = 0u; i < n; ++i) {
        const XCanOpenMasterTPdo* e =
            (const XCanOpenMasterTPdo*)XVector_at_base(table, (int64_t)i);
        if (e && e->m_nodeId == nodeId && (int)e->m_pdoNum == pdoNum) return (int)i;
    }
    return -1;
}

int XCanOpenMaster_addRpdo(XCanOpenMaster* master, uint8_t nodeId, int pdoNum,
                           const XCanOpenPdoMapping* maps, int mapCount)
{
    XCanOpenMasterRPdo entry;
    int handle;
    if (!master || !master->m_rpdos || !master->m_device) return -1; /* 未启动拒绝 */
    if (nodeId < XCANOPEN_NODE_ID_MIN || nodeId > XCANOPEN_NODE_ID_MAX) return -1;
    if (pdoNum < 1 || pdoNum > 4) return -1;
    if (masterRpdoFind(master->m_rpdos, nodeId, pdoNum) >= 0) return -1; /* 重复登记 */
    XMemset(&entry, 0, sizeof(entry));
    if (!masterPdoValidateMaps(maps, mapCount, entry.m_maps, &entry.m_mapCount,
                               &entry.m_bitTotal)) {
        return -1;
    }
    entry.m_nodeId = nodeId;
    entry.m_pdoNum = (uint8_t)pdoNum;
    entry.m_listenCob = XCanOpenPdu_cobTpdo(nodeId, pdoNum); /* 监听从站 TPDO（0x180 基） */
    entry.m_received = 0u;
    handle = (int)XVector_size_base((const XContainer*)(const void*)master->m_rpdos);
    if (!XVector_push_back_1_base(master->m_rpdos, &entry)) return -1;
    return handle;
}

int XCanOpenMaster_addTpdo(XCanOpenMaster* master, uint8_t nodeId, int pdoNum,
                           const XCanOpenPdoMapping* maps, int mapCount)
{
    XCanOpenMasterTPdo entry;
    int handle;
    if (!master || !master->m_tpdos || !master->m_device) return -1; /* 未启动拒绝 */
    if (nodeId < XCANOPEN_NODE_ID_MIN || nodeId > XCANOPEN_NODE_ID_MAX) return -1;
    if (pdoNum < 1 || pdoNum > 4) return -1;
    if (masterTpdoFind(master->m_tpdos, nodeId, pdoNum) >= 0) return -1; /* 重复登记 */
    XMemset(&entry, 0, sizeof(entry));
    if (!masterPdoValidateMaps(maps, mapCount, entry.m_maps, &entry.m_mapCount,
                               &entry.m_bitTotal)) {
        return -1;
    }
    entry.m_nodeId = nodeId;
    entry.m_pdoNum = (uint8_t)pdoNum;
    entry.m_sendCob = XCanOpenPdu_cobRpdo(nodeId, pdoNum); /* 从站 RPDO 在听（0x200 基） */
    handle = (int)XVector_size_base((const XContainer*)(const void*)master->m_tpdos)
           + XCANOPEN_MASTER_TPDO_HANDLE_BASE;             /* 句柄空间切分（见 .h 常量注） */
    if (!XVector_push_back_1_base(master->m_tpdos, &entry)) return -1;
    return handle;
}

bool XCanOpenMaster_writeTpdo(XCanOpenMaster* master, int tpdoHandle)
{
    XCanOpenMasterTPdo* t;
    uint8_t payload[XCANOPEN_PDU_MAX];
    uint8_t len = 0u;
    int i;
    if (!master || !master->m_tpdos) return false;
    if (tpdoHandle < XCANOPEN_MASTER_TPDO_HANDLE_BASE) return false;
    if ((size_t)(tpdoHandle - XCANOPEN_MASTER_TPDO_HANDLE_BASE)
        >= XVector_size_base((const XContainer*)(const void*)master->m_tpdos)) return false;
    t = (XCanOpenMasterTPdo*)XVector_at_base(
        master->m_tpdos, (int64_t)(tpdoHandle - XCANOPEN_MASTER_TPDO_HANDLE_BASE));
    if (!t) return false;
    for (i = 0; i < (int)t->m_mapCount; ++i) {
        uint32_t v = 0u;
        const uint8_t byteLen = (uint8_t)((t->m_maps[i].m_bitLen + 7u) / 8u);
        uint8_t k;
        /* fail-closed：任一映射位取值失败 ⇒ 整帧不发（不发半截 PDO） */
        if (!XCanOpenDictionary_readU32(&master->m_od, t->m_maps[i].m_index,
                                        t->m_maps[i].m_subIndex, &v)) {
            return false;
        }
        v &= masterPdoMask(t->m_maps[i].m_bitLen);
        for (k = 0u; k < byteLen; ++k) {
            payload[len + k] = (uint8_t)((v >> (8u * k)) & 0xFFu); /* 小端靠左 */
        }
        len = (uint8_t)(len + byteLen);
    }
    if (len > XCANOPEN_PDU_MAX) return false;
    return masterSendFrame(master, t->m_sendCob, payload, len);
}

bool XCanOpenMaster_rpdoValueU32(XCanOpenMaster* master, int rpdoHandle, int mapPos, uint32_t* out)
{
    const XCanOpenMasterRPdo* r;
    if (!master || !master->m_rpdos || !out) return false;
    if (rpdoHandle < 0 || (size_t)rpdoHandle >= XVector_size_base((const XContainer*)(const void*)master->m_rpdos)) return false;
    r = (const XCanOpenMasterRPdo*)XVector_at_base(master->m_rpdos, (int64_t)rpdoHandle);
    if (!r || !r->m_received) return false; /* 尚未收到数据 */
    if (mapPos < 0 || (unsigned)mapPos >= (unsigned)r->m_mapCount) return false;
    *out = r->m_values[mapPos] & masterPdoMask(r->m_maps[mapPos].m_bitLen);
    return true;
}
#endif /* XCANOPEN_PDO_ON */

// =============== 经 SDO 配置从站 PDO 映射（会话状态机） ===============
#if XCANOPEN_PDO_ON
#if XCANOPEN_SDO_ON

/**
 * @brief 下发当前步的 SDO 写（writeU32）并挂 finished 槽。
 * @return 受理 true（Reply 已登记进会话）；单飞拒/参数错 false
 */
static bool masterPdoCfgIssueStep(XCanOpenMaster* master, XCanOpenMasterPdoCfg* s)
{
    uint16_t commIndex;
    uint16_t mapIndex;
    uint16_t index;
    uint8_t sub;
    uint32_t value;
    XCanOpenSdoReply* reply;
    if (!master || !master->m_sdo || !s) return false;
    if (s->m_isTpdo) {
        commIndex = (uint16_t)(0x1800u + (uint16_t)(s->m_pdoNum - 1u));
        mapIndex = (uint16_t)(0x1A00u + (uint16_t)(s->m_pdoNum - 1u));
    } else {
        commIndex = (uint16_t)(0x1400u + (uint16_t)(s->m_pdoNum - 1u));
        mapIndex = (uint16_t)(0x1600u + (uint16_t)(s->m_pdoNum - 1u));
    }
    if (s->m_step == 0u) {                       /* 0：COB-ID 置 bit31 禁用 */
        index = commIndex; sub = 1u;
        value = (uint32_t)s->m_commCob | 0x80000000u;
    } else if (s->m_step == 1u) {                /* 1：映射 sub0=0（清条目数） */
        index = mapIndex; sub = 0u; value = 0u;
    } else if ((unsigned)s->m_step < (2u + (unsigned)s->m_mapCount)) {
        index = mapIndex;                        /* 2..：逐条 mapEntry（sub1 起） */
        sub = (uint8_t)(s->m_step - 1u);
        value = s->m_mapEntries[s->m_step - 2u];
    } else if (s->m_step == (uint8_t)(2u + (unsigned)s->m_mapCount)) {
        index = mapIndex; sub = 0u;              /* 回写 sub0=条目数 */
        value = (uint32_t)s->m_mapCount;
    } else if (s->m_step == (uint8_t)(3u + (unsigned)s->m_mapCount)) {
        index = commIndex; sub = 1u;             /* COB-ID 清 bit31 启用 */
        value = (uint32_t)s->m_commCob;
    } else {                                     /* 末步：sub2=传输类型 */
        index = commIndex; sub = 2u;
        value = (uint32_t)s->m_transferType;
    }
    reply = XCanOpenSdoClient_writeU32(master->m_sdo, s->m_nodeId, index, sub, value);
    if (!reply) return false;
    s->m_reply = (void*)reply;
    XObject_setParent((XObject*)reply, (XObject*)master); /* 归属（槽内反查） */
    XObject_connect_2((XObject*)reply, XSignal(XCanOpenSdoReply_finished_signal),
                      VXCanOpenMaster_onPdoCfgFinished);
    return true;
}

/** @brief 按当前在途 Reply 定位会话（返回会话借用与所在下标）。 */
static XCanOpenMasterPdoCfg* masterPdoCfgByReply(XCanOpenMaster* master,
                                                 const XCanOpenSdoReply* reply, size_t* idxOut)
{
    size_t i;
    size_t n;
    if (!master || !master->m_cfgSessions) return NULL;
    n = XVector_size_base((const XContainer*)(const void*)master->m_cfgSessions);
    for (i = 0u; i < n; ++i) {
        XCanOpenMasterPdoCfg* s =
            (XCanOpenMasterPdoCfg*)XVector_at_base(master->m_cfgSessions, (int64_t)i);
        if (s && s->m_reply == (void*)reply) {
            if (idxOut) *idxOut = i;
            return s;
        }
    }
    return NULL;
}

/** @brief 按节点号找活动会话（同节点互斥保险；无则 NULL）。 */
static XCanOpenMasterPdoCfg* masterPdoCfgByNode(XCanOpenMaster* master, uint8_t nodeId)
{
    size_t i;
    size_t n;
    if (!master || !master->m_cfgSessions) return NULL;
    n = XVector_size_base((const XContainer*)(const void*)master->m_cfgSessions);
    for (i = 0u; i < n; ++i) {
        XCanOpenMasterPdoCfg* s =
            (XCanOpenMasterPdoCfg*)XVector_at_base(master->m_cfgSessions, (int64_t)i);
        if (s && s->m_nodeId == nodeId) return s;
    }
    return NULL;
}

/** @brief 会话终结收口：断链 + 摘手 + deleteLater（终结路径共用）。 */
static void masterPdoCfgReleaseReply(XCanOpenMaster* master, XCanOpenSdoReply* reply)
{
    (void)XObject_disconnect((XObject*)reply, XSignal(XCanOpenSdoReply_finished_signal),
                             NULL, VXCanOpenMaster_onPdoCfgFinished);
    if (master->m_sdo) {
        (void)XCanOpenSdoClient_abandonReply(master->m_sdo, reply); /* 摘手（幂等） */
    }
    XObject_deleteLater((XObject*)reply);
}

/** @brief 从会话表移除第 idx 个会话。 */
static void masterPdoCfgRemoveAt(XCanOpenMaster* master, size_t idx)
{
    if (!master || !master->m_cfgSessions) return;
    XVector_removeAt_base(master->m_cfgSessions, (int64_t)idx);
}

/**
 * @brief 会话 Reply finished 槽（connect_2：第一参=真 sender=Reply）。
 *        成功 ⇒ 推进一步或收口 ok=1；失败（abort/超时）⇒ 收口 ok=0。
 */
static void VXCanOpenMaster_onPdoCfgFinished(XObject* sender, XVarList* args)
{
    XCanOpenSdoReply* reply = (XCanOpenSdoReply*)sender;
    XCanOpenMaster* master;
    XCanOpenMasterPdoCfg* s;
    size_t idx = 0u;
    (void)args;
    if (!reply) return;
    master = (XCanOpenMaster*)XObject_parent(sender);
    if (!master || !XClassGetVtable(master)
        || XClassGetVtable(master) != XCanOpenMaster_class_init()) {
        /* 归属丢失（Master 已析构）：直接回收 Reply 防悬垂 */
        XObject_deleteLater(sender);
        return;
    }
    s = masterPdoCfgByReply(master, reply, &idx);
    if (!s) {
        /* 非会话登记的 Reply（如 stop 兜底路径）：摘手回收，不误配 */
        masterPdoCfgReleaseReply(master, reply);
        return;
    }
    s->m_reply = NULL;
    masterPdoCfgReleaseReply(master, reply); /* 断链 + 摘手 + deleteLater */

    if (!XCanOpenSdoReply_isSuccess(reply)) {
        /* 任一步 abort/超时 ⇒ 会话中止（fail-closed，不续发下一步） */
        XCanOpenMaster_pdoConfigured_signal(master, s->m_pdoHandle, 0);
        masterPdoCfgRemoveAt(master, idx);
        return;
    }
    if ((unsigned)(s->m_step + 1u) >= (unsigned)s->m_totalSteps) {
        XCanOpenMaster_pdoConfigured_signal(master, s->m_pdoHandle, 1); /* 全序完成 */
        masterPdoCfgRemoveAt(master, idx);
        return;
    }
    s->m_step++;
    if (!masterPdoCfgIssueStep(master, s)) {
        XCanOpenMaster_pdoConfigured_signal(master, s->m_pdoHandle, 0);
        masterPdoCfgRemoveAt(master, idx);
    }
}
#endif /* XCANOPEN_SDO_ON */

int XCanOpenMaster_configurePdoViaSdo(XCanOpenMaster* master, int pdoHandle, uint8_t transferType)
{
#if !XCANOPEN_SDO_ON
    (void)pdoHandle;
    (void)transferType;
    if (!master) return -1;
    return -1; /* SDO 子域裁剪：从站配置无通道（fail-closed 不假成功） */
#else
    XCanOpenMasterRPdo* r = NULL;
    XCanOpenMasterTPdo* t = NULL;
    XCanOpenMasterPdoCfg session;
    XCanOpenMasterPdoCfg* stored;
    int i;
    if (!master || !master->m_cfgSessions || !master->m_sdo || !master->m_device) return -1;
    if (pdoHandle < 0) return -1;

    XMemset(&session, 0, sizeof(session));
    session.m_transferType = transferType;
    if (pdoHandle >= XCANOPEN_MASTER_TPDO_HANDLE_BASE) {
        const int idx = pdoHandle - XCANOPEN_MASTER_TPDO_HANDLE_BASE;
        if ((size_t)idx >= XVector_size_base((const XContainer*)(const void*)master->m_tpdos)) return -1;
        t = (XCanOpenMasterTPdo*)XVector_at_base(master->m_tpdos, (int64_t)idx);
        if (!t) return -1;
        session.m_isTpdo = 1u;
        session.m_nodeId = t->m_nodeId;
        session.m_pdoNum = t->m_pdoNum;
        /* 写入从站 0x1800 sub1 的 = 从站该**发送**的 COB（cobTpdo，0x180 基，
         * D10 锁死 0x80000185/0x185 形）；t->m_sendCob（0x200 基）是主站自己
         * writeTpdo 用的 RPDO 通道 cob，与此无关不得混用 */
        session.m_commCob = XCanOpenPdu_cobTpdo(t->m_nodeId, t->m_pdoNum);
        session.m_mapCount = t->m_mapCount;
        for (i = 0; i < (int)t->m_mapCount; ++i) {
            session.m_mapEntries[i] = XCanOpenPdu_mapEntry(t->m_maps[i].m_index,
                                                           t->m_maps[i].m_subIndex,
                                                           t->m_maps[i].m_bitLen);
        }
    } else {
        if ((size_t)pdoHandle >= XVector_size_base((const XContainer*)(const void*)master->m_rpdos)) return -1;
        r = (XCanOpenMasterRPdo*)XVector_at_base(master->m_rpdos, (int64_t)pdoHandle);
        if (!r) return -1;
        session.m_isTpdo = 0u;
        session.m_nodeId = r->m_nodeId;
        session.m_pdoNum = r->m_pdoNum;
        /* 写入从站 0x1400 sub1 的 = 从站该**监听**的 COB（cobRpdo，0x200 基）；
         * r->m_listenCob 是主站收数据用的 0x180 基，与此无关不得混用 */
        session.m_commCob = XCanOpenPdu_cobRpdo(r->m_nodeId, r->m_pdoNum);
        session.m_mapCount = r->m_mapCount;
        for (i = 0; i < (int)r->m_mapCount; ++i) {
            session.m_mapEntries[i] = XCanOpenPdu_mapEntry(r->m_maps[i].m_index,
                                                           r->m_maps[i].m_subIndex,
                                                           r->m_maps[i].m_bitLen);
        }
    }
    session.m_pdoHandle = pdoHandle;
    session.m_step = 0u;
    session.m_totalSteps = (uint8_t)(5u + (unsigned)session.m_mapCount);
    session.m_reply = NULL;

    /* 与并发 SDO 事务同从站互斥（fail-closed）：单飞在途或已有会话 ⇒ 拒 */
    if (XCanOpenSdoClient_inflightFind(master->m_sdo, session.m_nodeId)) return -1;
    if (masterPdoCfgByNode(master, session.m_nodeId)) return -1;

    if (!XVector_push_back_1_base(master->m_cfgSessions, &session)) return -1;
    stored = (XCanOpenMasterPdoCfg*)XVector_at_base(
        master->m_cfgSessions, (int64_t)(XVector_size_base((const XContainer*)(const void*)master->m_cfgSessions) - 1u));
    if (!masterPdoCfgIssueStep(master, stored)) {
        XVector_removeAt_base(master->m_cfgSessions,
                              (int64_t)(XVector_size_base((const XContainer*)(const void*)master->m_cfgSessions) - 1u));
        return -1;
    }
    return session.m_pdoHandle;
#endif /* XCANOPEN_SDO_ON */
}
#endif /* XCANOPEN_PDO_ON */

// =============== SDO 转发（含 Master 级终结信号接线） ===============
#if XCANOPEN_SDO_ON
XCanOpenSdoReply* XCanOpenMaster_sdoRead(XCanOpenMaster* master, uint8_t nodeId,
                                         uint16_t index, uint8_t subIndex)
{
    XCanOpenSdoReply* reply;
    if (!master || !master->m_sdo) return NULL;
    reply = XCanOpenSdoClient_read(master->m_sdo, nodeId, index, subIndex);
    if (reply) {
        XObject_setParent((XObject*)reply, (XObject*)master); /* 归属（槽内反查） */
        XObject_connect_2((XObject*)reply, XSignal(XCanOpenSdoReply_finished_signal),
                          VXCanOpenMaster_onSdoReplyFinished);
    }
    return reply;
}

XCanOpenSdoReply* XCanOpenMaster_sdoWriteU32(XCanOpenMaster* master, uint8_t nodeId,
                                             uint16_t index, uint8_t subIndex, uint32_t value)
{
    XCanOpenSdoReply* reply;
    if (!master || !master->m_sdo) return NULL;
    reply = XCanOpenSdoClient_writeU32(master->m_sdo, nodeId, index, subIndex, value);
    if (reply) {
        XObject_setParent((XObject*)reply, (XObject*)master);
        XObject_connect_2((XObject*)reply, XSignal(XCanOpenSdoReply_finished_signal),
                          VXCanOpenMaster_onSdoReplyFinished);
    }
    return reply;
}

bool XCanOpenMaster_sdoAbandonReply(XCanOpenMaster* master, XCanOpenSdoReply* reply)
{
    if (!master || !master->m_sdo) return false;
    return XCanOpenSdoClient_abandonReply(master->m_sdo, reply);
}

XCanOpenSdoClient* XCanOpenMaster_sdoClient(XCanOpenMaster* master)
{
    return master ? master->m_sdo : NULL;
}

/**
 * @brief 用户 SDO Reply 终结槽（读/写分路重发 Master 级信号；会话 Reply
 *        不走本槽——它们只挂 onPdoCfgFinished）。
 */
static void VXCanOpenMaster_onSdoReplyFinished(XObject* sender, XVarList* args)
{
    XCanOpenSdoReply* reply = (XCanOpenSdoReply*)sender;
    XCanOpenMaster* master;
    (void)args;
    if (!reply) return;
    master = (XCanOpenMaster*)XObject_parent(sender);
    if (!master || !XClassGetVtable(master)
        || XClassGetVtable(master) != XCanOpenMaster_class_init()) {
        return;
    }
    if (reply->m_isWrite) {
        XCanOpenMaster_sdoWriteFinished_signal(master, (void*)reply);
    } else {
        XCanOpenMaster_sdoReadFinished_signal(master, (void*)reply);
    }
}
#endif /* XCANOPEN_SDO_ON */

// =============== 恒在：OD / 节拍泵 ===============
XCanOpenDictionary* XCanOpenMaster_od(XCanOpenMaster* master)
{
    return master ? &master->m_od : NULL;
}

void XCanOpenMaster_pump(XCanOpenMaster* master, uint64_t nowMs)
{
    if (!master) return;
#if XCANOPEN_SYNC_ON
    masterPumpSync(master, nowMs);
#endif
#if XCANOPEN_HEARTBEAT_ON
    masterPumpHeartbeat(master, nowMs);
#endif
#if XCANOPEN_SDO_ON
    if (master->m_sdo) {
        XCanOpenSdoClient_pump(master->m_sdo, nowMs); /* 在途超时重试/终结（活性） */
    }
#endif
    /* 兜底收帧：无 dispatcher 的裸环境 framesReceived 不会来 ⇒ tick 抽干 */
    if (master->m_device
        && XCanBusDevice_state(master->m_device) == XCanBusDevice_ConnectedState
        && XCanBusDevice_framesAvailable(master->m_device) > 0) {
        masterDrainFrames(master, nowMs);
    }
}

// =============== 帧接收与分发 ===============

/**
 * @brief 抽干设备接收队列并逐帧分发（信号槽与 tick 兜底共用入口）。
 *        时刻取调用方注入值（pump 传注入时刻——XPollScheduler 纪律，假时钟
 *        可对拍；信号路径传当前真实时刻）。帧对象归 readAllFrames 列表
 *        所有，逐个释放防泄漏。
 */
static void masterDrainFrames(XCanOpenMaster* master, uint64_t nowMs)
{
    XVector* frames;
    size_t i;
    size_t n;
    if (!master || !master->m_device) return;
    frames = XCanBusDevice_readAllFrames(master->m_device);
    if (!frames) return;
    n = XVector_size_base((const XContainer*)(const void*)frames);
    for (i = 0u; i < n; ++i) {
        XCanBusFrame** fp = (XCanBusFrame**)XVector_at_base(frames, (int64_t)i);
        if (fp && *fp) masterDispatchFrame(master, *fp, nowMs);
    }
    for (i = 0u; i < n; ++i) {
        XCanBusFrame** fp = (XCanBusFrame**)XVector_at_base(frames, (int64_t)i);
        if (fp && *fp) XCanBusFrame_delete(*fp);
    }
    XClassDelete(frames);
}

/** @brief 单帧分发（classifyCob 单点归类；未知/主站不消费的段忽略）。
 *  @param nowMs 心跳武装时刻（调用方注入：pump=注入时刻，信号路径=真实钟）。 */
static void masterDispatchFrame(XCanOpenMaster* master, const XCanBusFrame* frame,
                                uint64_t nowMs)
{
    uint8_t data8[XCANOPEN_PDU_MAX];
    uint8_t dlc;
    uint8_t nodeId = 0u;
    uint32_t frameId;
    XCanOpenCobKind kind;
    const XByteArray* load;
    if (!master || !frame) return;
    if (XCanBusFrame_frameType(frame) != XCanBusFrame_DataFrame) return;
    if (XCanBusFrame_hasExtendedFrameFormat(frame)) return; /* CANopen 一期仅 11 位标准帧 */
    load = frame->m_load;
    dlc = load ? (uint8_t)XByteArray_size_base((const XContainer*)(const void*)load) : 0u;
    if (dlc > XCANOPEN_PDU_MAX) dlc = XCANOPEN_PDU_MAX;
    XMemset(data8, 0, sizeof(data8));
    if (dlc > 0u && load) {
        XMemcpy(data8, XByteArray_data((XByteArray*)(uintptr_t)load), (size_t)dlc);
    }
    frameId = XCanBusFrame_frameId(frame);
    kind = XCanOpenPdu_classifyCob((uint16_t)frameId, &nodeId);

    switch (kind) {
#if XCANOPEN_SDO_ON
    case XCanOpenCobKind_SdoTx:
        /* 在途匹配在 SdoClient 内做：不匹配/迟到帧由其丢弃（终态不复活） */
        if (master->m_sdo) {
            (void)XCanOpenSdoClient_processFrame(master->m_sdo, nodeId, data8);
        }
        break;
#endif
#if XCANOPEN_HEARTBEAT_ON
    case XCanOpenCobKind_Heartbeat: {
        XCanOpenNmtState st;
        XCanOpenMasterNode* node = masterNodeFind(master, nodeId);
        if (!node) break; /* 未登记不消费 */
        if (!XCanOpenPdu_parseHeartbeat(data8, dlc, &st)) break;
        {
            /* 武装时刻 = 调用方注入（pump 路径=注入时刻，XPollScheduler
             * 纪律——时刻不取系统钟，假时钟测试才可对拍；信号路径由
             * onFramesReceived 注入当前真实钟）。 */
            const uint64_t now = nowMs;
            /* boot-up 0x00 = 节点刚重启 ⇒ 映射 PreOperational（CiA301） */
            const uint8_t newState = (st == XCanOpenNmtState_BootUp)
                                         ? (uint8_t)XCanOpenNmtState_PreOperational
                                         : (uint8_t)st;
            if (node->m_state != newState) {
                node->m_state = newState;
                XCanOpenMaster_nodeStateChanged_signal(master, (int)nodeId,
                                                       (XCanOpenNmtState)newState);
            }
            node->m_lastHeartbeatMs = now; /* 重武装（含 boot-up） */
            node->m_lost = 0u;             /* 收到新心跳解除超时丢失 */
        }
        break;
    }
#endif
#if XCANOPEN_EMCY_ON
    case XCanOpenCobKind_Emcy: {
        uint16_t code = 0u;
        uint8_t reg = 0u;
        const uint8_t* man = NULL;
        if (!XCanOpenPdu_parseEmcy(data8, dlc, &code, &reg, &man)) break;
        XCanOpenMaster_emcyReceived_signal(master, (int)nodeId, code, reg);
        break;
    }
#endif
#if XCANOPEN_PDO_ON
    case XCanOpenCobKind_Tpdo: {
        XCanOpenMasterRPdo* r = NULL;
        int handle = -1;
        if (master->m_rpdos) {
            const size_t n = XVector_size_base((const XContainer*)(const void*)master->m_rpdos);
            size_t i;
            for (i = 0u; i < n; ++i) {
                XCanOpenMasterRPdo* e =
                    (XCanOpenMasterRPdo*)XVector_at_base(master->m_rpdos, (int64_t)i);
                if (e && e->m_listenCob == (uint16_t)frameId) {
                    r = e;
                    handle = (int)i;
                    break;
                }
            }
        }
        if (r) {
            /* 按登记映射拆包（小端靠左；短帧只解放得下的前缀位） */
            unsigned pos = 0u;
            int j;
            bool full = true;
            for (j = 0; j < (int)r->m_mapCount; ++j) {
                const uint8_t byteLen = (uint8_t)((r->m_maps[j].m_bitLen + 7u) / 8u);
                uint8_t nread;
                uint8_t b;
                uint32_t v = 0u;
                if ((unsigned)dlc < pos + byteLen) {
                    full = false;
                    break;
                }
                /* 按本映射宽度组装（≤4 字节进 u32；>32 位字段一期取低 32 位，
                 * rpdoValueU32 出口本就是 u32）——**不得**用 readU32 整读：
                 * 末映射起始偏移可到 7，整读 4 字节会越过 8 字节帧尾 */
                nread = byteLen < 4u ? byteLen : 4u;
                for (b = 0u; b < nread; ++b) {
                    v |= ((uint32_t)data8[pos + b]) << (8u * b);
                }
                r->m_values[j] = v & masterPdoMask(r->m_maps[j].m_bitLen);
                pos += byteLen;
            }
            if (full && r->m_mapCount > 0) r->m_received = 1u;
        }
        /* 未登记的 TPDO 段帧也发信号（句柄 -1，.h 信号口径） */
        XCanOpenMaster_pdoReceived_signal(master, (int)nodeId, (int)frameId, handle);
        break;
    }
#endif
    default:
        break; /* Nmt/Sync/Rpdo/SdoRx/Time/Unknown：主站不消费（回环自见帧同口径） */
    }
}

/** @brief 帧到达槽（五实参 connect：第一参=receiver=master）。
 *  @note  信号路径无注入时刻上下文，取当前真实钟下发（生产路径；测试
 *         假时钟一律走 pump 驱动分发）。 */
static void VXCanOpenMaster_onFramesReceived(XObject* receiver, XVarList* args)
{
    XCanOpenMaster* master = (XCanOpenMaster*)receiver;
    (void)args;
    if (!master) return;
    if (!XClassGetVtable(master)
        || XClassGetVtable(master) != XCanOpenMaster_class_init()) return;
    masterDrainFrames(master, (uint64_t)XDateTime_currentMSecsSinceEpoch());
}

/** @brief 设备错误槽（留痕；不自动重连——重连策略归上层）。 */
static void VXCanOpenMaster_onDeviceError(XObject* receiver, XVarList* args)
{
    XCanOpenMaster* master = (XCanOpenMaster*)receiver;
    if (!master) return;
    if (!XClassGetVtable(master)
        || XClassGetVtable(master) != XCanOpenMaster_class_init()) return;
    if (args) {
        XVarList_args_1(args, int, errInt);
        XPrintf("XCanOpenMaster: CAN 设备错误 %d\n", errInt);
    }
}

// =============== 定时器事件（框架机制样板：XModbusHub.c:2992-3025 同款） ===============
static void VXCanOpenMaster_timerEvent(XObject* obj, XTimerEvent* event)
{
    XCanOpenMaster* master = (XCanOpenMaster*)obj;
    if (!master || !event) goto parent_call;
    XEvent_accept((XEvent*)event);
    {
        const XTimerId id = XTimerEvent_timerId(event);
        if (id == master->m_tickTimerId) {
            XCanOpenMaster_pump(master, (uint64_t)XDateTime_currentMSecsSinceEpoch());
            return;
        }
    }
parent_call:
    XClass_Parent(XObject, EXObject_TimerEvent,
                  void (*)(XObject*, XTimerEvent*))(obj, event);
}

// =============== 信号接口（枚举转 int 局部量打包——XModbusHub.c:3365 口径） ===============
#if XCANOPEN_HEARTBEAT_ON
void* XCanOpenMaster_nodeStateChanged_signal(XCanOpenMaster* master, int nodeId, XCanOpenNmtState state)
{
    int stateInt = (int)state;
    XEmitSignal(master, XCanOpenMaster_nodeStateChanged_signal,
        XVarList_Create(XVar(int, nodeId), XVar(int, stateInt)), NULL,
        NULL, XEVENT_PRIORITY_NORMAL);
}

void* XCanOpenMaster_heartbeatTimeout_signal(XCanOpenMaster* master, int nodeId)
{
    XEmitSignal(master, XCanOpenMaster_heartbeatTimeout_signal,
        XVarList_Create(XVar(int, nodeId)), NULL, NULL, XEVENT_PRIORITY_NORMAL);
}
#endif /* XCANOPEN_HEARTBEAT_ON */

#if XCANOPEN_PDO_ON
void* XCanOpenMaster_pdoReceived_signal(XCanOpenMaster* master, int nodeId, int cobId, int rpdoHandle)
{
    XEmitSignal(master, XCanOpenMaster_pdoReceived_signal,
        XVarList_Create(XVar(int, nodeId), XVar(int, cobId), XVar(int, rpdoHandle)),
        NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XCanOpenMaster_pdoConfigured_signal(XCanOpenMaster* master, int pdoHandle, int ok)
{
    XEmitSignal(master, XCanOpenMaster_pdoConfigured_signal,
        XVarList_Create(XVar(int, pdoHandle), XVar(int, ok)), NULL,
        NULL, XEVENT_PRIORITY_NORMAL);
}
#endif /* XCANOPEN_PDO_ON */

#if XCANOPEN_EMCY_ON
void* XCanOpenMaster_emcyReceived_signal(XCanOpenMaster* master, int nodeId, uint16_t code,
                                         uint8_t errorRegister)
{
    int codeInt = (int)code;
    int regInt = (int)errorRegister;
    XEmitSignal(master, XCanOpenMaster_emcyReceived_signal,
        XVarList_Create(XVar(int, nodeId), XVar(int, codeInt), XVar(int, regInt)),
        NULL, NULL, XEVENT_PRIORITY_NORMAL);
}
#endif /* XCANOPEN_EMCY_ON */

#if XCANOPEN_SDO_ON
void* XCanOpenMaster_sdoReadFinished_signal(XCanOpenMaster* master, void* reply)
{
    void* replyArg = reply;
    XEmitSignal(master, XCanOpenMaster_sdoReadFinished_signal,
        XVarList_Create(XVar(void*, replyArg)), NULL, NULL, XEVENT_PRIORITY_NORMAL);
}

void* XCanOpenMaster_sdoWriteFinished_signal(XCanOpenMaster* master, void* reply)
{
    void* replyArg = reply;
    XEmitSignal(master, XCanOpenMaster_sdoWriteFinished_signal,
        XVarList_Create(XVar(void*, replyArg)), NULL, NULL, XEVENT_PRIORITY_NORMAL);
}
#endif /* XCANOPEN_SDO_ON */

#endif /* XCANOPEN_ON */
#endif /* XCAN_ON */
#endif /* XPROTOCOL_ON */
