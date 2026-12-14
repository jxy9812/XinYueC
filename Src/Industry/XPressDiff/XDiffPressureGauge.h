
/**
 * @file       XDiffPressureGauge.h
 * @brief      压差计设备抽象公开 API。
 * @details    对齐 Qt 无直接对应类（语义对标工业现场压差计/压差变送器，
 *             典型 4-20mA 单通道输出；本项目用于过滤器压差监视）。设计
 *             完全对齐 XSolenoidValve / XTempHumTransmitter：纯业务层设备，
 *             只依赖通道接口族（XIoPoint* 直传，数据与信号经 XIoDataGroup
 *             分发），**不关心数据来自何处**——装配期注入（attach，借用
 *             不拥有）。本类永不 include 任何具体传输头文件。
 *
 *             [2026-12-06 XIoData 第 4 代] 数据流入只有事件：本设备订阅
 *             组的 blockUpdated（按块广播），槽里过滤「是不是我的块」再读
 *             点（点里已是工程值）。旧的「两级标度」（通道层一级 + 设备层
 *             一级）在第 4 代合并成声明表里的一条数据描述（见 ioTable()），
 *             设备层直接读工程值；设备自身的标度缺省 1/1/0 直通，仅作既有
 *             setScale API 的兼容配置路径保留，对外数值口径不变。
 *
 *             [质量口径] 与 XTempHumTransmitter 完全一致：陈旧判定只在通道
 *             组判一次，本设备经 quality/isGood 问所在块的质量，并订阅
 *             qualityChanged 主动感知掉线/停采；旧的质量巡检定时器删除。
 *             setStaleMs 的旧口径「0=不判陈旧（收到过即恒有效）」由设备层
 *             覆盖保留；非零阈值会同时把所在块的组级陈旧基线抬高。
 *
 *             设备对象为句柄性质：禁止拷贝/移动语义；对象可能在自身信号
 *             调用栈上被删除时，调用方必须使用 XObject_deleteLater。
 */
#ifndef XDIFFPRESSUREGAUGE_H
#define XDIFFPRESSUREGAUGE_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XObject.h"
#include "XIoData/XIoDataGroup.h"
#include "XIoData/XIoTable.h"

#if XINDUSTRY_ON && XPRESS_DIFF_ON

/**
 * @brief 压差块的协议无关数据窗口描述（声明表原生地址占位）。
 * @details 第 4 代里块的原生地址（XIoBlockSpec.m_native）由链路实现解释，
 *          核心不读。本型号没有品牌适配文件，导出声明表用这个中立描述
 *          占位：进程内链路（XMemoryLink）与演示可直接装配；接真实总线时
 *          调用方浅拷贝声明表与块数组，把 m_native 换成所用链路的地址
 *          对象（地址只出现在声明表与链路实现两处）。
 */
typedef struct XDiffPressureBlockAddr {
    uint16_t m_base;           /**< 数据窗口的起始单元号（链路相关语义）。 */
    uint16_t m_units;          /**< 窗口单元数（单元宽随链路；本型号 2 字节/单元）。 */
} XDiffPressureBlockAddr;

/**
 * @brief 压差计错误码。
 */
typedef enum XDiffPressureError {
    XDiffPressureError_None = 0,        /**< 无错误。 */
    XDiffPressureError_NotAttached,     /**< 输入未挂接，操作被拒绝。 */
    XDiffPressureError_Internal         /**< 内部资源失败。 */
} XDiffPressureError;

/* ==================== 虚函数表定义（继承 XObject，不新增虚槽） ==================== */
XCLASS_DEFINE_BEGING(XDiffPressureGauge)
XCLASS_DEFINE_EXTEND_END(XDiffPressureGauge, XObject)

/**
 * @brief XDiffPressureGauge 压差计。
 * @details 成员禁止直接访问，一律经 API 操作。通道组与输入点均为借用，
 *          不拥有：调用方保证其生命周期覆盖压差计，并在其销毁前 detach
 *          或先删压差计。
 */
typedef struct XDiffPressureGauge {
    XObject m_class;                    /**< 第一个成员，基类 XObject，由 XClass 管理，禁止手工修改。 */
    XIoDataGroup* m_group;           /**< 通道组（借用，可为 NULL=未挂接）；数据与信号经组分发。 */
    XIoPoint* m_pt;                     /**< 压差输入点（组内登记的只读点）；NULL=未挂接。 */
    int32_t m_scaleNum;                 /**< 设备级标度分子（缺省 1；对点工程值再映射，1/1/0=直通）。 */
    int32_t m_scaleDen;                 /**< 设备级标度分母；0 非法（set 侧拒绝）。 */
    int32_t m_scaleOffset;              /**< 设备级标度偏移（缺省 0）。 */
    int32_t m_value;                    /**< 最近工程值（定点；未收到数据为 0）。 */
    bool m_received;                    /**< 是否吸收过至少一次有效数据。 */
    uint64_t m_lastChangeMs;            /**< 最近一次值变化时刻（单调毫秒；XDateTime 口径）。 */
    uint32_t m_staleMs;                 /**< 陈旧阈值（毫秒）；0=不判陈旧。默认 5000。 */
    bool m_signalAttached;              /**< 组 blockUpdated/qualityChanged 是否已订阅。 */
    bool m_quality;                     /**< 上次发布的质量（翻转沿才发信号）。 */
} XDiffPressureGauge;

/* ==================== 虚函数表初始化 / 构造与析构 ==================== */

/**
 * @brief 初始化 XDiffPressureGauge 类的虚函数表（单例）。
 * @return 类虚函数表指针；不可释放。
 */
XVtable* XDiffPressureGauge_class_init(void);

/**
 * @brief 栈上初始化压差计。
 * @param obj 目标对象；不能为 NULL，可为未初始化内存（内部先清零）。
 * @return 无。参数为 NULL 时不执行任何操作。
 * @note 与 XClassDeinit 成对出现；初始未挂接、标度 1/1/0 直通、陈旧阈值 5000ms。
 */
void XDiffPressureGauge_init(XDiffPressureGauge* obj);

/**
 * @brief 堆上创建压差计。
 * @return 新对象；内存分配失败返回 NULL。不再使用时必须 XClassDelete；
 *         对象可能仍被信号链引用时改用 XObject_deleteLater。
 */
XDiffPressureGauge* XDiffPressureGauge_create(void);

/* ==================== 型号声明表 ==================== */

/**
 * @brief 取本型号的静态声明表（XIoTable；借用，进程生命周期）。
 * @return 声明表指针；不返回 NULL。
 * @details 一块 2 字节数据窗口（压差 S16 直通工程值，采集周期 1s、陈旧基线
 *          5s）+ 一个只读点（role 0=压差）。块的原生地址是协议无关占位
 *          （XDiffPressureBlockAddr）；接具体总线时按需替换。
 */
const XIoTable* XDiffPressureGauge_ioTable(void);

/* ==================== 装配（借用注入，解耦点） ==================== */

/**
 * @brief 挂接压差输入点。
 * @param self 目标压差计；不能为 NULL。
 * @param group 通道组；借用，不能为 NULL。
 * @param pressurePt 压差输入点（组内已登记的只读点）；借用，不能为 NULL。
 * @return 挂接并完成信号订阅返回 true；参数非法或订阅失败返回 false。
 * @note 重复挂接先自动解挂旧输入。挂接成功后立即同步读取点当前缓存值
 *       播种快照（有数据即发 valueChanged/qualityChanged）。
 */
bool XDiffPressureGauge_attach(XDiffPressureGauge* self, XIoDataGroup* group,
                               XIoPoint* pressurePt);

/**
 * @brief 解挂输入并断开组信号订阅。
 * @param self 目标压差计；不能为 NULL。
 * @return 解挂了已挂接的输入返回 true；原本未挂接返回 false。
 * @note 解挂后质量转无效（发 qualityChanged(false)），缓存值保留。
 */
bool XDiffPressureGauge_detach(XDiffPressureGauge* self);

/* ==================== 配置 ==================== */

/**
 * @brief 设置设备级标度（对点的工程值再映射：eng = ptEng*num/den + offset）。
 * @param self 目标压差计；不能为 NULL。
 * @param num 分子；den 分母（0 拒绝）；offset 偏移（与 eng 同定点单位）。
 * @return 设置成功返回 true；参数非法返回 false，标度保持不变。
 * @note 立即生效：用新标度重算已缓存值，值变化则重发 valueChanged。
 *       第 4 代里型号标度已在声明表数据描述里（ioTable()），本标度缺省
 *       1/1/0 直通；仅既有调用方按旧口径在设备层分级时才非直通。
 */
bool XDiffPressureGauge_setScale(XDiffPressureGauge* self,
                                 int32_t num, int32_t den, int32_t offset);

/**
 * @brief 读取设备级标度。
 * @param self 目标压差计；可为 NULL（全 0 出参）。
 * @param outNum/outDen/outOffset 输出（调用方提供；可为 NULL 忽略）。
 * @return 无。
 */
void XDiffPressureGauge_scale(const XDiffPressureGauge* self,
                              int32_t* outNum, int32_t* outDen, int32_t* outOffset);

/**
 * @brief 设置陈旧判定阈值。
 * @param self 目标压差计；不能为 NULL。
 * @param staleMs 阈值毫秒；0=不判陈旧（数据收到过即恒有效，设备层覆盖）。
 * @return 设置成功返回 true。
 * @note 立即生效。陈旧判定本体在通道组（质量按块判、门限
 *       max(块基线, 实际周期×3)、下限 200ms）：非零阈值会把所在块的组级
 *       基线抬到本值（只能抬长、抬不短）；设备层只保留「0=永不陈旧」的
 *       覆盖语义，不再自判时间。
 */
bool XDiffPressureGauge_setStaleMs(XDiffPressureGauge* self, uint32_t staleMs);

/**
 * @brief 读取陈旧判定阈值。
 * @param self 目标压差计；传入 NULL 返回 0。
 * @return 当前阈值毫秒；0=不判陈旧。
 */
uint32_t XDiffPressureGauge_staleMs(const XDiffPressureGauge* self);

/* ==================== 查询 ==================== */

/**
 * @brief 读压差工程值（定点）。
 * @param self 目标压差计；可为 NULL。
 * @param outEng 输出工程值（调用方提供；可为 NULL——此时仅作有效判定）。
 * @return 数据有效（已收到且组判 Good，或 staleMs=0 覆盖）返回 true 并写
 *         outEng；否则返回 false（outEng 被写 0）。
 * @note 只读查询，无副作用、不发信号。
 */
bool XDiffPressureGauge_value(const XDiffPressureGauge* self, int32_t* outEng);

/**
 * @brief 查数据质量（等价 value 的返回值）。
 * @param self 目标压差计；可为 NULL。
 * @return 有效返回 true。
 */
bool XDiffPressureGauge_isValid(const XDiffPressureGauge* self);

/**
 * @brief 查最近一次值变化时刻。
 * @param self 目标压差计；可为 NULL。
 * @param outMs 输出单调毫秒（调用方提供；可为 NULL）。
 * @return 收到过数据返回 true；从未收到返回 false（outMs 写 0）。
 * @note 第 4 代里块每拍都发 blockUpdated（无通道层去重），本设备按值去重：
 *       时刻只在值变化时推进，与旧「通道层去重」的对外语义一致。
 */
bool XDiffPressureGauge_lastUpdateMs(const XDiffPressureGauge* self, uint64_t* outMs);

/* ==================== 信号 ==================== */

/**
 * @brief valueChanged 信号：压差工程值更新（含挂接播种）。
 * @param self 发射信号的压差计；经 XSignal() 宏取地址连接，禁止直调。
 * @param engValue 工程值（定点，标度后口径）。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 */
void* XDiffPressureGauge_valueChanged_signal(XDiffPressureGauge* self, int32_t engValue);

/**
 * @brief qualityChanged 信号：质量翻转（有效 ⇄ 无效/陈旧/掉线）。
 * @param self 发射信号的压差计；经 XSignal() 宏取地址连接，禁止直调。
 * @param valid 翻转后的质量。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 * @note 质量评估在数据拍（blockUpdated）与组质量变化（qualityChanged）两处
 *       触发，仅翻转沿发射。
 */
void* XDiffPressureGauge_qualityChanged_signal(XDiffPressureGauge* self, bool valid);

/**
 * @brief errorOccurred 信号：压差计发生错误。
 * @param self 发射信号的压差计；经 XSignal() 宏取地址连接，禁止直调。
 * @param error 错误码（XDiffPressureError 枚举值）。
 * @return 信号函数地址；仅供 XSignal() 宏取地址使用。
 */
void* XDiffPressureGauge_errorOccurred_signal(XDiffPressureGauge* self, int error);

#endif /* XINDUSTRY_ON && XPRESS_DIFF_ON */

#ifdef __cplusplus
}
#endif
#endif /* XDIFFPRESSUREGAUGE_H */
