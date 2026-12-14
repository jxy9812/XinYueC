/**
 * @file       XEtherCATIoModule.h
 * @brief      通用 EtherCAT IO 模块父类：读厂家 ESI 自动生成主站配置与 XIoData 声明表。
 * @details    [2026-12-13 架构订正] 厂家专用的 `XEtherCATZsDio_setup` / 写死的
 *             SM/PDO 表被本类体系替代：
 *               - 父类（本文件）负责**通用流程**：读 ESI（文件或内嵌文本）→ 按
 *                 identity 选设备 → `XEtherCATEsi_fillSetup` 生成
 *                 `XEtherCATSlaveSetup` → 按 PDO 条目生成 XIoData 块/点 →
 *                 `XIoTable_valid` 自检 → `bind` 主站发现从站后的镜像偏移；
 *               - 厂家子类（如 `XEtherCATZsDioIo`）只提供厂家 ESI 文本与点语义
 *                 （role 分配、点名字），不写任何 SM/PDO 常量。
 *
 *             [硬契约：装配顺序] 主站 start 并发现从站 → 模块 bind → 
 *             XIoAssembly_mount → 组 start。`bind` 在从站信息不可用时**失败并写
 *             err**，不静默保留偏移 0：XEtherCATLink 的 Bind 把原生地址里的偏移
 *             拷进自己的块表（`XEtherCATLink.c` 的 `VXEtherCATLink_bind`），
 *             挂载之后再 bind 不会刷新链路快照。
 *
 *             [所有权] `m_master` 与 `m_esiText` 只借用，deinit 不释放。
 *             XIoAssembly_mount 把声明表里的块/点登记进 XIoDataGroup 时也只借用
 *             （`XIoBlock.h` 的 `m_spec`、`XIoPoint.h` 的 `m_tag`）⇒ **模块对象
 *             必须活过已 mount 的组**：先 `XIoAssembly_unmount`，再 deinit 模块。
 *             `table()` 返回的声明表指向模块自有数组，同样只在模块生命周期内有效。
 *
 *             线程模型：与框架一致单线程事件循环；本类不建线程、不阻塞。
 */
#ifndef XETHERCATIOMODULE_H
#define XETHERCATIOMODULE_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XObject.h"
#include "XEtherCATEsi.h"
#include "XIoCodec.h"
#include "XIoTable.h"
#include "XIoTypes.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON

struct XEtherCATMaster;
struct XEtherCATIoModule;

/**
 * @brief 一个 IO 模块最多生成的 XL 点声明数（role 仍须小于 XIO_POINT_CAP）。
 * @note  缺省与 XIO_POINT_CAP（256）一致；做成宏便于小内存产品裁小。
 */
#ifndef XETHERCATIO_MAX_POINTS
#define XETHERCATIO_MAX_POINTS 256
#endif

/**
 * @brief 子类可重载的虚槽（父类均有缺省实现）。
 * @details 槽位编号从 XObject 之后开始，子类用 `XCLASS_DEFINE_EXTEND_END` 继承。
 */
XCLASS_DEFINE_BEGING(XEtherCATIoModule)
XCLASS_DEFINE_ENUM(XEtherCATIoModule, EsiText) = XCLASS_VTABLE_GET_SIZE(XObject),
XCLASS_DEFINE_ENUM(XEtherCATIoModule, RoleForEntry),
XCLASS_DEFINE_ENUM(XEtherCATIoModule, PointNameForEntry),
XCLASS_DEFINE_ENUM(XEtherCATIoModule, BitCountForEntry),
XCLASS_DEFINE_END(XEtherCATIoModule)

/** @brief EsiText 虚槽：返回厂家 ESI XML 文本（借用；父类缺省返回 m_esiText）。 */
typedef const char* (*XEtherCATIoModuleEsiTextFn)(const struct XEtherCATIoModule* self);

/**
 * @brief RoleForEntry 虚槽：给一个 PDO 条目（或其一个位）分配 XIoData role。
 * @param self 模块。
 * @param blockId 目标块 id（0 = 输出，1 = 输入）。
 * @param ordinal 该条目在所在方向 PDO 里的顺序号（0 基）。
 * @param entry 条目（索引/子索引/位长/ESI 名，借用）。
 * @param bitIndex >= 0 = 该条目的第 bitIndex 个位点；-1 = 条目整值点。
 * @return role；0xFFFF = 跳过该点。
 * @note  父类缺省：bitIndex == -1 时按「先输出条目、后输入条目」全局顺序分配
 *        0,1,2…（计数器每次 build 复位），bitIndex >= 0 返回 0xFFFF。
 */
typedef uint16_t (*XEtherCATIoModuleRoleForEntryFn)(const struct XEtherCATIoModule* self,
                                              uint8_t blockId, uint32_t ordinal,
                                              const XEtherCATEsiPdoEntry* entry,
                                              int16_t bitIndex);

/**
 * @brief PointNameForEntry 虚槽：点名字（可直接用作 XIoPointSpec.m_tag）。
 * @param self 模块。
 * @param blockId 目标块 id（0 = 输出，1 = 输入）。
 * @param ordinal 该条目在所在方向 PDO 里的顺序号（0 基）。
 * @param entry 条目（借用）。
 * @param bitIndex >= 0 = 第 bitIndex 个位点；-1 = 条目整值点。
 * @param role 已分配的 role（便于子类按 role 出名字）。
 * @return 借用的 UTF-8 名字；NULL/空 = 父类回退到 ESI 条目的 `<Name>`。
 */
typedef const char* (*XEtherCATIoModulePointNameFn)(const struct XEtherCATIoModule* self,
                                               uint8_t blockId, uint32_t ordinal,
                                               const XEtherCATEsiPdoEntry* entry,
                                               int16_t bitIndex, uint16_t role);

/**
 * @brief BitCountForEntry 虚槽：该条目要展开成几个单位点（0 = 不展开）。
 * @param self 模块。
 * @param blockId 目标块 id（0 = 输出，1 = 输入）。
 * @param ordinal 该条目在所在方向 PDO 里的顺序号（0 基）。
 * @param entry 条目（借用）。
 * @return 位点数；父类缺省 0（每个条目只生成一个整值点）。
 * @note  [2026-12-13 施工单订正 1] ZS-DIO 这类 8 位位图模块的既有语义是
 *        「一个 BitLen=8 条目 = 8 个单位点 + 1 个整字节点」（28 点表）。父类
 *        提供本槽让子类声明展开数；非 0 时须等于条目 BitLen（每个位点占 1 位），
 *        且父类会在整值点之前按 bitIndex 0..count-1 依次询问 RoleForEntry。
 */
typedef uint16_t (*XEtherCATIoModuleBitCountForEntryFn)(const struct XEtherCATIoModule* self,
                                                   uint8_t blockId, uint32_t ordinal,
                                                   const XEtherCATEsiPdoEntry* entry);

/**
 * @brief 通用 EtherCAT IO 模块（父类）。
 * @details 固定容量、无内部堆分配；栈/堆均可（`init` 与 `create`/`deinit` 成对）。
 *          成员禁止直接访问，一律经 XEtherCATIoModule_* API。
 */
typedef struct XEtherCATIoModule {
    XObject m_base;                 /**< 第一成员：继承 XObject。 */
    struct XEtherCATMaster* m_master; /**< 借用的主站；NULL = 未绑定。 */
    const char* m_esiText;          /**< 借用的 ESI 文本；NULL = 用 EsiText 虚槽。 */
    char m_esiPath[260];            /**< ESI 文件路径；空 = 用文本。 */
    XEtherCATEsiDevice m_device;    /**< 选中的 ESI 设备副本。 */
    XEtherCATSlaveSetup m_setup;    /**< 生成的主站配置（含 PDO 声明与 DC）。 */
    XIoBlockSpec m_blocks[2];       /**< 块声明：id 0 = 输出、1 = 输入（可缺一）。 */
    XIoPointSpec m_points[XETHERCATIO_MAX_POINTS]; /**< 点声明数组。 */
    XEtherCATBlockAddr m_outAddr;   /**< 输出块原生地址（bind 后填镜像偏移）。 */
    XEtherCATBlockAddr m_inAddr;    /**< 输入块原生地址（bind 后填镜像偏移）。 */
    XIoTable m_table;               /**< 指向自有 m_blocks/m_points 的声明表。 */
    int m_slaveIndex;               /**< 绑定的从站下标；-1 = 未绑定。 */
    int m_blockCount;               /**< 已生成块数。 */
    int m_pointCount;               /**< 已生成点数。 */
    uint16_t m_nextRole;            /**< 缺省顺序分配的下一个 role（每次 build 复位）。 */
    uint8_t m_built;                /**< 1 = 最近一次 build 成功。 */
    uint8_t m_esiDcEnabled;         /**< 1 = 采用 ESI 的 DC 设置（缺省 1）。 */
    uint8_t m_reserved[2];          /**< 对齐。 */
    uint32_t m_inputPeriodMs;       /**< 输入块周期（毫秒，缺省 4）。 */
    uint32_t m_vendorFilter;        /**< identity 过滤：0 = 不校验。 */
    uint32_t m_productFilter;       /**< identity 过滤：0 = 不校验。 */
    uint32_t m_revisionFilter;      /**< identity 过滤：0 = 不校验。 */
    char m_error[128];              /**< 最近一次 build/bind 的错误说明。 */
} XEtherCATIoModule;

/* ==================== 构造/析构 ==================== */

/** @brief 初始化 XEtherCATIoModule 类的虚函数表（单例）。 @return 虚表；不可释放。 */
XVtable* XEtherCATIoModule_class_init(void);

/**
 * @brief 栈上初始化一个通用 IO 模块（未 build、未绑定）。
 * @param self 目标对象；不能为 NULL，可为未初始化内存。
 * @return 无。与 XEtherCATIoModule_deinit 成对出现。
 * @note  子类 init 先调用本函数，再把虚表换成子类表。
 */
void XEtherCATIoModule_init(XEtherCATIoModule* self);

/** @brief 堆上创建一个通用 IO 模块（不再使用时 XClassDelete）。 @return 模块；失败 NULL。 */
XEtherCATIoModule* XEtherCATIoModule_create(void);

/**
 * @brief 反初始化（不释放主站与 ESI 文本：二者均为借用）。
 * @param self 模块。
 * @return 无。
 * @note  必须在该模块的声明表已被 XIoAssembly_unmount 之后调用（见文件头所有权）。
 */
void XEtherCATIoModule_deinit(XEtherCATIoModule* self);

/* ==================== 配置 ==================== */

/**
 * @brief 设置 ESI 文件路径（build 时非空优先读文件）。
 * @param self 模块。
 * @param path UTF-8 路径；NULL/空 = 清空（回落到 ESI 文本）。
 * @return 成功 true；路径过长（≥ m_esiPath 容量）false。
 */
bool XEtherCATIoModule_setEsiPath(XEtherCATIoModule* self, const char* path);

/**
 * @brief 设置 ESI 文本（借用调用方内存，deinit 不释放）。
 * @param self 模块。
 * @param text UTF-8 XML；NULL/空 = 清空（回落到 EsiText 虚槽）。
 * @return 无。
 * @note  非空时**优先于** EsiText 虚槽：虚槽只提供子类的缺省内置文本。
 */
void XEtherCATIoModule_setEsiText(XEtherCATIoModule* self, const char* text);

/**
 * @brief 设置按 identity 选设备的过滤条件（0 = 该字段不校验）。
 * @param self 模块。
 * @param vendorId 期望 Vendor Id。
 * @param productCode 期望 ProductCode。
 * @param revisionNo 期望 RevisionNo。
 * @return 无。
 * @note  build 时取第一个三项都匹配的设备；不匹配则 build 失败并写 err。
 */
void XEtherCATIoModule_setIdentityFilter(XEtherCATIoModule* self,
                                         uint32_t vendorId, uint32_t productCode,
                                         uint32_t revisionNo);

/** @brief 设置输入块采集周期（毫秒，缺省 4；0 = 不周期采集）。 */
void XEtherCATIoModule_setInputPeriodMs(XEtherCATIoModule* self, uint32_t periodMs);

/**
 * @brief 是否采用 ESI 声明的分布式时钟（AssignActivate）。
 * @param self 模块。
 * @param enabled true（缺省）= 按 ESI；false = build 后把 DC 三字段清 0
 *        （旧手工配置「不自动开同步」口径；`XEtherCATMaster.h` 的 SYNC 段）。
 * @return 无。
 */
void XEtherCATIoModule_setEsiDcEnabled(XEtherCATIoModule* self, bool enabled);

/* ==================== 构建 / 绑定 ==================== */

/**
 * @brief 读 ESI 并生成主站配置与声明表（可重复调用，每次从头生成）。
 * @param self 模块。
 * @return 成功 true；失败 false，原因见 errorText()。
 * @details 步骤：清错误/计数/偏移/绑定记录 → 读 ESI（m_esiPath > m_esiText >
 *          EsiText 虚槽）→ 按 identity 选设备 → `XEtherCATEsi_fillSetup` →
 *          生成块与点 → `XIoTable_valid` 自检。
 * @note  re-build 会把块镜像偏移归零并**清掉绑定记录**：之前若已 bind，须在
 *        主站重新 start/发现从站后再次 bind，否则块偏移为 0（不会静默沿用）。
 *
 *          失败口径（fail-closed，不生成半套可用表）：
 *            - ESI 读取/解析失败、找不到匹配设备；
 *            - 某方向 `m_rxPdoElements`/`m_txPdoElements` > 1（「多 PDO 需显式声明」）；
 *            - 条目的 BitLen 不是 1/8/16/32，或多字节条目的位偏移未按字节对齐；
 *            - 子类声明的位展开数与该条目 BitLen 不符；
 *            - PDO 位长超出 SM 窗口、点数超过 XETHERCATIO_MAX_POINTS、role 重复等。
 *
 *          块/点生成规则：输出块 id 0（period 0，只写命令区）、输入块 id 1
 *          （period = m_inputPeriodMs）；**byteLen 为 0 的方向不生成块**，但该方向
 *          有 PDO 条目时按「过程数据长度为 0」失败。点按条目顺序累计位偏移，
 *          先输出条目、后输入条目；每个条目生成 BitCountForEntry 个单位点
 *          （`XIO_BIT(bit % 8)`）和一个整值点（BitLen 1 → XIO_BIT，8/16/32 →
 *          U8/U16/U32），role 与名字来自虚槽。
 */
bool XEtherCATIoModule_build(XEtherCATIoModule* self);

/**
 * @brief 绑定主站与从站下标，并把镜像偏移填进块原生地址。
 * @param self 模块（须已 build）。
 * @param master 主站（借用）。
 * @param slaveIndex 从站下标（0 基）。
 * @return 成功 true；未 build、参数非法、主站布局未计算（`layoutReady` 为 0，
 *         扫描期虽然 slaveCount 非 0 但偏移仍是 0）、主站 Idle/Stopped/Stopping/
 *         Error、slaveInfo 取不到该站、或 slaveInfo 的过程数据长度与模块 setup
 *         不符时返回 false，err 含原因。
 * @note  硬契约：必须在主站 start 并完成第一轮配置（布局已计算、仍处于
 *        Configuring/Operational）、且 XIoAssembly_mount 之前调用。
 *        stop 不清 slaveCount/layoutReady/offsets ⇒ 对已停主站 bind 会拿到上一轮
 *        陈旧偏移，故状态闸拒绝（须重新 start 后再 bind）。
 *        偏移来自 slaveInfo 的 `m_outputOffset`/`m_inputOffset`（主站 start 期才
 *        计算布局）；mount 之后链路的 Bind 已把偏移拷成快照，晚 bind 不生效。
 */
bool XEtherCATIoModule_bind(XEtherCATIoModule* self, struct XEtherCATMaster* master,
                            int slaveIndex);

/* ==================== 查询 ==================== */

/** @brief 生成的主站配置（借用；未 build 时为零值）。 */
const XEtherCATSlaveSetup* XEtherCATIoModule_setup(const XEtherCATIoModule* self);

/** @brief 生成的 XIoData 声明表（借用；未 build 时为空表）。 */
const XIoTable* XEtherCATIoModule_table(const XEtherCATIoModule* self);

/** @brief 选中的 ESI 设备声明（借用；未 build 时为零值）。 */
const XEtherCATEsiDevice* XEtherCATIoModule_device(const XEtherCATIoModule* self);

/** @brief 绑定的主站（借用）；未绑定返回 NULL。 */
struct XEtherCATMaster* XEtherCATIoModule_master(const XEtherCATIoModule* self);

/** @brief 绑定的从站下标；未绑定返回 -1。 */
int XEtherCATIoModule_slaveIndex(const XEtherCATIoModule* self);

/** @brief 最近一次 build/bind 的错误说明（借用）；无错误返回 ""。 */
const char* XEtherCATIoModule_errorText(const XEtherCATIoModule* self);

/** @brief 最近一次 build 是否成功。 */
bool XEtherCATIoModule_isBuilt(const XEtherCATIoModule* self);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCATIOMODULE_H */
