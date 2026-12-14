/**
 * @file XCanOpenMaster.h
 * @brief CANopen 主站组合层（对标 XModbusHub）：拥有设备、组合
 *        SdoClient/Dictionary、节点状态表心跳消费、NMT 下发、EMCY 消费、
 *        PDO 收发映射 + 经 SDO 配置映射（考察报告3 §3.5 协议序）、SYNC
 *        生产、XObject 定时器泵。
 * @details [XProtocol/XCanOpen] 组合层（可 include Sdo 系头/Pdu/Dictionary/
 *          XCanBusDevice.h）。与 XCanIoModule（借用外部设备实例、同总线
 *          多模块共享，XCanIoModule.h:32-36）不同：Master 为**自建设备
 *          实例独占**模型——start 自建 XCanBusDevice，一期不与 XCanIoModule
 *          共享同一 XCanBusDevice 对象；两者 COB 段不重叠（CANopen 走预
 *          定义连接集，IoModule 走裸 ID）可总线并存。
 *
 * @par 子开关守卫矩阵（消费点全集；任一子开关=0 时本头相应成员/API 消失）
 * - XCANOPEN_SDO_ON：m_sdo / sdoRead / sdoWriteU32 / sdoAbandonReply /
 *   sdoClient / sdoReadFinished / sdoWriteFinished / 分发支 SdoTx /
 *   pump 的 SdoClient_pump / stop 的在途收口段
 * - XCANOPEN_PDO_ON：m_rpdos / m_tpdos / m_cfgSessions / addRpdo / addTpdo /
 *   writeTpdo / rpdoValueU32 / configurePdoViaSdo / pdoReceived /
 *   pdoConfigured / 分发支 Tpdo / pump 的 PDO 段
 *   （configurePdoViaSdo 实际还需 SDO 通道：XCANOPEN_SDO_ON=0 时本 API 保留
 *   但恒返回 -1——fail-closed 不假成功）
 * - XCANOPEN_HEARTBEAT_ON：m_nodes / addHeartbeatConsumer /
 *   removeHeartbeatConsumer / node_const / nodeStateChanged /
 *   heartbeatTimeout / 分发支 Heartbeat / pump 心跳段
 * - XCANOPEN_NMT_ON：sendNmt
 * - XCANOPEN_EMCY_ON：emcyReceived / 分发支 Emcy
 * - XCANOPEN_SYNC_ON：m_sync 四字段 / setSyncProduction / pump SYNC 段
 * - m_device / m_od / m_tickTimerId 恒在（设备与 OD 是组合层底座）
 *
 * @par 异步口径
 * SDO 对标 XModbusReply（finished 三终结路径一次上升沿/超时终结态/
 * AbandonReply 先摘手再释放，XModbusClient.h:263-276 契约）。Master 节拍
 * = XObject_startTimer(XObject*,uint64_t interval,XTimerType)（XObject.h:464）
 * + EXObject_TimerEvent 重载 + 未命中走 XClass_Parent（XModbusHub.c:2992-3025），
 * id 复位 XTIMER_INVALID_ID、注册失败打印留痕（XModbusHub.c:2586-2590）；
 * 时刻经 pump(nowMs) 注入（XPollScheduler 纪律），生产路径取
 * XDateTime_currentMSecsSinceEpoch()（XModbusHub.c:1850）。
 *
 * @par 活性契约
 * 在途必有超时收口：SDO 缺省 1000ms + 重试 3 次；stop 对在途 SDO Reply
 * 逐个摘手（inflightTake）+ setState(Timeout) 终态收口——调用方必收
 * finished。心跳超时沿发一次（XModbusHub.h:936-939 unitLost 同款语义）。
 */

#include "XCanOpen_config.h"
#if XPROTOCOL_ON
#if XCAN_ON
#if XCANOPEN_ON

#ifndef XCANOPENMASTER_H
#define XCANOPENMASTER_H

#include <stdint.h>
#include <stdbool.h>
#include "XObject.h"
#include "XVector.h"
#include "XCanBusDevice.h"
#include "XCanOpenPdu.h"
#include "XCanOpenDictionary.h"
#if XCANOPEN_SDO_ON
#include "XCanOpenSdoClient.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/******************************************************************************************
 * 值类型（节点状态 / PDO 映射）
 ******************************************************************************************/

/**
 * @brief 从站节点状态条目（心跳消费状态机）。
 */
typedef struct XCanOpenMasterNode {
    uint8_t m_nodeId;                          ///< 节点号（1~127）
    uint8_t m_state;                           ///< 最近一次心跳状态（XCanOpenNmtState）
    uint8_t m_monitored;                       ///< 是否在监听（加入消费表即监听）
    uint32_t m_hbTimeoutMs;                    ///< 心跳超时阈值（ms）
    uint64_t m_lastHeartbeatMs;                ///< 最近一次心跳时刻（ms；0=未武装）
    uint8_t m_lost;                            ///< 超时丢失标志（沿一次 heartbeatTimeout 后置位）
} XCanOpenMasterNode;

/**
 * @brief PDO 映射条目（0x1600/0x1A00 子条目；值经 XCanOpenPdu_mapEntry 打包）。
 */
typedef struct XCanOpenPdoMapping {
    uint16_t m_index;                          ///< 映射的应用对象索引
    uint8_t m_subIndex;                        ///< 映射的应用对象子索引
    uint8_t m_bitLen;                          ///< 映射位长（1~64；64 一期拒登）
} XCanOpenPdoMapping;

#if XCANOPEN_HEARTBEAT_ON
/** @brief 心跳超时缺省阈值（ms；addHeartbeatConsumer timeoutMs=0 时取用）。 */
#define XCANOPEN_MASTER_HB_TIMEOUT_DEF 1500u
#endif /* XCANOPEN_HEARTBEAT_ON */

#if XCANOPEN_PDO_ON
/** @brief 单条 PDO 最大映射条数（CiA301 0x1600/0x1A00 sub0 上限 0x40）。 */
#define XCANOPEN_PDO_MAX_MAPS 64

/**
 * @brief TPDO 登记句柄基址（句柄空间切分：RPDO=向量下标 0 起，TPDO=本基址
 *        + 向量下标——addRpdo/addTpdo 都从 0 计数会让 configurePdoViaSdo
 *        无法分辨句柄属向，评审口径「登记句柄（≥0）」内取不相交空间）。
 */
#define XCANOPEN_MASTER_TPDO_HANDLE_BASE 0x10000

/**
 * @brief RPDO 登记条目（收从站 TPDO 数据；监听 COB=XCanOpenPdu_cobTpdo）。
 * @note  条目为 POD 值语义存 m_rpdos 向量（进容器前 memset）；登记后不可
 *        移除 ⇒ 句柄恒有效。m_values[mapPos] 为最近一帧该映射位的小端值
 *        （rpdoValueU32 读出口）；m_received 置位前一律判无数据。
 */
typedef struct XCanOpenMasterRPdo {
    uint8_t m_nodeId;                          ///< 从站节点号（1~127）
    uint8_t m_pdoNum;                          ///< PDO 编号（1~4）
    uint16_t m_listenCob;                      ///< 监听 COB（=XCanOpenPdu_cobTpdo，0x180 基）
    uint8_t m_mapCount;                        ///< 映射条数（0~XCANOPEN_PDO_MAX_MAPS）
    uint16_t m_bitTotal;                       ///< 映射总位长（≤64；字节对齐布局）
    uint8_t m_received;                        ///< 已收到过完整一帧数据（0/1）
    XCanOpenPdoMapping m_maps[XCANOPEN_PDO_MAX_MAPS]; ///< 映射表（登记时快照）
    uint32_t m_values[XCANOPEN_PDO_MAX_MAPS];  ///< 各映射位最近收到的值（小端拆包）
} XCanOpenMasterRPdo;

/**
 * @brief TPDO 登记条目（发数据给从站；发送 COB=XCanOpenPdu_cobRpdo，0x200
 *        基——从站 RPDO 在听，评审三.2 视角写死不得接反）。
 */
typedef struct XCanOpenMasterTPdo {
    uint8_t m_nodeId;                          ///< 从站节点号（1~127）
    uint8_t m_pdoNum;                          ///< PDO 编号（1~4）
    uint16_t m_sendCob;                        ///< 发送 COB（=XCanOpenPdu_cobRpdo，0x200 基）
    uint8_t m_mapCount;                        ///< 映射条数（0~XCANOPEN_PDO_MAX_MAPS）
    uint16_t m_bitTotal;                       ///< 映射总位长（≤64；字节对齐布局）
    XCanOpenPdoMapping m_maps[XCANOPEN_PDO_MAX_MAPS]; ///< 映射表（登记时快照）
} XCanOpenMasterTPdo;
#endif /* XCANOPEN_PDO_ON */

/******************************************************************************************
 * 主站结构体（成员按子开关守卫）
 ******************************************************************************************/

/**
 * @brief CANopen 主站核心结构体（继承自 XObject；拥有设备与 OD）。
 */
XCLASS_DEFINE_BEGING(XCanOpenMaster)
XCLASS_DEFINE_EXTEND_END(XCanOpenMaster, XObject)

typedef struct XCanOpenMaster {
    XObject m_class;                           /**< 基类（第一成员，XClass 管理）。 */

    XCanBusDevice* m_device;                   /**< CAN 设备（**拥有**：start 建设、stop 销毁）。 */
    XCanOpenDictionary m_od;                   /**< 本站对象字典（组合层底座，恒在）。 */
    XTimerId m_tickTimerId;                    /**< 节拍定时器 id（XTIMER_INVALID_ID=未运行）。 */
    uint64_t m_tickMs;                         /**< 节拍间隔（ms；start 缺省 10）。 */

#if XCANOPEN_SDO_ON
    XCanOpenSdoClient* m_sdo;                  /**< SDO 客户端（**拥有**；start 创建挂设备）。 */
#endif
#if XCANOPEN_PDO_ON
    XVector* m_rpdos;                          /**< RPDO 登记（元素=XCanOpenMasterRPdo 值；NULL=未建）。 */
    XVector* m_tpdos;                          /**< TPDO 登记（元素=XCanOpenMasterTPdo 值；NULL=未建）。 */
    XVector* m_cfgSessions;                    /**< 经 SDO 配置映射进行中的会话表（元素=会话值，
                                                    布局见 XCanOpenMaster.c 的 XCanOpenMasterPdoCfg；
                                                    会话 Reply 归 Master，finished 槽推进/收口）。 */
#endif
#if XCANOPEN_HEARTBEAT_ON
    XVector* m_nodes;                          /**< 心跳消费节点表（元素=XCanOpenMasterNode 值）。 */
#endif
#if XCANOPEN_SYNC_ON
    uint16_t m_syncPeriodMs;                   /**< SYNC 生产周期（0=不生产）。 */
    uint8_t m_syncCounterOverflow;             /**< 计数器溢出值（1~240；0=不带计数）。 */
    uint8_t m_syncCounter;                     /**< 当前计数器。 */
    uint64_t m_lastSyncMs;                     /**< 上次 SYNC 生产时刻（ms）。 */
#endif
} XCanOpenMaster;

/******************************************************************************************
 * 类初始化/实例创建（四件套）
 ******************************************************************************************/

/**
 * @brief 初始化虚函数表：仅 INHERIT XObject + OVERLOAD(Deinit/
 *        EXObject_TimerEvent)（XModbusHub 同款；帧分发经设备信号槽驱动）。
 */
XVtable* XCanOpenMaster_class_init(void);

/**
 * @brief 堆上创建主站实例（显式内存类型版）。
 * @return 新对象（deleteLater 释放）；分配失败返回 NULL
 */
XCanOpenMaster* XCanOpenMaster_create_ex(XMemoryType memory);

/**
 * @brief 初始化主站（OD/各子域容器创建；设备未建——start 建设并独占）。
 */
void XCanOpenMaster_init(XCanOpenMaster* master);

/** @brief 默认内存 create 包装。 */
#define XCanOpenMaster_deleteLater   XObject_deleteLater
#define XCanOpenMaster_deinitLater   XObject_deinitLater

/******************************************************************************************
 * 生命周期
 ******************************************************************************************/

/**
 * @brief 启动主站：建 XCanBusDevice_create_ex → setConfigurationParameter
 *        （BitRateKey/LoopbackKey，标量经 XVariant 打包）→ connectDevice →
 *        五实参 connect framesReceived/errorOccurred → 建 SdoClient 挂
 *        device → XObject_startTimer（缺省 10ms，CoarseTimer；注册失败
 *        打印留痕——XModbusHub.c:2586-2590）。
 * @note  interfaceName 一期**不写** InterfaceNameKey 配置键（ByteArray 打包
 *        在 XVariant 深拷贝链会被当对象解引用 ⇒ AV，XCanOpenMaster.c 内
 *        注释记录根因）：设备走缺省接口名 "can0"，本形参仅用于启动失败的
 *        日志文案回显。Linux 侧要按名开接口时，须先把 XVariant ByteArray
 *        拷贝语义修成字节级 memcpy 后再恢复传键。
 * @param interfaceName 接口名（UTF-8；仅失败日志回显用）
 * @param bitrate 位速率（bps；0 按设备缺省 500000）
 * @param loopback 回环模式（真机双实例互答/单实例自环联调用）
 * @return 成功 true；已启动/建设备或连接失败返回 false（已建设备就地销毁）
 */
bool XCanOpenMaster_start(XCanOpenMaster* master, const char* interfaceName,
                          uint32_t bitrate, bool loopback);

/**
 * @brief 停止主站：killTimer→id 复位 XTIMER_INVALID_ID →
 *        #if XCANOPEN_SDO_ON 逐个在途 Reply：inflightTake 摘手 +
 *        setState(Timeout) 终态收口（调用方必收 finished——活性纪律，
 *        先摘引用再置错不变式）→ disconnectDevice → deleteLater 设备。
 * @note 幂等（未启动空操作）。
 */
void XCanOpenMaster_stop(XCanOpenMaster* master);

/******************************************************************************************
 * 业务 API（各自子开关守卫）
 ******************************************************************************************/

#if XCANOPEN_NMT_ON
/**
 * @brief 下发 NMT 命令（COB=0x000，DLC=2；nodeId=0 广播/全体节点）。
 * @return 构造并发送成功 true；未启动/构造失败返回 false
 */
bool XCanOpenMaster_sendNmt(XCanOpenMaster* master, XCanOpenNmtCmd cmd, uint8_t nodeId);
#endif /* XCANOPEN_NMT_ON */

#if XCANOPEN_HEARTBEAT_ON
/**
 * @brief 加入心跳消费（节点表登记；已存在则更新超时阈值）。
 * @param nodeId 节点号（1~127）
 * @param timeoutMs 心跳超时阈值（ms；0 按缺省 1500）
 * @return 成功 true；未启动/参数越界返回 false
 */
bool XCanOpenMaster_addHeartbeatConsumer(XCanOpenMaster* master, uint8_t nodeId, uint32_t timeoutMs);

/** @brief 移除心跳消费。 */
bool XCanOpenMaster_removeHeartbeatConsumer(XCanOpenMaster* master, uint8_t nodeId);

/**
 * @brief 查询节点状态（只读借用；表存续期间有效）。
 * @return 节点条目；未登记/参数无效返回 NULL
 */
const XCanOpenMasterNode* XCanOpenMaster_node_const(XCanOpenMaster* master, uint8_t nodeId);
#endif /* XCANOPEN_HEARTBEAT_ON */

#if XCANOPEN_SYNC_ON
/**
 * @brief 设置 SYNC 生产（pump 节拍驱动周期下发 0x080；counterOverflow=0
 *        不带计数器字节，1~240 计数回绕）。
 * @param periodMs 周期（ms；0=停止生产）
 * @return 成功 true；master 为 NULL 返回 false
 */
bool XCanOpenMaster_setSyncProduction(XCanOpenMaster* master, uint16_t periodMs, uint8_t counterOverflow);
#endif /* XCANOPEN_SYNC_ON */

#if XCANOPEN_PDO_ON
/**
 * @brief 登记 RPDO（收从站 TPDO 数据）：监听 COB=XCanOpenPdu_cobTpdo
 *        （0x180 基）。映射位长 64 拒登（一期 expedited/8B 帧闸）。
 * @param nodeId 从站节点号
 * @param pdoNum PDO 编号（1~4）
 * @param maps 映射条目数组（借用；可为 NULL 仅占通道）
 * @param mapCount 映射条数（0~64 位总长内）
 * @return 登记句柄（≥0）；参数无效/重复登记/未启动返回 -1
 */
int XCanOpenMaster_addRpdo(XCanOpenMaster* master, uint8_t nodeId, int pdoNum,
                           const XCanOpenPdoMapping* maps, int mapCount);

/**
 * @brief 登记 TPDO（发数据给从站）：发送 COB=XCanOpenPdu_cobRpdo
 *        （0x200 基——从站 RPDO 在听；评审三.2 视角写死，不得接反）。
 * @return 登记句柄（≥0）；失败返回 -1（口径同 addRpdo）
 */
int XCanOpenMaster_addTpdo(XCanOpenMaster* master, uint8_t nodeId, int pdoNum,
                           const XCanOpenPdoMapping* maps, int mapCount);

/**
 * @brief 发送 TPDO：按登记映射从 m_od 取值小端打包发送（发 cobRpdo COB）。
 * @param tpdoHandle addTpdo 返回的句柄
 * @return 发送成功 true；句柄无效/未启动/取值失败返回 false（fail-closed）
 */
bool XCanOpenMaster_writeTpdo(XCanOpenMaster* master, int tpdoHandle);

/**
 * @brief 读 RPDO 已收数据的第 mapPos 条映射值（uint32）。
 * @param rpdoHandle addRpdo 返回的句柄
 * @param mapPos 映射位置（0 基）
 * @param out 输出值
 * @return 成功 true；句柄/位置无效或该位置尚未收到数据返回 false
 */
bool XCanOpenMaster_rpdoValueU32(XCanOpenMaster* master, int rpdoHandle, int mapPos, uint32_t* out);

/**
 * @brief 经 SDO 配置从站 PDO 映射（考察报告3 §3.5 协议序，异步逐条写从站
 *        OD）：Tpdo 句柄写从站 0x1800+(n-1)/0x1A00+(n-1)，Rpdo 句柄写
 *        0x1400+(n-1)/0x1600+(n-1)。序：COB-ID 置 bit31 禁用 → 映射 sub0=0
 *        → 逐条 mapEntry → 回写 sub0=count → COB-ID 清 bit31 启用 →
 *        sub2=transferType。每步 SdoReply finished 驱动下一步，任一步
 *        abort/超时会话中止（emit pdoConfigured(handle,0)）。
 * @param pdoHandle addRpdo/addTpdo 返回的句柄
 * @param transferType 同步/事件驱动传输类型（写从站 PDO 的 sub2）
 * @return 会话句柄（≥0）；失败返回 -1；与并发 sdoRead 同从站互斥
 *         fail-closed（从站 SDO 单飞在途时返回 -1）
 */
int XCanOpenMaster_configurePdoViaSdo(XCanOpenMaster* master, int pdoHandle, uint8_t transferType);
#endif /* XCANOPEN_PDO_ON */

#if XCANOPEN_SDO_ON
/**
 * @brief SDO 异步读（转发 SdoClient_read；单飞/越界语义同其）。
 * @return 新 Reply（归调用方释放；**删除前必须 sdoAbandonReply 摘手**）
 */
XCanOpenSdoReply* XCanOpenMaster_sdoRead(XCanOpenMaster* master, uint8_t nodeId,
                                         uint16_t index, uint8_t subIndex);

/** @brief SDO 异步写 uint32（转发 SdoClient_writeU32）。 */
XCanOpenSdoReply* XCanOpenMaster_sdoWriteU32(XCanOpenMaster* master, uint8_t nodeId,
                                             uint16_t index, uint8_t subIndex, uint32_t value);

/**
 * @brief 放弃在途 SDO Reply（转发 SdoClient_abandonReply）。
 * @note  调用方 deleteLater 前必须先本函数摘手（评审四.4：Master 层同样
 *        提供，上层只面对 Master 时无须再摸 SdoClient）。
 */
bool XCanOpenMaster_sdoAbandonReply(XCanOpenMaster* master, XCanOpenSdoReply* reply);

/** @brief SDO 客户端访问器（借用；未启动返回 NULL）。 */
XCanOpenSdoClient* XCanOpenMaster_sdoClient(XCanOpenMaster* master);
#endif /* XCANOPEN_SDO_ON */

/******************************************************************************************
 * 恒在：对象字典 / 节拍泵
 ******************************************************************************************/

/** @brief 本站对象字典（借用；恒在）。 */
XCanOpenDictionary* XCanOpenMaster_od(XCanOpenMaster* master);

/**
 * @brief 节拍泵（时刻经参数注入——XPollScheduler 纪律；timerEvent 内取
 *        XDateTime_currentMSecsSinceEpoch() 调本函数）：SYNC 生产段 /
 *        心跳超时段 / SDO pump / 兜底收帧（framesAvailable>0 抽干），
 *        各段随子开关守卫。
 * @param nowMs 当前时刻（ms）
 */
void XCanOpenMaster_pump(XCanOpenMaster* master, uint64_t nowMs);

/******************************************************************************************
 * 信号接口（形参用枚举/整型，发射侧转 int 局部量打包——XModbusHub.c:3365 口径）
 ******************************************************************************************/

#if XCANOPEN_HEARTBEAT_ON
/**
 * @brief 节点状态变化信号（状态沿发射；同值重发不发）。
 * @param nodeId 节点号
 * @param state 新状态（XCanOpenNmtState）
 */
void* XCanOpenMaster_nodeStateChanged_signal(XCanOpenMaster* master, int nodeId, XCanOpenNmtState state);

/**
 * @brief 心跳超时信号（沿一次不重复——静默期不再发；XModbusHub.h:936-939
 *        unitLost 同款沿语义；收到新心跳解除并重新武装）。
 * @param nodeId 节点号
 */
void* XCanOpenMaster_heartbeatTimeout_signal(XCanOpenMaster* master, int nodeId);
#endif /* XCANOPEN_HEARTBEAT_ON */

#if XCANOPEN_PDO_ON
/**
 * @brief RPDO 收到数据信号（帧分发 Tpdo 支路拆包后发射）。
 * @param nodeId 来源节点号
 * @param cobId 帧 COB-ID
 * @param rpdoHandle 命中的 RPDO 登记句柄（-1=未登记帧）
 */
void* XCanOpenMaster_pdoReceived_signal(XCanOpenMaster* master, int nodeId, int cobId, int rpdoHandle);

/**
 * @brief SDO 配置映射会话终结信号（成功 ok=1 / 任一步 abort/超时 ok=0）。
 * @param pdoHandle 会话对应的 PDO 登记句柄
 * @param ok 结果（1=全序完成 0=中止）
 */
void* XCanOpenMaster_pdoConfigured_signal(XCanOpenMaster* master, int pdoHandle, int ok);
#endif /* XCANOPEN_PDO_ON */

#if XCANOPEN_EMCY_ON
/**
 * @brief EMCY 紧急报文信号。
 * @param nodeId 来源节点号
 * @param code 错误码（16 位）
 * @param errorRegister 错误寄存器（XCanOpenEmcyReg 位组合）
 */
void* XCanOpenMaster_emcyReceived_signal(XCanOpenMaster* master, int nodeId, uint16_t code,
                                         uint8_t errorRegister);
#endif /* XCANOPEN_EMCY_ON */

#if XCANOPEN_SDO_ON
/**
 * @brief SDO 读终结信号（三终态路径都发；reply 为**借用**指针，仍归调用
 *        方释放——删除前经 sdoAbandonReply 摘手）。
 * @param reply 终结的 Reply（void* 借用）
 */
void* XCanOpenMaster_sdoReadFinished_signal(XCanOpenMaster* master, void* reply);

/** @brief SDO 写终结信号（口径同 sdoReadFinished）。 */
void* XCanOpenMaster_sdoWriteFinished_signal(XCanOpenMaster* master, void* reply);
#endif /* XCANOPEN_SDO_ON */

#ifdef __cplusplus
}
#endif

/* XClass create API default-memory wrappers. */
#undef XCanOpenMaster_create
#define XCanOpenMaster_create(...) XCanOpenMaster_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, __VA_ARGS__)

#endif /* XCANOPENMASTER_H */

#endif /* XCANOPEN_ON */
#endif /* XCAN_ON */
#endif /* XPROTOCOL_ON */
