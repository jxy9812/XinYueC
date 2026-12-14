/**
 * @file       XVfdM512_Modbus.c
 * @brief      511M/512M/513M 系列的 **Modbus 声明表**（XIoTable：全部地址知识）。
 * @details    [2026-12-06 XIoData 第 4 代] 本文件承载 M512 在 Modbus 上的全部
 *             地址知识，是全框架里「地址 → 语义点」的唯一翻译处：
 *               - 块（XIoBlockSpec）= 旧的「通信组」：一帧能读的一段连续保持
 *                 寄存器（区/起始/个数在 XModbusBlockAddr），带采集周期与陈旧
 *                 基线。**块边界是手册条目**，不是地址连续性——1000H「通讯
 *                 设定值」与 1001H~1020H「运行/停机参数」地址相邻却分属两条
 *                 条目，一帧不得同时读；分块后这条手册约束天然满足。
 *               - 点（XIoPointSpec）= 旧的「点绑定」：role → 块内字节偏移 +
 *                 数据描述。旧实现读 int32 定点 raw ÷ div，数据描述按
 *                 XIO_DESC_NUMDEN(U16/S16, 1, div, 0) 逐位保持旧换算口径；
 *                 有符号点（16 位补码）用 S16。
 *               - 只写不可读的命令字区（1F00H 密码 / 1F01H 参数初始化 /
 *                 2000H~2004H 命令与强制）：周期为 0 的块（只写不轮询），
 *                 点 access = XIoAccess_Write。真机实测读它们只会回错误帧
 *                 （err=0x04/0x05），白赔超时窗口并触发从站退避。
 *               - 参数：参数块 = 手册**功能码组**（一条条目一块，16 块盖住
 *                 59 个参数），周期为 0（按需读写，零采集开销）；点
 *                 role = XVFD_PARAM_ROLE_BASE(128) + paramId，落在所在组块
 *                 的组内偏移上，值 = 原始码（XIO_DESC(U16/S16)，无标度——
 *                 界面按参数描述表的小数位自行换算，与
 *                 paramReadDone(paramId, raw) 口径一致）。组内未用的地址
 *                 不建点，但块整条盖住——从站侧「一帧读不得跨功能码组」
 *                 按**块边界**判，块短了会把手册允许的连读误判成跨组
 *                 （例：0xFC00 起读 12 字落在 PC.00~PC.15 这条 16 字条目
 *                 内，真机放行）。旧 m_addrRam「只改 RAM」变体不再表达。
 *               - 从站约束（XVfdM512_unitProtocol）：单帧读上限 12 字、
 *                 组边界不可跨（分块后天然满足）、只允许单寄存器写（FC06）。
 *
 *             [字节排布] Modbus 寄存器每格 2 字节、高字节在前（网络序），
 *             16 位量用 XIO_DESC(XIoFormat_U16/S16) 即大端，无需字节序宏。
 *
 *             [块与点如何对上] 一个语义点若与某个参数同址（如命令源选择
 *             P0.02 既是 XVfdRole_CommandSource 又是 paramId 1），两个点共用
 *             同一块的同一偏移：块按**地址**划分、点按**语义**声明，同一寄存
 *             器的两种语义视图互不冲突（链路对块只登记一次，读写共享）。
 *
 *             品牌主文件 XVfdM512.c 只剩语义（role/div/tag/caps），不含任何
 *             地址——这正是"换总线不换语义"的落点：将来接 EtherCAT，新增
 *             XVfdM512_EtherCAT.c 提供另一份声明表即可，主文件不动。
 *             手册依据：《511M/512M/513M 高性能矢量变频器使用说明书》
 *             2020-05-03 附录1（通信）。
 */
#include "XVfdM512.h"

#if XVFD_ON && XVFD_M512_ON

#include "XIoTable.h"
#include "XModbusLink.h"
#include "XVfdBind.h"

/* ========================================================================== */
/*                      块 id 编排（一张表内唯一、从 0 起连续）                */
/* ========================================================================== */

enum {
    M512_BLK_CMD_TELE = 0,   /**< 1000H~1008H：通讯设定值 + 快捷遥测 8 项 */
    M512_BLK_AI,             /**< 1009H~100BH：AI1~AI3 */
    M512_BLK_PID,            /**< 1010H~1013H：PID 设定/反馈/PLC 阶段/脉冲频率 */
    M512_BLK_RUN,            /**< 1019H~101BH：线速度/上电时间/运行时间 */
    M512_BLK_FREQ,           /**< 101FH~1020H：主频率X/辅频率Y 显示 */
    M512_BLK_STATE,          /**< 3000H：运行状态 */
    M512_BLK_MTMP,           /**< 7022H：U0.34 电机温度（U 组只取用到的这一址） */
    M512_BLK_FAULT,          /**< 8000H：变频器故障描述 */
    M512_BLK_PWD,            /**< 1F00H：用户密码校验（只写不可读） */
    M512_BLK_PINIT,          /**< 1F01H：参数初始化（只写不可读） */
    M512_BLK_CMDW,           /**< 2000H~2004H：命令字/DO 强制/AO1/AO2/FMP 强制（只写不可读） */
    M512_MAIN_BLOCK_COUNT,   /**< 主块数（参数组块紧随其后） */

    /* ---- 参数块 = 手册功能码组（一条条目一块，块边界即组边界） ----
     * [2026-12-06 根修] 此前每个参数各占一块（1 字），把 0xFC00~0xFC0F
     * 这条**手册条目**（PC.00~PC.15 多段指令）拆成了 16 个 1 字块——从站
     * 侧「一帧读不得跨功能码组」按**块**判（xvfdM512CheckRequest），拆散
     * 后手册允许的「0xFC00 起读 12 字」被判成跨组拒绝。块边界是手册条目
     * 而非「用到的地址」：参数组块按旧通信组表逐条还原，块内空洞（如
     * P0.09/P0.11/P0.13 未用）不建点，读组规划由 Hub 按单帧上限再切帧。 */
    M512_BLK_PG_P0X01 = M512_MAIN_BLOCK_COUNT, /**< F001H~F004H：P0.01~P0.04（显式锚定：块 id 从主块数起连续） */
    M512_BLK_PG_P0X08,       /**< F008H~F00FH：P0.08~P0.15 */
    M512_BLK_PG_P0X11,       /**< F011H~F013H：P0.17~P0.19 */
    M512_BLK_PG_P0X16,       /**< F016H：P0.22 */
    M512_BLK_PG_P0X19,       /**< F019H：P0.25 */
    M512_BLK_PG_P0X1B,       /**< F01BH~F01CH：P0.27~P0.28 */
    M512_BLK_PG_P1X00,       /**< F100H~F105H：P1.00~P1.05 */
    M512_BLK_PG_P9X00,       /**< F900H~F901H：P9.00~P9.01 */
    M512_BLK_PG_P9X09,       /**< F909H：P9.09 */
    M512_BLK_PG_P8X00,       /**< F800H~F802H：P8.00~P8.02 */
    M512_BLK_PG_PAX00,       /**< FA00H~FA04H：PA.00~PA.04 */
    M512_BLK_PG_PCX00,       /**< FC00H~FC0FH：PC.00~PC.15 多段指令（16 字一条） */
    M512_BLK_PG_PDX00,       /**< FD00H~FD05H：Pd.00~Pd.05 */
    M512_BLK_PG_PPX00,       /**< FF00H~FF01H：PP.00~PP.01 */
    M512_BLK_PG_AX001,       /**< A001H：A0.01 */
    M512_BLK_PG_AX003,       /**< A003H：A0.03 */
    M512_PARAM_GROUP_COUNT_ENUM /**< 参数组块枚举末值（接续主块计数；差值=组数，本值=总块数） */
};

/** @brief 参数条数（与 XVfdM512_paramDescs 同长；参数点落在参数组块上）。 */
#define M512_PARAM_COUNT        59
/** @brief 参数组块数（枚举接续主块计数，差值即组数）。 */
#define M512_PARAM_GROUP_COUNT  (M512_PARAM_GROUP_COUNT_ENUM - M512_MAIN_BLOCK_COUNT)

/* ==================== 采集周期与陈旧基线 ====================
 * 周期取现场 HSF 总线拍长口径（200ms）；实际刷新周期由链路按总线轮转
 * 如实回报（BlockPeriod 槽），通道组按「max(基线, 实际周期 x 3)」判陈旧，
 * 基线取旧装配层对变频器的缺省值（HSF_VFD_STALE_MS = 3000ms）。
 * 只写块与参数块周期为 0：不参与轮询，只在显式读/写时访问，stale 基线
 * 留 0（不周期采集的块不按时间判陈旧）。 */
#define M512_POLL_MS    200u
#define M512_STALE_MS   3000u

/* ========================================================================== */
/*                      块的原生地址（Modbus 保持寄存器区）                    */
/* ========================================================================== */

/* 本系列只支持 FC03（读）与 FC06（写），全部地址都在保持寄存器区。 */
#define M512_AREA_HR  ((uint8_t)XModbusHoldingRegisters)

/* 主块地址（下标 = 块 id，与 s_m512Blocks 前段一一对应；条目顺序必须与
 * M512_BLK_* 枚举一致——STATE/MTMP/FAULT 在前、只写三块在后）。 */
static const XModbusBlockAddr s_m512BlockAddr[] = {
    /* [2026-11-04 实机口径] 本机只接受从 0x1000 起的连读窗口：从 0x1001 起
     * 连读会被静默返回全 0，故组起点前移一位，把 0x1000（通讯设定值，
     * 可读回）一并纳入读窗（9 字 = 18 字节）。 */
    { M512_AREA_HR, XVfdM512_AddrFreqSet,    9 },  /* 1000H~1008H 给定/频率/母线/电压/电流/功率/转矩/DI/DO */
    { M512_AREA_HR, XVfdM512_AddrTelemetry + 8,  3 },  /* 1009H~100BH AI1~AI3 */
    { M512_AREA_HR, XVfdM512_AddrTelemetry + 15, 4 },  /* 1010H~1013H PID设定/反馈/PLC阶段/脉冲频率 */
    { M512_AREA_HR, XVfdM512_AddrTelemetry + 24, 3 },  /* 1019H~101BH 线速度/上电时间/运行时间 */
    { M512_AREA_HR, XVfdM512_AddrTelemetry + 30, 2 },  /* 101FH~1020H 主频率X/辅频率Y 显示（辅频率暂无语义点） */
    { M512_AREA_HR, XVfdM512_AddrRunState,   1 },  /* 3000H 变频器运行状态 */
    { M512_AREA_HR, XVfdM512_AddrMonitorBase + 34, 1 },  /* U0.34 电机温度 */
    { M512_AREA_HR, XVfdM512_AddrFault,      1 },  /* 8000H 变频器故障描述 */
    /* 以下三块在从站侧可写不可读（读 1F00H/2000H 回错误帧 err=0x04/0x05，
     * 1F01H 虽可读但那是"上次写入值"读它无意义）：周期 0 只写不轮询。 */
    { M512_AREA_HR, XVfdM512_AddrPassword,   1 },  /* 1F00H 用户密码校验 */
    { M512_AREA_HR, XVfdM512_AddrParamInit,  1 },  /* 1F01H 参数初始化 */
    { M512_AREA_HR, XVfdM512_AddrCmdWord,    5 }   /* 2000H~2004H 命令/DO强制/AO1/AO2/FMP强制 */
};

/* 参数组块地址（下标 = M512_BLK_PG_* 序，与 s_m512Blocks 参数段一一对应；
 * 起址/字数 = 手册附录1 的功能码组条目，与旧通信组表逐条一致——组内未用
 * 地址不建点，但块要整条盖住：从站侧「一帧读不得跨功能码组」按块边界
 * 判（xvfdM512CheckRequest），块短了会把手册允许的连读误判成跨组）。
 * 无专用宏的地址写字面量并注明参数号。 */
static const XModbusBlockAddr s_m512ParamGroupAddr[] = {
    { M512_AREA_HR, XVfdM512_AddrControlMode,    4 },  /* F001H~F004H P0.01~P0.04 */
    { M512_AREA_HR, XVfdM512_AddrPresetFreq,     8 },  /* F008H~F00FH P0.08~P0.15 */
    { M512_AREA_HR, XVfdM512_AddrAccelTime,      3 },  /* F011H~F013H P0.17~P0.19 */
    { M512_AREA_HR, 0xF016, 1 },  /* F016H P0.22 频率指令分辨率 */
    { M512_AREA_HR, 0xF019, 1 },  /* F019H P0.25 加减速时间基准频率 */
    { M512_AREA_HR, 0xF01B, 2 },  /* F01BH~F01CH P0.27~P0.28 */
    { M512_AREA_HR, 0xF100, 6 },  /* F100H~F105H P1.00~P1.05 电机参数 */
    { M512_AREA_HR, 0xF900, 2 },  /* F900H~F901H P9.00~P9.01 电机过载保护 */
    { M512_AREA_HR, 0xF909, 1 },  /* F909H P9.09 故障自动复位次数 */
    { M512_AREA_HR, XVfdM512_AddrJogFreq,   3 },  /* F800H~F802H P8.00~P8.02 点动 */
    { M512_AREA_HR, XVfdM512_AddrPidSource, 5 },  /* FA00H~FA04H PA.00~PA.04 PID */
    { M512_AREA_HR, XVfdM512_AddrPresetBase, XVfdM512_AddrPresetCount },  /* FC00H~FC0FH PC.00~PC.15 多段指令（16 字一条） */
    { M512_AREA_HR, XVfdM512_AddrBaudRate,   6 },  /* FD00H~FD05H Pd.00~Pd.05 通信参数 */
    { M512_AREA_HR, XVfdM512_AddrUserPassword, 2 },  /* FF00H~FF01H PP.00~PP.01 */
    { M512_AREA_HR, 0xA001, 1 },  /* A001H A0.01 转矩设定源 */
    { M512_AREA_HR, 0xA003, 1 }   /* A003H A0.03 转矩数字设定 */
};

/* ========================================================================== */
/*                      块声明（旧的「通信组」表）                            */
/* ========================================================================== */

/* 字节数 = 寄存器数 x 2（寄存器区每格 2 字节）。 */
static const XIoBlockSpec s_m512Blocks[] = {
    /* id                     name        byteLen  periodMs      staleMs      native */
    { M512_BLK_CMD_TELE,      "cmd+tele", 18,      M512_POLL_MS, M512_STALE_MS, &s_m512BlockAddr[0] },
    { M512_BLK_AI,            "ai",        6,      M512_POLL_MS, M512_STALE_MS, &s_m512BlockAddr[1] },
    { M512_BLK_PID,           "pid",       8,      M512_POLL_MS, M512_STALE_MS, &s_m512BlockAddr[2] },
    { M512_BLK_RUN,           "run",       6,      M512_POLL_MS, M512_STALE_MS, &s_m512BlockAddr[3] },
    { M512_BLK_FREQ,          "freq",      4,      M512_POLL_MS, M512_STALE_MS, &s_m512BlockAddr[4] },
    { M512_BLK_STATE,         "state",     2,      M512_POLL_MS, M512_STALE_MS, &s_m512BlockAddr[5] },
    { M512_BLK_MTMP,          "mtmp",      2,      M512_POLL_MS, M512_STALE_MS, &s_m512BlockAddr[6] },
    { M512_BLK_FAULT,         "fault",     2,      M512_POLL_MS, M512_STALE_MS, &s_m512BlockAddr[7] },
    { M512_BLK_PWD,           "pwd",       2,      0,            0,             &s_m512BlockAddr[8] },
    { M512_BLK_PINIT,         "pinit",     2,      0,            0,             &s_m512BlockAddr[9] },
    { M512_BLK_CMDW,          "cmdw",     10,      0,            0,             &s_m512BlockAddr[10] },
    /* 参数组块：一条手册功能码组一块（块边界=组边界，见枚举处根修注）。
     * **周期一律 0**（按需读写、不参与轮询）——这是旧通道的实测口径：
     * HEAD 版 harness 对参数点走 xvfdHarnessMountParam 惰性建段（只在
     * readParam/writeParam 时才建），且文件头注释明写「组段按需建：全量
     * 建段会让读帧数暴涨（读帧越多，总线占用越大、写应答越容易被读
     * 挤掉）」。承载语义点（命令源/频率源）的 P0.01~04 组**参与轮询**
     * （[2026-12-08 根修] 设备层的写前闸 m512CheckSource 要读
     * FreqSource/CommandSource 的当前值：块不轮询 ⇒ 点永远无值 ⇒
     * fail-closed 把 setFrequency/start 全拒掉——bus485 测试「站1 发起
     * 25.0Hz」即此因。4 字寄存器块，一拍一帧，代价可忽略）。其余参数组
     * 块保持按需读写、不参与轮询。 */
    { M512_BLK_PG_P0X01, "P0.01~04", 8,  M512_POLL_MS, M512_STALE_MS, &s_m512ParamGroupAddr[0]  },
    { M512_BLK_PG_P0X08, "P0.08~15", 16, 0, 0, &s_m512ParamGroupAddr[1]  },
    { M512_BLK_PG_P0X11, "P0.17~19", 6,  0, 0, &s_m512ParamGroupAddr[2]  },
    { M512_BLK_PG_P0X16, "P0.22",    2,  0, 0, &s_m512ParamGroupAddr[3]  },
    { M512_BLK_PG_P0X19, "P0.25",    2,  0, 0, &s_m512ParamGroupAddr[4]  },
    { M512_BLK_PG_P0X1B, "P0.27~28", 4,  0, 0, &s_m512ParamGroupAddr[5]  },
    { M512_BLK_PG_P1X00, "P1.00~05", 12, 0, 0, &s_m512ParamGroupAddr[6]  },
    { M512_BLK_PG_P9X00, "P9.00~01", 4,  0, 0, &s_m512ParamGroupAddr[7]  },
    { M512_BLK_PG_P9X09, "P9.09",    2,  0, 0, &s_m512ParamGroupAddr[8]  },
    { M512_BLK_PG_P8X00, "P8.00~02", 6,  0, 0, &s_m512ParamGroupAddr[9]  },
    { M512_BLK_PG_PAX00, "PA.00~04", 10, M512_POLL_MS, M512_STALE_MS, &s_m512ParamGroupAddr[10] },
    { M512_BLK_PG_PCX00, "PC.00~15", 32, 0, 0, &s_m512ParamGroupAddr[11] },
    { M512_BLK_PG_PDX00, "Pd.00~05", 12, 0, 0, &s_m512ParamGroupAddr[12] },
    { M512_BLK_PG_PPX00, "PP.00~01", 4,  0, 0, &s_m512ParamGroupAddr[13] },
    { M512_BLK_PG_AX001, "A0.01",    2,  0, 0, &s_m512ParamGroupAddr[14] },
    { M512_BLK_PG_AX003, "A0.03",    2,  0, 0, &s_m512ParamGroupAddr[15] }
};

/* ========================================================================== */
/*                      点声明（role → 块内字节偏移 + 数据描述）              */
/* ========================================================================== */

/** @brief 语义点条数（须与 XVfdM512.c 的 s_m512Specs 行数一致，人工核对）。 */
#define M512_SPEC_POINT_COUNT   38
/** @brief 总点数 = 语义点 + 参数点。 */
#define M512_POINT_COUNT        (M512_SPEC_POINT_COUNT + M512_PARAM_COUNT)
/** @brief 总块数 = 主块 + 参数块。 */
#define M512_BLOCK_COUNT        (M512_MAIN_BLOCK_COUNT + M512_PARAM_GROUP_COUNT)

/* 数据描述口径：旧通道把点值读成 int32 定点 raw 再由设备层按除率换算；
 * 第 4 代把换算收进数据描述（工程值 = raw x num / den + offset，向零取整），
 * num=1、den=div 即逐位等价旧口径。有符号点（16 位补码）用 S16。
 * 参数点按主会话定案「值 = 原始码」，一律无标度。 */
#define M512_DESC_U16(div)  XIO_DESC_NUMDEN(XIoFormat_U16, 1, (div), 0)
#define M512_DESC_S16(div)  XIO_DESC_NUMDEN(XIoFormat_S16, 1, (div), 0)
#define M512_DESC_RAW_U16   XIO_DESC(XIoFormat_U16)
#define M512_DESC_RAW_S16   XIO_DESC(XIoFormat_S16)

/* 语义点（前 38 条，与 XVfdM512.c 的 s_m512Specs 一一对应：role/div/tag 三列
 * 同值；type/signed 两列分别由 access 与 desc 的 S16 表达）。
 * 参数区可读可写的语义点（命令源/频率源/PID 源/加减速/多段速/最大频率等）
 * 与同址参数点共用参数块：块按地址划分，点按语义声明，互不冲突。 */
static const XIoPointSpec s_m512Points[] = {
    /* ---- 读块：通讯设定值 + 快捷遥测（1000H~1008H；offset = 寄存器序 x 2） ---- */
    /* 1000H 通讯设定值可读回（实机口径，见块地址注释），故为可读写点；
     * 它是 16 位补码（-10000~+10000 = +/-100.00%），desc 必须用 S16，
     * 否则无符号钳位会把反转给的负频率写成 0。 */
    { XVfdRole_FreqSet,        M512_BLK_CMD_TELE,  0, XIoAccess_ReadWrite, M512_DESC_S16(100), "FREQ%" },
    { XVfdRole_OutputFreq,     M512_BLK_CMD_TELE,  2, XIoAccess_Read,      M512_DESC_U16(100), "RFR"   },
    { XVfdRole_BusVoltage,     M512_BLK_CMD_TELE,  4, XIoAccess_Read,      M512_DESC_U16(10),  "VBUS"  },
    { XVfdRole_OutputVoltage,  M512_BLK_CMD_TELE,  6, XIoAccess_Read,      M512_DESC_U16(1),   "UOP"   },
    { XVfdRole_OutputCurrent,  M512_BLK_CMD_TELE,  8, XIoAccess_Read,      M512_DESC_U16(100), "LCR"   },
    { XVfdRole_OutputPower,    M512_BLK_CMD_TELE, 10, XIoAccess_Read,      M512_DESC_U16(10),  "OPR"   },
    { XVfdRole_Torque,         M512_BLK_CMD_TELE, 12, XIoAccess_Read,      M512_DESC_U16(10),  "OTR"   },
    { XVfdRole_DiBits,         M512_BLK_CMD_TELE, 14, XIoAccess_Read,      M512_DESC_U16(1),   "DI"    },
    { XVfdRole_DoBits,         M512_BLK_CMD_TELE, 16, XIoAccess_Read,      M512_DESC_U16(1),   "DO"    },
    /* ---- 读块：AI1~AI3（1009H~100BH） ---- */
    { XVfdRole_Ai1,            M512_BLK_AI, 0, XIoAccess_Read, M512_DESC_U16(100), "AI1" },
    { XVfdRole_Ai2,            M512_BLK_AI, 2, XIoAccess_Read, M512_DESC_U16(100), "AI2" },
    { XVfdRole_Ai3,            M512_BLK_AI, 4, XIoAccess_Read, M512_DESC_U16(100), "AI3" },
    /* ---- 读块：PID/PLC/脉冲（1010H~1013H） ---- */
    { XVfdRole_PidSetpoint,    M512_BLK_PID, 0, XIoAccess_Read, M512_DESC_U16(1), "PIDS"  },
    { XVfdRole_PidFeedback,    M512_BLK_PID, 2, XIoAccess_Read, M512_DESC_U16(1), "PIDF"  },
    { XVfdRole_PlcStep,        M512_BLK_PID, 4, XIoAccess_Read, M512_DESC_U16(1), "PLC"   },
    /* 1013H 单位是 1Hz（附录1 停机/运行参数表），不是 0.01kHz。 */
    { XVfdRole_PulseFreq,      M512_BLK_PID, 6, XIoAccess_Read, M512_DESC_U16(1), "PULSE" },
    /* ---- 读块：线速度/上电时间/运行时间（1019H~101BH） ---- */
    { XVfdRole_LoadSpeed,      M512_BLK_RUN, 0, XIoAccess_Read, M512_DESC_U16(1),   "LOAD" },
    { XVfdRole_PowerOnHours,   M512_BLK_RUN, 2, XIoAccess_Read, M512_DESC_U16(60),  "PON"  },
    { XVfdRole_RunHours,       M512_BLK_RUN, 4, XIoAccess_Read, M512_DESC_U16(600), "RUN"  },
    /* ---- 读块：主频率X 显示（101FH~1020H；辅频率Y 暂无语义点） ---- */
    { XVfdRole_SetFreq,        M512_BLK_FREQ, 0, XIoAccess_Read, M512_DESC_U16(10), "FRQ" },
    /* ---- 读块：运行状态 / 电机温度 / 故障码 ---- */
    { XVfdRole_StatusWord,     M512_BLK_STATE, 0, XIoAccess_Read, M512_DESC_U16(1), "STATE" },
    { XVfdRole_MotorTemp,      M512_BLK_MTMP,  0, XIoAccess_Read, M512_DESC_U16(1), "MTMP"  },
    { XVfdRole_FaultCode,      M512_BLK_FAULT, 0, XIoAccess_Read, M512_DESC_U16(1), "FAULT" },
    /* ---- 只写块：密码 / 参数初始化 / 命令字与强制（周期 0，只写不轮询） ---- */
    { XVfdRole_Password,       M512_BLK_PWD,   0, XIoAccess_Write, M512_DESC_RAW_U16, "PWD"   },
    { XVfdRole_ParamInit,      M512_BLK_PINIT, 0, XIoAccess_Write, M512_DESC_RAW_U16, "PINIT" },
    { XVfdRole_CommandWord,    M512_BLK_CMDW,  0, XIoAccess_Write, M512_DESC_RAW_U16, "CMD"   },
    { XVfdRole_DoForce,        M512_BLK_CMDW,  2, XIoAccess_Write, M512_DESC_RAW_U16, "DOF"   },
    { XVfdRole_AoForce,        M512_BLK_CMDW,  4, XIoAccess_Write, M512_DESC_RAW_U16, "AOF1"  },
    { XVfdRole_AoForce2,       M512_BLK_CMDW,  6, XIoAccess_Write, M512_DESC_RAW_U16, "AOF2"  },
    { XVfdRole_PulseForce,     M512_BLK_CMDW,  8, XIoAccess_Write, M512_DESC_RAW_U16, "PULOF" },
    /* ---- 参数块上的语义点（与同址参数点共用块；参数区可读可写） ---- */
    /* [2026-12-06 参数组块根修] 语义点与同址参数点共用**参数组块**：块 =
     * 手册功能码组（一条条目一块），点按组内字节偏移声明（offset =
     * (寄存器地址 - 组起址) x 2）。 */
    { XVfdRole_CommandSource,  M512_BLK_PG_P0X01, 2, XIoAccess_ReadWrite, M512_DESC_RAW_U16,  "CMDSRC" },
    { XVfdRole_FreqSource,     M512_BLK_PG_P0X01, 4, XIoAccess_ReadWrite, M512_DESC_RAW_U16,  "FRQSRC" },
    { XVfdRole_MaxFreq,        M512_BLK_PG_P0X08, 4, XIoAccess_ReadWrite, M512_DESC_U16(10),  "MAXF"   },
    { XVfdRole_AccelTime,      M512_BLK_PG_P0X11, 0, XIoAccess_ReadWrite, M512_DESC_U16(10),  "ACC"    },
    { XVfdRole_DecelTime,      M512_BLK_PG_P0X11, 2, XIoAccess_ReadWrite, M512_DESC_U16(10),  "DEC"    },
    { XVfdRole_PidSource,      M512_BLK_PG_PAX00, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16,  "PIDSRC" },
    { XVfdRole_PidTarget,      M512_BLK_PG_PAX00, 2, XIoAccess_ReadWrite, M512_DESC_RAW_U16,  "PA01"   },
    /* PC.00 多段指令同样是 +/-100% 的补码量（desc 用 S16）。 */
    { XVfdRole_PresetSpeed,    M512_BLK_PG_PCX00, 0, XIoAccess_ReadWrite, M512_DESC_S16(100), "PC00"   },
    /* ---- 参数点：role = 128 + paramId，值 = 原始码（无标度）；落在本参数
     * 所在的手册功能码组块上（offset = (地址 - 组起址) x 2）。有符号组 =
     * 手册设定范围含负值（PC.00~PC.15 与 A0.03）⇒ S16 补码。 ---- */
    { XVFD_PARAM_ROLE_BASE + 0,            M512_BLK_PG_P0X01, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.01" },
    { XVFD_PARAM_ROLE_BASE + 1,            M512_BLK_PG_P0X01, 2, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.02" },
    { XVFD_PARAM_ROLE_BASE + 2,            M512_BLK_PG_P0X01, 4, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.03" },
    { XVFD_PARAM_ROLE_BASE + 3,            M512_BLK_PG_P0X01, 6, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.04" },
    { XVFD_PARAM_ROLE_BASE + 4,            M512_BLK_PG_P0X08, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.08" },
    { XVFD_PARAM_ROLE_BASE + 5,            M512_BLK_PG_P0X08, 4, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.10" },
    { XVFD_PARAM_ROLE_BASE + 6,            M512_BLK_PG_P0X08, 8, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.12" },
    { XVFD_PARAM_ROLE_BASE + 7,            M512_BLK_PG_P0X08, 12, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.14" },
    { XVFD_PARAM_ROLE_BASE + 8,            M512_BLK_PG_P0X08, 14, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.15" },
    { XVFD_PARAM_ROLE_BASE + 9,            M512_BLK_PG_P0X11, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.17" },
    { XVFD_PARAM_ROLE_BASE + 10,           M512_BLK_PG_P0X11, 2, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.18" },
    { XVFD_PARAM_ROLE_BASE + 11,           M512_BLK_PG_P0X11, 4, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.19" },
    { XVFD_PARAM_ROLE_BASE + 12,           M512_BLK_PG_P0X16, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.22" },
    { XVFD_PARAM_ROLE_BASE + 13,           M512_BLK_PG_P0X19, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.25" },
    { XVFD_PARAM_ROLE_BASE + 14,           M512_BLK_PG_P0X1B, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.27" },
    { XVFD_PARAM_ROLE_BASE + 15,           M512_BLK_PG_P0X1B, 2, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.28" },
    { XVFD_PARAM_ROLE_BASE + 16,           M512_BLK_PG_P1X00, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P1.00" },
    { XVFD_PARAM_ROLE_BASE + 17,           M512_BLK_PG_P1X00, 2, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P1.01" },
    { XVFD_PARAM_ROLE_BASE + 18,           M512_BLK_PG_P1X00, 4, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P1.02" },
    { XVFD_PARAM_ROLE_BASE + 19,           M512_BLK_PG_P1X00, 6, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P1.03" },
    { XVFD_PARAM_ROLE_BASE + 20,           M512_BLK_PG_P1X00, 8, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P1.04" },
    { XVFD_PARAM_ROLE_BASE + 21,           M512_BLK_PG_P1X00, 10, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P1.05" },
    { XVFD_PARAM_ROLE_BASE + 22,           M512_BLK_PG_P9X00, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P9.00" },
    { XVFD_PARAM_ROLE_BASE + 23,           M512_BLK_PG_P9X00, 2, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P9.01" },
    { XVFD_PARAM_ROLE_BASE + 24,           M512_BLK_PG_P9X09, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P9.09" },
    { XVFD_PARAM_ROLE_BASE + 25,           M512_BLK_PG_P8X00, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P8.00" },
    { XVFD_PARAM_ROLE_BASE + 26,           M512_BLK_PG_P8X00, 2, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P8.01" },
    { XVFD_PARAM_ROLE_BASE + 27,           M512_BLK_PG_P8X00, 4, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P8.02" },
    { XVFD_PARAM_ROLE_BASE + 28,           M512_BLK_PG_PAX00, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "PA.00" },
    { XVFD_PARAM_ROLE_BASE + 29,           M512_BLK_PG_PAX00, 2, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "PA.01" },
    { XVFD_PARAM_ROLE_BASE + 30,           M512_BLK_PG_PAX00, 4, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "PA.02" },
    { XVFD_PARAM_ROLE_BASE + 31,           M512_BLK_PG_PAX00, 6, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "PA.03" },
    { XVFD_PARAM_ROLE_BASE + 32,           M512_BLK_PG_PAX00, 8, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "PA.04" },
    { XVFD_PARAM_ROLE_BASE + 33,           M512_BLK_PG_PCX00, 0, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.00" },
    { XVFD_PARAM_ROLE_BASE + 34,           M512_BLK_PG_PCX00, 2, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.01" },
    { XVFD_PARAM_ROLE_BASE + 35,           M512_BLK_PG_PCX00, 4, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.02" },
    { XVFD_PARAM_ROLE_BASE + 36,           M512_BLK_PG_PCX00, 6, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.03" },
    { XVFD_PARAM_ROLE_BASE + 37,           M512_BLK_PG_PCX00, 8, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.04" },
    { XVFD_PARAM_ROLE_BASE + 38,           M512_BLK_PG_PCX00, 10, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.05" },
    { XVFD_PARAM_ROLE_BASE + 39,           M512_BLK_PG_PCX00, 12, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.06" },
    { XVFD_PARAM_ROLE_BASE + 40,           M512_BLK_PG_PCX00, 14, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.07" },
    { XVFD_PARAM_ROLE_BASE + 41,           M512_BLK_PG_PCX00, 16, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.08" },
    { XVFD_PARAM_ROLE_BASE + 42,           M512_BLK_PG_PCX00, 18, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.09" },
    { XVFD_PARAM_ROLE_BASE + 43,           M512_BLK_PG_PCX00, 20, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.10" },
    { XVFD_PARAM_ROLE_BASE + 44,           M512_BLK_PG_PCX00, 22, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.11" },
    { XVFD_PARAM_ROLE_BASE + 45,           M512_BLK_PG_PCX00, 24, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.12" },
    { XVFD_PARAM_ROLE_BASE + 46,           M512_BLK_PG_PCX00, 26, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.13" },
    { XVFD_PARAM_ROLE_BASE + 47,           M512_BLK_PG_PCX00, 28, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.14" },
    { XVFD_PARAM_ROLE_BASE + 48,           M512_BLK_PG_PCX00, 30, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "PC.15" },
    { XVFD_PARAM_ROLE_BASE + 49,           M512_BLK_PG_PDX00, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "Pd.00" },
    { XVFD_PARAM_ROLE_BASE + 50,           M512_BLK_PG_PDX00, 2, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "Pd.01" },
    { XVFD_PARAM_ROLE_BASE + 51,           M512_BLK_PG_PDX00, 4, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "Pd.02" },
    { XVFD_PARAM_ROLE_BASE + 52,           M512_BLK_PG_PDX00, 6, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "Pd.03" },
    { XVFD_PARAM_ROLE_BASE + 53,           M512_BLK_PG_PDX00, 8, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "Pd.04" },
    { XVFD_PARAM_ROLE_BASE + 54,           M512_BLK_PG_PDX00, 10, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "Pd.05" },
    { XVFD_PARAM_ROLE_BASE + 55,           M512_BLK_PG_PPX00, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "PP.00" },
    { XVFD_PARAM_ROLE_BASE + 56,           M512_BLK_PG_PPX00, 2, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "PP.01" },
    { XVFD_PARAM_ROLE_BASE + 57,           M512_BLK_PG_AX001, 0, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "A0.01" },
    { XVFD_PARAM_ROLE_BASE + 58,           M512_BLK_PG_AX003, 0, XIoAccess_ReadWrite, M512_DESC_RAW_S16, "A0.03" }
};

/* ========================================================================== */
/*                      编译期自检（MSVC C 模式无 _Static_assert，             */
/*                      用负数组长度 typedef：条数对不上立即编译失败）         */
/* ========================================================================== */

typedef char M512MainAddrCountCheck[
    (int)(sizeof(s_m512BlockAddr) / sizeof(s_m512BlockAddr[0])) == M512_MAIN_BLOCK_COUNT ? 1 : -1];
typedef char M512ParamGroupAddrCountCheck[
    (int)(sizeof(s_m512ParamGroupAddr) / sizeof(s_m512ParamGroupAddr[0]))
        == (M512_PARAM_GROUP_COUNT_ENUM - M512_MAIN_BLOCK_COUNT) ? 1 : -1];
typedef char M512BlockCountCheck[
    (int)(sizeof(s_m512Blocks) / sizeof(s_m512Blocks[0])) == M512_BLOCK_COUNT ? 1 : -1];
typedef char M512PointCountCheck[
    (int)(sizeof(s_m512Points) / sizeof(s_m512Points[0])) == M512_POINT_COUNT ? 1 : -1];
/* 块 id 必须落在通道组容量内（XIO_BLOCK_CAP），否则装配期必然拒绝。 */
typedef char M512BlockCapCheck[
    M512_BLOCK_COUNT <= XIO_BLOCK_CAP ? 1 : -1];
/* 参数 role 上限必须落在点容量内（XIO_POINT_CAP）。 */
typedef char M512PointCapCheck[
    (XVFD_PARAM_ROLE_BASE + M512_PARAM_COUNT) <= XIO_POINT_CAP ? 1 : -1];

/* ========================================================================== */
/*                      从站协议约束                                          */
/* ========================================================================== */

/* 附录1：只支持 FC03（读）与 FC06（写）；单次读 n 最大 12；一帧读不得跨过
 * 本功能码组的最后一个功能码（分块后天然满足）。 */
static const XVfdUnitProtocol s_m512Protocol = {
    XVfdM512_MaxReadRegisters,   /* 单帧读上限 12 字 */
    true,                        /* 组边界为读帧硬边界 */
    true                         /* 只允许单寄存器写（FC06） */
};

/* ========================================================================== */
/*                      声明表与导出                                          */
/* ========================================================================== */

/* 全静态 const：内容编译期齐备，直接导出（无需运行期惰性填充）。 */
static const XIoTable s_m512Table = {
    "511M/512M/513M",
    s_m512Blocks, M512_BLOCK_COUNT,
    s_m512Points, M512_POINT_COUNT
};

/**
 * @brief 取 M512 走 Modbus 的声明表。
 * @return 静态常量声明表指针；不可释放。
 */
const XIoTable* XVfdM512_ioTable(void)
{
    return &s_m512Table;
}

/**
 * @brief 取 M512 从站约束（单帧读上限、只允许单寄存器写）。
 * @return 静态常量；不可释放。
 */
const XVfdUnitProtocol* XVfdM512_unitProtocol(void)
{
    return &s_m512Protocol;
}

#endif /* XVFD_ON && XVFD_M512_ON */
