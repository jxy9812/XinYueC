/**
 * @file       XVfdAtv61_Modbus.c
 * @brief      施耐德 ATV61 的 **Modbus 声明表**（地址知识）。
 * @details    [2026-12-06 XIoData 第 4 代] 本文件承载 ATV61 在 Modbus 上的
 *             全部地址知识（取代旧的点绑定/通信组三件套）：
 *               - 块 = 一帧能读的连续寄存器段：带原生地址（XModbusBlockAddr）、
 *                 期望采集周期 m_periodMs 与陈旧基线 m_staleMs；
 *               - 点 = role → 块内字节偏移 + 数据描述（XIoDataDesc）；
 *               - 只写不可读的命令字/给定字区：周期为 0 的块（不轮询、只写），
 *                 点 access = XIoAccess_Write。
 *             品牌主文件 XVfdAtv61.c 只留语义（role/div/tag/caps），不含任何
 *             地址——换总线只需新增 XVfdAtv61_<Bus>.c，主文件不动。
 *
 *             [地址体系] ATV61 的「逻辑地址」就是 Modbus PDU 地址，**不做 -1
 *             偏移**（XVfdAtv61.h 口径；例：写 ACC=9001 → PDU 地址 9001）。
 *             全部块落**保持寄存器区**（HR）：读走 FC03、写走 FC06——ATV61
 *             的读取/给定寄存器同处一个 HR 地址空间，与本项目「AI 落 HR 区」
 *             的既有口径一致。
 *
 *             [数据描述口径] 全部 ATV61 点 m_signed=0（无符号：读 16 位零
 *             扩展，写负值按 0、上限 65535）。
 *             [2026-12-06 标度根修] 旧实现里点在通道层 1:1 不标度（点值为
 *             int32 定点原生码，设备层按规格表 m_div 自除）；第 4 代设备层
 *             从点读到的**已是工程值** ⇒ 除率必须收进数据描述：状态字/故障
 *             码/电流/电压(输出)/热状态/转速/命令字等 1:1 直通
 *             (NUMDEN(1,1))，0.1 定点量（RFR/FRH/OTR/ULN/VBUS/LFR1）用
 *             NUMDEN(1,10)，0.01 定点量（ACC/DEC）用 NUMDEN(1,100)——
 *             与规格表 s_atv61Specs 的 m_div 逐行一致，改一行必须同步另一行。
 *             反转不靠负给定表达（CMD 的 0x0800 方向位），负值钳 0 不丢语义。
 *
 *             [给定通道约定（XVfdAtv61.h）] 频率给定通道靠「FreqSet 点落在
 *             哪个寄存器」表达，设备层零改动：
 *               - 缺省：FreqSet 点落在块 lfr1（LFR1=8521，Modbus 通道给定，
 *                 CHCF=SIM + Fr1=Mdb 的现场口径）；
 *               - 现场用 LFR(8502) 给定时：把 FreqSet 那一行的 m_blockId 改成
 *                 块 lfr 的 id（本文件一处静态声明改动）即可；两个寄存器的块
 *                 都已在表里做出，块 lfr 缺省不带点（无人绑定、不轮询），也
 *                 可经 XIoDataGroup_writeRaw(块 id, 位偏移, 数据, 2) 直写。
 *
 *             [周期与陈旧基线] 读块期望周期 200ms（Hub 拍长缺省口径；实际
 *             刷新节拍是「读块数 × 拍长」的总线轮转，由链路如实回报）、陈旧
 *             基线 3000ms（HSF_VFD_STALE_MS 口径）。通道组按
 *             max(基线, 实际刷新周期 × 3) 统一判陈旧，设备层与站层不再各自
 *             计时。只写块周期为 0：不轮询（轮询只写区只会白赔超时窗口）。
 */
#include "XVfdAtv61.h"

#if XVFD_ON && XVFD_ATV61_ON

#include "XModbusLink.h"

/* ==================== 块的原生地址（XIoBlockSpec.m_native 指向） ==================== */

#define ATV61_HR(addr, count) \
    { (uint8_t)XModbusHoldingRegisters, (uint16_t)(addr), (uint16_t)(count) }

/* 读块（状态/遥测/故障，FC03 读取）。地址常量全部取自 XVfdAtv61.h（单一事实源）。 */
static const XModbusBlockAddr s_blkStatusAddr = ATV61_HR(XVfdAtv61_AddrEta, 9);   /* 3201~3209 连续段 */
static const XModbusBlockAddr s_blkVbusAddr   = ATV61_HR(XVfdAtv61_AddrVbus, 1);  /* 3243 直流母线（与 3209 之间有空洞，单独成块） */
static const XModbusBlockAddr s_blkLftAddr    = ATV61_HR(XVfdAtv61_AddrLft, 1);   /* 7121 最近故障码 */
static const XModbusBlockAddr s_blkRfrdAddr   = ATV61_HR(XVfdAtv61_AddrRfrd, 1);  /* 8604 输出转速 */
static const XModbusBlockAddr s_blkThrAddr    = ATV61_HR(XVfdAtv61_AddrThr, 1);   /* 9630 电机热状态 */

/* 只写块（周期 0，不轮询、只写；FC06 单寄存器写）。 */
static const XModbusBlockAddr s_blkCmdAddr    = ATV61_HR(XVfdAtv61_AddrCmd, 1);   /* 8501 命令字 CMD */
static const XModbusBlockAddr s_blkLfr1Addr   = ATV61_HR(XVfdAtv61_AddrLfr1, 1);  /* 8521 频率给定 LFR1（缺省给定通道） */
static const XModbusBlockAddr s_blkLfrAddr    = ATV61_HR(XVfdAtv61_AddrLfr, 1);   /* 8502 频率给定 LFR（现场可选给定通道） */
static const XModbusBlockAddr s_blkLfrdAddr   = ATV61_HR(XVfdAtv61_AddrLfrd, 1);  /* 8602 转速给定 LFRD */
static const XModbusBlockAddr s_blkAccAddr    = ATV61_HR(XVfdAtv61_AddrAcc, 1);   /* 9001 加速时间 ACC */
static const XModbusBlockAddr s_blkDecAddr    = ATV61_HR(XVfdAtv61_AddrDec, 1);   /* 9002 减速时间 DEC */

/* ==================== 块声明 ==================== */

/** @brief 读块期望采集周期：Hub 拍长缺省口径（实际门限由通道组统一算）。 */
#define ATV61_POLL_MS  200u
/** @brief 读块陈旧基线：HSF_VFD_STALE_MS 口径（基线只把门限抬长，抬不短）。 */
#define ATV61_STALE_MS 3000u

static const XIoBlockSpec s_atv61Blocks[] = {
    /* id  name     字节  周期           陈旧基线        原生地址 */
    { 0,  "status", 18, ATV61_POLL_MS, ATV61_STALE_MS, &s_blkStatusAddr }, /* 3201~3209 ETA/RFR/FRH/LCR/OTR/ETI/ULN/UOP/THD */
    { 1,  "vbus",    2, ATV61_POLL_MS, ATV61_STALE_MS, &s_blkVbusAddr },
    { 2,  "lft",     2, ATV61_POLL_MS, ATV61_STALE_MS, &s_blkLftAddr },
    { 3,  "rfrd",    2, ATV61_POLL_MS, ATV61_STALE_MS, &s_blkRfrdAddr },
    { 4,  "thr",     2, ATV61_POLL_MS, ATV61_STALE_MS, &s_blkThrAddr },
    { 5,  "cmd",     2, 0, 0, &s_blkCmdAddr },   /* 只写：CiA402 命令字 */
    { 6,  "lfr1",    2, 0, 0, &s_blkLfr1Addr },  /* 只写：频率给定（缺省通道，FreqSet 落此） */
    { 7,  "lfr",     2, 0, 0, &s_blkLfrAddr },   /* 只写：频率给定（现场可选通道，见文件头约定） */
    { 8,  "lfrd",    2, 0, 0, &s_blkLfrdAddr },  /* 只写：转速给定 */
    { 9,  "acc",     2, 0, 0, &s_blkAccAddr },   /* 只写：加速时间 */
    { 10, "dec",     2, 0, 0, &s_blkDecAddr }    /* 只写：减速时间 */
};

#define ATV61_BLOCK_COUNT ((int)(sizeof(s_atv61Blocks) / sizeof(s_atv61Blocks[0])))

/* ==================== 点声明 ==================== */

/** @brief 16 位无符号原码 1:1 直通（逐位等价旧通道无符号点）。 */
#define ATV61_DESC_NATIVE XIO_DESC_NUMDEN(XIoFormat_U16, 1, 1, 0)
/** @brief 0.1 定点（RFR/FRH/OTR/ULN/VBUS/LFR1：原生码 ÷10 = 工程值）。
 *  @note  [2026-12-06 标度根修] 旧链路的除法发生在**设备层**且是 double 除
 *         （XVfdDevice_rawToEngineering = raw/10.0 → 69 ⇒ 6.9）；第 4 代把
 *         除率收进数据描述后，NUMDEN 是**整数除**（69/10 = 6 向零取整），
 *         会把 0.1% 定点的分数位砍掉（xvfd-atv61「电机转矩 ≈6.9%」红的
 *         根因）⇒ 分数工程值必须用 **FactorOffset**（double 域，69×0.1 =
 *         6.9；编码侧 ioUnscale×10 后四舍五入，与旧 engineeringToRaw 同
 *         口径）。整除可达的量（状态字/故障码/电流等）保持 NATIVE。 */
#define ATV61_DESC_DIV10   XIO_DESC_FACTOR(XIoFormat_U16, 0.1, 0)
/** @brief 0.01 定点（ACC/DEC 加减速时间：原生码 ÷100 = 秒，double 域）。 */
#define ATV61_DESC_DIV100  XIO_DESC_FACTOR(XIoFormat_U16, 0.01, 0)

static const XIoPointSpec s_atv61Points[] = {
    /* role                    块   偏移  访问             描述                点名 */
    { XVfdRole_StatusWord,     0,  0, XIoAccess_Read,  ATV61_DESC_NATIVE, "ETA"  },
    { XVfdRole_OutputFreq,     0,  2, XIoAccess_Read,  ATV61_DESC_DIV10,  "RFR"  },
    { XVfdRole_SetFreq,        0,  4, XIoAccess_Read,  ATV61_DESC_DIV10,  "FRH"  },
    { XVfdRole_OutputCurrent,  0,  6, XIoAccess_Read,  ATV61_DESC_NATIVE, "LCR"  },
    { XVfdRole_Torque,         0,  8, XIoAccess_Read,  ATV61_DESC_DIV10,  "OTR"  },
    { XVfdRole_AuxStateWord,   0, 10, XIoAccess_Read,  ATV61_DESC_NATIVE, "ETI"  },
    { XVfdRole_MainsVoltage,   0, 12, XIoAccess_Read,  ATV61_DESC_DIV10,  "ULN"  },
    { XVfdRole_OutputVoltage,  0, 14, XIoAccess_Read,  ATV61_DESC_NATIVE, "UOP"  },
    { XVfdRole_DriveThermal,   0, 16, XIoAccess_Read,  ATV61_DESC_NATIVE, "THD"  },
    { XVfdRole_BusVoltage,     1,  0, XIoAccess_Read,  ATV61_DESC_DIV10,  "VBUS" },
    { XVfdRole_FaultCode,      2,  0, XIoAccess_Read,  ATV61_DESC_NATIVE, "LFT"  },
    { XVfdRole_SpeedRpm,       3,  0, XIoAccess_Read,  ATV61_DESC_NATIVE, "RFRD" },
    { XVfdRole_MotorThermal,   4,  0, XIoAccess_Read,  ATV61_DESC_NATIVE, "THR"  },
    { XVfdRole_CommandWord,    5,  0, XIoAccess_Write, ATV61_DESC_NATIVE, "CMD"  },
    /* 频率给定通道（XVfdAtv61.h 约定）：缺省 LFR1=8521（块 6）；现场用
     * LFR=8502 时把本行 m_blockId 改成 7（块 lfr），设备层零改动。
     * LFR1 是 0.1Hz 定点 ⇒ 点工程值 = Hz（描述 ÷10，写入由组编码还原）。 */
    { XVfdRole_FreqSet,        6,  0, XIoAccess_Write, ATV61_DESC_DIV10,  "LFR1" },
    { XVfdRole_SpeedSet,       8,  0, XIoAccess_Write, ATV61_DESC_NATIVE, "LFRD" },
    { XVfdRole_AccelTime,      9,  0, XIoAccess_Write, ATV61_DESC_DIV100, "ACC"  },
    { XVfdRole_DecelTime,     10,  0, XIoAccess_Write, ATV61_DESC_DIV100, "DEC"  }
};

#define ATV61_POINT_COUNT ((int)(sizeof(s_atv61Points) / sizeof(s_atv61Points[0])))

/* ==================== 声明表导出 ==================== */

static const XIoTable s_atv61Table = {
    "ATV61",
    s_atv61Blocks, ATV61_BLOCK_COUNT,
    s_atv61Points, ATV61_POINT_COUNT
};

/**
 * @brief 取 ATV61 走 Modbus 的声明表。
 * @return 静态常量声明表指针；不可释放。
 * @details 块布局说明：3201~3209 是手册连续段，一帧读回（块 0）；3243/7121/
 *          8604/9630 与它之间有地址空洞，各自单独成块（Modbus 一帧只能读
 *          连续地址）；只写区（CMD/LFR/LFR1/LFR/LFRD/ACC/DEC）周期为 0，
 *          不参与轮询。
 */
const XIoTable* XVfdAtv61_ioTable(void)
{
    return &s_atv61Table;
}

/**
 * @brief 取 ATV61 从站约束。
 * @return NULL：ATV61 无特殊从站约束——旧绑定表 m_protocol=NULL，本函数
 *         沿用同一口径：单帧读不限、无组边界（声明表已按连续段分块）、
 *         支持多寄存器写。装配层按旧约定对 NULL 不登记约束
 *         （XModbusLink_setUnitLimits(NULL) 同义 = 用 Hub 缺省）。
 */
const XVfdUnitProtocol* XVfdAtv61_unitProtocol(void)
{
    return NULL;
}

#endif /* XVFD_ON && XVFD_ATV61_ON */
