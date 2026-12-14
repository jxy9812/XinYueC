/**
 * @file       XEtherCATIoModule_Protected.h
 * @brief      XEtherCATIoModule 受保护接口：虚槽分派入口（供子类/内部实现使用）。
 * @details    子类在 class_init 里用 `XVTABLE_OVERLOAD_DEFAULT(EXEtherCATIoModule_*,
 *             子类实现)` 重载虚槽；父类 build 经本文件的 `_base` 分派入口调用。
 */
#ifndef XETHERCATIOMODULE_PROTECTED_H
#define XETHERCATIOMODULE_PROTECTED_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATIoModule.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON

/**
 * @brief EsiText 虚槽的分派入口。
 * @param self 模块。
 * @return 厂家 ESI 文本（借用）；self 为 NULL 返回 NULL。
 */
const char* XEtherCATIoModule_esiText_base(const XEtherCATIoModule* self);

/**
 * @brief RoleForEntry 虚槽的分派入口。
 * @param self 模块。
 * @param blockId 目标块 id（0 输出 / 1 输入）。
 * @param ordinal 条目顺序号（0 基）。
 * @param entry 条目（借用）。
 * @param bitIndex >= 0 = 位点；-1 = 整值点。
 * @return role；0xFFFF = 跳过。
 */
uint16_t XEtherCATIoModule_roleForEntry_base(const XEtherCATIoModule* self,
                                             uint8_t blockId, uint32_t ordinal,
                                             const XEtherCATEsiPdoEntry* entry,
                                             int16_t bitIndex);

/**
 * @brief PointNameForEntry 虚槽的分派入口。
 * @param self 模块。
 * @param blockId 目标块 id（0 输出 / 1 输入）。
 * @param ordinal 条目顺序号（0 基）。
 * @param entry 条目（借用）。
 * @param bitIndex >= 0 = 位点；-1 = 整值点。
 * @param role 已分配的 role。
 * @return 借用名字；NULL/空由调用方回退到 ESI 名。
 */
const char* XEtherCATIoModule_pointNameForEntry_base(const XEtherCATIoModule* self,
                                                     uint8_t blockId, uint32_t ordinal,
                                                     const XEtherCATEsiPdoEntry* entry,
                                                     int16_t bitIndex, uint16_t role);

/**
 * @brief BitCountForEntry 虚槽的分派入口。
 * @param self 模块。
 * @param blockId 目标块 id（0 输出 / 1 输入）。
 * @param ordinal 条目顺序号（0 基）。
 * @param entry 条目（借用）。
 * @return 该条目展开的单位点数（父类缺省 0）。
 */
uint16_t XEtherCATIoModule_bitCountForEntry_base(const XEtherCATIoModule* self,
                                                 uint8_t blockId, uint32_t ordinal,
                                                 const XEtherCATEsiPdoEntry* entry);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCATIOMODULE_PROTECTED_H */
