/**
 * @file       XEtherCATMaster.h
 * @brief      EtherCAT 主站：扫描/配置/CoE SDO/周期过程数据。
 * @details    [事件驱动] 主站是 XObject。启动后状态机由三类事件推进：
 *               1) XEtherCATPort 的收帧回调（事件循环线程）；
 *               2) 事务超时/重试/状态轮询定时器（XObject_startTimer）；
 *               3) 周期过程数据定时器（XObject_startTimer，按 cycleMs）。
 *             协议层没有任何阻塞等待、没有独立线程。
 *
 *             [配置顺序] 广播回 INIT → 自增地址扫描 → 两轮配置：
 *               第一轮（逐台）：读 ESC 信息 → 写站地址 → 把 EEPROM 访问权
 *               拿回主站（0x0500 写 2 再写 0）→ 读 SII 身份/邮箱（0x08~0x1C）
 *               并按身份选配 + 校验 → 写 SM0/SM1 → 还 EEPROM 给 PDI
 *               （0x0500 写 1）→ PREOP → 配置态 SDO 读回 PDO 分配/映射
 *               （0x1C00/0x1C12/0x1C13/映射对象）并与选中的配置核对；
 *               DC 轮（仅当有从站 0x0008 bit2 置位且 setDcEnabled 为 true）：
 *               广播清零 → BWR 0x0900 锁存接收时间（含处理单元处的原始本地时间）
 *               → 取主站参考时间 M → 逐台读 0x0900/0x0918（t1 = 锁存的原始本地
 *               时间，不含偏移）、写系统时间偏移 0x0920 = M - t1（真机口径：
 *               0x0920 存的就是偏移）、读端口 1 时间并按线式拓扑写传播延时
 *               0x0928（第一台为参考时钟）；
 *               第一轮全部结束后统一计算过程数据布局；
 *               第二轮（逐台）：SM2 → SM3 → FMMU0/1 → SAFEOP → 若配置声明了
 *               DC 同步（m_dcAssignActivate != 0）则按 ecx_dcsync0/01 激活
 *               SYNC0/SYNC1（写 0x0980/0x0981/0x0990/0x09A0/0x09A4）；
 *               全部 SAFEOP 后先发一拍过程数据（LRW，WKC 必须等于期望值），
 *               再逐台请求 OP（等待期间每轮状态轮询后持续补发过程数据）；
 *               全部 OP 后才开始周期运行。
 *             任何一步失败/超时都会进入 Error 并发出 errorOccurred。
 *
 *             [DC 的模型约定] 传播延时按施工单订正的线式公式计算：
 *               dt3 = R(p) - A(p)（p 为上一台支持 DC 的从站）、dt1 = R(i) - A(i)
 *               （每台都算，含线末台）、按符号取正后 pdelay(i) =
 *               (dt3 - dt1) / 2 + pdelay(p)。第一台支持 DC 的从站是参考时钟，
 *               不写 0x0928。该值是模型内「处理单元到处理单元」的精确值：
 *               线末台 2 号得 1040，SOEM 末台口径/手册 tBC 会得 1060——这是
 *               施工单订正 1 的有意偏离，不是对齐手册 §9.1.2.2。
 *               虚拟从站侧：0x0918 读回 0x0900 锁存帧的原始本地时间（不含
 *               偏移；真机口径），0x0920 直接存系统时间偏移；0x0910 写在真机
 *               是时间控制环输入，模型冻结时间不模拟瞬态，按「控制环已收敛」
 *               的稳态抽象把系统时间设为写入值（见 XEtherCATVirtualSlave.h）。
 *
 *             [SYNC / AssignActivate] 0x0980 写 AssignActivate 低字节、0x0981
 *             写高字节；SYNC0/SYNC1 是否生成看 AssignActivate 的 bit9/bit10
 *             （0x0200/0x0400）。AssignActivate 位的含义是检索摘要级证据
 *             （ETG.2000 原文只对会员开放），本实现按「高字节直接写 0x0981」
 *             的约定使用。CycleTimeSync0 为 0 时 SYNC0 周期取主站周期
 *             （cycleMs × 1000000）：这是 SOEM 调用方的缺省规则，ETG.2000
 *             原文未取到，评审员核对 ETG.1020/ETG.2000 后可订正。
 *             手工配置把 AssignActivate 留 0 即不自动开同步；由厂家 ESI 自动
 *             生成的配置按 ESI 的 Dc/OpMode 写入（如 ZS-DIO 的 #x300）。
 *
 *             [运行期 DC 时间分发] 进入 OP 后每个周期帧带过程数据 LRW 与 FRMW
 *             （照 SOEM ecx_send_processdata_group，ec_main.c 2664~2670 行）：第 1 个是
 *             过程数据 LRW，第 2 个是 FRMW（ADP = 参考时钟从站站地址、ADO = 0x0910、
 *             8 字节，初始数据取上一周期读到的参考时间）。参考从站把自己的
 *             0x0910 读进数据报，其余支持 DC 的从站把数据报值写进自己的同一 ADO
 *             （ecx_FRMW 的「following slaves write same ADO」语义；模型在写 0x0910
 *             时按「本地时间 = 写入值」的稳态抽象处理，见 XEtherCATVirtualSlave.h）。
 *             FRMW 的期望 WKC = 参与 FRMW 的 DC 从站数（被寻址读 +1、其余写 +1），
 *             实际值不符只记 m_dcWkcErrors，不影响过程数据、不单独进 Error；
 *             周期超时/重发/连续失败仍对整帧生效。
 *
 *             [运行期 AL 状态监视] 周期帧最后再挂一个 FPRD 0x0130 起 6 字节的
 *             状态读，目标从站按帧轮转（每帧一台，期望 WKC = 1）。WKC 不为 1 时
 *             该台状态记为未知（状态 0、状态码 0）并计 m_pollErrors，不单独进
 *             Error；读到变化就发 slaveStateChanged（slaveState 查询取当前值）。
 *             OP 运行中某台离开 OP 时先只通知；周期 WKC 连续失败达到
 *             XETHERCAT_CYCLE_ERROR_LIMIT 时错误文本优先报「从站 N 离开 OP
 *             （状态/状态码）」。setAutoRecover 打开时改为自动走一次 recover
 *             （不进 Error），失败按连续 3 次上限与同从站窗口退避收口。
 *
 *             [过程数据] 所有从站的输出按扫描顺序连续放在输出镜像，
 *             输入连续放在输入镜像；一个 LRW 数据报覆盖
 *             `输出总字节 + 输入总字节`，WKC 期望值按每站读/写方向累加。
 *
 *             [SDO] 照 SOEM ecx_SDOread/ecx_SDOwrite：≤4 字节走 expedited；
 *             更大的走普通/分段传输（下载发起 0x21 带首段、段请求按 SM0 长度
 *             分片；上传发起响应里已带首段、段响应按 SM1 实际读回长度解析）。
 *             段请求/响应校验翻转位（不符中止 0x05030000），命令字不认识/
 *             索引不符/累计字节超过声明总长中止 0x05040001；中止码经
 *             XEtherCATSdoResult.m_abortCode 带回调用方。SDO 请求在 OP 后按
 *             队列异步执行，执行期间周期帧暂停（完成即恢复）。启动期 PDO
 *             核对也走同一个队列（配置态请求）：不受「必须 OP」限制，但完成
 *             时不发 sdoCompleted、不覆盖公开结果、不计入统计。
 */
#ifndef XETHERCAT_MASTER_H
#define XETHERCAT_MASTER_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATTypes.h"
#include "XEtherCATDiag.h"
#include "XEtherCATPort.h"
#include "XObject.h"
#include "XTimer.h"
#include "XCircularQueue.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_MASTER_ON

/** @brief SDO 队列容量。 */
#ifndef XETHERCAT_SDO_QUEUE_CAP
#define XETHERCAT_SDO_QUEUE_CAP 8u
#endif

/** @brief 异步寄存器读写队列容量。 */
#ifndef XETHERCAT_REG_QUEUE_CAP
#define XETHERCAT_REG_QUEUE_CAP 4u
#endif

/** @brief 配置事务默认超时（毫秒）。 */
#ifndef XETHERCAT_CONFIG_TIMEOUT_MS
#define XETHERCAT_CONFIG_TIMEOUT_MS 100u
#endif

/** @brief 周期事务超时下限（毫秒）。 */
#ifndef XETHERCAT_CYCLE_TIMEOUT_MIN_MS
#define XETHERCAT_CYCLE_TIMEOUT_MIN_MS 5u
#endif

/** @brief 周期连续失败达到该次数后进入 Error。 */
#ifndef XETHERCAT_CYCLE_ERROR_LIMIT
#define XETHERCAT_CYCLE_ERROR_LIMIT 3u
#endif

/** @brief AL 状态轮询间隔（毫秒）。 */
#ifndef XETHERCAT_STATE_POLL_MS
#define XETHERCAT_STATE_POLL_MS 5u
#endif

/** @brief AL 状态切换总超时（毫秒）。 */
#ifndef XETHERCAT_STATE_TIMEOUT_MS
#define XETHERCAT_STATE_TIMEOUT_MS 1000u
#endif

/** @brief 自动恢复：同一从站窗口内被自动恢复的最大次数（超过即停止自动恢复）。 */
#ifndef XETHERCAT_AUTO_RECOVER_SLAVE_LIMIT
#define XETHERCAT_AUTO_RECOVER_SLAVE_LIMIT 3u
#endif

/** @brief 自动恢复：同一从站的计数窗口（毫秒）。 */
#ifndef XETHERCAT_AUTO_RECOVER_WINDOW_MS
#define XETHERCAT_AUTO_RECOVER_WINDOW_MS 3000u
#endif

/** @brief 自动恢复：连续失败达到该次数后进 Error。 */
#ifndef XETHERCAT_AUTO_RECOVER_FAIL_LIMIT
#define XETHERCAT_AUTO_RECOVER_FAIL_LIMIT 3u
#endif

/** @brief 自动恢复失败后重试前的延时（毫秒）。 */
#ifndef XETHERCAT_RECOVER_RETRY_DELAY_MS
#define XETHERCAT_RECOVER_RETRY_DELAY_MS 10u
#endif

/** @brief 恢复：预发过程数据 WKC 不符时回退重读状态的最大轮数。 */
#ifndef XETHERCAT_RECOVER_PREROLL_ROUNDS
#define XETHERCAT_RECOVER_PREROLL_ROUNDS 3u
#endif

XCLASS_DEFINE_BEGING(XEtherCATMaster)
XCLASS_DEFINE_EXTEND_END(XEtherCATMaster, XObject)

/** @brief 启动期 PDO 核对序列的临时状态（实现私有）。 */
typedef struct XEtherCATMasterPdoCheck {
    uint16_t m_slave;            /**< 被核对的从站下标。 */
    uint16_t m_step;             /**< 当前步骤（内部常量）。 */
    uint16_t m_nsm;              /**< 0x1C00:0 读回的 SM 个数（≤4）。 */
    uint16_t m_sm2Type;          /**< SM2 通信类型。 */
    uint16_t m_sm3Type;          /**< SM3 通信类型。 */
    uint16_t m_pdoIndex;         /**< 当前正在读映射的 PDO 索引。 */
    uint16_t m_assignPos;        /**< 当前方向的分配子索引游标（1 起）。 */
    uint16_t m_assignCount;      /**< 当前方向的 PDO 个数（≤4）。 */
    uint16_t m_entryCount;       /**< 当前 PDO 的条目数（≤16）。 */
    uint16_t m_entryPos;         /**< 当前 PDO 的条目游标（1 起）。 */
    uint16_t m_reqIndex;         /**< 最近一次配置态 SDO 的对象索引（报错用）。 */
    uint8_t  m_reqSub;           /**< 最近一次配置态 SDO 的子索引（报错用）。 */
    uint8_t  m_dir;              /**< 0 = 输出（0x1C12），1 = 输入（0x1C13）。 */
    uint8_t  m_rxCount;          /**< 读回的输出 PDO 个数（0x1C12:0，≤4）。 */
    uint8_t  m_txCount;          /**< 读回的输入 PDO 个数（0x1C13:0，≤4）。 */
    uint8_t  m_rxIndexCount;     /**< 读回的输出 PDO 索引条数（非 0 分配，≤4）。 */
    uint8_t  m_txIndexCount;     /**< 读回的输入 PDO 索引条数（非 0 分配，≤4）。 */
    uint16_t m_rxEntryCount;     /**< 读回的输出映射条目数（≤16）。 */
    uint16_t m_txEntryCount;     /**< 读回的输入映射条目数（≤16）。 */
    uint16_t m_rxBits;           /**< 读回的输出位数。 */
    uint16_t m_txBits;           /**< 读回的输入位数。 */
    uint16_t m_rxIndices[4];     /**< 读回的输出 PDO 索引。 */
    uint16_t m_txIndices[4];     /**< 读回的输入 PDO 索引。 */
    uint32_t m_rxEntries[16];    /**< 读回的输出映射值。 */
    uint32_t m_txEntries[16];    /**< 读回的输入映射值。 */
} XEtherCATMasterPdoCheck;

/**
 * @brief EtherCAT 主站对象。
 * @details 成员禁止直接访问，一律经 XEtherCATMaster_* API。
 */
typedef struct XEtherCATMaster {
    XObject m_class;                    /**< 基类。 */
    XEtherCATPort* m_port;                  /**< 借用的网络端口；不拥有。 */
    XEtherCATMasterState m_state;           /**< 对外状态。 */
    int m_phase;                        /**< 内部配置阶段。 */
    uint32_t m_cycleMs;                 /**< 周期（毫秒）。 */
    uint32_t m_cycleTimeoutMs;          /**< 周期事务超时。 */
    uint8_t m_slaveCount;               /**< 已发现从站数。 */
    uint8_t m_scanIndex;                /**< 扫描位置。 */
    uint8_t m_cfgSlave;                 /**< 正在配置的从站下标。 */
    uint8_t m_txOutstanding;            /**< 1 = 有事务在途。 */
    uint8_t m_txRetries;                /**< 当前事务已重发次数。 */
    uint8_t m_txCommand;                /**< 当前数据报命令。 */
    uint8_t m_txIndex;                  /**< 当前数据报索引。 */
    uint8_t m_txKind;                   /**< 内部事务类别。 */
    uint8_t m_txDesiredState;           /**< 状态轮询目标。 */
    uint8_t m_pollRetries;              /**< 状态轮询次数。 */
    uint8_t m_consecutiveErrors;        /**< 周期连续失败数。 */
    uint8_t m_autoRecover;              /**< 1 = 周期连续失败时自动走一次 recover（缺省 0）。 */
    uint8_t m_recoverActive;            /**< 1 = recover 状态机推进中。 */
    uint8_t m_recoverAuto;              /**< 1 = 本次 recover 由自动恢复发起。 */
    uint8_t m_recoverPhase;             /**< recover 子阶段（内部常量）。 */
    uint8_t m_recoverSlave;             /**< 正在重配的从站下标。 */
    uint8_t m_recoverPollIndex;         /**< 恢复前状态轮读下标。 */
    uint8_t m_recoverPrerollRounds;     /**< 恢复预发帧 WKC 不符的回退轮数。 */
    uint8_t m_recoverStrikes;           /**< 连续自动恢复失败次数。 */
    uint8_t m_recoverWaitState;         /**< recover 等待的 AL 状态目标。 */
    uint8_t m_recoverAck;               /**< 1 = 刚发的帧是 ACK 错误位（下一帧回到轮询）。 */
    uint8_t m_statePollSlave;           /**< 当前周期帧轮转到的从站下标。 */
    uint8_t m_reservedStatePoll[3];     /**< 对齐。 */
    uint8_t m_recoverNeed[XETHERCAT_MAX_SLAVES];  /**< 1 = 该从站需要重配。 */
    uint8_t m_recoverPollKnown[XETHERCAT_MAX_SLAVES]; /**< 1 = 轮读结果有效。 */
    uint8_t m_autoRecoverCount[XETHERCAT_MAX_SLAVES]; /**< 窗口内自动恢复该台的次数。 */
    uint8_t m_errorCountersValid[XETHERCAT_MAX_SLAVES]; /**< 1 = 该台错误计数器快照有效。 */
    uint8_t m_reservedRecover[3];       /**< 对齐。 */
    uint16_t m_recoverPollStatus[XETHERCAT_MAX_SLAVES]; /**< 轮读原始 AL 状态。 */
    uint16_t m_recoverPollCode[XETHERCAT_MAX_SLAVES];   /**< 轮读 AL 状态码。 */
    uint16_t m_regActive;               /**< 1 = 正在执行寄存器读写请求。 */
    uint16_t m_regSlave;                /**< 当前寄存器请求的从站下标。 */
    uint16_t m_regAdo;                  /**< 当前寄存器请求的偏移。 */
    uint16_t m_regLen;                  /**< 当前寄存器请求的长度。 */
    uint8_t m_regIsWrite;               /**< 1 = 当前寄存器请求是写。 */
    uint8_t m_regErrorCounters;         /**< 1 = 当前请求是错误计数器便捷读。 */
    uint16_t m_txAdp;                   /**< 当前事务 ADP。 */
    uint16_t m_txAdo;                   /**< 当前事务 ADO。 */
    uint16_t m_txLen;                   /**< 当前事务数据长度。 */
    uint16_t m_outputTotal;             /**< 输出镜像总字节。 */
    uint16_t m_inputTotal;              /**< 输入镜像总字节。 */
    uint16_t m_lastWkc;                 /**< 最近周期 WKC。 */
    uint16_t m_expectedWkc;             /**< 周期期望 WKC。 */
    uint32_t m_statePollIndex;          /**< 周期帧轮转 AL 状态的下一个从站下标。 */
    uint32_t m_recoverDeadlineMs;       /**< recover 等待状态的截止时刻。 */
    uint32_t m_autoRecoverMs[XETHERCAT_MAX_SLAVES]; /**< 最近一次自动恢复该台的时刻（毫秒）。 */
    uint32_t m_watchdogSmMs;            /**< SM（过程数据）看门狗配置（0 = 不启用）。 */
    uint32_t m_watchdogPdiMs;           /**< PDI 看门狗配置（0 = 不写）。 */
    uint8_t m_wdConfigured;             /**< 1 = setWatchdogMs 调用过（显式关闭时要写 0）。 */
    uint8_t m_regQueueReady;            /**< 1 = XCircularQueue 初始化成功（OOM 时拒绝入队）。 */
    uint8_t m_reservedWd[2];            /**< 对齐。 */
    uint64_t m_recoverRefLatchedNs;     /**< recover：参考时钟从站 0x0918 锁存值。 */
    uint64_t m_recoverRefOffsetNs;      /**< recover：参考时钟从站 0x0920 系统时间偏移。 */
    uint64_t m_recoverSelfLatchedNs;    /**< recover：本台 0x0918 锁存值。 */
    uint32_t m_regReqId;                /**< 当前寄存器请求号。 */
    uint32_t m_regTimeoutMs;            /**< 当前寄存器请求超时。 */
    uint32_t m_regSerial;               /**< 寄存器完成序号。 */
    XEtherCATRegResult m_lastReg;       /**< 最近一次寄存器完成结果。 */
    XEtherCATErrorCounters m_lastErrorCounters[XETHERCAT_MAX_SLAVES]; /**< 每台最近错误计数器。 */
    XCircularQueue m_regQueue;          /**< 寄存器请求队列（框架件 XCircularQueue，值语义 FIFO）。 */
    uint8_t m_layoutReady;              /**< 1 = 第一轮汇合后布局已计算。 */
    uint8_t m_reservedLayout[3];        /**< 对齐。 */
    uint32_t m_txReqId;                 /**< 当前 SDO 请求号。 */
    uint32_t m_txIndexCounter;          /**< 数据报索引自增。 */
    uint32_t m_sdoCounter;              /**< 邮箱 4 位计数器。 */
    uint32_t m_pollDeadlineMs;          /**< 状态轮询总截止。 */
    uint64_t m_cycleSerial;             /**< 成功周期序号。 */
    uint64_t m_sdoSerial;               /**< SDO 完成序号。 */
    XEtherCATSlaveInfo m_slaves[XETHERCAT_MAX_SLAVES];       /**< 从站信息。 */
    XEtherCATSlaveSetup m_setups[XETHERCAT_MAX_SLAVES];      /**< 从站静态配置。 */
    int m_setupCount;                   /**< 配置条数。 */
    uint8_t m_outputImage[XETHERCAT_MAX_IMAGE_BYTES];    /**< 输出镜像。 */
    uint8_t m_inputImage[XETHERCAT_MAX_IMAGE_BYTES];     /**< 输入镜像。 */
    uint8_t m_txData[XETHERCAT_MAX_MAILBOX];             /**< 当前事务写数据副本。 */
    uint8_t m_cfgData[XETHERCAT_MAX_SDO_BYTES];         /**< 配置/SDO 读回数据。 */
    XEtherCATMasterStats m_stats;           /**< 统计。 */
    XEtherCATError m_lastError;             /**< 最近错误码。 */
    char m_lastErrorText[128];          /**< 最近错误文本。 */
    XEtherCATSdoResult m_lastSdo;           /**< 最近 SDO 结果。 */
    XTimerId m_txTimer;                 /**< 事务超时/延迟定时器。 */
    XTimerId m_cycleTimer;              /**< 周期定时器。 */
    int m_timerMode;                    /**< 0=无 1=事务超时 2=延迟 3=周期。 */
    uint16_t m_sdoActive;               /**< 1 = 正在执行 SDO。 */
    uint16_t m_sdoPhase;                /**< SDO 子阶段。 */
    uint16_t m_sdoTotal;                /**< 分段传输总字节。 */
    uint16_t m_sdoOffset;               /**< 分段传输当前偏移。 */
    uint16_t m_sdoToggle;               /**< 分段 toggle 位（0/0x10）。 */
    uint16_t m_sdoSegmented;            /**< 1 = 需要/已进入分段传输。 */
    uint16_t m_sdoStarted;              /**< 1 = 启动请求已完成，后续为分段。 */
    uint16_t m_sdoLastBytes;            /**< 最近一段有效字节数（含发起帧携带的首段）。 */
    uint16_t m_sdoRxLen;                /**< 最近一次 SM1 读回的实际字节数。 */
    uint16_t m_sdoQueueHead;            /**< 队列头。 */
    uint16_t m_sdoQueueTail;            /**< 队列尾。 */
    uint16_t m_sdoQueueCount;           /**< 队列条数。 */
    uint16_t m_sdoTimeoutMs;            /**< 当前 SDO 超时。 */
    uint32_t m_sdoDeadlineMs;           /**< 当前 SDO 截止。 */
    struct XEtherCATMasterSdoReq* m_sdoQueue; /**< SDO 队列（实现私有）。 */
    /* ---- SII/EEPROM 读取 ---- */
    uint16_t m_siiActive;               /**< 1 = 正在读 SII。 */
    uint16_t m_siiPhase;                /**< SII 子阶段。 */
    uint16_t m_siiSlave;                /**< 目标从站下标。 */
    uint16_t m_siiWordAddress;          /**< 当前字地址。 */
    uint16_t m_siiWordCount;            /**< 请求总字数。 */
    uint16_t m_siiWordsDone;            /**< 已读字数。 */
    uint16_t m_siiReadWords;            /**< 本次 EEPROM 读回字数（2/4）。 */
    uint32_t m_siiReqId;                /**< 当前请求号。 */
    uint32_t m_siiTimeoutMs;            /**< 当前超时。 */
    uint32_t m_siiDeadlineMs;           /**< 当前截止。 */
    uint32_t m_siiSerial;               /**< SII 完成序号。 */
    uint16_t m_siiRetries;              /**< NACK 重试次数。 */
    uint16_t m_siiConfigMode;           /**< 1 = 启动期身份读取（完成后推进配置阶段）。 */
    XEtherCATSiiResult m_lastSii;       /**< 最近 SII 结果。 */
    uint32_t m_emcySerial;              /**< 收到的 Emergency 序号（1 起）。 */
    XEtherCATEmcyInfo m_lastEmcy;       /**< 最近收到的从站 Emergency。 */
    /* ---- 启动期配置态 SDO / PDO 核对 ---- */
    uint8_t  m_sdoConfig;               /**< 1 = 当前在途 SDO 是启动期配置态请求。 */
    uint8_t  m_sdoSavedValid;           /**< 1 = m_sdoSaved 有效（配置态期间暂存公开结果）。 */
    uint16_t m_cfgSdoLen;               /**< 配置态 SDO 最近读回的字节数。 */
    XEtherCATSdoResult m_sdoSaved;      /**< 配置态 SDO 开始前的公开结果快照。 */
    uint8_t  m_cfgSdoData[XETHERCAT_MAX_SDO_BYTES]; /**< 配置态 SDO 读回数据。 */
    XEtherCATMasterPdoCheck m_pdoCheck; /**< PDO 核对序列状态。 */
    XEtherCATPdoInfo m_pdoInfos[XETHERCAT_MAX_SLAVES]; /**< 每台从站的 PDO 核对结果。 */
    /* ---- 分布式时钟（DC）：传播延时 / 系统时间偏移 / SYNC 激活 ---- */
    XEtherCATDcClockFn m_dcClockFn;     /**< 主站时间源；NULL = 缺省系统时钟。 */
    void* m_dcClockUser;                /**< 时间源上下文。 */
    uint64_t m_dcMasterTimeNs;          /**< 本次 DC 轮取的主站参考时间 M。 */
    uint64_t m_dcSysTimeNs;             /**< 逐台读回的本地 DC 时间 t1（0x0918）。 */
    uint64_t m_dcSyncT1Ns;              /**< SYNC 激活读回的本地时间 t1（0x0910）。 */
    uint64_t m_dcSyncStartNs;           /**< 算出的 SYNC0 起始时间。 */
    uint32_t m_dcPortA[XETHERCAT_MAX_SLAVES]; /**< 每台锁存的端口 0 接收时间 A。 */
    uint32_t m_dcPortB[XETHERCAT_MAX_SLAVES]; /**< 每台锁存的端口 1 接收时间 R。 */
    uint16_t m_dcStep;                  /**< DC 轮子步骤。 */
    uint16_t m_dcRefSlave;              /**< 参考时钟从站下标（0xFFFF = 尚未确定）。 */
    uint16_t m_dcSyncSlave;             /**< 正在做 SYNC 激活的从站下标。 */
    uint16_t m_dcSyncStep;              /**< SYNC 激活子步骤。 */
    uint32_t m_dcSyncCycleNs;           /**< 本次 SYNC0 周期（CycleTimeSync0 或主站周期）。 */
    uint8_t m_dcEnabled;                /**< 1 = 启动时配置 DC（缺省 true）。 */
    uint8_t m_dcRoundActive;            /**< 1 = 正在跑 DC 轮。 */
    uint8_t m_dcSlaveHasDc;             /**< 1 = 至少一台从站支持 DC。 */
    uint8_t m_dcSyncActive;             /**< 1 = 正在跑 SYNC 激活。 */
    /* ---- 运行期 DC 时间分发（周期帧第 2 个数据报 FRMW） ---- */
    uint64_t m_dcTimeNs;                /**< 最近成功周期读到的参考时钟时间（0x0910）。 */
    int64_t m_dcOffsetNs;               /**< 参考时钟时间 − 收帧时主站时钟源读数。 */
    uint16_t m_dcExpectedWkc;           /**< FRMW 期望 WKC（参与 FRMW 的 DC 从站数）。 */
    uint8_t m_dcTimeValid;              /**< 1 = m_dcTimeNs/m_dcOffsetNs 有效。 */
    uint8_t m_cycleDgCount;             /**< 当前周期帧数据报数（1 = LRW，2 = +FRMW，3 = +AL 状态轮转读）。 */
    uint8_t m_cycleCmd[3];              /**< 周期帧各数据报命令（对回用）。 */
    uint8_t m_cycleIndex[3];            /**< 周期帧各数据报索引（对回用）。 */
} XEtherCATMaster;

/* ==================== 构造/析构 ==================== */

/** @brief 初始化 XEtherCATMaster 类的虚函数表（单例）。 @return 虚表；不可释放。 */
XVtable* XEtherCATMaster_class_init(void);

/**
 * @brief 栈上初始化主站。
 * @param master 主站对象；不能为 NULL。
 * @param port 网络端口（借用，生命周期须覆盖主站）；不能为 NULL。
 * @return 无。
 */
void XEtherCATMaster_init(XEtherCATMaster* master, XEtherCATPort* port);

/**
 * @brief 堆上创建主站（端口借用，不拥有）。
 * @param port 网络端口；不能为 NULL。
 * @return 主站；失败 NULL。
 */
XEtherCATMaster* XEtherCATMaster_create(XEtherCATPort* port);

/* 释放：不设公开 _deinit（仓库约定）——堆 XClassDelete / 栈 XClassDeinit，
 * 析构虚槽自动停止并释放内部队列。 */

/* ==================== 配置 ==================== */

/**
 * @brief 设置从站静态配置表（启动前调用；内容按值拷贝）。
 * @param master 主站。
 * @param setups 配置数组。
 * @param count 条数（≤ XETHERCAT_MAX_SLAVES）。
 * @return 成功 true。
 * @note  多从站语义：count == 1 表示所有从站共用这一份（stationAddress 应为
 *        0，按扫描位置分配 1..N）；count > 1 时按每台的 SII 身份（vendor/
 *        product/revision，只比配置里非 0 的项）选第一条吻合的，多台从站可以
 *        共用同一份配置。每台从站解析出的站地址（配置固定值或位置 + 1）必须
 *        互不相同，冲突时 Error_Config，且在写站地址之前拒绝。
 */
bool XEtherCATMaster_setSlaveSetups(XEtherCATMaster* master, const XEtherCATSlaveSetup* setups,
                                int count);

/**
 * @brief 设置主站 DC 时间源（启动前调用；NULL = 缺省系统时钟）。
 * @param master 主站。
 * @param fn 时间源（返回纳秒，EtherCAT 纪元 2000-01-01）；NULL = 缺省实现
 *        (XDateTime_currentMSecsSinceEpoch() - 946684800000) × 1000000。
 * @param user 上下文。
 * @note  缺省实现与 SOEM ec_dc.c 269~271 行同口径；测试注入假时钟让 DC 轮
 *        不依赖真实时钟。
 */
void XEtherCATMaster_setDcClock(XEtherCATMaster* master, XEtherCATDcClockFn fn, void* user);

/**
 * @brief 开关启动时的分布式时钟配置（缺省 true）。
 * @param master 主站。
 * @param enabled true = 启动时测传播延时/写系统时间偏移/按 ESI 激活 SYNC。
 * @return 已受理 true；主站已启动（状态不是 Idle/Stopped）时 false。
 * @note  关闭后既不做 DC 轮也不做 SYNC 激活；从站是否支持 DC 仍按 0x0008
 *        bit2 记录进 XEtherCATSlaveInfo.m_hasDc。
 */
bool XEtherCATMaster_setDcEnabled(XEtherCATMaster* master, bool enabled);

/**
 * @brief 启动主站（打开端口并异步扫描/配置）。
 * @param master 主站。
 * @param cycleMs 周期（毫秒，1~1000）。
 * @return 已受理 true；端口打开失败/参数非法 false。
 * @note  返回 true 只代表启动流程开始；进入 OP 由 stateChanged 通知。
 *        扫描结束后会 fail-closed 校验：多台从站解析出同一站地址时直接进入
 *        Error_Config 并发出 errorOccurred，不会带着错位站址继续配置。配置
 *        条数少于从站数不再是错误（按身份选配后多台可共用一份）。
 */
bool XEtherCATMaster_start(XEtherCATMaster* master, uint32_t cycleMs);

/** @brief 停止主站（停定时器、尽力把从站回 INIT、关端口）。 */
void XEtherCATMaster_stop(XEtherCATMaster* master);

/* ==================== 查询 ==================== */

/** @brief 当前状态。 */
XEtherCATMasterState XEtherCATMaster_state(const XEtherCATMaster* master);
/** @brief 是否已进入 OP（周期运行）。 */
bool XEtherCATMaster_isOperational(const XEtherCATMaster* master);
/** @brief 当前是否有一个周期帧在途（链路据此判断写要等几拍）。 */
bool XEtherCATMaster_cycleInFlight(const XEtherCATMaster* master);
/** @brief 已发现从站数。 */
int XEtherCATMaster_slaveCount(const XEtherCATMaster* master);
/** @brief 取某从站信息（拷贝）。 @return 存在 true。 */
bool XEtherCATMaster_slaveInfo(const XEtherCATMaster* master, int index, XEtherCATSlaveInfo* out);

/**
 * @brief 取某从站实际选中的静态配置（按 SII 身份选配后的结果）。
 * @param master 主站。
 * @param index 从站下标（0 基）。
 * @param out 输出（拷贝）；不能为 NULL。
 * @return 从站存在且已有配置 true。
 * @note  多份配置时先用从站下标预置（写站地址阶段用），SII 身份读回后换成
 *        按身份实际选中的那一条；多台从站可以共用同一份配置。若选中的配置
 *        带固定站地址且与实际下发的地址不符，主站在身份校验阶段按
 *        XEtherCATError_Config fail-closed。
 */
bool XEtherCATMaster_slaveSetup(const XEtherCATMaster* master, int index,
                                XEtherCATSlaveSetup* out);

/**
 * @brief 取某从站启动期读回并核对通过的 PDO 分配/映射结果（拷贝）。
 * @param master 主站。
 * @param index 从站下标（0 基）。
 * @param out 输出；不能为 NULL。
 * @return 该从站已完成 PDO 核对 true；未核对/参数非法 false。
 */
bool XEtherCATMaster_slavePdo(const XEtherCATMaster* master, int index,
                              XEtherCATPdoInfo* out);

/**
 * @brief 过程数据布局是否已计算。
 * @details 两轮配置流程：第一轮（逐台到 PREOP）全部完成后才统一计算布局，
 *          第二轮起才分配 FMMU/过程数据长度。此前 outputBytes/inputBytes 恒 0，
 *          不会返回半成品布局。
 */
bool XEtherCATMaster_layoutReady(const XEtherCATMaster* master);
/** @brief 当前周期（毫秒）。 */
uint32_t XEtherCATMaster_cycleMs(const XEtherCATMaster* master);
/** @brief 最近周期 WKC（0 = 尚无成功周期）。 */
uint16_t XEtherCATMaster_lastWkc(const XEtherCATMaster* master);
/** @brief 成功周期计数。 */
uint64_t XEtherCATMaster_cycleCount(const XEtherCATMaster* master);

/**
 * @brief 最近一个成功周期里读到的参考时钟时间。
 * @param master 主站。
 * @param ns 输出（纳秒，EtherCAT 纪元）；不能为 NULL。
 * @return 有参考时钟且至少一个 FRMW 数据报成功 true；无 DC 从站/尚未读到 false。
 * @note  值来自 FRMW 数据报里参考从站 0x0910 的读回；以 FRMW 的 WKC 与期望值
 *        相符为准（过程数据 LRW 的 WKC 失败不影响本值刷新——DC 分发与过程数据
 *        各自独立）。
 */
bool XEtherCATMaster_dcTime(const XEtherCATMaster* master, uint64_t* ns);

/**
 * @brief 主从时钟偏差：参考时钟时间 − 收到该周期帧时主站时钟源的读数。
 * @param master 主站。
 * @param ns 输出（纳秒，有符号，可正可负）；不能为 NULL。
 * @return 与 XEtherCATMaster_dcTime 相同的可用条件 true。
 * @note  读数在收帧回调里取，包含一帧往返的传输/处理抖动（不是严格的单向延时）；
 *        本值用于现场粗查时钟是否收敛，不能当作精确的传播延时。
 */
bool XEtherCATMaster_dcOffset(const XEtherCATMaster* master, int64_t* ns);

/**
 * @brief 参考时钟从站下标（0 基，按扫描顺序）。
 * @param master 主站。
 * @return 参考从站下标；没有支持 DC 的从站/DC 被关闭返回 -1。
 */
int XEtherCATMaster_dcRefSlave(const XEtherCATMaster* master);

/** @brief 统计快照（借用）。 */
const XEtherCATMasterStats* XEtherCATMaster_stats(const XEtherCATMaster* master);
/** @brief 最近错误码。 */
XEtherCATError XEtherCATMaster_lastError(const XEtherCATMaster* master);
/** @brief 最近错误文本（借用）。 */
const char* XEtherCATMaster_lastErrorText(const XEtherCATMaster* master);

/* ==================== 过程数据镜像 ==================== */

/** @brief 输出镜像总字节。 */
uint32_t XEtherCATMaster_outputBytes(const XEtherCATMaster* master);
/** @brief 输入镜像总字节。 */
uint32_t XEtherCATMaster_inputBytes(const XEtherCATMaster* master);

/**
 * @brief 取输出镜像（可写；下一个周期写入从站）。
 * @param master 主站。
 * @param outLen 输出总字节；可为 NULL。
 * @return 镜像指针；未配置返回 NULL。
 */
uint8_t* XEtherCATMaster_outputImage(XEtherCATMaster* master, uint32_t* outLen);

/**
 * @brief 取最近一次周期的输入镜像（只读）。
 * @param master 主站。
 * @param outLen 输入总字节；可为 NULL。
 * @return 镜像指针；未配置返回 NULL。
 */
const uint8_t* XEtherCATMaster_inputImage(const XEtherCATMaster* master, uint32_t* outLen);

/**
 * @brief 写输出镜像的一段（不阻塞；下一周期生效）。
 * @return 成功 true；未进入 OP/越界 false。
 */
bool XEtherCATMaster_writeOutputs(XEtherCATMaster* master, uint32_t offset,
                              const uint8_t* data, uint32_t len);

/** @brief 读最近一次输入镜像的一段。 @return 实际拷贝字节数。 */
uint32_t XEtherCATMaster_readInputs(const XEtherCATMaster* master, uint32_t offset,
                                uint8_t* buf, uint32_t cap);

/* ==================== CoE SDO（异步） ==================== */

/**
 * @brief 异步 SDO 读（expedited ≤4 字节或分段上传；结果最多 256 字节）。
 * @param master 主站。
 * @param reqId 调用方请求号（完成事件原样带回）。
 * @param index 对象索引。
 * @param subIndex 子索引。
 * @param timeoutMs 超时（毫秒；0 = 200）。
 * @return 已入队 true；未进入 OP/队列满 false。
 * @note  默认目标为从站 0；多从站用 XEtherCATMaster_sdoReadSlave。
 */
bool XEtherCATMaster_sdoRead(XEtherCATMaster* master, uint32_t reqId, uint16_t index,
                         uint8_t subIndex, uint32_t timeoutMs);

/**
 * @brief 异步 SDO 写（expedited 1~4 字节或分段下载；最多 256 字节）。
 * @param master 主站。
 * @param reqId 请求号。
 * @param index 对象索引。
 * @param subIndex 子索引。
 * @param data 数据（调用期间借用，内部拷贝）。
 * @param len 字节数（1~XETHERCAT_MAX_SDO_BYTES）。
 * @param timeoutMs 超时（毫秒；0 = 200）。
 * @return 已入队 true。
 */
bool XEtherCATMaster_sdoWrite(XEtherCATMaster* master, uint32_t reqId, uint16_t index,
                          uint8_t subIndex, const uint8_t* data, uint32_t len,
                          uint32_t timeoutMs);

/**
 * @brief 异步 SDO 读（指定从站下标）。
 * @param slaveIndex 从站下标（0 基，按扫描顺序）。
 */
bool XEtherCATMaster_sdoReadSlave(XEtherCATMaster* master, int slaveIndex, uint32_t reqId,
                              uint16_t index, uint8_t subIndex, uint32_t timeoutMs);

/**
 * @brief 异步 SDO 写（指定从站下标）。
 * @param slaveIndex 从站下标（0 基，按扫描顺序）。
 */
bool XEtherCATMaster_sdoWriteSlave(XEtherCATMaster* master, int slaveIndex, uint32_t reqId,
                               uint16_t index, uint8_t subIndex,
                               const uint8_t* data, uint32_t len,
                               uint32_t timeoutMs);

/** @brief 取最近一次 SDO 完成结果（拷贝）；无完成返回 false。 */
bool XEtherCATMaster_lastSdoResult(const XEtherCATMaster* master, XEtherCATSdoResult* out);

/* ==================== SII / EEPROM ==================== */

/**
 * @brief 异步读取从站 SII/EEPROM 的一段字。
 * @param master 主站。
 * @param slaveIndex 从站下标（0 基）。
 * @param wordAddress EEPROM 字地址（16 位字粒度）。
 * @param wordCount 字数（1~XETHERCAT_SII_MAX_WORDS）。
 * @param reqId 请求号。
 * @param timeoutMs 超时（0=1000）。
 * @return 已受理 true；未进入 OP/忙/参数非法 false。
 * @note  读取期间周期帧暂停；完成后恢复。结果经 siiCompleted 信号通知。
 */
bool XEtherCATMaster_siiRead(XEtherCATMaster* master, int slaveIndex, uint32_t reqId,
                         uint16_t wordAddress, uint16_t wordCount,
                         uint32_t timeoutMs);

/** @brief 取最近一次 SII 完成结果（拷贝）；无完成返回 false。 */
bool XEtherCATMaster_lastSiiResult(const XEtherCATMaster* master, XEtherCATSiiResult* out);

/** @brief SII 读取完成信号（结果经 XEtherCATMaster_lastSiiResult 读取）。 */
void* XEtherCATMaster_siiCompleted_signal(XEtherCATMaster* master);

/**
 * @brief 取最近一次收到的从站 Emergency（拷贝）。
 * @param master 主站。
 * @param out 输出；不能为 NULL。
 * @return 收到过 true；一次都没有 false。
 * @note  邮箱是单帧通道：EMCY 在邮箱事务（SDO/SII/寄存器）的 SM1 读取里
 *        顺带收到——主站没有独立的「空闲收邮箱」轮询。同批多台的 EMCY
 *        逐条送达（每条一次信号），lastEmcy 只保留最近一条。
 */
bool XEtherCATMaster_lastEmcy(const XEtherCATMaster* master, XEtherCATEmcyInfo* out);

/** @brief 收到从站 Emergency 信号（内容经 XEtherCATMaster_lastEmcy 读取）。 */
void* XEtherCATMaster_emcyReceived_signal(XEtherCATMaster* master);

/* ==================== 运行期健壮性（状态监视 / 寄存器读写 / 恢复） ==================== */

/**
 * @brief 取某从站最近一次轮转读到的 AL 状态与状态码。
 * @param master 主站。
 * @param index 从站下标（0 基）。
 * @param state 输出：AL 状态低 4 位；可为 NULL。
 * @param code 输出：AL 状态码（0x0134）；可为 NULL。
 * @return 从站下标合法 true；越界 false。
 * @note  周期帧轮转读失败（WKC != 1）时该从站被记为未知（state = 0、code = 0）；
 *        启动期读到的状态也在这里返回。状态/状态码变化时发
 *        XEtherCATMaster_slaveStateChanged_signal。
 */
bool XEtherCATMaster_slaveState(const XEtherCATMaster* master, int index,
                                uint8_t* state, uint16_t* code);

/**
 * @brief 异步读一段从站寄存器（FPRD，1~64 字节）。
 * @details 与 SDO 共用「同一时刻只有一个事务在途」的闸；执行期间周期帧暂停
 *          （执行完恢复）。入队即受理，完成经 regCompleted 信号 +
 *          XEtherCATMaster_lastRegResult 读取。Error 态仍受理只读请求
 *          （事后诊断需要读错误计数器），其它状态（非 OP）拒绝。
 * @param master 主站。
 * @param slaveIndex 从站下标（0 基）。
 * @param ado 寄存器偏移（0x0000~0xFFFF）。
 * @param len 字节数（1~64）。
 * @param reqId 请求号（完成事件原样带回）。
 * @param timeoutMs 超时（0 = 200）。
 * @return 已入队 true；状态不允许/长度非法/队列满 false。
 * @note  单台从站不应答（超时）→ XEtherCATError_Timeout；帧回到但 WKC != 1
 *        → XEtherCATError_WorkingCounter。
 */
bool XEtherCATMaster_readRegs(XEtherCATMaster* master, int slaveIndex, uint16_t ado,
                              uint32_t len, uint32_t reqId, uint32_t timeoutMs);

/**
 * @brief 异步写一段从站寄存器（FPWR，1~64 字节）。
 * @param master 主站。
 * @param slaveIndex 从站下标（0 基）。
 * @param ado 寄存器偏移。
 * @param data 数据（调用期间借用，内部拷贝）；不能为 NULL。
 * @param len 字节数（1~64）。
 * @param reqId 请求号。
 * @param timeoutMs 超时（0 = 200）。
 * @return 已入队 true；非 OP 态/长度非法/队列满/数据为空 false。
 */
bool XEtherCATMaster_writeRegs(XEtherCATMaster* master, int slaveIndex, uint16_t ado,
                               const uint8_t* data, uint32_t len, uint32_t reqId,
                               uint32_t timeoutMs);

/** @brief 取最近一次寄存器读写完成结果（拷贝）；无完成返回 false。 */
bool XEtherCATMaster_lastRegResult(const XEtherCATMaster* master, XEtherCATRegResult* out);

/**
 * @brief 便捷读某台从站的错误计数器（0x0300 起 20 字节，异步）。
 * @param master 主站。
 * @param slaveIndex 从站下标（0 基）。
 * @param reqId 请求号。
 * @return 已入队 true（受理条件同 readRegs）。
 * @note  完成时主站把解码后的快照存进每台槽位，命令行
 *        XEtherCATMaster_lastErrorCounters 取；reqId 的完成信号与
 *        XEtherCATMaster_lastRegResult 也照常更新。
 */
bool XEtherCATMaster_errorCounters(XEtherCATMaster* master, int slaveIndex, uint32_t reqId);

/**
 * @brief 取某台从站最近一次 errorCounters 读到的错误计数器快照（拷贝）。
 * @param master 主站。
 * @param slaveIndex 从站下标（0 基）。
 * @param out 输出；不能为 NULL。
 * @return 该台已成功读过一次 true；否则 false（out 不被改写）。
 */
bool XEtherCATMaster_lastErrorCounters(const XEtherCATMaster* master, int slaveIndex,
                                       XEtherCATErrorCounters* out);

/**
 * @brief 配置看门狗寄存器（0 = 不写；缺省都不写）。
 * @param master 主站。
 * @param smMs SM（过程数据看门狗）时间（毫秒）。非 0 时下次启动写
 *        0x0420 = smMs × 10（缺省分频 100 µs/拍），且 SM2 控制字节带 0x40
 *        （看门狗触发使能）。
 * @param pdiMs PDI 看门狗时间（毫秒）。非 0 时下次启动写 0x0410 = pdiMs × 10；
 *        smMs 为 0 而本接口被调用过（含显式传 0 = 关闭）时写 0x0420 = 0 关掉
 *        从站缺省看门狗；从未调用过本接口则两个寄存器都不写。
 * @note  运行期调用只记配置：寄存器在第二次启动轮（写 SM2 之前）逐台写，
 *        改了要下一次 start 才生效。
 */
void XEtherCATMaster_setWatchdogMs(XEtherCATMaster* master, uint32_t smMs, uint32_t pdiMs);

/**
 * @brief 掉线恢复：只重配不在 OP 的从站，其余从站不动（只在 Error 态受理）。
 * @param master 主站。
 * @return 已受理 true；非 Error 态 false。
 * @details 事件驱动：先轮转读全部从站 AL 状态（一帧一台），再对每台不在 OP
 *          的从站按位置用自增地址写回站地址（断电重启过的从站站地址已清零）
 *          → INIT → 写 SM0/SM1 → EEPROM 归 PDI（0x0500 = 1）→ PREOP →
 *          （DC：BWR 0x0900 锁存 → 读参考/本台 0x0918 → 写 0x0920 系统时间
 *          偏移、0x0928 传播延时、0x0930 滤波器复位）→ SM2/SM3/FMMU0/FMMU1
 *          →（配置声明了 DC 同步就激活 SYNC）→ SAFEOP → 等 SAFEOP；
 *          全部重配完发一拍过程数据（WKC 必须等于期望值，不符时回退重读
 *          状态、最多 XETHERCAT_RECOVER_PREROLL_ROUNDS 轮）→ 逐台对被重配的
 *          从站请求 OP（本来就在 OP 的台不动）→ 恢复周期与 Operational。
 *          [DC 重做] 系统时间偏移、传播延时、滤波器复位在恢复时重做
 *          （按订正 3：BWR 0x0900 锁存后重写 0x0920/0x0928/0x0930）。
 *          恢复期间周期帧暂停；中途失败停在 Error，文本带从站号。
 *          [对外状态] 受理时切 Configuring 并发 stateChanged；成功后回
 *          Operational 再发 stateChanged。
 */
bool XEtherCATMaster_recover(XEtherCATMaster* master);

/**
 * @brief 开关「周期连续失败达上限时自动走一次 recover」（缺省 false）。
 * @param master 主站。
 * @param enabled true = 自动恢复：不进 Error，先切 Configuring 恢复；
 *        连续 3 次（XEtherCAT_AUTO_RECOVER_FAIL_LIMIT）自动恢复失败才进
 *        Error；同一从站窗口（XEtherCAT_AUTO_RECOVER_WINDOW_MS）内被自动
 *        恢复达到 XETHERCAT_AUTO_RECOVER_SLAVE_LIMIT 次同样停止自动恢复并
 *        进 Error（文本带从站号与最近状态码）。m_recovers 每次尝试都计数。
 * @return 受理 true。
 */
bool XEtherCATMaster_setAutoRecover(XEtherCATMaster* master, bool enabled);

/* ==================== 信号 ==================== */

/** @brief 状态变化信号（参数经 XEtherCATMaster_state 读取）。 */
void* XEtherCATMaster_stateChanged_signal(XEtherCATMaster* master);
/** @brief 周期完成信号（输入镜像已更新）。 */
void* XEtherCATMaster_cycleCompleted_signal(XEtherCATMaster* master);
/** @brief SDO 完成信号（结果经 XEtherCATMaster_lastSdoResult 读取）。 */
void* XEtherCATMaster_sdoCompleted_signal(XEtherCATMaster* master);
/** @brief 寄存器读写完成信号（结果经 XEtherCATMaster_lastRegResult 读取）。 */
void* XEtherCATMaster_regCompleted_signal(XEtherCATMaster* master);
/** @brief 某台从站 AL 状态或状态码与上一次不同（读取用 XEtherCATMaster_slaveState）。 */
void* XEtherCATMaster_slaveStateChanged_signal(XEtherCATMaster* master);
/** @brief 错误信号（错误码/文本经访问器读取）。 */
void* XEtherCATMaster_errorOccurred_signal(XEtherCATMaster* master);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_MASTER_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_MASTER_H */
