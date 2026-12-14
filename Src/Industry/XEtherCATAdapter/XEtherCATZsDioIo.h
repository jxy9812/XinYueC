/**
 * @file       XEtherCATZsDioIo.h
 * @brief      中盛 ZS-DIO-R-5A-8-ETHERCAT（8 入 8 继电器）IO 模块子类。
 * @details    本文件属于 XEtherCATAdapter 层（依赖 XIoData）。子类只提供厂家
 *             ESI 与点语义（role/名字）：SM/PDO/DC 等主站配置全部由父类
 *             `XEtherCATIoModule` 从内置 ESI 自动生成，不再写死常量。
 *
 *             点语义与旧 `XEtherCATZsDioTable` 逐值一致（28 点）：
 *             - role 0~7   继电器 1~8（输出字节 0 的 bit0~7）；
 *             - role 8~15  联动 1~8（输出字节 1 的 bit0~7）；
 *             - role 16~23 DI 1~8（输入字节 0 的 bit0~7）；
 *             - role 25/26/27/28 四个整字节视图（继电器位图/联动位图/DI 位图/
 *               Test input 占位）。
 */
#ifndef XETHERCAT_ZSDIOIO_H
#define XETHERCAT_ZSDIOIO_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATIoModule.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON

/** @brief 型号名（与厂家 ESI 的 Type 文本一致）。 */
#define XETHERCAT_ZSDIO_NAME "ZS-DIO-R-5A-8-ETHERCAT"

/** @brief 继电器 1~8（role 0~7）。 */
#define XETHERCAT_ZSDIO_ROLE_RELAY(n) ((uint16_t)(0u + (n)))   /* n = 0..7 */
/** @brief 联动 1~8（role 8~15）。 */
#define XETHERCAT_ZSDIO_ROLE_LINK(n)  ((uint16_t)(8u + (n)))   /* n = 0..7 */
/** @brief DI 1~8（role 16~23）。 */
#define XETHERCAT_ZSDIO_ROLE_INPUT(n) ((uint16_t)(16u + (n)))  /* n = 0..7 */
#define XETHERCAT_ZSDIO_ROLE_RELAY_MASK 25u /**< 继电器整字节（U8，写）。 */
#define XETHERCAT_ZSDIO_ROLE_LINK_MASK  26u /**< 联动整字节（U8，写）。 */
#define XETHERCAT_ZSDIO_ROLE_INPUT_MASK 27u /**< DI 整字节（U8，读）。 */
#define XETHERCAT_ZSDIO_ROLE_TEST_INPUT 28u /**< Test input 整字节（U8，读，占位）。 */

/* 子类无新增虚槽：枚举从父类槽位数开始（XCLASS_DEFINE_BEGING 开枚举）。 */
XCLASS_DEFINE_BEGING(XEtherCATZsDioIo)
XCLASS_DEFINE_EXTEND_END(XEtherCATZsDioIo, XEtherCATIoModule)

/**
 * @brief ZS-DIO 模块对象（第一成员继承 XEtherCATIoModule）。
 * @details 成员禁止直接访问，一律经 XEtherCATIoModule_* / XEtherCATZsDioIo_* API。
 */
typedef struct XEtherCATZsDioIo {
    XEtherCATIoModule m_base;       /**< 基类。 */
} XEtherCATZsDioIo;

/* ==================== 构造/析构 ==================== */

/** @brief 初始化 XEtherCATZsDioIo 类的虚函数表（单例）。 @return 虚表；不可释放。 */
XVtable* XEtherCATZsDioIo_class_init(void);

/**
 * @brief 栈上初始化一个 ZS-DIO 模块（未 build）。
 * @param self 目标对象；不能为 NULL，可为未初始化内存。
 * @return 无。与 XEtherCATZsDioIo_deinit 成对出现。
 */
void XEtherCATZsDioIo_init(XEtherCATZsDioIo* self);

/** @brief 堆上创建一个 ZS-DIO 模块（不再使用时 XClassDelete）。 @return 模块；失败 NULL。 */
XEtherCATZsDioIo* XEtherCATZsDioIo_create(void);

/**
 * @brief 反初始化（不释放主站/ESI 文本；声明表须先 XIoAssembly_unmount）。
 * @param self 模块。
 * @return 无。
 */
void XEtherCATZsDioIo_deinit(XEtherCATZsDioIo* self);

/**
 * @brief 内置厂家 ESI 文本（借用；UTF-8 XML）。
 * @return ESI 文本；不可释放。
 * @note  与父类 EsiText 虚槽返回同一份文本；可直接传给
 *        `XEtherCATEsi_loadText` 或 `XEtherCATIoModule_setEsiText`。
 */
const char* XEtherCATZsDioIo_esiText(void);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_ZSDIOIO_H */
