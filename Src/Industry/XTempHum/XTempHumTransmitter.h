
/**
 * @file       XTempHumTransmitter.h
 * @brief      温湿度变送器设备抽象公开 API。
 * @details    对齐 Qt 无直接对应类（语义对标工业现场温湿度变送器，典型
 *             4-20mA 双通道输出）。设计完全对齐 XSolenoidValve：纯业务层
 *             设备，只依赖通道接口族（XIoPoint* 直传，数据与信号经
 *             XIoDataGroup 分发），**不关心数据来自何处**——GPIO、
 *             总线或未来任何传输都在装配期注入（attach，借用不拥有）。
 *             本类永不 include 任何具体传输头文件。
 *
 *             [2026-12-06 XIoData 第 4 代] 数据流入只有事件：本设备订阅
 *             组的 blockUpdated（按块广播），槽里先过滤「是不是我的块」，
 *             再把该块里属于我的点读一遍（点里已是工程值）。旧的
 *             「两级标度」（通道层一级 + 设备层一级）在第 4 代合并成
 *             声明表里的一条数据描述（见 ioTable()），设备层直接读工程值；
 *             设备自身的标度缺省 1/1/0 直通，仅作既有 setScale API 的
 *             兼容配置路径保留，对外数值口径不变。
 *
 *             [质量口径] 陈旧判定只在通道组判一次：本设备经
 *             XIoDataGroup_quality / isGood 问所在块的质量（Good 才算
 *             有效），并订阅 qualityChanged 主动感知掉线/停采。设备不再
 *             自带质量巡检定时器。setStaleMs 的旧口径「0=不判陈旧（收到
 *             过即恒有效）」由设备层覆盖保留；非零阈值会同时把所在块的
 *             组级陈旧基线抬高（基线只能抬长、抬不短，见
 *             XIoDataGroup_setStaleMs）。
 *
 *             设备对象为句柄性质：禁止拷贝/移动语义；对象可能在自身信号
 *             调用栈上被删除时，调用方必须使用 XObject_deleteLater。
 */
#ifndef XTEMPHUMTRANSMITTER_H
#define XTEMPHUMTRANSMITTER_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XObject.h"
#include "XIoData/XIoDataGroup.h"
#include "XIoData/XIoTable.h"

#if XINDUSTRY_ON && XTEMP_HUM_ON

/**
 * @brief 温湿度块的协议无关数据窗口描述（声明表原生地址占位）。
 * @details 第 4 代里块的原生地址（XIoBlockSpec.m_native）由链路实现解释，
 *          核心不读。本型号没有品牌适配文件，导出声明表用这个中立描述
 *          占位：进程内链路（XMemoryLink）与演示可直接装配；接真实总线时
 *          调用方浅拷贝声明表与块数组，把 m_native 换成所用链路的地址
 *          对象（地址只出现在声明表与链路实现两处）。
 */
typedef struct XTempHumBlockAddr {
    uint16_t m_base;           /**< 数据窗口的起始单元号（链路相关语义）。 */
    uint16_t m_units;          /**< 窗口单元数（单元宽随链路；本型号 2 字节/单元）。 */
} XTempHumBlockAddr;

/**
 * @brief 温湿度通道号（温湿度变送器的两个物理通道）。
 */
typedef enum XTempHumChannel {
    XTempHumChannel_Temperature = 0,    /**< 温度通道。 */
    XTempHumChannel_Humidity = 1        /**< 湿度通道。 */
} XTempHumChannel;

/**
 * @brief 温湿度变送器错误码。
 */
typedef enum XTempHumError {
    XTempHumError_None = 0,             /**< 无错误。 */
    XTempHumError_NotAttached,          /**< 通道未挂接，操作被拒绝。 */
    XTempHumError_Internal              /**< 内部资源失败。 */
} XTempHumError;

/* ==================== 虚函数表定义（继承 XObject，不新增虚槽） ==================== */
XCLASS_DEFINE_BEGING(XTempHumTransmitter)
XCLASS_DEFINE_EXTEND_END(XTempHumTransmitter, XObject)

/**
 * @brief XTempHumTransmitter 温湿度变送器。
 * @details 成员禁止直接访问，一律经 API 操作。通道组与输入点均为借用，
 *          不拥有：调用方保证其生命周期覆盖变送器，并在其销毁前 detach
 *          或先删变送器。
 */
typedef struct XTempHumTransmitter {
    XObject m_class;                    /**< 第一个成员，基类 XObject，由 XClass 管理，禁止手工修改。 */
    XIoDataGroup* m_group;           /**< 通道组（借用，可为 NULL=未挂接）；数据与信号经组分发。 */
    XIoPoint* m_pts[2];                 /**< 输入点[通道]（组内登记的只读点；NULL=该通道未挂接）。 */
    int32_t m_scaleNum[2];              /**< 设备级标度分子[通道]（缺省 1；对点工程值再映射，1/1/0=直通）。 */
    int32_t m_scaleDen[2];              /**< 设备级标度分母[通道]；0 非法（set 侧拒绝）。 */
    int32_t m_scaleOffset[2];           /**< 设备级标度偏移[通道]（缺省 0）。 */
    int32_t m_value[2];                 /**< 最近工程值[通道]（定点；未收到数据为 0）。 */
    bool m_received[2];                 /**< 该通道是否吸收过至少一次有效数据。 */
    uint64_t m_lastChangeMs[2];         /**< 最近一次值变化时刻（单调毫秒；XDateTime 口径）。 */
    uint32_t m_staleMs;                 /**< 陈旧阈值（毫秒）；0=不判陈旧。默认 5000。 */
    bool m_signalAttached;              /**< 组 blockUpdated/qualityChanged 是否已订阅（全设备一次）。 */
    bool m_quality[2];                  /**< 上次发布的质量[通道]（翻转沿才发信号）。 */
} XTempHumTransmitter;

/* ==================== 虚函数表初始化 / 构造与析构 ==================== */

/**
 * @brief 初始化 XTempHumTransmitter 类的虚函数表（单例）。
 * @return 类虚函数表指针；不可释放。
 */
XVtable* XTempHumTransmitter_class_init(void);

/**
 * @brief 栈上初始化温湿度变送器。
 * @param obj 目标对象；不能为 NULL，可为未初始化内存（内部先清零）。
 * @return 无。参数为 NULL 时不执行任何操作。
 * @note 与 XClassDeinit 成对出现；初始未挂接、标度 1/1/0 直通、陈旧阈值 5000ms。
 */
void XTempHumTransmitter_init(XTempHumTransmitter* obj);

/**
 * @brief 堆上创建温湿度变送器。
 * @return 新对象；内存分配失败返回 NULL。不再使用时必须 XClassDelete；
 *         对象可能仍被信号链引用时改用 XObject_deleteLater。
 */
XTempHumTransmitter* XTempHumTransmitter_create(void);

/* ==================== 型号声明表 ==================== */

/**
 * @brief 取本型号的静态声明表（XIoTable；借用，进程生命周期）。
 * @return 声明表指针；不返回 NULL。
 * @details 一块 4 字节数据窗口（温度 S16 ÷10、湿度 U16 ÷10，采集周期 1s、
 *          陈旧基线 5s）+ 两个只读点（role 0=温度、role 1=湿度）。块的原生
 *          地址是协议无关占位（XTempHumBlockAddr）；接具体总线时按需替换。
 *          声明表里已带全部标度：装配后设备缺省标度直通，value() 直接就是
 *          0.1℃/0.1%RH 定点工程值。
 */
const XIoTable* XTempHumTransmitter_ioTable(void);

/* ==================== 装配（借用注入，解耦点） ==================== */

/**
 * @brief 挂接输入通道（温度/湿度两输入点，可任一为 NULL）。
 * @param self 目标变送器；不能为 NULL。
 * @param group 通道组；借用，不能为 NULL。
 * @param tempPt 温度输入点（组内已登记的只读点）；借用，可为 NULL。
 * @param humPt 湿度输入点；借用，可为 NULL。
 * @return 至少一点非 NULL 且信号订阅成功返回 true；两点均为 NULL 或订阅
 *         失败返回 false，订阅失败的点不生效。
 * @note 重复挂接先自动解挂旧输入。挂接成功后立即同步读取各点当前缓存值
 *       播种快照（有数据即发 valueChanged/qualityChanged）。
 */
bool XTempHumTransmitter_attach(XTempHumTransmitter* self, XIoDataGroup* group,
                                XIoPoint* tempPt, XIoPoint* humPt);

/**
 * @brief 解挂全部输入并断开组信号订阅。
 * @param self 目标变送器；不能为 NULL。
 * @return 解挂了任一输入返回 true；原本未挂接返回 false。
 * @note 解挂后各通道质量转无效（发 qualityChanged(false)），缓存值保留。
 */
bool XTempHumTransmitter_detach(XTempHumTransmitter* self);

/* ==================== 配置 ==================== */

/**
 * @brief 设置通道设备级标度（对点的工程值再映射：eng = ptEng*num/den + offset）。
 * @param self 目标变送器；不能为 NULL。
 * @param channel 通道号。
 * @param num 分子；den 分母（0 拒绝）；offset 偏移（与 eng 同定点单位）。
 * @return 设置成功返回 true；参数非法返回 false，标度保持不变。
 * @note 立即生效：用新标度重算已缓存值，值变化则重发 valueChanged。
 *       第 4 代里型号标度已在声明表数据描述里（ioTable()），本标度缺省
 *       1/1/0 直通；仅既有调用方按旧口径在设备层分级时才非直通。
 */
bool XTempHumTransmitter_setScale(XTempHumTransmitter* self, XTempHumChannel channel,
                                  int32_t num, int32_t den, int32_t offset);

/**
 * @brief 读取通道设备级标度。
 * @param self 目标变送器；可为 NULL（全 0 出参）。
 * @param channel 通道号。
 * @param outNum/outDen/outOffset 输出（调用方提供；可为 NULL 忽略）。
 * @return 无。
 */
void XTempHumTransmitter_scale(const XTempHumTransmitter* self, XTempHumChannel channel,
                               int32_t* outNum, int32_t* outDen, int32_t* outOffset);

/**
 * @brief 设置陈旧判定阈值。
 * @param self 目标变送器；不能为 NULL。
 * @param staleMs 阈值毫秒；0=不判陈旧（数据收到过即恒有效，设备层覆盖）。
 * @return 设置成功返回 true。
 * @note 立即生效。陈旧判定本体在通道组（质量按块判、门限
 *       max(块基线, 实际周期×3)、下限 200ms）：非零阈值会把所在块的组级
 *       基线抬到本值（只能抬长、抬不短）；设备层只保留「0=永不陈旧」的
 *       覆盖语义，不再自判时间。
 */
bool XTempHumTransmitter_setStaleMs(XTempHumTransmitter* self, uint32_t staleMs);

/**
 * @brief 读取陈旧判定阈值。
 * @param self 目标变送器；传入 NULL 返回 0。
 * @return 当前阈值毫秒；0=不判陈旧。
 */
uint32_t XTempHumTransmitter_staleMs(const XTempHumTransmitter* self);

/* ==================== 查询 ==================== */

/**
 * @brief 读通道工程值（定点）。
 * @param self 目标变送器；可为 NULL。
 * @param channel 通道号。
 * @param outEng 输出工程值（调用方提供；可为 NULL——此时仅作有效判定）。
 * @return 数据有效（已收到且组判 Good，或 staleMs=0 覆盖）返回 true 并写
 *         outEng；否则返回 false（outEng 被写 0）。
 * @note 只读查询，无副作用、不发信号。
 */
bool XTempHumTransmitter_value(const XTempHumTransmitter* self, XTempHumChannel channel,
                               int32_t* outEng);

/**
 * @brief 查通道数据质量（等价 value 的返回值）。
 * @param self 目标变送器；可为 NULL。
 * @param channel 通道号。
 * @return 有效返回 true。
 */
bool XTempHumTransmitter_isValid(const XTempHumTransmitter* self, XTempHumChannel channel);

/**
 * @brief 查通道最近一次值变化时刻。
 * @param self 目标变送器；可为 NULL。
 * @param channel 通道号。
 * @param outMs 输出单调毫秒（调用方提供；可为 NULL）。
 * @return 收到过数据返回 true；从未收到返回 false（outMs 写 0）。
 * @note 第 4 代里块每拍都发 blockUpdated（无通道层去重），本设备按值去重：
 *       时刻只在值变化时推进，与旧「通道层去重」的对外语义一致。
 */
bool XTempHumTransmitter_lastUpdateMs(const XTempHumTransmitter* self,
                                      XTempHumChannel channel, uint64_t* outMs);

/* ==================== 信号 ==================== */

/**
 * @brief valueChanged 信号：通道工程值更新（含挂接播种）。
 * @param self 发射信号的变送器；经 XSignal() 宏取地址连接，禁止直调。
 * @param channel 通道号（XTempHumChannel）。
 * @param engValue 工程值（定点，标度后口径）。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 */
void* XTempHumTransmitter_valueChanged_signal(XTempHumTransmitter* self,
                                              int channel, int32_t engValue);

/**
 * @brief qualityChanged 信号：通道质量翻转（有效 ⇄ 无效/陈旧/掉线）。
 * @param self 发射信号的变送器；经 XSignal() 宏取地址连接，禁止直调。
 * @param channel 通道号。
 * @param valid 翻转后的质量。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 * @note 质量评估在数据拍（blockUpdated）与组质量变化（qualityChanged）两处
 *       触发，仅翻转沿发射。
 */
void* XTempHumTransmitter_qualityChanged_signal(XTempHumTransmitter* self,
                                                int channel, bool valid);

/**
 * @brief errorOccurred 信号：变送器发生错误。
 * @param self 发射信号的变送器；经 XSignal() 宏取地址连接，禁止直调。
 * @param error 错误码（XTempHumError 枚举值）。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 */
void* XTempHumTransmitter_errorOccurred_signal(XTempHumTransmitter* self, int error);

#endif /* XINDUSTRY_ON && XTEMP_HUM_ON */

#ifdef __cplusplus
}
#endif
#endif /* XTEMPHUMTRANSMITTER_H */
