/**
 * @file       XTurbidityMeter.h
 * @brief      浊度仪设备抽象公开 API（通用，不绑定传输）。
 * @details    对齐 Qt 无直接对应类（语义对标工业现场在线浊度监测仪，如上仪
 *             WZT-701A / 梅特勒 InPro 系列）。[2026-12-06 XIoData 第 4 代]
 *             纯业务层设备，只依赖通道组与点（XIoDataGroup / XIoPoint），
 *             **不关心数据来自何处**——现场总线 / 模拟量 / 任何未来传输都经
 *             Industry/XIoData 的链路在装配期注入（attach，借用不拥有）。
 *             本类永不 include 任何具体传输头文件，也不假设站号/波特率/端口。
 *
 *             [第 4 代迁移要点 —— 解码与质量都上收了]
 *               · 32 位量的字节排布（CDAB / DCBA 字序、float32 / 整数格式、
 *                 除数）不再是设备类的运行期解码代码，而是**声明表里的一条
 *                 静态数据描述**（XIoDataDesc），由 XIoCodec 统一解码：设备
 *                 从点读到的已经是工程值（NTU）。
 *               · 原始字→工程值的换算系数随本类导出两张静态声明表（站 1 的
 *                 CDAB、站 3 的 DCBA，见 ioTableStation1/ioTableStation3），
 *                 调用方拿它做 XIoAssembly_mount；换口径=换表，设备零改动。
 *               · 陈旧判定不再有本类的巡检定时器：质量按**块**由通道组统一
 *                 判（XIoDataGroup_quality / isGood），本类只在数据拍与
 *                 组质量翻转时沿沿发布 qualityChanged。
 *               · 数据流入只有事件：订阅组 blockUpdated(块id)，槽里过滤出
 *                 本设备的块再读点，更新缓存并发设备自己的信号。
 *
 *             [两种数据源形态 —— 这是"通用"的全部内容]
 *             浊度仪在市场上只有两类电气接口，本类各给一条路，装配期选一次：
 *
 *               ① Words（数字量接口一类）
 *                  浊度占据**块内连续 4 字节**，按声明表的数据描述解释成
 *                  32 位量。两张实测口径表见本文件导出的 ioTableStation1 /
 *                  ioTableStation3；现场换不同厂家的表时装配另一张表（或
 *                  按同一骨架自建），设备零改动。带温度的机型（ZHEYI-
 *                  5100ZDY 按 8 字节一帧同刻读浊度+水温）由站 3 表多声明
 *                  一个点（role 2），本类自动同刻解出温度
 *                  （XTurbidityMeter_temperature）。
 *
 *               ② Analog（模拟量，4-20mA 一类）
 *                  浊度只占**一路**模拟量输入点，点内已有通道层标度
 *                  （原始码 → 通道工程值）。本类再做第二级标度
 *                  （通道工程值 → 0.01NTU 定点），缺省 1/1/0 直通。
 *
 *             [真机实测帧 —— 两张导出表口径的来源]
 *             WZT-701A 说明书 4.3.10.2「测试命令」给出的可复现帧（线上字节）：
 *                 发送：01 03 00 00 00 02 C4 0B
 *                 回复：01 03 04 D7 0A 41 1F 92 1D
 *                 原文：「按照低字在前高字在后传输(CDAB)，浊度为 2 字
 *                       16 进制数 D7 0A 41 1F 对应的浮点型数据为 9.99NTU」
 *             即数据 4 字节 D7 0A 41 1F 按 CDAB 解释 = 0x411FD70A，
 *             memcpy 成 float 恰为 9.99f（站 1 表，测试逐字节回归）。
 *             板端 ttyS4 实测（2026-11-09，AGENTS.md 口径）：站 1 读数
 *             约 2.29 NTU（线上 8F 5C 40 12）；站 3（ZHEYI-5100ZDY，
 *             原站 2、2026-11-10 起面板改站号 3）读数约 0.045 NTU
 *             （线上 4F DD 37 3D 按 DCBA=小端 float32 解出 0.0449）、
 *             水温约 19.3℃（同一帧后 4 字节 00 00 99 41 解出 19.125）。
 *
 *             [与电磁流量计的口径不同，不要照抄]
 *             XFlowMeter 的 32 位量是**高字在前（ABCD）**；站 1 表是**低字
 *             在前（CDAB）**、站 3 表是**整字节反序（DCBA）**。这不是笔误：
 *             两家厂家的协议表不同。任何"统一成一种字序"的改动都会让其中
 *             一台读数变成天文数字——故口径差异落在**不同的声明表**里，
 *             而不是写死的常量。
 *
 *             [值类型] 浊度用 double（NTU）：量程 0.00~1000.0，分辨率 0.01，
 *             用 int32 定点要么装不下量程要么丢小数。与 XFlowMeter 的
 *             瞬时流量同为 double 口径。
 *
 *             [质量口径] 数据有效 = 已挂接 && 本设备的块在通道组里质量为
 *             Good（组按「块基线 vs 实际刷新周期 × 3」统一判陈旧）；另保留
 *             设备级开关 m_staleMs=0（不判陈旧：收到过即恒有效）。质量翻转
 *             沿发 qualityChanged（数据拍与组 qualityChanged 两处触发）。
 *
 *             [只读设备] 本类无控制面：不提供标定 / 偏移量 / 清洗触发 / 报警
 *             限值写入。手册确认这些都在仪表面板上做（4.3.3 标定设置、
 *             4.3.8 清洗控制），且对外通讯只暴露测量值（4.3.10：仅读数据区
 *             4 字节）。若将来需要写参数，按 XVfdDevice 的参数读写形态
 *             另开一组 API，不在本类里混进链路知识。
 *
 *             设备对象为句柄性质：禁止拷贝/移动语义；对象可能在自身信号
 *             调用栈上被删除时，调用方必须使用 XObject_deleteLater。
 */
#ifndef XTURBIDITYMETER_H
#define XTURBIDITYMETER_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XObject.h"
#include "XIoData/XIoDataGroup.h"
#include "XIoData/XIoTable.h"

#if XINDUSTRY_ON && XTURBIDITY_ON

/**
 * @brief 语义槽号（role）。
 * @details 组内 role 即下标，故必须 0 基连续。
 *
 *          | role | Words 模式（数字量）      | Analog 模式（模拟量）  |
 *          |------|---------------------------|------------------------|
 *          | 0    | 浊度（块内 4 字节 32 位量）| 唯一一路模拟量输入     |
 *          | 1    | （第 4 代起不再使用）      | 不使用                 |
 *          | 2    | 水温（可选，单点 4 字节）  | 不使用                 |
 *          | 3    | （第 4 代起不再使用）      | 不使用                 |
 *
 *          [role 1/3 为什么退役] 第 4 代把 32 位量的字节排布（字序）收进
 *          声明表的数据描述：浊度/水温各是**一个点**（单点 4 字节，见
 *          XIoDataDesc），不再需要"低字/高字"两个半截点。枚举值保留只为
 *          数值兼容，任何新表都不应再声明这两个 role。
 *
 *          [role 2 为什么是"可选"] 2026-11-09 板端实测（ttyS4 总线）：
 *          ZHEYI-5100ZDY（2026-11-10 起面板站号 3）按 8 字节一帧同刻读出
 *          浊度 + 水温（前 4 字节浊度、后 4 字节水温，字节序一致）；
 *          WZT-701A（站 1）只有 4 字节、无水温。装配层给带温度的机型用
 *          站 3 表（声明 role 0/2 两点）、不带的用站 1 表（仅 role 0）——
 *          role 2 **存在且收到过值**才解温度，否则按"无温度"处理
 *          （不报错、不解半截）。温度只进设备层缓存与日志，
 *          不进遥测推送帧（0x00010009 形状不变）。
 */
typedef enum XTurbidityMeterRole {
    XTurbidityMeterRole_Word0 = 0,  /**< 浊度（Words：4 字节 32 位量 / Analog：模拟量通道）。 */
    XTurbidityMeterRole_Word1 = 1,  /**< 已退役（第 4 代起 32 位量收进单点，不再使用）。 */
    XTurbidityMeterRole_Word2 = 2,  /**< 水温（可选；声明了且收到过值才解）。 */
    XTurbidityMeterRole_Word3 = 3,  /**< 已退役（同 Word1）。 */
    XTurbidityMeterRole_Count = 4   /**< 槽位总数（装配用上界，非真实槽）。 */
} XTurbidityMeterRole;

/**
 * @brief 数据源形态（装配期选一次）。
 */
typedef enum XTurbidityMeterSourceMode {
    XTurbidityMeterSource_Words = 0, /**< 块内 4 字节按声明表解释成 32 位量（数字接口）。 */
    XTurbidityMeterSource_Analog = 1 /**< 一路模拟量（4-20mA 等模拟接口）。 */
} XTurbidityMeterSourceMode;

/**
 * @brief 32 位量的字序口径（**各厂家不同**；第 4 代起由声明表表达）。
 * @details 线上 4 字节 b0..b3 拼成 float32 的三种常见口径（XIoByteOrder 的
 *          CDAB / ABCD / DCBA，语义见 XIoTypes.h）在本类各有一张实测表：
 *            LowHigh（CDAB）：站 1 表（WZT-701A 实测口径）。
 *            HighLow（ABCD）：电磁流量计等同款口径（本类未导出表）。
 *            Dcba（DCBA=小端 float32）：站 3 表（ZHEYI-5100ZDY 实测口径，
 *            应答帧 4F DD 37 3D 解出 0.0449 NTU，与面板一致；按旧 CDAB
 *            口径解出 1.1e-5——小 4 个数量级的假数且不报错）。
 *          [运行期旋钮的现状] 本枚举与 set/wordOrder API 保留作**口径记录
 *          与诊断**：解码只认装配期选定的声明表，旋钮改变不了解码结果
 *          （换口径=换表重装）。
 */
typedef enum XTurbidityMeterWordOrder {
    XTurbidityMeterWordOrder_LowHigh = 0, /**< 低字在前（CDAB；站 1 表口径）。 */
    XTurbidityMeterWordOrder_HighLow = 1, /**< 高字在前（ABCD；流量计等同款口径）。 */
    XTurbidityMeterWordOrder_Dcba = 2     /**< 整字节反序（DCBA=小端 float32；站 3 表口径）。 */
} XTurbidityMeterWordOrder;

/**
 * @brief 32 位量的数值格式（第 4 代起由声明表表达；旋钮仅作口径记录）。
 */
typedef enum XTurbidityMeterWordFormat {
    XTurbidityMeterWordFormat_Float32 = 0,   /**< IEEE754 单精度（两站实测口径）。 */
    XTurbidityMeterWordFormat_UInt32Scaled = 1, /**< 无符号整数：NTU = bits / divisor。 */
    XTurbidityMeterWordFormat_Int32Scaled = 2   /**< 有符号整数：NTU = (int32)bits / divisor。 */
} XTurbidityMeterWordFormat;

/**
 * @brief 声明表里一块的原生块定位（XIoBlockSpec.m_native 指向它）。
 * @details 核心不读这个结构：它的解释权在**挂接的链路实现**。字段序与宽度
 *          按寄存器型链路对原生定位的约定排列（区编号、远端起点、段长），
 *          链路按约定把它转成自己的段登记——勿改字段，勿在设备层解释。
 *          [区编号] XTURBIDITY_METER_AREA_DATA 是本类唯一用到的取值。
 */
typedef struct XTurbidityMeterBlockAddr {
    uint8_t  m_area;           /**< 数据区编号（取值须与挂接链路的区枚举约定一致）。 */
    uint16_t m_address;        /**< 远端起始定位。 */
    uint16_t m_count;          /**< 段长（寄存器型链路按字数计）。 */
} XTurbidityMeterBlockAddr;

/** @brief 浊度数据读区的区编号（与挂接链路的区枚举取值约定一致；勿改）。 */
#define XTURBIDITY_METER_AREA_DATA 4

/**
 * @brief 浊度仪错误码。
 */
typedef enum XTurbidityMeterError {
    XTurbidityMeterError_None = 0,      /**< 无错误。 */
    XTurbidityMeterError_NotAttached,   /**< 输入未挂接，操作被拒绝。 */
    XTurbidityMeterError_BadConfig,     /**< 配置非法（如 divisor=0、den=0、role 缺失）。 */
    XTurbidityMeterError_Internal       /**< 内部资源失败（如组信号订阅失败）。 */
} XTurbidityMeterError;

/* ==================== 虚函数表定义（继承 XObject，不新增虚槽） ==================== */
XCLASS_DEFINE_BEGING(XTurbidityMeter)
XCLASS_DEFINE_EXTEND_END(XTurbidityMeter, XObject)

/**
 * @brief XTurbidityMeter 在线浊度仪。
 * @details 成员禁止直接访问，一律经 API 操作。通道组与输入点均为借用，
 *          不拥有：调用方保证其生命周期覆盖浊度仪，并在其销毁前 detach
 *          或先删浊度仪。
 */
typedef struct XTurbidityMeter {
    XObject m_class;                    /**< 第一个成员，基类 XObject，由 XClass 管理，禁止手工修改。 */
    XIoDataGroup* m_group;           /**< 通道组（借用，可为 NULL=未挂接）；数据与信号经组分发。 */
    XIoPoint* m_points[XTurbidityMeterRole_Count]; /**< 点表（role 作下标；NULL=该 role 未登记）。 */
    XTurbidityMeterSourceMode m_source; /**< 数据源形态（Words / Analog）。 */
    XTurbidityMeterWordOrder m_wordOrder;   /**< 字序口径记录（诊断用；解码由声明表决定）。 */
    XTurbidityMeterWordFormat m_wordFormat; /**< 数值格式口径记录（诊断用）。 */
    double m_wordDivisor;               /**< 整数口径除数记录（诊断用）；缺省 100.0。 */
    int32_t m_scaleNum;                 /**< 二级标度分子（Analog 模式）：fixed01 = chEng*num/den + offset。 */
    int32_t m_scaleDen;                 /**< 二级标度分母；0 非法（set 侧拒绝）。 */
    int32_t m_scaleOffset;              /**< 二级标度偏移（0.01NTU 定点，与 fixed01 同单位）。 */
    double m_ntu;                       /**< 最近浊度（NTU；未收到数据为 0）。 */
    uint32_t m_rawBits;                 /**< Words 模式：最近工程值对应的 32 位位模式（诊断用）。 */
    int32_t m_analogEng;                /**< Analog 模式：最近一次通道工程值（诊断用）。 */
    double m_tempC;                     /**< 最近水温（℃；机型不带温度恒 0）。 */
    uint32_t m_tempRawBits;             /**< Words 模式：温度工程值对应的 32 位位模式（诊断用）。 */
    bool m_tempReceived;                /**< 是否收到过至少一拍水温（role 2 已声明才有）。 */
    bool m_received;                    /**< 是否收到过至少一拍。 */
    uint64_t m_lastChangeMs;            /**< 最近一拍时刻（单调毫秒；XDateTime 口径）。 */
    uint32_t m_staleMs;                 /**< 设备级陈旧口径（毫秒）；0=不判陈旧。默认 5000；>0 时挂接期转发组块基线。 */
    uint16_t m_blockId;                 /**< 本设备的块 id（过滤 blockUpdated 用）；0xFFFF=未挂接。 */
    bool m_blockAttached;               /**< 组 blockUpdated/qualityChanged 是否已订阅。 */
    bool m_quality;                     /**< 上次发布的质量（翻转沿才发信号）。 */
} XTurbidityMeter;

/* ==================== 类生命周期 ==================== */

/**
 * @brief 初始化 XTurbidityMeter 类的虚函数表（单例）。
 * @return 类虚函数表指针；不可释放。
 */
XVtable* XTurbidityMeter_class_init(void);

/**
 * @brief 栈上初始化浊度仪。
 * @param obj 目标对象；不能为 NULL，可为未初始化内存（内部先清零）。
 * @return 无。参数为 NULL 时不执行任何操作。
 * @note 与 XClassDeinit 成对出现；初始未挂接、Words 模式、口径记录取
 *       真机缺省口径（CDAB + Float32、除数 100.0）、二级标度 1/1/0、
 *       设备级陈旧口径 5000ms。
 */
void XTurbidityMeter_init(XTurbidityMeter* obj);

/**
 * @brief 堆上创建浊度仪。
 * @return 新对象；内存分配失败返回 NULL。不再使用时必须 XClassDelete；
 *         对象可能仍被信号链引用时改用 XObject_deleteLater。
 */
XTurbidityMeter* XTurbidityMeter_create(void);

/* ==================== 声明表导出（装配期用） ==================== */

/**
 * @brief 取站 1 浊度仪（WZT-701A）的声明表（静态 const，禁释放）。
 * @return 静态常量声明表指针；不可释放。
 * @details 1 块 4 字节（浊度），缺省采集周期 500ms、陈旧基线 5000ms、
 *          数据区起点 0x0000 段长 2 字；点 role 0 = 浊度
 *          （float32、CDAB 字序、无标度），无水温点。
 *          口径来源见文件头 [真机实测帧]。
 */
const XIoTable* XTurbidityMeter_ioTableStation1(void);

/**
 * @brief 取站 3 浊度仪（ZHEYI-5100ZDY）的声明表（静态 const，禁释放）。
 * @return 静态常量声明表指针；不可释放。
 * @details 1 块 8 字节（浊度+水温同刻快照），缺省采集周期 500ms、
 *          陈旧基线 5000ms、数据区起点 0x0000 段长 4 字；
 *          点 role 0 = 浊度、role 2 = 水温（均 float32、DCBA 字序、无标度）。
 *          口径来源见文件头 [真机实测帧]。
 */
const XIoTable* XTurbidityMeter_ioTableStation3(void);

/* ==================== 装配（借用注入，解耦点） ==================== */

/**
 * @brief 挂接通道组（按当前数据源形态取点）。
 * @param self 目标浊度仪；不能为 NULL。
 * @param group 通道组（已登记本设备需要的 role）；借用，不能为 NULL。
 * @return 所需 role 齐全且订阅成功返回 true；否则 false（已自动清理）。
 * @note 重复挂接先自动解挂旧组。挂接成功后立即同步读一次播种快照
 *       （点已有值即发 valueChanged/qualityChanged）。
 * @note [Words / Analog 都必需 role 0] 32 位量在第 4 代里是**一个点**
 *       （声明表的数据描述负责字节排布），装配错误（无 role 0）必须尽早
 *       暴露，不能静默退化成"读 0"。
 * @note [温度] role 2 存在才解水温（站 3 表形态）；缺它按无温度机型处理。
 * @note 挂接前先调用 XTurbidityMeter_setSourceMode 选定形态（缺省 Words）。
 */
bool XTurbidityMeter_attach(XTurbidityMeter* self, XIoDataGroup* group);

/**
 * @brief 解挂全部输入并断开组信号订阅。
 * @param self 目标浊度仪；不能为 NULL。
 * @return 原本已挂接返回 true；未挂接返回 false。
 * @note 解挂后质量转无效（发 qualityChanged(false)），缓存浊度值保留。
 */
bool XTurbidityMeter_detach(XTurbidityMeter* self);

/* ==================== 配置（装配期） ==================== */

/**
 * @brief 设置数据源形态。
 * @param self 目标浊度仪；不能为 NULL。
 * @param mode Words / Analog。
 * @return 设置成功返回 true；模式非法或已挂接（需先 detach）返回 false。
 * @note [为什么已挂接时拒绝] 形态决定"要哪些 role"。挂接期间改形态会留下
 *       一组与新模式不匹配的点表，查询结果将无声地变成 0——宁可让调用方
 *       显式 detach 再改，也不要留一个"看着成功、实际读错"的配置口。
 */
bool XTurbidityMeter_setSourceMode(XTurbidityMeter* self, XTurbidityMeterSourceMode mode);

/**
 * @brief 读数据源形态。
 * @param self 目标浊度仪；可为 NULL（返回 Words）。
 */
XTurbidityMeterSourceMode XTurbidityMeter_sourceMode(const XTurbidityMeter* self);

/**
 * @brief 设置字序口径记录（Words 模式）。
 * @param self 目标浊度仪；不能为 NULL。
 * @param order 字序。
 * @return 设置成功返回 true；参数非法返回 false。
 * @note [第 4 代起仅作口径记录] 解码只认装配期选定的声明表（换口径=换表
 *       重装），本旋钮不再改变解码结果；保留它只为让上层能读回/核对当前
 *       记录的口径，以及沿用非法值拒绝的装配校验。
 */
bool XTurbidityMeter_setWordOrder(XTurbidityMeter* self, XTurbidityMeterWordOrder order);

/**
 * @brief 读字序口径记录。
 */
XTurbidityMeterWordOrder XTurbidityMeter_wordOrder(const XTurbidityMeter* self);

/**
 * @brief 设置数值格式口径记录（Words 模式）。
 * @param self 目标浊度仪；不能为 NULL。
 * @param format Float32 / UInt32Scaled / Int32Scaled。
 * @return 设置成功返回 true；参数非法返回 false。
 * @note 同 setWordOrder：仅口径记录与校验，不影响解码。
 */
bool XTurbidityMeter_setWordFormat(XTurbidityMeter* self, XTurbidityMeterWordFormat format);

/**
 * @brief 读数值格式口径记录。
 */
XTurbidityMeterWordFormat XTurbidityMeter_wordFormat(const XTurbidityMeter* self);

/**
 * @brief 设置整数口径除数记录（Words 模式）。
 * @param self 目标浊度仪；不能为 NULL。
 * @param divisor raw / divisor = NTU；> 0（0 与负数拒绝）。
 * @return 设置成功返回 true。
 * @note 同 setWordOrder：仅口径记录与校验，不影响解码。
 */
bool XTurbidityMeter_setWordDivisor(XTurbidityMeter* self, double divisor);

/**
 * @brief 读整数口径除数记录。
 */
double XTurbidityMeter_wordDivisor(const XTurbidityMeter* self);

/**
 * @brief 设置模拟量的第二级标度（Analog 模式）。
 * @param self 目标浊度仪；不能为 NULL。
 * @param num 分子；den 分母（0 拒绝）；offset 偏移（0.01NTU 定点）。
 * @return 设置成功返回 true；参数非法返回 false，标度保持不变。
 * @details 换算：fixed01 = chEng * num / den + offset，NTU = fixed01 / 100.0。
 *          即本级的**输出单位是 0.01NTU**（与仪表分辨率一致），这样 4-20mA
 *          这类"整数 ADC 码 → 小数浊度"的换算是整数运算，不引入浮点累积误差。
 * @note 立即生效：用新标度重算已缓存值，值变化则重发 valueChanged。
 *       （这是**业务级**二级标度，不属于声明表的通道解码。）
 */
bool XTurbidityMeter_setScale(XTurbidityMeter* self, int32_t num, int32_t den,
                              int32_t offset);

/**
 * @brief 读模拟量第二级标度。
 * @param self 目标浊度仪；可为 NULL（全 0 出参）。
 * @param outNum/outDen/outOffset 输出（调用方提供；可为 NULL 忽略）。
 */
void XTurbidityMeter_scale(const XTurbidityMeter* self, int32_t* outNum,
                           int32_t* outDen, int32_t* outOffset);

/**
 * @brief 设置设备级陈旧口径。
 * @param self 目标浊度仪；不能为 NULL。
 * @param staleMs 口径毫秒；0=不判陈旧（数据收到过即恒有效）。
 * @return 设置成功返回 true。
 * @note [第 4 代口径] >0 时挂接期转发为所在块的陈旧基线
 *       （XIoDataGroup_setStaleMs），最终门限由组按
 *       max(基线, 实际刷新周期 × 3) 统一判——本类不再自设巡检定时器。
 *       立即生效：下次质量评估按新口径（翻转沿经 qualityChanged 发布）。
 */
bool XTurbidityMeter_setStaleMs(XTurbidityMeter* self, uint32_t staleMs);

/**
 * @brief 读取设备级陈旧口径。
 * @param self 目标浊度仪；传入 NULL 返回 0。
 * @return 当前口径毫秒；0=不判陈旧。
 */
uint32_t XTurbidityMeter_staleMs(const XTurbidityMeter* self);

/* ==================== 查询 ==================== */

/**
 * @brief 读浊度（NTU）。
 * @param self 目标浊度仪；可为 NULL。
 * @param outNtu 输出浊度（调用方提供；可为 NULL——此时仅作有效判定）。
 * @return 数据有效（已收到且未陈旧）返回 true 并写 outNtu；否则返回 false
 *         （outNtu 被写 0）。
 * @note 只读查询，无副作用、不发信号。
 */
bool XTurbidityMeter_value(const XTurbidityMeter* self, double* outNtu);

/**
 * @brief 读水温（℃）。
 * @param self 目标浊度仪；可为 NULL。
 * @param outTempC 输出温度（调用方提供；可为 NULL——此时仅作"有没有"判定）。
 * @return 机型带水温（role 2 已声明）且收到过至少一拍返回 true 并写
 *         outTempC；否则 false（outTempC 写 0）。
 * @note  [水温与浊度同刻] 水温字与浊度字在同一帧应答里（站 3 表 8 字节一帧
 *        同刻快照），整帧回填后整拍重算，两者的"最近一拍"天然同源。
 *        [只进设备层/日志] 温度不参与遥测推送帧（0x00010009 形状铁律），
 *        调用方拿它做日志/诊断，不要往推送载荷里加键。
 */
bool XTurbidityMeter_temperature(const XTurbidityMeter* self, double* outTempC);

/**
 * @brief 读 Words 模式的水温 32 位位模式（诊断/口径反推用）。
 * @param self 目标浊度仪；可为 NULL。
 * @param outBits 输出位模式（调用方提供；可为 NULL）。
 * @return 当前是 Words 模式且收到过水温返回 true；否则 false（outBits 写 0）。
 * @note 位模式由**工程值反推**（float32 的 IEEE754 表示），是换算口径出错时
 *       反推真相的量之一；权威原始数据在块上（XIoBlock_raw）。
 */
bool XTurbidityMeter_rawTemperature(const XTurbidityMeter* self, uint32_t* outBits);

/**
 * @brief 查数据质量（等价 value 的返回值）。
 * @param self 目标浊度仪；可为 NULL。
 * @return 有效返回 true。
 */
bool XTurbidityMeter_isValid(const XTurbidityMeter* self);

/**
 * @brief 查最近一拍时刻。
 * @param self 目标浊度仪；可为 NULL。
 * @param outMs 输出单调毫秒（调用方提供；可为 NULL）。
 * @return 收到过数据返回 true；从未收到返回 false（outMs 写 0）。
 */
bool XTurbidityMeter_lastUpdateMs(const XTurbidityMeter* self, uint64_t* outMs);

/**
 * @brief 读 Words 模式的 32 位位模式（诊断/口径反推用）。
 * @param self 目标浊度仪；可为 NULL。
 * @param outBits 输出位模式（调用方提供；可为 NULL）。
 * @return 当前是 Words 模式且收到过数据返回 true；否则 false（outBits 写 0）。
 * @details [为什么要保留 raw] 换算口径一旦不对，raw 是反推真相的量之一：
 *          Float32 口径下 raw 恒等于工程值 float 的 IEEE754 表示（逐位
 *          可逆）；整数口径下按除数反推（有舍入）。权威的原始字节在块上
 *          （XIoBlock_raw），这里的位模式用于设备层快照与日志。
 */
bool XTurbidityMeter_rawWords(const XTurbidityMeter* self, uint32_t* outBits);

/**
 * @brief 读 Analog 模式的通道工程值（诊断用）。
 * @param self 目标浊度仪；可为 NULL。
 * @param outEng 输出通道工程值（调用方提供；可为 NULL）。
 * @return 当前是 Analog 模式且收到过数据返回 true；否则 false（outEng 写 0）。
 */
bool XTurbidityMeter_rawAnalog(const XTurbidityMeter* self, int32_t* outEng);

/* ==================== 信号 ==================== */

/**
 * @brief valueChanged 信号：浊度值更新（含挂接播种）。
 * @param self 发射信号的浊度仪；经 XSignal() 宏取地址连接，禁止直调。
 * @param ntu 变化后的浊度（NTU）。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 * @note 只在值**真变**时发射；恒定浊度的心跳由采样拍维护质量与时刻，
 *       不制造无意义的信号（与 XFlowMeter 整帧通知的反差见下）。
 * @note [为什么不像 XFlowMeter 那样发 quantity 参数] 本设备只有一个物理量，
 *       没有"整帧多量"的扇出问题，故信号带值最省事、接收方也不必回查。
 */
void* XTurbidityMeter_valueChanged_signal(XTurbidityMeter* self, double ntu);

/**
 * @brief qualityChanged 信号：质量翻转（有效 ⇄ 无效/陈旧）。
 * @param self 发射信号的浊度仪；经 XSignal() 宏取地址连接，禁止直调。
 * @param valid 翻转后的质量。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 * @note 质量评估在数据拍与组 qualityChanged 两处触发，仅翻转沿发射。
 */
void* XTurbidityMeter_qualityChanged_signal(XTurbidityMeter* self, bool valid);

/**
 * @brief errorOccurred 信号：浊度仪发生错误。
 * @param self 发射信号的浊度仪；经 XSignal() 宏取地址连接，禁止直调。
 * @param error 错误码（XTurbidityMeterError 枚举值）。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 */
void* XTurbidityMeter_errorOccurred_signal(XTurbidityMeter* self, int error);

#endif /* XINDUSTRY_ON && XTURBIDITY_ON */

#ifdef __cplusplus
}
#endif
#endif /* XTURBIDITYMETER_H */
