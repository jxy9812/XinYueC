/**
 * @file       HsfServerIoDigital.h
 * @brief      服务端数字量站：MT3A-IO1632（16DI/16DO，Modbus-TCP 从站）。
 * @details    [2026-12-06 XIoData 第 4 代] 与 485 两路总线无关，本模块自带一个
 *             XModbusHub（TCP 客户端），负责 16 路离散输入（FC02）+ 16 路线圈
 *             输出（FC01/FC05）的装配、位图读取与单点写入。
 *
 *             [第 4 代装配] 一台从站 = 一条链路（XModbusLink）= 一个通道组
 *             （XIoDataGroup）：主模块落在 m_group/m_link；扩展模块（32 点
 *             聚合时才有）落在 m_groupExt/m_linkExt。映射段、虚拟地址、轮询
 *             节拍全部由链路在装配时自动完成，本站不再手工碰 XModbusMapping /
 *             setPollAreas / setPollInterval / startPolling；Hub 上只做
 *             addDevice（挂客户端）与连接建立。
 *
 *             [声明表] 点与块按 XIoTable 静态声明（块带 XModbusBlockAddr：
 *             DI=FC02、DO=FC01；点用 XIO_BIT(i) 表达位区），存放于站结构体
 *             （组借用声明，须覆盖组生命周期）。块声明里的陈旧基线
 *             m_staleMs 取旧链路 XMODBUSLINK_STALE_MS(5000) 的本站缺省；
 *             实际门限 = max(基线, 实际刷新周期 × 3)，由通道组统一判。
 *
 *             [点位口径·2026-11-05 真机实测]
 *               DI = FC02 @ 0x0000，16 点
 *               DO = FC01（读）/ FC05（写单点）@ 0x0000，16 点
 *               起始地址 ≥ 0x0010、或起始 + 点数跨出 16 ⇒ **一律 EXC02**。
 *               故本站的 startAddr 只能是 0，channels ≤ 16。
 *
 *             [为什么整组写必须 FC05 逐点] 该模块对 FC0F（写多线圈）会
 *             回**两次相同应答**，且事务号恒 0 —— 第二次应答会被当成下一
 *             次请求的应答，造成后续帧全错位。单点 FC05 没有这个问题。
 *             第 4 代由 XModbusLink_setUnitLimits(m_singleWriteOnly) 在 Hub
 *             层把该约束钉死（脏区间逐字下发，绝不并帧）。
 *             （Python 侧 modbus.py 头注释记录同一条实锅。）
 *
 *             [应答分片] qty=16 时模块可能把 2 字节数据拆成两个 TCP 段返回
 *             （实测先回 0202 再补 00）。读路径必须按"期望字节数"凑满整帧，
 *             不能收到一段就判完（Hub 传输层职责，本站不管）。
 *
 *             线程模型：单线程事件循环；全部 API 须在 XCoreApplication
 *             事件循环内调用。
 */
#ifndef HSFSERVERIODIGITAL_H
#define HSFSERVERIODIGITAL_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include <stdbool.h>
#include <stdint.h>

#include "XObject.h"
#include "XhsfLinkProto.h"   /* HSF_DIGITAL_CHANNELS（点数上限）。 */
#include "HsfServerBus.h"    /* HsfServerBusHeal：注入客户端自愈看门狗状态。 */
#include "XIoTable.h"        /* 第 4 代声明表（块/点/装配）。 */
#include "XModbusLink.h"     /* XModbusLink + XModbusBlockAddr。 */

struct XModbusHub;
struct XModbusClient;
struct XModbusVirtualModel;

/** @brief 一个通道组容纳的块数（DI 块 + DO 块）。 */
#define HSF_DIG_BLOCK_COUNT      2
/** @brief 在途 DO 写登记条数（writeFinished 对回用；写是低频动作，16 足够）。 */
#ifndef HSF_DIG_WRITE_PENDING
#define HSF_DIG_WRITE_PENDING    16
#endif

/**
 * @brief 在途 DO 写登记（writeFinished 按请求号对回用）。
 * @details 内部状态：writeDo 受理时登记请求号，writeFinished 到达时销账；
 *          落定失败时用记录的通道/目标电平打诊断日志。
 */
typedef struct HsfServerIoDigWriteWait {
    uint32_t m_reqId;          /**< 通道组分配的请求号；0 = 空位。 */
    uint16_t m_channel;        /**< DO 通道号（诊断日志用）。 */
    uint8_t  m_ext;            /**< 1 = 扩展模块（组 1）。 */
    uint8_t  m_on;             /**< 目标电平（诊断日志用）。 */
} HsfServerIoDigWriteWait;

/* ==================== 虚函数表定义（继承 XObject，不新增虚槽） ==================== */
XCLASS_DEFINE_BEGING(HsfServerIoDigital)
XCLASS_DEFINE_EXTEND_END(HsfServerIoDigital, XObject)

/**
 * @brief 数字量站运行态（本模块拥有其内部资源）。
 * @details 成员禁止直接访问，一律经 API 操作。
 *
 * @note  [角色号约定] 组内 role 空间按类型分段，与点类型一起唯一确定点：
 *          DI 通道 n → role = n              （0..31）
 *          DO 通道 n → role = 32 + n         （32..63）
 *        调用方只按"通道号 + 方向"操作，段基址由本模块翻译，外部不可见。
 *        扩展模块在自己的通道组里沿用同一段基址（role 空间按组隔离），
 *        逻辑通道号 = perDev + 组内 role。
 */
typedef struct HsfServerIoDigital {
    XObject m_class;                    /**< 第一成员：基类 XObject。 */
    struct XModbusHub* m_hub;           /**< 本站独占 Hub（自有）。 */
    struct XModbusClient* m_client;     /**< 主模块客户端（所有权在 Hub；TCP 或虚拟）。当前现场 = .13。 */
    struct XModbusClient* m_clientExt;  /**< 扩展模块客户端（所有权在 Hub；NULL=未装）。当前现场未配。 */
    struct XIoDataGroup* m_group;    /**< 主模块通道组（自有）。 */
    struct XModbusLink* m_link;         /**< 主模块链路（自有）。 */
    struct XIoDataGroup* m_groupExt; /**< 扩展模块通道组（自有；NULL=未装）。 */
    struct XModbusLink* m_linkExt;      /**< 扩展模块链路（自有；NULL=未装）。 */
    int m_devId;                        /**< 主模块设备句柄；<0=未挂。 */
    int m_devIdExt;                     /**< 扩展模块设备句柄；<0=未挂（=降级 16 点）。 */
    int m_channelCount;                 /**< 对外实际点数（16 或 32）。 */
    int m_channelsPerDev;               /**< 单台模块点数（每台 16）。 */
    int m_startAddr;                    /**< 远端起始地址（实测只能 0）。 */
    bool m_mounted;                     /**< 装配完成标志。 */
    /** @brief 是否由 mountWithClient(s) 注入客户端（模拟/单测）。
     *  [只对注入链路自愈] 真机装配（mount 建 TCP 客户端）不启用看门狗，
     *  行为与历史一致；注入的虚拟客户端没有重连实现，必须有服务端兜底。 */
    bool m_injected;
    HsfServerBusHeal m_heal;            /**< 主模块自愈看门狗（仅注入链路用）。 */
    HsfServerBusHeal m_healExt;         /**< 扩展模块自愈看门狗（同上）。 */
    /* ---- 第 4 代声明表（组借用的 spec 存放处；unmount 前必须有效）---- */
    XModbusBlockAddr m_blockAddr[2][HSF_DIG_BLOCK_COUNT];   /**< [组][块] 远端地址。 */
    XIoBlockSpec m_blockSpecs[2][HSF_DIG_BLOCK_COUNT];      /**< [组][块] 块声明。 */
    XIoPointSpec m_pointSpecs[2][2 * HSF_DIGITAL_CHANNELS]; /**< [组] 点声明（DI+DO 各 ≤16）。 */
    XIoTable m_table[2];                                    /**< [组] 声明表。 */
    /** @brief 组信号订阅（writeFinished 对回 + qualityChanged 诊断）。 */
    XConnection* m_writeConn;           /**< 主模块 writeFinished 订阅。 */
    XConnection* m_qualityConn;         /**< 主模块 qualityChanged 订阅。 */
    XConnection* m_writeConnExt;        /**< 扩展模块 writeFinished 订阅。 */
    XConnection* m_qualityConnExt;      /**< 扩展模块 qualityChanged 订阅。 */
    HsfServerIoDigWriteWait m_writeWait[HSF_DIG_WRITE_PENDING]; /**< 在途 DO 写登记。 */
} HsfServerIoDigital;

/* ==================== 类初始化 / 构造与析构 ==================== */

/**
 * @brief 初始化 HsfServerIoDigital 类的虚函数表（单例）。
 * @return 类虚拟函数表指针；不可释放。
 */
XVtable* HsfServerIoDigital_class_init(void);

/**
 * @brief 栈上初始化数字量站（未装配）。
 * @param st 目标对象；不能为 NULL，可为未初始化内存（内部先清零）。
 */
void HsfServerIoDigital_init(HsfServerIoDigital* st);

/* ==================== 装配 ==================== */

/**
 * @brief 装配并启动数字量站（TCP 客户端 + 16DI/16DO 点 + 轮询）。
 * @param st 目标站；不能为 NULL。
 * @param host 模块 IP（借用）。
 * @param port TCP 端口（502）。
 * @param unitId 从站 Unit ID（实测 1）。
 * @param channels 点数（1..16；超出按 16 夹紧）。
 * @param startAddr 远端起始地址（实测只能 0；>0 且会越界时夹回 0）。
 * @param pollMs 轮询周期（毫秒；缺省 200）。
 * @param timeoutMs 单帧超时（毫秒；该模块应答 0.4~0.8s，缺省 2000）。
 * @return 装配成功返回 true。
 * @note TCP 连不上**不**阻断装配：Hub 自带重连，插回网线后自愈。
 *       只有内存/装配本身失败才返回 false。
 */
bool HsfServerIoDigital_mount(HsfServerIoDigital* st, const char* host,
                              int port, int unitId, int channels,
                              int startAddr, int pollMs, int timeoutMs);

/**
 * @brief 用**外部给的客户端**装配数字量站（模拟设备/单测入口）。
 * @param st 目标站。
 * @param client Modbus 客户端（所有权转移给 Hub）。
 * @param channels 点数（1..HSF_DIG_CHANNELS）。
 * @param startAddr 远端起始地址（实测只能 0）。
 * @param pollMs 轮询周期（毫秒）。
 * @param timeoutMs 单帧超时（毫秒）。
 * @return 装配成功返回 true。
 *
 * @details [为什么需要这个入口] 把"设备物理层"抽象出来的关键在于：站模块
 *          不该关心客户端背后是 TCP、RTU 还是进程内模拟。本接口直接接收
 *          一个 XModbusClient*（XModbusVirtualClient 也是它），于是
 *          **同一个装配代码路径**既能接真设备也能接模拟设备——测试与
 *          现场用的是同一份装配逻辑，不会出现"测试通过但现场装配不同"。
 *
 *          [与 mount 的区别] mount 内部自己造 TCP 客户端并按 HSF_DIG_HOST_EXT
 *          探测结果决定是否聚合成 32 点；本接口不探测、不建第二个客户端，点数与
 *          客户端完全由调用方决定（模拟场景由模型决定能力）。
 */
bool HsfServerIoDigital_mountWithClient(HsfServerIoDigital* st,
                                        struct XModbusClient* client,
                                        int channels, int startAddr,
                                        int pollMs, int timeoutMs);

/**
 * @brief 用外部给的**主 + 扩展**两个客户端装配（32 点聚合的模拟/单测入口）。
 * @param st 目标站。
 * @param client 主模块客户端（所有权转移给 Hub）。
 * @param extClient 扩展模块客户端（所有权转移给 Hub；NULL=不聚合）。
 * @param channels 对外总点数（<= HSF_DIGITAL_CHANNELS；未超单台能力时
 *                 extClient 会被忽略并与 mount 的降级口径一致）。
 * @param startAddr 远端起始地址（实测只能 0）。
 * @param pollMs 轮询周期（毫秒）。
 * @param timeoutMs 单帧超时（毫秒）。
 * @return 装配成功返回 true。
 *
 * @details [为什么需要它] 32 点是**两台模块聚合**出来的。没有这个入口，
 *          模拟模式只能装 16 点、覆盖不到扩展模块那半区（逻辑点 16..31）
 *          上的点位——若某路阀接在那边，模拟联调就等于没覆盖到阀。
 *          [当前现场] 只剩 .13 单台 16 点（HSF_DIG_HOST_EXT 为空），
 *          阀点位全在 0..11；本入口保留给"将来再挂一台扩展"的模拟/单测。
 */
bool HsfServerIoDigital_mountWithClients(HsfServerIoDigital* st,
                                        struct XModbusClient* client,
                                        struct XModbusClient* extClient,
                                        int channels, int startAddr,
                                        int pollMs, int timeoutMs);

/**
 * @brief 拆除并释放全部内部资源（幂等；之后可重新 mount）。
 */
void HsfServerIoDigital_unmount(HsfServerIoDigital* st);

/* ==================== 读写 ==================== */

/**
 * @brief 读全部 DI（位图）。
 * @param st 目标站；NULL/未装配返回 false。
 * @param outMask 输出位图（bit n = DI 通道 n；不能为 NULL）。
 * @param outValid 输出是否至少有一路有效（可为 NULL）。
 * @return 至少读到一路有效数据返回 true。
 */
bool HsfServerIoDigital_readDi(const HsfServerIoDigital* st, uint32_t* outMask,
                               bool* outValid);

/**
 * @brief 读全部 DO（位图，读回线圈当前值）。
 * @param st 目标站。
 * @param outMask 输出位图（bit n = DO 通道 n；不能为 NULL）。
 * @param outValid 输出是否至少有一路有效（可为 NULL）。
 * @return 至少读到一路有效数据返回 true。
 */
bool HsfServerIoDigital_readDo(const HsfServerIoDigital* st, uint32_t* outMask,
                               bool* outValid);

/**
 * @brief 写单路 DO（走 FC05 单点写；**绝不**用 FC0F 整组写）。
 * @param st 目标站。
 * @param channel DO 通道号（0..channels-1）。
 * @param on 目标值（true=线圈置位）。
 * @return 写意图已受理返回 true；通道越界/未装配/链路拒绝返回 false。
 * @note  受理 ≠ 落定；第 4 代落定经组 writeFinished（按请求号）对回，
 *        本站只做诊断记录。调用方需要确认时，稍后再 readDo 回读。
 */
bool HsfServerIoDigital_writeDo(HsfServerIoDigital* st, int channel, bool on);

/**
 * @brief 读单路 DI 的**新鲜度**（该点现在是否仍可信）。
 * @param st 目标站；NULL/未装配返回 false。
 * @param channel DI 通道号（0..channels-1）。
 * @return true=已读到值 且 块质量为 Good（未过陈旧门限）。
 *
 * @details [为什么需要单点新鲜度而不是整站 bool] 32 点是**两台模块聚合**
 *          出来的（主模块提供 0..15、扩展模块提供 16..31）。两张各自的在线
 *          状态互相独立：扩展掉线时主模块仍然正常应答，整站层面"有数据"恒为真，
 *          但逻辑点 16..31 已不可信。电磁阀正好挂在这半区，若拿整站
 *          "有数据"当判据，就会得到"模块在线"的错误结论。
 */
bool HsfServerIoDigital_isDiFresh(const HsfServerIoDigital* st, int channel);

/**
 * @brief 读单路 DI（便捷；内部仍走组缓存，不额外发帧）。
 */
bool HsfServerIoDigital_readDiBit(const HsfServerIoDigital* st, int channel,
                                  bool* outOn);

/* ==================== 查询 ==================== */

/** @brief 是否装配完成。 */
bool HsfServerIoDigital_isMounted(const HsfServerIoDigital* st);

/** @brief 实际点数。 */
int HsfServerIoDigital_channelCount(const HsfServerIoDigital* st);

/** @brief 取站点 Hub（借用；抓帧/诊断用）。@warning 禁释放。 */
struct XModbusHub* HsfServerIoDigital_hub(const HsfServerIoDigital* st);

/**
 * @brief 运行期改本站轮询周期（采集配置应用入口；不必重启）。
 * @param st 目标站。
 * @param ms 轮询周期毫秒；<=0 = 停采（主 + 扩展两组全部块的采集调度都停，
 *           XIoDataGroup_setSchedule(0,false) 口径；写回正常周期即恢复）。
 * @return 全部块的调度已下发成功返回 true；未装配返回 false。
 * @details [为什么走站模块] 本站可能聚合两台设备（主 m_group/m_link + 扩展
 *          m_groupExt/m_linkExt），链路与块归本站所有——调用方只动一个
 *          Hub 设备句柄的话扩展模块不跟随（两台节拍漂移）。第 4 代内部
 *          换成 XIoDataGroup_setSchedule：设备节拍由链路按"块期望周期"
 *          自动汇总，不再手工 setPollInterval。
 */
bool HsfServerIoDigital_setPollMs(HsfServerIoDigital* st, int ms);

/**
 * @brief 取本站**模拟设备模型**（借用；仅当客户端是 XModbusVirtualClient 时非 NULL）。
 * @return 模型指针；真实设备或未装配返回 NULL。@warning 禁释放。
 * @details [用途] 模拟联调/自动化测试需要动态改模型的现场参数，例如把阀
 *          行程调短（不然一次开阀要等 10s）、模拟"行程开关没接线"、
 *          模拟"阀卡死"。这些是**模型的实验旋钮**，不是设备语义。
 * @note  通过 XModbusVirtualClient_model() 取；返回的是主模块的模型
 *        （32 点聚合时扩展模块是另一份，需要时用 simModelExt）。
 */
struct XModbusVirtualModel* HsfServerIoDigital_simModel(
    const HsfServerIoDigital* st);

/** @brief 取扩展模块的模拟模型（借用）；未装扩展或非模拟返回 NULL。 */
struct XModbusVirtualModel* HsfServerIoDigital_simModelExt(
    const HsfServerIoDigital* st);

/**
 * @brief 跑一拍自愈检查（仅 mountWithClient(s) 注入的链路有效）。
 * @param st 目标站；未装配/真机装配/未启用时为空操作。
 * @param nowMs 当前单调毫秒。
 * @return 本拍是否执行了自愈动作。
 *
 * @details [为什么数字量也要] 现场实测「电磁阀 · 6 路」数据一会儿有一会儿
 *          没有，与温湿度/流量计是同一个病根：注入客户端没有重连实现，设备
 *          一旦被判失联（或轮询定时器被误杀）DI/DO 读组就再也不提交，链路层
 *          按 5000ms 陈旧阈值把每路阀的到位反馈判成"不新鲜"，界面表现为
 *          间歇/永久陈旧。物理 TCP 装配（mount）不启用，现场设备行为不变。
 */
bool HsfServerIoDigital_watchdog(HsfServerIoDigital* st, uint64_t nowMs);

#ifdef __cplusplus
}
#endif
#endif /* HSFSERVERIODIGITAL_H */
