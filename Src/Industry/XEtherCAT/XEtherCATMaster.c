/**
 * @file       XEtherCATMaster.c
 * @brief      EtherCAT 主站状态机/CoE/周期数据实现。
 */
#include "XEtherCATMaster.h"
#include "XEtherCATFrame.h"
#include "XEtherCATSii.h"
#include "XEtherCATDiag.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_MASTER_ON

#include "XMemory.h"
#include "XDateTime.h"
#include "XPrintf.h"
#include "XObject.h"
#include "XStringUtils.h"
#include <string.h>

/* ==================== 内部常量 ==================== */

/** @brief 配置阶段。 */
enum {
    XETHERCAT_PHASE_IDLE = 0,
    XETHERCAT_PHASE_RESET_ALL,
    XETHERCAT_PHASE_SCAN,
    XETHERCAT_PHASE_READ_INFO1,
    XETHERCAT_PHASE_READ_INFO2,
    XETHERCAT_PHASE_ASSIGN_ADDR,
    XETHERCAT_PHASE_EEPROM_MASTER0,
    XETHERCAT_PHASE_EEPROM_MASTER1,
    XETHERCAT_PHASE_SII_IDENTITY,
    XETHERCAT_PHASE_MAILBOX0,
    XETHERCAT_PHASE_MAILBOX1,
    XETHERCAT_PHASE_EEPROM_PDI,
    XETHERCAT_PHASE_PREOP,
    XETHERCAT_PHASE_WAIT_PREOP,
    XETHERCAT_PHASE_PDO_CHECK,
    XETHERCAT_PHASE_DC_ROUND,
    XETHERCAT_PHASE_SM2,
    XETHERCAT_PHASE_WD_PDI,
    XETHERCAT_PHASE_WD_SM,
    XETHERCAT_PHASE_SM3,
    XETHERCAT_PHASE_FMMU_OUT,
    XETHERCAT_PHASE_FMMU_IN,
    XETHERCAT_PHASE_SAFEOP,
    XETHERCAT_PHASE_WAIT_SAFEOP,
    XETHERCAT_PHASE_SYNC,
    XETHERCAT_PHASE_OP_PREROLL,
    XETHERCAT_PHASE_OP,
    XETHERCAT_PHASE_WAIT_OP,
    XETHERCAT_PHASE_RUN,
    XETHERCAT_PHASE_RECOVER,
    XETHERCAT_PHASE_ERROR
};

/** @brief 事务类别。 */
enum {
    XETHERCAT_TX_NONE = 0,
    XETHERCAT_TX_REG_READ,
    XETHERCAT_TX_REG_WRITE,
    XETHERCAT_TX_BROADCAST_WRITE,
    XETHERCAT_TX_MAILBOX_WRITE,
    XETHERCAT_TX_MAILBOX_ABORT,
    XETHERCAT_TX_MAILBOX_POLL,
    XETHERCAT_TX_MAILBOX_READ,
    XETHERCAT_TX_SII_STATUS,
    XETHERCAT_TX_SII_CMD,
    XETHERCAT_TX_SII_DATA,
    XETHERCAT_TX_CYCLE,
    XETHERCAT_TX_PRERUN,
    XETHERCAT_TX_REG_RW,
    XETHERCAT_TX_RECOVER
};

/** @brief 定时器用途。 */
enum {
    XETHERCAT_TIMER_NONE = 0,
    XETHERCAT_TIMER_TX,
    XETHERCAT_TIMER_DELAY,
    XETHERCAT_TIMER_CYCLE
};

/** @brief SDO 子阶段。 */
enum {
    XETHERCAT_SDO_WRITE = 0,
    XETHERCAT_SDO_POLL,
    XETHERCAT_SDO_READ
};

/** @brief 启动期 PDO 核对子步骤（配置态 SDO 一步一帧推进）。 */
enum {
    XETHERCAT_PDO_STEP_NSM = 0,     /**< 读 0x1C00:0（SM 个数）。 */
    XETHERCAT_PDO_STEP_SM2_TYPE,    /**< 读 0x1C00:3（SM2 通信类型）。 */
    XETHERCAT_PDO_STEP_SM3_TYPE,    /**< 读 0x1C00:4（SM3 通信类型）。 */
    XETHERCAT_PDO_STEP_ASSIGN_COUNT,/**< 读 0x1C12:0 / 0x1C13:0（PDO 个数）。 */
    XETHERCAT_PDO_STEP_ASSIGN_INDEX,/**< 读 0x1C12:n / 0x1C13:n（PDO 索引）。 */
    XETHERCAT_PDO_STEP_MAP_COUNT,   /**< 读 PDO 索引:0（映射条目数）。 */
    XETHERCAT_PDO_STEP_MAP_ENTRY,   /**< 读 PDO 索引:n（映射值 u32）。 */
    XETHERCAT_PDO_STEP_DONE         /**< 序列结束（下一步由 PdoFinish 推进）。 */
};

/** @brief 0x1C12/0x1C13 分配表最多读 4 个 PDO；单个 PDO 最多读 16 个条目。 */
#define XETHERCAT_PDO_ASSIGN_MAX 4u
#define XETHERCAT_PDO_ENTRY_MAX 16u

/**
 * @brief DC 轮子步骤（每步一帧；MASTER_TIME 与第一台 DELAY 是不发帧的内部步）。
 * @details 广播步骤（CLEAR 系列与 LATCH）不做 WKC 硬判，只走超时/重发（施工单订正 2）；
 *          逐台步骤（SLAVE_A 起）要求 WKC == 1。
 */
enum {
    XETHERCAT_DC_STEP_CLEAR_ACT = 0, /**< BWR 0x0981 = 0。 */
    XETHERCAT_DC_STEP_CLEAR_TIME,    /**< BWR 0x0910 起 4 字节清零。 */
    XETHERCAT_DC_STEP_CLEAR_OFFSET,  /**< BWR 0x0920 起 12 字节清零（含 0x0928）。 */
    XETHERCAT_DC_STEP_CLEAR_SPEED,   /**< BWR 0x0930 = 0x1000。 */
    XETHERCAT_DC_STEP_CLEAR_FILTER,  /**< BWR 0x0934 = 0x0C04。 */
    XETHERCAT_DC_STEP_LATCH,         /**< BWR 0x0900：所有从站锁存接收时间。 */
    XETHERCAT_DC_STEP_MASTER_TIME,   /**< 锁存后取主站参考时间 M（不发帧）。 */
    XETHERCAT_DC_STEP_SLAVE_A,       /**< 逐台 FPRD 0x0900 → A。 */
    XETHERCAT_DC_STEP_SLAVE_SYSTIME, /**< 逐台 FPRD 0x0918 → t1。 */
    XETHERCAT_DC_STEP_SLAVE_OFFSET,  /**< 逐台 FPWR 0x0920 = M - t1。 */
    XETHERCAT_DC_STEP_SLAVE_B,       /**< 逐台 FPRD 0x0904 → R（端口 1）。 */
    XETHERCAT_DC_STEP_SLAVE_C,       /**< 逐台 FPRD 0x0908（模型恒 0）。 */
    XETHERCAT_DC_STEP_SLAVE_D,       /**< 逐台 FPRD 0x090C（模型恒 0）。 */
    XETHERCAT_DC_STEP_SLAVE_DELAY,   /**< 逐台 FPWR 0x0928 = pdelay（第一台不写）。 */
    XETHERCAT_DC_STEP_DONE           /**< 收口（不发帧）。 */
};

/** @brief SYNC 激活子步骤（照 ecx_dcsync0 / ecx_dcsync01）。 */
enum {
    XETHERCAT_SYNC_STEP_DEACT = 0,  /**< FPWR 0x0981 = 0（先停周期单元）。 */
    XETHERCAT_SYNC_STEP_CUC,        /**< FPWR 0x0980 = AssignActivate 低字节。 */
    XETHERCAT_SYNC_STEP_TIME,       /**< FPRD 0x0910 → 本地时间 t1。 */
    XETHERCAT_SYNC_STEP_START,      /**< FPWR 0x0990 = 起始时间（整周期向上取整）。 */
    XETHERCAT_SYNC_STEP_CYCLE0,     /**< FPWR 0x09A0 = SYNC0 周期。 */
    XETHERCAT_SYNC_STEP_CYCLE1,     /**< FPWR 0x09A4 = SYNC1 周期（仅 SYNC1 位）。 */
    XETHERCAT_SYNC_STEP_ACT,        /**< FPWR 0x0981 = AssignActivate 高字节。 */
    XETHERCAT_SYNC_STEP_DONE        /**< 收口（不发帧）。 */
};

/** @brief SYNC0 首次触发相对本地时间的前置量（SOEM SyncDelay = 100ms）。 */
#define XETHERCAT_DC_SYNC_DELAY_NS 100000000ULL

/** @brief 异步寄存器读写单次最大字节数（XEtherCATRegResult.m_data 容量）。 */
#define XETHERCAT_REG_MAX_LEN 64u
/** @brief 异步寄存器读写缺省超时（毫秒）。 */
#define XETHERCAT_REG_TIMEOUT_DEF_MS 200u
/** @brief 看门狗寄存器缺省分频：每拍 100 µs ⇒ 毫秒数 × 10 拍。 */
#define XETHERCAT_WD_TICKS_PER_MS 10u
/** @brief 看门狗触发使能位（SM2 控制字节 bit6，Beckhoff Section I §13.1）。 */
#define XETHERCAT_SM_CONTROL_WD_TRIGGER 0x40u

/**
 * @brief 掉线恢复子阶段（每步最多一帧；等待步骤按 XETHERCAT_STATE_POLL_MS 轮询）。
 * @details 顺序照 SOEM ecx_reconfig_slave（ec_config.c 1683~1735 行）并按施工单
 *          订正 3/5 补 DC 重做与 EEPROM 归 PDI：先按位置写回站地址（断电重启
 *          过的从站站地址已清零，不先写回后面什么都访问不到）。
 */
enum {
    XETHERCAT_REC_POLL = 0,     /**< 轮转读全部从站 AL 状态（一帧一台）。 */
    XETHERCAT_REC_DECIDE,       /**< 判定哪些从站需要重配（含自动恢复退避）。 */
    XETHERCAT_REC_ADDR,         /**< APWR 0x0010：写回站地址。 */
    XETHERCAT_REC_INIT,         /**< FPWR AL 控制 = INIT。 */
    XETHERCAT_REC_WAIT_INIT,    /**< 轮询 AL 状态直到 INIT。 */
    XETHERCAT_REC_SM0,          /**< 写 SM0。 */
    XETHERCAT_REC_SM1,          /**< 写 SM1。 */
    XETHERCAT_REC_EEPROM_PDI,   /**< FPWR 0x0500 = 1：EEPROM 归 PDI。 */
    XETHERCAT_REC_PREOP,        /**< FPWR AL 控制 = PREOP。 */
    XETHERCAT_REC_WAIT_PREOP,   /**< 轮询 AL 状态直到 PREOP。 */
    XETHERCAT_REC_DC_LATCH,     /**< BWR 0x0900：全网锁存接收时间。 */
    XETHERCAT_REC_DC_REF,       /**< FPRD 参考时钟从站 0x0918（16 字节）。 */
    XETHERCAT_REC_DC_SELF,      /**< FPRD 本台 0x0918（8 字节）。 */
    XETHERCAT_REC_DC_OFFSET,    /**< FPWR 0x0920：系统时间偏移。 */
    XETHERCAT_REC_DC_DELAY,     /**< FPWR 0x0928：传播延时（参考时钟从站不写）。 */
    XETHERCAT_REC_DC_FILTER,    /**< FPWR 0x0930 = 0x1000：滤波器复位。 */
    XETHERCAT_REC_WD_PDI,       /**< FPWR 0x0410：PDI 看门狗（0 = 跳过）。 */
    XETHERCAT_REC_WD_SM,        /**< FPWR 0x0420：过程数据看门狗（0 = 关闭）。 */
    XETHERCAT_REC_SM2,          /**< 写 SM2（带看门狗触发位）。 */
    XETHERCAT_REC_SM3,          /**< 写 SM3。 */
    XETHERCAT_REC_FMMU0,        /**< 写 FMMU0。 */
    XETHERCAT_REC_FMMU1,        /**< 写 FMMU1。 */
    XETHERCAT_REC_SYNC,         /**< 按配置激活 SYNC（借用主站 SYNC 序列）。 */
    XETHERCAT_REC_SAFEOP,       /**< FPWR AL 控制 = SAFEOP。 */
    XETHERCAT_REC_WAIT_SAFEOP,  /**< 轮询 AL 状态直到 SAFEOP。 */
    XETHERCAT_REC_PRERUN,       /**< 发一拍过程数据（WKC 必须等于期望值）。 */
    XETHERCAT_REC_OP_REQ,       /**< 逐台请求 OP。 */
    XETHERCAT_REC_OP_WAIT,      /**< 轮询 AL 状态直到 OP。 */
    XETHERCAT_REC_DONE,         /**< 收口：恢复周期与 Operational。 */
    XETHERCAT_REC_START,        /**< 放弃在途事务后先等一拍再轮读（让端口空出来）。 */
    XETHERCAT_REC_RETRY         /**< 自动恢复失败后的延时重试。 */
};

/** @brief SII 子阶段（每进入一个阶段只做一件事：发一帧或分析刚到的数据）。 */
enum {
    XETHERCAT_SII_STATUS = 0,   /**< 发状态读（命令前等就绪 / 忙等后重读）。 */
    XETHERCAT_SII_STATUS_CHECK, /**< 状态已读：判定忙/错误位/就绪。 */
    XETHERCAT_SII_CMD,          /**< 发 EEPROM 读命令（6 字节）。 */
    XETHERCAT_SII_CMD_WAIT,     /**< 读命令已发：发状态读（NACK 判定前）。 */
    XETHERCAT_SII_CMD_CHECK,    /**< 命令后状态已读：判定 NACK/就绪。 */
    XETHERCAT_SII_DATA,         /**< 发数据读（4/8 字节）。 */
    XETHERCAT_SII_DATA_CHECK    /**< 数据已读：累计字并推进。 */
};

/** @brief 事务最大重发次数。 */
#define XETHERCAT_TX_RETRY_MAX 2u
/** @brief 状态轮询最大次数（按 XETHERCAT_STATE_POLL_MS 节拍）。 */
#define XETHERCAT_STATE_POLL_MAX 200u
/** @brief SDO 轮询间隔（毫秒）。 */
#define XETHERCAT_SDO_POLL_MS 2u
/** @brief 周期过程数据最大字节（输出+输入）。 */
#define XETHERCAT_MAX_PROCESS_BYTES (XETHERCAT_MAX_IMAGE_BYTES * 2u)
/** @brief SII 忙等重试间隔（毫秒）。 */
#define XETHERCAT_SII_POLL_MS 1u
/** @brief SII NACK 重试前的延时（毫秒）。 */
#define XETHERCAT_SII_RETRY_DELAY_MS 1u
/** @brief SII NACK 最大尝试次数（含首次）。 */
#define XETHERCAT_SII_RETRY_MAX 3u
/** @brief SII 缺省总超时（毫秒）。 */
#define XETHERCAT_SII_TIMEOUT_DEF_MS 1000u

struct XEtherCATMasterSdoReq {
    uint32_t m_reqId;
    uint16_t m_index;
    uint16_t m_slaveIndex;
    uint8_t m_subIndex;
    uint8_t m_isWrite;
    uint8_t m_configMode; /**< 1 = 启动期配置态请求（内部驱动 PDO 核对）。 */
    uint8_t m_reserved;
    uint32_t m_len;
    uint32_t m_timeoutMs;
    uint8_t m_data[XETHERCAT_MAX_SDO_BYTES];
};

/** @brief 一条异步寄存器读写请求（实现私有）。 */
struct XEtherCATMasterRegReq {
    uint32_t m_reqId;           /**< 请求号。 */
    uint16_t m_slaveIndex;      /**< 目标从站下标。 */
    uint16_t m_ado;             /**< 寄存器偏移。 */
    uint16_t m_len;             /**< 字节数（1~64）。 */
    uint16_t m_timeoutMs;       /**< 超时（毫秒）。 */
    uint8_t  m_isWrite;         /**< 1 = 写。 */
    uint8_t  m_errorCounters;   /**< 1 = 错误计数器便捷读（完成后解进每台槽位）。 */
    uint8_t  m_reserved[2];     /**< 对齐。 */
    uint8_t  m_data[XETHERCAT_REG_MAX_LEN]; /**< 写数据副本。 */
};

/* ==================== 小助手 ==================== */

static uint32_t xethercatMasterNowMs(void)
{
    return (uint32_t)XDateTime_currentMSecsSinceEpoch();
}

/** @brief 读 64 位小端（DC 的 0x0918/0x0920/0x0990 是 64 位值）。 */
static uint64_t xethercatMasterReadU64(const uint8_t* p)
{
    return (uint64_t)XEtherCAT_readU32(p) | ((uint64_t)XEtherCAT_readU32(p + 4u) << 32);
}

/** @brief 写 64 位小端。 */
static void xethercatMasterWriteU64(uint8_t* p, uint64_t v)
{
    XEtherCAT_writeU32(p + 0u, (uint32_t)(v & 0xFFFFFFFFu));
    XEtherCAT_writeU32(p + 4u, (uint32_t)((v >> 32) & 0xFFFFFFFFu));
}

static void xethercatMasterSetError(XEtherCATMaster* self, XEtherCATError code, const char* text)
{
    if (!self) return;
    self->m_lastError = code;
    if (text) {
        size_t n = strlen(text);
        if (n >= sizeof(self->m_lastErrorText)) n = sizeof(self->m_lastErrorText) - 1u;
        memcpy(self->m_lastErrorText, text, n);
        self->m_lastErrorText[n] = '\0';
    } else {
        self->m_lastErrorText[0] = '\0';
    }
    self->m_state = XEtherCATMasterState_Error;
    self->m_phase = XETHERCAT_PHASE_ERROR;
    if (self->m_txTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_txTimer);
        self->m_txTimer = XTIMER_INVALID_ID;
    }
    if (self->m_cycleTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_cycleTimer);
        self->m_cycleTimer = XTIMER_INVALID_ID;
    }
    self->m_txOutstanding = 0u;
    self->m_timerMode = XETHERCAT_TIMER_NONE;
    self->m_recoverActive = 0u;
    self->m_recoverAuto = 0u;
    XEtherCATMaster_errorOccurred_signal(self);
    XEtherCATMaster_stateChanged_signal(self);
}

static void xethercatMasterSetState(XEtherCATMaster* self, XEtherCATMasterState state)
{
    if (!self || self->m_state == state) return;
    self->m_state = state;
    XEtherCATMaster_stateChanged_signal(self);
}

static bool xethercatMasterSendFrame(XEtherCATMaster* self, uint8_t command, uint16_t adp,
                                 uint16_t ado, const uint8_t* data, uint16_t len,
                                 int txKind, bool copyData)
{
    XEtherCATFrameBuilder builder;
    uint8_t frame[XETHERCAT_MAX_FRAME_LEN];
    uint32_t frameLen = 0u;
    uint8_t index;
    XEtherCATPort* port;

    if (!self || !self->m_port) return false;
    port = self->m_port;
    if (!XEtherCATPort_isOpen(port)) return false;
    index = (uint8_t)(self->m_txIndexCounter++);
    if (!XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame),
                                XEtherCATPort_destinationMac(port),
                                XEtherCATPort_sourceMac(port)))
        return false;
    if (!XEtherCATFrameBuilder_addDatagram(&builder, command, index, adp, ado,
                                       data, len, NULL))
        return false;
    if (!XEtherCATFrameBuilder_finish(&builder, &frameLen))
        return false;

    self->m_txCommand = command;
    self->m_txIndex = index;
    self->m_txAdp = adp;
    self->m_txAdo = ado;
    self->m_txLen = len;
    self->m_txKind = (uint8_t)txKind;
    if (copyData && data && len > 0u) {
        if (len > sizeof(self->m_txData)) return false;
        memcpy(self->m_txData, data, len);
    }
    self->m_txOutstanding = 1u;
    if (!XEtherCATPort_sendFrame(port, frame, frameLen)) {
        self->m_txOutstanding = 0u;
        return false;
    }
    return true;
}

static void xethercatMasterArmTimer(XEtherCATMaster* self, uint32_t ms, int mode)
{
    XTimerId id;
    if (!self) return;
    if (self->m_txTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_txTimer);
        self->m_txTimer = XTIMER_INVALID_ID;
    }
    self->m_timerMode = mode;
    id = XObject_startTimer((XObject*)self, ms, XTimerType_PreciseTimer);
    if (id == XTIMER_INVALID_ID) {
        self->m_timerMode = XETHERCAT_TIMER_NONE;
        xethercatMasterSetError(self, XEtherCATError_Timeout, "无法启动事务定时器");
        return;
    }
    self->m_txTimer = id;
}

static void xethercatMasterFillSm(uint8_t out[8], uint16_t start, uint16_t len,
                              uint8_t control)
{
    memset(out, 0, 8u);
    XEtherCAT_writeU16(out + 0u, start);
    XEtherCAT_writeU16(out + 2u, len);
    out[4] = control;
    out[5] = 0u;
    out[6] = 1u; /* activate */
    out[7] = 0u; /* PDI control */
}

static void xethercatMasterFillFmmu(uint8_t out[16], uint32_t logStart, uint16_t logLen,
                                uint16_t physStart, uint8_t type)
{
    memset(out, 0, 16u);
    XEtherCAT_writeU32(out + 0u, logStart);
    XEtherCAT_writeU16(out + 4u, logLen);
    out[6] = 0u;                       /* logical start bit */
    out[7] = (uint8_t)(logLen * 8u - 1u); /* logical end bit */
    XEtherCAT_writeU16(out + 8u, physStart);
    out[10] = 0u;                      /* physical start bit */
    out[11] = type;                    /* 1 = input(read), 2 = output(write) */
    out[12] = 1u;                      /* activate */
}

/**
 * @brief 毫秒 → 看门狗拍数（缺省分频 100 µs/拍 ⇒ ×10；u16 饱和）。
 * @details 真机 0x0400:0x0401 的缺省分频 0x09C2 = 2498 对应 100 µs/拍
 *          （tWD_Div = (WD_DIV + 2) × 40ns ≈ 100µs，Beckhoff Section I §13）。
 */
static uint16_t xethercatMasterWatchdogTicks(uint32_t ms)
{
    uint32_t ticks = ms * XETHERCAT_WD_TICKS_PER_MS;
    return ticks > 0xFFFFu ? (uint16_t)0xFFFFu : (uint16_t)ticks;
}

/**
 * @brief 取某从站实际采用的静态配置。
 * @details 一条线式拓扑上同型号从站通常共用一份配置：m_setupCount == 1 时
 *          所有从站都用第 0 条；有多份配置时取该从站按 SII 身份选中的那一条
 *          （m_slaves[i].m_setupIndex）。扫描后到身份读回之前，m_setupIndex
 *          先按从站下标预置，供写站地址阶段使用；SII 身份读回后覆盖为
 *          实际选中的配置下标。
 */
static const XEtherCATSlaveSetup* xethercatMasterSetupOf(const XEtherCATMaster* self,
                                                         uint16_t slaveIndex)
{
    uint16_t index;
    if (!self || self->m_setupCount <= 0) return NULL;
    if (self->m_setupCount == 1) return &self->m_setups[0];
    if (slaveIndex >= self->m_slaveCount) return NULL;
    index = self->m_slaves[slaveIndex].m_setupIndex;
    if (index >= (uint16_t)self->m_setupCount)
        index = (uint16_t)(self->m_setupCount - 1);
    return &self->m_setups[index];
}

/**
 * @brief 取某从站实际使用的邮箱窗口（SM0/SM1 编程与 SDO 访问同源）。
 * @details 选了「SM0/SM1 按 SII 固定区编程」方案后，邮箱访问必须与写进
 *          SM0/SM1 的地址/长度一致，否则 SDO 报文会落在已激活的 SM 范围外。
 *          规则（SOEM 同款）：
 *          - SM0：SII 字 0x18/0x19 都非 0 时用 SII，否则回落 ESI；
 *          - SM1：SII 字 0x1A 非 0 时地址用 SII；长度字 0x1B 为 0 时长度
 *            借用 SM0 的实际长度（mbx_rl==0 → mbx_rl=mbx_l），地址不回落。
 *          调用方可用 outStart == 0 判断该从站没有可用邮箱。
 */
static void xethercatMasterMailboxOf(const XEtherCATMaster* self, uint16_t slaveIndex,
                                     uint16_t* outStart, uint16_t* outLen,
                                     uint16_t* inStart, uint16_t* inLen)
{
    const XEtherCATSlaveSetup* setup;
    const XEtherCATSlaveInfo* info;
    uint16_t outS = 0u;
    uint16_t outL = 0u;
    uint16_t inS = 0u;
    uint16_t inL = 0u;

    if (outStart) *outStart = 0u;
    if (outLen) *outLen = 0u;
    if (inStart) *inStart = 0u;
    if (inLen) *inLen = 0u;
    if (!self || slaveIndex >= self->m_slaveCount) return;
    setup = xethercatMasterSetupOf(self, slaveIndex);
    if (!setup) return;
    info = &self->m_slaves[slaveIndex];
    outS = setup->m_mailboxOutStart;
    outL = setup->m_mailboxOutLen;
    inS = setup->m_mailboxInStart;
    inL = setup->m_mailboxInLen;
    if (setup->m_hasMailbox) {
        if (info->m_siiMbxOut != 0u && info->m_siiMbxOutLen != 0u) {
            outS = info->m_siiMbxOut;
            outL = info->m_siiMbxOutLen;
        }
        if (info->m_siiMbxIn != 0u) {
            inS = info->m_siiMbxIn;
            /* SOEM：mbx_rl==0 时长度借用 SM0 的实际长度（mbx_l）。 */
            inL = info->m_siiMbxInLen != 0u ? info->m_siiMbxInLen : outL;
        }
    }
    if (outStart) *outStart = outS;
    if (outLen) *outLen = outL;
    if (inStart) *inStart = inS;
    if (inLen) *inLen = inL;
}

/**
 * @brief 取某从站实际会写下的站地址：配置给了固定值就用它，否则位置 + 1。
 * @details 站地址校验（xethercatMasterValidateStationAddresses）与实际下发
 *          （PHASE_ASSIGN_ADDR）必须走同一个取值口径，否则校验通过的地址
 *          可能和真正写下的不一致。
 */
static uint16_t xethercatMasterStationFor(const XEtherCATMaster* self, uint16_t slaveIndex)
{
    const XEtherCATSlaveSetup* setup = xethercatMasterSetupOf(self, slaveIndex);
    return (setup && setup->m_stationAddress != 0u)
               ? setup->m_stationAddress : (uint16_t)(slaveIndex + 1u);
}

/**
 * @brief 自增地址数据报在线上应填的 ADP 值。
 * @details 真实 ESC 在转发时把 ADP 加 1：位置 position 的从站在线上看到
 *          `(uint16_t)(0 - position)`，经过前面 position 台累加后到达本台
 *          正好是 0。主站发 APRD/APWR/APRW 必须用这个线值，不能用位置本身。
 */
static uint16_t xethercatMasterAutoAdp(uint16_t position)
{
    return (uint16_t)(0u - (uint32_t)position);
}

static void xethercatMasterComputeLayout(XEtherCATMaster* self)
{
    uint32_t outOff = 0u;
    uint32_t inOff = 0u;
    uint16_t i;

    if (!self) return;
    for (i = 0u; i < self->m_slaveCount; ++i) {
        const XEtherCATSlaveSetup* setup = xethercatMasterSetupOf(self, i);
        self->m_slaves[i].m_outputOffset = (uint16_t)outOff;
        self->m_slaves[i].m_outputBytes = setup ? setup->m_outputLen : 0u;
        self->m_slaves[i].m_inputOffset = (uint16_t)inOff;
        self->m_slaves[i].m_inputBytes = setup ? setup->m_inputLen : 0u;
        outOff += setup ? setup->m_outputLen : 0u;
        inOff += setup ? setup->m_inputLen : 0u;
    }
    self->m_outputTotal = (uint16_t)(outOff > XETHERCAT_MAX_IMAGE_BYTES
                                     ? XETHERCAT_MAX_IMAGE_BYTES : outOff);
    self->m_inputTotal = (uint16_t)(inOff > XETHERCAT_MAX_IMAGE_BYTES
                                    ? XETHERCAT_MAX_IMAGE_BYTES : inOff);
    self->m_expectedWkc = 0u;
    for (i = 0u; i < self->m_slaveCount; ++i) {
        if (self->m_slaves[i].m_outputBytes > 0u && self->m_slaves[i].m_inputBytes > 0u)
            self->m_expectedWkc = (uint16_t)(self->m_expectedWkc + 3u);
        else if (self->m_slaves[i].m_outputBytes > 0u)
            self->m_expectedWkc = (uint16_t)(self->m_expectedWkc + 2u);
        else if (self->m_slaves[i].m_inputBytes > 0u)
            self->m_expectedWkc = (uint16_t)(self->m_expectedWkc + 1u);
    }
    self->m_layoutReady = 1u;
}

/* ==================== SDO 队列 ==================== */

static void xethercatMasterSdoReset(XEtherCATMaster* self)
{
    if (!self) return;
    self->m_sdoActive = 0u;
    self->m_sdoPhase = XETHERCAT_SDO_WRITE;
    self->m_sdoTotal = 0u;
    self->m_sdoOffset = 0u;
    self->m_sdoToggle = 0u;
    self->m_sdoSegmented = 0u;
    self->m_sdoStarted = 0u;
    self->m_sdoLastBytes = 0u;
    self->m_sdoRxLen = 0u;
    self->m_sdoQueueHead = 0u;
    self->m_sdoQueueTail = 0u;
    self->m_sdoQueueCount = 0u;
    self->m_sdoDeadlineMs = 0u;
    self->m_sdoConfig = 0u;
    self->m_sdoSavedValid = 0u;
    self->m_cfgSdoLen = 0u;
    memset(&self->m_pdoCheck, 0, sizeof(self->m_pdoCheck));
}

static struct XEtherCATMasterSdoReq* xethercatMasterSdoAt(XEtherCATMaster* self, uint16_t index)
{
    struct XEtherCATMasterSdoReq* q;
    if (!self || !self->m_sdoQueue) return NULL;
    q = (struct XEtherCATMasterSdoReq*)self->m_sdoQueue;
    return &q[index];
}

static bool xethercatMasterSdoBeginNext(XEtherCATMaster* self);
static void xethercatMasterConfigSdoDone(XEtherCATMaster* self, int status);
static bool xethercatMasterConfigSdo(XEtherCATMaster* self, int slaveIndex, bool isWrite,
                                     uint16_t index, uint8_t subIndex,
                                     const uint8_t* data, uint32_t len);
static void xethercatMasterPdoCheckBegin(XEtherCATMaster* self);
static void xethercatMasterPdoStep(XEtherCATMaster* self);
static void xethercatMasterPdoBeginDirection(XEtherCATMaster* self, uint8_t dir);
static void xethercatMasterPdoDirectionDone(XEtherCATMaster* self);
static void xethercatMasterPdoNextAssign(XEtherCATMaster* self);
static void xethercatMasterPdoFinish(XEtherCATMaster* self);

/* ---- 分布式时钟（DC）轮 / SYNC 激活 ---- */
static uint64_t xethercatMasterDcClockNow(const XEtherCATMaster* self);
static void xethercatMasterDcBegin(XEtherCATMaster* self);
static void xethercatMasterDcStep(XEtherCATMaster* self);
static void xethercatMasterDcDone(XEtherCATMaster* self, const XEtherCATDatagram* dg);
static bool xethercatMasterDcPerSlave(const XEtherCATMaster* self);
static void xethercatMasterDcFail(XEtherCATMaster* self, const char* detail);
static void xethercatMasterSyncStep(XEtherCATMaster* self);
static void xethercatMasterSyncDone(XEtherCATMaster* self, const XEtherCATDatagram* dg);
static void xethercatMasterAdvanceAfterSafeop(XEtherCATMaster* self);

/* ---- 异步寄存器读写 / 错误计数器 ---- */
static bool xethercatMasterRegEnqueue(XEtherCATMaster* self, int slaveIndex, uint16_t ado,
                                      const uint8_t* data, uint32_t len, uint32_t reqId,
                                      uint32_t timeoutMs, bool isWrite,
                                      bool errorCounters);
static void xethercatMasterRegBeginNext(XEtherCATMaster* self);
static void xethercatMasterRegFinish(XEtherCATMaster* self, int status,
                                     const XEtherCATDatagram* dg);
static void xethercatMasterRegReset(XEtherCATMaster* self);

/* ---- 运行期健壮性：AL 状态监视 / 掉线恢复 ---- */
static void xethercatMasterApplySlaveState(XEtherCATMaster* self, uint16_t index,
                                           bool known, uint16_t status, uint16_t code);
static void xethercatMasterCycleFail(XEtherCATMaster* self, XEtherCATError code,
                                     const char* fallback);
static void xethercatMasterRecoverBegin(XEtherCATMaster* self, bool autoRecover);
static void xethercatMasterRecoverStep(XEtherCATMaster* self);
static void xethercatMasterRecoverOnTxDone(XEtherCATMaster* self, const XEtherCATDatagram* dg);
static void xethercatMasterRecoverOnTimeout(XEtherCATMaster* self);
static void xethercatMasterRecoverFail(XEtherCATMaster* self, const char* detail);
static void xethercatMasterRecoverAbort(XEtherCATMaster* self, uint16_t slave,
                                        const char* detail);
static void xethercatMasterRecoverSyncDone(XEtherCATMaster* self);
static bool xethercatMasterRecoverSend(XEtherCATMaster* self, uint8_t command, uint16_t adp,
                                       uint16_t ado, const uint8_t* data, uint16_t len,
                                       bool copyData);
static uint16_t xethercatMasterWatchdogTicks(uint32_t ms);

static void xethercatMasterEmitSdoResult(XEtherCATMaster* self, int status)
{
    if (!self) return;
    self->m_lastSdo.m_status = status;
    ++self->m_sdoSerial;
    self->m_lastSdo.m_serial = (uint32_t)self->m_sdoSerial;
    XEtherCATMaster_sdoCompleted_signal(self);
}

/**
 * @brief 收口当前 SDO 请求（成功或失败）：区分公开请求与启动期配置态请求。
 * @details 公开请求保持原顺序（清活跃 → 统计 → 发 sdoCompleted → 出队 → 尝试
 *          下一条）；配置态请求（PDO 核对序列）不覆盖公开的 m_lastSdo、不发
 *          sdoCompleted、不计入 SDO 统计，完成后交 xethercatMasterConfigSdoDone
 *          推进内部序列。
 */
static void xethercatMasterSdoFinish(XEtherCATMaster* self, int status)
{
    bool configMode;

    if (!self) return;
    configMode = self->m_sdoConfig != 0u;
    self->m_sdoActive = 0u;
    self->m_sdoConfig = 0u;
    if (configMode) {
        uint32_t n = 0u;
        if (status == (int)XEtherCATError_None) {
            n = self->m_lastSdo.m_len;
            if (n > XETHERCAT_MAX_SDO_BYTES) n = XETHERCAT_MAX_SDO_BYTES;
            if (n > 0u) memcpy(self->m_cfgSdoData, self->m_lastSdo.m_data, n);
        }
        self->m_cfgSdoLen = (uint16_t)n;
        if (self->m_sdoSavedValid) {
            self->m_lastSdo = self->m_sdoSaved;
            self->m_sdoSavedValid = 0u;
        }
        if (self->m_sdoQueueCount > 0u) {
            self->m_sdoQueueHead =
                (uint16_t)((self->m_sdoQueueHead + 1u) % XETHERCAT_SDO_QUEUE_CAP);
            --self->m_sdoQueueCount;
        }
        xethercatMasterConfigSdoDone(self, status);
        xethercatMasterSdoBeginNext(self);
        xethercatMasterRegBeginNext(self);
        return;
    }
    if (status == (int)XEtherCATError_None)
        ++self->m_stats.m_sdoOk;
    else
        ++self->m_stats.m_sdoFail;
    xethercatMasterEmitSdoResult(self, status);
    if (self->m_sdoQueueCount > 0u) {
        self->m_sdoQueueHead = (uint16_t)((self->m_sdoQueueHead + 1u) % XETHERCAT_SDO_QUEUE_CAP);
        --self->m_sdoQueueCount;
    }
    xethercatMasterSdoBeginNext(self);
    xethercatMasterRegBeginNext(self);
}

static void xethercatMasterSdoFail(XEtherCATMaster* self, int status)
{
    struct XEtherCATMasterSdoReq* req;
    if (!self) return;
    req = xethercatMasterSdoAt(self, self->m_sdoQueueHead);
    if (req) {
        self->m_lastSdo.m_reqId = req->m_reqId;
        self->m_lastSdo.m_index = req->m_index;
        self->m_lastSdo.m_subIndex = req->m_subIndex;
        self->m_lastSdo.m_isWrite = req->m_isWrite;
        self->m_lastSdo.m_slaveIndex = req->m_slaveIndex;
        self->m_lastSdo.m_len = 0u;
    }
    self->m_lastSdo.m_status = status;
    xethercatMasterSdoFinish(self, status);
}

static bool xethercatMasterSdoSendRequest(XEtherCATMaster* self)
{
    struct XEtherCATMasterSdoReq* req;
    uint16_t slave;
    uint16_t mbxStart;
    uint16_t mbxCap;
    uint16_t payloadLen;
    uint16_t totalLen;
    uint8_t command;
    uint8_t counter;
    uint8_t mbx[XETHERCAT_MAX_MAILBOX];

    if (!self || !self->m_sdoActive) return false;
    req = xethercatMasterSdoAt(self, self->m_sdoQueueHead);
    if (!req) return false;
    slave = req->m_slaveIndex;
    if (slave >= self->m_slaveCount) return false;
    /* 与 SM0 编程同源（SII 固定区优先 / ESI 回落）。 */
    xethercatMasterMailboxOf(self, slave, &mbxStart, &mbxCap, NULL, NULL);
    if (mbxCap == 0u || mbxCap > XETHERCAT_MAX_MAILBOX) mbxCap = XETHERCAT_MAX_MAILBOX;
    if (mbxStart == 0u || mbxCap < 12u) return false;

    memset(mbx, 0, sizeof(mbx));
    if (self->m_sdoSegmented && self->m_sdoStarted) {
        /* 后续分段：上传段请求保留 index/sub（SOEM 同款 10 字节）；下载段
         * 请求按 CiA301 只有 CoE2+cmd1+data（长度 3+chunk）。 */
        if (req->m_isWrite) {
            uint16_t remain = (uint16_t)(self->m_sdoTotal - self->m_sdoOffset);
            uint16_t cap = mbxCap > 9u ? (uint16_t)(mbxCap - 9u) : 0u;
            uint16_t chunk;
            bool last;
            if (cap == 0u) return false;
            chunk = remain > cap ? cap : remain;
            last = chunk >= remain;
            command = (uint8_t)((last ? XETHERCAT_SDO_LAST_SEGMENT
                                     : (uint8_t)XEtherCATSdoCommand_DownloadSegment) |
                                self->m_sdoToggle);
            if (last && chunk < 7u) {
                /* 最后一段不足 7 字节：邮箱长度取 10，空字节数写进 bit1~3。 */
                payloadLen = 10u;
                command = (uint8_t)(command |
                                    ((7u - chunk) << XETHERCAT_SDO_UNUSED_SHIFT));
            } else {
                payloadLen = (uint16_t)(3u + chunk);
            }
            self->m_sdoLastBytes = chunk;
            memcpy(mbx + 9u, req->m_data + self->m_sdoOffset, chunk);
        } else {
            command = (uint8_t)((uint8_t)XEtherCATSdoCommand_UploadSegment |
                                self->m_sdoToggle);
            payloadLen = 10u;
            self->m_sdoLastBytes = 0u;
            XEtherCAT_writeU16(mbx + 9u, req->m_index);
            mbx[11] = req->m_subIndex;
        }
    } else if (req->m_isWrite) {
        if (req->m_len <= 4u) {
            uint8_t n = (uint8_t)(req->m_len ? req->m_len : 1u);
            command = (uint8_t)((uint8_t)XEtherCATSdoCommand_DownloadExpedited |
                                (uint8_t)(((4u - n) & 0x03u) << 2));
            payloadLen = 10u;
            memcpy(mbx + 12u, req->m_data, n);
        } else {
            /* 正常下载发起：数据区 = [总长 u32][首段]，首段按 SM0 容量分片
             * （SOEM ec_coe.c：maxdata = mbx_l - 0x10）。 */
            uint16_t cap = mbxCap > 16u ? (uint16_t)(mbxCap - 16u) : 0u;
            uint16_t first;
            if (cap == 0u) return false;
            first = req->m_len > (uint32_t)cap ? cap : (uint16_t)req->m_len;
            command = (uint8_t)XEtherCATSdoCommand_DownloadInit;
            payloadLen = (uint16_t)(10u + first);
            self->m_sdoTotal = (uint16_t)req->m_len;
            self->m_sdoOffset = 0u;
            self->m_sdoToggle = 0u;
            self->m_sdoSegmented = 1u;
            self->m_sdoStarted = 0u;
            self->m_sdoLastBytes = first;
            XEtherCAT_writeU32(mbx + 12u, req->m_len);
            memcpy(mbx + 16u, req->m_data, first);
        }
    } else {
        command = (uint8_t)XEtherCATSdoCommand_UploadRequest;
        payloadLen = 10u;
        self->m_sdoSegmented = 0u;
        self->m_sdoStarted = 0u;
    }

    totalLen = (uint16_t)(XETHERCAT_MBX_HEADER_LEN + payloadLen);
    if (totalLen > mbxCap || totalLen > sizeof(mbx)) return false;

    XEtherCAT_writeU16(mbx + 0u, payloadLen);
    XEtherCAT_writeU16(mbx + 2u, 0u);
    mbx[4] = 0u;
    counter = (uint8_t)(self->m_sdoCounter & 0x0Fu);
    ++self->m_sdoCounter;
    mbx[5] = (uint8_t)(XETHERCAT_MBXT_COE |
                       (uint8_t)(counter << XETHERCAT_MBX_TYPE_COUNTER_SHIFT));
    XEtherCAT_writeU16(mbx + 6u,
                   (uint16_t)((uint16_t)XEtherCATCoeService_SdoRequest << 12));
    mbx[8] = command;
    if (!(self->m_sdoSegmented && self->m_sdoStarted && req->m_isWrite)) {
        /* 发起/expedited/上传段请求都带 index/sub。 */
        XEtherCAT_writeU16(mbx + 9u, req->m_index);
        mbx[11] = req->m_subIndex;
    }

    if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                              self->m_slaves[slave].m_stationAddress,
                              mbxStart, mbx, totalLen,
                              XETHERCAT_TX_MAILBOX_WRITE, true))
        return false;
    xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
    return true;
}

static bool xethercatMasterSdoSendPoll(XEtherCATMaster* self)
{
    struct XEtherCATMasterSdoReq* req;
    if (!self || !self->m_sdoActive) return false;
    req = xethercatMasterSdoAt(self, self->m_sdoQueueHead);
    if (!req) return false;
    self->m_sdoPhase = XETHERCAT_SDO_POLL;
    if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPRD,
                              self->m_slaves[req->m_slaveIndex].m_stationAddress,
                              (uint16_t)XEtherCATReg_Sm1Status, NULL, 1u,
                              XETHERCAT_TX_MAILBOX_POLL, false))
        return false;
    xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
    return true;
}

static bool xethercatMasterSdoSendRead(XEtherCATMaster* self)
{
    struct XEtherCATMasterSdoReq* req;
    uint16_t inStart;
    uint16_t inLen;
    if (!self || !self->m_sdoActive) return false;
    req = xethercatMasterSdoAt(self, self->m_sdoQueueHead);
    if (!req) return false;
    /* 与 SM1 编程同源（SII 固定区优先 / ESI 回落）。 */
    xethercatMasterMailboxOf(self, req->m_slaveIndex, NULL, NULL, &inStart, &inLen);
    if (inLen == 0u || inLen > XETHERCAT_MAX_MAILBOX) inLen = XETHERCAT_MAX_MAILBOX;
    self->m_sdoPhase = XETHERCAT_SDO_READ;
    if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPRD,
                              self->m_slaves[req->m_slaveIndex].m_stationAddress,
                              inStart, NULL, inLen,
                              XETHERCAT_TX_MAILBOX_READ, false))
        return false;
    xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
    return true;
}

/**
 * @brief 发一帧 SDO 中止（命令 0x80）。
 * @details 布局照 SOES esc_coe.c 的 SDO_abort：CoE 头 2 + 命令 1 + 索引 2 +
 *          子索引 1 + 中止码 4（中止码紧跟子索引，无填充），邮箱数据长度 10。
 *          这是尽力而为的收尾帧：发送失败也不影响调用方按 SDO 失败收口。
 */
static bool xethercatMasterSdoSendAbort(XEtherCATMaster* self, uint32_t abortCode)
{
    struct XEtherCATMasterSdoReq* req;
    uint16_t mbxStart;
    uint16_t mbxCap;
    uint8_t counter;
    uint8_t mbx[XETHERCAT_MAX_MAILBOX];

    if (!self || !self->m_sdoActive) return false;
    req = xethercatMasterSdoAt(self, self->m_sdoQueueHead);
    if (!req || req->m_slaveIndex >= self->m_slaveCount) return false;
    xethercatMasterMailboxOf(self, req->m_slaveIndex, &mbxStart, &mbxCap, NULL, NULL);
    if (mbxCap > XETHERCAT_MAX_MAILBOX) mbxCap = XETHERCAT_MAX_MAILBOX;
    if (mbxStart == 0u || mbxCap < 16u) return false;

    memset(mbx, 0, sizeof(mbx));
    XEtherCAT_writeU16(mbx + 0u, 10u);
    XEtherCAT_writeU16(mbx + 2u, 0u);
    mbx[4] = 0u;
    counter = (uint8_t)(self->m_sdoCounter & 0x0Fu);
    ++self->m_sdoCounter;
    mbx[5] = (uint8_t)(XETHERCAT_MBXT_COE |
                       (uint8_t)(counter << XETHERCAT_MBX_TYPE_COUNTER_SHIFT));
    XEtherCAT_writeU16(mbx + 6u,
                       (uint16_t)((uint16_t)XEtherCATCoeService_SdoRequest << 12));
    mbx[8] = (uint8_t)XEtherCATSdoCommand_Abort;
    XEtherCAT_writeU16(mbx + 9u, req->m_index);
    mbx[11] = req->m_subIndex;
    XEtherCAT_writeU32(mbx + 12u, abortCode);
    if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                                  self->m_slaves[req->m_slaveIndex].m_stationAddress,
                                  mbxStart, mbx, 16u,
                                  XETHERCAT_TX_MAILBOX_ABORT, true))
        return false;
    xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
    return true;
}

/**
 * @brief 主站判出的 SDO 协议错误：填中止码、尽力发中止帧，再按 Sdo 收口。
 * @param abortCode 主站发出的中止码（0x05030000 翻转位 / 0x05040001 其它）。
 */
static void xethercatMasterSdoProtocolError(XEtherCATMaster* self, uint32_t abortCode)
{
    if (!self) return;
    self->m_lastSdo.m_abortCode = abortCode;
    self->m_lastSdo.m_len = 0u;
    (void)xethercatMasterSdoSendAbort(self, abortCode);
    xethercatMasterSdoFinish(self, XEtherCATError_Sdo);
}

static bool xethercatMasterSdoBeginNext(XEtherCATMaster* self)
{
    struct XEtherCATMasterSdoReq* req;

    if (!self || self->m_sdoActive || self->m_sdoQueueCount == 0u)
        return false;
    /* 恢复期间不启动任何新事务：恢复状态机会把在途帧当成 AL 轮读的应答
     * 消费掉，SDO 会永远完不成、m_sdoActive 卡 1（恢复后周期也被挡住）。
     * 排队的公开 SDO 保持排队，恢复成功后在第一个成功周期里再启动。 */
    if (self->m_recoverActive != 0u) return false;
    /* SII 读取期间让路：SII 是主站主动事务，SDO 队列等它结束后再走。 */
    if (self->m_siiActive) return false;
    if (self->m_txOutstanding) return false;
    req = xethercatMasterSdoAt(self, self->m_sdoQueueHead);
    if (!req) return false;
    if (req->m_slaveIndex >= self->m_slaveCount) return false;
    /* 公开请求只在 OP 后执行；配置态请求（启动期 PDO 核对）在第一轮配置
     * 期间执行，但主站已进 Error 时一律不再启动。 */
    if (req->m_configMode) {
        if (self->m_state != XEtherCATMasterState_Scanning &&
            self->m_state != XEtherCATMasterState_Configuring)
            return false;
    } else if (self->m_state != XEtherCATMasterState_Operational) {
        return false;
    }
    {
        uint16_t mbxStart = 0u;
        xethercatMasterMailboxOf(self, req->m_slaveIndex, &mbxStart, NULL, NULL, NULL);
        if (mbxStart == 0u) return false;
    }

    self->m_sdoConfig = req->m_configMode;
    if (self->m_sdoConfig) {
        /* 暂存公开结果：配置态 SDO 不覆盖 m_lastSdo（完成后恢复）。 */
        self->m_sdoSaved = self->m_lastSdo;
        self->m_sdoSavedValid = 1u;
        self->m_cfgSdoLen = 0u;
    } else {
        self->m_sdoSavedValid = 0u;
    }
    self->m_sdoActive = 1u;
    self->m_sdoPhase = XETHERCAT_SDO_WRITE;
    self->m_sdoTotal = (uint16_t)(req->m_isWrite ? req->m_len : 0u);
    self->m_sdoOffset = 0u;
    self->m_sdoToggle = 0u;
    self->m_sdoSegmented = 0u;
    self->m_sdoStarted = 0u;
    self->m_sdoLastBytes = 0u;
    self->m_sdoRxLen = 0u;
    self->m_sdoTimeoutMs = req->m_timeoutMs ? req->m_timeoutMs : 200u;
    self->m_sdoDeadlineMs = xethercatMasterNowMs() + self->m_sdoTimeoutMs;
    memset(&self->m_lastSdo, 0, sizeof(self->m_lastSdo));
    self->m_lastSdo.m_reqId = req->m_reqId;
    self->m_lastSdo.m_index = req->m_index;
    self->m_lastSdo.m_subIndex = req->m_subIndex;
    self->m_lastSdo.m_isWrite = req->m_isWrite;
    self->m_lastSdo.m_slaveIndex = req->m_slaveIndex;
    if (req->m_isWrite) {
        self->m_lastSdo.m_len = req->m_len;
        memcpy(self->m_lastSdo.m_data, req->m_data, req->m_len);
    }
    return xethercatMasterSdoSendRequest(self);
}

/* ==================== SII / EEPROM 读取 ==================== */

static void xethercatMasterSiiConfigDone(XEtherCATMaster* self, int status);
static void xethercatMasterSiiStep(XEtherCATMaster* self);

/** @brief 复位 SII 引擎内部状态（不动最近结果）。 */
static void xethercatMasterSiiReset(XEtherCATMaster* self)
{
    if (!self) return;
    self->m_siiActive = 0u;
    self->m_siiConfigMode = 0u;
    self->m_siiPhase = XETHERCAT_SII_STATUS;
    self->m_siiRetries = 0u;
    self->m_siiWordsDone = 0u;
    self->m_siiReadWords = 0u;
    self->m_siiDeadlineMs = 0u;
}

/**
 * @brief 启动一次 SII 请求（OP 后公开读与启动期身份读共用）。
 * @param configMode 1 = 启动期身份读取：完成后由 xethercatMasterSiiConfigDone
 *                   推进配置阶段（0 = 完成后只发 siiCompleted 信号）。
 * @note  调用方负责参数合法性与在途检查。
 */
static bool xethercatMasterSiiStart(XEtherCATMaster* self, int slaveIndex, uint32_t reqId,
                                    uint16_t wordAddress, uint16_t wordCount,
                                    uint32_t timeoutMs, bool configMode)
{
    if (!self || slaveIndex < 0 || slaveIndex >= (int)self->m_slaveCount) return false;
    if (wordCount == 0u || wordCount > XETHERCAT_SII_MAX_WORDS) return false;
    /* 恢复期间不启动任何新事务（恢复状态机会把在途帧当成 AL 轮读应答）。 */
    if (self->m_recoverActive != 0u) return false;
    if (self->m_siiActive || self->m_sdoActive || self->m_regActive ||
        self->m_txOutstanding) return false;

    memset(&self->m_lastSii, 0, sizeof(self->m_lastSii));
    self->m_lastSii.m_reqId = reqId;
    self->m_lastSii.m_slaveIndex = (uint16_t)slaveIndex;
    self->m_lastSii.m_wordAddress = wordAddress;
    self->m_lastSii.m_wordCount = wordCount;
    self->m_lastSii.m_wordsDone = 0u;
    self->m_siiReqId = reqId;
    self->m_siiSlave = (uint16_t)slaveIndex;
    self->m_siiWordAddress = wordAddress;
    self->m_siiWordCount = wordCount;
    self->m_siiWordsDone = 0u;
    self->m_siiReadWords = 0u;
    self->m_siiRetries = 0u;
    self->m_siiTimeoutMs = timeoutMs ? timeoutMs : XETHERCAT_SII_TIMEOUT_DEF_MS;
    self->m_siiDeadlineMs = xethercatMasterNowMs() + self->m_siiTimeoutMs;
    self->m_siiPhase = XETHERCAT_SII_STATUS;
    self->m_siiConfigMode = configMode ? 1u : 0u;
    self->m_siiActive = 1u;
    /* 返回 true 只代表受理；完成（成功或失败）经 siiCompleted 信号通知。 */
    xethercatMasterSiiStep(self);
    return true;
}

/**
 * @brief 收口一次 SII 请求（成功或失败）：写结果、递增完成序号、发信号、清活跃标志。
 * @note  不调用 xethercatMasterSetError：公开 SII 读失败只反映在结果里，
 *        总线仍保持 OP（施工单订正 4）。启动期身份读取（configMode）是内部
 *        事务：完成后直接交 xethercatMasterSiiConfigDone 推进配置阶段，
 *        不占用公开的 siiCompleted / lastSiiResult 通道（reqId 归属空间
 *        不与公开 siiRead 混用）。
 */
static void xethercatMasterSiiFinish(XEtherCATMaster* self, int status)
{
    uint8_t configMode;
    if (!self) return;
    configMode = (uint8_t)self->m_siiConfigMode;
    self->m_siiConfigMode = 0u;
    self->m_lastSii.m_status = status;
    self->m_lastSii.m_wordsDone = self->m_siiWordsDone;
    self->m_siiActive = 0u;
    if (configMode) {
        xethercatMasterSiiConfigDone(self, status);
        return;
    }
    ++self->m_siiSerial;
    self->m_lastSii.m_serial = (uint32_t)self->m_siiSerial;
    XEtherCATMaster_siiCompleted_signal(self);
    xethercatMasterSdoBeginNext(self);
    xethercatMasterRegBeginNext(self);
}

static bool xethercatMasterSiiSendStatus(XEtherCATMaster* self)
{
    uint16_t station;
    if (!self || !self->m_siiActive || self->m_siiSlave >= self->m_slaveCount) return false;
    station = self->m_slaves[self->m_siiSlave].m_stationAddress;
    if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPRD, station,
                                  (uint16_t)XEtherCATReg_EepromStatus, NULL, 2u,
                                  XETHERCAT_TX_SII_STATUS, false))
        return false;
    xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
    return true;
}

static bool xethercatMasterSiiSendCommand(XEtherCATMaster* self)
{
    uint8_t cmd[6];
    uint16_t station;
    if (!self || !self->m_siiActive || self->m_siiSlave >= self->m_slaveCount) return false;
    station = self->m_slaves[self->m_siiSlave].m_stationAddress;
    /* 线上 6 字节：[0]=命令低字节（读不置写使能）、[1]=命令高字节（0x01=读）、
     * [2..3]=字地址低 16 位（小端）、[4..5]=地址高 16 位（本实现只用 16 位字地址）。 */
    memset(cmd, 0, sizeof(cmd));
    cmd[0] = 0x00u;
    cmd[1] = (uint8_t)XETHERCAT_EEPROM_CMD_READ;
    cmd[2] = (uint8_t)(self->m_siiWordAddress & 0xFFu);
    cmd[3] = (uint8_t)((self->m_siiWordAddress >> 8) & 0xFFu);
    if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR, station,
                                  (uint16_t)XEtherCATReg_EepromControl, cmd, 6u,
                                  XETHERCAT_TX_SII_CMD, true))
        return false;
    xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
    return true;
}

static bool xethercatMasterSiiSendNop(XEtherCATMaster* self)
{
    uint8_t nop[2];
    uint16_t station;
    if (!self || !self->m_siiActive || self->m_siiSlave >= self->m_slaveCount) return false;
    station = self->m_slaves[self->m_siiSlave].m_stationAddress;
    memset(nop, 0, sizeof(nop));
    if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR, station,
                                  (uint16_t)XEtherCATReg_EepromControl, nop, 2u,
                                  XETHERCAT_TX_SII_CMD, true))
        return false;
    xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
    return true;
}

static bool xethercatMasterSiiSendData(XEtherCATMaster* self)
{
    uint16_t len;
    uint16_t station;
    if (!self || !self->m_siiActive || self->m_siiSlave >= self->m_slaveCount) return false;
    station = self->m_slaves[self->m_siiSlave].m_stationAddress;
    len = (uint16_t)(self->m_siiReadWords == 4u ? 8u : 4u);
    if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPRD, station,
                                  (uint16_t)XEtherCATReg_EepromData, NULL, len,
                                  XETHERCAT_TX_SII_DATA, false))
        return false;
    xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
    return true;
}

/* ==================== 配置阶段 ==================== */

static void xethercatMasterStep(XEtherCATMaster* self);
static void xethercatMasterSdoStep(XEtherCATMaster* self);
static void xethercatMasterSiiStep(XEtherCATMaster* self);

/**
 * @brief 扫描结束后校验站地址：多台从站不能解析出同一个配置站地址。
 * @details 单份配置（m_setupCount == 1）里 stationAddress != 0 会被套给每一台，
 *          多台同址后 FMMU 逻辑地址与定向 SDO/SII 会静默串台（WKC 仍 >0，
 *          主站照样停在 OP）；固定地址与别台的「位置 + 1」撞车同样危险。
 *          在写站地址之前 fail-closed。
 * @return 合法 true；冲突时置 Error_Config 并返回 false。
 */
static bool xethercatMasterValidateStationAddresses(XEtherCATMaster* self)
{
    uint16_t stations[XETHERCAT_MAX_SLAVES];
    uint16_t i;
    uint16_t j;

    if (!self) return false;
    for (i = 0u; i < self->m_slaveCount; ++i)
        stations[i] = xethercatMasterStationFor(self, i);
    for (i = 0u; i < self->m_slaveCount; ++i) {
        for (j = (uint16_t)(i + 1u); j < self->m_slaveCount; ++j) {
            if (stations[i] == stations[j]) {
                char text[160];
                XSnprintf(text, sizeof(text),
                          "从站 %u 与从站 %u 站地址冲突（%u）：单份配置多台时 stationAddress 须为 0",
                          (unsigned)i, (unsigned)j, (unsigned)stations[i]);
                xethercatMasterSetError(self, XEtherCATError_Config, text);
                return false;
            }
        }
    }
    return true;
}

/**
 * @brief 扫描结束：校验站地址后进入第一轮逐台配置。
 * @details fail-closed：解析出的站地址重复时直接进 Error，不带着错位站址继续
 *          配置（否则会静默串台）。配置条数少于从站数不再是错误——按 SII
 *          身份选配后多台从站可以共用同一份配置。过程数据布局不在扫描结束
 *          时计算——要等第一轮（每台到 PREOP 并完成 PDO 核对）全部完成后，
 *          各台按 SII 身份选中的配置都已确定，才统一算布局（施工单订正 3）。
 */
static bool xethercatMasterFinishScan(XEtherCATMaster* self)
{
    if (!self) return false;
    if (!xethercatMasterValidateStationAddresses(self)) return false;
    self->m_cfgSlave = 0u;
    self->m_phase = XETHERCAT_PHASE_READ_INFO1;
    xethercatMasterStep(self);
    return true;
}

static void xethercatMasterPoll(XEtherCATMaster* self, uint8_t target, int nextPhase)
{
    if (!self) return;
    self->m_txDesiredState = target;
    self->m_pollRetries = 0u;
    self->m_pollDeadlineMs = xethercatMasterNowMs() + XETHERCAT_STATE_TIMEOUT_MS;
    self->m_phase = nextPhase;
}

static void xethercatMasterScheduleDelay(XEtherCATMaster* self, uint32_t ms)
{
    xethercatMasterArmTimer(self, ms, XETHERCAT_TIMER_DELAY);
}

static bool xethercatMasterWriteSm(XEtherCATMaster* self, uint16_t offset, uint16_t start,
                               uint16_t len, uint8_t control)
{
    uint8_t sm[8];
    xethercatMasterFillSm(sm, start, len, control);
    if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                              self->m_slaves[self->m_cfgSlave].m_stationAddress,
                              offset, sm, 8u, XETHERCAT_TX_REG_WRITE, true))
        return false;
    xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
    return true;
}

static bool xethercatMasterWriteFmmu(XEtherCATMaster* self, uint16_t offset, uint32_t logStart,
                                 uint16_t logLen, uint16_t physStart, uint8_t type)
{
    uint8_t fmmu[16];
    xethercatMasterFillFmmu(fmmu, logStart, logLen, physStart, type);
    if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                              self->m_slaves[self->m_cfgSlave].m_stationAddress,
                              offset, fmmu, 16u, XETHERCAT_TX_REG_WRITE, true))
        return false;
    xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
    return true;
}

static void xethercatMasterStartCyclic(XEtherCATMaster* self)
{
    XTimerId id;
    if (!self) return;
    self->m_phase = XETHERCAT_PHASE_RUN;
    xethercatMasterSetState(self, XEtherCATMasterState_Operational);
    self->m_consecutiveErrors = 0u;
    if (self->m_cycleTimer != XTIMER_INVALID_ID)
        XObject_killTimer((XObject*)self, self->m_cycleTimer);
    id = XObject_startTimer((XObject*)self, self->m_cycleMs, XTimerType_PreciseTimer);
    if (id == XTIMER_INVALID_ID) {
        xethercatMasterSetError(self, XEtherCATError_Timeout, "无法启动周期定时器");
        return;
    }
    self->m_cycleTimer = id;
    self->m_timerMode = XETHERCAT_TIMER_CYCLE;
}

/**
 * @brief 第一轮（每台到 PREOP）全部完成：统一计算过程数据布局并进入第二轮。
 * @details 布局必须等第一轮汇合后算——此时每台的 SII 身份已读回、选中的
 *          配置已确定（施工单订正 3）。
 */
static void xethercatMasterRound1Done(XEtherCATMaster* self)
{
    if (!self) return;
    xethercatMasterComputeLayout(self);
    self->m_cfgSlave = 0u;
    self->m_phase = XETHERCAT_PHASE_WD_PDI;
    xethercatMasterStep(self);
}

/** @brief 第一轮逐台推进：下一台仍从 READ_INFO1 起，全部 PREOP 后汇合算布局。 */
static void xethercatMasterNextAfterPreop(XEtherCATMaster* self)
{
    if (!self) return;
    if (self->m_cfgSlave + 1u < self->m_slaveCount) {
        ++self->m_cfgSlave;
        self->m_phase = XETHERCAT_PHASE_READ_INFO1;
        xethercatMasterStep(self);
    } else {
        /* 第一轮（含 PDO 核对）全部完成后先做 DC 轮，再算布局进第二轮。 */
        xethercatMasterDcBegin(self);
    }
}

/** @brief 第二轮逐台推进（SYNC 激活收口后）：下一台从 SM2 起；全部 SAFEOP 后进入 OP 轮。 */
static void xethercatMasterAdvanceAfterSafeop(XEtherCATMaster* self)
{
    if (!self) return;
    if (self->m_cfgSlave + 1u < self->m_slaveCount) {
        ++self->m_cfgSlave;
        self->m_phase = XETHERCAT_PHASE_WD_PDI;
        xethercatMasterStep(self);
    } else {
        self->m_cfgSlave = 0u;
        self->m_phase = XETHERCAT_PHASE_OP_PREROLL;
        xethercatMasterStep(self);
    }
}

/**
 * @brief 第二轮某台到达 SAFEOP 后：配置声明了 DC 同步就激活 SYNC，否则直接推进。
 * @details 每台从站到达 SAFEOP 之后、进入下一台之前做 SYNC 激活（施工单）。
 *          只有「从站支持 DC（0x0008 bit2）且选中配置 m_dcAssignActivate != 0
 *          且总开关 m_dcEnabled」时才做。
 */
static void xethercatMasterNextAfterSafeop(XEtherCATMaster* self)
{
    const XEtherCATSlaveSetup* setup;
    if (!self) return;
    if (self->m_cfgSlave < self->m_slaveCount) {
        setup = xethercatMasterSetupOf(self, self->m_cfgSlave);
        if (setup && self->m_dcEnabled != 0u && setup->m_dcAssignActivate != 0u &&
            self->m_slaves[self->m_cfgSlave].m_hasDc != 0u) {
            self->m_dcSyncSlave = self->m_cfgSlave;
            self->m_dcSyncActive = 1u;
            self->m_dcSyncStep = XETHERCAT_SYNC_STEP_DEACT;
            self->m_dcSyncT1Ns = 0u;
            self->m_dcSyncStartNs = 0u;
            self->m_dcSyncCycleNs = setup->m_dcCycle0Ns != 0u
                                        ? setup->m_dcCycle0Ns
                                        : self->m_cycleMs * 1000000u;
            self->m_phase = XETHERCAT_PHASE_SYNC;
            xethercatMasterSyncStep(self);
            return;
        }
    }
    xethercatMasterAdvanceAfterSafeop(self);
}

/** @brief OP 轮逐台推进：记本台已进 OP；全部 OP 后才开始周期运行。 */
static void xethercatMasterNextOp(XEtherCATMaster* self)
{
    if (!self) return;
    self->m_slaves[self->m_cfgSlave].m_operational = 1u;
    if (self->m_cfgSlave + 1u < self->m_slaveCount) {
        ++self->m_cfgSlave;
        self->m_phase = XETHERCAT_PHASE_OP;
        xethercatMasterStep(self);
    } else {
        xethercatMasterStartCyclic(self);
    }
}

/* ==================== 分布式时钟（DC）轮 / SYNC 激活 ==================== */

/** @brief 主站参考时间 M：注入的时间源优先，否则用缺省系统时钟（2000 纪元）。 */
static uint64_t xethercatMasterDcClockNow(const XEtherCATMaster* self)
{
    int64_t ms;
    if (self && self->m_dcClockFn) return self->m_dcClockFn(self->m_dcClockUser);
    ms = XDateTime_currentMSecsSinceEpoch();
    if (ms <= 946684800000LL) return 0u;
    return (uint64_t)(ms - 946684800000LL) * 1000000ULL;
}

/** @brief 当前 DC 子步骤是否是逐台（读写单台）步骤（需要 WKC == 1）。 */
static bool xethercatMasterDcPerSlave(const XEtherCATMaster* self)
{
    if (!self) return false;
    return self->m_dcStep > XETHERCAT_DC_STEP_MASTER_TIME &&
           self->m_dcStep < XETHERCAT_DC_STEP_DONE;
}

/**
 * @brief DC 配置失败收口：XEtherCATError_Config，文本带从站号（广播步骤取 0）。
 * @param detail 失败细节（WKC 不符/超时/发送失败等）。
 */
static void xethercatMasterDcFail(XEtherCATMaster* self, const char* detail)
{
    uint16_t slave = 0u;
    char text[192];

    if (!self) return;
    /* 恢复序列里的 SYNC 激活失败：按恢复失败收口（自动恢复要能重试），
     * 不能直接把主站置 Error。 */
    if (self->m_recoverActive) {
        xethercatMasterRecoverFail(self, detail ? detail : "未知原因");
        return;
    }
    if (self->m_phase == XETHERCAT_PHASE_SYNC)
        slave = self->m_dcSyncSlave;
    else if (xethercatMasterDcPerSlave(self) && self->m_cfgSlave < self->m_slaveCount)
        slave = self->m_cfgSlave;
    self->m_dcRoundActive = 0u;
    self->m_dcSyncActive = 0u;
    XSnprintf(text, sizeof(text), "从站 %u 的分布式时钟配置失败（%s）",
              (unsigned)slave, detail ? detail : "未知原因");
    xethercatMasterSetError(self, XEtherCATError_Config, text);
}

/**
 * @brief 进入 DC 轮；没有从站支持 DC 或总开关关闭时直接算布局进第二轮。
 * @details 传播延时/系统时间偏移是逐台 FPWR/FPRD，广播清零五条与 BWR 0x0900
 *          锁存按 SOEM 口径不做 WKC 硬判（施工单订正 2）。
 */
static void xethercatMasterDcBegin(XEtherCATMaster* self)
{
    uint16_t i;

    if (!self) return;
    self->m_dcSlaveHasDc = 0u;
    self->m_dcExpectedWkc = 0u;
    self->m_dcRefSlave = 0xFFFFu;
    self->m_dcMasterTimeNs = 0u;
    self->m_dcSysTimeNs = 0u;
    self->m_dcRoundActive = 0u;
    for (i = 0u; i < XETHERCAT_MAX_SLAVES; ++i) {
        self->m_dcPortA[i] = 0;
        self->m_dcPortB[i] = 0;
    }
    for (i = 0u; i < self->m_slaveCount; ++i) {
        if (self->m_slaves[i].m_hasDc != 0u) {
            self->m_dcSlaveHasDc = 1u;
            ++self->m_dcExpectedWkc;
        }
    }
    if (self->m_dcEnabled == 0u || self->m_dcSlaveHasDc == 0u) {
        xethercatMasterRound1Done(self);
        return;
    }
    self->m_cfgSlave = 0u;
    self->m_dcStep = XETHERCAT_DC_STEP_CLEAR_ACT;
    self->m_phase = XETHERCAT_PHASE_DC_ROUND;
    self->m_dcRoundActive = 1u;
    xethercatMasterDcStep(self);
}

/**
 * @brief DC 轮推进：执行当前子步骤（每步最多一帧；MASTER_TIME/第一台 DELAY 不发帧）。
 * @note  逐台步骤的 slave 下标由 m_cfgSlave 指示；非 DC 从站被跳过（但其拓扑位置
 *        仍计入网段逐跳时间，父节点仍是上一台支持 DC 的从站）。
 */
static void xethercatMasterDcStep(XEtherCATMaster* self)
{
    uint8_t data[16];
    uint16_t i;

    if (!self || self->m_state == XEtherCATMasterState_Error) return;
    memset(data, 0, sizeof(data));

    switch (self->m_dcStep) {
    case XETHERCAT_DC_STEP_CLEAR_ACT:
        data[0] = 0x00u;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_BWR, 0u,
                                      (uint16_t)XEtherCATReg_DcSyncActivate, data, 1u,
                                      XETHERCAT_TX_BROADCAST_WRITE, true)) {
            xethercatMasterDcFail(self, "广播发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_DC_STEP_CLEAR_TIME:
        /* BWR 0x0910 起 4 字节清零（复位系统时间；SOEM 上电清零）。 */
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_BWR, 0u,
                                      (uint16_t)XEtherCATReg_DcSysTime, data, 4u,
                                      XETHERCAT_TX_BROADCAST_WRITE, true)) {
            xethercatMasterDcFail(self, "广播发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_DC_STEP_CLEAR_OFFSET:
        /* BWR 0x0920 起 12 字节清零（覆盖 0x0920 偏移与 0x0928 传播延时）。 */
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_BWR, 0u,
                                      (uint16_t)XEtherCATReg_DcSysOffset, data, 12u,
                                      XETHERCAT_TX_BROADCAST_WRITE, true)) {
            xethercatMasterDcFail(self, "广播发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_DC_STEP_CLEAR_SPEED:
        XEtherCAT_writeU16(data, 0x1000u);
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_BWR, 0u,
                                      (uint16_t)XEtherCATReg_DcSpeedCountStart, data, 2u,
                                      XETHERCAT_TX_BROADCAST_WRITE, true)) {
            xethercatMasterDcFail(self, "广播发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_DC_STEP_CLEAR_FILTER:
        XEtherCAT_writeU16(data, 0x0C04u);
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_BWR, 0u,
                                      (uint16_t)XEtherCATReg_DcTimeFilter, data, 2u,
                                      XETHERCAT_TX_BROADCAST_WRITE, true)) {
            xethercatMasterDcFail(self, "广播发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_DC_STEP_LATCH:
        /* BWR 0x0900（任意数据）：让所有从站锁存本帧的接收时间 A/R 与处理单元
         * 处的原始本地时间（0x0918 读它）。SOEM/手册顺序：先锁存、后取主站时间。 */
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_BWR, 0u,
                                      (uint16_t)XEtherCATReg_DcTime0, data, 4u,
                                      XETHERCAT_TX_BROADCAST_WRITE, true)) {
            xethercatMasterDcFail(self, "广播发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_DC_STEP_MASTER_TIME:
        /* 锁存帧完成后再取主站参考时间 M（与 SOEM ec_dc.c 268~271 行同序）。 */
        self->m_dcMasterTimeNs = xethercatMasterDcClockNow(self);
        self->m_dcStep = XETHERCAT_DC_STEP_SLAVE_A;
        xethercatMasterDcStep(self);
        return;

    case XETHERCAT_DC_STEP_SLAVE_A:
        while (self->m_cfgSlave < self->m_slaveCount &&
               self->m_slaves[self->m_cfgSlave].m_hasDc == 0u)
            ++self->m_cfgSlave;
        if (self->m_cfgSlave >= self->m_slaveCount) {
            self->m_dcStep = XETHERCAT_DC_STEP_DONE;
            xethercatMasterDcStep(self);
            return;
        }
        i = self->m_cfgSlave;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPRD,
                                      self->m_slaves[i].m_stationAddress,
                                      (uint16_t)XEtherCATReg_DcTime0, NULL, 4u,
                                      XETHERCAT_TX_REG_READ, false)) {
            xethercatMasterDcFail(self, "读接收时间发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_DC_STEP_SLAVE_SYSTIME:
        i = self->m_cfgSlave;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPRD,
                                      self->m_slaves[i].m_stationAddress,
                                      (uint16_t)XEtherCATReg_DcSysTimeLatched, NULL, 8u,
                                      XETHERCAT_TX_REG_READ, false)) {
            xethercatMasterDcFail(self, "读 0x0918 锁存时间发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_DC_STEP_SLAVE_OFFSET: {
        /* 写系统时间偏移 = M - t1（64 位回绕运算）。 */
        uint64_t value = self->m_dcMasterTimeNs - self->m_dcSysTimeNs;
        i = self->m_cfgSlave;
        xethercatMasterWriteU64(data, value);
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                                      self->m_slaves[i].m_stationAddress,
                                      (uint16_t)XEtherCATReg_DcSysOffset, data, 8u,
                                      XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterDcFail(self, "写系统时间偏移发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;
    }

    case XETHERCAT_DC_STEP_SLAVE_B:
        i = self->m_cfgSlave;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPRD,
                                      self->m_slaves[i].m_stationAddress,
                                      (uint16_t)XEtherCATReg_DcTime1, NULL, 4u,
                                      XETHERCAT_TX_REG_READ, false)) {
            xethercatMasterDcFail(self, "读端口 1 接收时间发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_DC_STEP_SLAVE_C:
        i = self->m_cfgSlave;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPRD,
                                      self->m_slaves[i].m_stationAddress,
                                      (uint16_t)XEtherCATReg_DcTime2, NULL, 4u,
                                      XETHERCAT_TX_REG_READ, false)) {
            xethercatMasterDcFail(self, "读端口 2 接收时间发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_DC_STEP_SLAVE_D:
        i = self->m_cfgSlave;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPRD,
                                      self->m_slaves[i].m_stationAddress,
                                      (uint16_t)XEtherCATReg_DcTime3, NULL, 4u,
                                      XETHERCAT_TX_REG_READ, false)) {
            xethercatMasterDcFail(self, "读端口 3 接收时间发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_DC_STEP_SLAVE_DELAY: {
        uint16_t parent;
        int64_t dt3;
        int64_t dt1;
        int64_t pdelay;
        int32_t delayNs;

        i = self->m_cfgSlave;
        if (self->m_dcRefSlave == 0xFFFFu) {
            /* 第一台支持 DC 的从站是参考时钟：传播延时 0，不写 0x0928。 */
            self->m_dcRefSlave = i;
            self->m_slaves[i].m_dcDelayNs = 0;
            ++self->m_cfgSlave;
            self->m_dcStep = XETHERCAT_DC_STEP_SLAVE_A;
            xethercatMasterDcStep(self);
            return;
        }
        /* 父节点 = 上一台支持 DC 的从站（线式拓扑）。 */
        parent = i;
        do {
            if (parent == 0u) break;
            --parent;
        } while (self->m_slaves[parent].m_hasDc == 0u);
        if (self->m_slaves[parent].m_hasDc == 0u) {
            xethercatMasterDcFail(self, "找不到 DC 父节点");
            return;
        }
        /* 施工单订正 1 的线式公式：dt3 = R(p) - A(p)、dt1 = R(i) - A(i)；
         * dt1 > dt3 时取 -dt1；pdelay = (dt3 - dt1) / 2 + pdelay(p)。
         * 这是「处理单元到处理单元」的模型内精确值：线末台含自己的回路时间，
         * 因此 2 号得 1040，而 SOEM 末台口径与手册 tBC 按 tC1-tC0 再算得 1060
         * ——本实现按施工单订正 1 有意偏离 SOEM，不是对齐手册 §9.1.2.2 的 tBC。
         * 32 位接收时间用 int64 相减，避免跨符号位的有符号溢出（UB）。 */
        dt3 = (int64_t)self->m_dcPortB[parent] - (int64_t)self->m_dcPortA[parent];
        dt1 = (int64_t)self->m_dcPortB[i] - (int64_t)self->m_dcPortA[i];
        if (dt1 > dt3) dt1 = -dt1;
        pdelay = (dt3 - dt1) / 2 + (int64_t)self->m_slaves[parent].m_dcDelayNs;
        self->m_slaves[i].m_dcDelayNs = (int32_t)pdelay;
        delayNs = (int32_t)pdelay;
        XEtherCAT_writeU32(data, (uint32_t)delayNs);
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                                      self->m_slaves[i].m_stationAddress,
                                      (uint16_t)XEtherCATReg_DcSysDelay, data, 4u,
                                      XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterDcFail(self, "写传播延时发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;
    }

    case XETHERCAT_DC_STEP_DONE:
        self->m_dcRoundActive = 0u;
        xethercatMasterRound1Done(self);
        return;

    default:
        return;
    }
}

/**
 * @brief DC 轮一帧完成：广播步骤只推进；逐台步骤校验 WKC == 1 并解析读回值。
 * @details 逐台的读/写都定向到单台，WKC 不为 1 就是配置失败（WKC=0 时上层已按
 *          无应答路径提前收口，这里处理实际值不符与数据解析）。
 */
static void xethercatMasterDcDone(XEtherCATMaster* self, const XEtherCATDatagram* dg)
{
    char detail[64];

    if (!self || !dg) return;
    if (xethercatMasterDcPerSlave(self)) {
        if (dg->m_wkc != 1u) {
            XSnprintf(detail, sizeof(detail), "WKC 不符（期望 1，实际 %u）",
                      (unsigned)dg->m_wkc);
            xethercatMasterDcFail(self, detail);
            return;
        }
        switch (self->m_dcStep) {
        case XETHERCAT_DC_STEP_SLAVE_A:
            if (self->m_txLen < 4u) {
                xethercatMasterDcFail(self, "读回接收时间长度不符");
                return;
            }
            self->m_dcPortA[self->m_cfgSlave] = XEtherCAT_readU32(self->m_cfgData);
            self->m_dcStep = XETHERCAT_DC_STEP_SLAVE_SYSTIME;
            break;
        case XETHERCAT_DC_STEP_SLAVE_SYSTIME:
            if (self->m_txLen < 8u) {
                xethercatMasterDcFail(self, "读回系统时间长度不符");
                return;
            }
            self->m_dcSysTimeNs = xethercatMasterReadU64(self->m_cfgData);
            self->m_dcStep = XETHERCAT_DC_STEP_SLAVE_OFFSET;
            break;
        case XETHERCAT_DC_STEP_SLAVE_OFFSET:
            self->m_dcStep = XETHERCAT_DC_STEP_SLAVE_B;
            break;
        case XETHERCAT_DC_STEP_SLAVE_B:
            if (self->m_txLen < 4u) {
                xethercatMasterDcFail(self, "读回端口 1 接收时间长度不符");
                return;
            }
            self->m_dcPortB[self->m_cfgSlave] = XEtherCAT_readU32(self->m_cfgData);
            self->m_dcStep = XETHERCAT_DC_STEP_SLAVE_C;
            break;
        case XETHERCAT_DC_STEP_SLAVE_C:
            self->m_dcStep = XETHERCAT_DC_STEP_SLAVE_D;
            break;
        case XETHERCAT_DC_STEP_SLAVE_D:
            self->m_dcStep = XETHERCAT_DC_STEP_SLAVE_DELAY;
            break;
        case XETHERCAT_DC_STEP_SLAVE_DELAY:
            /* 延时已写成功：推进到下一台支持 DC 的从站。 */
            ++self->m_cfgSlave;
            self->m_dcStep = XETHERCAT_DC_STEP_SLAVE_A;
            break;
        default:
            xethercatMasterDcFail(self, "子步骤不匹配");
            return;
        }
    } else {
        /* 广播步骤（清零/锁存）：不做 WKC 硬判，只推进（施工单订正 2）。 */
        if (self->m_dcStep >= XETHERCAT_DC_STEP_DONE) {
            xethercatMasterDcFail(self, "步骤不匹配");
            return;
        }
        ++self->m_dcStep;
    }
    xethercatMasterDcStep(self);
}

/**
 * @brief SYNC 激活推进（照 ecx_dcsync0 / ecx_dcsync01，按施工单订正 3 用 ESI 值）。
 * @details 0x0980 写 AssignActivate 低字节、0x0981 写高字节；SYNC0/SYNC1 是否
 *          生成看 AssignActivate 的 bit9/bit10；两位都没置就不写 0x0990/0x09A0。
 *          SYNC0 周期在 CycleTimeSync0 为 0 时取主站周期（cycleMs × 1000000）；
 *          起始时间 = ((t1 + 100ms) / T) * T + T（整周期向上取整，
 *          保证同一周期的从站同时触发）。
 */
static void xethercatMasterSyncStep(XEtherCATMaster* self)
{
    const XEtherCATSlaveSetup* setup;
    uint8_t data[8];
    uint8_t act;
    uint8_t low;
    uint16_t station;

    if (!self || self->m_state == XEtherCATMasterState_Error) return;
    if (self->m_dcSyncSlave >= self->m_slaveCount) {
        xethercatMasterDcFail(self, "SYNC 从站下标越界");
        return;
    }
    setup = xethercatMasterSetupOf(self, self->m_dcSyncSlave);
    if (!setup) {
        xethercatMasterDcFail(self, "SYNC 缺少配置");
        return;
    }
    station = self->m_slaves[self->m_dcSyncSlave].m_stationAddress;
    act = (uint8_t)((setup->m_dcAssignActivate >> 8) & 0xFFu);
    low = (uint8_t)(setup->m_dcAssignActivate & 0xFFu);
    memset(data, 0, sizeof(data));

    switch (self->m_dcSyncStep) {
    case XETHERCAT_SYNC_STEP_DEACT:
        data[0] = 0x00u;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR, station,
                                      (uint16_t)XEtherCATReg_DcSyncActivate, data, 1u,
                                      XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterDcFail(self, "写同步激活发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_SYNC_STEP_CUC:
        data[0] = low;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR, station,
                                      (uint16_t)XEtherCATReg_DcCyclicUnitControl, data, 1u,
                                      XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterDcFail(self, "写周期单元控制发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_SYNC_STEP_TIME:
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPRD, station,
                                      (uint16_t)XEtherCATReg_DcSysTime, NULL, 8u,
                                      XETHERCAT_TX_REG_READ, false)) {
            xethercatMasterDcFail(self, "读本地时间发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_SYNC_STEP_START:
        if ((setup->m_dcAssignActivate & (XETHERCAT_DC_ASSIGN_SYNC0 |
                                          XETHERCAT_DC_ASSIGN_SYNC1)) == 0u) {
            /* 两位都没置：不写 0x0990/0x09A0，直接去激活。 */
            self->m_dcSyncStep = XETHERCAT_SYNC_STEP_ACT;
            xethercatMasterSyncStep(self);
            return;
        }
        xethercatMasterWriteU64(data, self->m_dcSyncStartNs);
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR, station,
                                      (uint16_t)XEtherCATReg_DcSync0StartTime, data, 8u,
                                      XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterDcFail(self, "写 SYNC0 起始时间发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_SYNC_STEP_CYCLE0:
        if ((setup->m_dcAssignActivate & (XETHERCAT_DC_ASSIGN_SYNC0 |
                                          XETHERCAT_DC_ASSIGN_SYNC1)) == 0u) {
            self->m_dcSyncStep = XETHERCAT_SYNC_STEP_ACT;
            xethercatMasterSyncStep(self);
            return;
        }
        XEtherCAT_writeU32(data, self->m_dcSyncCycleNs);
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR, station,
                                      (uint16_t)XEtherCATReg_DcSync0Cycle, data, 4u,
                                      XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterDcFail(self, "写 SYNC0 周期发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_SYNC_STEP_CYCLE1:
        if ((setup->m_dcAssignActivate & XETHERCAT_DC_ASSIGN_SYNC1) == 0u) {
            self->m_dcSyncStep = XETHERCAT_SYNC_STEP_ACT;
            xethercatMasterSyncStep(self);
            return;
        }
        XEtherCAT_writeU32(data, setup->m_dcCycle1Ns);
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR, station,
                                      (uint16_t)XEtherCATReg_DcSync1Cycle, data, 4u,
                                      XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterDcFail(self, "写 SYNC1 周期发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_SYNC_STEP_ACT:
        data[0] = act;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR, station,
                                      (uint16_t)XEtherCATReg_DcSyncActivate, data, 1u,
                                      XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterDcFail(self, "激活同步发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        return;

    case XETHERCAT_SYNC_STEP_DONE:
        self->m_dcSyncActive = 0u;
        if (self->m_recoverActive)
            xethercatMasterRecoverSyncDone(self);
        else
            xethercatMasterAdvanceAfterSafeop(self);
        return;

    default:
        return;
    }
}

/** @brief SYNC 激活一帧完成：逐台 WKC == 1；读本地时间后算整周期起始时间。 */
static void xethercatMasterSyncDone(XEtherCATMaster* self, const XEtherCATDatagram* dg)
{
    const XEtherCATSlaveSetup* setup;
    char detail[64];
    uint64_t t1;
    uint64_t t;
    uint32_t cycle;

    if (!self || !dg) return;
    if (dg->m_wkc != 1u) {
        XSnprintf(detail, sizeof(detail), "WKC 不符（期望 1，实际 %u）",
                  (unsigned)dg->m_wkc);
        xethercatMasterDcFail(self, detail);
        return;
    }
    if (self->m_dcSyncStep == XETHERCAT_SYNC_STEP_TIME) {
        uint64_t round;
        if (self->m_txLen < 8u) {
            xethercatMasterDcFail(self, "读回本地时间长度不符");
            return;
        }
        t1 = xethercatMasterReadU64(self->m_cfgData);
        self->m_dcSyncT1Ns = t1;
        cycle = self->m_dcSyncCycleNs;
        if (cycle == 0u) {
            xethercatMasterDcFail(self, "SYNC0 周期为 0");
            return;
        }
        setup = xethercatMasterSetupOf(self, self->m_dcSyncSlave);
        if (!setup) {
            xethercatMasterDcFail(self, "SYNC 缺少配置");
            return;
        }
        /* 照 ecx_dcsync01：SYNC1 激活时起始时间按 TrueCyclTime 取整，
         * TrueCyclTime = ((CycleTimeSync1 / CycleTimeSync0) + 1) × CycleTimeSync0
         * （soem/src/ec_dc.c:101/124）；只启用 SYNC0 时用 SYNC0 周期本身。 */
        round = cycle;
        if ((setup->m_dcAssignActivate & XETHERCAT_DC_ASSIGN_SYNC1) != 0u) {
            round = ((uint64_t)(setup->m_dcCycle1Ns / cycle) + 1u) * (uint64_t)cycle;
        }
        if (round == 0u) round = cycle;
        t = ((t1 + XETHERCAT_DC_SYNC_DELAY_NS) / round) * round + round;
        self->m_dcSyncStartNs = t;
    }
    ++self->m_dcSyncStep;
    xethercatMasterSyncStep(self);
}

/**
 * @brief 发一帧过程数据（当前输出镜像的 LRW；输出+输入连续镜像）。
 * @param txKind 事务类别（预发帧与 OP 等待期的持续帧都用 XETHERCAT_TX_PRERUN，
 *               完成回调按当前阶段区分语义）。
 * @return 已发出 true。
 */
static bool xethercatMasterSendProcessData(XEtherCATMaster* self, int txKind)
{
    uint8_t data[XETHERCAT_MAX_PROCESS_BYTES];
    uint16_t len;

    if (!self) return false;
    len = (uint16_t)(self->m_outputTotal + self->m_inputTotal);
    if (len == 0u || len > sizeof(data)) return false;
    memset(data, 0, len);
    if (self->m_outputTotal > 0u)
        memcpy(data, self->m_outputImage, self->m_outputTotal);
    if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_LRW, 0u, 0u,
                                  data, len, txKind, false))
        return false;
    xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
    return true;
}

/**
 * @brief OP 轮开始前先发一拍过程数据（当前输出镜像的 LRW）。
 * @details SAFEOP→OP 要求从站已见过有效的过程数据输入（ALERR_NOVALIDINPUTS
 *          0x0018）；先发一帧再逐台请求 OP（SOEM sample 同款做法）。
 *          该帧 WKC 必须等于 m_expectedWkc，否则按 XEtherCATError_Config 报错。
 */
static void xethercatMasterSendPreRunData(XEtherCATMaster* self)
{
    uint16_t len;

    if (!self) return;
    len = (uint16_t)(self->m_outputTotal + self->m_inputTotal);
    if (len == 0u) {
        /* 没有过程数据：无需预发帧，直接进 OP 轮。 */
        self->m_cfgSlave = 0u;
        self->m_phase = XETHERCAT_PHASE_OP;
        xethercatMasterStep(self);
        return;
    }
    if (!xethercatMasterSendProcessData(self, XETHERCAT_TX_PRERUN)) {
        xethercatMasterSetError(self, XEtherCATError_Config, "OP 前过程数据发送失败");
        return;
    }
}

/**
 * @brief 启动期 SII 身份读取完成：写身份/邮箱字段、按身份选配置并校验。
 * @details SII 读回的字 0x08~0x1C 同时覆盖身份四元组与邮箱固定区：
 *          - 身份四元组写进 m_vendorId/m_productCode/m_revisionNo/m_serialNo；
 *          - 邮箱配置写进 m_siiMbxOut/OutLen/In/InLen/Protocol；
 *          - m_setupCount == 1 时所有从站用第 0 条；多份配置按身份（只比
 *            配置里非 0 的项）选第一条吻合的，选中下标写进 m_setupIndex；
 *          - 选中配置里非 0 的身份字段必须与 SII 逐项相等。
 *          读失败/无匹配/身份不符一律 XEtherCATError_Config（fail-closed）。
 */
static void xethercatMasterSiiConfigDone(XEtherCATMaster* self, int status)
{
    XEtherCATSlaveInfo* info;
    XEtherCATSiiIdentity ident;
    XEtherCATSiiMailbox mbx;
    uint16_t words[0x1D];
    uint32_t i;
    int setupIndex = -1;
    const XEtherCATSlaveSetup* setup;
    char text[192];

    if (!self) return;
    if (self->m_cfgSlave >= self->m_slaveCount) return;
    info = &self->m_slaves[self->m_cfgSlave];
    if (status != (int)XEtherCATError_None || self->m_lastSii.m_wordsDone < 0x15u) {
        XSnprintf(text, sizeof(text), "从站 %u 的 SII 读取失败",
                  (unsigned)self->m_cfgSlave);
        xethercatMasterSetError(self, XEtherCATError_Config, text);
        return;
    }
    /* 读回的字从 0x08 起连续排布；展开成按绝对字地址索引的数组供纯解析工具用。 */
    memset(words, 0, sizeof(words));
    for (i = 0u; i < 0x15u; ++i)
        words[0x08u + i] = self->m_lastSii.m_words[i];
    memset(&ident, 0, sizeof(ident));
    memset(&mbx, 0, sizeof(mbx));
    if (!XEtherCATSii_parseIdentity(words, 0x1Du, &ident) ||
        !XEtherCATSii_parseMailbox(words, 0x1Du, &mbx)) {
        XSnprintf(text, sizeof(text), "从站 %u 的 SII 读取失败",
                  (unsigned)self->m_cfgSlave);
        xethercatMasterSetError(self, XEtherCATError_Config, text);
        return;
    }
    info->m_vendorId = ident.m_vendorId;
    info->m_productCode = ident.m_productCode;
    info->m_revisionNo = ident.m_revisionNo;
    info->m_serialNo = ident.m_serialNo;
    info->m_siiMbxOut = mbx.m_outOffset;
    info->m_siiMbxOutLen = mbx.m_outSize;
    info->m_siiMbxIn = mbx.m_inOffset;
    info->m_siiMbxInLen = mbx.m_inSize;
    info->m_siiMbxProtocol = mbx.m_protocol;

    /* 按 SII 身份选配置（只比配置里非 0 的项，第一条吻合的胜出）。 */
    if (self->m_setupCount == 1) {
        setupIndex = 0;
    } else {
        for (i = 0u; i < (uint32_t)self->m_setupCount; ++i) {
            const XEtherCATSlaveSetup* cand = &self->m_setups[i];
            if (cand->m_vendorId != 0u && cand->m_vendorId != ident.m_vendorId) continue;
            if (cand->m_productCode != 0u && cand->m_productCode != ident.m_productCode)
                continue;
            if (cand->m_revisionNo != 0u && cand->m_revisionNo != ident.m_revisionNo)
                continue;
            setupIndex = (int)i;
            break;
        }
        if (setupIndex < 0) {
            XSnprintf(text, sizeof(text), "从站 %u 没有匹配的 ESI 配置",
                      (unsigned)self->m_cfgSlave);
            xethercatMasterSetError(self, XEtherCATError_Config, text);
            return;
        }
    }
    info->m_setupIndex = (uint8_t)setupIndex;
    setup = xethercatMasterSetupOf(self, self->m_cfgSlave);
    if (!setup) {
        XSnprintf(text, sizeof(text), "从站 %u 没有可用配置",
                  (unsigned)self->m_cfgSlave);
        xethercatMasterSetError(self, XEtherCATError_Config, text);
        return;
    }
    if ((setup->m_vendorId != 0u && setup->m_vendorId != ident.m_vendorId) ||
        (setup->m_productCode != 0u && setup->m_productCode != ident.m_productCode) ||
        (setup->m_revisionNo != 0u && setup->m_revisionNo != ident.m_revisionNo)) {
        XSnprintf(text, sizeof(text),
                  "从站 %u 身份与配置不符（SII vendor=0x%08X product=0x%08X rev=0x%08X）",
                  (unsigned)self->m_cfgSlave, (unsigned)ident.m_vendorId,
                  (unsigned)ident.m_productCode, (unsigned)ident.m_revisionNo);
        xethercatMasterSetError(self, XEtherCATError_Config, text);
        return;
    }
    /* 站地址在身份读回之前已按预置下标下发；选中的配置若带固定站地址且与
     * 实际写下的不同，fail-closed（否则 slaveSetup 报的地址与实际不一致）。 */
    if (setup->m_stationAddress != 0u &&
        setup->m_stationAddress != info->m_stationAddress) {
        XSnprintf(text, sizeof(text),
                  "从站 %u 的站地址（%u）与选中配置的固定站地址（%u）不符",
                  (unsigned)self->m_cfgSlave, (unsigned)info->m_stationAddress,
                  (unsigned)setup->m_stationAddress);
        xethercatMasterSetError(self, XEtherCATError_Config, text);
        return;
    }
    self->m_phase = XETHERCAT_PHASE_MAILBOX0;
    xethercatMasterStep(self);
}

static void xethercatMasterStep(XEtherCATMaster* self)
{
    XEtherCATSlaveInfo* info;
    const XEtherCATSlaveSetup* setup;
    uint8_t data[64];
    uint16_t station;

    if (!self || self->m_txOutstanding) return;
    if (self->m_state == XEtherCATMasterState_Error) return;
    if (self->m_cfgSlave >= self->m_slaveCount && self->m_phase != XETHERCAT_PHASE_RESET_ALL &&
        self->m_phase != XETHERCAT_PHASE_SCAN && self->m_phase != XETHERCAT_PHASE_RUN &&
        self->m_phase != XETHERCAT_PHASE_DC_ROUND)
        return;
    info = self->m_cfgSlave < self->m_slaveCount ? &self->m_slaves[self->m_cfgSlave] : NULL;
    setup = self->m_cfgSlave < self->m_slaveCount
                ? xethercatMasterSetupOf(self, self->m_cfgSlave) : NULL;

    switch (self->m_phase) {
    case XETHERCAT_PHASE_RESET_ALL:
        memset(data, 0, 2u);
        data[0] = (uint8_t)XEtherCATState_Init;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_BWR, 0u,
                                  (uint16_t)XEtherCATReg_AlControl, data, 2u,
                                  XETHERCAT_TX_BROADCAST_WRITE, true)) {
            xethercatMasterSetError(self, XEtherCATError_PortOpen, "广播复位发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;

    case XETHERCAT_PHASE_SCAN:
        if (self->m_scanIndex >= XETHERCAT_MAX_SLAVES || self->m_slaveCount >= XETHERCAT_MAX_SLAVES) {
            if (self->m_slaveCount == 0u) {
                xethercatMasterSetError(self, XEtherCATError_NoSlave, "未发现 EtherCAT 从站");
                return;
            }
            (void)xethercatMasterFinishScan(self);
            return;
        }
        /* 读 0x0000 起 4 字节：类型/版本/构建号；WKC=0 表示该位置无从站。
         * 自增地址线上值是 0 - position（网段逐跳 +1，到达被寻址那台为 0）。 */
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_APRD,
                                  xethercatMasterAutoAdp(self->m_scanIndex),
                                  (uint16_t)XEtherCATReg_Type,
                                  NULL, 4u, XETHERCAT_TX_REG_READ, false)) {
            xethercatMasterSetError(self, XEtherCATError_PortOpen, "扫描发送失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;

    case XETHERCAT_PHASE_READ_INFO1:
        if (!info) return;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_APRD,
                                  xethercatMasterAutoAdp(info->m_position),
                                  (uint16_t)XEtherCATReg_Type,
                                  NULL, 20u, XETHERCAT_TX_REG_READ, false)) {
            xethercatMasterSetError(self, XEtherCATError_Config, "读取从站信息失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;

    case XETHERCAT_PHASE_READ_INFO2:
        if (!info) return;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_APRD,
                                  xethercatMasterAutoAdp(info->m_position),
                                  (uint16_t)XEtherCATReg_AlStatus,
                                  NULL, 6u, XETHERCAT_TX_REG_READ, false)) {
            xethercatMasterSetError(self, XEtherCATError_Config, "读取 AL 状态失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;

    case XETHERCAT_PHASE_ASSIGN_ADDR:
        if (!info || !setup) return;
        station = xethercatMasterStationFor(self, self->m_cfgSlave);
        data[0] = (uint8_t)(station & 0xFFu);
        data[1] = (uint8_t)((station >> 8) & 0xFFu);
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_APWR,
                                  xethercatMasterAutoAdp(info->m_position),
                                  (uint16_t)XEtherCATReg_StationAddress,
                                  data, 2u, XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterSetError(self, XEtherCATError_Config, "写站地址失败");
            return;
        }
        info->m_stationAddress = station;
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;

    case XETHERCAT_PHASE_EEPROM_MASTER0:
        /* 把 EEPROM 访问权从 PDI 拿回主站（SOEM 启动序列：先写 2 再写 0）。 */
        if (!info) return;
        data[0] = 0x02u;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                                  info->m_stationAddress,
                                  (uint16_t)XEtherCATReg_EepromConfig,
                                  data, 1u, XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterSetError(self, XEtherCATError_Config, "写 EEPROM 配置失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;

    case XETHERCAT_PHASE_EEPROM_MASTER1:
        if (!info) return;
        data[0] = 0x00u;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                                  info->m_stationAddress,
                                  (uint16_t)XEtherCATReg_EepromConfig,
                                  data, 1u, XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterSetError(self, XEtherCATError_Config, "写 EEPROM 配置失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;

    case XETHERCAT_PHASE_SII_IDENTITY:
        /* 配置态读 SII：身份四元组（字 0x08~0x0F）+ 邮箱固定区（字 0x18~0x1C）。 */
        if (!info) return;
        if (!xethercatMasterSiiStart(self, (int)self->m_cfgSlave, 0u,
                                    0x0008u, 0x0015u,
                                    XETHERCAT_SII_TIMEOUT_DEF_MS, true)) {
            char text[128];
            XSnprintf(text, sizeof(text), "从站 %u 的 SII 读取失败",
                      (unsigned)self->m_cfgSlave);
            xethercatMasterSetError(self, XEtherCATError_Config, text);
            return;
        }
        break;

    case XETHERCAT_PHASE_MAILBOX0:
        if (!info || !setup) return;
        {
            /* 与 SDO 邮箱访问同源：SII 固定区优先，缺失时回落 ESI。 */
            uint16_t start = 0u;
            uint16_t len = 0u;
            xethercatMasterMailboxOf(self, self->m_cfgSlave, &start, &len, NULL, NULL);
            if (!xethercatMasterWriteSm(self, (uint16_t)XEtherCATReg_Sm0, start, len,
                                    setup->m_mailboxOutCtrl)) {
                xethercatMasterSetError(self, XEtherCATError_Config, "配置 SM0 失败");
                return;
            }
        }
        break;

    case XETHERCAT_PHASE_MAILBOX1:
        if (!info || !setup) return;
        {
            uint16_t start = 0u;
            uint16_t len = 0u;
            xethercatMasterMailboxOf(self, self->m_cfgSlave, NULL, NULL, &start, &len);
            if (!xethercatMasterWriteSm(self, (uint16_t)XEtherCATReg_Sm1, start, len,
                                    setup->m_mailboxInCtrl)) {
                xethercatMasterSetError(self, XEtherCATError_Config, "配置 SM1 失败");
                return;
            }
        }
        break;

    case XETHERCAT_PHASE_EEPROM_PDI:
        /* 请求 PREOP 之前把 EEPROM 访问权交还 PDI（SOEM：某些从站 init→preop
         * 需要 EEPROM 归 PDI）。 */
        if (!info) return;
        data[0] = 0x01u;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                                  info->m_stationAddress,
                                  (uint16_t)XEtherCATReg_EepromConfig,
                                  data, 1u, XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterSetError(self, XEtherCATError_Config, "写 EEPROM 配置失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;

    case XETHERCAT_PHASE_PREOP:
        if (!info) return;
        data[0] = (uint8_t)XEtherCATState_PreOp;
        data[1] = 0u;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                                  info->m_stationAddress, (uint16_t)XEtherCATReg_AlControl,
                                  data, 2u, XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterSetError(self, XEtherCATError_StateChange, "写 PREOP 失败");
            return;
        }
        xethercatMasterPoll(self, (uint8_t)XEtherCATState_PreOp, XETHERCAT_PHASE_WAIT_PREOP);
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;

    case XETHERCAT_PHASE_WAIT_PREOP:
    case XETHERCAT_PHASE_WAIT_SAFEOP:
    case XETHERCAT_PHASE_WAIT_OP: {
        if (!info) return;
        if (xethercatMasterNowMs() > self->m_pollDeadlineMs) {
            xethercatMasterSetError(self, XEtherCATError_StateChange,
                                "AL 状态切换超时");
            return;
        }
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPRD,
                                  info->m_stationAddress, (uint16_t)XEtherCATReg_AlStatus,
                                  NULL, 6u, XETHERCAT_TX_REG_READ, false)) {
            xethercatMasterSetError(self, XEtherCATError_StateChange, "读 AL 状态失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;
    }

    case XETHERCAT_PHASE_WD_PDI:
        /* 第二轮写 SM2 之前逐台写看门狗：PDI 看门狗 0x0410（0 = 不写）。 */
        if (!info) return;
        if (self->m_watchdogPdiMs == 0u) {
            self->m_phase = XETHERCAT_PHASE_WD_SM;
            xethercatMasterStep(self);
            return;
        }
        XEtherCAT_writeU16(data, xethercatMasterWatchdogTicks(self->m_watchdogPdiMs));
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                                  info->m_stationAddress,
                                  (uint16_t)0x0410u, data, 2u,
                                  XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterSetError(self, XEtherCATError_Config, "写 PDI 看门狗失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;

    case XETHERCAT_PHASE_WD_SM:
        /* 过程数据看门狗 0x0420：smMs 非 0 写配置值；smMs 为 0 而启用过
         * 看门狗配置（pdiMs 非 0）时写 0 关掉从站缺省看门狗。两者都 0 时
         * 一个寄存器都不写（缺省口径）。 */
        if (!info) return;
        if (self->m_watchdogSmMs == 0u && self->m_wdConfigured == 0u) {
            self->m_phase = XETHERCAT_PHASE_SM2;
            xethercatMasterStep(self);
            return;
        }
        memset(data, 0, sizeof(data));
        if (self->m_watchdogSmMs != 0u)
            XEtherCAT_writeU16(data, xethercatMasterWatchdogTicks(self->m_watchdogSmMs));
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                                  info->m_stationAddress,
                                  (uint16_t)0x0420u, data, 2u,
                                  XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterSetError(self, XEtherCATError_Config, "写过程数据看门狗失败");
            return;
        }
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;

    case XETHERCAT_PHASE_SM2:
        if (!setup) return;
        {
            uint8_t control = setup->m_outputCtrl;
            if (self->m_watchdogSmMs != 0u)
                control = (uint8_t)(control | XETHERCAT_SM_CONTROL_WD_TRIGGER);
            if (!xethercatMasterWriteSm(self, (uint16_t)XEtherCATReg_Sm2, setup->m_outputStart,
                                    setup->m_outputLen, control))
                xethercatMasterSetError(self, XEtherCATError_Config, "配置 SM2 失败");
        }
        break;

    case XETHERCAT_PHASE_SM3:
        if (!setup) return;
        if (!xethercatMasterWriteSm(self, (uint16_t)XEtherCATReg_Sm3, setup->m_inputStart,
                                setup->m_inputLen, setup->m_inputCtrl))
            xethercatMasterSetError(self, XEtherCATError_Config, "配置 SM3 失败");
        break;

    case XETHERCAT_PHASE_FMMU_OUT:
        if (!info || !setup) return;
        if (!xethercatMasterWriteFmmu(self, (uint16_t)XEtherCATReg_Fmmu0,
                                  info->m_outputOffset, setup->m_outputLen,
                                  setup->m_outputStart, 2u))
            xethercatMasterSetError(self, XEtherCATError_Config, "配置 FMMU0 失败");
        break;

    case XETHERCAT_PHASE_FMMU_IN:
        if (!info || !setup) return;
        if (!xethercatMasterWriteFmmu(self, (uint16_t)(XEtherCATReg_Fmmu0 + 16u),
                                  (uint32_t)self->m_outputTotal + info->m_inputOffset,
                                  setup->m_inputLen, setup->m_inputStart, 1u))
            xethercatMasterSetError(self, XEtherCATError_Config, "配置 FMMU1 失败");
        break;

    case XETHERCAT_PHASE_SAFEOP:
        if (!info) return;
        data[0] = (uint8_t)XEtherCATState_SafeOp;
        data[1] = 0u;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                                  info->m_stationAddress, (uint16_t)XEtherCATReg_AlControl,
                                  data, 2u, XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterSetError(self, XEtherCATError_StateChange, "写 SAFEOP 失败");
            return;
        }
        xethercatMasterPoll(self, (uint8_t)XEtherCATState_SafeOp, XETHERCAT_PHASE_WAIT_SAFEOP);
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;

    case XETHERCAT_PHASE_OP_PREROLL:
        xethercatMasterSendPreRunData(self);
        break;

    case XETHERCAT_PHASE_OP:
        if (!info) return;
        data[0] = (uint8_t)XEtherCATState_Op;
        data[1] = 0u;
        if (!xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                                  info->m_stationAddress, (uint16_t)XEtherCATReg_AlControl,
                                  data, 2u, XETHERCAT_TX_REG_WRITE, true)) {
            xethercatMasterSetError(self, XEtherCATError_StateChange, "写 OP 失败");
            return;
        }
        xethercatMasterPoll(self, (uint8_t)XEtherCATState_Op, XETHERCAT_PHASE_WAIT_OP);
        xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
        break;

    case XETHERCAT_PHASE_RUN:
        break;

    default:
        break;
    }
}

/* ==================== 事务完成/超时 ==================== */

static void xethercatMasterOnCycleDone(XEtherCATMaster* self, const XEtherCATDatagram* dg);
static void xethercatMasterOnCycleFrmw(XEtherCATMaster* self, const XEtherCATDatagram* dg);

static void xethercatMasterOnTxDone(XEtherCATMaster* self, const XEtherCATDatagram* dg)
{
    bool ok;

    if (!self || !dg) return;
    /* 恢复序列的帧一律走恢复状态机（SYNC 激活例外：它借主站的 SYNC 序列，
     * 完成事件由 m_phase == SYNC 分支收口）。 */
    if (self->m_recoverActive && self->m_phase != XETHERCAT_PHASE_SYNC) {
        xethercatMasterRecoverOnTxDone(self, dg);
        return;
    }
    ok = dg->m_wkc > 0u;
    if (!ok) {
        /* 异步寄存器读写：帧回到但 WKC=0（从站不认这次访问）→ WorkingCounter。 */
        if (self->m_txKind == (uint8_t)XETHERCAT_TX_REG_RW) {
            xethercatMasterRegFinish(self, XEtherCATError_WorkingCounter, NULL);
            return;
        }
        /* SII 事务无应答/WKC=0：整个请求按超时收口（不走通用配置重试路径）。 */
        if (self->m_siiActive &&
            (self->m_txKind == XETHERCAT_TX_SII_STATUS ||
             self->m_txKind == XETHERCAT_TX_SII_CMD ||
             self->m_txKind == XETHERCAT_TX_SII_DATA)) {
            xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
            return;
        }
        /* 中止帧无应答：它不是 SDO 事务本身，直接推进队列。 */
        if (self->m_txKind == XETHERCAT_TX_MAILBOX_ABORT) {
            xethercatMasterSdoBeginNext(self);
            return;
        }
        /* SDO 邮箱事务失败：收口当前 SDO，推进队列。 */
        if (self->m_txKind == XETHERCAT_TX_MAILBOX_WRITE ||
            self->m_txKind == XETHERCAT_TX_MAILBOX_POLL ||
            self->m_txKind == XETHERCAT_TX_MAILBOX_READ) {
            xethercatMasterSdoFail(self, XEtherCATError_Timeout);
            xethercatMasterSdoBeginNext(self);
            return;
        }
        /* 读/写都没有从站应答：按事务失败处理（周期另有路径）。 */
        if (self->m_txKind == XETHERCAT_TX_PRERUN) {
            if (self->m_phase == XETHERCAT_PHASE_WAIT_OP) {
                /* OP 等待期的持续过程数据无应答：记周期错误，继续轮询状态。 */
                ++self->m_stats.m_cycleErrors;
                xethercatMasterScheduleDelay(self, XETHERCAT_STATE_POLL_MS);
                return;
            }
            if (self->m_txRetries < XETHERCAT_TX_RETRY_MAX) {
                ++self->m_txRetries;
                ++self->m_stats.m_retries;
                xethercatMasterStep(self);
                return;
            }
            xethercatMasterSetError(self, XEtherCATError_Config, "OP 前过程数据无应答");
            return;
        }
        if (self->m_txKind == XETHERCAT_TX_CYCLE) {
            xethercatMasterOnCycleDone(self, dg);
            return;
        }
        /* DC 轮 / SYNC 激活无应答：逐台步骤立即按配置失败收口；广播步骤先重发
         * 再收口（SOEM 对广播写只看超时/重发，施工单订正 2）。 */
        if (self->m_phase == XETHERCAT_PHASE_DC_ROUND) {
            if (xethercatMasterDcPerSlave(self)) {
                xethercatMasterDcFail(self, "无应答（WKC=0）");
                return;
            }
            if (self->m_txRetries < XETHERCAT_TX_RETRY_MAX) {
                ++self->m_txRetries;
                ++self->m_stats.m_retries;
                xethercatMasterDcStep(self);
                return;
            }
            xethercatMasterDcFail(self, "无应答（WKC=0）");
            return;
        }
        if (self->m_phase == XETHERCAT_PHASE_SYNC) {
            xethercatMasterDcFail(self, "无应答（WKC=0）");
            return;
        }
        if (self->m_txRetries < XETHERCAT_TX_RETRY_MAX) {
            ++self->m_txRetries;
            ++self->m_stats.m_retries;
            xethercatMasterStep(self);
            return;
        }
        if (self->m_phase == XETHERCAT_PHASE_SCAN) {
            if (self->m_slaveCount > 0u) {
                (void)xethercatMasterFinishScan(self);
            } else {
                xethercatMasterSetError(self, XEtherCATError_NoSlave, "未发现 EtherCAT 从站");
            }
            return;
        }
        xethercatMasterSetError(self, XEtherCATError_Config, "配置事务无应答");
        return;
    }
    self->m_txRetries = 0u;

    switch (self->m_txKind) {
    case XETHERCAT_TX_MAILBOX_WRITE:
        /* 邮箱请求已放入 SM0；开始轮询 SM1 状态。 */
        if (!self->m_sdoActive) return;
        if (!xethercatMasterSdoSendPoll(self)) {
            xethercatMasterSdoFail(self, XEtherCATError_Mailbox);
            xethercatMasterSdoBeginNext(self);
        }
        return;
    case XETHERCAT_TX_MAILBOX_ABORT:
        /* 中止帧（尽力而为）：帧完成/无人应答后推进 SDO 队列。 */
        xethercatMasterSdoBeginNext(self);
        return;
    case XETHERCAT_TX_MAILBOX_POLL:
        self->m_sdoRxLen = (uint16_t)(dg->m_dataLen > sizeof(self->m_cfgData)
                                          ? sizeof(self->m_cfgData) : dg->m_dataLen);
        if (dg->m_dataLen > 0u) {
            uint32_t n = dg->m_dataLen;
            if (n > sizeof(self->m_cfgData)) n = sizeof(self->m_cfgData);
            memcpy(self->m_cfgData, dg->m_data, n);
        }
        xethercatMasterSdoStep(self);
        return;
    case XETHERCAT_TX_MAILBOX_READ:
        self->m_sdoRxLen = (uint16_t)(dg->m_dataLen > sizeof(self->m_cfgData)
                                          ? sizeof(self->m_cfgData) : dg->m_dataLen);
        if (dg->m_dataLen > 0u) {
            uint32_t n = dg->m_dataLen;
            if (n > sizeof(self->m_cfgData)) n = sizeof(self->m_cfgData);
            memcpy(self->m_cfgData, dg->m_data, n);
        }
        xethercatMasterSdoStep(self);
        return;

    case XETHERCAT_TX_SII_STATUS:
    case XETHERCAT_TX_SII_CMD:
    case XETHERCAT_TX_SII_DATA:
        if (!self->m_siiActive) return;
        if (self->m_txLen == 0u || self->m_txLen > sizeof(self->m_cfgData) ||
            dg->m_dataLen < self->m_txLen) {
            xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
            return;
        }
        memcpy(self->m_cfgData, dg->m_data, self->m_txLen);
        xethercatMasterSiiStep(self);
        return;

    case XETHERCAT_TX_REG_READ:
        if (self->m_txLen <= sizeof(self->m_cfgData))
            memcpy(self->m_cfgData, dg->m_data, self->m_txLen);
        /* 按当前阶段解释读回数据 */
        switch (self->m_phase) {
        case XETHERCAT_PHASE_DC_ROUND:
            xethercatMasterDcDone(self, dg);
            return;
        case XETHERCAT_PHASE_SYNC:
            xethercatMasterSyncDone(self, dg);
            return;
        case XETHERCAT_PHASE_SCAN:
            if (self->m_slaveCount < XETHERCAT_MAX_SLAVES) {
                XEtherCATSlaveInfo* info = &self->m_slaves[self->m_slaveCount];
                memset(info, 0, sizeof(*info));
                info->m_position = self->m_scanIndex;
                /* 身份读回前先按从站下标预置配置下标（写站地址阶段用）；
                 * SII 身份读回后覆盖为按身份实际选中的配置。 */
                info->m_setupIndex = (uint8_t)(self->m_setupCount == 1 ? 0 : self->m_slaveCount);
                if (self->m_txLen >= 4u) {
                    info->m_type = self->m_cfgData[0];
                    info->m_revision = self->m_cfgData[1];
                    info->m_build = XEtherCAT_readU16(self->m_cfgData + 2u);
                }
                ++self->m_slaveCount;
            }
            ++self->m_scanIndex;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_READ_INFO1:
            if (self->m_cfgSlave < self->m_slaveCount) {
                XEtherCATSlaveInfo* info = &self->m_slaves[self->m_cfgSlave];
                uint16_t al;
                if (self->m_txLen >= 20u) {
                    info->m_type = self->m_cfgData[0];
                    info->m_revision = self->m_cfgData[1];
                    info->m_build = XEtherCAT_readU16(self->m_cfgData + 2u);
                    info->m_fmmuCount = self->m_cfgData[4];
                    info->m_smCount = self->m_cfgData[5];
                    info->m_ramSize = XEtherCAT_readU16(self->m_cfgData + 6u);
                    /* 0x0008 特性 bit2 = 支持分布式时钟（SOEM ec_config.c 270~278）。 */
                    info->m_hasDc = (uint8_t)((self->m_cfgData[8] & XETHERCAT_FEATURE_DC)
                                                  ? 1u : 0u);
                    info->m_alias = XEtherCAT_readU16(self->m_cfgData + 0x12u);
                }
                al = XEtherCAT_readU16(self->m_cfgData + 0x10u);
                info->m_stationAddress = al;
                self->m_phase = XETHERCAT_PHASE_READ_INFO2;
                xethercatMasterStep(self);
            }
            return;
        case XETHERCAT_PHASE_READ_INFO2:
            if (self->m_cfgSlave < self->m_slaveCount) {
                if (self->m_txLen >= 6u) {
                    /* 启动期的状态/状态码变化也走统一口径（发 slaveStateChanged）。 */
                    xethercatMasterApplySlaveState(
                        self, (uint16_t)self->m_cfgSlave, true,
                        XEtherCAT_readU16(self->m_cfgData + 0u),
                        XEtherCAT_readU16(self->m_cfgData + 4u));
                }
                self->m_phase = XETHERCAT_PHASE_ASSIGN_ADDR;
                xethercatMasterStep(self);
            }
            return;
        case XETHERCAT_PHASE_WAIT_PREOP:
        case XETHERCAT_PHASE_WAIT_SAFEOP:
        case XETHERCAT_PHASE_WAIT_OP: {
            uint16_t status = self->m_txLen >= 2u ? XEtherCAT_readU16(self->m_cfgData) : 0u;
            uint16_t code = self->m_txLen >= 6u ? XEtherCAT_readU16(self->m_cfgData + 4u) : 0u;
            uint8_t state = (uint8_t)(status & XETHERCAT_AL_STATE_MASK);
            if (self->m_cfgSlave < self->m_slaveCount && self->m_txLen >= 6u) {
                /* 启动期状态变化与运行期同一口径（发 slaveStateChanged）。 */
                xethercatMasterApplySlaveState(self, (uint16_t)self->m_cfgSlave, true,
                                               status, code);
            }
            if ((status & XETHERCAT_AL_ERROR_BIT) != 0u) {
                if (self->m_pollRetries < 3u) {
                    uint8_t ack[2];
                    ++self->m_pollRetries;
                    ack[0] = (uint8_t)(self->m_txDesiredState | XETHERCAT_AL_ACK_ERROR);
                    ack[1] = 0u;
                    (void)xethercatMasterSendFrame(self, (uint8_t)XEtherCATCommand_FPWR,
                                               self->m_slaves[self->m_cfgSlave].m_stationAddress,
                                               (uint16_t)XEtherCATReg_AlControl, ack, 2u,
                                               XETHERCAT_TX_REG_WRITE, true);
                    xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
                    return;
                }
                {
                    char text[160];
                    XSnprintf(text, sizeof(text),
                              "从站 %d AL 状态切换失败（AL Status=0x%04X，状态码=0x%04X）",
                              (int)self->m_cfgSlave, (unsigned)status,
                              (unsigned)code);
                    xethercatMasterSetError(self, XEtherCATError_StateChange, text);
                }
                return;
            }
            if (state == self->m_txDesiredState) {
                if (self->m_phase == XETHERCAT_PHASE_WAIT_PREOP) {
                    /* 到达 PREOP 后先读回 PDO 分配/映射并与配置核对（进下一台之前）。 */
                    xethercatMasterPdoCheckBegin(self);
                } else if (self->m_phase == XETHERCAT_PHASE_WAIT_SAFEOP) {
                    xethercatMasterNextAfterSafeop(self);
                } else {
                    xethercatMasterNextOp(self);
                }
                return;
            }
            if (self->m_pollRetries < XETHERCAT_STATE_POLL_MAX) {
                ++self->m_pollRetries;
                /* 等待 OP 期间持续发过程数据（SOEM sample 同款），避免从站
                 * 在状态切换窗口里看不到过程数据；每轮状态读后补一拍 LRW。 */
                if (self->m_phase == XETHERCAT_PHASE_WAIT_OP &&
                    (uint32_t)self->m_outputTotal + (uint32_t)self->m_inputTotal > 0u) {
                    if (!xethercatMasterSendProcessData(self, XETHERCAT_TX_PRERUN)) {
                        xethercatMasterSetError(self, XEtherCATError_Config,
                                            "OP 等待期过程数据发送失败");
                        return;
                    }
                    return;
                }
                xethercatMasterScheduleDelay(self, XETHERCAT_STATE_POLL_MS);
                return;
            }
            xethercatMasterSetError(self, XEtherCATError_StateChange, "AL 状态未达到目标");
            return;
        }
        default:
            break;
        }
        return;

    case XETHERCAT_TX_REG_WRITE:
    case XETHERCAT_TX_BROADCAST_WRITE:
        switch (self->m_phase) {
        case XETHERCAT_PHASE_DC_ROUND:
            xethercatMasterDcDone(self, dg);
            return;
        case XETHERCAT_PHASE_SYNC:
            xethercatMasterSyncDone(self, dg);
            return;
        case XETHERCAT_PHASE_RESET_ALL:
            self->m_slaveCount = 0u;
            self->m_scanIndex = 0u;
            self->m_phase = XETHERCAT_PHASE_SCAN;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_ASSIGN_ADDR:
            self->m_phase = XETHERCAT_PHASE_EEPROM_MASTER0;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_EEPROM_MASTER0:
            self->m_phase = XETHERCAT_PHASE_EEPROM_MASTER1;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_EEPROM_MASTER1:
            self->m_phase = XETHERCAT_PHASE_SII_IDENTITY;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_MAILBOX0:
            self->m_phase = XETHERCAT_PHASE_MAILBOX1;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_MAILBOX1:
            self->m_phase = XETHERCAT_PHASE_EEPROM_PDI;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_EEPROM_PDI:
            self->m_phase = XETHERCAT_PHASE_PREOP;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_PREOP:
            xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
            return; /* 由随后 WAIT_* 轮询推进 */
        case XETHERCAT_PHASE_WD_PDI:
            self->m_phase = XETHERCAT_PHASE_WD_SM;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_WD_SM:
            self->m_phase = XETHERCAT_PHASE_SM2;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_SM2:
            self->m_phase = XETHERCAT_PHASE_SM3;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_SM3:
            self->m_phase = XETHERCAT_PHASE_FMMU_OUT;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_FMMU_OUT:
            self->m_phase = XETHERCAT_PHASE_FMMU_IN;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_FMMU_IN:
            self->m_phase = XETHERCAT_PHASE_SAFEOP;
            xethercatMasterStep(self);
            return;
        case XETHERCAT_PHASE_SAFEOP:
            xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
            return;
        case XETHERCAT_PHASE_OP:
            xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
            return;
        default:
            /* 状态轮询期间的 ACK 写：回到对应轮询阶段。 */
            if (self->m_phase == XETHERCAT_PHASE_WAIT_PREOP ||
                self->m_phase == XETHERCAT_PHASE_WAIT_SAFEOP ||
                self->m_phase == XETHERCAT_PHASE_WAIT_OP) {
                xethercatMasterStep(self);
                return;
            }
            xethercatMasterSetError(self, XEtherCATError_Config, "写事务阶段不匹配");
            return;
        }

    case XETHERCAT_TX_PRERUN:
        if (self->m_phase == XETHERCAT_PHASE_WAIT_OP) {
            /* OP 等待期的持续过程数据：只记录 WKC，继续轮询（不按预发帧的
             * 严格 Config 语义收口；状态轮询超时仍会收口整轮配置）。 */
            self->m_lastWkc = dg->m_wkc;
            if (dg->m_wkc != self->m_expectedWkc)
                ++self->m_stats.m_cycleErrors;
            xethercatMasterScheduleDelay(self, XETHERCAT_STATE_POLL_MS);
            return;
        }
        /* OP 轮前的预发过程数据：WKC 必须等于布局期望值，否则 fail-closed。 */
        if (dg->m_wkc != self->m_expectedWkc) {
            char text[128];
            XSnprintf(text, sizeof(text),
                      "OP 前过程数据 WKC 不符（期望 %u，实际 %u）",
                      (unsigned)self->m_expectedWkc, (unsigned)dg->m_wkc);
            xethercatMasterSetError(self, XEtherCATError_Config, text);
            return;
        }
        self->m_cfgSlave = 0u;
        self->m_phase = XETHERCAT_PHASE_OP;
        xethercatMasterStep(self);
        return;

    case XETHERCAT_TX_CYCLE:
        xethercatMasterOnCycleDone(self, dg);
        return;

    case XETHERCAT_TX_REG_RW:
        /* 定向 FPWR/FPRD：WKC 必须等于 1（单台被寻址）。 */
        if (dg->m_wkc != 1u) {
            xethercatMasterRegFinish(self, XEtherCATError_WorkingCounter, NULL);
            return;
        }
        xethercatMasterRegFinish(self, XEtherCATError_None, dg);
        return;

    default:
        return;
    }
}

static void xethercatMasterOnTimeout(XEtherCATMaster* self)
{
    if (!self) return;
    self->m_txOutstanding = 0u;
    self->m_timerMode = XETHERCAT_TIMER_NONE;
    ++self->m_stats.m_timeouts;

    /* 恢复序列的帧超时：交给恢复状态机（等待步骤超时重发/轮询，其它失败）。 */
    if (self->m_recoverActive && self->m_phase != XETHERCAT_PHASE_SYNC) {
        xethercatMasterRecoverOnTimeout(self);
        return;
    }
    /* 异步寄存器读写超时。 */
    if (self->m_txKind == (uint8_t)XETHERCAT_TX_REG_RW) {
        xethercatMasterRegFinish(self, XEtherCATError_Timeout, NULL);
        return;
    }

    /* SII 帧在途超时：整个请求按超时收口（不进入通用配置重试）。 */
    if (self->m_siiActive &&
        (self->m_txKind == XETHERCAT_TX_SII_STATUS ||
         self->m_txKind == XETHERCAT_TX_SII_CMD ||
         self->m_txKind == XETHERCAT_TX_SII_DATA)) {
        xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
        return;
    }
    if (self->m_txKind == XETHERCAT_TX_MAILBOX_ABORT) {
        /* 中止帧超时：SDO 已收口，只推进队列。 */
        xethercatMasterSdoBeginNext(self);
        return;
    }
    if (self->m_sdoActive &&
        (self->m_txKind == XETHERCAT_TX_MAILBOX_WRITE ||
         self->m_txKind == XETHERCAT_TX_MAILBOX_POLL ||
         self->m_txKind == XETHERCAT_TX_MAILBOX_READ)) {
        xethercatMasterSdoFail(self, XEtherCATError_Timeout);
        xethercatMasterSdoBeginNext(self);
        return;
    }
    /* DC 轮 / SYNC 激活超时：广播步骤先重发，逐台步骤直接按配置失败收口。 */
    if (self->m_phase == XETHERCAT_PHASE_DC_ROUND) {
        if (!xethercatMasterDcPerSlave(self) &&
            self->m_txRetries < XETHERCAT_TX_RETRY_MAX) {
            ++self->m_txRetries;
            ++self->m_stats.m_retries;
            xethercatMasterDcStep(self);
            return;
        }
        xethercatMasterDcFail(self, "事务超时");
        return;
    }
    if (self->m_phase == XETHERCAT_PHASE_SYNC) {
        xethercatMasterDcFail(self, "事务超时");
        return;
    }
    if (self->m_txKind == XETHERCAT_TX_PRERUN) {
        if (self->m_phase == XETHERCAT_PHASE_WAIT_OP) {
            ++self->m_stats.m_cycleErrors;
            xethercatMasterScheduleDelay(self, XETHERCAT_STATE_POLL_MS);
            return;
        }
        xethercatMasterSetError(self, XEtherCATError_Config, "OP 前过程数据超时");
        return;
    }
    if (self->m_txKind == XETHERCAT_TX_CYCLE) {
        ++self->m_stats.m_cycleErrors;
        ++self->m_consecutiveErrors;
        if (self->m_consecutiveErrors >= XETHERCAT_CYCLE_ERROR_LIMIT)
            xethercatMasterCycleFail(self, XEtherCATError_Timeout, "周期帧连续超时");
        return;
    }
    if (self->m_txRetries < XETHERCAT_TX_RETRY_MAX && self->m_state != XEtherCATMasterState_Error) {
        ++self->m_txRetries;
        ++self->m_stats.m_retries;
        xethercatMasterStep(self);
        return;
    }
    if (self->m_phase == XETHERCAT_PHASE_SCAN && self->m_slaveCount > 0u) {
        (void)xethercatMasterFinishScan(self);
        return;
    }
    xethercatMasterSetError(self, XEtherCATError_Timeout, "配置事务超时");
}

/* ==================== 周期过程数据 ==================== */

/**
 * @brief 发一个周期帧：过程数据 LRW +（有参考时钟从站时）FRMW + AL 状态轮转读。
 * @details 照 SOEM ecx_send_processdata_group（ec_main.c 2664~2670 行）：同一帧
 *          里 LRW 之后拼 FRMW（ADP = 参考时钟从站的站地址、ADO = 0x0910、8 字节）。
 *          FRMW 的初始数据取上一周期读到的参考时间（SOEM context->DCtime 同款），
 *          参考从站把自己的 0x0910 读进数据报，其余支持 DC 的从站把数据报值写进
 *          自己的同一 ADO（ecx_FRMW 的 following-slaves-write-same-ADO 语义）。
 *          最后再拼一个 FPRD 0x0130 起 6 字节（AL 状态 + AL 状态码），目标从站
 *          按 m_statePollIndex 轮转（每帧一台）。
 *          每个数据报的命令/索引记在 m_cycleCmd/m_cycleIndex，收帧时按「命令 +
 *          索引」逐个对回；非周期帧仍走单数据报的 xethercatMasterSendFrame。
 * @return 已发出 true；未打开端口/无过程数据/组帧失败 false。
 */
static bool xethercatMasterSendCycleFrame(XEtherCATMaster* self)
{
    XEtherCATFrameBuilder builder;
    uint8_t frame[XETHERCAT_MAX_FRAME_LEN];
    uint8_t data[XETHERCAT_MAX_PROCESS_BYTES];
    uint8_t frmwData[8];
    uint32_t frameLen = 0u;
    uint16_t len;
    uint16_t ref;
    uint8_t dgIndex = 0u;
    uint16_t pollSlave;

    if (!self || !self->m_port) return false;
    if (!XEtherCATPort_isOpen(self->m_port)) return false;
    len = (uint16_t)(self->m_outputTotal + self->m_inputTotal);
    if (len == 0u || len > sizeof(data)) return false;
    memset(data, 0, len);
    if (self->m_outputTotal > 0u)
        memcpy(data, self->m_outputImage, self->m_outputTotal);
    if (!XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame),
                                    XEtherCATPort_destinationMac(self->m_port),
                                    XEtherCATPort_sourceMac(self->m_port)))
        return false;

    /* 第 1 个数据报：过程数据 LRW（逻辑地址 0）。 */
    self->m_txIndex = (uint8_t)(self->m_txIndexCounter++);
    self->m_cycleCmd[dgIndex] = (uint8_t)XEtherCATCommand_LRW;
    self->m_cycleIndex[dgIndex] = self->m_txIndex;
    if (!XEtherCATFrameBuilder_addDatagram(&builder, (uint8_t)XEtherCATCommand_LRW,
                                           self->m_cycleIndex[dgIndex], 0u, 0u,
                                           data, len, NULL))
        return false;
    ++dgIndex;

    /* 第 2 个数据报：FRMW（仅当 DC 轮确定过参考时钟从站）。 */
    ref = self->m_dcRefSlave;
    if (ref < self->m_slaveCount) {
        uint8_t frmwIndex = (uint8_t)(self->m_txIndexCounter++);
        memset(frmwData, 0, sizeof(frmwData));
        xethercatMasterWriteU64(frmwData, self->m_dcTimeNs);
        if (!XEtherCATFrameBuilder_addDatagram(&builder, (uint8_t)XEtherCATCommand_FRMW,
                                               frmwIndex,
                                               self->m_slaves[ref].m_stationAddress,
                                               (uint16_t)XEtherCATReg_DcSysTime,
                                               frmwData, 8u, NULL))
            return false;
        self->m_cycleCmd[dgIndex] = (uint8_t)XEtherCATCommand_FRMW;
        self->m_cycleIndex[dgIndex] = frmwIndex;
        ++dgIndex;
    }

    /* 第 3 个数据报：AL 状态轮转读（FPRD 0x0130 起 6 字节，每帧一台从站）。
     * 期望 WKC = 1；不为 1 时把该台状态记为未知并计 m_pollErrors。 */
    pollSlave = 0u;
    if (self->m_slaveCount > 0u) {
        uint8_t pollIndex = (uint8_t)(self->m_txIndexCounter++);
        pollSlave = (uint16_t)self->m_statePollIndex;
        if (pollSlave >= self->m_slaveCount) pollSlave = 0u;
        if (!XEtherCATFrameBuilder_addDatagram(&builder, (uint8_t)XEtherCATCommand_FPRD,
                                               pollIndex,
                                               self->m_slaves[pollSlave].m_stationAddress,
                                               (uint16_t)XEtherCATReg_AlStatus,
                                               NULL, 6u, NULL))
            return false;
        self->m_cycleCmd[dgIndex] = (uint8_t)XEtherCATCommand_FPRD;
        self->m_cycleIndex[dgIndex] = pollIndex;
        self->m_statePollSlave = (uint8_t)pollSlave;
        self->m_statePollIndex = (uint32_t)((pollSlave + 1u) % self->m_slaveCount);
        ++dgIndex;
    }
    self->m_cycleDgCount = dgIndex;
    if (!XEtherCATFrameBuilder_finish(&builder, &frameLen)) return false;

    self->m_txCommand = self->m_cycleCmd[0];
    self->m_txKind = (uint8_t)XETHERCAT_TX_CYCLE;
    self->m_txLen = len;
    self->m_txOutstanding = 1u;
    if (!XEtherCATPort_sendFrame(self->m_port, frame, frameLen)) {
        self->m_txOutstanding = 0u;
        return false;
    }
    return true;
}

static void xethercatMasterStartCycle(XEtherCATMaster* self)
{
    uint16_t len;
    if (!self) return;
    if (self->m_state != XEtherCATMasterState_Operational ||
        self->m_phase != XETHERCAT_PHASE_RUN ||
        self->m_txOutstanding || self->m_sdoActive || self->m_siiActive ||
        self->m_regActive)
        return;
    len = (uint16_t)(self->m_outputTotal + self->m_inputTotal);
    if (len == 0u || len > XETHERCAT_MAX_PROCESS_BYTES) return;
    if (!xethercatMasterSendCycleFrame(self)) {
        ++self->m_stats.m_cycleErrors;
        return;
    }
    self->m_cycleTimeoutMs = self->m_cycleMs * 2u;
    if (self->m_cycleTimeoutMs < XETHERCAT_CYCLE_TIMEOUT_MIN_MS)
        self->m_cycleTimeoutMs = XETHERCAT_CYCLE_TIMEOUT_MIN_MS;
    xethercatMasterArmTimer(self, self->m_cycleTimeoutMs, XETHERCAT_TIMER_TX);
}

/**
 * @brief 处理周期帧里的 FRMW 数据报：检查 WKC、记录参考时钟时间与主从偏差。
 * @details 期望 WKC = 参与 FRMW 的 DC 从站数（被寻址的参考从站读成功 +1、其余
 *          支持 DC 的从站写成功 +1，ET1100 Section I §2.4 Table 5 / §2.5 Table 7）。
 *          实际值不等于期望值（或数据短于 8 字节）只记 m_dcWkcErrors：FRMW 失败
 *          不影响过程数据、不单独进 Error。成功时把参考从站 0x0910 的读回值存成
 *          dcTime，并把「该值 − 收帧这一刻主站时钟源读数」存成 dcOffset（含一帧
 *          往返的抖动，见 XEtherCATMaster_dcOffset 注释）。
 */
static void xethercatMasterOnCycleFrmw(XEtherCATMaster* self, const XEtherCATDatagram* dg)
{
    uint64_t t;
    uint64_t now;

    if (!self || !dg || self->m_dcExpectedWkc == 0u) return;
    if (dg->m_wkc != self->m_dcExpectedWkc || dg->m_dataLen < 8u) {
        ++self->m_stats.m_dcWkcErrors;
        return;
    }
    t = xethercatMasterReadU64(dg->m_data);
    now = xethercatMasterDcClockNow(self);
    self->m_dcTimeNs = t;
    self->m_dcOffsetNs = (int64_t)(t - now);
    self->m_dcTimeValid = 1u;
    ++self->m_stats.m_dcFrames;
}

/**
 * @brief 把一台从站的 AL 状态/状态码写进从站信息；与上一次不同就发
 *        slaveStateChanged 信号。
 * @details 轮转读失败（WKC != 1）时按「未知」处理（status/code 都记 0），
 *          不在这里计 m_pollErrors（由调用方按场景计）。
 */
static void xethercatMasterApplySlaveState(XEtherCATMaster* self, uint16_t index,
                                           bool known, uint16_t status, uint16_t code)
{
    XEtherCATSlaveInfo* info;
    uint16_t newStatus;
    uint16_t newCode;

    if (!self || index >= self->m_slaveCount) return;
    info = &self->m_slaves[index];
    newStatus = known ? status : 0u;
    newCode = known ? code : 0u;
    if (info->m_alStatus == newStatus && info->m_alStatusCode == newCode) return;
    info->m_alStatus = newStatus;
    info->m_alStatusCode = newCode;
    XEtherCATMaster_slaveStateChanged_signal(self);
}

/**
 * @brief 处理周期帧里的 AL 状态轮转读数据报（FPRD 0x0130 起 6 字节）。
 * @details 期望 WKC = 1；不为 1（或数据不足 6 字节）时该台状态记为未知
 *          （状态 0、状态码 0）并计入 m_pollErrors，不单独进 Error。
 */
static void xethercatMasterOnCycleAl(XEtherCATMaster* self, const XEtherCATDatagram* dg)
{
    uint16_t status = 0u;
    uint16_t code = 0u;
    bool known = false;

    if (!self || !dg) return;
    if (dg->m_wkc == 1u && dg->m_dataLen >= 6u) {
        status = XEtherCAT_readU16(dg->m_data);
        code = XEtherCAT_readU16(dg->m_data + 4u);
        known = true;
    } else {
        ++self->m_stats.m_pollErrors;
    }
    xethercatMasterApplySlaveState(self, (uint16_t)self->m_statePollSlave, known, status, code);
}

/**
 * @brief 周期连续失败达上限时的收口：优先报「哪台从站离开了 OP」。
 * @details 取第一个最近一次轮转读到的状态不是 OP 的从站，文本给
 *          「从站 N 离开 OP（状态=0x%02X，状态码=0x%04X）」；都还在 OP
 *          （或尚未读到）时用调用方给的回落文本。自动恢复打开时改走一次
 *          recover（不进 Error）。
 */
static void xethercatMasterCycleFail(XEtherCATMaster* self, XEtherCATError code,
                                     const char* fallback)
{
    char text[160];
    int first = -1;
    uint8_t state = 0u;
    uint16_t statusCode = 0u;
    uint16_t i;

    if (!self) return;
    for (i = 0u; i < self->m_slaveCount; ++i) {
        if ((self->m_slaves[i].m_alStatus & XETHERCAT_AL_STATE_MASK) !=
            (uint16_t)XEtherCATState_Op) {
            first = (int)i;
            state = (uint8_t)(self->m_slaves[i].m_alStatus & XETHERCAT_AL_STATE_MASK);
            statusCode = self->m_slaves[i].m_alStatusCode;
            break;
        }
    }
    if (first >= 0) {
        XSnprintf(text, sizeof(text), "从站 %d 离开 OP（状态=0x%02X，状态码=0x%04X）",
                  first, (unsigned)state, (unsigned)statusCode);
    } else {
        XSnprintf(text, sizeof(text), "%s", fallback ? fallback : "过程数据 WKC 不符");
    }
    if (self->m_autoRecover != 0u &&
        self->m_state == XEtherCATMasterState_Operational) {
        xethercatMasterRecoverBegin(self, true);
        return;
    }
    xethercatMasterSetError(self, code, text);
}

static void xethercatMasterOnCycleDone(XEtherCATMaster* self, const XEtherCATDatagram* dg)
{
    uint16_t wkc;
    if (!self || !dg) return;
    wkc = dg->m_wkc;
    self->m_lastWkc = wkc;
    if (wkc != self->m_expectedWkc) {
        ++self->m_stats.m_cycleErrors;
        ++self->m_consecutiveErrors;
        if (self->m_consecutiveErrors >= XETHERCAT_CYCLE_ERROR_LIMIT)
            xethercatMasterCycleFail(self, XEtherCATError_WorkingCounter, "过程数据 WKC 不符");
        return;
    }
    if (dg->m_dataLen >= (uint16_t)(self->m_outputTotal + self->m_inputTotal) &&
        self->m_inputTotal > 0u) {
        memcpy(self->m_inputImage, dg->m_data + self->m_outputTotal,
               self->m_inputTotal);
    }
    self->m_consecutiveErrors = 0u;
    ++self->m_stats.m_cycles;
    ++self->m_cycleSerial;
    XEtherCATMaster_cycleCompleted_signal(self);
    xethercatMasterSdoBeginNext(self);
    xethercatMasterRegBeginNext(self);
}

/* ==================== 异步寄存器读写（运行期诊断用） ==================== */

/**
 * @brief 队列视图助手：XCircularQueue 的内存布局以 XContainer 开头，
 *        框架的通用容器 API 收 XQueueBase 或 XContainer 指针，这里做一次
 *        显式转换（C 里指针类型不匹配只是告警，而 EtherCAT 文件要求零告警）。
 */
static XQueueBase* xethercatMasterRegQueue(XEtherCATMaster* self)
{
    return (XQueueBase*)&self->m_regQueue;
}

static const XContainer* xethercatMasterRegQueueConst(const XEtherCATMaster* self)
{
    return (const XContainer*)&self->m_regQueue;
}

/** @brief 取队头请求（框架 XCircularQueue 的 top 指针，借用）。 */
static struct XEtherCATMasterRegReq* xethercatMasterRegTop(XEtherCATMaster* self)
{
    if (!self) return NULL;
    return (struct XEtherCATMasterRegReq*)XCircularQueue_top_base(
        xethercatMasterRegQueue(self));
}

/** @brief 队列条数（XCircularQueue 的 count）。 */
static uint16_t xethercatMasterRegCount(XEtherCATMaster* self)
{
    if (!self) return 0u;
    return (uint16_t)XCircularQueue_count_base(xethercatMasterRegQueueConst(self));
}

/** @brief 复位寄存器队列引擎内部状态（清队列，不动最近结果）。 */
static void xethercatMasterRegReset(XEtherCATMaster* self)
{
    if (!self) return;
    self->m_regActive = 0u;
    self->m_regSlave = 0u;
    self->m_regAdo = 0u;
    self->m_regLen = 0u;
    self->m_regIsWrite = 0u;
    self->m_regErrorCounters = 0u;
    self->m_regReqId = 0u;
    self->m_regTimeoutMs = 0u;
    XCircularQueue_clear_base((XContainer*)&self->m_regQueue);
}

/**
 * @brief 收口当前异步寄存器读写请求：填公开结果、发 regCompleted、出队并推进。
 * @param status 0 = 成功；否则 XEtherCATError。
 * @param dg 成功时的应答数据报（读请求从这里拷数据）；失败可 NULL。
 * @note  错误计数器便捷读成功时把 20 字节解码进该从站槽位
 *        （XEtherCATMaster_lastErrorCounters 取）。
 */
static void xethercatMasterRegFinish(XEtherCATMaster* self, int status,
                                     const XEtherCATDatagram* dg)
{
    struct XEtherCATMasterRegReq* req;
    uint32_t len;

    if (!self || !self->m_regActive) return;
    req = xethercatMasterRegTop(self);
    len = (uint32_t)self->m_regLen;
    if (len > XETHERCAT_REG_MAX_LEN) len = XETHERCAT_REG_MAX_LEN;
    memset(&self->m_lastReg, 0, sizeof(self->m_lastReg));
    self->m_lastReg.m_reqId = self->m_regReqId;
    self->m_lastReg.m_slaveIndex = self->m_regSlave;
    self->m_lastReg.m_ado = self->m_regAdo;
    self->m_lastReg.m_isWrite = self->m_regIsWrite;
    self->m_lastReg.m_status = status;
    if (status == (int)XEtherCATError_None && req) {
        if (self->m_regIsWrite) {
            memcpy(self->m_lastReg.m_data, req->m_data, len);
        } else {
            uint32_t n = len;
            if (dg && (uint32_t)dg->m_dataLen < n) n = dg->m_dataLen;
            if (n > 0u && dg) memcpy(self->m_lastReg.m_data, dg->m_data, n);
            if (n < len) {
                /* 数据短于请求长度：按失败收口（不能把残帧当成功）。 */
                status = (int)XEtherCATError_WorkingCounter;
                self->m_lastReg.m_status = status;
                len = 0u;
            }
        }
        self->m_lastReg.m_len = len;
        if (status == (int)XEtherCATError_None && self->m_regErrorCounters != 0u &&
            len >= 20u && self->m_regSlave < self->m_slaveCount) {
            XEtherCATErrorCounters counters;
            if (XEtherCAT_decodeErrorCounters(self->m_lastReg.m_data, &counters)) {
                self->m_lastErrorCounters[self->m_regSlave] = counters;
                self->m_errorCountersValid[self->m_regSlave] = 1u;
            }
        }
    }
    ++self->m_regSerial;
    XEtherCATMaster_regCompleted_signal(self);
    self->m_regActive = 0u;
    if (xethercatMasterRegCount(self) > 0u)
        XCircularQueue_pop_base(xethercatMasterRegQueue(self));
    self->m_regTimeoutMs = 0u;
    self->m_regErrorCounters = 0u;
    self->m_regIsWrite = 0u;
    xethercatMasterSdoBeginNext(self);
    xethercatMasterRegBeginNext(self);
}

/** @brief 把队列头请求绑定成「当前请求」（收口时按这些字段填结果）。 */
static void xethercatMasterRegBind(XEtherCATMaster* self, struct XEtherCATMasterRegReq* req)
{
    self->m_regSlave = req->m_slaveIndex;
    self->m_regAdo = req->m_ado;
    self->m_regLen = req->m_len;
    self->m_regIsWrite = req->m_isWrite;
    self->m_regErrorCounters = req->m_errorCounters;
    self->m_regReqId = req->m_reqId;
    self->m_regActive = 1u;
}

/**
 * @brief 在空闲拍启动队列头的寄存器读写请求。
 * @details 入队即受理、在两拍之间执行、执行期间周期帧暂停（与 SDO 同款）；
 *          与 SDO/SII 共用「同一时刻只有一个事务在途」的闸。Error 态允许
 *          只读请求（事后诊断），其它非 OP 状态拒绝。恢复期间（recoverActive）
 *          不再启动新请求（恢复入口会把整条队列以超时收口）。
 */
static void xethercatMasterRegBeginNext(XEtherCATMaster* self)
{
    struct XEtherCATMasterRegReq* req;
    uint16_t station;
    bool allowed = false;

    if (!self || self->m_regActive || self->m_recoverActive != 0u) return;
    if (self->m_regQueueReady == 0u) return;
    if (xethercatMasterRegCount(self) == 0u) return;
    if (self->m_sdoActive || self->m_siiActive || self->m_txOutstanding) return;
    req = xethercatMasterRegTop(self);
    if (!req) return;
    if (req->m_slaveIndex >= self->m_slaveCount) {
        xethercatMasterRegBind(self, req);
        xethercatMasterRegFinish(self, XEtherCATError_Config, NULL);
        return;
    }
    if (self->m_state == XEtherCATMasterState_Operational)
        allowed = true;
    else if (self->m_state == XEtherCATMasterState_Error && req->m_isWrite == 0u)
        allowed = true;
    if (!allowed) {
        xethercatMasterRegBind(self, req);
        xethercatMasterRegFinish(self, XEtherCATError_NotStarted, NULL);
        return;
    }
    xethercatMasterRegBind(self, req);
    station = self->m_slaves[req->m_slaveIndex].m_stationAddress;
    self->m_regTimeoutMs = req->m_timeoutMs ? req->m_timeoutMs : XETHERCAT_REG_TIMEOUT_DEF_MS;
    if (!xethercatMasterSendFrame(self,
                                  (uint8_t)(req->m_isWrite ? XEtherCATCommand_FPWR
                                                          : XEtherCATCommand_FPRD),
                                  station, req->m_ado,
                                  req->m_isWrite ? req->m_data : NULL,
                                  req->m_len, XETHERCAT_TX_REG_RW, false)) {
        xethercatMasterRegFinish(self, XEtherCATError_PortOpen, NULL);
        return;
    }
    xethercatMasterArmTimer(self, self->m_regTimeoutMs, XETHERCAT_TIMER_TX);
}

static bool xethercatMasterRegEnqueue(XEtherCATMaster* self, int slaveIndex, uint16_t ado,
                                      const uint8_t* data, uint32_t len, uint32_t reqId,
                                      uint32_t timeoutMs, bool isWrite,
                                      bool errorCounters)
{
    struct XEtherCATMasterRegReq req;

    if (!self) return false;
    if (self->m_regQueueReady == 0u) return false;
    if (len == 0u || len > XETHERCAT_REG_MAX_LEN) return false;
    if (slaveIndex < 0 || slaveIndex >= (int)self->m_slaveCount) return false;
    if (xethercatMasterRegCount(self) >= XETHERCAT_REG_QUEUE_CAP) return false;
    if (self->m_recoverActive != 0u) return false;
    if (isWrite) {
        if (!data) return false;
        if (self->m_state != XEtherCATMasterState_Operational) return false;
    } else {
        /* 只读请求在 Error 态也受理（事后诊断要能读错误计数器）。 */
        if (self->m_state != XEtherCATMasterState_Operational &&
            self->m_state != XEtherCATMasterState_Error)
            return false;
    }
    memset(&req, 0, sizeof(req));
    req.m_reqId = reqId;
    req.m_slaveIndex = (uint16_t)slaveIndex;
    req.m_ado = ado;
    req.m_len = (uint16_t)len;
    req.m_isWrite = isWrite ? 1u : 0u;
    req.m_errorCounters = errorCounters ? 1u : 0u;
    {
        uint32_t t = timeoutMs ? timeoutMs : XETHERCAT_REG_TIMEOUT_DEF_MS;
        if (t > 60000u) t = 60000u; /* 超时字段是 16 位，夹到 60s */
        req.m_timeoutMs = (uint16_t)t;
    }
    if (isWrite) memcpy(req.m_data, data, len);
    if (!XCircularQueue_push_base(xethercatMasterRegQueue(self), &req)) return false;
    /* 返回 true 只代表受理；完成经 regCompleted 信号通知。 */
    xethercatMasterRegBeginNext(self);
    return true;
}

/** @brief 以超时收口整条寄存器队列（停止/恢复入口用；不发新请求）。 */
static void xethercatMasterRegAbort(XEtherCATMaster* self)
{
    if (!self) return;
    while (xethercatMasterRegCount(self) > 0u) {
        struct XEtherCATMasterRegReq* req;
        if (!self->m_regActive) {
            req = xethercatMasterRegTop(self);
            if (!req) break;
            xethercatMasterRegBind(self, req);
        }
        xethercatMasterRegFinish(self, XEtherCATError_Timeout, NULL);
    }
}

/* ==================== 掉线恢复（部分从站重配） ==================== */

static bool xethercatMasterRecoverSend(XEtherCATMaster* self, uint8_t command, uint16_t adp,
                                       uint16_t ado, const uint8_t* data, uint16_t len,
                                       bool copyData)
{
    if (!xethercatMasterSendFrame(self, command, adp, ado, data, len,
                                  XETHERCAT_TX_RECOVER, copyData))
        return false;
    xethercatMasterArmTimer(self, XETHERCAT_CONFIG_TIMEOUT_MS, XETHERCAT_TIMER_TX);
    return true;
}

/** @brief 恢复：当前从站是否要重做 DC（支持 DC 且启动时做过 DC 轮）。 */
static bool xethercatMasterRecoverDcOf(const XEtherCATMaster* self, uint16_t slave)
{
    if (!self || slave >= self->m_slaveCount) return false;
    if (self->m_dcEnabled == 0u || self->m_dcSlaveHasDc == 0u) return false;
    if (self->m_dcRefSlave == 0xFFFFu || self->m_dcRefSlave >= self->m_slaveCount) return false;
    return self->m_slaves[slave].m_hasDc != 0u;
}

/** @brief 自动恢复窗口退避：同一从站窗口内次数超限则停止自动恢复并进 Error。 */
static void xethercatMasterRecoverCheckBackoff(XEtherCATMaster* self, uint16_t slave,
                                               uint16_t statusCode)
{
    uint32_t now;
    char detail[96];

    if (!self || self->m_recoverAuto == 0u || slave >= self->m_slaveCount) return;
    now = xethercatMasterNowMs();
    if (self->m_autoRecoverMs[slave] == 0u ||
        (uint32_t)(now - self->m_autoRecoverMs[slave]) > XETHERCAT_AUTO_RECOVER_WINDOW_MS) {
        self->m_autoRecoverCount[slave] = 1u;
    } else {
        ++self->m_autoRecoverCount[slave];
    }
    self->m_autoRecoverMs[slave] = now;
    if (self->m_autoRecoverCount[slave] >= XETHERCAT_AUTO_RECOVER_SLAVE_LIMIT) {
        XSnprintf(detail, sizeof(detail), "自动恢复过于频繁（状态码=0x%04X）",
                  (unsigned)statusCode);
        xethercatMasterRecoverAbort(self, slave, detail);
    }
}

/** @brief 轮询当前恢复从站的 AL 状态（读 0x0130 起 6 字节）。 */
static bool xethercatMasterRecoverPollAl(XEtherCATMaster* self)
{
    if (!self || self->m_recoverSlave >= self->m_slaveCount) return false;
    return xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPRD,
                                      self->m_slaves[self->m_recoverSlave].m_stationAddress,
                                      (uint16_t)XEtherCATReg_AlStatus, NULL, 6u, false);
}

/** @brief 进入等待步骤：记目标状态与总截止。 */
static void xethercatMasterRecoverEnterWait(XEtherCATMaster* self, uint8_t phase,
                                             uint8_t target)
{
    self->m_recoverPhase = phase;
    self->m_recoverWaitState = target;
    self->m_recoverAck = 0u;
    self->m_recoverDeadlineMs = xethercatMasterNowMs() + XETHERCAT_STATE_TIMEOUT_MS;
}

/** @brief 找一个还需要重配的下一个从站（没有返回 false）。 */
static bool xethercatMasterRecoverNextNeeded(XEtherCATMaster* self, uint16_t from)
{
    uint16_t i;
    for (i = from; i < self->m_slaveCount; ++i) {
        if (self->m_recoverNeed[i] != 0u) return true;
    }
    return false;
}

/** @brief 自动恢复失败后的重试：从轮读状态重新开始（同一运行期的又一次尝试）。 */
static void xethercatMasterRecoverRestart(XEtherCATMaster* self)
{
    if (!self) return;
    self->m_recoverPhase = XETHERCAT_REC_POLL;
    self->m_recoverPollIndex = 0u;
    self->m_recoverPrerollRounds = 0u;
    self->m_recoverAck = 0u;
    self->m_recoverDeadlineMs = 0u;
    memset(self->m_recoverPollKnown, 0, sizeof(self->m_recoverPollKnown));
    if (self->m_recoverAuto != 0u) ++self->m_stats.m_recovers;
    xethercatMasterRecoverStep(self);
}

/**
 * @brief 恢复开始/自动恢复入口：暂停周期、切 Configuring、从轮读状态起跑。
 * @param autoRecover true = 自动恢复（计 m_recovers，失败按连续 3 次上限重试）。
 */
static void xethercatMasterRecoverBegin(XEtherCATMaster* self, bool autoRecover)
{
    bool hadTx;

    if (!self) return;
    if (self->m_cycleTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_cycleTimer);
        self->m_cycleTimer = XTIMER_INVALID_ID;
    }
    if (self->m_txTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_txTimer);
        self->m_txTimer = XTIMER_INVALID_ID;
    }
    hadTx = self->m_txOutstanding != 0u;
    self->m_txOutstanding = 0u;
    self->m_timerMode = XETHERCAT_TIMER_NONE;
    /* 先置 recoverActive：阻断 RegBeginNext 在收口队列时又启动新请求（否则新发
     * 的帧会被恢复状态机当成 AL 轮读的应答吃掉，请求永不完成、m_regActive 卡 1）。 */
    self->m_recoverActive = 1u;
    self->m_recoverAuto = autoRecover ? 1u : 0u;
    /* 在途的 SDO / SII / 寄存器事务以超时收口（等待方不能永远等不到完成）。
     * 寄存器队列整条排空（含排队项），恢复完成后不会残留半截请求。 */
    if (self->m_sdoActive) xethercatMasterSdoFail(self, XEtherCATError_Timeout);
    if (self->m_siiActive) {
        if (self->m_siiConfigMode != 0u) {
            /* 启动期身份读取是内部事务：静默收口（与 stop 同款）。 */
            self->m_siiConfigMode = 0u;
            self->m_siiActive = 0u;
        } else {
            xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
        }
        xethercatMasterSiiReset(self);
    }
    xethercatMasterRegAbort(self);
    self->m_recoverPollIndex = 0u;
    self->m_recoverSlave = 0u;
    self->m_recoverPrerollRounds = 0u;
    self->m_recoverAck = 0u;
    self->m_recoverDeadlineMs = 0u;
    self->m_dcSyncActive = 0u;
    self->m_dcRoundActive = 0u;
    self->m_phase = XETHERCAT_PHASE_RECOVER;
    self->m_cfgSlave = 0u;
    memset(self->m_recoverNeed, 0, sizeof(self->m_recoverNeed));
    memset(self->m_recoverPollKnown, 0, sizeof(self->m_recoverPollKnown));
    if (self->m_recoverAuto != 0u) {
        ++self->m_stats.m_recovers;
    } else {
        /* 手动恢复重新起算自动恢复的连续失败计数。 */
        self->m_recoverStrikes = 0u;
    }
    xethercatMasterSetState(self, XEtherCATMasterState_Configuring);
    if (hadTx) {
        /* 刚放弃了一帧在途事务：端口可能还握着它的应答（虚拟口是单飞口，
         * 上一帧未完成会拒绝新发送）。先等一拍把端口空出来再轮读，避免恢复
         * 的第一帧发送失败。 */
        self->m_recoverPhase = XETHERCAT_REC_START;
        xethercatMasterScheduleDelay(self, XETHERCAT_STATE_POLL_MS);
        return;
    }
    self->m_recoverPhase = XETHERCAT_REC_POLL;
    xethercatMasterRecoverStep(self);
}

/** @brief 恢复开始前的状态轮读已经全部完成：判定哪些台需要重配。 */
static void xethercatMasterRecoverDecide(XEtherCATMaster* self)
{
    uint16_t i;
    uint16_t first = 0xFFFFu;

    for (i = 0u; i < self->m_slaveCount; ++i) {
        bool need;
        if (self->m_recoverPollKnown[i] == 0u)
            need = true;
        else
            need = ((self->m_recoverPollStatus[i] & XETHERCAT_AL_STATE_MASK) !=
                    (uint16_t)XEtherCATState_Op);
        self->m_recoverNeed[i] = need ? 1u : 0u;
        if (need) {
            xethercatMasterRecoverCheckBackoff(self, i, self->m_recoverPollCode[i]);
            if (!self->m_recoverActive) return;
            if (first == 0xFFFFu) first = i;
        }
    }
    if (first == 0xFFFFu) {
        /* 没有需要重配的从站：直接走预发帧 + 逐台请求 OP。 */
        self->m_recoverSlave = 0u;
        self->m_recoverPhase = XETHERCAT_REC_PRERUN;
        xethercatMasterRecoverStep(self);
        return;
    }
    self->m_recoverSlave = (uint8_t)first;
    self->m_recoverPhase = XETHERCAT_REC_ADDR;
    xethercatMasterRecoverStep(self);
}

/**
 * @brief 恢复状态机推进一步（每步最多发一帧；不发帧的步骤递归到下一相）。
 */
static void xethercatMasterRecoverStep(XEtherCATMaster* self)
{
    const XEtherCATSlaveSetup* setup;
    XEtherCATSlaveInfo* info;
    uint8_t data[16];
    uint16_t station;
    uint16_t i;
    uint16_t len;

    if (!self || !self->m_recoverActive || self->m_txOutstanding) return;
    i = self->m_recoverSlave;
    info = (i < self->m_slaveCount) ? &self->m_slaves[i] : NULL;
    setup = (i < self->m_slaveCount) ? xethercatMasterSetupOf(self, i) : NULL;
    station = info ? info->m_stationAddress : 0u;
    /* 复用主站既有的 WriteSm/WriteFmmu（它们按 m_cfgSlave 取站地址/信息）。 */
    if (i < self->m_slaveCount) self->m_cfgSlave = (uint8_t)i;
    memset(data, 0, sizeof(data));

    switch (self->m_recoverPhase) {
    case XETHERCAT_REC_START:
        /* 放弃在途事务后先等一拍（端口空出来），再开始轮读状态。 */
        self->m_recoverPhase = XETHERCAT_REC_POLL;
        xethercatMasterRecoverStep(self);
        return;

    case XETHERCAT_REC_POLL:
        if (self->m_recoverPollIndex >= self->m_slaveCount) {
            self->m_recoverPhase = XETHERCAT_REC_DECIDE;
            xethercatMasterRecoverStep(self);
            return;
        }
        i = self->m_recoverPollIndex;
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPRD,
                                        self->m_slaves[i].m_stationAddress,
                                        (uint16_t)XEtherCATReg_AlStatus, NULL, 6u, false)) {
            xethercatMasterRecoverFail(self, "轮读 AL 状态发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_DECIDE:
        xethercatMasterRecoverDecide(self);
        return;

    case XETHERCAT_REC_ADDR:
        if (!info || !setup) {
            xethercatMasterRecoverFail(self, "缺少从站配置");
            return;
        }
        station = xethercatMasterStationFor(self, i);
        data[0] = (uint8_t)(station & 0xFFu);
        data[1] = (uint8_t)((station >> 8) & 0xFFu);
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_APWR,
                                        xethercatMasterAutoAdp(info->m_position),
                                        (uint16_t)XEtherCATReg_StationAddress,
                                        data, 2u, true)) {
            xethercatMasterRecoverFail(self, "写站地址发送失败");
            return;
        }
        info->m_stationAddress = station;
        return;

    case XETHERCAT_REC_INIT:
        if (!info) return;
        data[0] = (uint8_t)XEtherCATState_Init;
        data[1] = 0u;
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPWR,
                                        info->m_stationAddress,
                                        (uint16_t)XEtherCATReg_AlControl, data, 2u, true)) {
            xethercatMasterRecoverFail(self, "请求 INIT 发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_WAIT_INIT:
    case XETHERCAT_REC_WAIT_PREOP:
    case XETHERCAT_REC_WAIT_SAFEOP:
    case XETHERCAT_REC_OP_WAIT:
        if (self->m_recoverDeadlineMs != 0u &&
            xethercatMasterNowMs() > self->m_recoverDeadlineMs) {
            xethercatMasterRecoverFail(self, "等待 AL 状态超时");
            return;
        }
        if (!xethercatMasterRecoverPollAl(self)) {
            xethercatMasterRecoverFail(self, "读 AL 状态发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_SM0:
        if (!setup) return;
        {
            uint16_t start = 0u;
            uint16_t mbxLen = 0u;
            xethercatMasterMailboxOf(self, i, &start, &mbxLen, NULL, NULL);
            if (!xethercatMasterWriteSm(self, (uint16_t)XEtherCATReg_Sm0, start, mbxLen,
                                    setup->m_mailboxOutCtrl)) {
                xethercatMasterRecoverFail(self, "配置 SM0 失败");
                return;
            }
        }
        return;

    case XETHERCAT_REC_SM1:
        if (!setup) return;
        {
            uint16_t start = 0u;
            uint16_t mbxLen = 0u;
            xethercatMasterMailboxOf(self, i, NULL, NULL, &start, &mbxLen);
            if (!xethercatMasterWriteSm(self, (uint16_t)XEtherCATReg_Sm1, start, mbxLen,
                                    setup->m_mailboxInCtrl)) {
                xethercatMasterRecoverFail(self, "配置 SM1 失败");
                return;
            }
        }
        return;

    case XETHERCAT_REC_EEPROM_PDI:
        if (!info) return;
        data[0] = 0x01u;
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPWR,
                                        info->m_stationAddress,
                                        (uint16_t)XEtherCATReg_EepromConfig,
                                        data, 1u, true)) {
            xethercatMasterRecoverFail(self, "写 EEPROM 配置失败");
            return;
        }
        return;

    case XETHERCAT_REC_PREOP:
        if (!info) return;
        data[0] = (uint8_t)XEtherCATState_PreOp;
        data[1] = 0u;
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPWR,
                                        info->m_stationAddress,
                                        (uint16_t)XEtherCATReg_AlControl, data, 2u, true)) {
            xethercatMasterRecoverFail(self, "请求 PREOP 发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_DC_LATCH:
        /* BWR 0x0900：全网锁存接收时间（对运行中的从站无副作用，SOEM 同款）。 */
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_BWR, 0u,
                                        (uint16_t)XEtherCATReg_DcTime0, data, 4u, true)) {
            xethercatMasterRecoverFail(self, "DC 锁存发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_DC_REF:
        if (self->m_dcRefSlave >= self->m_slaveCount) {
            self->m_recoverPhase = XETHERCAT_REC_DC_SELF;
            xethercatMasterRecoverStep(self);
            return;
        }
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPRD,
                                        self->m_slaves[self->m_dcRefSlave].m_stationAddress,
                                        (uint16_t)XEtherCATReg_DcSysTimeLatched,
                                        NULL, 16u, false)) {
            xethercatMasterRecoverFail(self, "读参考时钟 0x0918 发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_DC_SELF:
        if (!info) return;
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPRD,
                                        info->m_stationAddress,
                                        (uint16_t)XEtherCATReg_DcSysTimeLatched,
                                        NULL, 8u, false)) {
            xethercatMasterRecoverFail(self, "读本台 0x0918 发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_DC_OFFSET: {
        uint64_t offset;
        if (i == self->m_dcRefSlave) {
            /* 被恢复的就是参考时钟从站：0x0920 = 主站时钟 − 其 0x0918。 */
            offset = xethercatMasterDcClockNow(self) - self->m_recoverSelfLatchedNs;
        } else {
            uint64_t refSys = self->m_recoverRefLatchedNs + self->m_recoverRefOffsetNs;
            offset = refSys - self->m_recoverSelfLatchedNs;
        }
        xethercatMasterWriteU64(data, offset);
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPWR, station,
                                        (uint16_t)XEtherCATReg_DcSysOffset, data, 8u, true)) {
            xethercatMasterRecoverFail(self, "写系统时间偏移发送失败");
            return;
        }
        return;
    }

    case XETHERCAT_REC_DC_DELAY:
        if (i == self->m_dcRefSlave) {
            self->m_recoverPhase = XETHERCAT_REC_DC_FILTER;
            xethercatMasterRecoverStep(self);
            return;
        }
        XEtherCAT_writeU32(data, (uint32_t)self->m_slaves[i].m_dcDelayNs);
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPWR, station,
                                        (uint16_t)XEtherCATReg_DcSysDelay, data, 4u, true)) {
            xethercatMasterRecoverFail(self, "写传播延时发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_DC_FILTER:
        XEtherCAT_writeU16(data, 0x1000u);
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPWR, station,
                                        (uint16_t)XEtherCATReg_DcSpeedCountStart,
                                        data, 2u, true)) {
            xethercatMasterRecoverFail(self, "复位 DC 滤波器发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_WD_PDI:
        if (!info) return;
        if (self->m_watchdogPdiMs == 0u) {
            self->m_recoverPhase = XETHERCAT_REC_WD_SM;
            xethercatMasterRecoverStep(self);
            return;
        }
        XEtherCAT_writeU16(data, xethercatMasterWatchdogTicks(self->m_watchdogPdiMs));
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPWR,
                                        info->m_stationAddress, (uint16_t)0x0410u,
                                        data, 2u, true)) {
            xethercatMasterRecoverFail(self, "写 PDI 看门狗发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_WD_SM:
        if (!info) return;
        if (self->m_watchdogSmMs == 0u && self->m_wdConfigured == 0u) {
            self->m_recoverPhase = XETHERCAT_REC_SM2;
            xethercatMasterRecoverStep(self);
            return;
        }
        memset(data, 0, sizeof(data));
        if (self->m_watchdogSmMs != 0u)
            XEtherCAT_writeU16(data, xethercatMasterWatchdogTicks(self->m_watchdogSmMs));
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPWR,
                                        info->m_stationAddress, (uint16_t)0x0420u,
                                        data, 2u, true)) {
            xethercatMasterRecoverFail(self, "写过程数据看门狗发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_SM2:
        if (!setup) return;
        {
            uint8_t control = setup->m_outputCtrl;
            if (self->m_watchdogSmMs != 0u)
                control = (uint8_t)(control | XETHERCAT_SM_CONTROL_WD_TRIGGER);
            if (!xethercatMasterWriteSm(self, (uint16_t)XEtherCATReg_Sm2,
                                    setup->m_outputStart, setup->m_outputLen, control)) {
                xethercatMasterRecoverFail(self, "配置 SM2 失败");
                return;
            }
        }
        return;

    case XETHERCAT_REC_SM3:
        if (!setup) return;
        if (!xethercatMasterWriteSm(self, (uint16_t)XEtherCATReg_Sm3,
                                setup->m_inputStart, setup->m_inputLen,
                                setup->m_inputCtrl)) {
            xethercatMasterRecoverFail(self, "配置 SM3 失败");
            return;
        }
        return;

    case XETHERCAT_REC_FMMU0:
        if (!info || !setup) return;
        if (!xethercatMasterWriteFmmu(self, (uint16_t)XEtherCATReg_Fmmu0,
                                  info->m_outputOffset, setup->m_outputLen,
                                  setup->m_outputStart, 2u)) {
            xethercatMasterRecoverFail(self, "配置 FMMU0 失败");
            return;
        }
        return;

    case XETHERCAT_REC_FMMU1:
        if (!info || !setup) return;
        if (!xethercatMasterWriteFmmu(self, (uint16_t)(XEtherCATReg_Fmmu0 + 16u),
                                  (uint32_t)self->m_outputTotal + info->m_inputOffset,
                                  setup->m_inputLen, setup->m_inputStart, 1u)) {
            xethercatMasterRecoverFail(self, "配置 FMMU1 失败");
            return;
        }
        return;

    case XETHERCAT_REC_SYNC:
        if (setup && self->m_dcEnabled != 0u && setup->m_dcAssignActivate != 0u &&
            self->m_slaves[i].m_hasDc != 0u) {
            /* 借主站 SYNC 激活序列（ecx_dcsync0/01）；完成时
             * XETHERCAT_SYNC_STEP_DONE 检测到 m_recoverActive 会回到本状态机。 */
            self->m_dcSyncSlave = i;
            self->m_dcSyncActive = 1u;
            self->m_dcSyncStep = XETHERCAT_SYNC_STEP_DEACT;
            self->m_dcSyncT1Ns = 0u;
            self->m_dcSyncStartNs = 0u;
            self->m_dcSyncCycleNs = setup->m_dcCycle0Ns != 0u
                                        ? setup->m_dcCycle0Ns
                                        : self->m_cycleMs * 1000000u;
            self->m_phase = XETHERCAT_PHASE_SYNC;
            xethercatMasterSyncStep(self);
            return;
        }
        self->m_recoverPhase = XETHERCAT_REC_SAFEOP;
        xethercatMasterRecoverStep(self);
        return;

    case XETHERCAT_REC_SAFEOP:
        if (!info) return;
        data[0] = (uint8_t)XEtherCATState_SafeOp;
        data[1] = 0u;
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPWR,
                                        info->m_stationAddress,
                                        (uint16_t)XEtherCATReg_AlControl, data, 2u, true)) {
            xethercatMasterRecoverFail(self, "请求 SAFEOP 发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_PRERUN:
        len = (uint16_t)(self->m_outputTotal + self->m_inputTotal);
        if (len == 0u) {
            self->m_recoverSlave = 0u;
            self->m_recoverPhase = XETHERCAT_REC_OP_REQ;
            xethercatMasterRecoverStep(self);
            return;
        }
        if (!xethercatMasterSendProcessData(self, XETHERCAT_TX_RECOVER)) {
            xethercatMasterRecoverFail(self, "预发过程数据发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_OP_REQ:
        if (self->m_recoverSlave >= self->m_slaveCount) {
            self->m_recoverPhase = XETHERCAT_REC_DONE;
            xethercatMasterRecoverStep(self);
            return;
        }
        i = self->m_recoverSlave;
        info = &self->m_slaves[i];
        /* 「其余从站不动」：只对本次实际重配了的从站请求 OP（本来就在 OP 的
         * 台一个帧都不发；BWR 0x0900 锁存是订正 3 明确允许的全网无副作用帧）。 */
        if (self->m_recoverNeed[i] == 0u || info->m_stationAddress == 0u) {
            ++self->m_recoverSlave;
            xethercatMasterRecoverStep(self);
            return;
        }
        data[0] = (uint8_t)XEtherCATState_Op;
        data[1] = 0u;
        if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPWR,
                                        info->m_stationAddress,
                                        (uint16_t)XEtherCATReg_AlControl, data, 2u, true)) {
            xethercatMasterRecoverFail(self, "请求 OP 发送失败");
            return;
        }
        return;

    case XETHERCAT_REC_DONE:
        self->m_recoverActive = 0u;
        self->m_recoverAuto = 0u;
        self->m_recoverStrikes = 0u;
        self->m_recoverPhase = 0u;
        self->m_recoverDeadlineMs = 0u;
        self->m_recoverAck = 0u;
        self->m_cfgSlave = 0u;
        self->m_phase = XETHERCAT_PHASE_RUN;
        xethercatMasterStartCyclic(self);
        return;

    case XETHERCAT_REC_RETRY:
        xethercatMasterRecoverRestart(self);
        return;

    default:
        return;
    }
}

/** @brief 恢复一帧完成：等待步骤解析状态，其它步骤按 WKC=1 收口并推进。 */
static void xethercatMasterRecoverOnTxDone(XEtherCATMaster* self, const XEtherCATDatagram* dg)
{
    uint16_t state;
    uint16_t code;
    uint16_t wkc;

    if (!self || !self->m_recoverActive || !dg) return;
    if (self->m_phase == XETHERCAT_PHASE_SYNC) return;
    wkc = dg->m_wkc;

    switch (self->m_recoverPhase) {
    case XETHERCAT_REC_POLL: {
        bool known = (wkc == 1u && dg->m_dataLen >= 6u);
        uint16_t idx = self->m_recoverPollIndex;
        uint16_t status = 0u;
        uint16_t sc = 0u;
        if (known) {
            status = XEtherCAT_readU16(dg->m_data);
            sc = XEtherCAT_readU16(dg->m_data + 4u);
        }
        if (idx < self->m_slaveCount) {
            self->m_recoverPollKnown[idx] = known ? 1u : 0u;
            self->m_recoverPollStatus[idx] = status;
            self->m_recoverPollCode[idx] = sc;
        }
        xethercatMasterApplySlaveState(self, idx, known, status, sc);
        ++self->m_recoverPollIndex;
        xethercatMasterRecoverStep(self);
        return;
    }

    case XETHERCAT_REC_WAIT_INIT:
    case XETHERCAT_REC_WAIT_PREOP:
    case XETHERCAT_REC_WAIT_SAFEOP:
    case XETHERCAT_REC_OP_WAIT: {
        if (self->m_recoverAck != 0u) {
            /* 刚发的帧是 ACK 错误位：回到轮询。 */
            self->m_recoverAck = 0u;
            if (wkc != 1u) {
                xethercatMasterRecoverFail(self, "确认 AL 错误失败");
                return;
            }
            xethercatMasterScheduleDelay(self, XETHERCAT_STATE_POLL_MS);
            return;
        }
        if (wkc != 1u || dg->m_dataLen < 6u) {
            /* 没读到：继续轮询（总截止兜底）。 */
            xethercatMasterScheduleDelay(self, XETHERCAT_STATE_POLL_MS);
            return;
        }
        state = XEtherCAT_readU16(dg->m_data);
        code = XEtherCAT_readU16(dg->m_data + 4u);
        xethercatMasterApplySlaveState(self, self->m_recoverSlave, true, state, code);
        if ((state & XETHERCAT_AL_ERROR_BIT) != 0u) {
            uint8_t ack[2];
            ack[0] = (uint8_t)((uint8_t)(state & XETHERCAT_AL_STATE_MASK) |
                               XETHERCAT_AL_ACK_ERROR);
            ack[1] = 0u;
            self->m_recoverAck = 1u;
            if (!xethercatMasterRecoverSend(self, (uint8_t)XEtherCATCommand_FPWR,
                                            self->m_slaves[self->m_recoverSlave].m_stationAddress,
                                            (uint16_t)XEtherCATReg_AlControl, ack, 2u, true)) {
                xethercatMasterRecoverFail(self, "确认 AL 错误发送失败");
                return;
            }
            return;
        }
        if ((state & XETHERCAT_AL_STATE_MASK) == self->m_recoverWaitState) {
            /* 到达目标状态。 */
            switch (self->m_recoverPhase) {
            case XETHERCAT_REC_WAIT_INIT:
                self->m_recoverPhase = XETHERCAT_REC_SM0;
                break;
            case XETHERCAT_REC_WAIT_PREOP:
                self->m_recoverPhase = xethercatMasterRecoverDcOf(self, self->m_recoverSlave)
                                           ? XETHERCAT_REC_DC_LATCH
                                           : XETHERCAT_REC_WD_PDI;
                break;
            case XETHERCAT_REC_WAIT_SAFEOP: {
                uint16_t next = (uint16_t)(self->m_recoverSlave + 1u);
                if (next < self->m_slaveCount &&
                    xethercatMasterRecoverNextNeeded(self, next)) {
                    while (next < self->m_slaveCount && self->m_recoverNeed[next] == 0u)
                        ++next;
                    self->m_recoverSlave = (uint8_t)next;
                    self->m_recoverPhase = XETHERCAT_REC_ADDR;
                } else {
                    self->m_recoverSlave = 0u;
                    self->m_recoverPhase = XETHERCAT_REC_PRERUN;
                }
                break;
            }
            default: /* XETHERCAT_REC_OP_WAIT */
                ++self->m_recoverSlave;
                self->m_recoverPhase = XETHERCAT_REC_OP_REQ;
                break;
            }
            self->m_recoverDeadlineMs = 0u;
            xethercatMasterRecoverStep(self);
            return;
        }
        xethercatMasterScheduleDelay(self, XETHERCAT_STATE_POLL_MS);
        return;
    }

    case XETHERCAT_REC_DC_LATCH:
        /* 广播锁存不做 WKC 硬判（SOEM 同款）；没应答时帧不会回来（超时兜底）。 */
        self->m_recoverPhase = (self->m_recoverSlave == self->m_dcRefSlave)
                                   ? XETHERCAT_REC_DC_SELF
                                   : XETHERCAT_REC_DC_REF;
        xethercatMasterRecoverStep(self);
        return;

    case XETHERCAT_REC_PRERUN: {
        uint16_t expected = self->m_expectedWkc;
        if (wkc == expected) {
            self->m_recoverPrerollRounds = 0u;
            self->m_recoverSlave = 0u;
            self->m_recoverPhase = XETHERCAT_REC_OP_REQ;
            xethercatMasterRecoverStep(self);
            return;
        }
        /* 订正 8①：预发帧 WKC 不符不直接判失败——回退重读状态，把新掉线的
         * 从站一起重配；最多 XETHERCAT_RECOVER_PREROLL_ROUNDS 轮。 */
        ++self->m_recoverPrerollRounds;
        if (self->m_recoverPrerollRounds > XETHERCAT_RECOVER_PREROLL_ROUNDS) {
            char detail[96];
            XSnprintf(detail, sizeof(detail), "预发过程数据 WKC 不符（期望 %u，实际 %u）",
                      (unsigned)expected, (unsigned)wkc);
            xethercatMasterRecoverFail(self, detail);
            return;
        }
        self->m_recoverPhase = XETHERCAT_REC_POLL;
        self->m_recoverPollIndex = 0u;
        memset(self->m_recoverPollKnown, 0, sizeof(self->m_recoverPollKnown));
        xethercatMasterRecoverStep(self);
        return;
    }

    default:
        /* 其它步骤都要求 WKC == 1（单台定向读/写）。 */
        if (wkc != 1u) {
            char detail[64];
            XSnprintf(detail, sizeof(detail), "WKC 不符（期望 1，实际 %u）", (unsigned)wkc);
            xethercatMasterRecoverFail(self, detail);
            return;
        }
        switch (self->m_recoverPhase) {
        case XETHERCAT_REC_ADDR:
            self->m_recoverPhase = XETHERCAT_REC_INIT;
            break;
        case XETHERCAT_REC_INIT:
            xethercatMasterRecoverEnterWait(self, XETHERCAT_REC_WAIT_INIT,
                                            (uint8_t)XEtherCATState_Init);
            xethercatMasterRecoverStep(self);
            return;
        case XETHERCAT_REC_SM0:
            self->m_recoverPhase = XETHERCAT_REC_SM1;
            break;
        case XETHERCAT_REC_SM1:
            self->m_recoverPhase = XETHERCAT_REC_EEPROM_PDI;
            break;
        case XETHERCAT_REC_EEPROM_PDI:
            self->m_recoverPhase = XETHERCAT_REC_PREOP;
            break;
        case XETHERCAT_REC_PREOP:
            xethercatMasterRecoverEnterWait(self, XETHERCAT_REC_WAIT_PREOP,
                                            (uint8_t)XEtherCATState_PreOp);
            xethercatMasterRecoverStep(self);
            return;
        case XETHERCAT_REC_DC_REF:
            if (dg->m_dataLen < 16u) {
                xethercatMasterRecoverFail(self, "参考时钟 0x0918 数据不足");
                return;
            }
            self->m_recoverRefLatchedNs = xethercatMasterReadU64(dg->m_data);
            self->m_recoverRefOffsetNs = xethercatMasterReadU64(dg->m_data + 8u);
            self->m_recoverPhase = XETHERCAT_REC_DC_SELF;
            break;
        case XETHERCAT_REC_DC_SELF:
            if (dg->m_dataLen < 8u) {
                xethercatMasterRecoverFail(self, "本台 0x0918 数据不足");
                return;
            }
            self->m_recoverSelfLatchedNs = xethercatMasterReadU64(dg->m_data);
            self->m_recoverPhase = XETHERCAT_REC_DC_OFFSET;
            break;
        case XETHERCAT_REC_DC_OFFSET:
            self->m_recoverPhase = XETHERCAT_REC_DC_DELAY;
            break;
        case XETHERCAT_REC_DC_DELAY:
            self->m_recoverPhase = XETHERCAT_REC_DC_FILTER;
            break;
        case XETHERCAT_REC_DC_FILTER:
            self->m_recoverPhase = XETHERCAT_REC_WD_PDI;
            break;
        case XETHERCAT_REC_WD_PDI:
            self->m_recoverPhase = XETHERCAT_REC_WD_SM;
            break;
        case XETHERCAT_REC_WD_SM:
            self->m_recoverPhase = XETHERCAT_REC_SM2;
            break;
        case XETHERCAT_REC_SM2:
            self->m_recoverPhase = XETHERCAT_REC_SM3;
            break;
        case XETHERCAT_REC_SM3:
            self->m_recoverPhase = XETHERCAT_REC_FMMU0;
            break;
        case XETHERCAT_REC_FMMU0:
            self->m_recoverPhase = XETHERCAT_REC_FMMU1;
            break;
        case XETHERCAT_REC_FMMU1:
            self->m_recoverPhase = XETHERCAT_REC_SYNC;
            break;
        case XETHERCAT_REC_SAFEOP:
            xethercatMasterRecoverEnterWait(self, XETHERCAT_REC_WAIT_SAFEOP,
                                            (uint8_t)XEtherCATState_SafeOp);
            xethercatMasterRecoverStep(self);
            return;
        case XETHERCAT_REC_OP_REQ:
            xethercatMasterRecoverEnterWait(self, XETHERCAT_REC_OP_WAIT,
                                            (uint8_t)XEtherCATState_Op);
            xethercatMasterRecoverStep(self);
            return;
        default:
            xethercatMasterRecoverFail(self, "子步骤不匹配");
            return;
        }
        self->m_recoverDeadlineMs = 0u;
        xethercatMasterRecoverStep(self);
        return;
    }
}

/** @brief 恢复一帧超时：轮读记未知继续；等待步骤重发；其它按失败收口。 */
static void xethercatMasterRecoverOnTimeout(XEtherCATMaster* self)
{
    if (!self || !self->m_recoverActive) return;
    if (self->m_recoverPhase == XETHERCAT_REC_POLL) {
        uint16_t idx = self->m_recoverPollIndex;
        if (idx < self->m_slaveCount) {
            self->m_recoverPollKnown[idx] = 0u;
            self->m_recoverPollStatus[idx] = 0u;
            self->m_recoverPollCode[idx] = 0u;
        }
        xethercatMasterApplySlaveState(self, idx, false, 0u, 0u);
        ++self->m_recoverPollIndex;
        xethercatMasterRecoverStep(self);
        return;
    }
    if (self->m_recoverPhase == XETHERCAT_REC_WAIT_INIT ||
        self->m_recoverPhase == XETHERCAT_REC_WAIT_PREOP ||
        self->m_recoverPhase == XETHERCAT_REC_WAIT_SAFEOP ||
        self->m_recoverPhase == XETHERCAT_REC_OP_WAIT) {
        if (self->m_recoverAck != 0u) {
            xethercatMasterRecoverFail(self, "确认 AL 错误超时");
            return;
        }
        if (self->m_recoverDeadlineMs != 0u &&
            xethercatMasterNowMs() > self->m_recoverDeadlineMs) {
            xethercatMasterRecoverFail(self, "等待 AL 状态超时");
            return;
        }
        xethercatMasterScheduleDelay(self, XETHERCAT_STATE_POLL_MS);
        return;
    }
    xethercatMasterRecoverFail(self, "事务超时");
}

/**
 * @brief 恢复失败收口：手动恢复停在 Error（文本带从站号）；自动恢复按
 *        「连续 3 次失败才进 Error」重试。
 */
static void xethercatMasterRecoverFail(XEtherCATMaster* self, const char* detail)
{
    char text[192];
    uint16_t slave = 0u;
    bool autoMode;

    if (!self) return;
    autoMode = self->m_recoverAuto != 0u;
    slave = self->m_recoverSlave;
    if (self->m_recoverPhase == XETHERCAT_REC_POLL) slave = self->m_recoverPollIndex;
    if (slave >= self->m_slaveCount) slave = 0u;
    if (autoMode) {
        ++self->m_recoverStrikes;
        if (self->m_recoverStrikes < XETHERCAT_AUTO_RECOVER_FAIL_LIMIT) {
            /* 不进 Error：短延时后从轮读状态重新尝试（m_recovers 继续计数）。
             * 失败可能发生在 SYNC 激活阶段（m_phase == SYNC）：延时到点后
             * timerEvent 只在 m_phase != SYNC 时把控制权交还恢复状态机，而
             * xethercatMasterStep 没有 SYNC 分支 → 不拉回 PHASE_RECOVER 会让
             * 定时器空转、m_recoverActive 永久卡 1、主站既不恢复也不进 Error。 */
            self->m_phase = XETHERCAT_PHASE_RECOVER;
            self->m_recoverPhase = XETHERCAT_REC_RETRY;
            self->m_recoverPollIndex = 0u;
            self->m_recoverAck = 0u;
            self->m_dcSyncActive = 0u;
            self->m_dcSyncStep = XETHERCAT_SYNC_STEP_DEACT;
            self->m_txOutstanding = 0u;
            xethercatMasterScheduleDelay(self, XETHERCAT_RECOVER_RETRY_DELAY_MS);
            return;
        }
    }
    self->m_recoverActive = 0u;
    self->m_recoverAuto = 0u;
    self->m_recoverDeadlineMs = 0u;
    self->m_recoverAck = 0u;
    self->m_txOutstanding = 0u;
    if (autoMode) {
        /* 订正 8②：全网连续 M 次自动恢复失败要带从站号与最近一次状态码。 */
        XSnprintf(text, sizeof(text),
                  "从站 %u 自动恢复已停止（连续失败，状态码=0x%04X，%s）",
                  (unsigned)slave, (unsigned)self->m_recoverPollCode[slave],
                  detail ? detail : "未知原因");
    } else {
        XSnprintf(text, sizeof(text), "从站 %u 恢复失败（%s）",
                  (unsigned)slave, detail ? detail : "未知原因");
    }
    xethercatMasterSetError(self, XEtherCATError_Config, text);
}

/** @brief 自动恢复退避触发：直接停止自动恢复并进 Error（文本带从站号与状态码）。 */
static void xethercatMasterRecoverAbort(XEtherCATMaster* self, uint16_t slave,
                                        const char* detail)
{
    char text[192];

    if (!self) return;
    self->m_recoverActive = 0u;
    self->m_recoverAuto = 0u;
    self->m_recoverDeadlineMs = 0u;
    self->m_txOutstanding = 0u;
    XSnprintf(text, sizeof(text), "从站 %u 自动恢复已停止（%s）",
              (unsigned)slave, detail ? detail : "未知原因");
    xethercatMasterSetError(self, XEtherCATError_Config, text);
}

/** @brief 恢复里的 SYNC 激活完成：回到恢复状态机请求 SAFEOP。 */
static void xethercatMasterRecoverSyncDone(XEtherCATMaster* self)
{
    if (!self) return;
    self->m_phase = XETHERCAT_PHASE_RECOVER;
    self->m_recoverPhase = XETHERCAT_REC_SAFEOP;
    xethercatMasterRecoverStep(self);
}

/* ==================== 端口收帧回调 ==================== */

/**
 * @brief 收一帧：遍历数据报，按「命令 + 索引」与在途帧对回。
 * @details 周期帧期望 1~3 个数据报（LRW、LRW+FRMW、LRW+FRMW+AL 状态轮转读；
 *          非周期帧 1 个）。数量/命令/索引任一不符都按这一帧失败处理
 *          （与 WKC=0 同路径：周期帧计错误并可能进 Error，配置/SDO/SII 走原有重试与收口）。
 *          周期帧里 FRMW 先处理（WKC/时间），AL 轮转读再处理，LRW 仍按
 *          m_expectedWkc 严格检查。
 */
static void xethercatMasterOnPortFrame(void* user, const uint8_t* frame, uint32_t len)
{
    XEtherCATMaster* self = (XEtherCATMaster*)user;
    XEtherCATFrameParser parser;
    XEtherCATDatagram dgs[3];
    XEtherCATDatagram dg;
    uint8_t expected;
    uint8_t count = 0u;
    uint8_t i;
    bool mismatch = false;

    if (!self || !self->m_txOutstanding) return;
    expected = (self->m_txKind == (uint8_t)XETHERCAT_TX_CYCLE) ? self->m_cycleDgCount : 1u;
    if (expected == 0u || expected > 3u) expected = 1u;
    memset(dgs, 0, sizeof(dgs));
    if (!XEtherCATFrameParser_init(&parser, frame, len)) return;
    while (XEtherCATFrameParser_next(&parser, &dg)) {
        if (count < expected) dgs[count] = dg;
        ++count;
        if (count > 3u) {
            mismatch = true;
            break;
        }
    }
    if (count != expected) {
        mismatch = true;
    } else {
        for (i = 0u; i < expected; ++i) {
            uint8_t wantCmd = (self->m_txKind == (uint8_t)XETHERCAT_TX_CYCLE)
                                  ? self->m_cycleCmd[i] : self->m_txCommand;
            uint8_t wantIndex = (self->m_txKind == (uint8_t)XETHERCAT_TX_CYCLE)
                                    ? self->m_cycleIndex[i] : self->m_txIndex;
            if (dgs[i].m_command != wantCmd || dgs[i].m_index != wantIndex) {
                mismatch = true;
                break;
            }
        }
    }
    if (self->m_txTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_txTimer);
        self->m_txTimer = XTIMER_INVALID_ID;
    }
    self->m_txOutstanding = 0u;
    self->m_timerMode = XETHERCAT_TIMER_NONE;
    if (mismatch) {
        /* 数据报对不上 = 这一帧失败（全零 WKC 视图走既有失败路径）。 */
        XEtherCATDatagram zero;
        memset(&zero, 0, sizeof(zero));
        xethercatMasterOnTxDone(self, &zero);
        return;
    }
    if (self->m_txKind == (uint8_t)XETHERCAT_TX_CYCLE) {
        uint8_t pos = 1u;
        /* 周期帧：先处理附加数据报（FRMW 时间分发 / AL 状态轮转读），
         * 最后按过程数据 LRW 的 WKC 判定整周期。 */
        if (expected >= (uint8_t)(pos + 1u) &&
            self->m_cycleCmd[pos] == (uint8_t)XEtherCATCommand_FRMW) {
            xethercatMasterOnCycleFrmw(self, &dgs[pos]);
            ++pos;
        }
        if (pos < expected &&
            self->m_cycleCmd[pos] == (uint8_t)XEtherCATCommand_FPRD)
            xethercatMasterOnCycleAl(self, &dgs[pos]);
        xethercatMasterOnCycleDone(self, &dgs[0]);
        return;
    }
    xethercatMasterOnTxDone(self, &dgs[0]);
}

/* ==================== 定时器事件 ==================== */

static void VXEtherCATMaster_timerEvent(XObject* obj, XTimerEvent* event)
{
    XEtherCATMaster* self = (XEtherCATMaster*)obj;
    XTimerId id;
    if (!self || !event) return;
    id = XTimerEvent_timerId(event);
    if (id == self->m_cycleTimer) {
        if (self->m_state == XEtherCATMasterState_Operational &&
            self->m_phase == XETHERCAT_PHASE_RUN)
            xethercatMasterStartCycle(self);
        return;
    }
    if (id == self->m_txTimer) {
        XObject_killTimer(obj, self->m_txTimer);
        self->m_txTimer = XTIMER_INVALID_ID;
        if (self->m_timerMode == XETHERCAT_TIMER_DELAY) {
            self->m_timerMode = XETHERCAT_TIMER_NONE;
            if (self->m_recoverActive && self->m_phase != XETHERCAT_PHASE_SYNC)
                xethercatMasterRecoverStep(self);
            else if (self->m_sdoActive) {
                /* POLL 相的重试必须重发 SM1 状态轮询帧：m_cfgData[0] 是上一
                 * 帧的快照，只靠它循环会永远读到旧值——异步应答的从站（真机
                 * /两段式从站栈：exchange 置 pending、协议层稍后产应答）首次
                 * poll 时还没写 SM1，之后所有重试都在读同一个 0（S13 闭环
                 * 抓出）。sendPoll 的完成回调会带着新状态回到 POLL 分支。 */
                if (self->m_sdoPhase == XETHERCAT_SDO_POLL)
                    xethercatMasterSdoSendPoll(self);
                else
                    xethercatMasterSdoStep(self);
            }
            else if (self->m_siiActive)
                xethercatMasterSiiStep(self);
            else
                xethercatMasterStep(self);
            return;
        }
        self->m_timerMode = XETHERCAT_TIMER_NONE;
        xethercatMasterOnTimeout(self);
        return;
    }
    XClass_Parent(XObject, EXObject_TimerEvent,
                  void (*)(XObject*, XTimerEvent*))((XObject*)self, event);
}

/* ==================== 类四件套 ==================== */

/* 析构虚槽（EXClass_Deinit）：堆形态 XClassDelete（析构+回收）、栈形态
 * XClassDeinit 都走这里；不自写公开 _deinit——仓库约定。 */
static void VXEtherCATMaster_deinit(XObject* obj)
{
    XEtherCATMaster* self = (XEtherCATMaster*)obj;
    if (!self) return;
    XEtherCATMaster_stop(self);
    if (self->m_sdoQueue) {
        XMemory_free(self->m_sdoQueue, XCLASS_DEFAULT_MEMORY_TYPE);
        self->m_sdoQueue = NULL;
    }
    XClassDeinit(&self->m_regQueue);
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

XVtable* XEtherCATMaster_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XEtherCATMaster)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXEtherCATMaster_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXEtherCATMaster_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(XEtherCATMaster);
    return XVTABLE_DEFAULT;
}

void XEtherCATMaster_init(XEtherCATMaster* self, XEtherCATPort* port)
{
    if (!self) return;
    memset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassGetVtable(self) = XEtherCATMaster_class_init();
    self->m_port = port;
    self->m_state = XEtherCATMasterState_Idle;
    self->m_phase = XETHERCAT_PHASE_IDLE;
    self->m_cycleMs = 4u;
    self->m_txTimer = XTIMER_INVALID_ID;
    self->m_cycleTimer = XTIMER_INVALID_ID;
    self->m_lastError = XEtherCATError_None;
    self->m_dcEnabled = 1u;
    self->m_dcRefSlave = 0xFFFFu;
    self->m_sdoQueue = XMemory_calloc(XETHERCAT_SDO_QUEUE_CAP,
                                      sizeof(struct XEtherCATMasterSdoReq),
                                      XCLASS_DEFAULT_MEMORY_TYPE);
    /* 寄存器请求队列用框架件 XCircularQueue（定容 FIFO、值语义）。 */
    XCircularQueue_init(&self->m_regQueue, sizeof(struct XEtherCATMasterRegReq),
                        XETHERCAT_REG_QUEUE_CAP);
    /* OOM 时 init 内部直接返回（容量 0，后续 push 会在 isFull 里除零）：
     * 记下队列是否可用，不可用时 enqueue/BeginNext 直接拒绝。 */
    self->m_regQueueReady =
        (XCircularQueue_capacity_base(xethercatMasterRegQueueConst(self)) > 0u) ? 1u : 0u;
    xethercatMasterSdoReset(self);
    xethercatMasterRegReset(self);
}

XEtherCATMaster* XEtherCATMaster_create(XEtherCATPort* port)
{
    XEtherCATMaster* self;
    if (!port) return NULL;
    self = (XEtherCATMaster*)XMemory_calloc(1, sizeof(XEtherCATMaster),
                                        XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XEtherCATMaster_init(self, port);
    Set_Class_Memory((XObject*)self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap((XObject*)self, 1);
    return self;
}

/* ==================== 配置/启动/停止 ==================== */

bool XEtherCATMaster_setSlaveSetups(XEtherCATMaster* self, const XEtherCATSlaveSetup* setups,
                                int count)
{
    if (!self || !setups || count <= 0 || count > XETHERCAT_MAX_SLAVES)
        return false;
    if (self->m_state != XEtherCATMasterState_Idle &&
        self->m_state != XEtherCATMasterState_Stopped)
        return false;
    memcpy(self->m_setups, setups, (size_t)count * sizeof(XEtherCATSlaveSetup));
    self->m_setupCount = count;
    return true;
}

void XEtherCATMaster_setDcClock(XEtherCATMaster* self, XEtherCATDcClockFn fn, void* user)
{
    if (!self) return;
    self->m_dcClockFn = fn;
    self->m_dcClockUser = user;
}

bool XEtherCATMaster_setDcEnabled(XEtherCATMaster* self, bool enabled)
{
    if (!self) return false;
    if (self->m_state != XEtherCATMasterState_Idle &&
        self->m_state != XEtherCATMasterState_Stopped)
        return false;
    self->m_dcEnabled = enabled ? 1u : 0u;
    return true;
}

bool XEtherCATMaster_start(XEtherCATMaster* self, uint32_t cycleMs)
{
    if (!self || !self->m_port || self->m_setupCount <= 0)
        return false;
    if (self->m_state == XEtherCATMasterState_Operational ||
        self->m_state == XEtherCATMasterState_Configuring ||
        self->m_state == XEtherCATMasterState_Scanning)
        return true;
    if (cycleMs == 0u) cycleMs = 1u;
    if (cycleMs > 1000u) cycleMs = 1000u;
    self->m_cycleMs = cycleMs;
    self->m_cycleTimeoutMs = cycleMs * 2u;
    if (self->m_cycleTimeoutMs < XETHERCAT_CYCLE_TIMEOUT_MIN_MS)
        self->m_cycleTimeoutMs = XETHERCAT_CYCLE_TIMEOUT_MIN_MS;

    self->m_slaveCount = 0u;
    self->m_cfgSlave = 0u;
    self->m_scanIndex = 0u;
    self->m_txOutstanding = 0u;
    self->m_txRetries = 0u;
    self->m_consecutiveErrors = 0u;
    self->m_lastError = XEtherCATError_None;
    self->m_lastErrorText[0] = '\0';
    memset(self->m_slaves, 0, sizeof(self->m_slaves));
    memset(self->m_pdoInfos, 0, sizeof(self->m_pdoInfos));
    memset(self->m_outputImage, 0, sizeof(self->m_outputImage));
    memset(self->m_inputImage, 0, sizeof(self->m_inputImage));
    self->m_outputTotal = 0u;
    self->m_inputTotal = 0u;
    self->m_expectedWkc = 0u;
    self->m_lastWkc = 0u;
    self->m_layoutReady = 0u;
    self->m_dcRoundActive = 0u;
    self->m_dcSyncActive = 0u;
    self->m_dcSlaveHasDc = 0u;
    self->m_dcRefSlave = 0xFFFFu;
    self->m_dcStep = XETHERCAT_DC_STEP_CLEAR_ACT;
    self->m_dcSyncStep = XETHERCAT_SYNC_STEP_DEACT;
    self->m_dcMasterTimeNs = 0u;
    self->m_dcSysTimeNs = 0u;
    self->m_dcSyncT1Ns = 0u;
    self->m_dcSyncStartNs = 0u;
    self->m_dcSyncCycleNs = 0u;
    self->m_dcSyncSlave = 0u;
    /* 运行期 DC 时间分发：旧一次启动的参考时间/偏差不能带进新启动。 */
    self->m_dcTimeNs = 0u;
    self->m_dcOffsetNs = 0;
    self->m_dcTimeValid = 0u;
    self->m_dcExpectedWkc = 0u;
    self->m_cycleDgCount = 1u;
    self->m_cycleCmd[0] = 0u;
    self->m_cycleCmd[1] = 0u;
    self->m_cycleCmd[2] = 0u;
    self->m_cycleIndex[0] = 0u;
    self->m_cycleIndex[1] = 0u;
    self->m_cycleIndex[2] = 0u;
    /* 运行期健壮性：状态轮转/恢复/错误计数器快照都按本次运行重新起算。 */
    self->m_statePollIndex = 0u;
    self->m_statePollSlave = 0u;
    self->m_recoverActive = 0u;
    self->m_recoverAuto = 0u;
    self->m_recoverPhase = 0u;
    self->m_recoverSlave = 0u;
    self->m_recoverPollIndex = 0u;
    self->m_recoverPrerollRounds = 0u;
    self->m_recoverStrikes = 0u;
    self->m_recoverAck = 0u;
    self->m_recoverDeadlineMs = 0u;
    memset(self->m_recoverNeed, 0, sizeof(self->m_recoverNeed));
    memset(self->m_recoverPollKnown, 0, sizeof(self->m_recoverPollKnown));
    memset(self->m_autoRecoverCount, 0, sizeof(self->m_autoRecoverCount));
    memset(self->m_autoRecoverMs, 0, sizeof(self->m_autoRecoverMs));
    memset(self->m_errorCountersValid, 0, sizeof(self->m_errorCountersValid));
    xethercatMasterSdoReset(self);
    xethercatMasterRegReset(self);
    xethercatMasterSiiReset(self);

    XEtherCATPort_setFrameHandler(self->m_port, xethercatMasterOnPortFrame, self);
    if (!XEtherCATPort_open(self->m_port)) {
        xethercatMasterSetError(self, XEtherCATError_PortOpen,
                            XEtherCATPort_lastError(self->m_port));
        return false;
    }
    xethercatMasterSetState(self, XEtherCATMasterState_Opening);
    self->m_phase = XETHERCAT_PHASE_RESET_ALL;
    xethercatMasterSetState(self, XEtherCATMasterState_Scanning);
    xethercatMasterStep(self);
    return true;
}

void XEtherCATMaster_stop(XEtherCATMaster* self)
{
    if (!self) return;
    /* 先切 Stopping：寄存器队列的失败收口不能再启动新请求。 */
    if (self->m_state != XEtherCATMasterState_Idle)
        self->m_state = XEtherCATMasterState_Stopping;
    self->m_recoverActive = 0u;
    self->m_recoverAuto = 0u;
    if (self->m_txTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_txTimer);
        self->m_txTimer = XTIMER_INVALID_ID;
    }
    if (self->m_cycleTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_cycleTimer);
        self->m_cycleTimer = XTIMER_INVALID_ID;
    }
    self->m_timerMode = XETHERCAT_TIMER_NONE;
    self->m_txOutstanding = 0u;
    /* 在途的启动期配置态 SDO（PDO 核对）静默收口：不发公开完成信号、不推进
     * 配置阶段、不置 Error（与 SII 配置态同款）。 */
    if (self->m_sdoConfig != 0u) {
        self->m_sdoConfig = 0u;
        self->m_cfgSdoLen = 0u;
        if (self->m_sdoSavedValid) {
            self->m_lastSdo = self->m_sdoSaved;
            self->m_sdoSavedValid = 0u;
        }
    }
    self->m_sdoActive = 0u;
    /* 停止时把在途 SII 以失败收口（等待方不能永远等不到完成事件）。
     * 启动期身份读取是内部事务：静默收口（不发公开完成信号、不进配置推进，
     * stop 不应据此把主站置 Error）。 */
    if (self->m_siiActive) {
        if (self->m_siiConfigMode != 0u) {
            self->m_siiConfigMode = 0u;
            self->m_lastSii.m_status = XEtherCATError_Timeout;
            self->m_lastSii.m_wordsDone = self->m_siiWordsDone;
            self->m_siiActive = 0u;
        } else {
            xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
        }
    }
    xethercatMasterSiiReset(self);

    /* 在途/排队的寄存器请求以超时收口（等待方不能永远等不到完成）。 */
    xethercatMasterRegAbort(self);
    xethercatMasterRegReset(self);

    if (self->m_port) {
        /* 尽力把从站回 INIT（不等应答；随后关端口）。 */
        if (XEtherCATPort_isOpen(self->m_port)) {
            XEtherCATFrameBuilder builder;
            uint8_t frame[XETHERCAT_MAX_FRAME_LEN];
            uint8_t data[2];
            uint32_t frameLen = 0u;
            data[0] = (uint8_t)XEtherCATState_Init;
            data[1] = 0u;
            if (XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame),
                                       XEtherCATPort_destinationMac(self->m_port),
                                       XEtherCATPort_sourceMac(self->m_port)) &&
                XEtherCATFrameBuilder_addDatagram(&builder, (uint8_t)XEtherCATCommand_BWR,
                                              0u, 0u,
                                              (uint16_t)XEtherCATReg_AlControl,
                                              data, 2u, NULL) &&
                XEtherCATFrameBuilder_finish(&builder, &frameLen)) {
                (void)XEtherCATPort_sendFrame(self->m_port, frame, frameLen);
            }
        }
        XEtherCATPort_setFrameHandler(self->m_port, NULL, NULL);
        XEtherCATPort_close(self->m_port);
    }
    if (self->m_state != XEtherCATMasterState_Idle) {
        self->m_state = XEtherCATMasterState_Stopped;
        self->m_phase = XETHERCAT_PHASE_IDLE;
        XEtherCATMaster_stateChanged_signal(self);
    }
}

/* ==================== 查询 ==================== */

XEtherCATMasterState XEtherCATMaster_state(const XEtherCATMaster* self)
{
    return self ? self->m_state : XEtherCATMasterState_Idle;
}

bool XEtherCATMaster_isOperational(const XEtherCATMaster* self)
{
    return self && self->m_state == XEtherCATMasterState_Operational;
}

bool XEtherCATMaster_cycleInFlight(const XEtherCATMaster* self)
{
    return self && self->m_txOutstanding &&
           self->m_txKind == (uint8_t)XETHERCAT_TX_CYCLE;
}

int XEtherCATMaster_slaveCount(const XEtherCATMaster* self)
{
    return self ? (int)self->m_slaveCount : 0;
}

bool XEtherCATMaster_slaveInfo(const XEtherCATMaster* self, int index, XEtherCATSlaveInfo* out)
{
    if (!self || !out || index < 0 || index >= (int)self->m_slaveCount) return false;
    *out = self->m_slaves[index];
    return true;
}

bool XEtherCATMaster_slaveSetup(const XEtherCATMaster* self, int index,
                                XEtherCATSlaveSetup* out)
{
    const XEtherCATSlaveSetup* setup;
    if (!self || !out || index < 0 || index >= (int)self->m_slaveCount) return false;
    setup = xethercatMasterSetupOf(self, (uint16_t)index);
    if (!setup) return false;
    *out = *setup;
    return true;
}

bool XEtherCATMaster_slavePdo(const XEtherCATMaster* self, int index, XEtherCATPdoInfo* out)
{
    if (!self || !out || index < 0 || index >= (int)self->m_slaveCount) return false;
    if (self->m_slaves[index].m_pdoVerified == 0u) return false;
    *out = self->m_pdoInfos[index];
    return true;
}

bool XEtherCATMaster_layoutReady(const XEtherCATMaster* self)
{
    return self && self->m_layoutReady != 0u;
}

uint32_t XEtherCATMaster_cycleMs(const XEtherCATMaster* self)
{
    return self ? self->m_cycleMs : 0u;
}

uint16_t XEtherCATMaster_lastWkc(const XEtherCATMaster* self)
{
    return self ? self->m_lastWkc : 0u;
}

uint64_t XEtherCATMaster_cycleCount(const XEtherCATMaster* self)
{
    return self ? self->m_stats.m_cycles : 0u;
}

bool XEtherCATMaster_dcTime(const XEtherCATMaster* self, uint64_t* ns)
{
    if (!self || !ns || self->m_dcTimeValid == 0u) return false;
    *ns = self->m_dcTimeNs;
    return true;
}

bool XEtherCATMaster_dcOffset(const XEtherCATMaster* self, int64_t* ns)
{
    if (!self || !ns || self->m_dcTimeValid == 0u) return false;
    *ns = self->m_dcOffsetNs;
    return true;
}

int XEtherCATMaster_dcRefSlave(const XEtherCATMaster* self)
{
    if (!self || self->m_dcRefSlave == 0xFFFFu ||
        self->m_dcRefSlave >= self->m_slaveCount)
        return -1;
    return (int)self->m_dcRefSlave;
}

const XEtherCATMasterStats* XEtherCATMaster_stats(const XEtherCATMaster* self)
{
    return self ? &self->m_stats : NULL;
}

XEtherCATError XEtherCATMaster_lastError(const XEtherCATMaster* self)
{
    return self ? self->m_lastError : XEtherCATError_None;
}

const char* XEtherCATMaster_lastErrorText(const XEtherCATMaster* self)
{
    return self ? self->m_lastErrorText : "";
}

bool XEtherCATMaster_slaveState(const XEtherCATMaster* self, int index,
                                uint8_t* state, uint16_t* code)
{
    if (!self || index < 0 || index >= (int)self->m_slaveCount) return false;
    if (state)
        *state = (uint8_t)(self->m_slaves[index].m_alStatus & XETHERCAT_AL_STATE_MASK);
    if (code) *code = self->m_slaves[index].m_alStatusCode;
    return true;
}

/* ==================== 异步寄存器读写公共入口 ==================== */

bool XEtherCATMaster_readRegs(XEtherCATMaster* self, int slaveIndex, uint16_t ado,
                              uint32_t len, uint32_t reqId, uint32_t timeoutMs)
{
    return xethercatMasterRegEnqueue(self, slaveIndex, ado, NULL, len, reqId, timeoutMs,
                                     false, false);
}

bool XEtherCATMaster_writeRegs(XEtherCATMaster* self, int slaveIndex, uint16_t ado,
                               const uint8_t* data, uint32_t len, uint32_t reqId,
                               uint32_t timeoutMs)
{
    return xethercatMasterRegEnqueue(self, slaveIndex, ado, data, len, reqId, timeoutMs,
                                     true, false);
}

bool XEtherCATMaster_lastRegResult(const XEtherCATMaster* self, XEtherCATRegResult* out)
{
    if (!self || !out) return false;
    *out = self->m_lastReg;
    return self->m_regSerial != 0u;
}

bool XEtherCATMaster_errorCounters(XEtherCATMaster* self, int slaveIndex, uint32_t reqId)
{
    return xethercatMasterRegEnqueue(self, slaveIndex, (uint16_t)0x0300u, NULL, 20u, reqId,
                                     XETHERCAT_REG_TIMEOUT_DEF_MS, false, true);
}

bool XEtherCATMaster_lastErrorCounters(const XEtherCATMaster* self, int slaveIndex,
                                       XEtherCATErrorCounters* out)
{
    if (!self || !out || slaveIndex < 0 || slaveIndex >= (int)self->m_slaveCount)
        return false;
    if (self->m_errorCountersValid[slaveIndex] == 0u) return false;
    *out = self->m_lastErrorCounters[slaveIndex];
    return true;
}

/* ==================== 看门狗配置 / 掉线恢复 ==================== */

void XEtherCATMaster_setWatchdogMs(XEtherCATMaster* self, uint32_t smMs, uint32_t pdiMs)
{
    if (!self) return;
    self->m_watchdogSmMs = smMs;
    self->m_watchdogPdiMs = pdiMs;
    /* 只要调用过本接口就视为「显式配置」：之后 smMs 为 0 时下次启动写
     * 0x0420 = 0 把从站的缺省看门狗关掉（包含从「缺省非 0」的从站一开始就
     * 显式关掉看门狗的场合）。从未调用过（缺省）则一个寄存器都不写。
     * 运行期只记配置：寄存器在第二次启动轮（写 SM2 之前）逐台写，
     * 改了要下一次 start 才生效。 */
    self->m_wdConfigured = 1u;
}

bool XEtherCATMaster_recover(XEtherCATMaster* self)
{
    if (!self) return false;
    if (self->m_state != XEtherCATMasterState_Error) return false;
    xethercatMasterRecoverBegin(self, false);
    return true;
}

bool XEtherCATMaster_setAutoRecover(XEtherCATMaster* self, bool enabled)
{
    if (!self) return false;
    self->m_autoRecover = enabled ? 1u : 0u;
    return true;
}

/* ==================== 过程数据 ==================== */

uint32_t XEtherCATMaster_outputBytes(const XEtherCATMaster* self)
{
    return self ? self->m_outputTotal : 0u;
}

uint32_t XEtherCATMaster_inputBytes(const XEtherCATMaster* self)
{
    return self ? self->m_inputTotal : 0u;
}

uint8_t* XEtherCATMaster_outputImage(XEtherCATMaster* self, uint32_t* outLen)
{
    if (!self) return NULL;
    if (outLen) *outLen = self->m_outputTotal;
    return self->m_outputImage;
}

const uint8_t* XEtherCATMaster_inputImage(const XEtherCATMaster* self, uint32_t* outLen)
{
    if (!self) return NULL;
    if (outLen) *outLen = self->m_inputTotal;
    return self->m_inputImage;
}

bool XEtherCATMaster_writeOutputs(XEtherCATMaster* self, uint32_t offset,
                              const uint8_t* data, uint32_t len)
{
    if (!self || !data || self->m_state != XEtherCATMasterState_Operational)
        return false;
    if (offset > (uint32_t)self->m_outputTotal) return false;
    if (offset + len > (uint32_t)self->m_outputTotal) return false;
    memcpy(self->m_outputImage + offset, data, len);
    return true;
}

uint32_t XEtherCATMaster_readInputs(const XEtherCATMaster* self, uint32_t offset,
                                uint8_t* buf, uint32_t cap)
{
    uint32_t avail;
    uint32_t n;
    if (!self || !buf || cap == 0u) return 0u;
    if (offset >= (uint32_t)self->m_inputTotal) return 0u;
    avail = (uint32_t)self->m_inputTotal - offset;
    n = avail < cap ? avail : cap;
    memcpy(buf, self->m_inputImage + offset, n);
    return n;
}

/* ==================== SDO 公共入口 ==================== */

static bool xethercatMasterSdoEnqueue(XEtherCATMaster* self, int slaveIndex, uint32_t reqId,
                                  uint16_t index, uint8_t subIndex,
                                  const uint8_t* data, uint32_t len, bool isWrite,
                                  uint32_t timeoutMs, bool configMode)
{
    struct XEtherCATMasterSdoReq* req;
    if (!self || !self->m_sdoQueue) return false;
    /* 恢复期间拒绝新入队（恢复状态机会消费在途帧，事务无法正常收口）。 */
    if (self->m_recoverActive != 0u) return false;
    if (configMode) {
        /* 启动期配置态请求：第一轮配置期间执行（公开 SDO 只在 OP 后执行）。 */
        if (self->m_state != XEtherCATMasterState_Scanning &&
            self->m_state != XEtherCATMasterState_Configuring)
            return false;
        /* 不与公开 SDO / SII 并发（启动期本来就没有这些在途）。 */
        if (self->m_siiActive) return false;
        if (self->m_sdoActive && self->m_sdoConfig == 0u) return false;
    } else if (self->m_state != XEtherCATMasterState_Operational) {
        return false;
    }
    if (slaveIndex < 0 || slaveIndex >= (int)self->m_slaveCount) return false;
    if (self->m_sdoQueueCount >= XETHERCAT_SDO_QUEUE_CAP) return false;
    if (isWrite && (!data || len == 0u || len > XETHERCAT_MAX_SDO_BYTES)) return false;
    req = xethercatMasterSdoAt(self, self->m_sdoQueueTail);
    if (!req) return false;
    memset(req, 0, sizeof(*req));
    req->m_reqId = reqId;
    req->m_index = index;
    req->m_subIndex = subIndex;
    req->m_slaveIndex = (uint16_t)slaveIndex;
    req->m_isWrite = isWrite ? 1u : 0u;
    req->m_configMode = configMode ? 1u : 0u;
    req->m_len = isWrite ? len : 0u;
    if (isWrite) memcpy(req->m_data, data, len);
    req->m_timeoutMs = timeoutMs ? timeoutMs : 200u;
    self->m_sdoQueueTail = (uint16_t)((self->m_sdoQueueTail + 1u) % XETHERCAT_SDO_QUEUE_CAP);
    ++self->m_sdoQueueCount;
    xethercatMasterSdoBeginNext(self);
    return true;
}

/**
 * @brief 启动期配置态 SDO（内部入口）：读/写一个对象，完成后交 PDO 核对序列。
 * @details 请求进同一个 SDO 队列并标记为配置态：不受「必须 OP」限制，但仍遵守
 *          同一时刻只有一帧在途，也不与公开 SDO / SII 并发。完成时不发
 *          sdoCompleted、不覆盖 m_lastSdo、不计入 SDO 统计。
 */
static bool xethercatMasterConfigSdo(XEtherCATMaster* self, int slaveIndex, bool isWrite,
                                     uint16_t index, uint8_t subIndex,
                                     const uint8_t* data, uint32_t len)
{
    return xethercatMasterSdoEnqueue(self, slaveIndex, 0u, index, subIndex,
                                     data, len, isWrite, 200u, true);
}

bool XEtherCATMaster_sdoRead(XEtherCATMaster* self, uint32_t reqId, uint16_t index,
                         uint8_t subIndex, uint32_t timeoutMs)
{
    return xethercatMasterSdoEnqueue(self, 0, reqId, index, subIndex,
                                 NULL, 0u, false, timeoutMs, false);
}

bool XEtherCATMaster_sdoWrite(XEtherCATMaster* self, uint32_t reqId, uint16_t index,
                          uint8_t subIndex, const uint8_t* data, uint32_t len,
                          uint32_t timeoutMs)
{
    return xethercatMasterSdoEnqueue(self, 0, reqId, index, subIndex,
                                 data, len, true, timeoutMs, false);
}

bool XEtherCATMaster_sdoReadSlave(XEtherCATMaster* self, int slaveIndex, uint32_t reqId,
                              uint16_t index, uint8_t subIndex, uint32_t timeoutMs)
{
    return xethercatMasterSdoEnqueue(self, slaveIndex, reqId, index, subIndex,
                                 NULL, 0u, false, timeoutMs, false);
}

bool XEtherCATMaster_sdoWriteSlave(XEtherCATMaster* self, int slaveIndex, uint32_t reqId,
                               uint16_t index, uint8_t subIndex,
                               const uint8_t* data, uint32_t len,
                               uint32_t timeoutMs)
{
    return xethercatMasterSdoEnqueue(self, slaveIndex, reqId, index, subIndex,
                                 data, len, true, timeoutMs, false);
}

bool XEtherCATMaster_lastSdoResult(const XEtherCATMaster* self, XEtherCATSdoResult* out)
{
    if (!self || !out) return false;
    *out = self->m_lastSdo;
    return self->m_lastSdo.m_serial != 0u;
}

/* ==================== SII 公共入口 / 结果 ==================== */

bool XEtherCATMaster_siiRead(XEtherCATMaster* self, int slaveIndex, uint32_t reqId,
                         uint16_t wordAddress, uint16_t wordCount,
                         uint32_t timeoutMs)
{
    if (!self) return false;
    /* 公开入口只允许 OP 之后读 SII；启动期身份读取走内部 xethercatMasterSiiStart。 */
    if (self->m_state != XEtherCATMasterState_Operational) return false;
    if (slaveIndex < 0 || slaveIndex >= (int)self->m_slaveCount) return false;
    if (wordCount == 0u || wordCount > XETHERCAT_SII_MAX_WORDS) return false;
    /* SII 无队列：SII/SDO/寄存器事务在途或任一帧在途都直接拒绝。 */
    if (self->m_siiActive || self->m_sdoActive || self->m_regActive ||
        self->m_txOutstanding) return false;
    /* 返回 true 只代表受理；完成（成功或失败）经 siiCompleted 信号通知。 */
    return xethercatMasterSiiStart(self, slaveIndex, reqId, wordAddress, wordCount,
                                   timeoutMs, false);
}

bool XEtherCATMaster_lastSiiResult(const XEtherCATMaster* self, XEtherCATSiiResult* out)
{
    if (!self || !out) return false;
    *out = self->m_lastSii;
    return self->m_lastSii.m_serial != 0u;
}

bool XEtherCATMaster_lastEmcy(const XEtherCATMaster* master, XEtherCATEmcyInfo* out)
{
    if (!master || !out) return false;
    *out = master->m_lastEmcy;
    return master->m_lastEmcy.m_serial != 0u;
}

/* ==================== SDO 推进 ==================== */

/**
 * @brief 收下一条从站主动 Emergency（CoE EMCY，SM1 读回缓冲里）。
 * @param self 主站。
 * @param mbxLen 邮箱长度字段（SM1 窗口的长度头；合法性由调用方校验）。
 * @details 布局照从站 XEtherCATSlave 的发送端：头 6 字节 + CoE 头 2 字节 +
 *          错误码 2 + 寄存器 1 + 厂商数据（≤ XETHERCAT_EMCY_DATA_MAX，
 *          超长截断不判失败）。同批多台的 EMCY 逐条送达。
 */
static void xethercatMasterEmcyReceive(XEtherCATMaster* self, uint16_t mbxLen)
{
    struct XEtherCATMasterSdoReq* req;
    uint16_t dataLen;
    uint16_t i;

    if (!self) return;
    memset(&self->m_lastEmcy, 0, sizeof(self->m_lastEmcy));
    self->m_lastEmcy.m_serial = ++self->m_emcySerial;
    req = xethercatMasterSdoAt(self, self->m_sdoQueueHead);
    self->m_lastEmcy.m_slaveIndex = req ? req->m_slaveIndex : 0u;
    self->m_lastEmcy.m_counter =
        (uint8_t)((self->m_cfgData[5] >> XETHERCAT_MBX_TYPE_COUNTER_SHIFT) & 0x0Fu);
    self->m_lastEmcy.m_code = XEtherCAT_readU16(self->m_cfgData + 8u);
    self->m_lastEmcy.m_reg = self->m_cfgData[10];
    dataLen = (uint16_t)(mbxLen >= 5u ? mbxLen - 5u : 0u);
    if (dataLen > XETHERCAT_EMCY_DATA_MAX) dataLen = XETHERCAT_EMCY_DATA_MAX;
    self->m_lastEmcy.m_len = (uint8_t)dataLen;
    for (i = 0u; i < dataLen; ++i)
        self->m_lastEmcy.m_data[i] = self->m_cfgData[11u + i];
    ++self->m_stats.m_emcyReceived;
    XEtherCATMaster_emcyReceived_signal(self);
}

static void xethercatMasterSdoStep(XEtherCATMaster* self)
{
    struct XEtherCATMasterSdoReq* req;
    uint8_t status;
    uint16_t mbxLen;
    uint8_t coeService;
    uint8_t command;
    uint16_t index;
    uint8_t subIndex;
    int result = XEtherCATError_Sdo;

    if (!self || !self->m_sdoActive) return;
    req = xethercatMasterSdoAt(self, self->m_sdoQueueHead);
    if (!req) {
        self->m_sdoActive = 0u;
        return;
    }
    if (xethercatMasterNowMs() > self->m_sdoDeadlineMs) {
        xethercatMasterSdoFail(self, XEtherCATError_Timeout);
        xethercatMasterSdoBeginNext(self);
        return;
    }

    switch (self->m_sdoPhase) {
    case XETHERCAT_SDO_WRITE:
        if (!xethercatMasterSdoSendRequest(self)) {
            xethercatMasterSdoFail(self, XEtherCATError_Mailbox);
            xethercatMasterSdoBeginNext(self);
        }
        return;

    case XETHERCAT_SDO_POLL:
        status = self->m_cfgData[0];
        if ((status & XETHERCAT_SM_STATUS_MAILBOX_FULL) != 0u) {
            if (!xethercatMasterSdoSendRead(self)) {
                xethercatMasterSdoFail(self, XEtherCATError_Mailbox);
                xethercatMasterSdoBeginNext(self);
            }
            return;
        }
        if (self->m_pollRetries < XETHERCAT_STATE_POLL_MAX) {
            ++self->m_pollRetries;
            xethercatMasterScheduleDelay(self, XETHERCAT_SDO_POLL_MS);
            return;
        }
        xethercatMasterSdoFail(self, XEtherCATError_Timeout);
        xethercatMasterSdoBeginNext(self);
        return;

    case XETHERCAT_SDO_READ: {
        uint16_t dataOff = 12u;
        uint16_t dataLen = 0u;
        uint16_t firstBytes;
        uint16_t unused;
        uint32_t total = 0u;
        uint32_t abortCode;

        mbxLen = XEtherCAT_readU16(self->m_cfgData + 0u);
        /* 邮箱长度必须落在本次实际读回的 SM1 数据内（防越界/被截断）。 */
        if (self->m_sdoRxLen < XETHERCAT_MBX_HEADER_LEN + 3u || mbxLen < 3u ||
            mbxLen > (uint16_t)(self->m_sdoRxLen - XETHERCAT_MBX_HEADER_LEN) ||
            (self->m_cfgData[5] & 0x0Fu) != XETHERCAT_MBXT_COE) {
            xethercatMasterSdoFail(self, XEtherCATError_Mailbox);
            xethercatMasterSdoBeginNext(self);
            return;
        }
        coeService = (uint8_t)((XEtherCAT_readU16(self->m_cfgData + 6u) >> 12) & 0x0Fu);
        command = self->m_cfgData[8];
        if (coeService == (uint8_t)XEtherCATCoeService_Emergency) {
            /* 从站主动 Emergency（不是本请求的应答）：收下上报，回到轮询
             * 等真正的 SDO 应答——邮箱每次只放一帧，EMCY 被读走后 SM1
             * 空出，从站的应答（或重发）随后到达。轮询预算重置：EMCY
             * 排队不应吃掉本次 SDO 的等待次数。 */
            xethercatMasterEmcyReceive(self, mbxLen);
            self->m_sdoPhase = XETHERCAT_SDO_POLL;
            self->m_pollRetries = 0u;
            xethercatMasterScheduleDelay(self, XETHERCAT_SDO_POLL_MS);
            return;
        }
        if (coeService != (uint8_t)XEtherCATCoeService_SdoResponse) {
            xethercatMasterSdoFail(self, XEtherCATError_Mailbox);
            xethercatMasterSdoBeginNext(self);
            return;
        }
        /* 从站中止：命令 0x80，中止码紧跟子索引（SOES SDO_abort 布局）。 */
        if (command == (uint8_t)XEtherCATSdoCommand_Abort) {
            if (mbxLen < 10u) {
                xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_COMMAND);
                return;
            }
            abortCode = XEtherCAT_readU32(self->m_cfgData + 12u);
            self->m_lastSdo.m_abortCode = abortCode;
            self->m_lastSdo.m_len = 4u;
            memcpy(self->m_lastSdo.m_data, self->m_cfgData + 12u, 4u);
            xethercatMasterSdoFail(self, XEtherCATError_Sdo);
            xethercatMasterSdoBeginNext(self);
            return;
        }
        /* 发起/expedited 响应带 index/sub；分段响应不带（订正 3）。 */
        if (!(self->m_sdoSegmented && self->m_sdoStarted)) {
            index = XEtherCAT_readU16(self->m_cfgData + 9u);
            subIndex = self->m_cfgData[11];
            if (index != req->m_index || subIndex != req->m_subIndex) {
                xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_COMMAND);
                return;
            }
        }

        if (req->m_isWrite) {
            if (!self->m_sdoSegmented) {
                /* expedited 下载响应 0x60 */
                if (mbxLen < 10u ||
                    command != (uint8_t)XEtherCATSdoCommand_DownloadResponse) {
                    xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_COMMAND);
                    return;
                }
                result = XEtherCATError_None;
                self->m_lastSdo.m_len = req->m_len;
            } else if (!self->m_sdoStarted) {
                /* 正常下载发起响应 0x60 → 首段已随发起帧送出，从其后继续。 */
                if (command != (uint8_t)XEtherCATSdoCommand_DownloadResponse) {
                    xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_COMMAND);
                    return;
                }
                self->m_sdoStarted = 1u;
                self->m_sdoOffset = self->m_sdoLastBytes;
                if (self->m_sdoOffset >= self->m_sdoTotal) {
                    self->m_lastSdo.m_len = self->m_sdoTotal;
                    result = XEtherCATError_None;
                } else {
                    self->m_sdoToggle = 0u;
                    self->m_sdoPhase = XETHERCAT_SDO_WRITE;
                    xethercatMasterSdoStep(self);
                    return;
                }
            } else {
                /* 下载段响应：命令字高 3 位 0x20 且翻转位等于本段用的翻转位。 */
                if ((command & XETHERCAT_SDO_COMMAND_MASK) !=
                    (uint8_t)XEtherCATSdoCommand_DownloadSegmentResponse) {
                    xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_COMMAND);
                    return;
                }
                if ((command & XETHERCAT_SDO_TOGGLE_BIT) != self->m_sdoToggle) {
                    xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_TOGGLE);
                    return;
                }
                self->m_sdoOffset = (uint16_t)(self->m_sdoOffset + self->m_sdoLastBytes);
                if (self->m_sdoOffset >= self->m_sdoTotal) {
                    result = XEtherCATError_None;
                    self->m_lastSdo.m_len = self->m_sdoTotal;
                } else {
                    self->m_sdoToggle ^= XETHERCAT_SDO_TOGGLE_BIT;
                    self->m_sdoPhase = XETHERCAT_SDO_WRITE;
                    xethercatMasterSdoStep(self);
                    return;
                }
            }
        } else {
            if (!self->m_sdoSegmented) {
                if ((command & XETHERCAT_SDO_EXPEDITED_BIT) != 0u) {
                    /* expedited 上传响应：数据长度由命令字 bit2~3 指示。 */
                    uint32_t n = 4u - ((uint32_t)(command >> 2) & 0x03u);
                    if (mbxLen < 10u) {
                        xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_COMMAND);
                        return;
                    }
                    if (n > XETHERCAT_MAX_SDO_BYTES) n = XETHERCAT_MAX_SDO_BYTES;
                    memcpy(self->m_lastSdo.m_data, self->m_cfgData + 12u, n);
                    self->m_lastSdo.m_len = n;
                    result = XEtherCATError_None;
                } else if ((command & XETHERCAT_SDO_COMMAND_MASK) ==
                           (uint8_t)XEtherCATSdoCommand_UploadResponse) {
                    /* 正常上传发起响应：data+12 = 总长度，data+16 起是首段
                     * （邮箱数据长度 − 10；SOEM ec_coe.c 同款）。 */
                    if (mbxLen < 10u) {
                        xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_COMMAND);
                        return;
                    }
                    total = XEtherCAT_readU32(self->m_cfgData + 12u);
                    if (total == 0u || total > XETHERCAT_MAX_SDO_BYTES) {
                        xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_COMMAND);
                        return;
                    }
                    firstBytes = (uint16_t)(mbxLen - 10u);
                    if ((uint32_t)firstBytes > total) firstBytes = (uint16_t)total;
                    if (firstBytes > 0u)
                        memcpy(self->m_lastSdo.m_data, self->m_cfgData + 16u, firstBytes);
                    self->m_sdoTotal = (uint16_t)total;
                    self->m_sdoOffset = firstBytes;
                    self->m_sdoToggle = 0u;
                    self->m_sdoSegmented = 1u;
                    self->m_sdoStarted = 1u;
                    if (self->m_sdoOffset >= self->m_sdoTotal) {
                        self->m_lastSdo.m_len = total;
                        result = XEtherCATError_None;
                    } else {
                        self->m_sdoPhase = XETHERCAT_SDO_WRITE;
                        xethercatMasterSdoStep(self);
                        return;
                    }
                } else {
                    xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_COMMAND);
                    return;
                }
            } else {
                /* 上传段响应：CoE2 + cmd1 + data（data 从 mbx+9 起）。 */
                if ((command & XETHERCAT_SDO_COMMAND_MASK) !=
                    (uint8_t)XEtherCATSdoCommand_UploadSegmentResponse) {
                    xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_COMMAND);
                    return;
                }
                if ((command & XETHERCAT_SDO_TOGGLE_BIT) != self->m_sdoToggle) {
                    xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_TOGGLE);
                    return;
                }
                dataOff = 9u;
                dataLen = (uint16_t)(mbxLen - 3u);
                if ((command & XETHERCAT_SDO_LAST_SEGMENT) != 0u) {
                    /* SOEM：只有最后一段按 7 字节槽发送（邮箱数据长度 10）时才
                     * 按 bit1~3 扣空字节；按实际长度发的最后段忽略该字段。 */
                    unused = (uint16_t)((command >> 1) & 0x07u);
                    if (dataLen == 7u) {
                        if (unused > dataLen) {
                            xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_COMMAND);
                            return;
                        }
                        dataLen = (uint16_t)(dataLen - unused);
                    }
                }
                if ((uint32_t)self->m_sdoOffset + (uint32_t)dataLen > self->m_sdoTotal ||
                    (uint32_t)self->m_sdoOffset + (uint32_t)dataLen > XETHERCAT_MAX_SDO_BYTES) {
                    xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_COMMAND);
                    return;
                }
                if (dataLen > 0u)
                    memcpy(self->m_lastSdo.m_data + self->m_sdoOffset,
                           self->m_cfgData + dataOff, dataLen);
                self->m_sdoOffset = (uint16_t)(self->m_sdoOffset + dataLen);
                if ((command & XETHERCAT_SDO_LAST_SEGMENT) != 0u) {
                    /* 最后一段必须正好补齐声明总长；提前置最后段位（少发）
                     * 按协议错误收口，不能把尾部 0 填充当成成功数据。 */
                    if (self->m_sdoOffset != self->m_sdoTotal) {
                        xethercatMasterSdoProtocolError(self, XETHERCAT_SDO_ABORT_COMMAND);
                        return;
                    }
                    self->m_lastSdo.m_len = self->m_sdoTotal;
                    result = XEtherCATError_None;
                } else {
                    self->m_sdoToggle ^= XETHERCAT_SDO_TOGGLE_BIT;
                    self->m_sdoPhase = XETHERCAT_SDO_WRITE;
                    xethercatMasterSdoStep(self);
                    return;
                }
            }
        }

        xethercatMasterSdoFinish(self, result);
        return;
    }

    default:
        xethercatMasterSdoFail(self, XEtherCATError_Mailbox);
        xethercatMasterSdoBeginNext(self);
        return;
    }
}

/* ==================== 启动期 PDO 核对（配置态 SDO 驱动） ==================== */

/**
 * @brief 报一次 PDO 核对失败（SDO 交互失败）：按 XEtherCATError_Config fail-closed。
 * @param self 主站。
 * @param index 最近一次失败的对象索引。
 * @param subIndex 最近一次失败的子索引。
 */
static void xethercatMasterPdoSdoFail(XEtherCATMaster* self, uint16_t index, uint8_t subIndex)
{
    char text[160];
    if (!self) return;
    XSnprintf(text, sizeof(text), "从站 %u 的 PDO 核对失败（SDO 0x%04X:%u）",
              (unsigned)self->m_pdoCheck.m_slave, (unsigned)index, (unsigned)subIndex);
    xethercatMasterSetError(self, XEtherCATError_Config, text);
}

/**
 * @brief 报一次 PDO 核对失败（分配/映射个数超过本实现的读取上限）。
 * @details 上限（4 个 PDO / 16 个条目）是施工单定的读取能力；超过时静默截断会
 *          少算位数后仍按 ≤ 规则放行（fail-open），故明确按 Config 拒绝。
 */
static void xethercatMasterPdoCountFail(XEtherCATMaster* self, uint16_t index,
                                        uint16_t value, uint16_t limit)
{
    char text[160];
    if (!self) return;
    XSnprintf(text, sizeof(text),
              "从站 %u 的 PDO 核对失败（0x%04X 个数 %u 超过上限 %u）",
              (unsigned)self->m_pdoCheck.m_slave, (unsigned)index,
              (unsigned)value, (unsigned)limit);
    xethercatMasterSetError(self, XEtherCATError_Config, text);
}

/**
 * @brief 发一次配置态 SDO 读（记录最近请求的索引/子索引，失败时用于报错）。
 * @return 已入队 true；入队失败（队列满/状态不允许）false。
 */
static bool xethercatMasterPdoRead(XEtherCATMaster* self, uint16_t index, uint8_t subIndex)
{
    XEtherCATMasterPdoCheck* pc;
    if (!self) return false;
    pc = &self->m_pdoCheck;
    pc->m_reqIndex = index;
    pc->m_reqSub = subIndex;
    return xethercatMasterConfigSdo(self, (int)pc->m_slave, false, index, subIndex, NULL, 0u);
}

/**
 * @brief 按当前子步骤发下一次配置态 SDO 读（一步一帧，由 ConfigSdoDone 推进）。
 */
static void xethercatMasterPdoStep(XEtherCATMaster* self)
{
    XEtherCATMasterPdoCheck* pc;
    uint16_t index;
    uint8_t subIndex;

    if (!self) return;
    pc = &self->m_pdoCheck;
    switch (pc->m_step) {
    case XETHERCAT_PDO_STEP_NSM:
        index = (uint16_t)XETHERCAT_OD_SM_COMM_TYPE;
        subIndex = 0u;
        break;
    case XETHERCAT_PDO_STEP_SM2_TYPE:
        index = (uint16_t)XETHERCAT_OD_SM_COMM_TYPE;
        subIndex = 3u;
        break;
    case XETHERCAT_PDO_STEP_SM3_TYPE:
        index = (uint16_t)XETHERCAT_OD_SM_COMM_TYPE;
        subIndex = 4u;
        break;
    case XETHERCAT_PDO_STEP_ASSIGN_COUNT:
        index = (uint16_t)(pc->m_dir == 0u ? XETHERCAT_OD_RXPDO_ASSIGN
                                           : XETHERCAT_OD_TXPDO_ASSIGN);
        subIndex = 0u;
        break;
    case XETHERCAT_PDO_STEP_ASSIGN_INDEX:
        index = (uint16_t)(pc->m_dir == 0u ? XETHERCAT_OD_RXPDO_ASSIGN
                                           : XETHERCAT_OD_TXPDO_ASSIGN);
        subIndex = (uint8_t)pc->m_assignPos;
        break;
    case XETHERCAT_PDO_STEP_MAP_COUNT:
        index = pc->m_pdoIndex;
        subIndex = 0u;
        break;
    case XETHERCAT_PDO_STEP_MAP_ENTRY:
        index = pc->m_pdoIndex;
        subIndex = (uint8_t)pc->m_entryPos;
        break;
    default:
        return;
    }
    if (!xethercatMasterPdoRead(self, index, subIndex))
        xethercatMasterPdoSdoFail(self, index, subIndex);
}

/**
 * @brief 当前方向（0x1C12 输出 / 0x1C13 输入）的分配表读完后收口。
 */
static void xethercatMasterPdoDirectionDone(XEtherCATMaster* self)
{
    XEtherCATMasterPdoCheck* pc;
    if (!self) return;
    pc = &self->m_pdoCheck;
    if (pc->m_dir == 0u) {
        pc->m_rxCount = (uint8_t)pc->m_assignCount;
        /* 还有输入方向要读（SM3 为输入型）就继续，否则整台结束。 */
        if (pc->m_sm3Type == 4u) {
            xethercatMasterPdoBeginDirection(self, 1u);
            return;
        }
        xethercatMasterPdoFinish(self);
        return;
    }
    pc->m_txCount = (uint8_t)pc->m_assignCount;
    xethercatMasterPdoFinish(self);
}

/**
 * @brief 进入某个方向的 PDO 分配读取（SM 类型不匹配的方向直接跳过）。
 * @param dir 0 = 输出（0x1C12），1 = 输入（0x1C13）。
 */
static void xethercatMasterPdoBeginDirection(XEtherCATMaster* self, uint8_t dir)
{
    XEtherCATMasterPdoCheck* pc;
    if (!self) return;
    pc = &self->m_pdoCheck;
    pc->m_dir = dir;
    pc->m_assignPos = 0u;
    pc->m_assignCount = 0u;
    pc->m_entryCount = 0u;
    pc->m_entryPos = 0u;
    if (dir == 0u) {
        pc->m_rxBits = 0u;
        pc->m_rxCount = 0u;
        pc->m_rxIndexCount = 0u;
        pc->m_rxEntryCount = 0u;
        if (pc->m_sm2Type != 3u) {
            /* SM2 不是输出型：没有输出 PDO，直接看输入方向。 */
            xethercatMasterPdoBeginDirection(self, 1u);
            return;
        }
    } else {
        pc->m_txBits = 0u;
        pc->m_txCount = 0u;
        pc->m_txIndexCount = 0u;
        pc->m_txEntryCount = 0u;
        if (pc->m_sm3Type != 4u) {
            xethercatMasterPdoFinish(self);
            return;
        }
    }
    pc->m_step = XETHERCAT_PDO_STEP_ASSIGN_COUNT;
    xethercatMasterPdoStep(self);
}

/**
 * @brief 当前方向的分配表读完后推进到下一个子索引（读下一个 PDO）。
 */
static void xethercatMasterPdoNextAssign(XEtherCATMaster* self)
{
    XEtherCATMasterPdoCheck* pc;
    if (!self) return;
    pc = &self->m_pdoCheck;
    ++pc->m_assignPos;
    if (pc->m_assignPos > pc->m_assignCount) {
        xethercatMasterPdoDirectionDone(self);
        return;
    }
    pc->m_step = XETHERCAT_PDO_STEP_ASSIGN_INDEX;
    xethercatMasterPdoStep(self);
}

/**
 * @brief 核对结束：位数/条目与选中的配置比对，通过则写结果并推进第一轮。
 * @details 位数规则（施工单订正 1）：过程数据字节数 =（位数 + 7）/ 8，必须
 *          ≤ 配置的 SM 长度（SM 窗口大于过程数据合法；只有 ESI 没写 SM
 *          DefaultSize 时长度本就是 (位数+7)/8，两者才相等）。条目规则
 *          （订正 2）：配置声明了条目且该方向读回恰好 1 个 PDO 时逐值比较，
 *          读回多个 PDO 时只核对位数并把 m_pdoVerified 记成「仅位数」。
 */
static void xethercatMasterPdoFinish(XEtherCATMaster* self)
{
    XEtherCATMasterPdoCheck* pc;
    const XEtherCATSlaveSetup* setup;
    XEtherCATSlaveInfo* info;
    XEtherCATPdoInfo* pdoInfo;
    char text[160];
    uint32_t outBytes;
    uint32_t inBytes;
    uint8_t verified = 2u;
    bool comparedAny = false;
    bool skipped = false;
    uint16_t i;

    if (!self) return;
    pc = &self->m_pdoCheck;
    pc->m_step = XETHERCAT_PDO_STEP_DONE;
    if (pc->m_slave >= self->m_slaveCount) return;
    setup = xethercatMasterSetupOf(self, pc->m_slave);
    info = &self->m_slaves[pc->m_slave];
    pdoInfo = &self->m_pdoInfos[pc->m_slave];
    if (!setup) {
        XSnprintf(text, sizeof(text), "从站 %u 的 PDO 核对失败（没有可用配置）",
                  (unsigned)pc->m_slave);
        xethercatMasterSetError(self, XEtherCATError_Config, text);
        return;
    }
    outBytes = ((uint32_t)pc->m_rxBits + 7u) / 8u;
    inBytes = ((uint32_t)pc->m_txBits + 7u) / 8u;
    if (outBytes > (uint32_t)setup->m_outputLen) {
        XSnprintf(text, sizeof(text),
                  "从站 %u 的 PDO 长度与配置不符（输出 %u 位，配置 %u 字节）",
                  (unsigned)pc->m_slave, (unsigned)pc->m_rxBits,
                  (unsigned)setup->m_outputLen);
        xethercatMasterSetError(self, XEtherCATError_Config, text);
        return;
    }
    if (inBytes > (uint32_t)setup->m_inputLen) {
        XSnprintf(text, sizeof(text),
                  "从站 %u 的 PDO 长度与配置不符（输入 %u 位，配置 %u 字节）",
                  (unsigned)pc->m_slave, (unsigned)pc->m_txBits,
                  (unsigned)setup->m_inputLen);
        xethercatMasterSetError(self, XEtherCATError_Config, text);
        return;
    }
    /* 条目核对（订正 2：配置声明了条目、且该方向读回恰好 1 个 PDO 时才逐值比较；
     * 读回 0 个 PDO 是「配置有映射、从站没有」的实打实不符，不能当成仅位数放行）。 */
    if (setup->m_rxPdoEntryCount > 0u) {
        if (pc->m_rxCount == 0u) {
            XSnprintf(text, sizeof(text), "从站 %u 的 PDO 映射与配置不符",
                      (unsigned)pc->m_slave);
            xethercatMasterSetError(self, XEtherCATError_Config, text);
            return;
        }
        if (pc->m_rxCount != 1u) {
            skipped = true;
        } else {
            if (pc->m_rxEntryCount != (uint16_t)setup->m_rxPdoEntryCount) {
                XSnprintf(text, sizeof(text), "从站 %u 的 PDO 映射与配置不符",
                          (unsigned)pc->m_slave);
                xethercatMasterSetError(self, XEtherCATError_Config, text);
                return;
            }
            for (i = 0u; i < pc->m_rxEntryCount; ++i) {
                if (pc->m_rxEntries[i] != setup->m_rxPdoEntries[i]) {
                    XSnprintf(text, sizeof(text), "从站 %u 的 PDO 映射与配置不符",
                              (unsigned)pc->m_slave);
                    xethercatMasterSetError(self, XEtherCATError_Config, text);
                    return;
                }
            }
            comparedAny = true;
        }
    }
    if (setup->m_txPdoEntryCount > 0u) {
        if (pc->m_txCount == 0u) {
            XSnprintf(text, sizeof(text), "从站 %u 的 PDO 映射与配置不符",
                      (unsigned)pc->m_slave);
            xethercatMasterSetError(self, XEtherCATError_Config, text);
            return;
        }
        if (pc->m_txCount != 1u) {
            skipped = true;
        } else {
            if (pc->m_txEntryCount != (uint16_t)setup->m_txPdoEntryCount) {
                XSnprintf(text, sizeof(text), "从站 %u 的 PDO 映射与配置不符",
                          (unsigned)pc->m_slave);
                xethercatMasterSetError(self, XEtherCATError_Config, text);
                return;
            }
            for (i = 0u; i < pc->m_txEntryCount; ++i) {
                if (pc->m_txEntries[i] != setup->m_txPdoEntries[i]) {
                    XSnprintf(text, sizeof(text), "从站 %u 的 PDO 映射与配置不符",
                              (unsigned)pc->m_slave);
                    xethercatMasterSetError(self, XEtherCATError_Config, text);
                    return;
                }
            }
            comparedAny = true;
        }
    }
    info->m_rxPdoBits = pc->m_rxBits;
    info->m_txPdoBits = pc->m_txBits;
    info->m_pdoVerified = (uint8_t)((comparedAny && !skipped) ? 1u : 2u);
    pdoInfo->m_rxPdoBits = pc->m_rxBits;
    pdoInfo->m_txPdoBits = pc->m_txBits;
    pdoInfo->m_rxPdoCount = pc->m_rxCount;
    pdoInfo->m_txPdoCount = pc->m_txCount;
    for (i = 0u; i < 4u; ++i) {
        pdoInfo->m_rxPdoIndices[i] = pc->m_rxIndices[i];
        pdoInfo->m_txPdoIndices[i] = pc->m_txIndices[i];
    }
    xethercatMasterNextAfterPreop(self);
}

/**
 * @brief 配置态 SDO 完成：按子步骤解析读回值并推进 PDO 核对序列。
 * @note  失败一律按 XEtherCATError_Config fail-closed（文本带从站下标与对象地址）。
 */
static void xethercatMasterConfigSdoDone(XEtherCATMaster* self, int status)
{
    XEtherCATMasterPdoCheck* pc;
    uint32_t value;

    if (!self) return;
    if (self->m_phase != XETHERCAT_PHASE_PDO_CHECK) return;
    pc = &self->m_pdoCheck;
    if (status != (int)XEtherCATError_None) {
        xethercatMasterPdoSdoFail(self, pc->m_reqIndex, pc->m_reqSub);
        return;
    }
    switch (pc->m_step) {
    case XETHERCAT_PDO_STEP_NSM:
        if (self->m_cfgSdoLen < 1u) {
            xethercatMasterPdoSdoFail(self, pc->m_reqIndex, pc->m_reqSub);
            return;
        }
        pc->m_nsm = self->m_cfgSdoData[0];
        if (pc->m_nsm > 4u) pc->m_nsm = 4u;
        if (pc->m_nsm >= 3u) {
            pc->m_step = XETHERCAT_PDO_STEP_SM2_TYPE;
            xethercatMasterPdoStep(self);
        } else {
            /* SM 个数不足 3（SOEM 同款只读 nSM 范围内的类型）：没有 SM2/SM3，
             * 不读越界子索引（否则合法从站会被 abort 打成配置错误）。 */
            pc->m_sm2Type = 0u;
            pc->m_sm3Type = 0u;
            xethercatMasterPdoBeginDirection(self, 0u);
        }
        return;

    case XETHERCAT_PDO_STEP_SM2_TYPE:
        if (self->m_cfgSdoLen < 1u) {
            xethercatMasterPdoSdoFail(self, pc->m_reqIndex, pc->m_reqSub);
            return;
        }
        /* 从站缺陷规避（SOEM 同款）：SM2 类型为 0 时按输出（3）处理。 */
        pc->m_sm2Type = self->m_cfgSdoData[0];
        if (pc->m_sm2Type == 0u) pc->m_sm2Type = 3u;
        if (pc->m_nsm >= 4u) {
            pc->m_step = XETHERCAT_PDO_STEP_SM3_TYPE;
            xethercatMasterPdoStep(self);
        } else {
            /* 没有 SM3：不读 0x1C00:4（SOEM 同款按 nSM 上界循环）。 */
            pc->m_sm3Type = 0u;
            xethercatMasterPdoBeginDirection(self, 0u);
        }
        return;

    case XETHERCAT_PDO_STEP_SM3_TYPE:
        if (self->m_cfgSdoLen < 1u) {
            xethercatMasterPdoSdoFail(self, pc->m_reqIndex, pc->m_reqSub);
            return;
        }
        /* 从站缺陷规避（SOEM 同款）：SM3 类型为 0 时按输入（4）处理。 */
        pc->m_sm3Type = self->m_cfgSdoData[0];
        if (pc->m_sm3Type == 0u) pc->m_sm3Type = 4u;
        xethercatMasterPdoBeginDirection(self, 0u);
        return;

    case XETHERCAT_PDO_STEP_ASSIGN_COUNT:
        if (self->m_cfgSdoLen < 1u) {
            xethercatMasterPdoSdoFail(self, pc->m_reqIndex, pc->m_reqSub);
            return;
        }
        if (self->m_cfgSdoData[0] > XETHERCAT_PDO_ASSIGN_MAX) {
            xethercatMasterPdoCountFail(self, (uint16_t)(pc->m_dir == 0u
                        ? XETHERCAT_OD_RXPDO_ASSIGN : XETHERCAT_OD_TXPDO_ASSIGN),
                        (uint16_t)self->m_cfgSdoData[0], XETHERCAT_PDO_ASSIGN_MAX);
            return;
        }
        pc->m_assignCount = self->m_cfgSdoData[0];
        if (pc->m_assignCount == 0u) {
            xethercatMasterPdoDirectionDone(self);
            return;
        }
        pc->m_assignPos = 1u;
        pc->m_step = XETHERCAT_PDO_STEP_ASSIGN_INDEX;
        xethercatMasterPdoStep(self);
        return;

    case XETHERCAT_PDO_STEP_ASSIGN_INDEX:
        if (self->m_cfgSdoLen < 2u) {
            xethercatMasterPdoSdoFail(self, pc->m_reqIndex, pc->m_reqSub);
            return;
        }
        value = XEtherCAT_readU16(self->m_cfgSdoData);
        if (value == 0u) {
            /* 0 = 该子索引未分配：跳过（SOEM 同款）。 */
            xethercatMasterPdoNextAssign(self);
            return;
        }
        if (pc->m_dir == 0u) {
            if (pc->m_rxIndexCount < 4u)
                pc->m_rxIndices[pc->m_rxIndexCount++] = (uint16_t)value;
        } else {
            if (pc->m_txIndexCount < 4u)
                pc->m_txIndices[pc->m_txIndexCount++] = (uint16_t)value;
        }
        pc->m_pdoIndex = (uint16_t)value;
        pc->m_step = XETHERCAT_PDO_STEP_MAP_COUNT;
        xethercatMasterPdoStep(self);
        return;

    case XETHERCAT_PDO_STEP_MAP_COUNT:
        if (self->m_cfgSdoLen < 1u) {
            xethercatMasterPdoSdoFail(self, pc->m_reqIndex, pc->m_reqSub);
            return;
        }
        if (self->m_cfgSdoData[0] > XETHERCAT_PDO_ENTRY_MAX) {
            xethercatMasterPdoCountFail(self, pc->m_pdoIndex,
                                        (uint16_t)self->m_cfgSdoData[0],
                                        XETHERCAT_PDO_ENTRY_MAX);
            return;
        }
        pc->m_entryCount = self->m_cfgSdoData[0];
        if (pc->m_entryCount == 0u) {
            xethercatMasterPdoNextAssign(self);
            return;
        }
        pc->m_entryPos = 1u;
        pc->m_step = XETHERCAT_PDO_STEP_MAP_ENTRY;
        xethercatMasterPdoStep(self);
        return;

    case XETHERCAT_PDO_STEP_MAP_ENTRY:
        if (self->m_cfgSdoLen < 4u) {
            xethercatMasterPdoSdoFail(self, pc->m_reqIndex, pc->m_reqSub);
            return;
        }
        value = XEtherCAT_readU32(self->m_cfgSdoData);
        /* 位长取映射值的最低字节（SOEM ecx_readPDOassign 同口径）。 */
        if (pc->m_dir == 0u) {
            pc->m_rxBits = (uint16_t)(pc->m_rxBits + (value & 0xFFu));
            if (pc->m_rxEntryCount < XETHERCAT_PDO_ENTRY_MAX)
                pc->m_rxEntries[pc->m_rxEntryCount++] = value;
        } else {
            pc->m_txBits = (uint16_t)(pc->m_txBits + (value & 0xFFu));
            if (pc->m_txEntryCount < XETHERCAT_PDO_ENTRY_MAX)
                pc->m_txEntries[pc->m_txEntryCount++] = value;
        }
        ++pc->m_entryPos;
        if (pc->m_entryPos > pc->m_entryCount) {
            xethercatMasterPdoNextAssign(self);
            return;
        }
        pc->m_step = XETHERCAT_PDO_STEP_MAP_ENTRY;
        xethercatMasterPdoStep(self);
        return;

    default:
        return;
    }
}

/**
 * @brief 第一轮某台到达 PREOP 后启动 PDO 核对；选中的配置没有邮箱就跳过。
 */
static void xethercatMasterPdoCheckBegin(XEtherCATMaster* self)
{
    const XEtherCATSlaveSetup* setup;
    if (!self) return;
    if (self->m_cfgSlave >= self->m_slaveCount) {
        xethercatMasterNextAfterPreop(self);
        return;
    }
    setup = xethercatMasterSetupOf(self, self->m_cfgSlave);
    if (!setup || setup->m_hasMailbox == 0u) {
        /* 施工单按「选中的配置 m_hasMailbox」跳过核对：XEtherCATSlaveSetup 里
         * 没有单独的 CoE 标志（ESI 的 <Mailbox><CoE/> 只映射到 m_hasMailbox），
         * 有邮箱但没有 CoE 的从站会被发 SDO 并在超时后 fail-closed。 */
        xethercatMasterNextAfterPreop(self);
        return;
    }
    memset(&self->m_pdoCheck, 0, sizeof(self->m_pdoCheck));
    self->m_pdoCheck.m_slave = self->m_cfgSlave;
    self->m_pdoCheck.m_step = XETHERCAT_PDO_STEP_NSM;
    self->m_phase = XETHERCAT_PHASE_PDO_CHECK;
    xethercatMasterPdoStep(self);
}

/* ==================== SII 推进 ==================== */

static void xethercatMasterSiiStep(XEtherCATMaster* self)
{
    uint16_t status;

    if (!self || !self->m_siiActive) return;
    /* 整个 SII 请求共用一个总截止时间（施工单订正 3 / 7）。 */
    if (xethercatMasterNowMs() > self->m_siiDeadlineMs) {
        xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
        return;
    }

    switch (self->m_siiPhase) {
    case XETHERCAT_SII_STATUS:
        if (!xethercatMasterSiiSendStatus(self)) {
            xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
            return;
        }
        self->m_siiPhase = XETHERCAT_SII_STATUS_CHECK;
        return;

    case XETHERCAT_SII_STATUS_CHECK:
        if (self->m_txLen < 2u) {
            xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
            return;
        }
        status = XEtherCAT_readU16(self->m_cfgData);
        if ((status & XETHERCAT_EEPROM_BUSY) != 0u) {
            /* 忙：隔一小段时间再读状态。 */
            self->m_siiPhase = XETHERCAT_SII_STATUS;
            xethercatMasterScheduleDelay(self, XETHERCAT_SII_POLL_MS);
            return;
        }
        if ((status & XETHERCAT_EEPROM_ERR_MASK) != 0u) {
            /* 错误位：写 NOP 清除后重新读状态。 */
            if (!xethercatMasterSiiSendNop(self)) {
                xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
                return;
            }
            self->m_siiPhase = XETHERCAT_SII_STATUS;
            return;
        }
        self->m_siiPhase = XETHERCAT_SII_CMD;
        xethercatMasterSiiStep(self);
        return;

    case XETHERCAT_SII_CMD:
        if (!xethercatMasterSiiSendCommand(self)) {
            xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
            return;
        }
        self->m_siiPhase = XETHERCAT_SII_CMD_WAIT;
        return;

    case XETHERCAT_SII_CMD_WAIT:
        /* 读命令已发：等到不忙并检查 NACK。 */
        if (!xethercatMasterSiiSendStatus(self)) {
            xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
            return;
        }
        self->m_siiPhase = XETHERCAT_SII_CMD_CHECK;
        return;

    case XETHERCAT_SII_CMD_CHECK:
        if (self->m_txLen < 2u) {
            xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
            return;
        }
        status = XEtherCAT_readU16(self->m_cfgData);
        if ((status & XETHERCAT_EEPROM_BUSY) != 0u) {
            self->m_siiPhase = XETHERCAT_SII_CMD_WAIT;
            xethercatMasterScheduleDelay(self, XETHERCAT_SII_POLL_MS);
            return;
        }
        if ((status & XETHERCAT_EEPROM_NACK) != 0u) {
            /* NACK：整个读命令重来（含再次读状态）；最多 3 次尝试。 */
            ++self->m_siiRetries;
            if (self->m_siiRetries >= XETHERCAT_SII_RETRY_MAX) {
                xethercatMasterSiiFinish(self, XEtherCATError_Eeprom);
                return;
            }
            self->m_siiPhase = XETHERCAT_SII_CMD;
            xethercatMasterScheduleDelay(self, XETHERCAT_SII_RETRY_DELAY_MS);
            return;
        }
        if ((status & XETHERCAT_EEPROM_ERR_MASK) != 0u) {
            /* 非 NACK 错误位：清错误后重新读状态。 */
            if (!xethercatMasterSiiSendNop(self)) {
                xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
                return;
            }
            self->m_siiPhase = XETHERCAT_SII_CMD_WAIT;
            return;
        }
        self->m_siiRetries = 0u; /* 本条读命令已成功，重试预算按命令重置 */
        self->m_siiReadWords = ((status & XETHERCAT_EEPROM_R64) != 0u) ? 4u : 2u;
        if (!xethercatMasterSiiSendData(self)) {
            xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
            return;
        }
        self->m_siiPhase = XETHERCAT_SII_DATA_CHECK;
        return;

    case XETHERCAT_SII_DATA_CHECK: {
        uint16_t readWords = self->m_siiReadWords;
        uint16_t got = 0u;
        if (readWords == 0u || self->m_txLen < (uint16_t)(readWords * 2u)) {
            xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
            return;
        }
        while (got < readWords && self->m_siiWordsDone < self->m_siiWordCount) {
            self->m_lastSii.m_words[self->m_siiWordsDone] =
                XEtherCAT_readU16(self->m_cfgData + (uint32_t)got * 2u);
            ++self->m_siiWordsDone;
            ++got;
        }
        if (self->m_siiWordsDone >= self->m_siiWordCount) {
            xethercatMasterSiiFinish(self, XEtherCATError_None);
            return;
        }
        self->m_siiWordAddress = (uint16_t)(self->m_siiWordAddress + readWords);
        self->m_siiPhase = XETHERCAT_SII_STATUS;
        xethercatMasterSiiStep(self);
        return;
    }

    default:
        xethercatMasterSiiFinish(self, XEtherCATError_Timeout);
        return;
    }
}

/* ==================== 信号 ==================== */

void* XEtherCATMaster_stateChanged_signal(XEtherCATMaster* self)
{
    XEmitSignal(self, XEtherCATMaster_stateChanged_signal, NULL, NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XEtherCATMaster_cycleCompleted_signal(XEtherCATMaster* self)
{
    XEmitSignal(self, XEtherCATMaster_cycleCompleted_signal, NULL, NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XEtherCATMaster_sdoCompleted_signal(XEtherCATMaster* self)
{
    XEmitSignal(self, XEtherCATMaster_sdoCompleted_signal, NULL, NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XEtherCATMaster_siiCompleted_signal(XEtherCATMaster* self)
{
    XEmitSignal(self, XEtherCATMaster_siiCompleted_signal, NULL, NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XEtherCATMaster_emcyReceived_signal(XEtherCATMaster* self)
{
    XEmitSignal(self, XEtherCATMaster_emcyReceived_signal, NULL, NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XEtherCATMaster_regCompleted_signal(XEtherCATMaster* self)
{
    XEmitSignal(self, XEtherCATMaster_regCompleted_signal, NULL, NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XEtherCATMaster_slaveStateChanged_signal(XEtherCATMaster* self)
{
    XEmitSignal(self, XEtherCATMaster_slaveStateChanged_signal, NULL, NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XEtherCATMaster_errorOccurred_signal(XEtherCATMaster* self)
{
    XEmitSignal(self, XEtherCATMaster_errorOccurred_signal, NULL, NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_MASTER_ON */
