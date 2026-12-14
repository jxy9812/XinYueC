/**
 * @file       XEtherCATPort_Protected.h
 * @brief      端口实现专用入口：上报收到的帧、记录错误文本。
 */
#ifndef XETHERCAT_PORT_PROTECTED_H
#define XETHERCAT_PORT_PROTECTED_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATPort.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON

/**
 * @brief 向后端登记的回调交付一帧 EtherCAT。
 * @param port 端口。
 * @param frame 帧（借用；回调返回后即可复用）。
 * @param len 帧长。
 * @return 无。非 EtherCAT 帧被丢弃并计入 rxErrors。
 */
void XEtherCATPort_emitFrame(XEtherCATPort* port, const uint8_t* frame, uint32_t len);

/**
 * @brief 记录最近一次错误文本。
 * @param port 端口。
 * @param text UTF-8 文本；NULL = 清空。
 * @return 无。
 */
void XEtherCATPort_setLastError(XEtherCATPort* port, const char* text);

#endif

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_PORT_PROTECTED_H */
