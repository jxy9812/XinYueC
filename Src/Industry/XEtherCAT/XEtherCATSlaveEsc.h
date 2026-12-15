/**
 * @file       XEtherCATSlaveEsc.h
 * @brief      EtherCAT 从站控制器（ESC）寄存器/DPRAM 访问抽象。
 * @details    协议逻辑只通过本抽象读写 ESC：真机后端（ET1100/LAN9252 的 SPI/
 *             并口）与 PC 测试后端（XEtherCATSlaveSoftwareEsc）各自实现一组
 *             ops，协议层不区分硬件。抽象本身不分配内存、不缓存：ops 的
 *             ctx 由调用方提供，读写直接透传给后端。
 *
 *             失败一律 fail-closed：ops 为空、ctx 为空、data 为空、长度为 0、
 *             地址 + 长度越过 16 位 ESC 地址空间（0x0000~0xFFFF）都返回 false，
 *             不触碰后端。
 *
 *             本文件只依赖 <stdint.h>/<stdbool.h>/<stddef.h> 与容量配置头，可在裸机工程
 *             单独包含；不依赖 XObject/XIoData/平台头。
 */
#ifndef XETHERCAT_SLAVE_ESC_H
#define XETHERCAT_SLAVE_ESC_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "XEtherCATSlave_config.h"

/**
 * @brief ESC 后端读写回调。
 * @param ctx 后端上下文（实现方给出）。
 * @param addr ESC 地址（寄存器 0x0000~0x0FFF 或 DPRAM 0x1000 起）。
 * @param data 读写数据；长度由 len 决定。
 * @param len 字节数（> 0）。
 * @return 后端完成 true；地址不存在/总线错误 false。
 */
typedef struct XEtherCATSlaveEscOps {
    bool (*read)(void* ctx, uint16_t addr, uint8_t* data, uint32_t len);
    bool (*write)(void* ctx, uint16_t addr, const uint8_t* data, uint32_t len);
} XEtherCATSlaveEscOps;

/**
 * @brief ESC 访问器（值语义，由调用方持有）。
 */
typedef struct XEtherCATSlaveEsc {
    const XEtherCATSlaveEscOps* m_ops; /**< 后端回调；NULL = 未初始化。 */
    void* m_ctx;                       /**< 后端上下文；NULL = 未初始化。 */
} XEtherCATSlaveEsc;

/**
 * @brief 初始化 ESC 访问器。
 * @param esc 访问器；不能为 NULL。
 * @param ops 后端回调；NULL、read/write 任一为空都失败。
 * @param ctx 后端上下文；NULL 失败（软件后端传自身，硬件后端传总线句柄）。
 * @return 成功 true；失败时 esc 被清空（后续读写继续 fail-closed）。
 */
bool XEtherCATSlaveEsc_init(XEtherCATSlaveEsc* esc, const XEtherCATSlaveEscOps* ops,
                            void* ctx);

/** @brief 读 1 字节。 @return 成功 true。 */
bool XEtherCATSlaveEsc_read8(const XEtherCATSlaveEsc* esc, uint16_t addr, uint8_t* value);
/** @brief 读 2 字节（小端）。 @return 成功 true。 */
bool XEtherCATSlaveEsc_read16(const XEtherCATSlaveEsc* esc, uint16_t addr, uint16_t* value);
/** @brief 读 4 字节（小端）。 @return 成功 true。 */
bool XEtherCATSlaveEsc_read32(const XEtherCATSlaveEsc* esc, uint16_t addr, uint32_t* value);
/** @brief 写 1 字节。 @return 成功 true。 */
bool XEtherCATSlaveEsc_write8(XEtherCATSlaveEsc* esc, uint16_t addr, uint8_t value);
/** @brief 写 2 字节（小端）。 @return 成功 true。 */
bool XEtherCATSlaveEsc_write16(XEtherCATSlaveEsc* esc, uint16_t addr, uint16_t value);
/** @brief 写 4 字节（小端）。 @return 成功 true。 */
bool XEtherCATSlaveEsc_write32(XEtherCATSlaveEsc* esc, uint16_t addr, uint32_t value);

/**
 * @brief 读一段（块读）。
 * @return 成功 true；未初始化/参数非法/地址越界 false。
 */
bool XEtherCATSlaveEsc_readBlock(const XEtherCATSlaveEsc* esc, uint16_t addr,
                                 uint8_t* data, uint32_t len);

/**
 * @brief 写一段（块写）。
 * @return 成功 true；未初始化/参数非法/地址越界 false。
 */
bool XEtherCATSlaveEsc_writeBlock(XEtherCATSlaveEsc* esc, uint16_t addr,
                                  const uint8_t* data, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_SLAVE_ESC_H */
