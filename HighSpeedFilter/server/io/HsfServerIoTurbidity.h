/**
 * @file       HsfServerIoTurbidity.h
 * @brief      服务端浊度仪站：站链路 + 站通道组 + 声明表装配 + XTurbidityMeter。
 * @details    在线浊度仪（上仪 WZT-701A 一类）挂在**路 B** 的 485 总线上，
 *             与电磁流量计同一条线、不同站号（现场：流量计 5、浊度仪 1/3）。
 *             做成独立模块而不是塞进 HsfServerIo，因为它的装配知识与其它站
 *             不同。
 *
 *             [协议口径来自真机手册 + 2026-11-09 板端实测]
 *               - FC03（**读保持寄存器**）读 0x0000 起每台各自的寄存器数
 *                 （站 1 WZT-701A=×2 仅浊度；第二台 ZHEYI-5100ZDY=×4 浊度+温度
 *                 同刻，实测文档 §5.2/§5.4）；
 *               - 浊度 32 位量的字序**逐台不同**：站 1=CDAB（低字在前，
 *                 手册 4.3.10.2）、第二台=DCBA（整字节反序=小端 float32，
 *                 实测文档 §5.3——按 CDAB 解该表会得出 1.1e-5 的假数且不
 *                 报错）。第 4 代起字序不再是设备层的运行期解码代码，而是
 *                 **声明表里的一条数据描述**：设备类导出两张实测口径表
 *                 （XTurbidityMeter_ioTableStation1 / ioTableStation3），
 *                 本站按台选表装配（换口径=换表，站与设备零改动）。
 *               - 值即 NTU（两位小数），不再除 100。
 *             见 WZT-701A 说明书 4.3.10.2 的可复现帧：
 *                 发送 01 03 00 00 00 02 C4 0B
 *                 回复 01 03 04 D7 0A 41 1F 92 1D  →  9.99 NTU
 *             [与流量计的差别] 流量计是 FC04 + 高字在前（ABCD）+ float/long
 *             混合；浊度仪是 FC03 + 逐台字序 + 纯 float32。**两者不能
 *             共用同一张声明表**，故各成一个模块。
 *
 *             [2026-12-06 XIoData 第 4 代] 装配与变频器站同款（一台从站
 *             一个链路）：
 *               XModbusLink_create(Hub, 设备号, 站号) + XIoDataGroup
 *               + 设备导出表经 XIoAssembly_mount 一次装完。映射段、虚拟
 *               地址、轮询节拍由链路自动完成——本站不再手工往映射表加段、
 *               不再订阅 Hub 值变化、不再自带采样定时器与陈旧判定。
 *               两台浊度仪是两台独立设备：各自的站对象各建各的组与链路，
 *               逐台开关/逐台周期走 HsfServerIoTurbidity_applyCollect
 *               （XIoDataGroup_setSchedule；旧的天文数字停采 hack
 *               删除）。
 *
 *             [质量口径] 只问 XIoDataGroup_quality/isGood：门限 =
 *             max(块声明基线, 实际刷新周期 × 3)，组统一判。2026-11-11
 *             「轮转 + 发帧前静默期」的抬升口径由编排层按装配事实算好后
 *             经 HsfServerIoTurbidity_setStaleMs 下发（基线只能抬长、
 *             抬不短）；站层与设备层都不再自设陈旧定时器。
 *
 *             [只读设备] 本站无控制面：仪表的标定/偏移量/清洗触发/报警限值
 *             都在仪表面板上做（手册 4.3.3 / 4.3.5 / 4.3.8），对外通讯只
 *             暴露测量值。故不提供任何写 API——设备语义的自然结果。
 *
 *             线程模型：单线程事件循环；全部 API 须在 XCoreApplication
 *             事件循环内调用。
 */
#ifndef HSFSERVERIOTURBIDITY_H
#define HSFSERVERIOTURBIDITY_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include <stdbool.h>
#include <stdint.h>

#include "XObject.h"

struct HsfServerBus;
struct XIoDataGroup;
struct XTurbidityMeter;
struct XModbusMapping;
struct XModbusLink;

/* ==================== 虚函数表定义（继承 XObject，不新增虚槽） ==================== */
XCLASS_DEFINE_BEGING(HsfServerIoTurbidity)
XCLASS_DEFINE_EXTEND_END(HsfServerIoTurbidity, XObject)

/**
 * @brief 一台浊度仪站（本模块拥有其内部资源）。
 * @details 成员禁止直接访问，一律经 API 操作。总线为借用：调用方保证
 *          其生命周期覆盖本站，并在总线销毁前先 unmount/析构本站。
 *          m_group / m_link 两个成员名保留：测试会直接访问。
 */
typedef struct HsfServerIoTurbidity {
    XObject m_class;                    /**< 第一成员：基类 XObject。 */
    struct HsfServerBus* m_bus;         /**< 所属总线（借用；NULL=未挂）。 */
    struct XIoDataGroup* m_group;    /**< 站通道组（自有）。 */
    struct XModbusLink* m_link;         /**< 站链路（自有；一台从站一个链路）。 */
    struct XTurbidityMeter* m_dev;      /**< 浊度仪设备抽象（自有）。 */
    XConnection* m_conn;                /**< 组 blockUpdated 订阅（温度首拍日志用）。 */
    int m_unitId;                       /**< 从站号（仪表"机号"）。 */
    int m_index;                        /**< 台号（0/1；名字与显示顺序用）。 */
    /** @brief 生效的陈旧基线（毫秒；记录口径用）。
     *  @details 判定本体在通道组（门限 = max(本基线, 实际刷新周期 × 3)，
     *           基线只能抬长抬不短）。0 = 不判陈旧（收到过即恒有效的覆盖
     *           语义）。站 1 的「轮转 + 发帧前静默期」抬升项由编排层按
     *           装配事实算好后经 setStaleMs 写入（2026-11-11 口径）。 */
    uint32_t m_staleMs;
    int m_regCount;                     /**< 本站一条帧的寄存器数（2=仅浊度；4=浊度+温度）。 */
    bool m_tempLogged;                  /**< 温度首拍是否已记日志（一次性事件，防刷屏）。 */
    bool m_mounted;                     /**< 装配完成标志（幂等与诊断）。 */
} HsfServerIoTurbidity;

/* ==================== 类初始化 / 构造与析构 ==================== */

/**
 * @brief 初始化 HsfServerIoTurbidity 类的虚函数表（单例）。
 * @return 类虚函数表指针；不可释放。
 */
XVtable* HsfServerIoTurbidity_class_init(void);

/**
 * @brief 栈上初始化浊度仪站（未装配）。
 * @param st 目标对象；不能为 NULL，可为未初始化内存（内部先清零）。
 */
void HsfServerIoTurbidity_init(HsfServerIoTurbidity* st);

/**
 * @brief 堆上创建浊度仪站。
 * @return 新对象；分配失败返回 NULL。@warning 用完须 XClassDelete。
 */
HsfServerIoTurbidity* HsfServerIoTurbidity_create(void);

/* ==================== 装配 ==================== */

/**
 * @brief 装配一台浊度仪站（链路 + 声明表 + 设备 + 启动采集）。
 * @param st 目标站；不能为 NULL。
 * @param bus 所属总线；借用，不能为 NULL。
 * @param map 映射表（**兼容签名保留**——第 4 代映射段由链路在登记块时
 *            自动登记，本站不再往映射表手工加段，传 NULL 也不构成装配
 *            失败）。
 * @param unitId 从站号（仪表"机号设置"里那个值）。
 * @param index 台号（0/1；用于显示名与诊断）。
 * @param vbase 兼容签名保留（旧虚拟地址口径；链路自动分配后的实际登记
 *              区间在装配日志里经 XModbusLink_queryBlock 打出）。
 * @param staleMs 陈旧判定基线（毫秒；0=不判陈旧；>0 经设备转发为所在块
 *                的组级基线）。
 * @param regCount 本站一条帧读的寄存器数（2=仅浊度 → 站 1 表；4=浊度+温度
 *                 同刻 → 站 3 表。字序/寄存器数都在表里）。
 * @param wordOrder 32 位量字序（XTurbidityMeterWordOrder 枚举值：0=CDAB、
 *                  1=ABCD、2=DCBA；第 4 代起仅作设备层的口径记录与装配
 *                  校验，解码由所选声明表决定）。
 * @param txQuietMs 发帧前总线静默期（毫秒；0=不设闸；经链路从站约束
 *                  m_preTxQuietMs 生效——站 1 在流量计 49 字节长帧后
 *                  需 ≥200ms 恢复期，ttyS4 实测 §8）。
 * @return 装配成功返回 true。
 * @note 必须在 HsfServerBus_start **之前**调用（链路订阅 Hub 信号须先于
 *       总线启动建立：Hub 的 valueChanged 是「变化才发」，首拍之后稳定量
 *       不再发——订阅晚一拍就拿不到初值）。
 * @note 幂等：已装配时返回 false（不重复装配）。
 * @note regCount 合法域 {2,4}：两张导出表各对应一种帧形（2 字/4 字），
 *       3 字帧没有对应表 ⇒ 装配早失败（映射段按表登记，乱值会静默改写
 *       协议口径，宁可早失败）。
 */
bool HsfServerIoTurbidity_mount(HsfServerIoTurbidity* st, struct HsfServerBus* bus,
                                struct XModbusMapping* map, int unitId,
                                int index, uint16_t vbase, uint32_t staleMs,
                                int regCount, int wordOrder, uint32_t txQuietMs);

/**
 * @brief 拆除并释放全部内部资源（幂等；之后可重新 mount）。
 * @param st 目标站；NULL 安全。
 * @note **必须在总线释放之前调用**（链路订阅 Hub 信号）。
 */
void HsfServerIoTurbidity_unmount(HsfServerIoTurbidity* st);

/* ==================== 运行期调度（逐台开关/周期/阈值） ==================== */

/**
 * @brief 应用本台采集调度（周期采集启停 + 节拍；逐台独立）。
 * @param st 目标站；不能为 NULL。
 * @param periodMs 目标采集周期（毫秒）；0 等价于停采。
 * @param enabled false = 停采（旧实现"把从站最小发送间隔顶成天文数字"
 *                hack 的替代口径；停用后本台按「未在线」判定，另一台照常）。
 * @return 应用成功 true；未装配或链路拒绝返回 false。
 * @note 两台浊度仪是两台独立设备：各站对象各调各的，互不拖累
 *       （站 1 有静默闸、站 3 没有，周期天然逐台）。
 */
bool HsfServerIoTurbidity_applyCollect(HsfServerIoTurbidity* st, uint32_t periodMs,
                                       bool enabled);

/**
 * @brief 运行期抬高本台的陈旧基线（毫秒；0=不判陈旧覆盖）。
 * @param st 目标站；不能为 NULL。
 * @param staleMs 基线；>0 经设备转发为所在块的组级基线（只能抬长）。
 * @return 应用成功 true；未装配返回 false。
 * @note 编排层按装配事实（轮转 + 本台静默期）算出的抬升项经此下发，
 *       与设备层 XTurbidityMeter_setStaleMs 同口径。
 */
bool HsfServerIoTurbidity_setStaleMs(HsfServerIoTurbidity* st, uint32_t staleMs);

/* ==================== 查询 ==================== */

/**
 * @brief 读当前浊度（NTU）。
 * @param st 目标站；NULL/未装配返回 false。
 * @param outNtu 输出浊度（调用方提供；可为 NULL——此时仅作有效判定）。
 * @return 数据有效返回 true 并写 outNtu；否则 false（outNtu 带出设备层
 *         最后一次有效值——可能是最后一次成功读数，调用方按返回值判定）。
 */
bool HsfServerIoTurbidity_ntu(const HsfServerIoTurbidity* st, double* outNtu);

/**
 * @brief 读当前水温（℃；仅带温度的机型，当前=站 3 ZHEYI-5100ZDY）。
 * @param st 目标站；NULL/未装配/机型无温度返回 false（outC 写 0）。
 * @param outC 输出温度（调用方提供；可为 NULL——此时仅作有无判定）。
 * @return 该站在线（组质量口径，与 ntu 同一闸）且设备解出过温度返回
 *         true 并写 outC。
 * @note [与浊度同刻] 带温度机型按 0x0000×4 一帧读浊度+温度（实测文档
 *       §5.2），两者的缓存来自同一帧回填。
 * @note [只进设备层/日志] 温度**不进**遥测推送帧与历史行（0x00010009
 *       形状与列集是铁律）；本接口供日志/诊断/将来按需扩展用。
 */
bool HsfServerIoTurbidity_tempC(const HsfServerIoTurbidity* st, double* outC);

/**
 * @brief 读 32 位原始寄存器位模式（诊断/口径反推用）。
 * @param st 目标站。
 * @param outBits 输出位模式（可为 NULL）。
 * @return 有数据返回 true；否则 false（outBits 写 0）。
 */
bool HsfServerIoTurbidity_raw(const HsfServerIoTurbidity* st, uint32_t* outBits);

/**
 * @brief 该台当前是否在线（在周期采集 且 组判 Good）。
 * @param st 目标站；NULL/未装配返回 false。
 */
bool HsfServerIoTurbidity_isOnline(const HsfServerIoTurbidity* st);

/**
 * @brief 查是否装配完成。
 */
bool HsfServerIoTurbidity_isMounted(const HsfServerIoTurbidity* st);

/** @brief 从站号（仪表机号）。 */
int HsfServerIoTurbidity_unitId(const HsfServerIoTurbidity* st);

/**
 * @brief 本台生效的陈旧基线（毫秒）。
 * @param st 目标站；NULL 返回 0。
 * @return 装配/运行期下发到组级基线的记录值（最终门限 = max(本值,
 *         实际刷新周期 × 3)，由组统一判）。诊断与回归锁用。
 */
uint32_t HsfServerIoTurbidity_staleMs(const HsfServerIoTurbidity* st);

/** @brief 台号（0/1）。 */
int HsfServerIoTurbidity_index(const HsfServerIoTurbidity* st);

/** @brief 取通道组（借用；诊断用）。@warning 禁释放。 */
struct XIoDataGroup* HsfServerIoTurbidity_group(const HsfServerIoTurbidity* st);

/** @brief 取设备对象（借用；诊断/装实验旋钮用）。@warning 禁释放。 */
struct XTurbidityMeter* HsfServerIoTurbidity_device(const HsfServerIoTurbidity* st);

#ifdef __cplusplus
}
#endif
#endif /* HSFSERVERIOTURBIDITY_H */
