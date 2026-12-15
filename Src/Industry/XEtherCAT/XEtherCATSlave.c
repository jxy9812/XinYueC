/**
 * @file       XEtherCATSlave.c
 * @brief      EtherCAT 从站协议栈核心实现（AL 轮询 + 邮箱/CoE 路径 + 过程数据
 *             映射/看门狗 + DC 时间源/SYNC + SII 镜像 + EMCY 发送 + 身份）。
 * @details    AL 控制事件的选择：软件 ESC 的 0x0120 写入只在寄存器值变化时被
 *             run 观察到（run 读 0x0120 并与上次处理值比较）。这满足主站
 *             的状态机（每次请求/确认都写不同的控制值：0x02/0x04/0x08/0x12
 *             …），且不需要把协议层指针塞进软件 ESC 后端（保持“ESC 后端只
 *             认识寄存器/DPRAM”的分层）。S13 的 XObject 包装
 *             （XEtherCATSlaveObject）同样按本入口推进。
 *
 *             过程数据路径：软件 ESC 只认识 DPRAM（每次 LRW/LWR 命中输出
 *             FMMU 就把 m_outputEvents +1）；协议层 run 比对计数，把 SM2
 *             字节按演示映射（0x7000:01/:02）写进 OD 变量、刷新快照、重置
 *             SM 看门狗计时并调应用输出回调。看门狗超时落输出安全值并置
 *             AL 错误 0x001B；重发 LRW（新一轮输出事件）即清错误。
 */
#include "XEtherCATSlave.h"
#include "XEtherCATSlaveDc.h"

#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON

#include <string.h>

/* SII 固定区身份字地址：字 0x08 = Vendor 低 16 位，0x08..0x0F 连续 8 字。 */
#define XETHERCAT_SLAVE_SII_IDENTITY_WORD 0x08u

/** @brief 邮箱 EMCY 帧的固定负载（服务 2 + 错误码 2 + 寄存器 1）。 */
#define XETHERCAT_SLAVE_EMCY_FIXED_PAYLOAD 5u

/* ==================== SM 窗口 ==================== */

/**
 * @brief 读一个激活 SM 的 DPRAM 窗口（邮箱口径：长度至少放得下邮箱头）。
 * @return 激活位/长度/范围都有效 true（start/len 输出）。
 */
static bool xethercatSlaveSmWindow(XEtherCATSlave* slave, uint16_t smBase, uint16_t* start,
                                   uint16_t* len)
{
    uint8_t block[8];
    uint16_t s;
    uint16_t l;

    if (!slave || !start || !len) return false;
    memset(block, 0, sizeof(block));
    if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc, smBase, block, 8u)) return false;
    if ((block[6] & 0x01u) == 0u) return false; /* SM 激活位 bit0 */
    s = XEtherCAT_readU16(block + 0u);
    l = XEtherCAT_readU16(block + 2u);
    if (s < 0x1000u || l < XETHERCAT_MBX_HEADER_LEN) return false;
    if ((uint32_t)(s - 0x1000u) + (uint32_t)l > (uint32_t)XETHERCAT_SLAVE_DPRAM_BYTES)
        return false;
    *start = s;
    *len = l;
    return true;
}

/**
 * @brief 读一个激活 SM 的过程数据窗口（不要求邮箱头长度，SM2/SM3 用）。
 * @return 激活位/长度/范围都有效 true（start/len 输出）。
 */
static bool xethercatSlavePdWindow(XEtherCATSlave* slave, uint16_t smBase, uint16_t* start,
                                   uint16_t* len)
{
    uint8_t block[8];
    uint16_t s;
    uint16_t l;

    if (!slave || !start || !len) return false;
    memset(block, 0, sizeof(block));
    if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc, smBase, block, 8u)) return false;
    if ((block[6] & 0x01u) == 0u) return false; /* SM 激活位 bit0 */
    s = XEtherCAT_readU16(block + 0u);
    l = XEtherCAT_readU16(block + 2u);
    if (s < 0x1000u || l == 0u) return false;
    if ((uint32_t)(s - 0x1000u) + (uint32_t)l > (uint32_t)XETHERCAT_SLAVE_DPRAM_BYTES)
        return false;
    *start = s;
    *len = l;
    return true;
}

/** @brief 清 SM0 邮箱 pending 与状态 bit3（清请求/丢弃请求共用）。 */
static void xethercatSlaveMailboxClearPending(XEtherCATSlave* slave)
{
    if (!slave) return;
    if (slave->m_usesSoftEsc != 0u) {
        XEtherCATSlaveSoftwareEsc_clearMailboxPending(&slave->m_softEsc);
    } else {
        uint8_t status = 0u;
        if (XEtherCATSlaveEsc_read8(&slave->m_esc, (uint16_t)XEtherCATReg_Sm0Status,
                                    &status)) {
            status = (uint8_t)(status & (uint8_t)~XETHERCAT_SM_STATUS_MAILBOX_FULL);
            (void)XEtherCATSlaveEsc_write8(&slave->m_esc, (uint16_t)XEtherCATReg_Sm0Status,
                                           status);
        }
    }
    slave->m_mailboxPending = 0u;
}

/** @brief 置 SM1 邮箱“满”位（bit3）。 */
static void xethercatSlaveMailboxSetFull(XEtherCATSlave* slave)
{
    if (!slave) return;
    if (slave->m_usesSoftEsc != 0u) {
        XEtherCATSlaveSoftwareEsc_setMailboxInFull(&slave->m_softEsc, true);
    } else {
        uint8_t status = 0u;
        if (XEtherCATSlaveEsc_read8(&slave->m_esc, (uint16_t)XEtherCATReg_Sm1Status,
                                    &status)) {
            status = (uint8_t)(status | XETHERCAT_SM_STATUS_MAILBOX_FULL);
            (void)XEtherCATSlaveEsc_write8(&slave->m_esc, (uint16_t)XEtherCATReg_Sm1Status,
                                           status);
        }
    }
}

/* ==================== 时间源 / DC ==================== */

/* SYNC 脉冲回调（run 里用）在公开接口段定义，先声明。 */
uint32_t XEtherCATSlave_sync1Count(const XEtherCATSlave* slave);

/** @brief 读 64 位小端（DC 起始时间用）。 */
static uint64_t xethercatSlaveReadU64(const uint8_t* p)
{
    return (uint64_t)XEtherCAT_readU32(p) | ((uint64_t)XEtherCAT_readU32(p + 4u) << 32);
}

/**
 * @brief 当前时间（纳秒）：注入时间源优先，缺省用软件 ESC 内部计数。
 * @note  外部后端且没有注入时间源时返回 0（看门狗/SYNC 不推进，见头文件）。
 */
static uint64_t xethercatSlaveNowNs(const XEtherCATSlave* slave)
{
    if (!slave) return 0u;
    if (slave->m_timeFn != NULL) return slave->m_timeFn(slave->m_timeCtx);
    if (slave->m_usesSoftEsc != 0u)
        return XEtherCATSlaveSoftwareEsc_localTimeNs(&slave->m_softEsc);
    return 0u;
}

/** @brief SYNC0 惰性脉冲计数：激活位 + 周期非 0 + 时间过起始才计数。 */
static uint32_t xethercatSlaveSyncCount(const XEtherCATSlave* slave, uint8_t actBit,
                                        uint16_t cycleReg, uint16_t startReg)
{
    uint8_t act = 0u;
    uint32_t cycle = 0u;
    uint8_t startBuf[8];
    uint64_t start;
    uint64_t now;

    if (!slave) return 0u;
    memset(startBuf, 0, sizeof(startBuf));
    if (!XEtherCATSlaveEsc_read8(&slave->m_esc, (uint16_t)XEtherCATReg_DcSyncActivate,
                                 &act))
        return 0u;
    if ((act & actBit) == 0u) return 0u;
    if (!XEtherCATSlaveEsc_read32(&slave->m_esc, cycleReg, &cycle)) return 0u;
    if (cycle == 0u) return 0u;
    if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc, startReg, startBuf, 8u)) return 0u;
    start = xethercatSlaveReadU64(startBuf);
    now = xethercatSlaveNowNs(slave);
    return XEtherCATSlaveDc_pulseCount(now, start, cycle);
}

/** @brief SYNC 脉冲回调：run 里发现惰性计数前进时通知一次（报当前计数）。 */
static void xethercatSlaveRunSync(XEtherCATSlave* slave)
{
    uint32_t c0;
    uint32_t c1;

    if (!slave) return;
    c0 = xethercatSlaveSyncCount(slave, XETHERCAT_DC_ACT_SYNC0,
                                 (uint16_t)XEtherCATReg_DcSync0Cycle,
                                 (uint16_t)XEtherCATReg_DcSync0StartTime);
    /* SYNC1 周期为 0 时跟随 SYNC0 周期（真机口径，与虚拟从站同款）。 */
    c1 = XEtherCATSlave_sync1Count(slave);
    if (c1 != slave->m_sync1Seen) {
        if (slave->m_syncHook != NULL && c1 > slave->m_sync1Seen)
            slave->m_syncHook(slave->m_syncCtx, 1u, c1);
        slave->m_sync1Seen = c1;
    }
    if (c0 != slave->m_sync0Seen) {
        if (slave->m_syncHook != NULL && c0 > slave->m_sync0Seen)
            slave->m_syncHook(slave->m_syncCtx, 0u, c0);
        slave->m_sync0Seen = c0;
    }
}

uint32_t XEtherCATSlave_sync0Count(const XEtherCATSlave* slave)
{
    return xethercatSlaveSyncCount(slave, XETHERCAT_DC_ACT_SYNC0,
                                   (uint16_t)XEtherCATReg_DcSync0Cycle,
                                   (uint16_t)XEtherCATReg_DcSync0StartTime);
}

uint32_t XEtherCATSlave_sync1Count(const XEtherCATSlave* slave)
{
    uint8_t act = 0u;
    uint32_t cycle1 = 0u;

    if (!slave) return 0u;
    /* 周期 0 = 跟随 SYNC0 周期：直接用 SYNC0 的寄存器算。 */
    (void)XEtherCATSlaveEsc_read32(&slave->m_esc, (uint16_t)XEtherCATReg_DcSync1Cycle,
                                   &cycle1);
    if (cycle1 == 0u)
        return xethercatSlaveSyncCount(slave, XETHERCAT_DC_ACT_SYNC1,
                                       (uint16_t)XEtherCATReg_DcSync0Cycle,
                                       (uint16_t)XEtherCATReg_DcSync0StartTime);
    return xethercatSlaveSyncCount(slave, XETHERCAT_DC_ACT_SYNC1,
                                   (uint16_t)XEtherCATReg_DcSync1Cycle,
                                   (uint16_t)XEtherCATReg_DcSync0StartTime);
}

/* ==================== 过程数据（SM2 映射 / 快照 / 看门狗） ==================== */

/**
 * @brief 运行期把 AL 状态打上错误位 + 状态码并落盘（不切状态、不发回调）。
 * @note  SM 看门狗超时用（0x001B）。落盘与 AL 状态机同款：内置软件 ESC 走
 *        setAlStatus，外部后端走寄存器写（AL 模块不认识运行期事件源）。
 */
static void xethercatSlaveAlRaiseCode(XEtherCATSlave* slave, uint16_t code)
{
    if (!slave) return;
    slave->m_al.m_status = (uint16_t)((uint16_t)slave->m_al.m_status |
                                      XETHERCAT_AL_ERROR_BIT);
    slave->m_al.m_statusCode = code;
    if (slave->m_usesSoftEsc != 0u) {
        XEtherCATSlaveSoftwareEsc_setAlStatus(&slave->m_softEsc, slave->m_al.m_status,
                                              slave->m_al.m_statusCode);
    } else {
        (void)XEtherCATSlaveEsc_write16(&slave->m_esc, (uint16_t)XEtherCATReg_AlStatus,
                                        slave->m_al.m_status);
        (void)XEtherCATSlaveEsc_write16(&slave->m_esc, (uint16_t)XEtherCATReg_AlStatusCode,
                                        slave->m_al.m_statusCode);
    }
}

/**
 * @brief 运行期清 AL 错误（仅当前状态码等于 code 时清并落盘）。
 * @note  SM 看门狗超时后主站重新发输出过程数据（LRW 写 SM2）即清 0x001B，
 *        不需要额外的 AL 控制确认就能恢复输出。
 */
static void xethercatSlaveAlClearCode(XEtherCATSlave* slave, uint16_t code)
{
    if (!slave || slave->m_al.m_statusCode != code) return;
    slave->m_al.m_status = (uint16_t)((uint16_t)slave->m_al.m_status &
                                      XETHERCAT_AL_STATE_MASK);
    slave->m_al.m_statusCode = XETHERCAT_SLAVE_ALERR_NONE;
    if (slave->m_usesSoftEsc != 0u) {
        XEtherCATSlaveSoftwareEsc_setAlStatus(&slave->m_softEsc, slave->m_al.m_status,
                                              slave->m_al.m_statusCode);
    } else {
        (void)XEtherCATSlaveEsc_write16(&slave->m_esc, (uint16_t)XEtherCATReg_AlStatus,
                                        slave->m_al.m_status);
        (void)XEtherCATSlaveEsc_write16(&slave->m_esc, (uint16_t)XEtherCATReg_AlStatusCode,
                                        slave->m_al.m_statusCode);
    }
}

/**
 * @brief 把输出过程数据的一个字节映射进 OD 变量（演示映射：0x7000:01/:02）。
 * @note  条目不存在/不是 8 位变量宿主时跳过该字节（外部字典不按演示布局
 *        映射不算错误——SM2 缓冲与输出回调仍然可用）。
 */
static void xethercatSlaveMapOutputByte(XEtherCATSlave* slave, uint32_t byteIndex,
                                        uint8_t value)
{
    const XEtherCATSlaveOdEntry* entry = NULL;

    if (!slave || !slave->m_od || byteIndex >= 2u) return;
    if (!XEtherCATSlaveOd_find(slave->m_od, XETHERCAT_SLAVE_PD_OUTPUT_INDEX,
                               (uint8_t)(byteIndex + 1u), &entry))
        return;
    if (entry == NULL || entry->m_data == NULL || entry->m_bitLen != 8u) return;
    ((uint8_t*)entry->m_data)[0] = value;
}

/** @brief 把输入过程数据的字节 0 映射进 OD 0x6000:01（其余字节是 PDO 填充）。 */
static void xethercatSlaveMapInputByte(XEtherCATSlave* slave, uint8_t value)
{
    const XEtherCATSlaveOdEntry* entry = NULL;

    if (!slave || !slave->m_od) return;
    if (!XEtherCATSlaveOd_find(slave->m_od, XETHERCAT_SLAVE_PD_INPUT_INDEX, 1u, &entry))
        return;
    if (entry == NULL || entry->m_data == NULL || entry->m_bitLen != 8u) return;
    ((uint8_t*)entry->m_data)[0] = value;
}

/**
 * @brief 输出过程数据落安全值：OD 输出变量与 SM2 缓冲清零（真机 SM 看门狗
 *        超时口径），随后由调用方刷新快照并通知应用。
 */
static void xethercatSlaveSafeOutputs(XEtherCATSlave* slave)
{
    uint16_t start = 0u;
    uint16_t len = 0u;
    uint8_t zero[32];
    uint32_t done;
    uint32_t chunk;
    uint32_t i;

    if (!slave) return;
    for (i = 0u; i < 2u; ++i) {
        const XEtherCATSlaveOdEntry* entry = NULL;
        if (XEtherCATSlaveOd_find(slave->m_od, XETHERCAT_SLAVE_PD_OUTPUT_INDEX,
                                  (uint8_t)(i + 1u), &entry) &&
            entry != NULL && entry->m_data != NULL && entry->m_bitLen == 8u)
            ((uint8_t*)entry->m_data)[0] = 0u;
    }
    if (!xethercatSlavePdWindow(slave, (uint16_t)XEtherCATReg_Sm2, &start, &len)) return;
    memset(zero, 0, sizeof(zero));
    for (done = 0u; done < (uint32_t)len; done += chunk) {
        chunk = (uint32_t)len - done;
        if (chunk > (uint32_t)sizeof(zero)) chunk = (uint32_t)sizeof(zero);
        if (!XEtherCATSlaveEsc_writeBlock(&slave->m_esc,
                                          (uint16_t)((uint32_t)start + done),
                                          zero, chunk))
            break;
    }
}

/**
 * @brief 处理一次新的输出过程数据事件（LRW/LWR 命中输出 FMMU 之后）：
 *        OD 映射 → 快照 → 看门狗重置/清错 → 应用输出回调。
 */
static void xethercatSlaveRunOutputs(XEtherCATSlave* slave)
{
    uint64_t events;
    uint16_t start = 0u;
    uint16_t len = 0u;
    uint16_t n;
    uint32_t k;
    uint8_t buf[XETHERCAT_SLAVE_PD_SNAPSHOT];

    if (!slave || slave->m_usesSoftEsc == 0u) return;
    events = XEtherCATSlaveSoftwareEsc_outputEvents(&slave->m_softEsc);
    if (events == slave->m_outputEventSeen) return;
    slave->m_outputEventSeen = events;
    if (!xethercatSlavePdWindow(slave, (uint16_t)XEtherCATReg_Sm2, &start, &len)) return;

    memset(buf, 0, sizeof(buf));
    n = len < (uint16_t)XETHERCAT_SLAVE_PD_SNAPSHOT
            ? len : (uint16_t)XETHERCAT_SLAVE_PD_SNAPSHOT;
    if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc, start, buf, n)) return;
    for (k = 0u; k < (uint32_t)n; ++k)
        xethercatSlaveMapOutputByte(slave, k, buf[k]);

    slave->m_processDataLen = n;
    memcpy(slave->m_processDataSnapshot, buf, (size_t)n);

    /* LRW 写 SM2 = 看门狗计数器重置（真机 SM 访问重置口径）；看门狗超时
     * 在挂时，重新收到输出过程数据即清错误（0x001B）。 */
    slave->m_wdStampNs = xethercatSlaveNowNs(slave);
    if (slave->m_wdTimedOut != 0u) {
        slave->m_wdTimedOut = 0u;
        xethercatSlaveAlClearCode(slave, XETHERCAT_SLAVE_ALERR_WATCHDOG);
    }
    if (slave->m_outputHook != NULL) slave->m_outputHook(slave->m_outputCtx, buf, n);
}

/**
 * @brief SM 看门狗检查：SM2 控制字节 bit6 且 0x0420 非 0 才受控。
 * @details 0x0420 的单位是 100 µs 拍（主站写「毫秒 × 10」，见主站 S8）；
 *          超时置 AL 错误 0x001B（状态位 + 状态码）并落输出安全值；OP 态
 *          同时降级到 SAFEOP|ERR（ETG/SOES 口径）。首帧输出过程数据之前
 *          不计时（真机在 SM 访问时重置）。
 */
static void xethercatSlaveRunWatchdog(XEtherCATSlave* slave)
{
    uint8_t ctrl = 0u;
    uint16_t ticks = 0u;
    uint64_t now;
    uint64_t elapsed;
    uint64_t timeoutNs;
    uint16_t n;

    if (!slave) return;
    if (slave->m_outputEventSeen == 0u) return; /* 还没见过输出过程数据 */
    if (!XEtherCATSlaveEsc_read8(&slave->m_esc,
                                 (uint16_t)((uint32_t)XEtherCATReg_Sm2 + 4u), &ctrl))
        return;
    if ((ctrl & XETHERCAT_SM_CONTROL_WD_TRIGGER) == 0u) return;
    if (!XEtherCATSlaveEsc_read16(&slave->m_esc, XETHERCAT_SLAVE_REG_WD_SM, &ticks))
        return;
    if (ticks == 0u) return;
    if (slave->m_wdTimedOut != 0u) return; /* 已超时：等主站重发输出清错 */

    now = xethercatSlaveNowNs(slave);
    elapsed = (now >= slave->m_wdStampNs) ? (now - slave->m_wdStampNs) : 0u;
    timeoutNs = (uint64_t)ticks * XETHERCAT_SLAVE_WD_TICK_NS;
    if (elapsed < timeoutNs) return;

    slave->m_wdTimedOut = 1u;
    xethercatSlaveSafeOutputs(slave);
    memset(slave->m_processDataSnapshot, 0, sizeof(slave->m_processDataSnapshot));
    /* OP 下看门狗超时降级到 SAFEOP|ERR（ETG/SOES 口径：SM 看门狗过期把 OP
     * 拉回 SAFEOP，输出已落安全值；S13 闭环抓出——原实现只打错误位留在 OP，
     * 主站的周期状态轮转看不到降级）。非 OP 态（SAFEOP 预发期）状态不变。 */
    if (slave->m_al.m_state == XEtherCATState_Op) {
        XEtherCATState from = slave->m_al.m_state;
        slave->m_al.m_state = XEtherCATState_SafeOp;
        /* m_status 是寄存器镜像（RaiseCode 按 OR 错误位落盘），必须随状态
         * 一起改，否则落盘的还是 OP|ERR（S13 闭环抓出）。 */
        slave->m_al.m_status = (uint16_t)((uint16_t)XEtherCATState_SafeOp |
                                          XETHERCAT_AL_ERROR_BIT);
        ++slave->m_al.m_transitions;
        if (slave->m_al.m_hook != NULL && from != XEtherCATState_SafeOp)
            slave->m_al.m_hook(slave->m_al.m_hookCtx, from, XEtherCATState_SafeOp);
    }
    xethercatSlaveAlRaiseCode(slave, XETHERCAT_SLAVE_ALERR_WATCHDOG);
    /* 安全值也通知应用（回调带全零数据），应用据此感知输出已进安全态。 */
    n = slave->m_processDataLen;
    if (slave->m_outputHook != NULL && n > 0u) {
        uint8_t zero[XETHERCAT_SLAVE_PD_SNAPSHOT];
        memset(zero, 0, sizeof(zero));
        slave->m_outputHook(slave->m_outputCtx, zero, n);
    }
}

/* ==================== 邮箱路径 ==================== */

/**
 * @brief 处理一条 SM0 邮箱请求（读请求 → CoE → 写 SM1 → 置满位）。
 * @note  请求/应答缓冲固定为 XETHERCAT_MAX_MAILBOX（128）字节；SM 窗口必须
 *        放得下邮箱头，应答必须放得下 SM1 窗口（CoE 服务器按容量分片）。
 */
static void xethercatSlaveRunMailbox(XEtherCATSlave* slave)
{
    uint8_t request[XETHERCAT_MAX_MAILBOX];
    uint8_t response[XETHERCAT_MAX_MAILBOX];
    uint16_t sm0Start = 0u, sm0Len = 0u, sm1Start = 0u, sm1Len = 0u;
    uint16_t payloadLen;
    uint32_t responseLen = 0u;

    if (!slave) return;

    /* INIT 状态邮箱还没跑起来：到达的请求直接丢弃（清 pending 与 SM0 满位）。 */
    if (slave->m_al.m_state == XEtherCATState_Init) {
        xethercatSlaveMailboxClearPending(slave);
        return;
    }
    if (!xethercatSlaveSmWindow(slave, (uint16_t)XEtherCATReg_Sm0, &sm0Start, &sm0Len) ||
        !xethercatSlaveSmWindow(slave, (uint16_t)XEtherCATReg_Sm1, &sm1Start, &sm1Len)) {
        xethercatSlaveMailboxClearPending(slave);
        ++slave->m_mailboxFailures;
        return;
    }
    /* 请求/应答缓冲固定为 XETHERCAT_MAX_MAILBOX（128）：SM 窗口配得比它大时
     * 按 128 夹取（主站侧同口径，XEtherCATMaster 也把邮箱容量夹到 128）。
     * 不夹取的话 CoE 服务器会按 SM1 实际长度写越界应答缓冲。 */
    if (sm0Len > XETHERCAT_MAX_MAILBOX) sm0Len = XETHERCAT_MAX_MAILBOX;
    if (sm1Len > XETHERCAT_MAX_MAILBOX) sm1Len = XETHERCAT_MAX_MAILBOX;

    /* SM1 还满着（上一帧——比如 EMCY——主站还没读走）：真实 ESC 的 PDI
     * 写不进满邮箱，这里同样扣住请求不消费（留在 pending），否则应答会把
     * SM1 里没被读走的帧（EMCY）覆掉。主站邮箱事务的轮询会读走 SM1，
     * 下一拍 run 再处理这个请求。 */
    {
        uint8_t sm1Status = 0u;
        if (XEtherCATSlaveEsc_read8(&slave->m_esc, (uint16_t)XEtherCATReg_Sm1Status,
                                    &sm1Status) &&
            (sm1Status & XETHERCAT_SM_STATUS_MAILBOX_FULL) != 0u)
            return;
    }

    memset(request, 0, sizeof(request));
    if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc, sm0Start, request,
                                     XETHERCAT_MBX_HEADER_LEN)) {
        xethercatSlaveMailboxClearPending(slave);
        ++slave->m_mailboxFailures;
        return;
    }
    payloadLen = XEtherCAT_readU16(request + 0u);
    if (payloadLen < 2u ||
        payloadLen > (uint16_t)(sm0Len - XETHERCAT_MBX_HEADER_LEN) ||
        (uint32_t)XETHERCAT_MBX_HEADER_LEN + payloadLen > (uint32_t)sizeof(request)) {
        xethercatSlaveMailboxClearPending(slave);
        ++slave->m_mailboxFailures;
        return;
    }
    if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc, sm0Start, request,
                                     (uint32_t)XETHERCAT_MBX_HEADER_LEN + payloadLen)) {
        xethercatSlaveMailboxClearPending(slave);
        ++slave->m_mailboxFailures;
        return;
    }
    /* 请求已取走：清 SM0 满位/pending（主站看到邮箱空位才能发下一帧）。 */
    xethercatSlaveMailboxClearPending(slave);
    ++slave->m_mailboxRequests;

    memset(response, 0, sizeof(response));
    if (!XEtherCATSlaveCoe_handleMailbox(slave, request,
                                         (uint32_t)XETHERCAT_MBX_HEADER_LEN + payloadLen,
                                         response, sm1Len, &responseLen) ||
        responseLen < XETHERCAT_MBX_HEADER_LEN) {
        return; /* 主站中止帧等无应答场景 */
    }
    if (responseLen > (uint32_t)sm1Len ||
        !XEtherCATSlaveEsc_writeBlock(&slave->m_esc, sm1Start, response, responseLen)) {
        ++slave->m_mailboxFailures;
        return;
    }
    xethercatSlaveMailboxSetFull(slave);
    slave->m_mailboxLength = (uint16_t)(responseLen - XETHERCAT_MBX_HEADER_LEN);
}

/* ==================== EMCY 发送 ==================== */

/**
 * @brief SM1 邮箱空闲时把队头 EMCY 打包成 CoE 服务 0x01 的邮箱帧写进 SM1。
 * @note  INIT 状态（邮箱没起来）与 SM1 满（主站还没读走上一帧）时扣住不发；
 *        SM1 窗口放不下整帧时同样扣住（fail-closed，不发送半帧）。
 */
static void xethercatSlaveRunEmcy(XEtherCATSlave* slave)
{
    XEtherCATSlaveEmcyMsg msg;
    uint8_t frame[XETHERCAT_MBX_HEADER_LEN + XETHERCAT_SLAVE_EMCY_FIXED_PAYLOAD +
                  XETHERCAT_SLAVE_EMCY_DATA_MAX];
    uint16_t sm1Start = 0u;
    uint16_t sm1Len = 0u;
    uint16_t payloadLen;
    uint8_t status = 0u;

    if (!slave) return;
    if (XEtherCATSlaveEmcy_empty(&slave->m_emcy)) return;
    if (slave->m_al.m_state == XEtherCATState_Init) return; /* 邮箱没跑起来 */
    if (!xethercatSlaveSmWindow(slave, (uint16_t)XEtherCATReg_Sm1, &sm1Start, &sm1Len))
        return;
    /* SM1 放不下最长的 EMCY 帧（11 + 8）：扣住不发（配置问题不是丢弃理由）。 */
    if ((uint32_t)sm1Len <
        (uint32_t)XETHERCAT_MBX_HEADER_LEN + XETHERCAT_SLAVE_EMCY_FIXED_PAYLOAD +
            XETHERCAT_SLAVE_EMCY_DATA_MAX)
        return;
    if (!XEtherCATSlaveEsc_read8(&slave->m_esc, (uint16_t)XEtherCATReg_Sm1Status,
                                 &status))
        return;
    if ((status & XETHERCAT_SM_STATUS_MAILBOX_FULL) != 0u) return; /* 主站还没读走 */

    memset(&msg, 0, sizeof(msg));
    if (!XEtherCATSlaveEmcy_pop(&slave->m_emcy, &msg)) return;
    payloadLen = (uint16_t)(XETHERCAT_SLAVE_EMCY_FIXED_PAYLOAD + msg.m_len);
    memset(frame, 0, sizeof(frame));
    XEtherCAT_writeU16(frame + 0u, payloadLen);
    XEtherCAT_writeU16(frame + 2u, 0u);
    frame[4] = 0u;
    frame[5] = (uint8_t)(XETHERCAT_MBXT_COE |
                         (uint8_t)((uint8_t)(XEtherCATSlaveEmcy_nextCounter(
                                       &slave->m_emcy)
                                       << XETHERCAT_MBX_TYPE_COUNTER_SHIFT) &
                                   0xF0u));
    XEtherCAT_writeU16(frame + 6u,
                       (uint16_t)((uint16_t)XEtherCATCoeService_Emergency << 12));
    XEtherCAT_writeU16(frame + 8u, msg.m_code);
    frame[10] = msg.m_reg;
    if (msg.m_len > 0u)
        memcpy(frame + 11u, msg.m_data, (size_t)msg.m_len);
    if (!XEtherCATSlaveEsc_writeBlock(&slave->m_esc, sm1Start, frame,
                                      (uint32_t)XETHERCAT_MBX_HEADER_LEN + payloadLen))
        return;
    xethercatSlaveMailboxSetFull(slave);
    slave->m_mailboxLength = payloadLen; /* 与 CoE 应答路径同款记录（不含邮箱头） */
    ++slave->m_emcy.m_sent;
}

/* ==================== 身份 / SII 镜像 ==================== */

/**
 * @brief 用 ZS-DIO 演示布局生成内置软件 ESC 的缺省 SII 镜像。
 * @details 身份来自 OD 0x1018（init 已读进 m_identity）；邮箱/PDO 声明是
 *          ZS-DIO 的固定布局（SM0 0x1000/128、SM1 0x1080/128、CoE、
 *          0x1A00×2 / 0x1600×2），型号字符串是缺省型号。主站的启动期
 *          SII 身份/邮箱读取与运行期 SII 引擎（0x0502/0x0508）读到的
 *          就是这份镜像。
 */
static void xethercatSlaveBuildDefaultSii(XEtherCATSlave* slave)
{
    XEtherCATSlaveSiiConfig cfg;

    if (!slave || slave->m_usesSoftEsc == 0u) return;
    memset(&cfg, 0, sizeof(cfg));
    memcpy(cfg.m_identity, slave->m_identity, sizeof(cfg.m_identity));
    cfg.m_mbxOutStart = XETHERCAT_SLAVE_DEMO_MBX0_ADDR;
    cfg.m_mbxOutLen = XETHERCAT_SLAVE_DEMO_MBX0_LEN;
    cfg.m_mbxInStart = XETHERCAT_SLAVE_DEMO_MBX1_ADDR;
    cfg.m_mbxInLen = XETHERCAT_SLAVE_DEMO_MBX1_LEN;
    cfg.m_mbxProtocol = XETHERCAT_SII_MBX_COE;
    cfg.m_rxPdoIndex = XETHERCAT_OD_RXPDO_ASSIGN_DEFAULT;
    cfg.m_rxPdoEntryCount = 2u;
    cfg.m_txPdoIndex = XETHERCAT_OD_TXPDO_ASSIGN_DEFAULT;
    cfg.m_txPdoEntryCount = 2u;
    cfg.m_model = XETHERCAT_SLAVE_MODEL_DEFAULT;
    /* 生成失败（容量/参数）保持全零镜像：fail-closed，不写半份布局。 */
    (void)XEtherCATSlaveSii_buildImage(&cfg, slave->m_softEsc.m_sii,
                                       (uint32_t)XETHERCAT_SLAVE_SII_WORDS);
}

/**
 * @brief 把身份值写进 OD 0x1018:1..4 的变量宿主。
 * @details 内置缺省字典走 XEtherCATSlaveOd_setIdentity（宿主就是 m_odState 的
 *          身份字段）；外部字典直接按 4 字节小端写条目的 m_data（只读条目也
 *          允许改宿主字节，与“身份由应用在初始化时设置”的语义一致）。
 */
static void xethercatSlaveStoreIdentityOd(XEtherCATSlave* slave)
{
    static const uint8_t kSubs[4] = { 1u, 2u, 3u, 4u };
    uint32_t i;

    if (!slave || !slave->m_od) return;
    if (slave->m_usesSoftEsc != 0u &&
        slave->m_od == &slave->m_softEsc.m_odState.m_od) {
        XEtherCATSlaveOd_setIdentity(&slave->m_softEsc.m_odState, slave->m_identity[0],
                                     slave->m_identity[1], slave->m_identity[2],
                                     slave->m_identity[3]);
        return;
    }
    for (i = 0u; i < 4u; ++i) {
        const XEtherCATSlaveOdEntry* entry = NULL;
        if (XEtherCATSlaveOd_find(slave->m_od, (uint16_t)XETHERCAT_OD_IDENTITY, kSubs[i],
                                  &entry) && entry != NULL && entry->m_data != NULL) {
            uint8_t bytes[4];
            XEtherCAT_writeU32(bytes, slave->m_identity[i]);
            memcpy(entry->m_data, bytes, 4u);
        }
    }
}

/** @brief 从 OD 0x1018:1..4 读回身份四元组（失败项置 0）。 */
static void xethercatSlaveReadIdentityOd(XEtherCATSlave* slave)
{
    uint32_t i;

    if (!slave || !slave->m_od) return;
    for (i = 0u; i < 4u; ++i) {
        uint64_t value = 0u;
        uint32_t bits = 0u;
        uint32_t abortCode = 0u;
        if (XEtherCATSlaveOd_read(slave->m_od, (uint16_t)XETHERCAT_OD_IDENTITY,
                                  (uint8_t)(i + 1u), &value, &bits, &abortCode))
            slave->m_identity[i] = (uint32_t)value;
        else
            slave->m_identity[i] = 0u;
    }
}

/* ==================== 公开接口 ==================== */

bool XEtherCATSlave_init(XEtherCATSlave* slave, const XEtherCATSlaveOd* od,
                         const XEtherCATSlaveEscOps* ops, void* ctx)
{
    if (!slave) return false;
    memset(slave, 0, sizeof(*slave));
    XEtherCATSlaveAl_init(&slave->m_al);
    XEtherCATSlaveCoe_init(&slave->m_coe);
    XEtherCATSlaveEmcy_init(&slave->m_emcy);
    if (slave->m_emcy.m_ready == 0u) return false; /* EMCY 队列分配失败 */

    if (ops == NULL) {
        /* 内置软件 ESC：先建缺省寄存器/DPRAM/字典，再把访问器绑到它上面。 */
        XEtherCATSlaveSoftwareEsc_init(&slave->m_softEsc);
        if (!XEtherCATSlaveSoftwareEsc_bindEsc(&slave->m_softEsc, &slave->m_esc)) {
            XClassDeinit(&slave->m_emcy.m_queue);
            return false;
        }
        slave->m_usesSoftEsc = 1u;
        slave->m_od = od != NULL ? od : &slave->m_softEsc.m_odState.m_od;
    } else {
        if (od == NULL) {
            XClassDeinit(&slave->m_emcy.m_queue);
            return false;
        }
        if (!XEtherCATSlaveEsc_init(&slave->m_esc, ops, ctx)) {
            XClassDeinit(&slave->m_emcy.m_queue);
            return false;
        }
        slave->m_od = od;
    }
    if (!slave->m_od) {
        XClassDeinit(&slave->m_emcy.m_queue);
        return false;
    }

    /* 身份：从 OD 读回（缺省字典 = ZS-DIO 四元组），再生成缺省 SII 镜像。 */
    xethercatSlaveReadIdentityOd(slave);
    xethercatSlaveBuildDefaultSii(slave);
    return true;
}

void XEtherCATSlave_run(XEtherCATSlave* slave)
{
    uint16_t control = 0u;

    if (!slave) return;

    /* 注入时间源：推进软件 ESC 本地 DC 计数（0x0900 锁存与看门狗都看它）。 */
    if (slave->m_usesSoftEsc != 0u && slave->m_timeFn != NULL)
        XEtherCATSlaveSoftwareEsc_setLocalTime(&slave->m_softEsc,
                                               slave->m_timeFn(slave->m_timeCtx));

    /* 内置软件 ESC 的事件位；外部后端轮询 SM0 状态寄存器的“邮箱满”。 */
    if (slave->m_usesSoftEsc != 0u) {
        slave->m_mailboxPending =
            XEtherCATSlaveSoftwareEsc_mailboxPending(&slave->m_softEsc) ? 1u : 0u;
        if (slave->m_softEsc.m_processDataSeen != 0u) slave->m_processDataSeen = 1u;
    } else {
        uint8_t status = 0u;
        if (XEtherCATSlaveEsc_read8(&slave->m_esc, (uint16_t)XEtherCATReg_Sm0Status,
                                    &status))
            slave->m_mailboxPending =
                (status & XETHERCAT_SM_STATUS_MAILBOX_FULL) != 0u ? 1u : 0u;
    }

    /* AL 控制：值变化即一次新的状态请求/错误确认。 */
    if (XEtherCATSlaveEsc_read16(&slave->m_esc, (uint16_t)XEtherCATReg_AlControl, &control)) {
        if (slave->m_alControlValid == 0u || control != slave->m_alControlLast) {
            slave->m_alControlLast = control;
            slave->m_alControlValid = 1u;
            (void)XEtherCATSlaveAl_handleControl(slave, control);
        }
    }

    if (slave->m_mailboxPending != 0u) xethercatSlaveRunMailbox(slave);

    /* 运行面：输出过程数据映射/看门狗重置 → 看门狗超时 → SYNC 脉冲 → EMCY。 */
    xethercatSlaveRunOutputs(slave);
    xethercatSlaveRunWatchdog(slave);
    xethercatSlaveRunSync(slave);
    xethercatSlaveRunEmcy(slave);
}

void XEtherCATSlave_setIdentity(XEtherCATSlave* slave, uint32_t vendorId,
                                uint32_t productCode, uint32_t revisionNo,
                                uint32_t serialNo)
{
    if (!slave) return;
    slave->m_identity[0] = vendorId;
    slave->m_identity[1] = productCode;
    slave->m_identity[2] = revisionNo;
    slave->m_identity[3] = serialNo;
    xethercatSlaveStoreIdentityOd(slave);
    /* 内置镜像只刷身份固定区（类别区与身份无关，不重建）。 */
    (void)XEtherCATSlaveSii_writeIdentity(slave->m_identity, slave->m_softEsc.m_sii,
                                          (uint32_t)XETHERCAT_SLAVE_SII_WORDS);
}

void XEtherCATSlave_setAlHook(XEtherCATSlave* slave, XEtherCATSlaveAlHook hook, void* ctx)
{
    if (!slave) return;
    XEtherCATSlaveAl_setHook(&slave->m_al, hook, ctx);
}

void XEtherCATSlave_setOutputHook(XEtherCATSlave* slave, XEtherCATSlaveOutputHook hook,
                                  void* ctx)
{
    if (!slave) return;
    slave->m_outputHook = hook;
    slave->m_outputCtx = ctx;
}

void XEtherCATSlave_setTimeFn(XEtherCATSlave* slave, XEtherCATSlaveTimeFn fn, void* ctx)
{
    if (!slave) return;
    slave->m_timeFn = fn;
    slave->m_timeCtx = ctx;
}

void XEtherCATSlave_setSyncHook(XEtherCATSlave* slave, XEtherCATSlaveSyncHook hook,
                                void* ctx)
{
    if (!slave) return;
    slave->m_syncHook = hook;
    slave->m_syncCtx = ctx;
}

void XEtherCATSlave_setEmcyHook(XEtherCATSlave* slave, XEtherCATSlaveEmcyHook hook,
                                void* ctx)
{
    if (!slave) return;
    slave->m_emcyHook = hook;
    slave->m_emcyCtx = ctx;
}

bool XEtherCATSlave_setInputs(XEtherCATSlave* slave, const uint8_t* data, uint32_t len)
{
    uint16_t start = 0u;
    uint16_t winLen = 0u;

    if (!slave || !data || len == 0u) return false;
    if (!xethercatSlavePdWindow(slave, (uint16_t)XEtherCATReg_Sm3, &start, &winLen))
        return false;
    if (len > (uint32_t)winLen) return false;
    if (!XEtherCATSlaveEsc_writeBlock(&slave->m_esc, start, data, len)) return false;
    xethercatSlaveMapInputByte(slave, data[0]);
    return true;
}

bool XEtherCATSlave_raiseEmergency(XEtherCATSlave* slave, uint16_t code, uint8_t reg,
                                   const uint8_t* data, uint8_t len)
{
    if (!slave) return false;
    if (!XEtherCATSlaveEmcy_push(&slave->m_emcy, code, reg, data, len)) return false;
    /* 受理回调在 push 成功后调用（队列满丢最旧也算受理——最新告警保住了）。 */
    if (slave->m_emcyHook != NULL)
        slave->m_emcyHook(slave->m_emcyCtx, code, reg, data, len);
    return true;
}

uint32_t XEtherCATSlave_emcyDropped(const XEtherCATSlave* slave)
{
    return slave ? XEtherCATSlaveEmcy_dropped(&slave->m_emcy) : 0u;
}

uint32_t XEtherCATSlave_emcySent(const XEtherCATSlave* slave)
{
    return slave ? XEtherCATSlaveEmcy_sent(&slave->m_emcy) : 0u;
}

uint16_t XEtherCATSlave_processData(const XEtherCATSlave* slave, uint8_t* out,
                                    uint32_t cap)
{
    if (!slave) return 0u;
    if (out != NULL && cap > 0u) {
        uint16_t n = slave->m_processDataLen;
        if (n > cap) n = (uint16_t)cap;
        memcpy(out, slave->m_processDataSnapshot, (size_t)n);
    }
    return slave->m_processDataLen;
}

void XEtherCATSlave_notifyProcessData(XEtherCATSlave* slave)
{
    if (slave) slave->m_processDataSeen = 1u;
}

XEtherCATState XEtherCATSlave_state(const XEtherCATSlave* slave)
{
    return slave ? XEtherCATSlaveAl_state(&slave->m_al) : XEtherCATState_Init;
}

uint16_t XEtherCATSlave_stateCode(const XEtherCATSlave* slave)
{
    return slave ? XEtherCATSlaveAl_code(&slave->m_al) : XETHERCAT_SLAVE_ALERR_NONE;
}

uint16_t XEtherCATSlave_mailboxLength(const XEtherCATSlave* slave)
{
    return slave ? slave->m_mailboxLength : 0u;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_SLAVE_ON */
