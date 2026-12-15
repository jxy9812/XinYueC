/**
 * @file       XEtherCATLink.h
 * @brief      EtherCAT 链路：XIoLink 的 EtherCAT 后端（一台主站 + 一台从站）。
 * @details    [XIoData 第 4 代契约] 链路只搬字节：
 *               - Bind 把声明表的块登记成主站过程数据镜像里的一段；
 *               - 主站每完成一个 LRW 周期（cycleCompleted），链路按块声明
 *                 的周期把输入镜像里的字节发 BlockData；
 *               - 写受理后拷进输出镜像并登记在途，**下一个成功周期**发
 *                 WriteDone（受理与完成分离；完成永远晚于受理）；
 *               - 主站进 Error/Stopped 发 BlockOffline；Stop 时在途写取消。
 *
 *             一台从站一个链路：主站过程数据镜像按扫描顺序排布，链路通过
 *             XEtherCATBlockAddr 里的绝对偏移取自己那一台从站的数据。
 *
 *             线程模型：与框架一致单线程事件循环。
 */
#ifndef XETHERCAT_LINK_H
#define XETHERCAT_LINK_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"
#include "XIoLink.h"
#include "XEtherCATMaster.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON

/** @brief 一条链路最多登记的块数。 */
#ifndef XETHERCATLINK_MAX_BLOCKS
#define XETHERCATLINK_MAX_BLOCKS 32u
#endif

/** @brief 在途写请求上限。 */
#ifndef XETHERCATLINK_INFLIGHT_CAP
#define XETHERCATLINK_INFLIGHT_CAP 32u
#endif

XCLASS_DEFINE_BEGING(XEtherCATLink)
XCLASS_DEFINE_ENUM(XEtherCATLink, Bind) = XCLASS_VTABLE_GET_SIZE(XIoLink),
XCLASS_DEFINE_ENUM(XEtherCATLink, Unbind),
XCLASS_DEFINE_ENUM(XEtherCATLink, Start),
XCLASS_DEFINE_ENUM(XEtherCATLink, Stop),
XCLASS_DEFINE_ENUM(XEtherCATLink, Read),
XCLASS_DEFINE_ENUM(XEtherCATLink, Write),
XCLASS_DEFINE_ENUM(XEtherCATLink, Cancel),
XCLASS_DEFINE_ENUM(XEtherCATLink, SetSchedule),
XCLASS_DEFINE_ENUM(XEtherCATLink, BlockPeriod),
XCLASS_DEFINE_END(XEtherCATLink)

/** @brief 块登记条目（实现私有；结构体公开只为栈上分配）。 */
typedef struct XEtherCATLinkBlock {
    uint16_t m_id;              /**< 块 id。 */
    uint8_t  m_isOutput;        /**< 1 = 输出（写），0 = 输入（读）。 */
    uint8_t  m_scheduled;       /**< 1 = 周期采集启用。 */
    uint32_t m_offset;          /**< 主站镜像内字节偏移。 */
    uint16_t m_byteLen;         /**< 块字节数。 */
    uint16_t m_reserved;        /**< 对齐。 */
    uint32_t m_periodMs;        /**< 声明周期。 */
    uint32_t m_emitDiv;         /**< 输入块每多少周期发一次。 */
    uint32_t m_divCount;        /**< 当前分频计数。 */
} XEtherCATLinkBlock;

/** @brief 在途写请求。 */
typedef struct XEtherCATLinkInFlight {
    uint32_t m_reqId;           /**< 请求号。 */
    uint16_t m_blockId;         /**< 块 id。 */
    uint8_t  m_used;            /**< 1 = 槽位占用。 */
    uint8_t  m_waitCycles;      /**< 还要等几个成功周期才落定。 */
} XEtherCATLinkInFlight;

/**
 * @brief EtherCAT 链路对象。
 * @details 成员禁止直接访问，一律经 XEtherCATLink_* / XIoLink_* API。
 */
typedef struct XEtherCATLink {
    XIoLink m_base;             /**< 基类。 */
    XEtherCATMaster* m_master;      /**< 借用的主站；不拥有。 */
    uint8_t m_started;          /**< 1 = 已订阅主站信号。 */
    uint8_t m_reserved[3];      /**< 对齐。 */
    int m_blockCount;           /**< 已登记块数。 */
    XEtherCATLinkBlock m_blocks[XETHERCATLINK_MAX_BLOCKS];       /**< 块表。 */
    XEtherCATLinkInFlight m_inFlight[XETHERCATLINK_INFLIGHT_CAP];/**< 在途写表。 */
    XConnection* m_cycleConn;   /**< cycleCompleted 订阅。 */
    XConnection* m_stateConn;   /**< stateChanged 订阅。 */
} XEtherCATLink;

/* ==================== 构造/析构 ==================== */

XVtable* XEtherCATLink_class_init(void);
void XEtherCATLink_init(XEtherCATLink* link, XEtherCATMaster* master);
XEtherCATLink* XEtherCATLink_create(XEtherCATMaster* master);
/* 释放：不设公开 _deinit（仓库约定）——堆 XClassDelete / 栈 XClassDeinit，
 * 析构虚槽（EXClass_Deinit）自动停链路并回父类。 */

/** @brief 所属主站（借用）。 */
XEtherCATMaster* XEtherCATLink_master(const XEtherCATLink* link);

#endif

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_LINK_H */
