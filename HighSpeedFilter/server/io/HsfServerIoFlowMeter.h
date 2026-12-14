
/**
 * @file       HsfServerIoFlowMeter.h
 * @brief      服务端电磁流量计站：站链路 + 通道组 + 设备声明表装配 + XFlowMeter 设备。
 * @details    电磁流量计（上自仪 LD 系列 / L_mag B 系列转换器）挂在**路 B**
 *             的独立 485 总线上，与路 A 的变频器/温湿度完全隔离。做成独立
 *             模块而不是塞进 HsfServerIo，因为它的装配知识与前两者不同。
 *
 *             [2026-12-06 XIoData 第 4 代] 本站只做「装配与启动」，不再
 *             自建数据通路：
 *               - 站链路 XModbusLink_create(总线 Hub, 设备号, 站号)（一台
 *                 从站一个链路）：映射段、虚拟地址、轮询节拍全部由它在
 *                 登记块与设调度时自动完成，本模块不再往 XModbusMapping
 *                 手工加段、不再直接问 Hub；
 *               - 设备侧事实来自设备类导出的静态声明表 XFlowMeter_ioTable()
 *                 （一块 = 变量区一帧 22 个寄存器 = 44 字节，点 = role →
 *                 块内字节偏移 + 数据描述），本站只把块行的 m_native 换成
 *                 Modbus 原生地址（XModbusBlockAddr：输入寄存器 0x1010 起
 *                 22 个字）后经 XIoAssembly_mount 一次装完；
 *               - XIoDataGroup_start 启动采集与质量巡检。
 *
 *             [一帧一块] 变量区 0x1010~0x1025 共 22 个寄存器，FC04 一条帧
 *             读回（连读上限实测 125 也 OK，22 个远在能力内；参数区不支持
 *             连读，但本站只读变量区，不受影响）。通道组保证块上全部点
 *             同拍解码完毕才发**一次** blockUpdated——瞬时流量/流速/累积量
 *             这些 32 位量读到的高低字必然同源，旧「逐地址重喂」与
 *             「22 个 role 各发一次信号」的风暴随之消失。
 *
 *             [32 位量的拼装归属] 拼装由 **XFlowMeter 设备层**完成；本站
 *             装配的硬约束是：32 位字的点必须恒等标度（1/1/0、无符号），
 *             否则标度运算会破坏 IEEE754 位模式——该约束已写死在设备
 *             声明表的点行里（U16 直通），站层无需也无法再干预。
 *
 *             [质量口径] 只有一套，在通道组判（按块）：站层不写陈旧
 *             定时器、不再问 Hub 的 pointValid。陈旧门限 =
 *             max(块声明基线, 实际刷新周期 × 3)，由组统一执行；运行期
 *             改采集周期不再需要站层联动——门限随链路回报的实际刷新
 *             周期自动放大。管道静止不再受害：Hub 对稳定块发周期心跳，
 *             链路每来一拍都发 BlockData，块级「最近成功时刻」持续推进。
 *
 *             线程模型：单线程事件循环；全部 API 须在 XCoreApplication
 *             事件循环内调用。
 */
#ifndef HSFSERVERIOFLOWMETER_H
#define HSFSERVERIOFLOWMETER_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include <stdbool.h>
#include <stdint.h>

#include "XhsfLinkProto.h"   /* HsfDeviceHealth_*（健康等级枚举）。 */
#include "XObject.h"

struct HsfServerBus;
struct XIoDataGroup;
struct XFlowMeter;
struct XModbusMapping;
struct XModbusLink;

/* ==================== 虚函数表定义（继承 XObject，不新增虚槽） ==================== */
XCLASS_DEFINE_BEGING(HsfServerIoFlowMeter)
XCLASS_DEFINE_EXTEND_END(HsfServerIoFlowMeter, XObject)

/**
 * @brief 一路电磁流量计站（每路总线最多一个；本模块拥有其内部资源）。
 * @details 成员禁止直接访问，一律经 API 操作。总线为借用：调用方保证
 *          其生命周期覆盖本站，并在总线销毁前先 unmount/析构本站。
 *          m_group / m_link 两个成员名保留：测试会直接访问。
 */
typedef struct HsfServerIoFlowMeter {
    XObject m_class;                        /**< 第一成员：基类 XObject（信号接收者身份）。 */
    struct HsfServerBus* m_bus;             /**< 所属总线（借用；NULL=未挂）。 */
    struct XIoDataGroup* m_group;        /**< 本站通道组（自有；块/点随组托管）。 */
    struct XModbusLink* m_link;             /**< 本站 Modbus 链路（自有；须先于总线释放前拆除）。 */
    struct XFlowMeter* m_dev;               /**< 流量计设备抽象（自有）。 */
    int m_unitId;                           /**< 从站站号。 */
    /** @brief 陈旧基线镜像（毫秒）。
     *  @details [兼容镜像] 第 4 代质量只在通道组判（门限 =
     *           max(块声明基线, 实际刷新周期 × 3)），本成员**不再参与
     *           质量判定**；保留是因为 HsfServerIo.c 的运行期改周期路径
     *           直接写入本成员（该文件尚未迁移），仅作诊断口径。
     *           mount 的 staleMs 参数也记录在这里。 */
    uint32_t m_staleMs;
    bool m_mounted;                         /**< 装配完成标志（幂等与诊断）。 */
} HsfServerIoFlowMeter;

/* ==================== 类初始化 / 构造与析构 ==================== */

/**
 * @brief 初始化 HsfServerIoFlowMeter 类的虚函数表（单例）。
 * @return 类虚函数表指针；不可释放。
 */
XVtable* HsfServerIoFlowMeter_class_init(void);

/**
 * @brief 栈上初始化流量计站（未装配）。
 * @param st 目标对象；不能为 NULL，可为未初始化内存（内部先清零）。
 */
void HsfServerIoFlowMeter_init(HsfServerIoFlowMeter* st);

/**
 * @brief 堆上创建流量计站。
 * @return 新对象；分配失败返回 NULL。不再使用时 XClassDelete。
 */
HsfServerIoFlowMeter* HsfServerIoFlowMeter_create(void);

/* ==================== 装配 ==================== */

/**
 * @brief 在指定总线上装配本站（链路 + 声明表 + 设备 + 启动采集）。
 * @param st 目标站；不能为 NULL。
 * @param bus 所属总线（借用；须已 open）。
 * @param map 总线的映射表（借用；**兼容签名保留**——第 4 代映射段由链路
 *            在登记块时自动登记进总线虚拟地址空间，本模块不再往映射表
 *            手工加段，传 NULL 也不再构成装配失败）。
 * @param unitId 从站站号（本机实测 5）。
 * @param vbase 旧口径的本站虚拟地址起点（**兼容签名保留**；虚拟地址现由
 *               链路分配，要查块的落点用 XModbusLink_queryBlock）。
 * @param staleMs 数据陈旧判定基线（毫秒；经 XFlowMeter_setStaleMs 落到组
 *                的块基线，0 = 用声明表基线。最终门限 =
 *                max(本基线, 实际刷新周期 × 3)，由通道组判；基线只能把
 *                门限抬长，抬不短）。
 * @return 全部装配成功返回 true；任一步失败返回 false（已建部分自动回收）。
 * @note 必须在 HsfServerBus_start **之前**调用：链路订阅 Hub 信号须先于
 *       总线启动建立（Hub 的 valueChanged「变化才发 + 稳定块周期心跳」，
 *       订阅晚一拍就收不到首拍数据，装配期块的全链路就少一拍初值）。
 */
bool HsfServerIoFlowMeter_mount(HsfServerIoFlowMeter* st, struct HsfServerBus* bus,
                                struct XModbusMapping* map, int unitId,
                                uint16_t vbase, uint32_t staleMs);

/**
 * @brief 拆除本站（幂等；不触碰总线）。
 * @param st 目标站。
 * @note **必须在总线释放之前调用**：本站链路订阅了 Hub 信号，Hub 先死则
 *       链路析构里的退订会碰悬垂指针。
 */
void HsfServerIoFlowMeter_unmount(HsfServerIoFlowMeter* st);

/* ==================== 查询 ==================== */

/**
 * @brief 取流量计设备（借用；遥测取值/编码走它）。
 * @return 设备指针；未装配返回 NULL。@warning 禁释放。
 */
struct XFlowMeter* HsfServerIoFlowMeter_device(const HsfServerIoFlowMeter* st);

/**
 * @brief 读流量计快照（物理量 + 单位代码 + 报警位 + 质量）。
 * @param st 目标站；可为 NULL。
 * @param outFlow 瞬时流量输出（物理量单位由 outFlowUnit 给出）；可为 NULL。
 * @param outSpeed 瞬时流速输出（m/s）；可为 NULL。
 * @param outForwardTotal 正向累积量输出；可为 NULL。
 * @param outReverseTotal 反向累积量输出；可为 NULL。
 * @param outFlowUnit 瞬时流量单位枚举（XFlowMeterFlowUnit）；可为 NULL。
 * @param outTotalUnit 累积总量单位枚举（XFlowMeterTotalUnit）；可为 NULL。
 * @param outAlarms 报警位（XFlowMeterAlarm 位掩码）；可为 NULL。
 * @param outValid 数据质量输出；可为 NULL。
 * @return 至少有一项有效数据返回 true；未装配或全部无效返回 false。
 * @note 质量取通道组块级质量（Good = 最近一帧采集成功且未超陈旧门限），
 *       22 个字一条帧同拍成败，问首字所在块即可代表整帧。
 */
bool HsfServerIoFlowMeter_values(const HsfServerIoFlowMeter* st,
                                 double* outFlow, double* outSpeed,
                                 double* outForwardTotal, double* outReverseTotal,
                                 int* outFlowUnit, int* outTotalUnit,
                                 int* outAlarms, bool* outValid);

/**
 * @brief 本站是否已装配完成。
 */
bool HsfServerIoFlowMeter_isMounted(const HsfServerIoFlowMeter* st);

/**
 * @brief 立即采一拍（向通道组受理一次显式读）。
 * @param st 目标站；未装配返回 false。
 * @return 请求受理成功返回 true；无链路/链路拒绝返回 false。
 * @note  [第 4 代全异步契约] 受理与完成分离：本接口只发起请求、立即返回，
 *        不再同步喂值。数据经 blockUpdated 到达（点值在下一次事件循环
 *        更新），完成另有 readFinished；正常节拍由链路的周期采集驱动，
 *        本接口供「要最新值」的场合（如请求快照前强制刷新）与单测使用。
 *        重复调用只是多受理一次读，无其它副作用。
 */
bool HsfServerIoFlowMeter_sampleNow(HsfServerIoFlowMeter* st);

/**
 * @brief 流量计健康等级（告警口径的唯一事实源）。
 * @param alarms 告警位掩码（XFlowMeterAlarm 位序：0=上限 1=下限 2=空管
 *               3=系统）。
 * @param valid 是否有有效遥测。
 * @return HsfDeviceHealth_* 之一：系统报警⇒Warning；否则有数据⇒Ok、
 *         无数据⇒Stale。
 * @details [只有系统报警算设备告警] 四个报警位里「空管」是**工况信息**：
 *          泵停/无流时必然置位（板端实测 alarms=4 即空管位，流量 0.0 属
 *          正常停机态）。早先「alarms != 0 ⇒ 故障」把首页显示成
 *          「电磁流量计 故障」。Python 侧同口径：仅系统报警 ⇒
 *          HEALTH_WARNING、err=0、文本「流量计系统报警」。
 *          放在 io 层是为了让健康判定只有一处实现（首页设备表、服务端
 *          健康快照、回归锁共用），也便于单测直接钉它。
 *          [读不到 ≠ 空管] 数据无效（valid=false）时 alarms 不可信，
 *          健康按 Stale 口径——调用方须先取有效值再谈报警位。
 */
int HsfServerIoFlowMeter_health(int alarms, bool valid);

#ifdef __cplusplus
}
#endif
#endif /* HSFSERVERIOFLOWMETER_H */
