/**
 * @file XCanOpenDictionary.h
 * @brief CANopen 对象字典模型：index/subindex 条目（类型/访问/值/PDO 可映射）
 *        + CiA301 通信区默认条目一键注入 + 厂商区自定义。
 * @details [XProtocol/XCanOpen] 纯逻辑值语义层（与 XCanOpenPdu 同层，
 *          禁止 include Sdo 系头/Master 头/XCanBusDevice.h）。条目为 POD 值类型，
 *          经 XVector 值语义存储（进容器前 memset 局部条目）；同键
 *          (index, subIndex) 覆盖写入。CiA301 默认区由 addCiA301Defaults
 *          以静态表驱动注入（清单见该函数注释，与 XCanOpenDictionary.c
 *          的静态缺省表**逐字一致**，v2 定案 16 条）。
 */

#include "XCanOpen_config.h"
#if XPROTOCOL_ON
#if XCAN_ON
#if XCANOPEN_ON

#ifndef XCANOPENDICTIONARY_H
#define XCANOPENDICTIONARY_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "XVector.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 对象字典条目数据类型（CiA301 表 ODED-TYPE；枚举值 = 数据类型编码）。
 */
typedef enum {
    XCanOpenOdType_Boolean = 0x01,             ///< 布尔
    XCanOpenOdType_Int8 = 0x02,                ///< 8 位有符号
    XCanOpenOdType_Int16 = 0x03,               ///< 16 位有符号
    XCanOpenOdType_Int32 = 0x04,               ///< 32 位有符号
    XCanOpenOdType_Uint8 = 0x05,               ///< 8 位无符号
    XCanOpenOdType_Uint16 = 0x06,              ///< 16 位无符号
    XCanOpenOdType_Uint32 = 0x07,              ///< 32 位无符号
    XCanOpenOdType_Real32 = 0x08,              ///< 32 位浮点
    XCanOpenOdType_VisibleString = 0x09,       ///< 可见字符串（m_str）
    XCanOpenOdType_OctetString = 0x0A,         ///< 八位组串（m_value.m_raw）
    XCanOpenOdType_Real64 = 0x11,              ///< 64 位浮点
    XCanOpenOdType_Int64 = 0x15,               ///< 64 位有符号
    XCanOpenOdType_Uint64 = 0x1B               ///< 64 位无符号
} XCanOpenOdType;

/**
 * @brief 对象字典条目访问权限。
 */
typedef enum {
    XCanOpenOdAccess_Ro = 0,                   ///< 只读
    XCanOpenOdAccess_Wo = 1,                   ///< 只写
    XCanOpenOdAccess_Rw = 2,                   ///< 读写
    XCanOpenOdAccess_Const = 3                 ///< 常量（只读且可缓存）
} XCanOpenOdAccess;

/**
 * @brief 对象字典条目（POD 值类型；进容器前 memset）。
 */
typedef struct XCanOpenOdEntry {
    uint16_t m_index;                          ///< 对象索引（0x0000~0xFFFF）
    uint8_t m_subIndex;                        ///< 子索引（0~255）
    uint8_t m_type;                            ///< 数据类型（XCanOpenOdType）
    uint8_t m_access;                          ///< 访问权限（XCanOpenOdAccess）
    uint8_t m_pdoMappable;                     ///< 是否 PDO 可映射（0/1）
    union {
        uint8_t m_u8;                          ///< 8 位无符号值
        uint16_t m_u16;                        ///< 16 位无符号值
        uint32_t m_u32;                        ///< 32 位无符号值
        uint64_t m_u64;                        ///< 64 位无符号值
        int8_t m_i8;                           ///< 8 位有符号值
        int16_t m_i16;                         ///< 16 位有符号值
        int32_t m_i32;                         ///< 32 位有符号值
        int64_t m_i64;                         ///< 64 位有符号值
        float m_f32;                           ///< 32 位浮点值
        uint8_t m_raw[8];                      ///< 原始字节（OctetString/小端打包源）
    } m_value;
    char m_str[64];                            ///< 字符串值（VisibleString，含结尾 '\0'）
} XCanOpenOdEntry;

/**
 * @brief 对象字典（条目动态表；XVector 值语义存 XCanOpenOdEntry）。
 */
typedef struct XCanOpenDictionary {
    XVector* m_entries;                        ///< 条目表（元素=XCanOpenOdEntry 值）；NULL=未初始化
} XCanOpenDictionary;

/**
 * @brief 初始化对象字典（创建条目容器；重复调用安全：先释放旧表）。
 * @param od 字典指针（非 NULL）
 */
void XCanOpenDictionary_init(XCanOpenDictionary* od);

/**
 * @brief 反初始化（释放条目容器并置 NULL）。
 * @param od 字典指针（可为 NULL，空操作）
 */
void XCanOpenDictionary_deinit(XCanOpenDictionary* od);

/**
 * @brief 添加/覆盖条目（同键 (index, subIndex) 覆盖写入）。
 * @param od 字典指针（非 NULL）
 * @param entry 条目（借用：函数内值拷贝；进容器前 memset 拷贝件由容器持有）
 * @return 成功 true；od/entry 为 NULL 或容器未创建返回 false
 */
bool XCanOpenDictionary_addEntry(XCanOpenDictionary* od, const XCanOpenOdEntry* entry);

/**
 * @brief 移除条目。
 * @param od 字典指针（非 NULL）
 * @param index 对象索引
 * @param subIndex 子索引
 * @return 找到并移除 true；未找到/参数无效返回 false
 */
bool XCanOpenDictionary_removeEntry(XCanOpenDictionary* od, uint16_t index, uint8_t subIndex);

/**
 * @brief 查找条目（只读借用）。
 * @param od 字典指针（非 NULL）
 * @param index 对象索引
 * @param subIndex 子索引
 * @param out 输出条目借用指针（字典存续期间有效，禁止释放）
 * @return 找到 true；未找到/参数无效返回 false（*out 不改动）
 */
bool XCanOpenDictionary_entry_const(const XCanOpenDictionary* od, uint16_t index, uint8_t subIndex,
                                    const XCanOpenOdEntry** out);

/**
 * @brief 读条目为 uint32（整数类型按宽度零扩展/符号保持经位宽截断）。
 * @return 成功 true；条目不存在或参数无效返回 false（fail-closed）
 */
bool XCanOpenDictionary_readU32(const XCanOpenDictionary* od, uint16_t index, uint8_t subIndex,
                                uint32_t* out);

/**
 * @brief 写条目为 uint32（整数类型按 m_type 宽度截断存储；越权返回 false）。
 * @return 成功 true；条目不存在、只读或参数无效返回 false
 */
bool XCanOpenDictionary_setValueU32(XCanOpenDictionary* od, uint16_t index, uint8_t subIndex,
                                    uint32_t value);

/**
 * @brief 访问权限检查（XCanOpenOdAccess 语义：Ro/Const 拒写、Wo 拒读、Rw 放行）。
 * @param entry 条目（非 NULL）
 * @param isWrite true=写检查 false=读检查
 * @return 允许该访问 true
 */
bool XCanOpenDictionary_checkAccess(const XCanOpenOdEntry* entry, bool isWrite);

/**
 * @brief 一键注入 CiA301 通信区默认条目（16 条，与 XCanOpenDictionary.c
 *        静态缺省表逐字一致；v2 定案 16 条——0x1018 身份对象收敛为
 *        sub0+厂商ID+产品码 三条，sub0=2 与实际身份子条目数自洽，版本
 *        信息由 0x100A 承担）：
 *        0x1000(设备类型 U32 ro)=0、0x1001(错误寄存器 U8 ro)=0、
 *        0x1003 sub0(预定义错误域条目数 U8 rw)=0、0x1005(COB-ID SYNC
 *        U32 rw)=0x80、0x1006(通信周期 U32 rw)=0、0x1007(同步窗口
 *        U32 rw)=0、0x1008/0x1009/0x100A(厂商名/设备名/版本
 *        VISIBLE_STRING const)="XCanOpen"/"XinYueC"/"1.0"、
 *        0x1014(COB-ID EMCY U32 rw)=0x80+nodeId、
 *        0x1016 sub0(消费心跳条目数 U8 rw)=0、0x1017(生产者心跳时间
 *        U16 rw)=0、0x1018 sub0(身份对象条目数 U8 const)=2 +
 *        sub1/sub2(厂商 ID/产品码 U32 const)=0、0x1019(SYNC 计数溢出
 *        U8 rw)=0。
 * @param od 字典指针（非 NULL）
 * @param nodeId 本站节点号（1~127；用于 0x1014 缺省 EMCY COB）
 * @return 全部注入成功 true；任一失败（含参数无效）返回 false
 */
bool XCanOpenDictionary_addCiA301Defaults(XCanOpenDictionary* od, uint8_t nodeId);

/**
 * @brief 条目总数。
 * @return 条目数；od 为 NULL 或容器未创建返回 0
 */
int XCanOpenDictionary_entryCount(const XCanOpenDictionary* od);

#ifdef __cplusplus
}
#endif

#endif /* XCANOPENDICTIONARY_H */

#endif /* XCANOPEN_ON */
#endif /* XCAN_ON */
#endif /* XPROTOCOL_ON */
