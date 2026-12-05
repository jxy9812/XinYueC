/**
 * @file XCanOpenSdoClient_Protected.h
 * @brief SDO 客户端内部在途表操作——**仅供实现与测试钩子使用**
 *        （消费方：XCanOpenSdoClient 自身实现、XCanOpenMaster 的 stop
 *        在途收口、XCanOpenTest 的在途表断言）。
 */

#include "XCanOpen_config.h"
#if XPROTOCOL_ON
#if XCAN_ON
#if XCANOPEN_ON
#if XCANOPEN_SDO_ON

#ifndef XCANOPENSDOCLIENT_PROTECTED_H
#define XCANOPENSDOCLIENT_PROTECTED_H

#include "XCanOpenSdoClient.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 按节点号查找在途 Reply（借用指针；不摘手）。
 * @return 在途 Reply；无匹配返回 NULL（同节点单飞判据亦用本函数）
 */
XCanOpenSdoReply* XCanOpenSdoClient_inflightFind(XCanOpenSdoClient* client, uint8_t nodeId);

/**
 * @brief 从在途表摘手（不释放 Reply；abandonReply 与 stop 在途收口的基座）。
 * @return 摘手成功 true；不在表返回 false
 * @note  摘手后该 Reply 不再被客户端触碰（迟到应答/超时回调都不会碰到它）。
 */
bool XCanOpenSdoClient_inflightTake(XCanOpenSdoClient* client, XCanOpenSdoReply* reply);

#ifdef __cplusplus
}
#endif

#endif /* XCANOPENSDOCLIENT_PROTECTED_H */

#endif /* XCANOPEN_SDO_ON */
#endif /* XCANOPEN_ON */
#endif /* XCAN_ON */
#endif /* XPROTOCOL_ON */
