
/**
 * @file       XFlowMeter.h
 * @brief      电磁流量计设备抽象公开 API。
 * @details    对齐 Qt 无直接对应类（语义对标工业现场电磁流量计，如上自仪
 *             LD 系列 / L_mag B 系列转换器）。设计对齐 XIoData 第 4 代
 *             契约（2026-12-06）：纯业务层设备，只依赖通道接口族——
 *             通道组登记的点（XIoPoint* 直传）与组的两个信号（按块过滤），
 *             **不关心数据来自何处**；任何总线都经 Industry/XIoData 的
 *             链路适配在装配期注入（attach，借用不拥有）。本类永不 include
 *             任何具体传输头文件，全文不出现任何具体协议的名字。
 *
 *             [数据流入：一帧一次 blockUpdated]
 *             本类订阅组的 blockUpdated（按块 id 过滤）：一帧到 → 一次通知
 *             → 本类把 22 个点读一遍、重算快照。旧实现「22 个 role 每个
 *             各发一次信号、设备逐条重算」的信号风暴在通道层收成一次。
 *
 *             [多字字段：32 位量跨两个 16 位寄存器]
 *             本设备的核心量（瞬时流量、瞬时流速、流量百分比、电导比、
 *             正/反向累积量的整数与小数部分）都是 32 位（IEEE754 float
 *             或 32 位整型），在报文里占**连续两个寄存器、高字在前**。
 *             通道层把它们声明成两个 U16 点（见 XFlowMeter_ioTable），
 *             本类按 bits = ((uint32_t)hi << 16) | lo 合成 32 位——
 *             **同时刻快照由「一块 = 一帧」保证**：块更新通知到达时该块
 *             全部点已解码完毕，两个字读到的必然是同一帧，绝不会出现
 *             「新高位 + 旧低位」的中间态。旧实现为凑同帧而直读链路
 *             原始字的特例已删除：设备层只读点，不认识链路。
 *
 *             [值类型] 全部物理量为 double：累积量可到千万级，定点 int32
 *             装不下；且与 XVfdDevice 的频率/电压等量口径一致。
 *
 *             [质量口径] 只有一套，在通道组判（按块）：设备层只问
 *             XIoDataGroup_quality / isGood，并订阅组 qualityChanged
 *             在翻转沿转发本设备的 qualityChanged。本类**不再有自己的
 *             陈旧定时器**；陈旧门限 = max(块声明基线, 实际刷新周期 × 3)。
 *
 *             [声明表] 本型号的寄存器布局与编码（哪个 role 落在块内第几
 *             字节、U16/位域、字节摆法）是**设备侧事实**，导出为静态
 *             声明表 XFlowMeter_ioTable() 供装配层挂到通道组与链路上；
 *             块的原生地址 m_native 指向 XFlowMeterRegWindow（协议中立的
 *             「远端寄存器窗口」描述，如何映射到具体总线由链路实现解释）。
 *
 *             [只读设备] 本类无控制面：不提供写参数 / 累积量清零。设备语义
 *             的自然结果（对齐 XDiffPressureGauge）。若将来需要写参数，
 *             按 XVfdDevice 的参数读写形态另开一组 API，不在本类里混进
 *             链路知识。
 *
 *             设备对象为句柄性质：禁止拷贝/移动语义；对象可能在自身信号
 *             调用栈上被删除时，调用方必须使用 XObject_deleteLater。
 */
#ifndef XFLOWMETER_H
#define XFLOWMETER_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XObject.h"
#include "XIoData/XIoDataGroup.h"
#include "XIoData/XIoTable.h"

#if XINDUSTRY_ON && XFLOW_METER_ON

/**
 * @brief 语义槽号（role）。
 * @details 与本型号手册变量区 0x1010~0x1025 共 22 个寄存器一一对应，按下表
 *          顺序连续编号（role 即组内下标，故必须 0 基连续）。寄存器布局与
 *          编码的**正式口径**在导出声明表 XFlowMeter_ioTable() 里：
 *
 *          | role  | 格式（报文） | 内容                     |
 *          |-------|--------------|--------------------------|
 *          | 0/1   | Float  HI/LO | 瞬时流量                 |
 *          | 2/3   | Float  HI/LO | 瞬时流速                 |
 *          | 4/5   | Float  HI/LO | 流量百分比               |
 *          | 6/7   | Float  HI/LO | 流体电导比               |
 *          | 8/9   | Long   HI/LO | 正向累积数值整数部分     |
 *          | 10/11 | Float  HI/LO | 正向累积数值小数部分     |
 *          | 12/13 | Long   HI/LO | 反向累积数值整数部分     |
 *          | 14/15 | Float  HI/LO | 反向累积数值小数部分     |
 *          | 16    | U16          | 瞬时流量单位（见下枚举） |
 *          | 17    | U16          | 累积总量单位（见下枚举） |
 *          | 18    | 位           | 上限报警（1=报警）       |
 *          | 19    | 位           | 下限报警                 |
 *          | 20    | 位           | 空管报警                 |
 *          | 21    | 位           | 系统报警                 |
 *
 *          多字量的两个 role 必须相邻且高字在前，本类据此按 (role, role+1)
 *          成对拼装 32 位；装配层用声明表装配即可保证这一点。
 */
typedef enum XFlowMeterRole {
    XFlowMeterRole_InstantFlowHi = 0,  /**< 瞬时流量 高字。 */
    XFlowMeterRole_InstantFlowLo = 1,  /**< 瞬时流量 低字。 */
    XFlowMeterRole_InstantSpeedHi = 2, /**< 瞬时流速 高字。 */
    XFlowMeterRole_InstantSpeedLo = 3, /**< 瞬时流速 低字。 */
    XFlowMeterRole_FlowPercentHi = 4,  /**< 流量百分比 高字。 */
    XFlowMeterRole_FlowPercentLo = 5,  /**< 流量百分比 低字。 */
    XFlowMeterRole_ConductivityHi = 6, /**< 流体电导比 高字。 */
    XFlowMeterRole_ConductivityLo = 7, /**< 流体电导比 低字。 */
    XFlowMeterRole_ForwardIntHi = 8,   /**< 正向累积整数 高字。 */
    XFlowMeterRole_ForwardIntLo = 9,   /**< 正向累积整数 低字。 */
    XFlowMeterRole_ForwardFracHi = 10, /**< 正向累积小数 高字。 */
    XFlowMeterRole_ForwardFracLo = 11, /**< 正向累积小数 低字。 */
    XFlowMeterRole_ReverseIntHi = 12,  /**< 反向累积整数 高字。 */
    XFlowMeterRole_ReverseIntLo = 13,  /**< 反向累积整数 低字。 */
    XFlowMeterRole_ReverseFracHi = 14, /**< 反向累积小数 高字。 */
    XFlowMeterRole_ReverseFracLo = 15, /**< 反向累积小数 低字。 */
    XFlowMeterRole_InstantFlowUnit = 16, /**< 瞬时流量单位（XFlowMeterFlowUnit）。 */
    XFlowMeterRole_TotalUnit = 17,     /**< 累积总量单位（XFlowMeterTotalUnit）。 */
    XFlowMeterRole_UpperAlarm = 18,    /**< 上限报警（1=报警）。 */
    XFlowMeterRole_LowerAlarm = 19,    /**< 下限报警。 */
    XFlowMeterRole_EmptyAlarm = 20,    /**< 空管报警。 */
    XFlowMeterRole_SystemAlarm = 21,   /**< 系统报警。 */
    XFlowMeterRole_Count = 22          /**< 槽位总数（装配用上界，非真实槽）。 */
} XFlowMeterRole;

/**
 * @brief 报文中的物理量（供统一查询/信号用；一量对应两个 role）。
 */
typedef enum XFlowMeterQuantity {
    XFlowMeterQuantity_InstantFlow = 0, /**< 瞬时流量。 */
    XFlowMeterQuantity_InstantSpeed,    /**< 瞬时流速。 */
    XFlowMeterQuantity_FlowPercent,     /**< 流量百分比。 */
    XFlowMeterQuantity_Conductivity,    /**< 流体电导比。 */
    XFlowMeterQuantity_ForwardTotal,    /**< 正向累积量（整数部分 + 小数部分）。 */
    XFlowMeterQuantity_ReverseTotal,    /**< 反向累积量（整数部分 + 小数部分）。 */
    XFlowMeterQuantity_Count            /**< 量总数（非真实量）。 */
} XFlowMeterQuantity;

/**
 * @brief 报警位（四类告警各占一位）。
 */
typedef enum XFlowMeterAlarm {
    XFlowMeterAlarm_None = 0,          /**< 无报警。 */
    XFlowMeterAlarm_Upper = 1 << 0,    /**< 上限报警。 */
    XFlowMeterAlarm_Lower = 1 << 1,    /**< 下限报警。 */
    XFlowMeterAlarm_EmptyPipe = 1 << 2,/**< 空管报警。 */
    XFlowMeterAlarm_System = 1 << 3    /**< 系统报警。 */
} XFlowMeterAlarm;

/**
 * @brief 瞬时流量单位（报文 0x1020 代码表）。
 * @note 代码来自协议表 3-1；0x1020 是**仪表侧可改**的，故必须跟随数据读上来
 *       做标度，不能用编译期常量假设（现场口径：站 5 上行单位码 5=m³/h）。
 */
typedef enum XFlowMeterFlowUnit {
    XFlowMeterFlowUnit_LPS = 0,  /**< L/S。 */
    XFlowMeterFlowUnit_LPM = 1,  /**< L/M。 */
    XFlowMeterFlowUnit_LPH = 2,  /**< L/H。 */
    XFlowMeterFlowUnit_M3S = 3,  /**< M3/S。 */
    XFlowMeterFlowUnit_M3M = 4,  /**< M3/M。 */
    XFlowMeterFlowUnit_M3H = 5,  /**< M3/H。 */
    XFlowMeterFlowUnit_TS = 6,   /**< T/S。 */
    XFlowMeterFlowUnit_TM = 7,   /**< T/M。 */
    XFlowMeterFlowUnit_TH = 8,   /**< T/H。 */
    XFlowMeterFlowUnit_GPS = 9,  /**< GPS（加仑/秒）。 */
    XFlowMeterFlowUnit_GPM = 10, /**< GPM（加仑/分）。 */
    XFlowMeterFlowUnit_GPH = 11, /**< GPH（加仑/时）。 */
    XFlowMeterFlowUnit_Unknown = 0xFF /**< 未知代码（保留位/超界）。 */
} XFlowMeterFlowUnit;

/**
 * @brief 累积总量单位（报文 0x1021 代码表）。
 * @note B 型及 511 型转换器为 0~3；C 型转换器为 0~11（含精度档）。代码 4~11
 *       在 C 型上表示 M3/T/USG 的不同小数位，本枚举按 B 型口径给出基础单位，
 *       精度档由调用方按 XFlowMeter_totalUnitCode 自行解释。
 */
typedef enum XFlowMeterTotalUnit {
    XFlowMeterTotalUnit_L = 0,   /**< L。 */
    XFlowMeterTotalUnit_M3 = 1,  /**< M3。 */
    XFlowMeterTotalUnit_T = 2,   /**< T。 */
    XFlowMeterTotalUnit_USG = 3, /**< USG（美制加仑）。 */
    XFlowMeterTotalUnit_Unknown = 0xFF /**< 未知代码。 */
} XFlowMeterTotalUnit;

/**
 * @brief 电磁流量计错误码。
 */
typedef enum XFlowMeterError {
    XFlowMeterError_None = 0,          /**< 无错误。 */
    XFlowMeterError_NotAttached,       /**< 输入未挂接，操作被拒绝。 */
    XFlowMeterError_Internal           /**< 内部资源失败。 */
} XFlowMeterError;

/**
 * @brief 本型号数据块的「远端寄存器窗口」（协议中立的不透明地址描述）。
 * @details 只表达**设备侧事实**：手册变量区从第 m_start 个远端寄存器起连续
 *          m_count 个。它对通道核心完全不透明（XIoBlockSpec.m_native 只是
 *          一个指针）；它如何落到某条具体总线上（区类型、帧边界、站号）
 *          由链路实现解释。走具体协议总线的装配层若需要别的地址形态，
 *          自建块声明（拷 XFlowMeter_ioTable() 的块行、m_native 换成自家
 *          地址结构）后与本表的点行组表装配即可。
 */
typedef struct XFlowMeterRegWindow {
    uint16_t m_start;          /**< 远端起始寄存器号（手册变量区起点）。 */
    uint16_t m_count;          /**< 一帧读回的寄存器个数。 */
} XFlowMeterRegWindow;

/* ==================== 虚函数表定义（继承 XObject，不新增虚槽） ==================== */
XCLASS_DEFINE_BEGING(XFlowMeter)
XCLASS_DEFINE_EXTEND_END(XFlowMeter, XObject)

/**
 * @brief XFlowMeter 电磁流量计。
 * @details 成员禁止直接访问，一律经 API 操作。通道组与点均为借用，
 *          不拥有：调用方保证其生命周期覆盖流量计，并在其销毁前 detach
 *          或先删流量计。
 */
typedef struct XFlowMeter {
    XObject m_class;                    /**< 第一个成员，基类 XObject，由 XClass 管理，禁止手工修改。 */
    XIoDataGroup* m_group;           /**< 通道组（借用，可为 NULL=未挂接）；数据与信号经组分发。 */
    XIoPoint* m_points[XFlowMeterRole_Count]; /**< 点表（role 作下标；NULL=该 role 未登记）。 */
    bool m_pairBound[XFlowMeterQuantity_Count]; /**< 该量的两个 role 是否都已绑定（可解 32 位）。 */
    double m_values[XFlowMeterQuantity_Count];  /**< 最近物理量值[量]（double；未收到为 0）。 */
    uint16_t m_flowUnitCode;            /**< 瞬时流量单位代码（原样保留，便于诊断）。 */
    uint16_t m_totalUnitCode;           /**< 累积总量单位代码。 */
    uint8_t m_alarmBits;                /**< 报警位（XFlowMeterAlarm 位掩码）。 */
    bool m_received;                    /**< 是否收到过至少一拍。 */
    uint64_t m_lastChangeMs;            /**< 最近一帧到达时刻（毫秒；XDateTime 口径）。 */
    uint32_t m_staleMs;                 /**< 最近一次设置的陈旧基线（毫秒；镜像，转发给组；0=恢复声明值）。 */
    bool m_signalAttached;              /**< 组 blockUpdated/qualityChanged 是否已订阅。 */
    bool m_quality;                     /**< 上次发布的质量（翻转沿才发信号）。 */
    uint8_t m_publishedAlarms;          /**< 上次发布的报警位（翻转沿才发信号）。 */
} XFlowMeter;

/* ==================== 虚函数表初始化 / 构造与析构 ==================== */

/**
 * @brief 初始化 XFlowMeter 类的虚函数表（单例）。
 * @return 类虚函数表指针；不可释放。
 */
XVtable* XFlowMeter_class_init(void);

/**
 * @brief 栈上初始化电磁流量计。
 * @param obj 目标对象；不能为 NULL，可为未初始化内存（内部先清零）。
 * @return 无。参数为 NULL 时不执行任何操作。
 * @note 与 XClassDeinit 成对出现；初始未挂接。
 */
void XFlowMeter_init(XFlowMeter* obj);

/**
 * @brief 堆上创建电磁流量计。
 * @return 新对象；内存分配失败返回 NULL。不再使用时必须 XClassDelete；
 *         对象可能仍被信号链引用时改用 XObject_deleteLater。
 */
XFlowMeter* XFlowMeter_create(void);

/* ==================== 声明表（装配期用） ==================== */

/**
 * @brief 取本型号的通道声明表（静态 const，禁释放）。
 * @return 声明表指针；不可释放。
 * @details 一张表说清本型号的全部通道事实：
 *            - 一块 = 本型号一帧（手册变量区 22 个寄存器 = 44 字节，块 id 0；
 *              期望周期 1000ms、陈旧基线 5000ms——基线取旧设备层缺省值，
 *              装配层可按真实总线节拍用 XIoDataGroup_setStaleMs 调整）；
 *            - 22 个点 = role → 块内字节偏移 + 数据描述：多字量拆成两个
 *              U16 字点（高字在前、大端拼装在本类完成），单位是 U16 码点，
 *              四个报警是位域点（XIO_BITS，1=报警）。
 *          块的原生地址 m_native 指向静态 XFlowMeterRegWindow{0x1010, 22}；
 *          内存链路等不解释原生地址的链路可直接挂本表（测试即如此）。
 * @note  启动采集（XIoDataGroup_start）由调用方决定。
 */
const XIoTable* XFlowMeter_ioTable(void);

/* ==================== 装配（借用注入，解耦点） ==================== */

/**
 * @brief 挂接通道组（本设备按 role 从组内取全部点）。
 * @param self 目标流量计；不能为 NULL。
 * @param group 通道组（已装配好本设备的 22 个 role）；借用，不能为 NULL。
 * @return 订阅成功且至少绑定一个量返回 true；参数非法或订阅失败返回 false。
 * @note 重复挂接先自动解挂旧组。挂接成功后立即同步读一次播种快照
 *       （有数据即发 valueChanged/qualityChanged/alarmChanged）。
 * @note 多字量的 role 必须成对存在（hi 与 hi+1 都在组内）才可解；
 *       缺一个则该量视为未绑定，查询恒返回 false——装配错误应尽早暴露。
 */
bool XFlowMeter_attach(XFlowMeter* self, XIoDataGroup* group);

/**
 * @brief 解挂全部输入并断开组信号订阅。
 * @param self 目标流量计；不能为 NULL。
 * @return 原本已挂接返回 true；未挂接返回 false。
 * @note 解挂后质量转无效（发 qualityChanged(false)）、报警清零
 *       （发 alarmChanged(0)），缓存物理量保留。
 */
bool XFlowMeter_detach(XFlowMeter* self);

/* ==================== 配置 ==================== */

/**
 * @brief 设置陈旧判定基线（转发给通道组按块生效）。
 * @param self 目标流量计；不能为 NULL。
 * @param staleMs 基线毫秒；0 = 恢复块声明表里的基线（组的口径）。
 * @return 设置成功返回 true；未挂接时仅记录，挂接后首次设置即生效。
 * @note  第 4 代起陈旧只在通道组判一次（门限 = max(基线, 实际刷新周期 × 3)），
 *        本函数是运行期调阈值的入口（对齐旧 XFlowMeter_setStaleMs 的调用方
 *        习惯），内部调 XIoDataGroup_setStaleMs。旧口径「0=不判陈旧」
 *        已由块调度表达：不启用周期采集的块不按时间判陈旧（见
 *        XIoDataGroup_setSchedule）。
 */
bool XFlowMeter_setStaleMs(XFlowMeter* self, uint32_t staleMs);

/**
 * @brief 读取最近一次设置的陈旧基线。
 * @param self 目标流量计；传入 NULL 返回 0。
 * @return 基线毫秒；0 = 交还块声明基线。
 * @note  返回的是本入口最近一次设置的值（镜像）；组侧最终门限还要与
 *        实际刷新周期取大，以 XIoDataGroup_quality 的判定为准。
 */
uint32_t XFlowMeter_staleMs(const XFlowMeter* self);

/* ==================== 查询 ==================== */

/**
 * @brief 读一个物理量（double）。
 * @param self 目标流量计；可为 NULL。
 * @param quantity 量（XFlowMeterQuantity）。
 * @param outValue 输出物理量（调用方提供；可为 NULL——此时仅作有效判定）。
 * @return 数据有效（该量的两个字都已绑定、所在块质量为 Good）返回 true 并写
 *         outValue；否则返回 false（outValue 被写 0）。
 * @note 只读查询，无副作用、不发信号。
 */
bool XFlowMeter_value(const XFlowMeter* self, XFlowMeterQuantity quantity,
                      double* outValue);

/**
 * @brief 查整体数据质量（等价 value 的返回值口径，取「所在块质量 Good」）。
 * @param self 目标流量计；可为 NULL。
 * @return 有效返回 true。
 */
bool XFlowMeter_isValid(const XFlowMeter* self);

/**
 * @brief 查最近一帧到达时刻。
 * @param self 目标流量计；可为 NULL。
 * @param outMs 输出毫秒（调用方提供；可为 NULL）。
 * @return 收到过数据返回 true；从未收到返回 false（outMs 写 0）。
 * @note 第 4 代契约下块更新「值变没变都发」，故时刻按**最后到达的帧**
 *       记账（旧实现受通道层去重影响只在值变化时推进，该口径已废止）。
 */
bool XFlowMeter_lastUpdateMs(const XFlowMeter* self, uint64_t* outMs);

/**
 * @brief 读瞬时流量单位（已翻译为枚举）。
 * @param self 目标流量计；可为 NULL。
 * @return 单位枚举；未绑定/未知代码返回 XFlowMeterFlowUnit_Unknown。
 */
XFlowMeterFlowUnit XFlowMeter_flowUnit(const XFlowMeter* self);

/**
 * @brief 读累积总量单位（已翻译为枚举）。
 * @param self 目标流量计；可为 NULL。
 * @return 单位枚举；未绑定/未知代码返回 XFlowMeterTotalUnit_Unknown。
 */
XFlowMeterTotalUnit XFlowMeter_totalUnit(const XFlowMeter* self);

/**
 * @brief 读原始单位代码（诊断/未知单位时用）。
 * @param self 目标流量计；可为 NULL。
 * @param outFlowCode 输出瞬时流量单位代码（可为 NULL）。
 * @param outTotalCode 输出累积总量单位代码（可为 NULL）。
 * @return 无。
 */
void XFlowMeter_unitCodes(const XFlowMeter* self, uint16_t* outFlowCode,
                          uint16_t* outTotalCode);

/**
 * @brief 读报警位。
 * @param self 目标流量计；可为 NULL。
 * @return XFlowMeterAlarm 位掩码（0=无报警）。
 */
uint8_t XFlowMeter_alarms(const XFlowMeter* self);

/* ==================== 信号 ==================== */

/**
 * @brief valueChanged 信号：某物理量更新（含挂接播种）。
 * @param self 发射信号的流量计；经 XSignal() 宏取地址连接，禁止直调。
 * @param quantity 量（XFlowMeterQuantity）；**= XFlowMeterQuantity_Count 时
 *                 表示「整帧有量变化」**（一帧一次，不逐量重复发射）——
 *                 接收方据此按需经值查询 API 取全部量，避免一帧 22 个寄存器
 *                 触发数十条信号把参数池打满。
 * @param value 物理量；整帧通知时为 0（请用查询 API 取值）。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 */
void* XFlowMeter_valueChanged_signal(XFlowMeter* self, int quantity, double value);

/**
 * @brief qualityChanged 信号：整体质量翻转（有效 ⇄ 无效/陈旧/离线）。
 * @param self 发射信号的流量计；经 XSignal() 宏取地址连接，禁止直调。
 * @param valid 翻转后的质量。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 * @note 质量评估在块数据拍与组 qualityChanged 两处触发，仅翻转沿发射。
 */
void* XFlowMeter_qualityChanged_signal(XFlowMeter* self, bool valid);

/**
 * @brief alarmChanged 信号：报警位变化（按位翻转沿发射，值未变不发）。
 * @param self 发射信号的流量计；经 XSignal() 宏取地址连接，禁止直调。
 * @param bits 变化后的 XFlowMeterAlarm 位掩码。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 */
void* XFlowMeter_alarmChanged_signal(XFlowMeter* self, int bits);

/**
 * @brief errorOccurred 信号：流量计发生错误。
 * @param self 发射信号的流量计；经 XSignal() 宏取地址连接，禁止直调。
 * @param error 错误码（XFlowMeterError 枚举值）。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 */
void* XFlowMeter_errorOccurred_signal(XFlowMeter* self, int error);

#endif /* XINDUSTRY_ON && XFLOW_METER_ON */

#ifdef __cplusplus
}
#endif
#endif /* XFLOWMETER_H */
