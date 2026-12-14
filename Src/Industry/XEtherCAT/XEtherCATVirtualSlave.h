/**
 * @file       XEtherCATVirtualSlave.h
 * @brief      单个中盛 ZS-DIO-R-5A-8-ETHERCAT 从站的进程内仿真模型。
 * @details    仿真范围（够跑主站全流程与回归，不追求 ESC 全部寄存器）：
 *             - 自增地址扫描、配置站地址、AL 状态机（INIT/PREOP/SAFEOP/OP）；
 *             - SM0~SM3 / FMMU0~FMMU3 寄存器；
 *             - CoE 邮箱 SDO 服务器（照 SOES esc_coe.c）：expedited/普通/
 *               分段上传下载，对象字典含 0x1000/0x1008/0x100A/0x1018、
 *               0x1C00/0x1C12/0x1C13/0x1A00/0x1600（与厂家 ESI 一致：
 *               0x1C12→0x1A00、0x1C13→0x1600）与测试对象 0x2000/0x2001/
 *               0x2002；未知对象/子索引/只读只写访问都回 SDO abort；
 *             - 过程数据：SM2 两字节输出（继电器位图 + 联动位图）、SM3 两字节
 *               输入（DI 位图 + Test input 占位）；
 *             - 联动模式：Linking 位置 1 时，输入位直接驱动同通道输出位。
 *
 *             [多从站 / 自增地址] 多台从站经 XEtherCATVirtualNetwork 组成一条线式
 *             拓扑。APRD/APWR/APRW 按真实 ESC 语义判定：帧经过前面每台时 ADP
 *             加 1，主站线上值写 `0 - position`，因此到本台的 ADP 正好为 0；
 *             本模型以「到达值 0」作为被寻址判据（m_position 是拓扑位置）。
 *             同一帧内多台的 WKC 贡献累加（读取缓冲里已有值再加自己的）。WKC
 *             口径按 ETG/Beckhoff：读成功 +1、纯写成功 +1、读写成功 +3。
 *
 *             把它挂到 XEtherCATPortVirtual 上即可让真实 XEtherCATMaster 状态机跑起来：
 *             `XEtherCATPortVirtual_setSlave(port, XEtherCATVirtualSlave_exchange, slave)`。
 */
#ifndef XETHERCAT_VIRTUAL_SLAVE_H
#define XETHERCAT_VIRTUAL_SLAVE_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATTypes.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON

/** @brief 虚拟从站最多支持的 SM 数（与 ESC 寄存器布局一致）。 */
#define XETHERCAT_VIRTUAL_SM_COUNT 4u
/** @brief 虚拟从站最多支持的 FMMU 数。 */
#define XETHERCAT_VIRTUAL_FMMU_COUNT 4u
/** @brief 虚拟从站 SII 镜像的字数（默认镜像只用到前 0x72 个字）。 */
#define XETHERCAT_SII_MIRROR_WORDS 128u
/** @brief 每台虚拟从站的事件轨迹容量。 */
#define XETHERCAT_VIRTUAL_TRACE_CAP 32u

/**
 * @brief 虚拟从站的时间源回调（网段按逐跳模型注入）。
 * @param user 上下文（XEtherCATVirtualNetwork_bindClock 传网段指针）。
 * @param what 0 = 本帧端口 0 去程到达 A(position)；1 = 端口 1 回程到达
 *             R(position)；2 = 该位置的原始 DC 计数。
 * @param position 槽位（0 基）。
 * @param outNs 输出（纳秒）。
 * @note  没有时间源时 what 0/1 给 0、what 2 给 m_localTimeNs（见
 *        XEtherCATVirtualSlave_setLocalTimeNs）。
 */
typedef void (*XEtherCATVirtualTimeFn)(void* user, uint8_t what, uint16_t position,
                                       uint64_t* outNs);

/**
 * @brief 虚拟从站事件轨迹种类（供测试观察配置顺序）。
 * @note  只记录不改变行为；序号来自 setSeq 传入的共享递增计数器。
 */
typedef enum XEtherCATVirtualTraceKind {
    XETHERCAT_VT_SM0 = 1,       /**< 写 SM0 寄存器块（0x0800）。 */
    XETHERCAT_VT_SM1,           /**< 写 SM1（0x0808）。 */
    XETHERCAT_VT_AL_PREOP,      /**< AL 控制被写成 PREOP。 */
    XETHERCAT_VT_SM2,           /**< 写 SM2（0x0810）。 */
    XETHERCAT_VT_SM3,           /**< 写 SM3（0x0818）。 */
    XETHERCAT_VT_FMMU0,         /**< 写 FMMU0（0x0600 起 16 字节）。 */
    XETHERCAT_VT_FMMU1,         /**< 写 FMMU1（0x0610 起 16 字节）。 */
    XETHERCAT_VT_AL_SAFEOP,     /**< AL 控制被写成 SAFEOP。 */
    XETHERCAT_VT_AL_OP,         /**< AL 控制被写成 OP。 */
    XETHERCAT_VT_SDO_FIRST      /**< 本次启动后的第一个 SDO 请求（每台一次）。 */
} XEtherCATVirtualTraceKind;

/**
 * @brief 测试钩子：注入不合规的 SDO 响应，用来锁主站的协议错误分支。
 * @details 缺省 NONE＝正常从站行为；每种取值只改指定的一个响应字段。
 */
typedef enum XEtherCATVirtualSdoBug {
    XETHERCAT_VS_SDO_BUG_NONE = 0,           /**< 正常行为。 */
    XETHERCAT_VS_SDO_BUG_INIT_INDEX,         /**< 发起/expedited 响应的索引 +1。 */
    XETHERCAT_VS_SDO_BUG_UPLOAD_INIT_COMMAND,/**< 普通上传发起响应用命令字 0x20。 */
    XETHERCAT_VS_SDO_BUG_UPLOAD_SEG_COMMAND, /**< 上传段响应用命令字 0x20。 */
    XETHERCAT_VS_SDO_BUG_UPLOAD_TOTAL_HIGH,  /**< 普通上传发起声明总长 +1。 */
    XETHERCAT_VS_SDO_BUG_UPLOAD_TOTAL_ZERO,  /**< 普通上传发起声明总长 = 0。 */
    XETHERCAT_VS_SDO_BUG_UPLOAD_OVERRUN,     /**< 上传段响应多发 1 字节（超声明总长）。 */
    XETHERCAT_VS_SDO_BUG_UPLOAD_SHORT_LAST,  /**< 上传最后段少发 1 字节。 */
    XETHERCAT_VS_SDO_BUG_UPLOAD_UNUSED_BIG,  /**< 上传最后段空字节数大于数据长度。 */
    XETHERCAT_VS_SDO_BUG_UPLOAD_UNUSED_ON_LONG, /**< 长最后段仍置空字节位（兼容性）。 */
    XETHERCAT_VS_SDO_BUG_DOWNLOAD_INIT_COMMAND, /**< 下载发起/expedited 响应用命令字 0x40。 */
    XETHERCAT_VS_SDO_BUG_DOWNLOAD_SEG_COMMAND,  /**< 下载段响应用命令字 0x40。 */
    XETHERCAT_VS_SDO_BUG_DOWNLOAD_TOGGLE      /**< 下载段响应翻转位取反。 */
} XEtherCATVirtualSdoBug;

/**
 * @brief 虚拟从站状态。
 */
typedef struct XEtherCATVirtualSlave {
    uint16_t m_position;              /**< 自增地址位置（0）。 */
    uint16_t m_stationAddress;        /**< 配置站地址。 */
    uint16_t m_alias;                 /**< 站别名。 */
    uint8_t  m_type;                  /**< 0x0000 类型。 */
    uint8_t  m_revision;              /**< 0x0001 版本。 */
    uint16_t m_build;                 /**< 0x0002 构建号。 */
    uint8_t  m_fmmuCount;             /**< 0x0004 FMMU 数。 */
    uint8_t  m_smCount;               /**< 0x0005 SM 数。 */
    uint16_t m_ramSize;               /**< 0x0006 RAM 大小（KB）。 */
    uint16_t m_alStatus;              /**< 0x0130 AL 状态。 */
    uint16_t m_alStatusCode;          /**< 0x0134 AL 状态码。 */
    uint8_t  m_alControl[2];          /**< 0x0120 AL 控制（最近写入值）。 */
    uint8_t  m_reservedAl[2];         /**< 对齐。 */
    uint8_t  m_sm[XETHERCAT_VIRTUAL_SM_COUNT][8];       /**< SM0..3 寄存器。 */
    uint8_t  m_fmmu[XETHERCAT_VIRTUAL_FMMU_COUNT][16];  /**< FMMU0..3 寄存器。 */
    uint8_t  m_mailboxOut[XETHERCAT_MAX_MAILBOX];       /**< SM0 物理缓冲。 */
    uint8_t  m_mailboxIn[XETHERCAT_MAX_MAILBOX];        /**< SM1 物理缓冲。 */
    uint16_t m_mailboxInLen;          /**< SM1 最近一帧长度（含邮箱头）。 */
    uint8_t  m_mailboxInFull;         /**< 1 = SM1 状态 bit3 置位。 */
    uint8_t  m_outputs[2];            /**< 输出：继电器位图 + 联动位图。 */
    uint8_t  m_inputs[2];             /**< 输入：DI 位图 + Test input。 */
    uint8_t  m_slaveMac[6];           /**< 从站 MAC。 */
    uint32_t m_vendorId;              /**< 0x1018:1。 */
    uint32_t m_productCode;           /**< 0x1018:2。 */
    uint32_t m_revisionNo;            /**< 0x1018:3。 */
    uint32_t m_serialNo;              /**< 0x1018:4。 */
    uint64_t m_framesProcessed;       /**< 处理的 EtherCAT 帧数。 */
    uint64_t m_sdoReads;              /**< 成功 SDO 读数。 */
    uint64_t m_sdoWrites;             /**< 成功 SDO 写数。 */
    uint64_t m_abortCount;            /**< SDO abort 数。 */
    /* ---- SII/EEPROM 仿真 ---- */
    uint16_t m_sii[XETHERCAT_SII_MIRROR_WORDS]; /**< SII 镜像（字，小端语义）。 */
    uint16_t m_eepromStatus;          /**< 最近一次状态读锁存的状态字。 */
    uint16_t m_eepromAddr;            /**< 锁存的当前 EEPROM 字地址。 */
    uint16_t m_eepromBusyLeft;        /**< 剩余 "忙" 状态读次数。 */
    uint16_t m_eepromBusyReads;       /**< 每条读命令产生的忙状态读次数（测试钩子）。 */
    uint16_t m_eepromNackLeft;        /**< 剩余 NACK 次数（每条读命令消耗一个）。 */
    uint16_t m_eepromPendingNack;     /**< 1 = 下一次状态读报 NACK，报出即清。 */
    uint8_t  m_eepromR64;             /**< 1 = 状态字带 R64，数据读 8 字节。 */
    uint8_t  m_eepromCfg;             /**< 0x0500 EEPROM 配置值（0=主站 1=PDI 2=强制 PDI）。 */
    uint8_t  m_eepromCfgAtPreop;      /**< 请求 PREOP 那一刻的 0x0500 值（时序观察）。 */
    uint8_t  m_eepromPdiNack;         /**< 1 = PDI 持有 EEPROM 时读回 NACK（测试钩子）。 */
    uint8_t  m_rejectState;           /**< 非 0 = 拒绝进入该 AL 状态（测试钩子）。 */
    uint8_t  m_requireFirstFrame;     /**< 1 = SAFEOP→OP 前须见过落在 FMMU 范围的 LRW。 */
    uint8_t  m_sawLrw;                /**< 1 = 已收到过落在本台 FMMU 范围的 LRW。 */
    uint16_t m_lrwWkcExtra;           /**< 测试钩子：LRW 应答额外加的工作计数。 */
    uint64_t m_eepromReads;           /**< 累计读命令数。 */
    /* ---- CoE PDO 对象字典（启动期主站读回分配/映射） ---- */
    uint8_t  m_obj1C00[5];            /**< 0x1C00 通信类型（:0=nSM、:1..:4=SM 类型）。 */
    uint8_t  m_obj1C12Count;          /**< 0x1C12:0 输出 PDO 个数。 */
    uint8_t  m_obj1C13Count;          /**< 0x1C13:0 输入 PDO 个数。 */
    uint8_t  m_obj1A00Count;          /**< 0x1A00:0 输出映射条目数。 */
    uint8_t  m_obj1600Count;          /**< 0x1600:0 输入映射条目数。 */
    uint8_t  m_sdoFirstSeen;          /**< 1 = 本次启动已记录过第一个 SDO 请求。 */
    uint8_t  m_reservedObj[2];        /**< 对齐。 */
    uint16_t m_obj1C12[16];           /**< 0x1C12:1.. 输出 PDO 分配（≤16）。 */
    uint16_t m_obj1C13[16];           /**< 0x1C13:1.. 输入 PDO 分配（≤16）。 */
    uint32_t m_obj1A00[16];           /**< 0x1A00:1.. 输出映射值。 */
    uint32_t m_obj1600[16];           /**< 0x1600:1.. 输入映射值。 */
    /* ---- SDO 对象字典 / 分段传输 ---- */
    uint8_t  m_sdoTestBuffer[256];    /**< 0x2000 测试对象（256 字节可读写）。 */
    uint16_t m_sdoTestLen;            /**< 0x2000 当前有效字节数（上传长度）。 */
    uint16_t m_sdoSegTotal;           /**< 在途分段下载总字节数。 */
    uint16_t m_sdoSegOffset;          /**< 分段下载已收字节数。 */
    uint8_t  m_sdoSegmented;          /**< 1 = 分段下载在途。 */
    uint8_t  m_sdoSegToggle;          /**< 上一段下载请求的翻转位（init 后预置 0x10）。 */
    uint16_t m_sdoSegIndex;           /**< 分段下载对象索引。 */
    uint8_t  m_sdoSegSub;             /**< 分段下载子索引。 */
    uint8_t  m_sdoUploadActive;       /**< 1 = 分段上传在途。 */
    uint8_t  m_sdoUploadToggle;       /**< 上一段上传请求的翻转位（init 后预置 0x10）。 */
    uint8_t  m_sdoUploadBug;          /**< 1 = 测试钩子：段响应不翻转翻转位。 */
    uint8_t  m_sdoUploadBugToggle;    /**< 钩子态下固定使用的翻转位。 */
    uint8_t  m_sdoBug;                /**< XEtherCATVirtualSdoBug 注入的响应错误。 */
    uint8_t  m_sdoBugReserved;        /**< 对齐。 */
    uint16_t m_sdoUploadIndex;        /**< 分段上传对象索引。 */
    uint8_t  m_sdoUploadSub;          /**< 分段上传子索引。 */
    uint8_t  m_sdoUploadReserved;     /**< 对齐。 */
    uint32_t m_sdoUploadTotal;        /**< 分段上传总字节数。 */
    uint32_t m_sdoUploadOffset;       /**< 分段上传已发字节数。 */
    uint64_t m_sdoSegments;           /**< 累计收发的段数（上传响应 + 下载请求）。 */
    uint64_t m_abortReceived;         /**< 收到主站 SDO 中止帧的次数。 */
    uint16_t m_abortRxIndex;          /**< 最近主站中止帧的对象索引。 */
    uint8_t  m_abortRxSub;            /**< 最近主站中止帧的子索引。 */
    uint8_t  m_abortRxReserved;       /**< 对齐。 */
    uint32_t m_abortRxCode;           /**< 最近主站中止帧的中止码。 */
    uint32_t m_sdoConstRo;            /**< 0x2001 只读对象值。 */
    uint32_t m_sdoConstWo;            /**< 0x2002 只写对象最近写入值。 */
    uint16_t m_sdoAbortIndex;         /**< 测试钩子：对该对象索引的 SDO 一律中止。 */
    uint16_t m_sdoAbortReserved;      /**< 对齐。 */
    uint32_t m_sdoAbortCode;          /**< 中止码（0 = 取消）。 */
    /* ---- 事件轨迹（只观察，不改变行为） ---- */
    uint32_t* m_seq;                  /**< 所有从站共享的递增计数器；NULL = 不记录。 */
    uint32_t m_traceSeq[XETHERCAT_VIRTUAL_TRACE_CAP]; /**< 事件发生时的序号。 */
    uint8_t  m_traceKind[XETHERCAT_VIRTUAL_TRACE_CAP];/**< XEtherCATVirtualTraceKind。 */
    uint8_t  m_traceCount;            /**< 已记录事件数。 */
    uint8_t  m_traceOverflow;         /**< 1 = 轨迹已满（之后事件不再记录）。 */
    uint8_t  m_reservedTrace[2];      /**< 对齐。 */
    /* ---- 分布式时钟（DC）模型 ---- */
    XEtherCATVirtualTimeFn m_timeFn;  /**< 时间源；NULL = 用 m_localTimeNs 当原始计数。 */
    void* m_timeUser;                 /**< 时间源上下文。 */
    uint64_t m_localTimeNs;           /**< 无时间源时的原始 DC 计数。 */
    uint64_t m_dcLatchedLocalNs;      /**< 0x0918：写 0x0900 那一帧锁存的原始本地时间（不含偏移）。 */
    uint64_t m_dcOffsetNs;            /**< 0x0920 系统时间偏移；本地时间 = 原始计数 + 偏移。 */
    uint64_t m_dcSync0StartNs;        /**< 0x0990 SYNC0 起始时间。 */
    uint32_t m_dcReceiveTime[4];      /**< 0x0900/04/08/0C 锁存的接收时间。 */
    int32_t  m_dcDelayNs;             /**< 0x0928 传播延时。 */
    uint32_t m_dcDriftNs;             /**< 0x092C 系统时间差（真机只读；模型恒 0）。 */
    uint16_t m_dcSpeedCountStart;     /**< 0x0930 速度计数启动（存即可）。 */
    uint16_t m_dcTimeFilter;          /**< 0x0934 时间滤波（存即可）。 */
    uint32_t m_dcCycle0Ns;            /**< 0x09A0 SYNC0 周期。 */
    uint32_t m_dcCycle1Ns;            /**< 0x09A4 SYNC1 周期。 */
    uint32_t m_dcLatchWrites;         /**< 观察：覆盖 0x0900 的写次数（含不支持 DC 的台；测试用）。 */
    uint16_t m_dcDropWriteReg;        /**< 测试钩子：对该寄存器的定向 FPWR 整帧不应答（0 = 关）。 */
    uint16_t m_dcDropBwrReg;          /**< 测试钩子：对该寄存器的 BWR 整帧不应答（0 = 关）。 */
    uint16_t m_dcWkcExtra;            /**< 测试钩子：DC 区定向 FPWR 额外加的工作计数（0 = 关）。 */
    uint8_t  m_dcCyclicUnitControl;   /**< 0x0980 周期单元控制。 */
    uint8_t  m_dcSyncActivate;        /**< 0x0981 同步激活（bit0/1/2）。 */
    uint8_t  m_dcCapable;             /**< 1 = 支持 DC（0x0008 bit2 = 1；缺省 true）。 */
    uint8_t  m_dcConfigFail;          /**< 测试钩子：DC 配置写不执行且不计 WKC。 */
    uint8_t  m_dcSyncFail;            /**< 测试钩子：SYNC 激活写不执行且不计 WKC。 */
    uint8_t  m_dcReadFail;            /**< 测试钩子：0x0910 的读不执行且不计 WKC。 */
    /* ---- 错误计数器 / 看门狗 / 掉线模拟（0x0300~0x0313、0x0410、0x0420） ---- */
    uint8_t  m_errorCounters[20];     /**< 0x0300~0x0313 原始计数器（逐字节存，写清零）。 */
    uint16_t m_watchdogPdi;           /**< 0x0410 看门狗时间 PDI0（拍数，缺省 0）。 */
    uint16_t m_watchdogSm;            /**< 0x0420 看门狗时间过程数据（拍数，缺省 0）。 */
    uint64_t m_dcRawBaseNs;           /**< 原始 DC 计数基准（上电/reset 时把当时网段时间记作 0）。 */
    uint8_t  m_forceInhibitOutputs;   /**< 1 = forceAlState 置的状态低于 OP：输出写不计 WKC。 */
    uint8_t  m_reservedRobust[7];     /**< 对齐。 */
} XEtherCATVirtualSlave;

/* ==================== 构造/配置 ==================== */

/** @brief 初始化虚拟从站为 ZS-DIO-R-5A-8-ETHERCAT 缺省参数。 */
void XEtherCATVirtualSlave_init(XEtherCATVirtualSlave* slave);

/** @brief 堆上创建（不再使用时 XFree）。 @return 从站；失败 NULL。 */
XEtherCATVirtualSlave* XEtherCATVirtualSlave_create(void);

/** @brief 释放堆上创建的从站。 */
void XEtherCATVirtualSlave_delete(XEtherCATVirtualSlave* slave);

/** @brief 设置站地址（主站写 0x0010 时也会更新）。 */
void XEtherCATVirtualSlave_setStationAddress(XEtherCATVirtualSlave* slave, uint16_t address);

/**
 * @brief 设置自增地址位置（0 基；多台组成线式拓扑时按位置排布）。
 * @param slave 从站。
 * @param position 位置（0 = 链上第 1 台）。
 * @note 自增地址匹配按真机语义用「到达值 0」判定，本字段表示拓扑位置。
 */
void XEtherCATVirtualSlave_setPosition(XEtherCATVirtualSlave* slave, uint16_t position);

/**
 * @brief 设置从站 MAC（缺省 02:00:00:00:00:02；多台时须互不相同）。
 * @param slave 从站。
 * @param mac 6 字节 MAC；NULL = 保持原值。
 */
void XEtherCATVirtualSlave_setMac(XEtherCATVirtualSlave* slave, const uint8_t mac[6]);

/** @brief 取当前 AL 状态低 4 位。 */
uint8_t XEtherCATVirtualSlave_state(const XEtherCATVirtualSlave* slave);

/** @brief 是否已进入 OP。 */
bool XEtherCATVirtualSlave_isOperational(const XEtherCATVirtualSlave* slave);

/**
 * @brief 模拟断电重启后重新上电：寄存器回缺省、原始 DC 计数从 0 重新计。
 * @param slave 从站。
 * @details 清掉：AL 状态回 INIT、AL 状态码清 0、AL 控制、SM0~SM3、FMMU0~FMMU3、
 *          站地址、别名、邮箱缓冲、输出位图、错误计数器、看门狗寄存器、
 *          EEPROM 状态机（0x0500 回「归主站」= 0）、DC 寄存器（偏移/锁存/
 *          传播延时/SYNC 起始与周期/滤波等）。
 *          保留：SII 镜像、身份四元组、位置、MAC、事件轨迹、测试钩子配置、
 *          DC 能力位与时间源。
 *          「原始 DC 计数从 0 重新计」= 把 reset 这一刻的网段时间记作本台
 *          原始计数 0（模拟上电后本地计数器清零）。
 * @note  恢复（XEtherCATMaster_recover）前先调本函数即可模拟「掉线再回来」。
 */
void XEtherCATVirtualSlave_reset(XEtherCATVirtualSlave* slave);

/**
 * @brief 测试钩子：直接把 AL 状态与状态码设成给定值（模拟运行期离开 OP）。
 * @param slave 从站。
 * @param state 目标 AL 状态（低 4 位）。
 * @param code AL 状态码。
 * @details 状态低于 OP 时本站的输出过程数据不再生效：LRW 写到本站输出 FMMU
 *          的那部分不计入 WKC（读照常）。下一次成功的 AL 控制状态切换会
 *          清除该抑制（恢复序列写 INIT 即解除）。
 */
void XEtherCATVirtualSlave_forceAlState(XEtherCATVirtualSlave* slave,
                                        XEtherCATState state, uint16_t code);

/**
 * @brief 测试钩子：注入 0x0300~0x0313 的 20 字节错误计数器原始值。
 * @param slave 从站。
 * @param raw20 原始字节（与解码函数 XEtherCAT_decodeErrorCounters 同布局）；
 *        NULL = 全部清零。
 * @note  主站写该寄存器区任意值会把覆盖到的计数器清零（真机口径）。
 */
void XEtherCATVirtualSlave_setErrorCounters(XEtherCATVirtualSlave* slave,
                                            const uint8_t* raw20);

/* ==================== 过程数据注入/观察 ==================== */

/** @brief 设置 8 路 DI 位图（bit0=DI1）；联动模式会同步更新输出。 */
void XEtherCATVirtualSlave_setInputs(XEtherCATVirtualSlave* slave, uint8_t mask);

/** @brief 取 8 路 DI 位图。 */
uint8_t XEtherCATVirtualSlave_inputs(const XEtherCATVirtualSlave* slave);

/** @brief 取 8 路继电器输出位图（主站最近一次写入/联动后的值）。 */
uint8_t XEtherCATVirtualSlave_outputs(const XEtherCATVirtualSlave* slave);

/** @brief 取联动位图（输出字节 1）。 */
uint8_t XEtherCATVirtualSlave_linking(const XEtherCATVirtualSlave* slave);

/* ==================== SII / EEPROM 镜像 ==================== */

/**
 * @brief 覆盖 SII 镜像内容（超出镜面容量的字被裁掉）。
 * @param slave 从站。
 * @param words 字数组（小端语义，与主站读回一致）。
 * @param wordCount 字数。
 */
void XEtherCATVirtualSlave_setSii(XEtherCATVirtualSlave* slave, const uint16_t* words,
                                  uint32_t wordCount);

/**
 * @brief 改身份四元组：同时更新 SII 固定区字 0x08~0x0F 与 CoE 0x1018 的来源。
 * @param slave 从站。
 * @param vendorId 厂商 ID。
 * @param productCode 产品码。
 * @param revisionNo 版本号。
 * @param serialNo 序列号。
 */
void XEtherCATVirtualSlave_setIdentity(XEtherCATVirtualSlave* slave, uint32_t vendorId,
                                       uint32_t productCode, uint32_t revisionNo,
                                       uint32_t serialNo);

/** @brief 测试钩子：状态字是否带 R64（1 = 数据读 8 字节）。 */
void XEtherCATVirtualSlave_setEepromR64(XEtherCATVirtualSlave* slave, bool r64);

/** @brief 测试钩子：每条读命令后产生多少次 "忙" 状态读（缺省 0 = 立即就绪）。 */
void XEtherCATVirtualSlave_setEepromBusyReads(XEtherCATVirtualSlave* slave, uint32_t n);

/** @brief 测试钩子：还剩多少次 NACK（每条读命令消耗一个；缺省 0 = 不丢包）。 */
void XEtherCATVirtualSlave_setEepromNackLeft(XEtherCATVirtualSlave* slave, uint32_t n);

/**
 * @brief 测试钩子：PDI 持有 EEPROM 时主站读 EEPROM 是否回 NACK（缺省关）。
 * @details 打开后：只要 0x0500 EEPROM 配置值非 0（PDI 持有），每条读命令都
 *          置一个 NACK。主站启动序列必须先写 0x0500=2 再写 0（拿回主站）
 *          才能读通 SII —— 这是 SOEM 口径的启动序列。
 */
void XEtherCATVirtualSlave_setEepromPdiNack(XEtherCATVirtualSlave* slave, bool on);

/** @brief 当前 0x0500 EEPROM 配置值（0=主站 1=PDI 2=强制 PDI）。 */
uint8_t XEtherCATVirtualSlave_eepromConfig(const XEtherCATVirtualSlave* slave);

/**
 * @brief 从站收到 PREOP 请求那一刻锁存的 0x0500 EEPROM 配置值。
 * @details 用于锁定「写 SM0/SM1 之后、请求 PREOP 之前把 EEPROM 交还 PDI」
 *          的时序：正常启动后应为 1。
 */
uint8_t XEtherCATVirtualSlave_eepromConfigAtPreop(const XEtherCATVirtualSlave* slave);

/**
 * @brief 测试钩子：拒绝进入某个 AL 状态（缺省 0 = 不拒绝）。
 * @details 对任何目标等于被拒状态的 AL 控制写（含带 ACK 位的写）都重新置
 *          错误位与固定状态码 0x001D。
 */
void XEtherCATVirtualSlave_setRejectState(XEtherCATVirtualSlave* slave, XEtherCATState state);

/**
 * @brief 测试钩子：SAFEOP→OP 前本站必须已收到过落在其 FMMU 范围内的 LRW。
 * @details 打开后，未见过有效过程数据就请求 OP 会按 AL 错误 0x0018
 *          （ALERR_NOVALIDINPUTS）拒绝 —— 用来锁定「OP 轮前必须先发一拍
 *          过程数据」的行为。缺省关。
 */
void XEtherCATVirtualSlave_setRequireFirstFrame(XEtherCATVirtualSlave* slave, bool require);

/**
 * @brief 测试钩子：LRW（读写）应答额外加的工作计数（缺省 0）。
 * @details 用来制造「预发过程数据 WKC 与布局期望值不符」，锁定主站在
 *          请求 OP 之前按 XEtherCATError_Config fail-closed。
 */
void XEtherCATVirtualSlave_setLrwWkcExtra(XEtherCATVirtualSlave* slave, uint16_t extra);

/**
 * @brief 测试钩子：改 0x1C12 / 0x1C13 的某个子索引（PDO 分配表）。
 * @param slave 从站。
 * @param assignIndex 0x1C12（输出）或 0x1C13（输入）；其它值忽略。
 * @param sub 子索引（0 = PDO 个数，1..16 = PDO 索引）。
 * @param value 写入值（sub 0 按 u8、其余按 u16）。
 */
void XEtherCATVirtualSlave_setPdoAssign(XEtherCATVirtualSlave* slave, uint16_t assignIndex,
                                        uint8_t sub, uint16_t value);

/**
 * @brief 测试钩子：改 0x1A00 / 0x1600 的某个子索引（PDO 映射表）。
 * @param slave 从站。
 * @param pdoIndex 0x1A00（输出映射）或 0x1600（输入映射）；其它值忽略。
 * @param sub 子索引（0 = 条目数，1..16 = 映射值）。
 * @param value 写入值（sub 0 按 u8、其余按 u32）。
 */
void XEtherCATVirtualSlave_setPdoMapEntry(XEtherCATVirtualSlave* slave, uint16_t pdoIndex,
                                          uint8_t sub, uint32_t value);

/**
 * @brief 测试钩子：对该对象索引的 SDO 一律回指定中止码。
 * @param slave 从站。
 * @param index 对象索引。
 * @param code SDO abort 码（如 0x06020000）；0 = 取消。
 */
void XEtherCATVirtualSlave_setSdoAbortIndex(XEtherCATVirtualSlave* slave, uint16_t index,
                                            uint32_t code);

/**
 * @brief 测试钩子：改 0x1C00 的某个子索引（SM 个数 / SM 通信类型）。
 * @param slave 从站。
 * @param sub 子索引（0 = SM 个数，1..4 = 各 SM 通信类型）。
 * @param value 写入值（u8）。
 */
void XEtherCATVirtualSlave_setSmCommType(XEtherCATVirtualSlave* slave, uint8_t sub,
                                         uint8_t value);

/**
 * @brief 设置 0x2000 测试对象的内容（同时把该对象的上传长度改成 len）。
 * @param slave 从站。
 * @param data 数据；NULL 或 len 为 0 时只把长度清零。
 * @param len 字节数（超过 256 的部分截断）。
 */
void XEtherCATVirtualSlave_setTestBuffer(XEtherCATVirtualSlave* slave,
                                         const uint8_t* data, uint32_t len);

/**
 * @brief 读 0x2000 测试对象的当前内容。
 * @param slave 从站。
 * @param out 输出缓冲；可为 NULL（只查询长度）。
 * @param cap 缓冲容量。
 * @return 实际拷贝的字节数（= 当前对象有效长度）。
 */
uint32_t XEtherCATVirtualSlave_testBuffer(const XEtherCATVirtualSlave* slave,
                                          uint8_t* out, uint32_t cap);

/** @brief 累计收发的 SDO 分段数（上传段响应 + 下载段请求）。 */
uint64_t XEtherCATVirtualSlave_sdoSegments(const XEtherCATVirtualSlave* slave);

/** @brief 从站累计发出的 SDO 中止帧数。 */
uint64_t XEtherCATVirtualSlave_abortSent(const XEtherCATVirtualSlave* slave);

/** @brief 从站累计收到的主站 SDO 中止帧数。 */
uint64_t XEtherCATVirtualSlave_abortReceived(const XEtherCATVirtualSlave* slave);

/** @brief 最近一次主站中止帧的对象索引。 */
uint16_t XEtherCATVirtualSlave_abortReceivedIndex(const XEtherCATVirtualSlave* slave);

/** @brief 最近一次主站中止帧的子索引。 */
uint8_t XEtherCATVirtualSlave_abortReceivedSub(const XEtherCATVirtualSlave* slave);

/** @brief 最近一次主站中止帧的中止码。 */
uint32_t XEtherCATVirtualSlave_abortReceivedCode(const XEtherCATVirtualSlave* slave);

/**
 * @brief 测试钩子：段响应不翻转翻转位（缺省关）。
 * @details 打开后上传段响应固定回翻转位 0 且不再翻转 ⇒ 第二段起与主站
 *          请求的翻转位不符，用来锁定主站的翻转位校验与中止码。
 */
void XEtherCATVirtualSlave_setSdoToggleBug(XEtherCATVirtualSlave* slave, bool on);

/**
 * @brief 测试钩子：注入不合规的 SDO 响应（缺省 NONE＝正常）。
 * @param slave 从站。
 * @param bug 错误种类（XEtherCATVirtualSdoBug）。
 */
void XEtherCATVirtualSlave_setSdoResponseBug(XEtherCATVirtualSlave* slave,
                                             XEtherCATVirtualSdoBug bug);

/**
 * @brief 设置所有从站共享的递增事件序号计数器。
 * @param slave 从站。
 * @param seq 共享计数器；NULL = 不记录轨迹（只影响观察，不影响行为）。
 */
void XEtherCATVirtualSlave_setSeq(XEtherCATVirtualSlave* slave, uint32_t* seq);

/** @brief 已记录的事件轨迹条数。 */
uint32_t XEtherCATVirtualSlave_traceCount(const XEtherCATVirtualSlave* slave);

/**
 * @brief 取某类事件第一次出现时的序号。
 * @param slave 从站。
 * @param kind 事件种类。
 * @return 序号；该事件从未出现返回 UINT32_MAX（哨兵，不与合法序号混淆）。
 */
uint32_t XEtherCATVirtualSlave_traceSeq(const XEtherCATVirtualSlave* slave,
                                        XEtherCATVirtualTraceKind kind);

/** @brief 轨迹是否曾溢出（满 32 条后的事件只递增共享序号、不再记录）。 */
bool XEtherCATVirtualSlave_traceOverflowed(const XEtherCATVirtualSlave* slave);

/** @brief 累计读命令数（主站每发一条 EEPROM 读命令 +1）。 */
uint64_t XEtherCATVirtualSlave_eepromReads(const XEtherCATVirtualSlave* slave);

/* ==================== 分布式时钟（DC）模型 ==================== */

/**
 * @brief 设置本站的时间源（网段逐跳模型由 XEtherCATVirtualNetwork_bindClock 注入）。
 * @param slave 从站。
 * @param fn 时间源；NULL = 退回 m_localTimeNs（what 0/1 给 0、what 2 给该值）。
 * @param user 上下文。
 */
void XEtherCATVirtualSlave_setTimeFn(XEtherCATVirtualSlave* slave,
                                     XEtherCATVirtualTimeFn fn, void* user);

/** @brief 设置无时间源时的原始 DC 计数（纳秒；缺省 0）。 */
void XEtherCATVirtualSlave_setLocalTimeNs(XEtherCATVirtualSlave* slave, uint64_t ns);

/**
 * @brief 设置是否支持分布式时钟（缺省 true）。
 * @details 模型约定（与真实 ESC 的 0x0900~0x09FF 区一致）：不支持 DC 的从站
 *          对 0x0900~0x09FF 一律读回 0、写入不生效也不锁存；但写入仍计入
 *          WKC（主站的广播写照样能看到每台的计数，施工单订正 2）。
 *
 *          寄存器语义按 ET1100/Beckhoff Section I（2026-12 订正）：
 *          - 0x0900 写锁存本帧端口 0/1 到达时间，并锁存「写 0x0900 这一帧在
 *            处理单元处的原始本地时间」供 0x0918 读；
 *          - 0x0918 读 = 上述锁存的原始本地时间（tLocal time，**不含**偏移），
 *            不是实时的系统时间；
 *          - 0x0920 写 = 系统时间偏移寄存器的值（本地时间 = 原始计数 + 偏移）；
 *          - 0x0910 写 = 真机把写入值送进时间控制环。本模型冻结时间、不模拟
 *            控制环瞬态，按「控制环已收敛」的稳态抽象：把本地系统时间设成
 *            写入值（偏移 = 写入值 - 原始计数）。这样 SOEM 的上电清零与运行期
 *            FRMW 分发在模型里都是确定性的；
 *          - 0x092C 在真机只读，模型接受写但不改值（读回 0）。
 *
 *          [运行期 FRMW 分发] 主站周期帧的 FRMW 数据报 ADP = 参考时钟从站站地址、
 *          ADO = 0x0910、8 字节：被寻址的参考从站把 ADO（0x0910）的 8 字节读进
 *          数据报；其余支持 DC 的从站把数据报里的 8 字节写进自己的同一 ADO
 *          （ecx_FRMW 语义：ADP 指向的从站读、following slaves 写同一寄存器，
 *          见 soem/src/ec_base.c:262-283）。本帧 ADO=0x0910，写 0x0910 按模型
 *          「控制环已收敛」的稳态抽象把本地时间设成写入值，于是所有支持 DC 的
 *          从站本地时间跟随参考从站（不写 0x0920；0x0920 是 DC 轮用 FPWR 单独
 *          写的系统时间偏移寄存器）。
 *          已知简化：真实 ESC 会用传播延时寄存器修正参考时钟时间后再分发，
 *          虚拟模型不做这一步（各台按同一值收敛，模型内自洽）。
 *
 *          [ARMW/FRMW 工作计数] 命令 0x0D/0x0E 每台参与成功的从站贡献 +1：
 *          ARMW 到达本站 ADP 为 0 → 读 +1，否则写 +1；FRMW ADP 等于本站站地址
 *          → 读 +1，否则写 +1（ET1100 Section I §2.4 Table 5 / §2.5 Table 7）。
 *          不支持 DC 的从站不参与 ARMW/FRMW（不读、不写、不计 WKC）。
 */
void XEtherCATVirtualSlave_setDcCapable(XEtherCATVirtualSlave* slave, bool capable);

/**
 * @brief 测试钩子：打开后对 0x0920/0x0928/0x0981/0x0990/0x09A0/0x09A4 的写
 *        不执行，且这次写不计入 WKC（主站的逐台 FPWR 因此看到 WKC=0）。
 */
void XEtherCATVirtualSlave_setDcConfigFail(XEtherCATVirtualSlave* slave, bool fail);

/**
 * @brief 测试钩子：打开后对 SYNC 激活写（0x0980/0x0981/0x0990/0x09A0/0x09A4）
 *        不执行且不计入 WKC；不影响 DC 轮的 0x0920/0x0928。
 * @details 用来让 DC 轮通过、SYNC 激活阶段失败（锁主站的 SYNC 失败分支）。
 */
void XEtherCATVirtualSlave_setDcSyncFail(XEtherCATVirtualSlave* slave, bool fail);

/**
 * @brief 测试钩子：对该寄存器的定向 FPWR 让本站整帧不应答（0 = 关闭）。
 * @details 用来制造逐台事务超时（主站只能等定时器到点，而不是 WKC=0）。
 */
void XEtherCATVirtualSlave_setDcDropWriteReg(XEtherCATVirtualSlave* slave, uint16_t ado);

/**
 * @brief 测试钩子：对该寄存器的 BWR 让本站整帧不应答（0 = 关闭）。
 * @details 用来制造广播事务超时（三台都设才整帧无应答）。
 */
void XEtherCATVirtualSlave_setDcDropBroadcastReg(XEtherCATVirtualSlave* slave, uint16_t ado);

/**
 * @brief 测试钩子：对 DC 区（0x0900~0x09FF）的定向 FPWR 额外加工作计数。
 * @details 用来制造「逐台写 WKC 不符（期望 1，实际 N）」，锁主站的该分支。
 */
void XEtherCATVirtualSlave_setDcWriteWkcExtra(XEtherCATVirtualSlave* slave, uint16_t extra);

/**
 * @brief 测试钩子：打开后 0x0910（系统时间）的读不执行且不计 WKC。
 * @details 同时覆盖 FPRD 0x0910 与 FRMW 寻址读；用来锁主站的「FRMW 失败只记
 *          m_dcWkcErrors、不影响过程数据」分支。缺省关。
 */
void XEtherCATVirtualSlave_setDcReadFail(XEtherCATVirtualSlave* slave, bool fail);

/**
 * @brief 把一台从站的本地时间人为拨快/拨慢（测试漂移补偿用）。
 * @param slave 从站。
 * @param deltaNs 增量（纳秒，可正可负）；直接加到系统时间偏移上。
 * @note  只改本地时间；原始 DC 计数不变。下一帧 FRMW 分发会把本地时间重新拉回
 *        参考从站的时间（模型按稳态抽象把偏移重算成「写入值 - 原始计数」）。
 */
void XEtherCATVirtualSlave_adjustDcOffsetNs(XEtherCATVirtualSlave* slave, int32_t deltaNs);

/** @brief 观察：本站收到的、覆盖 0x0900 的写次数（含不支持 DC 的台；测试用）。 */
uint32_t XEtherCATVirtualSlave_dcLatchWrites(const XEtherCATVirtualSlave* slave);

/** @brief SYNC0 脉冲计数（惰性计算：按当前本地 DC 时间与起始时间/周期推算）。 */
uint32_t XEtherCATVirtualSlave_sync0Count(const XEtherCATVirtualSlave* slave);

/**
 * @brief SYNC1 脉冲计数（惰性计算；规则同 SYNC0）。
 * @note  真机口径：SYNC1 激活而周期为 0 时跟随 SYNC0（用 SYNC0 周期推算）。
 */
uint32_t XEtherCATVirtualSlave_sync1Count(const XEtherCATVirtualSlave* slave);

/* ==================== 虚拟端口回调 ==================== */

/**
 * @brief 处理一帧请求并生成应答（签名匹配 XEtherCATPortVirtualSlaveFn）。
 * @param user XEtherCATVirtualSlave*。
 * @param frame 请求帧。
 * @param len 请求帧长。
 * @param response 应答缓冲。
 * @param cap 应答容量。
 * @return 应答帧长；参数非法/帧非法返回 0。
 */
uint32_t XEtherCATVirtualSlave_exchange(void* user, const uint8_t* frame, uint32_t len,
                                    uint8_t* response, uint32_t cap);

#endif

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_VIRTUAL_SLAVE_H */
