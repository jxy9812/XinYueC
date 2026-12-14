/*
 * @file       HsfServerIoVfd.h
 * @brief      服务端变频器站：品牌装配（M512 声明表）+ 通道组 + 设备抽象。
 * @details    [2026-12-06 XIoData 第 4 代] 每路总线最多一个变频器站。装配
 *             知识全部来自品牌层：
 *               - 声明表 XVfdM512_ioTable（块 = 一帧能读的连续寄存器段，
 *                 点 = role → 块内字节偏移 + 数据描述，参数点全预声明）；
 *               - 从站约束 XVfdM512_unitProtocol（单帧读上限/只允许单写）。
 *             本模块只做「装配与启动」：
 *               XModbusLink_create(总线 Hub, 设备号, 站号) 建本站链路
 *               （一台从站一个链路；映射段、虚拟地址、轮询节拍由链路在
 *               登记块与设调度时自动完成，本模块不再手工编排）→
 *               XVfdDevice_mount(dev, group, link, 表) 一次装完（挂链路 +
 *               登记块点 + 设调度 + 绑语义槽 + 订阅组信号）→
 *               XIoDataGroup_start 启动采集与质量巡检。
 *
 *             [质量口径] 陈旧/离线由通道组统一判（门限 = max(块声明基线,
 *             实际刷新周期 × 3)）；站层与设备层不再各自写陈旧定时器。
 *             HsfServerIoVfd_applyStaleMs 只在需要时把基线抬高（落到组的
 *             块基线，基线只能抬长、抬不短），不在站层重复判陈旧。
 *
 *             线程模型：单线程事件循环；全部 API 须在 XCoreApplication
 *             事件循环内调用。
 */
#ifndef HSFSERVERIOVFD_H
#define HSFSERVERIOVFD_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include <stdbool.h>
#include <stdint.h>

#include "XObject.h"

struct HsfServerBus;
struct XModbusMapping;
struct XIoDataGroup;
struct XModbusLink;
struct XVfdM512;

/* ==================== 虚函数表定义（继承 XObject，不新增虚槽） ==================== */
XCLASS_DEFINE_BEGING(HsfServerIoVfd)
XCLASS_DEFINE_EXTEND_END(HsfServerIoVfd, XObject)

/**
 * @brief 一路变频器站的运行态（每路总线最多一个；本模块拥有其内部资源）。
 * @details 成员禁止直接访问，一律经 API 操作。总线为借用：调用方保证
 *          其生命周期覆盖本站，并在总线销毁前先 unmount/析构本站。
 *          m_group / m_link 两个成员名保留：测试会直接访问。
 */
typedef struct HsfServerIoVfd {
    XObject m_class;                        /**< 第一成员：基类 XObject。 */
    struct HsfServerBus* m_bus;             /**< 所属总线（借用）。 */
    struct XIoDataGroup* m_group;        /**< 站通道组（自有）。 */
    struct XModbusLink* m_link;             /**< 站链路（自有）。 */
    struct XVfdM512* m_dev;                 /**< 变频器设备（品牌层；自有）。 */
    int m_unitId;                           /**< 从站站号。 */
    int m_groupCount;                       /**< 本站周期采集块数（一圈轮转发读组的块数；周期 0 的按需块不算）。 */
    uint32_t m_staleMs;                     /**< 生效的快照陈旧基线（applyStaleMs 算得；最终门限由组按周期再放大）。 */
    bool m_mounted;                         /**< 装配完成标志。 */
} HsfServerIoVfd;

/* ==================== 类初始化 / 构造与析构 ==================== */

/**
 * @brief 初始化 HsfServerIoVfd 类的虚函数表（单例）。
 * @return 类虚函数表指针；不可释放。
 */
XVtable* HsfServerIoVfd_class_init(void);

/**
 * @brief 栈上初始化变频器站（未装配）。
 * @param st 目标对象；不能为 NULL，可为未初始化内存（内部先清零）。
 */
void HsfServerIoVfd_init(HsfServerIoVfd* st);

/* ==================== 装配 ==================== */

/**
 * @brief 在指定总线上装配变频器站（链路 + 声明表 + 设备 + 启动采集）。
 * @param st 目标站（调用方提供存储；内部先清零）。
 * @param bus 所属总线（借用；须已 open）。
 * @param map 总线的映射表（借用；**兼容签名保留**——第 4 代映射段由链路在
 *            登记块时自动登记进总线虚拟地址空间，本模块不再往映射表手工
 *            加段，传 NULL 也不再构成装配失败）。
 * @param unitId 从站站号（面板 PD-02=2）。
 * @param actionTimeoutMs 动作监督超时（毫秒）。
 * @param statusIntervalMs 状态快照发布周期（毫秒）。
 * @return 全部成功返回 true；任一步失败返回 false（st 已清理）。
 * @note 必须在 HsfServerBus_start 之前调用（链路订阅 Hub 信号须先于总线
 *       启动建立：Hub 的 valueChanged 是「变化才发」，订阅晚一拍就拿不到
 *       初值）。
 */
bool HsfServerIoVfd_mount(HsfServerIoVfd* st, struct HsfServerBus* bus,
                          struct XModbusMapping* map, int unitId,
                          int actionTimeoutMs, int statusIntervalMs);

/**
 * @brief 拆除变频器站（幂等；不触碰总线）。
 * @param st 目标站。
 * @note **必须在总线释放之前调用**（链路订阅 Hub 信号）。
 */
void HsfServerIoVfd_unmount(HsfServerIoVfd* st);

/* ==================== 查询 ==================== */

/**
 * @brief 取变频器设备（借用；控制/状态/编码走它）。
 * @return 设备指针；未装配返回 NULL。@warning 禁释放。
 */
struct XVfdM512* HsfServerIoVfd_device(const HsfServerIoVfd* st);

/**
 * @brief 本站是否已装配完成。
 */
bool HsfServerIoVfd_isMounted(const HsfServerIoVfd* st);

/**
 * @brief 按当前轮询节拍重算并下发快照陈旧基线。
 * @param st 变频器站；不能为 NULL。
 * @param pollMs 该总线的轮询节拍（毫秒；兜底口径，链路尚未回报实际周期时用）。
 * @return 生效的基线毫秒（0 = 未装配）。
 * @details [为什么阈值要跟着「轮转周期」走 2026-11-10 现场"变频器 --- 循环"]
 *          Hub 每拍只发**一个**读组 ⇒ 一圈要把本站的轮询块轮完 ⇒ 数据刷新
 *          节拍 = 轮询块数 × 拍长。基线短于一圈就盖不住 ⇒ 每隔两拍判一次
 *          陈旧、掩码清零 ⇒ 客户端变频器在「---」与真值之间来回闪。
 *          [第 4 代] 站层不再问 Hub：块的实际刷新周期由链路的 BlockPeriod
 *          槽如实回报（= 拍长 × 本站读组数，总线轮转已含在内），取链路
 *          回报值；尚未回报（首拍前）退回「pollMs × 轮询块数」估算。
 *          口径：基线 = max(HSF_VFD_STALE_MS, 轮转周期 × 2)（容一圈抖动），
 *          经 XVfdDevice_setStaleMs 落到组的块基线（基线只能把门限抬长；
 *          最终门限 = max(基线, 实际刷新周期 × 3) 由通道组判）。
 *          采集周期改了要重算（调用点在 HsfServerIo.c 的采集节拍应用处）。
 */
uint32_t HsfServerIoVfd_applyStaleMs(HsfServerIoVfd* st, int pollMs);

#ifdef __cplusplus
}
#endif
#endif /* HSFSERVERIOVFD_H */
