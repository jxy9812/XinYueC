/**
 * @file       XEtherCATSlave.h
 * @brief      EtherCAT 从站协议栈核心（ESC 访问 + 对象字典 + AL + 邮箱/CoE +
 *             过程数据 + SM 看门狗 + DC + SII 镜像 + Emergency）。
 * @details    [2026-12-14] 在 S11 骨架（AL 状态机 / SM0→CoE→SM1 邮箱路径）
 *             之上补齐一台完整 DIO 从站的运行面：
 *             - 过程数据：软件 ESC 的 LRW/LWR 按 FMMU 写 SM2 物理缓冲后，
 *               run 把 SM2 字节按 OD 映射（0x7000:01/:02）写进 OD 变量并调
 *               应用输出回调；应用经 XEtherCATSlave_setInputs 更新 SM3 缓冲
 *               与 0x6000 输入变量（SAFEOP→OP 仍要求「见过过程数据」）；
 *             - SM 看门狗：SM2 控制字节 bit6 且 0x0420 非 0 时受控，LRW 写
 *               SM2 重置计时，run 按注入时间源检查，超时置 AL 错误 0x001B
 *               并落输出安全值（OD 输出变量清零）；重发 LRW 清错误；
 *             - DC：时间源可注入（缺省用软件 ESC 的内部计数），0x0900 写
 *               锁存 / 0x0918 原始本地时间 / 0x0920 系统时间偏移 / 0x0910
 *               稳态抽象等寄存器语义在软件 ESC；SYNC0/1 惰性计数与脉冲
 *               回调在本层；
 *             - SII：init 时由 XEtherCATSlaveSii 生成 128 字缺省镜像
 *               （身份/邮箱/类别 10/类别 30/结束标记）写进软件 ESC 的
 *               EEPROM 镜像，主站 SII 引擎（0x0502/0x0508）直接可读；
 *             - EMCY：raiseEmergency 进容量 8 的队列（队满丢最旧），SM1
 *               空闲时由 run 发出。
 *
 *             本结构是普通 C 结构体（可在单片机单独包含；桌面/服务器集成
 *             的 XObject 包装见 XEtherCATSlaveObject，2026-12-14 S13 已落地）：
 *             除 EMCY 队列的一小块缓冲外不分配堆内存、不阻塞、不建线程，
 *             所有推进由调用方在事件循环里调 run；不再使用时对队列缓冲
 *             调 XClassDeinit(&s.m_emcy.m_queue) 释放（框架类析构；本模块
 *             不自写 _deinit——仓库约定，同 XAutoController 收口方式）。
 */
#ifndef XETHERCAT_SLAVE_H
#define XETHERCAT_SLAVE_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

#include "XEtherCATTypes.h"
#include "XEtherCATSlave_config.h"
#include "XEtherCATSlaveEsc.h"
#include "XEtherCATSlaveOd.h"
#include "XEtherCATSlaveAl.h"
#include "XEtherCATSlaveCoe.h"
#include "XEtherCATSlaveSoftwareEsc.h"
#include "XEtherCATSlaveSii.h"
#include "XEtherCATSlaveEmcy.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

/** @brief 过程数据快照的字节数（SM2 窗口比它大时只快照前 16 字节）。 */
#define XETHERCAT_SLAVE_PD_SNAPSHOT 16u

/**
 * @brief 注入时间源（纳秒；DC 本地时间与 SM 看门狗共用）。
 * @param ctx 注册时给的上下文。
 * @return 当前时间（纳秒）。
 * @note  缺省 NULL = 用软件 ESC 的内部计数 m_localTimeNs（0x0910 写或
 *        setLocalTimeNs 注入）；外部后端没有注入时间源时看门狗不推进。
 */
typedef uint64_t (*XEtherCATSlaveTimeFn)(void* ctx);

/**
 * @brief 应用输出回调：每次 LRW/LWR 把 SM2 写进 OD 映射后调用。
 * @param ctx 注册时给的上下文。
 * @param data SM2 窗口内容（本帧输出过程数据）。
 * @param len SM2 窗口字节数。
 * @note  看门狗超时落安全值（清零）后也会带全零数据调用一次。
 */
typedef void (*XEtherCATSlaveOutputHook)(void* ctx, const uint8_t* data, uint16_t len);

/**
 * @brief SYNC0/SYNC1 脉冲回调：run 里发现惰性计数前进时调用（每次前进通知
 *        一次，count 是当前计数值；时间大步推进不会按步数风暴）。
 * @param ctx 注册时给的上下文。
 * @param syncIndex 0 = SYNC0，1 = SYNC1。
 * @param count 当前惰性计数值。
 */
typedef void (*XEtherCATSlaveSyncHook)(void* ctx, uint8_t syncIndex, uint32_t count);

/**
 * @brief EMCY 受理回调：raiseEmergency 把一条告警排进队列后调用（每条一次；
 *        队列只是缓冲，「发出」发生在 run 把它写进 SM1 时）。
 * @param ctx 注册时给的上下文。
 * @param code 错误码（u16）。
 * @param reg 错误寄存器（u8）。
 * @param data 厂商数据（借用到回调返回）。
 * @param len 厂商数据字节数。
 */
typedef void (*XEtherCATSlaveEmcyHook)(void* ctx, uint16_t code, uint8_t reg,
                                       const uint8_t* data, uint8_t len);

/**
 * @brief EtherCAT 从站协议栈实例（固定容量，可放栈/全局区）。
 * @note  对象字典 m_od 只借用不拥有；内置软件 ESC 时 m_softEsc 由本结构
 *        持有；m_emcy 的队列缓冲由 init 分配（init 可重入，旧缓冲先释放）、
 *        释放走框架类析构 XClassDeinit(&s.m_emcy.m_queue)。
 */
typedef struct XEtherCATSlave {
    XEtherCATSlaveEsc m_esc;            /**< ESC 访问器（内置软件 ESC 或外部后端）。 */
    XEtherCATSlaveSoftwareEsc m_softEsc;/**< 内置软件 ESC（m_usesSoftEsc = 1 时有效）。 */
    const XEtherCATSlaveOd* m_od;       /**< 对象字典（借用）。 */
    XEtherCATSlaveAl m_al;              /**< AL 状态机。 */
    XEtherCATSlaveCoe m_coe;            /**< CoE/SDO 服务器。 */
    XEtherCATSlaveEmcy m_emcy;          /**< EMCY 队列（缓冲经框架 XClassDeinit 释放）。 */
    uint32_t m_identity[4];             /**< 身份四元组（Vendor/Product/Revision/Serial，32 位）。 */
    XEtherCATSlaveTimeFn m_timeFn;      /**< 注入时间源；NULL = 软件 ESC 内部计数。 */
    void* m_timeCtx;                    /**< 时间源上下文。 */
    XEtherCATSlaveOutputHook m_outputHook; /**< 应用输出回调；NULL = 无。 */
    void* m_outputCtx;                  /**< 输出回调上下文。 */
    XEtherCATSlaveSyncHook m_syncHook;  /**< SYNC 脉冲回调；NULL = 无。 */
    void* m_syncCtx;                    /**< SYNC 回调上下文。 */
    XEtherCATSlaveEmcyHook m_emcyHook;  /**< EMCY 受理回调；NULL = 无。 */
    void* m_emcyCtx;                    /**< EMCY 回调上下文。 */
    uint64_t m_outputEventSeen;         /**< 上次处理的软件 ESC 输出事件计数。 */
    uint64_t m_wdStampNs;               /**< SM 看门狗上次重置时刻（时间源口径）。 */
    uint32_t m_sync0Seen;               /**< 上次发出的 SYNC0 计数（脉冲回调去重）。 */
    uint32_t m_sync1Seen;               /**< 上次发出的 SYNC1 计数。 */
    uint16_t m_processDataLen;          /**< 最近一次输出过程数据字节数（快照长度）。 */
    uint16_t m_mailboxLength;           /**< SM1 最近一帧应答的邮箱长度字段（不含邮箱头）。 */
    uint8_t  m_mailboxPending;          /**< 1 = SM0 有待处理的邮箱请求。 */
    uint8_t  m_usesSoftEsc;             /**< 1 = m_esc 指向 m_softEsc（内置软件 ESC）。 */
    uint8_t  m_processDataSeen;         /**< 1 = 已见过至少一帧过程数据（OP 门槛）。 */
    uint8_t  m_wdTimedOut;              /**< 1 = SM 看门狗已超时（0x001B 在挂）。 */
    uint8_t  m_processDataSnapshot[XETHERCAT_SLAVE_PD_SNAPSHOT]; /**< 最近一次输出过程数据。 */
    uint16_t m_alControlLast;           /**< 上一次处理过的 AL 控制值（轮询去重）。 */
    uint8_t  m_alControlValid;          /**< m_alControlLast 有效。 */
    uint8_t  m_reserved1[5];            /**< 对齐。 */
    uint32_t m_mailboxRequests;         /**< 已处理的邮箱请求数（诊断）。 */
    uint32_t m_mailboxFailures;         /**< 处理失败的邮箱请求数（诊断）。 */
} XEtherCATSlave;

/**
 * @brief 初始化协议栈实例。
 * @param slave 实例；不能为 NULL。
 * @param od 对象字典；NULL 且 ops 为空时用内置软件 ESC 的缺省 ZS-DIO 字典。
 * @param ops 外部 ESC 后端回调；NULL = 使用内置软件 ESC（m_softEsc）。
 * @param ctx 外部后端上下文（ops 非空时必须非空）。
 * @return 成功 true；参数非法/ESC 抽象绑定失败/没有对象字典/EMCY 队列
 *         分配失败 false（实例清零）。
 * @note  内置软件 ESC 时用 XEtherCATSlaveSoftwareEsc_init 建缺省寄存器与
 *        对象字典，并把 ESC 访问器绑到 m_softEsc 上；身份四元组随后从
 *        OD 0x1018:1..4 读出，经 XEtherCATSlaveSii 生成缺省 SII 镜像写进
 *        软件 ESC（身份字 0x08~0x0F、邮箱 0x18~0x1C、类别 10/30）。
 *        外部后端没有统一的 EEPROM 写入口，由应用经
 *        XEtherCATSlaveSii_buildImage 生成镜像后自行写入后端。
 */
bool XEtherCATSlave_init(XEtherCATSlave* slave, const XEtherCATSlaveOd* od,
                         const XEtherCATSlaveEscOps* ops, void* ctx);

/* 释放：不设 _deinit（仓库约定，不自写反初始化函数）——对队列缓冲调
 * XClassDeinit(&s.m_emcy.m_queue) 即可（框架类析构，同 XAutoController
 * 释放嵌入 XCircularQueue 的口径）；之后可重新 init（init 也可重入）。 */

/**
 * @brief 事件驱动推进一次（无循环、无阻塞）。
 * @details 顺序：注入时间源推进软件 ESC 本地时间 → 同步软件 ESC 的邮箱/
 *          过程数据事件 → 处理 AL 控制值变化 → 处理 SM0 邮箱请求（应答写
 *          SM1、置满位）→ 输出过程数据映射/回调与看门狗重置 → 看门狗超时
 *          检查 → SYNC 脉冲回调 → EMCY 发送。AL 未到 PREOP 时到达的邮箱
 *          请求被丢弃（清 pending/满位），与真 ESC 的邮箱只在 PREOP 及以上
 *          运行一致；SM 窗口配得比 128 大时按 XETHERCAT_MAX_MAILBOX 夹取
 *          （请求/应答缓冲固定 128，主站侧同口径）。
 */
void XEtherCATSlave_run(XEtherCATSlave* slave);

/**
 * @brief 改身份四元组：同时写 OD 0x1018 变量与内置软件 ESC 的 SII 镜像。
 * @param slave 实例；NULL = 忽略。
 * @note  外部 ESC 后端的 SII 镜像（EEPROM 字）由应用负责（见 init 的说明）；
 *        这里只更新 m_identity、对象字典变量与内置镜像的身份字。
 */
void XEtherCATSlave_setIdentity(XEtherCATSlave* slave, uint32_t vendorId,
                                uint32_t productCode, uint32_t revisionNo,
                                uint32_t serialNo);

/** @brief 注册 AL 状态变化回调（转发到 AL 状态机）。 */
void XEtherCATSlave_setAlHook(XEtherCATSlave* slave, XEtherCATSlaveAlHook hook, void* ctx);

/** @brief 注册应用输出回调（SM2 映射进 OD 之后调用；NULL = 注销）。 */
void XEtherCATSlave_setOutputHook(XEtherCATSlave* slave, XEtherCATSlaveOutputHook hook,
                                  void* ctx);

/** @brief 注册注入时间源（DC 本地时间与 SM 看门狗共用；NULL = 回内部计数）。 */
void XEtherCATSlave_setTimeFn(XEtherCATSlave* slave, XEtherCATSlaveTimeFn fn, void* ctx);

/** @brief 注册 SYNC0/SYNC1 脉冲回调（NULL = 注销）。 */
void XEtherCATSlave_setSyncHook(XEtherCATSlave* slave, XEtherCATSlaveSyncHook hook,
                                void* ctx);

/** @brief 注册 EMCY 受理回调（NULL = 注销）。 */
void XEtherCATSlave_setEmcyHook(XEtherCATSlave* slave, XEtherCATSlaveEmcyHook hook,
                                void* ctx);

/**
 * @brief 应用更新输入过程数据（SM3 窗口 + OD 0x6000 输入变量）。
 * @param data 输入数据（按 SM3 窗口字节序；len 超窗口拒绝）。
 * @param len 字节数。
 * @return 成功 true；SM3 未配置/len 超窗口/参数非法 false。
 * @note  字节 0 同时映射进 OD 0x6000:01（8 位对象）；其余字节是 PDO 填充，
 *        只落 SM3 缓冲。内置缺省字典里 0x6000 与 SM3 缓冲同源，映射是幂等写。
 */
bool XEtherCATSlave_setInputs(XEtherCATSlave* slave, const uint8_t* data, uint32_t len);

/** @brief 当前 SYNC0 惰性脉冲计数（未激活/周期 0/时间未到起始 = 0）。 */
uint32_t XEtherCATSlave_sync0Count(const XEtherCATSlave* slave);

/** @brief 当前 SYNC1 惰性脉冲计数（周期 0 时跟随 SYNC0 周期，真机口径）。 */
uint32_t XEtherCATSlave_sync1Count(const XEtherCATSlave* slave);

/**
 * @brief 压入一条 Emergency（容量 8，队满丢最旧并计数）。
 * @param code 错误码（u16）。
 * @param reg 错误寄存器（u8）。
 * @param data 厂商数据；len 为 0 时可 NULL。
 * @param len 厂商数据字节数（≤ XETHERCAT_SLAVE_EMCY_DATA_MAX）。
 * @return 受理 true；参数非法/队列不可用 false。
 */
bool XEtherCATSlave_raiseEmergency(XEtherCATSlave* slave, uint16_t code, uint8_t reg,
                                   const uint8_t* data, uint8_t len);

/** @brief 队满丢最旧的累计条数。 */
uint32_t XEtherCATSlave_emcyDropped(const XEtherCATSlave* slave);

/** @brief 已写进 SM1 的 EMCY 累计条数。 */
uint32_t XEtherCATSlave_emcySent(const XEtherCATSlave* slave);

/**
 * @brief 取最近一次输出过程数据快照（LRW 写 SM2 后由 run 更新）。
 * @param out 输出缓冲；NULL = 只查长度。
 * @param cap 缓冲容量。
 * @return 快照字节数（0 = 还没见过输出过程数据）。
 */
uint16_t XEtherCATSlave_processData(const XEtherCATSlave* slave, uint8_t* out,
                                    uint32_t cap);

/** @brief 外部后端上报“见过一帧过程数据”（内置软件 ESC 自动维护）。 */
void XEtherCATSlave_notifyProcessData(XEtherCATSlave* slave);

/** @brief 当前 AL 状态（XEtherCATState）；slave 为空返回 INIT。 */
XEtherCATState XEtherCATSlave_state(const XEtherCATSlave* slave);

/** @brief 当前 AL 状态码（0x0134）。 */
uint16_t XEtherCATSlave_stateCode(const XEtherCATSlave* slave);

/** @brief SM1 最近一帧应答的邮箱长度字段（不含 6 字节邮箱头；无应答为 0）。 */
uint16_t XEtherCATSlave_mailboxLength(const XEtherCATSlave* slave);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_SLAVE_H */
