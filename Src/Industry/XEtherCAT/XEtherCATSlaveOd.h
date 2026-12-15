/**
 * @file       XEtherCATSlaveOd.h
 * @brief      EtherCAT 从站对象字典（CoE/SDO 与 PDO 的公共数据面）。
 * @details    对象字典是一张只读描述表 + 应用变量宿主：
 *              - 条目表描述 index/subIndex/位长/访问权限，可放在 .rodata；
 *              - 常量对象的值放 m_value，变量对象的字节宿主由 m_data 指向
 *                （小端字节布局，与 CoE SDO 的线上字节序一致）；
 *              - 查找先按 (index, subIndex) 精确匹配，没有再按索引级
 *                (index, 0xFF) 回退（整对象/通配条目用）。
 *
 *             缺省演示字典 XEtherCATSlaveOd_defaultDio 与主站回归夹具的
 *             ZS-DIO-R-5A-8-ETHERCAT 同一布局，S13 的闭环可直接跑。
 *             身份四元组由 XEtherCATSlaveOdState 持有，变量条目的 m_data
 *             指向它的字段，setIdentity 改状态即可让 SDO 读回新值。
 *
 *             本层只做“4/8 字节值对象”的读写（≤64 位），字符串等长对象由
 *             S11 的 SDO 服务器按 m_data 指针另行搬运。CA（完整访问）本阶段
 *             不实现：条目 flags 的 bit0 保留作 CA 标记，遇到 CA 命令由 S11
 *             的 SDO 服务器中止 0x06010000。
 */
#ifndef XETHERCAT_SLAVE_OD_H
#define XETHERCAT_SLAVE_OD_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATTypes.h"
#include "XEtherCATSlave_config.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

/** @brief 对象字典条目的访问权限。 */
typedef enum XEtherCATSlaveOdAccess {
    XEtherCATSlaveOdAccess_ReadOnly = 1u,  /**< 只读（RO）。 */
    XEtherCATSlaveOdAccess_ReadWrite = 2u, /**< 读写（RW）。 */
    XEtherCATSlaveOdAccess_WriteOnly = 3u  /**< 只写（WO）。 */
} XEtherCATSlaveOdAccess;

/** @brief 条目 flags 的 bit0：CA（完整访问，本阶段仅保留标记，不实现）。 */
#define XETHERCAT_SLAVE_OD_FLAG_CA 0x01u

/** @brief 索引级（整对象/通配）条目的子索引值。 */
#define XETHERCAT_SLAVE_OD_INDEX_WILDCARD 0xFFu

/**
 * @brief 一个对象字典条目。
 * @note  常量对象（RO）用 m_value；变量对象用 m_data 指向小端字节宿主。
 *        写只允许落在 m_data 上（常量表不被改写）。
 */
typedef struct XEtherCATSlaveOdEntry {
    uint16_t m_index;     /**< 对象索引。 */
    uint8_t  m_subIndex;  /**< 子索引；0xFF = 索引级通配条目。 */
    uint8_t  m_maxSub;    /**< 该对象的最高子索引（0 = 只有子索引 0）。 */
    uint16_t m_bitLen;    /**< 位长（支持 ≤64 位；字符串按字节数 × 8）。 */
    uint8_t  m_access;    /**< XEtherCATSlaveOdAccess。 */
    uint8_t  m_flags;     /**< bit0 = CA 保留标记（见 XETHERCAT_SLAVE_OD_FLAG_CA）。 */
    uint32_t m_value;     /**< 常量值（m_data 为空时使用）。 */
    void*    m_data;      /**< 变量宿主（小端字节布局）；NULL = 常量条目。 */
} XEtherCATSlaveOdEntry;

/**
 * @brief 对象字典视图（不拥有条目内存）。
 */
typedef struct XEtherCATSlaveOd {
    const XEtherCATSlaveOdEntry* m_entries; /**< 条目数组（借用）。 */
    uint16_t m_count;                       /**< 条目数。 */
} XEtherCATSlaveOd;

/**
 * @brief 缺省 ZS-DIO 演示字典的状态/宿主。
 * @details 身份四元组与 PDO 配置变量都在这里；条目表也在结构体内（可变）：
 *          缺省字典的变量条目必须指向本结构的字段，不能是编译期只读表。
 *          结构体由调用方持有（栈或全局），不分配堆。
 */
typedef struct XEtherCATSlaveOdState {
    uint32_t m_vendorId;      /**< 0x1018:1 宿主。 */
    uint32_t m_productCode;   /**< 0x1018:2 宿主。 */
    uint32_t m_revisionNo;    /**< 0x1018:3 宿主。 */
    uint32_t m_serialNo;      /**< 0x1018:4 宿主。 */
    uint8_t  m_smType[4];     /**< 0x1C00:1..4 通信类型宿主（1/2/3/4）。 */
    uint16_t m_rxPdoAssign;   /**< 0x1C12:1 宿主（缺省 0x1A00）。 */
    uint16_t m_txPdoAssign;   /**< 0x1C13:1 宿主（缺省 0x1600）。 */
    uint32_t m_rxPdoMap[2];   /**< 0x1A00:1/:2 宿主（0x70000108/0x70000208）。 */
    uint32_t m_txPdoMap[2];   /**< 0x1600:1/:2 宿主（0x60000108/0x00000008）。 */
    uint8_t* m_input;         /**< 0x6000:1 宿主（输入过程数据字节，应用提供）。 */
    uint8_t* m_output;        /**< 0x7000:1/:2 宿主（输出过程数据 2 字节，应用提供）。 */
    XEtherCATSlaveOdEntry m_entries[XETHERCAT_SLAVE_OD_DEFAULT_ENTRY_COUNT]; /**< 可变条目表。 */
    XEtherCATSlaveOd m_od;    /**< 指向 m_entries 的字典视图。 */
} XEtherCATSlaveOdState;

/**
 * @brief 按 (index, subIndex) 查条目；没有再按 (index, 0xFF) 回退。
 * @param od 字典。
 * @param index 对象索引。
 * @param subIndex 子索引。
 * @param out 输出条目指针（借用）；不能为 NULL。
 * @return 找到 true。
 */
bool XEtherCATSlaveOd_find(const XEtherCATSlaveOd* od, uint16_t index, uint8_t subIndex,
                           const XEtherCATSlaveOdEntry** out);

/**
 * @brief 读一个 ≤64 位的对象值。
 * @param od 字典。
 * @param index 对象索引。
 * @param subIndex 子索引。
 * @param value 输出值（小端按位宽组装）。
 * @param bits 输出位长；可为 NULL。
 * @param abortCode 输出中止码（XEtherCAT_SDO_ABORT_*；成功时为 0）；不能为 NULL。
 * @return 成功 true；失败时 abortCode 说明原因。
 * @note  对象不存在 0x06020000、子索引不存在 0x06090011、只写对象被读
 *        0x06010001、位长 > 64 不支持 0x06010000。
 */
bool XEtherCATSlaveOd_read(const XEtherCATSlaveOd* od, uint16_t index, uint8_t subIndex,
                           uint64_t* value, uint32_t* bits, uint32_t* abortCode);

/**
 * @brief 写一个 ≤64 位的对象值（按小端逐字节落到条目的 m_data）。
 * @param od 字典（条目表本身不被改写）。
 * @param index 对象索引。
 * @param subIndex 子索引。
 * @param data 写入数据。
 * @param len 字节数（必须等于 (位长 + 7) / 8）。
 * @param abortCode 输出中止码；不能为 NULL。
 * @return 成功 true。
 * @note  对象/子索引不存在码同读；只读对象被写 0x06010002；长度与位长不符
 *        0x06070010；常量条目（m_data 为空）不可写 0x06010000。
 */
bool XEtherCATSlaveOd_write(XEtherCATSlaveOd* od, uint16_t index, uint8_t subIndex,
                            const uint8_t* data, uint32_t len, uint32_t* abortCode);

/**
 * @brief 填充缺省 ZS-DIO 演示字典（26 条）。
 * @param state 状态/宿主；不能为 NULL。
 * @param inputByte 0x6000:1 输入变量宿主（应用结构提供）。
 * @param outputBytes 0x7000:1/:2 输出变量宿主（2 字节，应用结构提供）。
 * @return 成功时返回 &state->m_od；参数非法/条目超容量返回 NULL。
 * @note  缺省身份四元组 = ZS-DIO（Vendor 0x00000B95 / Product 0x00000008 /
 *        Revision 0x00000001 / Serial 0），可用 setIdentity 覆盖。
 */
XEtherCATSlaveOd* XEtherCATSlaveOd_defaultDio(XEtherCATSlaveOdState* state,
                                              uint8_t* inputByte, uint8_t* outputBytes);

/**
 * @brief 改身份四元组（0x1018:1..4 的宿主字段）。
 * @param state 状态；NULL = 忽略。
 */
void XEtherCATSlaveOd_setIdentity(XEtherCATSlaveOdState* state, uint32_t vendorId,
                                  uint32_t productCode, uint32_t revisionNo,
                                  uint32_t serialNo);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_SLAVE_OD_H */
