
/**
 * @file       HsfServerIoTempHum.h
 * @brief      服务端温湿度站：站链路 + 站通道组 + 声明表装配 + 设备抽象。
 * @details    温湿度模块（中盛 ZS-SHT30-1T-1H-5-36V-RS485）与变频器
 *             **共用同一条 485 总线**，只是从站号不同（4 vs 2）。做成独立
 *             模块而不是塞进 HsfServerIo，是因为它的装配知识与变频器完全
 *             不同（见 docs/温湿度采集模块_探测与验证_20261104.md）。
 *
 *             [2026-12-06 XIoData 第 4 代] 装配与变频器站同款（一台从站
 *             一个链路，XIoData.md 口径）：
 *               XModbusLink_create(Hub, 设备号, 站号) + XIoDataGroup
 *               + XTempHumTransmitter_ioTable()（设备导出的静态声明表）
 *               经 XIoAssembly_mount 一次装完。映射段、虚拟地址、轮询
 *               节拍由链路在登记块与设调度时自动完成——本模块不再手工往
 *               映射表加段、不再订阅 Hub 值变化、不再自带采样定时器与
 *               陈旧判定（旧的天文数字停采 hack 由
 *               HsfServerIoTempHum_applyCollect 的 enabled=false 取代）。
 *
 *             [从站协议约束]（实测，经 XModbusLink_setUnitLimits 交给链路）
 *               - 取数只用 FC04 读输入寄存器 0000H × 2（RTT p50 5.8ms）；
 *               - 块读上限 20（非 Modbus 通用 125）；
 *               - 不支持 FC10（写多寄存器）⇒ singleWriteOnly；
 *               - 非法请求静默丢弃（无 0x80 异常码）⇒ 失败只能靠超时判定，
 *                 故本站只读不写。
 *
 *             [质量口径] 陈旧/离线只在通道组判一次：门限 =
 *             max(块声明基线, 实际刷新周期 × 3)，下限 200ms。2026-11-10
 *             现场「采集周期改大后界面 --/真值来回抖」的根因（固定阈值
 *             短于周期 ⇒ 两拍之间必判陈旧）由组按链路回报的实际刷新周期
 *             天然满足，站层与设备层都不再自设陈旧定时器；运行期改周期/
 *             停用走 HsfServerIoTempHum_applyCollect，抬基线走
 *             HsfServerIoTempHum_setStaleMs（基线只能抬长、抬不短）。
 *
 *             [负温折返归属] 温度原生字 raw >= 10000 表示负温（真值 =
 *             -(raw-10000)×0.1，手册 2.1）。折返不是线性标度，声明表的
 *             数据描述（乘加两族）表达不了 ⇒ 折返仍留在本站：值从块的
 *             原始字节副本（XIoBlock_raw；Modbus 寄存器区高字节在前）解出
 *             后经 HsfServerIoTempHum_decodeTemp 折返，对外口径保持
 *             0.1 单位定点（219 = 21.9℃、-250 = -25.0℃）。设备抽象的
 *             内部值走声明表的线性描述、负温机型不折返，本站对外取值
 *             不经过它，负温读数不受影响。
 *
 *             线程模型：单线程事件循环；全部 API 须在 XCoreApplication
 *             事件循环内调用。
 */
#ifndef HSFSERVERIOTEMPHUM_H
#define HSFSERVERIOTEMPHUM_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include <stdbool.h>
#include <stdint.h>

#include "XObject.h"

struct HsfServerBus;
struct XIoDataGroup;
struct XTempHumTransmitter;
struct XModbusMapping;
struct XModbusLink;

/** @brief 温度通道在组内的 role（与设备声明表的 role 0 一致）。 */
#define HSF_TEMPHUM_ROLE_TEMP   0u
/** @brief 湿度通道在组内的 role（与设备声明表的 role 1 一致）。 */
#define HSF_TEMPHUM_ROLE_HUM    1u
/** @brief 本站寄存器数量（温度 + 湿度各一字；= 块的字数）。 */
#define HSF_TEMPHUM_REG_COUNT   2u

/* ==================== 虚函数表定义（继承 XObject，不新增虚槽） ==================== */
XCLASS_DEFINE_BEGING(HsfServerIoTempHum)
XCLASS_DEFINE_EXTEND_END(HsfServerIoTempHum, XObject)

/**
 * @brief 一路温湿度站（每路总线最多一个；本模块拥有其内部资源）。
 * @details 成员禁止直接访问，一律经 API 操作。总线为借用：调用方保证
 *          其生命周期覆盖本站，并在总线销毁前先 unmount/析构本站。
 *          m_group / m_link 两个成员名保留：测试会直接访问。
 */
typedef struct HsfServerIoTempHum {
    XObject m_class;                        /**< 第一成员：基类 XObject。 */
    struct HsfServerBus* m_bus;             /**< 所属总线（借用；NULL=未挂）。 */
    struct XIoDataGroup* m_group;        /**< 站通道组（自有）。 */
    struct XModbusLink* m_link;             /**< 站链路（自有；一台从站一个链路）。 */
    struct XTempHumTransmitter* m_dev;      /**< 温湿度设备抽象（自有）。 */
    int m_unitId;                           /**< 从站号。 */
    /** @brief 生效的陈旧基线（毫秒；记录口径用）。
     *  @details 判定本体在通道组（门限 = max(本基线, 实际刷新周期 × 3)，
     *           基线只能抬长抬不短）。0 = 不判陈旧（收到过即恒有效的
     *           覆盖语义，与设备层 setStaleMs(0) 同口径）。 */
    uint32_t m_staleMs;
    bool m_mounted;                         /**< 装配完成标志（幂等与诊断）。 */
} HsfServerIoTempHum;

/* ==================== 类初始化 / 构造与析构 ==================== */

/**
 * @brief 初始化 HsfServerIoTempHum 类的虚函数表（单例）。
 * @return 类虚函数表指针；不可释放。
 */
XVtable* HsfServerIoTempHum_class_init(void);

/**
 * @brief 栈上初始化温湿度站（未装配）。
 * @param st 目标对象；不能为 NULL，可为未初始化内存（内部先清零）。
 */
void HsfServerIoTempHum_init(HsfServerIoTempHum* st);

/**
 * @brief 堆上创建温湿度站。
 * @return 新对象；分配失败返回 NULL。不再使用时 XClassDelete。
 */
HsfServerIoTempHum* HsfServerIoTempHum_create(void);

/* ==================== 装配 ==================== */

/**
 * @brief 在指定总线上装配本站（链路 + 声明表 + 设备 + 启动采集）。
 * @param st 目标站；不能为 NULL。
 * @param bus 所属总线（借用；须已 open）。
 * @param map 总线的映射表（借用；**兼容签名保留**——第 4 代映射段由链路
 *            在登记块时自动登记进总线虚拟地址空间，本模块不再往映射表
 *            手工加段，传 NULL 也不再构成装配失败）。
 * @param unitId 从站站号（实测 4）。
 * @param vbase 兼容签名保留（旧虚拟地址口径；链路自动分配后本模块不占
 *              固定起点，只记入装配诊断）。
 * @param staleMs 陈旧判定基线（毫秒；0=不判陈旧；>0 经设备转发为所在块
 *                的组级基线，基线只能抬长、抬不短）。
 * @return 全部装配成功返回 true；任一步失败返回 false（已建部分自动回收）。
 * @note 必须在 HsfServerBus_start **之前**调用（链路订阅 Hub 信号须先于
 *       总线启动建立：Hub 的 valueChanged 是「变化才发」，首拍之后稳定量
 *       不再发——订阅晚一拍就拿不到初值，2026-11-04 实锅）。
 */
bool HsfServerIoTempHum_mount(HsfServerIoTempHum* st, struct HsfServerBus* bus,
                              struct XModbusMapping* map, int unitId,
                              uint16_t vbase, uint32_t staleMs);

/**
 * @brief 拆除本站（幂等；不触碰总线）。
 * @param st 目标站。
 * @note **必须在总线释放之前调用**：链路订阅了 Hub 信号，Hub 先死则
 *       链路析构退订会碰悬垂指针。
 */
void HsfServerIoTempHum_unmount(HsfServerIoTempHum* st);

/* ==================== 运行期调度（逐站开关/周期/阈值） ==================== */

/**
 * @brief 应用采集调度（周期采集启停 + 节拍；对应远端「采集配置」下发）。
 * @param st 目标站；不能为 NULL。
 * @param periodMs 目标采集周期（毫秒）；0 等价于停采。
 * @param enabled false = 停采（旧实现"把从站最小发送间隔顶成天文数字"
 *                hack 的替代口径；停用后本站按「未在线」判定）。
 * @return 应用成功 true；未装配或链路拒绝返回 false。
 * @note 运行期可反复调用（远端改采集周期/开关时由编排层转发）。
 */
bool HsfServerIoTempHum_applyCollect(HsfServerIoTempHum* st, uint32_t periodMs,
                                     bool enabled);

/**
 * @brief 运行期抬高陈旧基线（毫秒；0=不判陈旧覆盖）。
 * @param st 目标站；不能为 NULL。
 * @param staleMs 基线；>0 经设备转发为所在块的组级基线（只能抬长）。
 * @return 应用成功 true；未装配返回 false。
 * @note 与设备层 XTempHumTransmitter_setStaleMs 同口径：最终门限由组按
 *       max(基线, 实际刷新周期 × 3) 统一判。
 */
bool HsfServerIoTempHum_setStaleMs(HsfServerIoTempHum* st, uint32_t staleMs);

/* ==================== 查询 ==================== */

/**
 * @brief 取温湿度设备（借用；诊断取值走它）。
 * @return 设备指针；未装配返回 NULL。@warning 禁释放。
 */
struct XTempHumTransmitter* HsfServerIoTempHum_device(const HsfServerIoTempHum* st);

/**
 * @brief 读温湿度（0.1 单位定点）。
 * @param st 目标站；可为 NULL。
 * @param outTempC10 温度输出（0.1℃，可为负）；可为 NULL。
 * @param outHumPct10 湿度输出（0.1%RH）；可为 NULL。
 * @param outTempValid/outHumValid 质量输出（可为 NULL）。
 * @return 至少一项有有效数据返回 true；未装配或站未在线（停采/陈旧/离线）
 *         返回 false。
 * @note [两通道同帧同质] 温湿度两字在同一帧输入寄存器里，质量按块判，
 *       两个通道的有效位恒一致。值从块的原始字节副本解出并做负温折返
 *       （见文件头），与设备层内部值口径无关。
 */
bool HsfServerIoTempHum_values(const HsfServerIoTempHum* st,
                               int32_t* outTempC10, int32_t* outHumPct10,
                               bool* outTempValid, bool* outHumValid);

/**
 * @brief 本站是否已装配完成。
 */
bool HsfServerIoTempHum_isMounted(const HsfServerIoTempHum* st);

/* ==================== 纯解码助手（协议口径，供测试与诊断复用） ==================== */

/**
 * @brief 温度原生字 → 有符号 0.1℃ 定点（处理 raw>=10000 的负温折返）。
 * @param raw 输入寄存器 0000H 原值。
 * @return 有符号 0.1℃ 定点（10250 → -250 即 -25.0℃；219 → 219 即 21.9℃）。
 * @note 手册 2.1 的唯一负数表达方式；不实现则 -1℃ 会解成 999.9℃。
 */
int32_t HsfServerIoTempHum_decodeTemp(uint16_t raw);

/**
 * @brief 湿度原生字 → 0.1%RH 定点（无负数分支）。
 * @param raw 输入寄存器 0001H 原值。
 * @return 0.1%RH 定点（645 → 64.5%RH）。
 */
int32_t HsfServerIoTempHum_decodeHum(uint16_t raw);

#ifdef __cplusplus
}
#endif
#endif /* HSFSERVERIOTEMPHUM_H */
