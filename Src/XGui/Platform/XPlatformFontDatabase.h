/****************************************************************************
 * @file       XPlatformFontDatabase.h
 * @brief      平台字体数据库不透明接口。
 * @details    公共层只保存字体家族快照；Linux/Windows 的字体枚举由 Drive
 *             后端完成，嵌入式可保留空快照而不依赖系统字体 API。
 ****************************************************************************/
#ifndef XPLATFORMFONTDATABASE_H
#define XPLATFORMFONTDATABASE_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include "XString.h"
#include "XFont.h"
#include "XGuiConfig.h"
#include "XMemory.h"
#include "XVector.h"

#if XPLATFORMINTEGRATION_ON
typedef struct XPlatformFontDatabase XPlatformFontDatabase;
/** @brief 平台默认字体（对标 QPlatformFontDatabase::defaultFont）。 */
XFont XPlatformFontDatabase_defaultFont(const XPlatformFontDatabase* self);
/** @brief 标准字号列表（对标 QPlatformFontDatabase::standardSizes；
 *        元素为 int 的 XVector，调用方释放）。 */
XVector* XPlatformFontDatabase_standardSizes(
        const XPlatformFontDatabase* self);

/**
 * @brief      使用指定内存类型创建平台字体数据库并收集家族快照。
 * @details    创建时经 Drive 后端一次性枚举系统字体家族；嵌入式后端
 *             可保留空快照而不依赖系统字体 API。
 * @param      memory 对象内存类型。
 * @return     新对象指针；分配失败返回 NULL，调用方用
 *             XPlatformFontDatabase_destroy 释放。
 */
XPlatformFontDatabase* XPlatformFontDatabase_create_ex(XMemoryType memory);
/**
 * @brief      使用默认内存类型创建平台字体数据库。
 * @return     新对象指针；失败返回 NULL，调用方用
 *             XPlatformFontDatabase_destroy 释放。
 */
#define XPlatformFontDatabase_create() \
    XPlatformFontDatabase_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)
/**
 * @brief      释放平台字体数据库及其家族快照。
 * @param      self 目标对象；可为 NULL（不执行任何操作）。
 * @return     无。
 */
void XPlatformFontDatabase_destroy(XPlatformFontDatabase* self);
/**
 * @brief      查询字体家族快照是否收集成功。
 * @param      self 目标对象；可为 NULL。
 * @return     后端收集成功返回 true；入参非法或收集失败返回 false。
 */
bool XPlatformFontDatabase_isValid(const XPlatformFontDatabase* self);
/** @brief 返回新建的字体家族列表；元素为新建 XString*，调用方负责释放。 */
XVector* XPlatformFontDatabase_families(const XPlatformFontDatabase* self);
/**
 * @brief      判断字体家族是否存在于快照中（区分大小写精确匹配）。
 * @param      self 目标对象；可为 NULL。
 * @param      family 家族名；不能为 NULL。
 * @return     存在精确匹配返回 true；入参非法返回 false。
 */
bool XPlatformFontDatabase_hasFamily(const XPlatformFontDatabase* self,
                                     const XString* family);
/**
 * @brief      hasFamily 的 UTF-8 兼容重载（family 按 UTF-8 解码）。
 * @param      self 目标对象；可为 NULL。
 * @param      family 家族名（UTF-8 编码）；可为 NULL。
 * @return     存在精确匹配返回 true；family 为 NULL 返回 false。
 */
bool XPlatformFontDatabase_hasFamily_2(const XPlatformFontDatabase* self,
                                       const char* family);
/**
 * @brief      将请求族名解析为平台真实族名（对标 Qt 6.8 QFontInfo::family
 *              的「未知族→真实族」解析；QFontComboBoxPrivate::updateModel
 *              用它做 foundry 子串比对，qfontcombobox.cpp:306/321）。
 * @details    Qt 的 QFontInfo::family() 返回匹配到的**窗口系统字体的族名**
 *              （qfont.cpp:3102-3106），不是请求原文；未知族名经字体数据库
 *              替换/匹配收敛为应用缺省族。本接口复用同一平台数据源：
 *              Linux 桌面走 fontconfig 的 FcFontMatch（取代 FcConfigSubstitute
 *              ——探针实测 substitute 对未知族**原样回显**、match 才收敛到
 *              缺省族，与 QFontInfo 口径一致），Windows 走 GDI
 *              CreateFontIndirectW + GetTextFaceW 的真实 face 族名，无字体
 *              API 的嵌入式后端返回 false（调用方保留请求族名，不臆造）。
 *              匹配是**只读**的：Linux 档沿用 XFontComboBox.c 的
 *              FcConfigGetCurrent 只读单例口径，不自建 FcInit/FcFini。
 * @param      family 请求族名（UTF-8）；可为 NULL/空串（空串=查平台缺省族）。
 * @param      out 输出缓冲（UTF-8）；非 NULL 时至少 1 字节。
 * @param      outCap 输出缓冲字节容量。
 * @return     解析成功且写入 out 返回 true；平台无解析能力/失败返回 false。
 */
bool XPlatformFontDatabase_resolveFamily(const char* family, char* out,
                                         size_t outCap);
/**
 * @brief      判断字体家族是否为等宽（对标 Qt 6.8
 *             QFontDatabase::isFixedPitch 的族级口径）。
 * @details    Qt 的等宽判定取平台字体元数据（FT face 的
 *             FT_FACE_FLAG_FIXED_WIDTH）。本接口同源：
 *             - Linux/fontconfig：经 FcFontMatch 解析请求族后取
 *               FC_SPACING 整数——FC_MONO(100)/FC_CHARCELL(110) 判等宽，
 *               FC_PROPORTIONAL(0)/FC_DUAL(90) 判比例（FC_DUAL 为半宽，
 *               按 Qt 口径不算等宽）；命中的不是请求族本身（未知族被
 *               fontconfig 替换成缺省族）时**不采信替换族的元数据**；
 *             - Windows：GDI CreateFontIndirectW + GetTextMetricsW 的
 *               TMPF_FIXED_PITCH 位（**该位语义是反的**：置位表示
 *               **非**等宽，清零才是等宽，与 Qt/Windows 惯例一致），
 *               face 经 GetTextFaceW 复核为请求族本身才采信；
 *             - 查不到 FC_SPACING / 无字体 API 的平台：回落度量探测
 *               （解析成轮廓 face 后比较 'i'/'W' 推进宽，相等即等宽），
 *               未知族保守判非等宽。
 *               fontconfig 档沿用 resolveFamily 的**只读**单例口径
 *              （FcFontMatch 单次查询，不自建 FcInit/FcFini，理由见
 *              XPlatformFontDatabase.c 与 Drive 的 collect 头注）。
 * @param      family 家族名（UTF-8 编码）；可为 NULL/空串（返回 false）。
 * @return     等宽返回 true；比例字体、未知族或无字体元数据返回 false。
 */
bool XPlatformFontDatabase_isFixedPitch(const char* family);
/* Drive 后端入口；不得在 Src 中包含平台字体头文件。 */
/**
 * @brief      枚举平台字体家族并写入输出向量（Drive 后端实现）。
 * @param      families 输出向量；元素为新建 XString*，归向量所有；
 *             不能为 NULL。
 * @return     收集成功返回 true；平台无字体 API 时返回 false（空快照）。
 */
bool XPlatformFontDatabaseDriver_collect(XVector* families);
#endif

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif
