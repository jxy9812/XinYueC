/**
 * @file       XEtherCATTypes.h
 * @brief      EtherCAT 主站协议公共类型、寄存器/命令常量与值类型。
 * @details    [2026-12-12] 本模块在 Src/Industry/XEtherCAT 下实现 EtherCAT 主站。
 *             协议核心只认识帧、数据报、寄存器与过程数据；网络口由
 *             XEtherCATPort 抽象注入（POSIX AF_PACKET / Windows Npcap / 虚拟口）。
 *
 *             线程模型：与框架一致单线程事件循环。所有收发由事件循环中的
 *             端口回调、定时器与状态机推进，不在协议层阻塞等待。
 */
#ifndef XETHERCAT_TYPES_H
#define XETHERCAT_TYPES_H

#include "XEtherCATConfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include "XIndustry_config.h"

#include <stdint.h>
#include <stdbool.h>

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON

/* ==================== 帧/网络常量 ==================== */

/** @brief EtherCAT EtherType（Ethernet 二层，0x88A4）。 */
#define XETHERCAT_ETHERTYPE            0x88A4u
/** @brief Ethernet 头长度（目的 MAC 6 + 源 MAC 6 + EtherType 2）。 */
#define XETHERCAT_ETH_HEADER_LEN       14u
/** @brief EtherCAT 帧头长度（长度 11 位 + 保留 1 位 + 类型 4 位）。 */
#define XETHERCAT_FRAME_HEADER_LEN     2u
/** @brief EtherCAT 数据报头长度（命令/索引/ADP/ADO/长度/中断）。 */
#define XETHERCAT_DATAGRAM_HEADER_LEN  10u
/** @brief 数据报工作计数器（WKC）长度。 */
#define XETHERCAT_WKC_LEN              2u
/** @brief 一帧 EtherCAT 的最大长度（不含 Ethernet FCS）。 */
#define XETHERCAT_MAX_FRAME_LEN        1518u
/** @brief 一帧内最多拼接的数据报数（配置/周期各按自己需要取上限）。 */
#define XETHERCAT_MAX_DATAGRAMS        16u
/** @brief 主站最多管理的从站数（位置 0..N-1）。 */
#define XETHERCAT_MAX_SLAVES           16u
/** @brief 邮箱缓冲区最大字节数（ESI 常见 128）。 */
#define XETHERCAT_MAX_MAILBOX          128u
/** @brief 过程数据镜像的最大字节数（所有从站输出/输入合计）。 */
#define XETHERCAT_MAX_IMAGE_BYTES      512u
/** @brief SDO 数据上限（支持分段传输；单次结果/请求缓冲）。 */
#define XETHERCAT_MAX_SDO_BYTES        256u
/** @brief EtherCAT 帧头类型值（bit12-15 = 1）。 */
#define XETHERCAT_FRAME_TYPE_ETHERCAT      0x1000u
/** @brief 数据报长度字段的 "后面还有数据报" 标志（bit15）。 */
#define XETHERCAT_DATAGRAM_FOLLOWS     0x8000u
/** @brief 数据报长度字段的有效位数掩码（bit0-10）。 */
#define XETHERCAT_DATAGRAM_LEN_MASK    0x07FFu
/** @brief 广播 MAC 地址。 */
#define XETHERCAT_BROADCAST_MAC        { 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu }

/* ==================== EtherCAT 命令 ==================== */

/**
 * @brief EtherCAT 数据报命令字（ETG.1000）。
 */
typedef enum XEtherCATCommand {
    XEtherCATCommand_Nop = 0x00,  /**< 空操作。 */
    XEtherCATCommand_APRD = 0x01, /**< 自增地址读。 */
    XEtherCATCommand_APWR = 0x02, /**< 自增地址写。 */
    XEtherCATCommand_APRW = 0x03, /**< 自增地址读写。 */
    XEtherCATCommand_FPRD = 0x04, /**< 配置地址读。 */
    XEtherCATCommand_FPWR = 0x05, /**< 配置地址写。 */
    XEtherCATCommand_FPRW = 0x06, /**< 配置地址读写。 */
    XEtherCATCommand_BRD = 0x07,  /**< 广播读。 */
    XEtherCATCommand_BWR = 0x08,  /**< 广播写。 */
    XEtherCATCommand_BRW = 0x09,  /**< 广播读写。 */
    XEtherCATCommand_LRD = 0x0A,  /**< 逻辑地址读。 */
    XEtherCATCommand_LWR = 0x0B,  /**< 逻辑地址写。 */
    XEtherCATCommand_LRW = 0x0C,  /**< 逻辑地址读写。 */
    XEtherCATCommand_ARMW = 0x0D, /**< 自增地址读、多写。 */
    XEtherCATCommand_FRMW = 0x0E  /**< 配置地址读、多写。 */
} XEtherCATCommand;

/* ==================== 从站状态与 AL 控制 ==================== */

/**
 * @brief EtherCAT 从站状态（AL Status 低 4 位）。
 */
typedef enum XEtherCATState {
    XEtherCATState_Init = 0x01,   /**< INIT。 */
    XEtherCATState_PreOp = 0x02,  /**< PRE-OP。 */
    XEtherCATState_Boot = 0x03,   /**< BOOT（本实现不使用）。 */
    XEtherCATState_SafeOp = 0x04, /**< SAFE-OP。 */
    XEtherCATState_Op = 0x08     /**< OP。 */
} XEtherCATState;

/** @brief AL Control 的 "确认错误" 位。 */
#define XETHERCAT_AL_ACK_ERROR  0x10u
/** @brief AL Status 的状态位掩码。 */
#define XETHERCAT_AL_STATE_MASK 0x0Fu
/** @brief AL Status 的错误标志位。 */
#define XETHERCAT_AL_ERROR_BIT  0x10u

/* ==================== 标准寄存器（ESC） ==================== */

/**
 * @brief EtherCAT 从站控制器（ESC）标准寄存器偏移。
 * @note  配置地址访问时，数据报 ADP = 站地址，ADO = 本偏移。
 */
typedef enum XEtherCATRegister {
    XEtherCATReg_Type = 0x0000,          /**< 类型（1 字节）+ 版本 + 构建号，共 4 字节。 */
    XEtherCATReg_FmmuCount = 0x0004,     /**< FMMU 数（1）+ SM 数（1）+ RAM 大小（2）。 */
    XEtherCATReg_PortDescriptor = 0x0007,/**< 端口描述符。 */
    XEtherCATReg_Features = 0x0008,      /**< ESC 特性。 */
    XEtherCATReg_StationAddress = 0x0010,/**< 配置站地址（2 字节）。 */
    XEtherCATReg_StationAlias = 0x0012,  /**< 配置站别名（2 字节）。 */
    XEtherCATReg_DlStatus = 0x0110,      /**< 数据链路状态。 */
    XEtherCATReg_AlControl = 0x0120,     /**< AL 控制（2 字节）。 */
    XEtherCATReg_AlStatus = 0x0130,      /**< AL 状态（2 字节）。 */
    XEtherCATReg_AlStatusCode = 0x0134,  /**< AL 状态码（2 字节）。 */
    XEtherCATReg_PdiControl = 0x0140,    /**< PDI 控制。 */
    XEtherCATReg_EepromConfig = 0x0500,  /**< EEPROM 配置（1 字）。 */
    XEtherCATReg_EepromControl = 0x0502, /**< EEPROM 控制/地址（写，1 字）。 */
    XEtherCATReg_EepromStatus = 0x0502,  /**< EEPROM 状态（读，1 字）。 */
    XEtherCATReg_EepromAddress = 0x0504, /**< EEPROM 地址（1 字）。 */
    XEtherCATReg_EepromData = 0x0508,    /**< EEPROM 数据（4/8 字节）。 */
    XEtherCATReg_Fmmu0 = 0x0600,         /**< FMMU0 起，每个 16 字节。 */
    XEtherCATReg_Sm0 = 0x0800,           /**< SM0 起，每个 8 字节。 */
    XEtherCATReg_Sm1 = 0x0808,           /**< SM1。 */
    XEtherCATReg_Sm2 = 0x0810,           /**< SM2。 */
    XEtherCATReg_Sm3 = 0x0818,           /**< SM3。 */
    XEtherCATReg_Sm0Status = 0x0805,     /**< SM0 状态（1 字节）。 */
    XEtherCATReg_Sm1Status = 0x080D,     /**< SM1 状态（1 字节）。 */
    XEtherCATReg_Sm1Activate = 0x080E,   /**< SM1 激活（1 字节）。 */
    XEtherCATReg_Sm1PdiControl = 0x080F, /**< SM1 PDI 控制（1 字节）。 */
    /* ---- 分布式时钟（DC）寄存器区（SOEM ec_type.h 433~448 行同名寄存器） ---- */
    XEtherCATReg_DcTime0 = 0x0900,       /**< 接收时间端口 0（u32，只读；写 0x0900 锁存接收时间）。 */
    XEtherCATReg_DcTime1 = 0x0904,       /**< 接收时间端口 1（u32，只读）。 */
    XEtherCATReg_DcTime2 = 0x0908,       /**< 接收时间端口 2（u32，只读）。 */
    XEtherCATReg_DcTime3 = 0x090C,       /**< 接收时间端口 3（u32，只读）。 */
    XEtherCATReg_DcSysTime = 0x0910,     /**< 系统时间（u64）；写按控制环稳态抽象（见模型约定）。 */
    XEtherCATReg_DcSysTimeLatched = 0x0918, /**< 接收时间（u64，只读；写 0x0900 那一帧锁存的原始本地时间）。 */
    XEtherCATReg_DcSysOffset = 0x0920,   /**< 系统时间偏移（u64，写；本地时间 = 原始计数 + 偏移，写入值直接存）。 */
    XEtherCATReg_DcSysDelay = 0x0928,    /**< 传播延时（i32，读写）。 */
    XEtherCATReg_DcSysDiff = 0x092C,     /**< 系统时间差（u32，读写，存即可）。 */
    XEtherCATReg_DcSpeedCountStart = 0x0930, /**< 速度计数启动（u16，读写，存即可）。 */
    XEtherCATReg_DcTimeFilter = 0x0934,  /**< 时间滤波（u16，读写，存即可）。 */
    XEtherCATReg_DcCyclicUnitControl = 0x0980, /**< 周期单元控制（u8）。 */
    XEtherCATReg_DcSyncActivate = 0x0981,/**< 同步激活（u8；bit0 周期单元、bit1 SYNC0、bit2 SYNC1）。 */
    XEtherCATReg_DcSync0StartTime = 0x0990, /**< SYNC0 起始时间（u64）。 */
    XEtherCATReg_DcSync0Cycle = 0x09A0,  /**< SYNC0 周期（u32）。 */
    XEtherCATReg_DcSync1Cycle = 0x09A4   /**< SYNC1 周期（u32）。 */
} XEtherCATRegister;

/** @brief SM 状态寄存器的 "邮箱满" 位。 */
#define XETHERCAT_SM_STATUS_MAILBOX_FULL 0x08u

/** @brief ESC 特性寄存器 0x0008 的 "支持分布式时钟" 位（bit2，ET1100 Table 70）。 */
#define XETHERCAT_FEATURE_DC 0x0004u

/** @brief 同步激活寄存器 0x0981 的位：周期单元激活。 */
#define XETHERCAT_DC_ACT_CYCLIC 0x01u
/** @brief 同步激活寄存器 0x0981 的位：SYNC0 激活。 */
#define XETHERCAT_DC_ACT_SYNC0  0x02u
/** @brief 同步激活寄存器 0x0981 的位：SYNC1 激活。 */
#define XETHERCAT_DC_ACT_SYNC1  0x04u

/**
 * @brief ESI AssignActivate 里的 SYNC0 / SYNC1 位（bit9 / bit10）。
 * @note  位含义是检索摘要级证据（ETG.2000 原文只对会员开放）；本实现照
 *        「AssignActivate 高字节写进 0x0981」的约定使用这两位的掩码。
 */
#define XETHERCAT_DC_ASSIGN_SYNC0 0x0200u
/** @brief ESI AssignActivate 里的 SYNC1 位（bit10）。 */
#define XETHERCAT_DC_ASSIGN_SYNC1 0x0400u

/* ==================== EEPROM / SII ==================== */

/** @brief EEPROM 状态字：忙（读/写进行中）。 */
#define XETHERCAT_EEPROM_BUSY    0x8000u
/** @brief EEPROM 状态字：NACK（从站未应答本次读）。 */
#define XETHERCAT_EEPROM_NACK    0x2000u
/** @brief EEPROM 状态字：错误位掩码（bit11-14）。 */
#define XETHERCAT_EEPROM_ERR_MASK 0x7800u
/** @brief EEPROM 状态字：本次读返回 8 字节（4 字）而非 4 字节（2 字）。 */
#define XETHERCAT_EEPROM_R64     0x0040u
/** @brief EEPROM 命令：空操作（写 0x0502 清错误位）。 */
#define XETHERCAT_EEPROM_CMD_NOP  0x00u
/** @brief EEPROM 命令：按字地址读。 */
#define XETHERCAT_EEPROM_CMD_READ 0x01u

/** @brief SII 类别区起始字地址（SOEM ECT_SII_START）。 */
#define XETHERCAT_SII_CATEGORY_START 0x0040u
/** @brief SII 邮箱协议位：CoE（bit2）。 */
#define XETHERCAT_SII_MBX_COE        0x0004u
/** @brief SII 类别：字符串。 */
#define XETHERCAT_SII_CAT_STRING     10u
/** @brief SII 类别：General。 */
#define XETHERCAT_SII_CAT_GENERAL    30u
/** @brief SII 类别结束标记。 */
#define XETHERCAT_SII_CAT_END        0xFFFFu

/* ==================== 邮箱 / CoE ==================== */

/** @brief 邮箱头长度（长度 2 + 地址 2 + 优先级 1 + 类型 1）。 */
#define XETHERCAT_MBX_HEADER_LEN 6u
/** @brief CoE 头长度（16 位 Number/Service + 8 位 Command + 16 位 Index + 8 位 SubIndex）。 */
#define XETHERCAT_COE_HEADER_LEN 6u
/** @brief 邮箱类型：CoE。 */
#define XETHERCAT_MBXT_COE       0x03u
/** @brief 邮箱类型高 4 位为计数器。 */
#define XETHERCAT_MBX_TYPE_COUNTER_SHIFT 4u

/** @brief CoE 服务类型（16 位 CANOpen 字段的高 4 位）。 */
typedef enum XEtherCATCoeService {
    XEtherCATCoeService_Emergency = 0x01,
    XEtherCATCoeService_SdoRequest = 0x02,
    XEtherCATCoeService_SdoResponse = 0x03,
    XEtherCATCoeService_TxPdo = 0x04,
    XEtherCATCoeService_RxPdo = 0x05,
    XEtherCATCoeService_TxPdoRemote = 0x06,
    XEtherCATCoeService_RxPdoRemote = 0x07,
    XEtherCATCoeService_SdoInfo = 0x08
} XEtherCATCoeService;

/** @brief CoE SDO 命令字。 */
typedef enum XEtherCATSdoCommand {
    XEtherCATSdoCommand_DownloadSegment = 0x00, /**< 下载段请求（翻转位/最后段位另加）。 */
    XEtherCATSdoCommand_UploadSegmentResponse = 0x00, /**< 上传段响应（同下载段请求基值）。 */
    XEtherCATSdoCommand_DownloadInit = 0x21,    /**< 普通下载发起。 */
    XEtherCATSdoCommand_DownloadExpedited = 0x23, /**< expedited 下载。 */
    XEtherCATSdoCommand_DownloadSegmentResponse = 0x20, /**< 下载段响应。 */
    XEtherCATSdoCommand_UploadRequest = 0x40,   /**< 上传发起。 */
    XEtherCATSdoCommand_UploadResponse = 0x40,  /**< 普通上传发起响应。 */
    XEtherCATSdoCommand_UploadSegment = 0x60,   /**< 上传段请求。 */
    XEtherCATSdoCommand_DownloadResponse = 0x60,/**< 下载发起/expedited 响应。 */
    XEtherCATSdoCommand_Abort = 0x80            /**< 中止。 */
} XEtherCATSdoCommand;

/** @brief SDO 命令字高 3 位的类别掩码（段响应按它判定）。 */
#define XETHERCAT_SDO_COMMAND_MASK     0xE0u
/** @brief SDO 分段翻转位（bit4）。 */
#define XETHERCAT_SDO_TOGGLE_BIT       0x10u
/** @brief SDO 最后一段标志（bit0）。 */
#define XETHERCAT_SDO_LAST_SEGMENT     0x01u
/** @brief SDO expedited 标志（bit1）。 */
#define XETHERCAT_SDO_EXPEDITED_BIT    0x02u
/** @brief SDO 尺寸指示标志（bit0，上传响应）。 */
#define XETHERCAT_SDO_SIZE_INDICATOR   0x01u
/** @brief 最后一段不足 7 字节时，空字节数在命令字 bit1~3 的起始位。 */
#define XETHERCAT_SDO_UNUSED_SHIFT     1u

/** @brief SDO 中止码（SOES esc.h；主站协议错误与虚拟从站共用）。 */
#define XETHERCAT_SDO_ABORT_TOGGLE     0x05030000u /**< 翻转位不符（ABORT_NOTOGGLE）。 */
#define XETHERCAT_SDO_ABORT_COMMAND    0x05040001u /**< 命令字不认识（ABORT_UNKNOWN）。 */
#define XETHERCAT_SDO_ABORT_UNSUPPORTED 0x06010000u /**< 不支持访问（ABORT_UNSUPPORTED）。 */
#define XETHERCAT_SDO_ABORT_WRITEONLY  0x06010001u /**< 只写对象被读（ABORT_WRITEONLY）。 */
#define XETHERCAT_SDO_ABORT_READONLY   0x06010002u /**< 只读对象被写（ABORT_READONLY）。 */
#define XETHERCAT_SDO_ABORT_NOOBJECT   0x06020000u /**< 对象不存在（ABORT_NOOBJECT）。 */
#define XETHERCAT_SDO_ABORT_NOSUBINDEX 0x06090011u /**< 子索引不存在（ABORT_NOSUBINDEX）。 */
#define XETHERCAT_SDO_ABORT_TYPEMISMATCH 0x06070010u /**< 长度不符（ABORT_TYPEMISMATCH）。 */

/** @brief 标准对象：设备类型 / 厂商 ID 等（0x1018 身份对象）。 */
#define XETHERCAT_OD_DEVICE_TYPE      0x1000u
#define XETHERCAT_OD_IDENTITY         0x1018u
/** @brief 标准对象：SM 通信类型 / PDO 分配。 */
#define XETHERCAT_OD_SM_COMM_TYPE     0x1C00u
#define XETHERCAT_OD_RXPDO_ASSIGN     0x1C12u
#define XETHERCAT_OD_TXPDO_ASSIGN     0x1C13u

/* ==================== 主站状态 / 错误 ==================== */

/**
 * @brief 主站对外状态。
 */
typedef enum XEtherCATMasterState {
    XEtherCATMasterState_Idle = 0,        /**< 未启动。 */
    XEtherCATMasterState_Opening,         /**< 打开端口。 */
    XEtherCATMasterState_Scanning,        /**< 扫描从站。 */
    XEtherCATMasterState_Configuring,     /**< 配置从站。 */
    XEtherCATMasterState_Operational,     /**< 周期运行中。 */
    XEtherCATMasterState_Stopping,        /**< 停止中。 */
    XEtherCATMasterState_Stopped,         /**< 已停止（可再次 start）。 */
    XEtherCATMasterState_Error            /**< 错误（需 stop 后重新 start）。 */
} XEtherCATMasterState;

/**
 * @brief 主站/协议错误码。
 */
typedef enum XEtherCATError {
    XEtherCATError_None = 0,              /**< 无。 */
    XEtherCATError_PortOpen = 1,          /**< 端口打开失败。 */
    XEtherCATError_NoSlave = 2,           /**< 未发现从站。 */
    XEtherCATError_StateChange = 3,       /**< AL 状态切换失败。 */
    XEtherCATError_Timeout = 4,           /**< 事务超时。 */
    XEtherCATError_Mailbox = 5,           /**< 邮箱/CoE 交互失败。 */
    XEtherCATError_Sdo = 6,               /**< SDO 请求被拒绝/中止。 */
    XEtherCATError_WorkingCounter = 7,    /**< WKC 不符。 */
    XEtherCATError_Unsupported = 8,       /**< 不支持的操作。 */
    XEtherCATError_Memory = 9,            /**< 内存不足。 */
    XEtherCATError_NotStarted = 10,       /**< 主站未进入 OP。 */
    XEtherCATError_Busy = 11,             /**< 已有事务在途。 */
    XEtherCATError_Config = 12,           /**< 从站配置不完整/不匹配。 */
    XEtherCATError_Eeprom = 13            /**< SII/EEPROM 读失败（NACK 重试用尽）。 */
} XEtherCATError;

/* ==================== 值类型 ==================== */

/**
 * @brief 一个已解析的 EtherCAT 数据报视图。
 * @details m_data 指向接收帧内部，只在解析期间有效。
 */
typedef struct XEtherCATDatagram {
    uint8_t m_command;          /**< XEtherCATCommand。 */
    uint8_t m_index;            /**< 数据报索引（主站自增，用于对回）。 */
    uint16_t m_adp;             /**< 地址位置（站地址/自增位置/逻辑地址低 16 位）。 */
    uint16_t m_ado;             /**< 地址偏移（寄存器偏移/逻辑地址高 16 位）。 */
    uint16_t m_dataLen;         /**< 数据长度（字节）。 */
    uint16_t m_interrupt;       /**< 中断字段（未使用）。 */
    const uint8_t* m_data;      /**< 数据（借用）。 */
    uint16_t m_wkc;             /**< 工作计数器。 */
} XEtherCATDatagram;

/**
 * @brief 一台从站的识别/状态信息。
 */
typedef struct XEtherCATSlaveInfo {
    uint16_t m_position;          /**< 扫描位置（0 基，自增地址）。 */
    uint16_t m_stationAddress;    /**< 配置站地址。 */
    uint16_t m_alias;             /**< 站别名。 */
    uint8_t  m_type;              /**< 寄存器 0x0000 类型。 */
    uint8_t  m_revision;          /**< 寄存器 0x0001 版本。 */
    uint16_t m_build;             /**< 寄存器 0x0002 构建号。 */
    uint8_t  m_fmmuCount;         /**< 支持的 FMMU 数。 */
    uint8_t  m_smCount;           /**< 支持的 SM 数。 */
    uint16_t m_ramSize;           /**< ESC RAM 大小（KB）。 */
    uint16_t m_alStatus;          /**< 最近一次 AL 状态原始值。 */
    uint16_t m_alStatusCode;      /**< 最近一次 AL 状态码。 */
    uint32_t m_vendorId;          /**< SII 字 0x08~0x09（CoE 0x1018:1）。 */
    uint32_t m_productCode;       /**< SII 字 0x0A~0x0B（CoE 0x1018:2）。 */
    uint32_t m_revisionNo;        /**< SII 字 0x0C~0x0D（CoE 0x1018:3）。 */
    uint32_t m_serialNo;          /**< SII 字 0x0E~0x0F（CoE 0x1018:4）。 */
    uint16_t m_siiMbxOut;         /**< SII 字 0x18：SM0 邮箱物理起始。 */
    uint16_t m_siiMbxOutLen;      /**< SII 字 0x19：SM0 邮箱长度。 */
    uint16_t m_siiMbxIn;          /**< SII 字 0x1A：SM1 邮箱物理起始。 */
    uint16_t m_siiMbxInLen;       /**< SII 字 0x1B：SM1 邮箱长度。 */
    uint16_t m_siiMbxProtocol;    /**< SII 字 0x1C：邮箱协议位（bit2=CoE）。 */
    uint16_t m_reserved0;         /**< 对齐。 */
    uint16_t m_outputOffset;      /**< 在过程数据输出镜像中的字节偏移。 */
    uint16_t m_outputBytes;       /**< 输出字节数。 */
    uint16_t m_inputOffset;       /**< 在过程数据输入镜像中的字节偏移。 */
    uint16_t m_inputBytes;        /**< 输入字节数。 */
    uint8_t  m_configured;        /**< 已完成邮箱/PDO 配置。 */
    uint8_t  m_operational;       /**< 已进入 OP。 */
    uint8_t  m_setupIndex;        /**< 按 SII 身份选中的配置下标。 */
    uint8_t  m_reserved[1];       /**< 保留。 */
    uint16_t m_rxPdoBits;         /**< 启动期读回的输出位数（未核对为 0）。 */
    uint16_t m_txPdoBits;         /**< 启动期读回的输入位数（未核对为 0）。 */
    uint8_t  m_pdoVerified;       /**< 0 = 未核对；1 = 条目已核对；2 = 仅位数。 */
    uint8_t  m_reserved2[3];      /**< 对齐。 */
    uint8_t  m_hasDc;             /**< 0x0008 特性 bit2：本台支持分布式时钟。 */
    uint8_t  m_reserved3[3];      /**< 对齐。 */
    int32_t  m_dcDelayNs;         /**< DC 轮算出的传播延时（纳秒；参考时钟为 0）。 */
} XEtherCATSlaveInfo;

/** @brief 配置里能声明的 PDO 映射条目上限（启动期与从站读回的条目逐个核对）。 */
#define XETHERCAT_PDO_DECL_ENTRIES 8u

/**
 * @brief 一台从站的静态配置（由型号适配文件/ESI 派生）。
 * @note  物理地址、SM 控制字、过程数据长度都来自 ESI；主站负责按顺序分配
 *        逻辑地址并写 FMMU。vendor/product/revision 为 0 表示不校验。
 *        m_rxPdoEntries/m_txPdoEntries 与从站读回的映射值同格式：
 *        对象索引 << 16 | 子索引 << 8 | 位长（SOEM/SOES 的映射值解码；ESI 里
 *        Index=#x0 的填充条目原样记录，位长取 BitLen）。
 */
typedef struct XEtherCATSlaveSetup {
    uint32_t m_vendorId;          /**< 期望厂商 ID；0 = 不校验。 */
    uint32_t m_productCode;       /**< 期望产品码；0 = 不校验。 */
    uint32_t m_revisionNo;        /**< 期望版本号；0 = 不校验。 */
    uint16_t m_stationAddress;    /**< 期望站地址；0 = 位置 + 1。 */
    uint8_t  m_hasMailbox;        /**< 1 = 使用 CoE 邮箱。 */
    uint8_t  m_mailboxOutCtrl;    /**< SM0 控制字（ESI）。 */
    uint8_t  m_mailboxInCtrl;     /**< SM1 控制字（ESI）。 */
    uint8_t  m_outputCtrl;        /**< SM2 控制字（ESI）。 */
    uint8_t  m_inputCtrl;         /**< SM3 控制字（ESI）。 */
    uint8_t  m_reserved[3];       /**< 对齐/保留。 */
    uint16_t m_mailboxOutStart;   /**< SM0 物理起始。 */
    uint16_t m_mailboxOutLen;     /**< SM0 长度。 */
    uint16_t m_mailboxInStart;    /**< SM1 物理起始。 */
    uint16_t m_mailboxInLen;      /**< SM1 长度。 */
    uint16_t m_outputStart;       /**< SM2 物理起始。 */
    uint16_t m_outputLen;         /**< SM2 长度（输出过程数据字节数）。 */
    uint16_t m_inputStart;        /**< SM3 物理起始。 */
    uint16_t m_inputLen;          /**< SM3 长度（输入过程数据字节数）。 */
    /* ---- PDO 声明（来自 ESI；手工配置可留 0 = 不声明） ---- */
    uint16_t m_rxPdoIndex;        /**< 输出 PDO 索引（0x1C12 分配的目标；0 = 未声明）。 */
    uint16_t m_txPdoIndex;        /**< 输入 PDO 索引（0x1C13 分配的目标；0 = 未声明）。 */
    uint8_t  m_rxPdoEntryCount;   /**< 输出映射条目数（≤ XETHERCAT_PDO_DECL_ENTRIES）。 */
    uint8_t  m_txPdoEntryCount;   /**< 输入映射条目数（≤ XETHERCAT_PDO_DECL_ENTRIES）。 */
    uint8_t  m_reserved2[2];      /**< 对齐。 */
    uint32_t m_rxPdoEntries[XETHERCAT_PDO_DECL_ENTRIES]; /**< 输出映射值（索引<<16|子索引<<8|位长）。 */
    uint32_t m_txPdoEntries[XETHERCAT_PDO_DECL_ENTRIES]; /**< 输入映射值（索引<<16|子索引<<8|位长）。 */
    /* ---- 分布式时钟（ESI Dc/OpMode；手工配置可留 0 = 不启用 SYNC） ---- */
    uint16_t m_dcAssignActivate;  /**< AssignActivate（0 = 不同步；高字节写进 0x0981）。 */
    uint16_t m_reserved3;         /**< 对齐。 */
    uint32_t m_dcCycle0Ns;        /**< CycleTimeSync0（纳秒；0 = 取主站周期）。 */
    uint32_t m_dcCycle1Ns;        /**< CycleTimeSync1（纳秒；仅 SYNC1 位置位时使用）。 */
} XEtherCATSlaveSetup;

/**
 * @brief 启动期从从站读回并核对通过的 PDO 分配/映射结果（只读查询用）。
 * @details 位数按映射值最低字节累加（与 SOEM ecx_readPDOassign 同口径）；
 *          索引是 0x1C12/0x1C13 分配表里非 0 的 PDO 索引。
 */
typedef struct XEtherCATPdoInfo {
    uint16_t m_rxPdoBits;         /**< 输出（RxPDO）位数合计。 */
    uint16_t m_txPdoBits;         /**< 输入（TxPDO）位数合计。 */
    uint8_t  m_rxPdoCount;        /**< 读回的输出 PDO 个数（≤4）。 */
    uint8_t  m_txPdoCount;        /**< 读回的输入 PDO 个数（≤4）。 */
    uint16_t m_rxPdoIndices[4];   /**< 读回的输出 PDO 索引。 */
    uint16_t m_txPdoIndices[4];   /**< 读回的输入 PDO 索引。 */
} XEtherCATPdoInfo;

/**
 * @brief 声明表里一块的 EtherCAT 原生地址（XIoBlockSpec.m_native 指向它）。
 * @details 偏移是相对主站过程数据镜像的绝对字节偏移：输出块落在输出镜像，
 *          输入块落在输入镜像。方向由 m_isOutput 区分。
 */
typedef struct XEtherCATBlockAddr {
    uint32_t m_offset;            /**< 镜像内字节偏移。 */
    uint16_t m_byteLen;           /**< 块字节数。 */
    uint8_t  m_isOutput;          /**< 1 = 输出（写），0 = 输入（读）。 */
    uint8_t  m_reserved;          /**< 保留。 */
} XEtherCATBlockAddr;

/** @brief SII（EEPROM）单次读取的最大字节数（64 字）。 */
#define XETHERCAT_SII_MAX_WORDS 64u

/**
 * @brief 主站分布式时钟的时间源回调。
 * @param user 调用方上下文（XEtherCATMaster_setDcClock 传入）。
 * @return 当前时间（纳秒，EtherCAT 纪元 2000-01-01 00:00:00 UTC）。
 * @note  缺省实现：XDateTime_currentMSecsSinceEpoch() 减去 2000-01-01 的
 *        946684800000 ms 再乘 1000000（与 SOEM ec_dc.c 269~271 行同口径）。
 *        测试注入假时钟让 DC 轮不依赖真实时钟。
 */
typedef uint64_t (*XEtherCATDcClockFn)(void* user);

/**
 * @brief SII/EEPROM 读取结果。
 */
typedef struct XEtherCATSiiResult {
    uint32_t m_reqId;             /**< 请求号。 */
    uint16_t m_slaveIndex;        /**< 从站下标。 */
    uint16_t m_wordAddress;       /**< 起始字地址。 */
    uint16_t m_wordCount;         /**< 请求字数。 */
    uint16_t m_wordsDone;         /**< 实际读回字数。 */
    uint16_t m_reserved;          /**< 对齐。 */
    int      m_status;            /**< 0=成功；XEtherCATError_*。 */
    uint32_t m_serial;            /**< 完成序号。 */
    uint16_t m_words[XETHERCAT_SII_MAX_WORDS]; /**< 读回的字（小端 16 位）。 */
} XEtherCATSiiResult;

/**
 * @brief 主站收到的从站 Emergency（CoE EMCY，服务 0x01）。
 * @details 邮箱是单帧通道：从站把 EMCY 写进 SM1 后，主站在邮箱事务（SDO/
 *          SII/寄存器）的 SM1 读取里收到它。EMCY 不是当前请求的应答——
 *          主站收下记录（本结构 + emcyReceived 信号）后回到轮询继续等
 *          真正的应答，不把这次邮箱事务判失败。
 */
#define XETHERCAT_EMCY_DATA_MAX 8u /**< 单条 EMCY 厂商数据上限（两端同值）。 */

typedef struct XEtherCATEmcyInfo {
    uint32_t m_serial;            /**< 完成序号（1 起；0 = 尚无）。 */
    uint16_t m_slaveIndex;        /**< 来源从站下标。 */
    uint8_t  m_counter;           /**< 邮箱类型字节的 4 位计数器（类型字高半字节）。 */
    uint8_t  m_len;               /**< 厂商数据字节数（≤ XETHERCAT_EMCY_DATA_MAX）。 */
    uint16_t m_code;              /**< 错误码。 */
    uint8_t  m_reg;               /**< 错误寄存器。 */
    uint8_t  m_data[XETHERCAT_EMCY_DATA_MAX]; /**< 厂商数据（超长截断，不判失败）。 */
    uint8_t  m_reserved[4];       /**< 对齐。 */
} XEtherCATEmcyInfo;

/**
 * @brief 主站运行统计。
 */
typedef struct XEtherCATMasterStats {
    uint64_t m_cycles;            /**< 成功完成的周期数。 */
    uint64_t m_cycleErrors;       /**< 周期 WKC/超时错误数。 */
    uint64_t m_timeouts;          /**< 事务超时次数。 */
    uint64_t m_retries;           /**< 重发次数。 */
    uint64_t m_sdoOk;             /**< SDO 成功数。 */
    uint64_t m_sdoFail;           /**< SDO 失败数。 */
    uint64_t m_dcFrames;          /**< 周期帧带 FRMW 且 FRMW WKC 等于期望值的周期数。 */
    uint64_t m_dcWkcErrors;       /**< FRMW 的 WKC 与期望值不符的周期数（不影响过程数据）。 */
    uint64_t m_pollErrors;        /**< 周期帧里轮转 AL 状态读 WKC 不为 1 的次数。 */
    uint64_t m_recovers;          /**< 自动恢复尝试次数（每次尝试 +1，失败重试也计）。 */
    uint64_t m_emcyReceived;      /**< 收到的从站 Emergency 条数。 */
} XEtherCATMasterStats;

/**
 * @brief 网络口收发统计。
 */
typedef struct XEtherCATPortStats {
    uint64_t m_txFrames;          /**< 成功发送帧数。 */
    uint64_t m_rxFrames;          /**< 收到 EtherCAT 帧数。 */
    uint64_t m_txErrors;          /**< 发送失败次数。 */
    uint64_t m_rxErrors;          /**< 接收失败/丢弃次数。 */
    uint64_t m_dropped;           /**< 虚拟口主动丢帧次数。 */
} XEtherCATPortStats;

/**
 * @brief 最近一次 SDO 完成结果（供无参信号读取）。
 */
typedef struct XEtherCATSdoResult {
    uint32_t m_reqId;             /**< 请求号。 */
    uint16_t m_index;             /**< 对象索引。 */
    uint8_t  m_subIndex;          /**< 子索引。 */
    uint8_t  m_isWrite;           /**< 1 = 写。 */
    uint16_t m_slaveIndex;        /**< 目标从站下标。 */
    uint16_t m_reserved;          /**< 对齐。 */
    int      m_status;            /**< XEtherCATError / XIoStatus 口径（0 = 成功）。 */
    uint32_t m_len;               /**< 数据字节数。 */
    uint32_t m_serial;            /**< 完成序号（每次完成 +1）。 */
    uint32_t m_abortCode;         /**< SDO 中止码（0 = 成功；从站回的或主站判的协议错误）。 */
    uint8_t  m_data[XETHERCAT_MAX_SDO_BYTES]; /**< 读回/写入的数据副本。 */
} XEtherCATSdoResult;

/**
 * @brief 最近一次异步寄存器读写完成结果（供无参信号读取）。
 * @details 请求号/从站/地址/方向原样带回；m_status 口径同 XEtherCATError
 *          （WKC 不为 1 → WorkingCounter，超时 → Timeout）。写请求的
 *          m_data 是写入数据副本；读请求的是读回值（最多 64 字节）。
 */
typedef struct XEtherCATRegResult {
    uint32_t m_reqId;             /**< 请求号。 */
    uint16_t m_slaveIndex;        /**< 目标从站下标。 */
    uint16_t m_ado;               /**< 寄存器偏移。 */
    uint8_t  m_isWrite;           /**< 1 = 写（FPWR），0 = 读（FPRD）。 */
    uint8_t  m_reserved[3];       /**< 对齐。 */
    int      m_status;            /**< XEtherCATError 口径（0 = 成功）。 */
    uint32_t m_len;               /**< 数据字节数。 */
    uint8_t  m_data[64];          /**< 读回/写入的数据副本。 */
} XEtherCATRegResult;

/* ==================== 字节序助手 ==================== */

/** @brief 读 16 位小端（EtherCAT 线上字节序）。 */
static inline uint16_t XEtherCAT_readU16(const uint8_t* p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

/** @brief 写 16 位小端。 */
static inline void XEtherCAT_writeU16(uint8_t* p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

/** @brief 读 32 位小端。 */
static inline uint32_t XEtherCAT_readU32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/** @brief 写 32 位小端。 */
static inline void XEtherCAT_writeU32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON */

#ifdef __cplusplus
}
#endif

#endif /* XETHERCAT_TYPES_H */
