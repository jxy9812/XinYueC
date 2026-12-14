/**
 * @file       XEtherCATSlaveSoftwareEsc.h
 * @brief      软件 ESC 后端：寄存器镜像 + DPRAM + 帧处理（PC 测试/仿真）。
 * @details    [2026-12-13] 本模块是 ESC 访问抽象（XEtherCATSlaveEsc）的软件实现：
 *             - 寄存器区 m_regs 覆盖 0x0000~0x09FF（身份/站地址/AL/错误计数器/
 *               看门狗/EEPROM/FMMU/SM/DC 都按 ESC 偏移存放）；
 *             - DPRAM m_dpram 覆盖物理地址 0x1000 起（SM0/SM1 邮箱窗口、
 *               SM2/SM3 过程数据窗口都在其中）；
 *             - exchange 解析一帧 EtherCAT 的每个数据报，按 APRD/APWR/APRW、
 *               FPRD/FPWR/FPRW、BRD/BWR/BRW、LRD/LWR/LRW、ARMW/FRMW 的真实
 *               地址语义读写本站，并累加工作计数器（WKC）。
 *
 *             自增地址语义与 XEtherCATVirtualNetwork 联动：网段逐跳把 ADP 加 1，
 *             主站线上值写 `0 - position`，所以本后端按“到达值 0”判定被寻址。
 *             FMMU 逻辑地址映射照真实 ESC：16 字节一块，偏移 0 逻辑起始（u32）、
 *             4 逻辑长度（u16）、8 物理起始（u16）、11 类型（1=读/2=写）、
 *             12 激活位（bit0）。
 *
 *             缺省对象字典（ZS-DIO 演示）的 0x6000:1/0x7000:1/:2 变量直接别名到
 *             DPRAM 的 SM3/SM2 窗口（0x1180/0x1100），过程数据与 CoE 变量同源。
 *
 *             邮箱状态（S11 用）：写 SM0 窗口时，事务从 SM0 起始地址起覆盖
 *             至少邮箱头（6 字节）才置 SM0 状态 bit3
 *             （XETHERCAT_SM_STATUS_MAILBOX_FULL）与 m_mailboxPending；读 SM1
 *             窗口起始地址时清 SM1 状态 bit3。SM 激活位取 0x0800+8n 块偏移 6
 *             的 bit0。
 *
 *             过程数据观测：任何一次读/写事务与已激活的 SM2/SM3 窗口重叠
 *             （物理地址 0x1000 起的 DPRAM 范围）就置 m_processDataSeen，
 *             供 AL 状态机的 SAFEOP→OP 门槛使用。
 *
 *             本文件不分配内存、不阻塞、不建线程；结构体由调用方持有。
 */
#ifndef XETHERCAT_SLAVE_SOFTWARE_ESC_H
#define XETHERCAT_SLAVE_SOFTWARE_ESC_H

#ifdef __cplusplus
extern "C" {
#endif

#include "XEtherCATTypes.h"
#include "XEtherCATSlave_config.h"
#include "XEtherCATSlaveEsc.h"
#include "XEtherCATSlaveOd.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON

/** @brief ZS-DIO 演示布局：SM2（输出过程数据）物理起始 0x1100。 */
#define XETHERCAT_SLAVE_DEMO_OUTPUT_ADDR 0x1100u
/** @brief ZS-DIO 演示布局：SM3（输入过程数据）物理起始 0x1180。 */
#define XETHERCAT_SLAVE_DEMO_INPUT_ADDR  0x1180u
/** @brief ZS-DIO 演示布局：SM0（邮箱出）物理起始。 */
#define XETHERCAT_SLAVE_DEMO_MBX0_ADDR   0x1000u
/** @brief ZS-DIO 演示布局：SM0（邮箱出）长度。 */
#define XETHERCAT_SLAVE_DEMO_MBX0_LEN    128u
/** @brief ZS-DIO 演示布局：SM1（邮箱入）物理起始。 */
#define XETHERCAT_SLAVE_DEMO_MBX1_ADDR   0x1080u
/** @brief ZS-DIO 演示布局：SM1（邮箱入）长度。 */
#define XETHERCAT_SLAVE_DEMO_MBX1_LEN    128u
/** @brief ZS-DIO 演示布局：输出过程数据字节数。 */
#define XETHERCAT_SLAVE_DEMO_OUTPUT_LEN  2u
/** @brief ZS-DIO 演示布局：输入过程数据字节数。 */
#define XETHERCAT_SLAVE_DEMO_INPUT_LEN   2u

/**
 * @brief 软件 ESC 实例（固定容量，可放栈/全局区）。
 */
typedef struct XEtherCATSlaveSoftwareEsc {
    uint8_t  m_regs[XETHERCAT_SLAVE_REG_BYTES];   /**< 寄存器镜像 0x0000~0x09FF。 */
    uint8_t  m_dpram[XETHERCAT_SLAVE_DPRAM_BYTES];/**< DPRAM 镜像（0x1000 起）。 */
    uint16_t m_sii[XETHERCAT_SLAVE_SII_WORDS];    /**< SII/EEPROM 镜像（字）。 */
    uint8_t  m_mac[6];                            /**< 本站 MAC（应答源地址）。 */
    uint8_t  m_reserved0[2];                      /**< 对齐。 */
    uint16_t m_alControl;                         /**< 0x0120 AL 控制（最近写入值，含 ACK 位）。 */
    uint16_t m_alStatus;                          /**< 0x0130 AL 状态（S11 状态机维护）。 */
    uint16_t m_alStatusCode;                      /**< 0x0134 AL 状态码。 */
    uint16_t m_eepromAddr;                        /**< 0x0504 当前 EEPROM 字地址。 */
    uint16_t m_eepromStatus;                      /**< 0x0502 最近一次状态读锁存值。 */
    uint16_t m_eepromBusyLeft;                    /**< 剩余“忙”状态读次数。 */
    uint16_t m_eepromBusyReads;                   /**< 每条读命令产生的忙状态读次数（钩子）。 */
    uint16_t m_eepromNackLeft;                    /**< 剩余 NACK 次数（钩子）。 */
    uint8_t  m_eepromCfg;                         /**< 0x0500 EEPROM 配置值。 */
    uint8_t  m_eepromPendingNack;                 /**< 1 = 下一次状态读报 NACK，报出即清。 */
    uint8_t  m_eepromR64;                         /**< 1 = 状态字带 R64（数据读 8 字节）。 */
    uint8_t  m_dcCapable;                         /**< 1 = 支持 DC（0x0008 bit2）。 */
    uint8_t  m_mailboxPending;                    /**< 1 = SM0 收到一帧邮箱数据（S11 取）。 */
    uint8_t  m_processDataSeen;                   /**< 1 = 读过/写过过程数据窗口（OP 门槛）。 */
    uint8_t  m_reserved1[2];                      /**< 对齐。 */
    uint64_t m_localTimeNs;                       /**< 本地 DC 原始计数（测试钩子注入）。 */
    uint64_t m_dcLatchNs;                         /**< 0x0918：写 0x0900 那一帧锁存的本地时间。 */
    uint64_t m_dcOffsetNs;                        /**< 0x0920 系统时间偏移。 */
    uint64_t m_framesProcessed;                   /**< 处理的 EtherCAT 帧数。 */
    uint64_t m_wkc;                               /**< 本站累加的工作计数。 */
    uint64_t m_outputEvents;                      /**< LRW/LWR 命中输出 FMMU 的事务数（协议层取走后比对）。 */
    XEtherCATSlaveOdState m_odState;              /**< 缺省对象字典状态/宿主。 */
} XEtherCATSlaveSoftwareEsc;

/* ==================== 构造/配置 ==================== */

/**
 * @brief 初始化软件 ESC：清零 + 填缺省寄存器与对象字典。
 * @param esc 实例；不能为 NULL。
 * @details 缺省寄存器：类型 0x08、版本 1、FMMU/SM 数 = 4、RAM 大小 8KB、
 *          0x0008 特性 bit2 = DC（可通过 setDcCapable 关掉）、0x0110 链路
 *          = 0x03、AL 状态 = INIT。缺省 MAC 02:00:00:00:00:02。
 *          对象字典用 XEtherCATSlaveOd_defaultDio 建 ZS-DIO 演示布局，
 *          0x6000/0x7000 变量别名到 m_dpram 的 0x1180/0x1100。
 */
void XEtherCATSlaveSoftwareEsc_init(XEtherCATSlaveSoftwareEsc* esc);

/** @brief 设置本站 MAC（6 字节；NULL = 保持原值）。 */
void XEtherCATSlaveSoftwareEsc_setMac(XEtherCATSlaveSoftwareEsc* esc, const uint8_t mac[6]);

/** @brief 取本站 MAC 指针（借用）；无效实例返回 NULL。 */
const uint8_t* XEtherCATSlaveSoftwareEsc_mac(const XEtherCATSlaveSoftwareEsc* esc);

/** @brief 取配置站地址（寄存器 0x0010 的当前值）。 */
uint16_t XEtherCATSlaveSoftwareEsc_stationAddress(const XEtherCATSlaveSoftwareEsc* esc);

/**
 * @brief 由 S11 的 AL 状态机更新 0x0130/0x0134。
 * @param status 状态值（低 4 位状态 + 错误位，原样存）。
 * @param statusCode AL 状态码。
 */
void XEtherCATSlaveSoftwareEsc_setAlStatus(XEtherCATSlaveSoftwareEsc* esc, uint16_t status,
                                           uint16_t statusCode);

/** @brief 1 = SM0 收到邮箱数据（S11 的协议层从这里取）。 */
bool XEtherCATSlaveSoftwareEsc_mailboxPending(const XEtherCATSlaveSoftwareEsc* esc);

/** @brief S11 取走 SM0 邮箱数据后清 pending 与 SM0 状态 bit3。 */
void XEtherCATSlaveSoftwareEsc_clearMailboxPending(XEtherCATSlaveSoftwareEsc* esc);

/** @brief S11 写好 SM1 应答后置/清 SM1 状态 bit3（邮箱满）。 */
void XEtherCATSlaveSoftwareEsc_setMailboxInFull(XEtherCATSlaveSoftwareEsc* esc, bool full);

/**
 * @brief 把软件 ESC 挂到 ESC 访问抽象上（ops = 本实例的寄存器/DPRAM 读写）。
 * @param esc 软件 ESC 实例。
 * @param out 输出访问器；不能为 NULL。
 * @return 成功 true；参数非法 false。
 * @note  绑定后协议层（S11/S12）用 XEtherCATSlaveEsc_* 访问，与本后端的
 *        exchange 共用同一份寄存器/DPRAM 镜像。
 */
bool XEtherCATSlaveSoftwareEsc_bindEsc(XEtherCATSlaveSoftwareEsc* esc, XEtherCATSlaveEsc* out);

/* ==================== 帧处理 ==================== */

/**
 * @brief 处理一帧请求并生成应答（签名匹配 XEtherCATPortVirtualSlaveFn）。
 * @param user XEtherCATSlaveSoftwareEsc*。
 * @param frame 请求帧（含 Ethernet 头）。
 * @param len 请求帧长。
 * @param response 应答缓冲。
 * @param cap 应答缓冲容量（须 ≥ len）。
 * @return 应答帧长（= len）；参数非法/短帧/非 EtherCAT 帧/容量不足返回 0。
 * @details 应答目的 MAC = 请求源 MAC、源 MAC = 本站 MAC；response != frame 时
 *          才拷贝，response == frame 时直接在网段传进来的同一缓冲上处理
 *          （与 XEtherCATVirtualSlave_exchange 的多节点缓冲约定一致）。
 */
uint32_t XEtherCATSlaveSoftwareEsc_exchange(void* user, const uint8_t* frame, uint32_t len,
                                            uint8_t* response, uint32_t cap);

/* ==================== 测试钩子（缺省关闭） ==================== */

/**
 * @brief 覆盖 SII/EEPROM 镜像（整体替换；超出容量的字被裁掉）。
 * @param words 字数组（小端语义）；NULL = 清零。
 * @param wordCount 字数。
 */
void XEtherCATSlaveSoftwareEsc_setSiiImage(XEtherCATSlaveSoftwareEsc* esc,
                                           const uint16_t* words, uint32_t wordCount);

/** @brief 测试钩子：每条 EEPROM 读命令后产生多少次“忙”状态读（缺省 0）。 */
void XEtherCATSlaveSoftwareEsc_setEepromBusyReads(XEtherCATSlaveSoftwareEsc* esc, uint32_t n);

/** @brief 测试钩子：还剩多少次 NACK（每条读命令消耗一个；缺省 0）。 */
void XEtherCATSlaveSoftwareEsc_setEepromNackLeft(XEtherCATSlaveSoftwareEsc* esc, uint32_t n);

/** @brief 测试钩子：状态字是否带 R64（1 = 0x0508 数据读 8 字节）。 */
void XEtherCATSlaveSoftwareEsc_setEepromR64(XEtherCATSlaveSoftwareEsc* esc, bool r64);

/** @brief 测试钩子：是否支持分布式时钟（同时维护 0x0008 bit2）。 */
void XEtherCATSlaveSoftwareEsc_setDcCapable(XEtherCATSlaveSoftwareEsc* esc, bool capable);

/** @brief 测试钩子：注入本地 DC 原始计数（0x0900 写锁存、0x0918 读回）。 */
void XEtherCATSlaveSoftwareEsc_setLocalTime(XEtherCATSlaveSoftwareEsc* esc, uint64_t ns);

/** @brief LRW/LWR 命中输出 FMMU 的事务计数（协议层的输出映射事件源）。 */
uint64_t XEtherCATSlaveSoftwareEsc_outputEvents(const XEtherCATSlaveSoftwareEsc* esc);

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_SLAVE_SOFTWARE_ESC_H */
