/**
 * @file       XEtherCATEsi.h
 * @brief      EtherCAT ESI（XML）解析与主站自动配置（XEtherCAT 协议核心）。
 * @details    使用框架既有 XML 库（XXmlStreamReader）解析厂家 ESI XML，提取：
 *             - Vendor ID / ProductCode / RevisionNo；
 *             - SM0..SMn 的物理起始、长度、控制字、使能；
 *             - RxPdo / TxPdo 的 SM 分配与 PDO 映射条目（索引/子索引/位长）；
 *             - 是否有 CoE 邮箱、是否声明 DC。
 *             组装成 `XEtherCATEsiDevice`（内含 `XEtherCATSlaveSetup`），可直接交给
 *             XEtherCATMaster_setSlaveSetups 完成自动配置。
 *
 *             本文件属于 XEtherCAT 协议核心：不依赖 XIoData，也不含平台代码。
 */
#ifndef XETHERCAT_ESI_H
#define XETHERCAT_ESI_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATTypes.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_ESI_ON

/** @brief 单个 PDO 最多记录的映射条目数。 */
#ifndef XETHERCAT_ESI_MAX_PDO_ENTRIES
#define XETHERCAT_ESI_MAX_PDO_ENTRIES 16u
#endif

/** @brief 一个 PDO 的映射信息。 */
typedef struct XEtherCATEsiPdoEntry {
    uint16_t m_index;            /**< 对象索引（如 0x7000）。 */
    uint8_t  m_subIndex;         /**< 子索引。 */
    uint8_t  m_bitLen;           /**< 位长。 */
    char m_name[32];             /**< 条目名（ESI <Name>；UTF-8，截断到 31 字节）。 */
} XEtherCATEsiPdoEntry;

/** @brief 一个 RxPdo/TxPdo 的声明。 */
typedef struct XEtherCATEsiPdo {
    uint16_t m_index;            /**< PDO 索引（如 0x1600/0x1A00）。 */
    uint8_t  m_sm;               /**< 分配的 SM 号。 */
    uint8_t  m_entryCount;       /**< 条目数（≤ XETHERCAT_ESI_MAX_PDO_ENTRIES）。 */
    uint16_t m_bits;             /**< 全部条目位长合计。 */
    uint16_t m_reserved;         /**< 对齐。 */
    char m_name[32];             /**< PDO 名（ESI <Name>；UTF-8，截断到 31 字节）。 */
    XEtherCATEsiPdoEntry m_entries[XETHERCAT_ESI_MAX_PDO_ENTRIES];
} XEtherCATEsiPdo;

/** @brief 一台 ESI 设备的完整声明。 */
typedef struct XEtherCATEsiDevice {
    XEtherCATSlaveSetup m_setup;     /**< 主站配置（vendor/product/revision/SM/PDO）。 */
    char m_name[64];             /**< Type 文本（型号名，截断到 63 字节）。 */
    XEtherCATEsiPdo m_rxPdo;         /**< 输出 PDO（主站→从站；多 PDO 时只保留最后一个）。 */
    XEtherCATEsiPdo m_txPdo;         /**< 输入 PDO（从站→主站；多 PDO 时只保留最后一个）。 */
    uint8_t  m_hasCoE;           /**< 1 = Mailbox 声明了 CoE。 */
    uint8_t  m_hasDc;            /**< 1 = 声明了 Distributed Clocks。 */
    uint8_t  m_rxPdoElements;    /**< <RxPdo> 元素个数（>1 = ESI 声明了多个输出 PDO）。 */
    uint8_t  m_txPdoElements;    /**< <TxPdo> 元素个数（>1 = ESI 声明了多个输入 PDO）。 */
} XEtherCATEsiDevice;

/**
 * @brief 从 ESI 文件解析全部 Device。
 * @param path UTF-8 路径。
 * @param devices 输出数组；不能为 NULL。
 * @param cap 数组容量（设备条数）。
 * @param err 错误缓冲；可为 NULL。
 * @param errCap 错误缓冲容量。
 * @return 解析到的设备数；0 = 失败（err 有原因）。
 */
int XEtherCATEsi_loadFile(const char* path, XEtherCATEsiDevice* devices, int cap,
                      char* err, uint32_t errCap);

/**
 * @brief 从 UTF-8 XML 文本解析全部 Device（测试/内嵌配置用）。
 * @param xml XML 文本；不能为 NULL。
 * @param devices 输出数组；不能为 NULL。
 * @param cap 数组容量。
 * @param err 错误缓冲；可为 NULL。
 * @param errCap 错误缓冲容量。
 * @return 设备数；0 = 失败。
 * @note  Dc/OpMode 有多个时取第一个 AssignActivate 非 0 的（DC 同步优先）；
 *        每个 OpMode 独立解析，缺失周期按 0，不继承前一个 OpMode 的字段；
 *        全部 OpMode 的 AssignActivate 都为 0 时不启用同步。
 */
int XEtherCATEsi_loadText(const char* xml, XEtherCATEsiDevice* devices, int cap,
                      char* err, uint32_t errCap);

/**
 * @brief 按 vendor/product/revision 选一台设备。
 * @param devices 设备数组。
 * @param count 条数。
 * @param vendorId 厂商 ID。
 * @param productCode 产品码。
 * @param revisionNo 版本号；0 = 不校验版本。
 * @param out 输出；不能为 NULL。
 * @return 找到 true。
 */
bool XEtherCATEsi_select(const XEtherCATEsiDevice* devices, int count,
                     uint32_t vendorId, uint32_t productCode, uint32_t revisionNo,
                     XEtherCATEsiDevice* out);

/**
 * @brief 由一台 ESI 设备声明生成完整的从站主站配置（含 PDO 声明）。
 * @param device ESI 设备（借用）；不能为 NULL。
 * @param out 输出配置；不能为 NULL，可为未初始化内存。
 * @return 成功 true；参数为 NULL 返回 false。
 * @note  先把 `device->m_setup` 整体拷进 out，再按 ESI 的 RxPdo/TxPdo 声明
 *        写 PDO 索引与映射条目（映射值与从站读回同格式：索引 << 16 |
 *        子索引 << 8 | 位长）。**一个方向恰好声明一个 PDO 时才写条目**：
 *        多 PDO（`m_rxPdoElements`/`m_txPdoElements` != 1）时索引与条目都留 0，
 *        由上层（通用 IO 模块）按元素数显式拒绝；一个 PDO 但条目数超过
 *        `XETHERCAT_PDO_DECL_ENTRIES` 时只写索引、不写条目（不截断后逐值比较）。
 *        `XEtherCATEsi_applyToMaster` 内部逐台调用本函数，行为与旧实现一致。
 */
bool XEtherCATEsi_fillSetup(const XEtherCATEsiDevice* device, XEtherCATSlaveSetup* out);

/**
 * @brief 把 ESI 声明的全部设备配置给主站（一次 start 前的自动配置）。
 * @param master 主站。
 * @param devices 设备数组（按现场扫描顺序）。
 * @param count 条数（≤ XETHERCAT_MAX_SLAVES）。
 * @return 成功 true。
 * @note  同时把每个方向的 RxPdo/TxPdo（索引与映射条目）写进配置的 PDO 声明
 *        字段（逐台经 `XEtherCATEsi_fillSetup`），供主站启动期读回从站 PDO 分配后
 *        核对。一个方向仍只带一个 PDO；ESI 声明了多个 RxPdo/TxPdo 时只保留位数、
 *        不声明条目（施工单订正 2）。
 */
struct XEtherCATMaster;
bool XEtherCATEsi_applyToMaster(struct XEtherCATMaster* master,
                            const XEtherCATEsiDevice* devices, int count);

/**
 * @brief 一步完成：解析 ESI 文件并把全部设备配置给主站。
 * @param master 主站。
 * @param path ESI 文件路径。
 * @param err 错误缓冲；可为 NULL。
 * @param errCap 容量。
 * @return 成功 true。
 */
bool XEtherCATEsi_configureMaster(struct XEtherCATMaster* master, const char* path,
                              char* err, uint32_t errCap);

#endif

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_ESI_H */
