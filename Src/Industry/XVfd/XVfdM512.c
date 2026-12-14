/**
 * @file       XVfdM512.c
 * @brief      511M/512M/513M 系列变频器子类实现（通道点驱动）。
 * @details    [2026-11-02 分层收口] 本文件只含**语义知识**：点规格表（role/div/
 *             tag/caps 四列）、参数描述表、故障表、命令码表、状态/故障解码、
 *             命令字编码、频率百分比换算（P0.10 基准）与通讯通道前置检查。
 *             [2026-12-06 XIoData 第 4 代] 点规格表不再带点类型与符号位：
 *             原生编码（类型、符号、除率）与地址都在品牌声明表
 *             XVfdM512_Modbus.c（XVfdM512_ioTable，XIoTable）的数据描述里，
 *             设备层从通道点读到的已经是工程值。换总线只换那份声明表。
 *             数据进/控制出一律经基类
 *             （XVfdDevice_readRole/writeRole/actionWrite）下沉到通道点。
 *             手册依据：《511M/512M/513M 高性能矢量变频器使用说明书》
 *             2020-05-03 附录1（通信）+ 第三/四/五章（参数与故障）。
 */
#include "XVfdM512.h"
#include "XMemory.h"
#if XVFD_ON
#if XVFD_M512_ON

#include "XVfdDevice_Protected.h"
#include "XVfdCommandEnum_Protected.h"
#include <string.h>

/* ==================== 通信组说明 ====================
 * [2026-12-06 XIoData 第 4 代] 旧的「通信组表」已由品牌声明表取代：
 * 块 = 一帧能读的连续寄存器段（含原生地址与采集周期），随 XVfdM512_ioTable()
 * 导出（XVfdM512_Modbus.c）。块边界是**手册条目**，不是地址连续性——
 * 1000H「通讯设定值」与 1001H~1020H「运行/停机参数」地址相邻却分属两条
 * 条目，一帧不得同时读；每条只覆盖「本实现实际用到的连续子区间」，手册
 * 未印的空洞地址一律不映射、不读。 */

/* ==================== 点规格表 ====================
 * 只承载语义：role / div（原生单位除率说明，仅供界面提示）/ tag / caps。
 * 原生编码（类型、符号、除率）与地址都在品牌声明表（XIoTable）的数据
 * 描述里，与语义点表三列（role/div/tag）一一对应——改本表行数必须同步
 * XVfdM512_Modbus.c 的 s_m512Points（M512_SPEC_POINT_COUNT）。 */

static const XVfdPointSpec s_m512Specs[] = {
    /* role                    div  tag                                caps */
    /* ---- 读点（遥测） ---- */
    { XVfdRole_StatusWord,      1, "STATE", 0 },
    { XVfdRole_FaultCode,       1, "FAULT", 0 },
    /* [单位口径 2026-11-10 板端实机复测定案——0x1001 = 0.01Hz（÷100）]
     * 本条曾是「÷10」，依据是旧实测定标文档里的一句「写 0x1000=2000 ⇒
     * 面板 10Hz、0x1001=100」。2026-11-10 在板端 hd-rk3568 上对**真机**
     * 复测（现场变频器实跑，非模拟）：
     *   · 给定 9720（97.2% ⇒ 48.6Hz）→ 0x1001 raw = **4860**；
     *   · 给定 2000（20%  ⇒ 10.0Hz）→ 稳态后 0x1001 raw = **1000**。
     * 两点都精确等于 Hz×100 ⇒ 刻度是 **÷100**（0.01Hz），旧文档那句
     * 「0x1001=100」是**漏了一个 0**（10.0Hz 的 raw 是 1000，不是 100）。
     * 交叉验证：50Hz 机型的 P0.10 上限 50Hz，raw 4860÷10=486Hz 物理不可能；
     * 而 48.6Hz 的转速 1399.68rpm 恰为 48.6/50×1440 ⇒ 频率值 48.6 正确。
     * Python 侧 devices.py 的 ÷100 **本来就是对的**，本处与模拟从站
     * （XModbusVirtualModels.c 0x1001 = outHz×100）同步订正为 ÷100，
     * 两端口径归一（客户端显示的输出频率/转速不再差 10 倍）。 */
    { XVfdRole_OutputFreq,    100, "RFR",   0 },
    { XVfdRole_BusVoltage,     10, "VBUS",  0 },
    { XVfdRole_OutputVoltage,   1, "UOP",   0 },
    { XVfdRole_OutputCurrent, 100, "LCR",   0 },
    { XVfdRole_OutputPower,    10, "OPR",   XVfdCap_PowerReport },
    { XVfdRole_Torque,         10, "OTR",   XVfdCap_TorqueReport },
    { XVfdRole_DiBits,          1, "DI",    XVfdCap_DiDoStatus },
    { XVfdRole_DoBits,          1, "DO",    XVfdCap_DiDoStatus },
    { XVfdRole_Ai1,            100, "AI1",  XVfdCap_AiMonitor },
    { XVfdRole_Ai2,            100, "AI2",  XVfdCap_AiMonitor },
    { XVfdRole_Ai3,            100, "AI3",  XVfdCap_AiMonitor },
    { XVfdRole_PidSetpoint,     1, "PIDS",  XVfdCap_PidMonitor },
    { XVfdRole_PidFeedback,     1, "PIDF",  XVfdCap_PidMonitor },
    { XVfdRole_PlcStep,         1, "PLC",   0 },
    /* 1013H 单位是 1Hz（附录1 停机/运行参数表），不是 0.01kHz。 */
    { XVfdRole_PulseFreq,       1, "PULSE", 0 },
    { XVfdRole_LoadSpeed,       1, "LOAD",  0 },
    { XVfdRole_PowerOnHours,   60, "PON",   XVfdCap_RuntimeStats },
    { XVfdRole_RunHours,      600, "RUN",   XVfdCap_RuntimeStats },
    { XVfdRole_SetFreq,        10, "FRQ",   0 },
    { XVfdRole_MotorTemp,       1, "MTMP",  XVfdCap_MotorTemp },
    /* 最大频率既是遥测又是可调参数（P0.10）：在声明表里落在 P0.10 的按需
     * 参数块上、访问方向为可读写（读回缓存 + 参数写入共用一点）。 */
    { XVfdRole_MaxFreq,        10, "MAXF",  0 },
    /* ---- 写点（控制） ---- */
    { XVfdRole_CommandWord,     1, "CMD",   0 },
    /* 1000H 通讯设定值是 16 位补码（-10000~+10000 = ±100.00%）：声明表里
     * 该点的数据描述用 S16，否则无符号钳位会把反转给的负频率写成 0。 */
    { XVfdRole_FreqSet,       100, "FREQ%", 0 },
    { XVfdRole_DoForce,         1, "DOF",   XVfdCap_DoForce },
    { XVfdRole_AoForce,         1, "AOF1",  XVfdCap_AoForce },
    { XVfdRole_AoForce2,        1, "AOF2",  XVfdCap_AoForce },
    { XVfdRole_PulseForce,      1, "PULOF", XVfdCap_PulseForce },
    /* PC.00~PC.15 多段指令同样是 ±100% 的补码量（声明表 desc 用 S16）。 */
    { XVfdRole_PresetSpeed,   100, "PC00",  XVfdCap_MultiSpeed | XVfdCap_PresetSpeed16 },
    { XVfdRole_PidTarget,       1, "PA01",  0 },
    { XVfdRole_Password,        1, "PWD",   XVfdCap_Password },
    { XVfdRole_ParamInit,       1, "PINIT", XVfdCap_FactoryReset },
    { XVfdRole_CommandSource,   1, "CMDSRC", 0 },
    { XVfdRole_FreqSource,      1, "FRQSRC", 0 },
    { XVfdRole_PidSource,       1, "PIDSRC", 0 },
    { XVfdRole_AccelTime,      10, "ACC",   0 },
    { XVfdRole_DecelTime,      10, "DEC",   0 },
};

#define M512_SPEC_COUNT ((int)(sizeof(s_m512Specs) / sizeof(s_m512Specs[0])))

/* ==================== 命令码表（离散命令枚举骨架用） ==================== */

static const XVfdCommandEnumItem s_m512Commands[] = {
    { XVfdM512_CmdRunForward, XVfdOperation_Start,        false },
    { XVfdM512_CmdRunReverse, XVfdOperation_Start,        true  },
    { XVfdM512_CmdJogForward, XVfdOperation_Jog,          false },
    { XVfdM512_CmdJogReverse, XVfdOperation_Jog,          true  },
    { XVfdM512_CmdFreeStop,   XVfdOperation_FreeStop,     false },
    { XVfdM512_CmdDecelStop,  XVfdOperation_Stop,         false },
    { XVfdM512_CmdFaultReset, XVfdOperation_ResetFault,   false }
};

#define M512_COMMAND_COUNT ((int)(sizeof(s_m512Commands) / sizeof(s_m512Commands[0])))

/* ==================== 参数描述表 ====================
 * m_addr = 手册原始地址；m_addrRam = 「只改 RAM 不落 EEPROM」地址变体
 * （附录1：P 组 FxxxH→0xxxH、A 组 AxxxH→4xxxH；PP/其它组手册未给变体）。 */

static const XVfdParamDesc s_m512Params[] = {
    /* name                     unit   dec  min     max     def     access            group */
    { "P0.01 控制方式",         NULL,   0,  0,      2,      2,      XVfdParamAccess_RunLocked, 0 },
    { "P0.02 命令源选择",       NULL,   0,  0,      2,      0,      XVfdParamAccess_RW, 0 },
    { "P0.03 主频率源X选择",    NULL,   0,  0,      9,      1,      XVfdParamAccess_RunLocked, 0 },
    { "P0.04 辅助频率源Y选择",  NULL,   0,  0,      9,      0,      XVfdParamAccess_RunLocked, 0 },
    { "P0.08 预置频率",         "Hz",   1,  0,      50000,  500,    XVfdParamAccess_RW, 0 },
    { "P0.10 最大频率",         "Hz",   1,  500,    50000,  500,    XVfdParamAccess_RunLocked, 0 },
    { "P0.12 上限频率",         "Hz",   1,  0,      50000,  500,    XVfdParamAccess_RunLocked, 0 },
    { "P0.14 下限频率",         "Hz",   1,  0,      50000,  0,      XVfdParamAccess_RunLocked, 0 },
    { "P0.15 载波频率",         "kHz",  1,  5,      160,    0,      XVfdParamAccess_RW, 0 },
    { "P0.17 加速时间1",        "s",    1,  0,      650000, 0,      XVfdParamAccess_RW, 0 },
    { "P0.18 减速时间1",        "s",    1,  0,      650000, 0,      XVfdParamAccess_RW, 0 },
    { "P0.19 加减速时间单位",   NULL,   0,  0,      2,      1,      XVfdParamAccess_RunLocked, 0 },
    { "P0.22 频率指令分辨率",   NULL,   0,  1,      2,      1,      XVfdParamAccess_RunLocked, 0 },
    { "P0.25 加减速时间基准频率", NULL, 0,  0,      2,      0,      XVfdParamAccess_RunLocked, 0 },
    { "P0.27 命令源捆绑频率源",  NULL,   0,  0,      999,    0,      XVfdParamAccess_RW, 0 },
    { "P0.28 串口通讯协议选择",  NULL,   0,  0,      3,      0,      XVfdParamAccess_RunLocked, 0 },
    { "P1.00 电机类型选择",     NULL,   0,  0,      2,      0,      XVfdParamAccess_RunLocked, 1 },
    { "P1.01 电机额定功率",     "kW",   1,  10,     10000,  0,      XVfdParamAccess_RunLocked, 1 },
    { "P1.02 电机额定电压",     "V",    0,  1,      2000,   0,      XVfdParamAccess_RunLocked, 1 },
    { "P1.03 电机额定电流",     "A",    2,  1,      65535,  0,      XVfdParamAccess_RunLocked, 1 },
    { "P1.04 电机额定频率",     "Hz",   1,  1,      50000,  0,      XVfdParamAccess_RunLocked, 1 },
    { "P1.05 电机额定转速",     "rpm",  0,  1,      65535,  0,      XVfdParamAccess_RunLocked, 1 },
    { "P9.00 电机过载保护选择", NULL,   0,  0,      1,      1,      XVfdParamAccess_RW,        9 },
    { "P9.01 电机过载保护增益", NULL,   2,  20,     1000,   100,    XVfdParamAccess_RW,        9 },
    { "P9.09 故障自动复位次数", NULL,   0,  0,      20,     0,      XVfdParamAccess_RW,        9 },
    { "P8.00 点动运行频率",     "Hz",   1,  0,      50000,  20,     XVfdParamAccess_RW,        8 },
    { "P8.01 点动加速时间",     "s",    1,  0,      65000,  200,    XVfdParamAccess_RW,        8 },
    { "P8.02 点动减速时间",     "s",    1,  0,      65000,  200,    XVfdParamAccess_RW,        8 },
    { "PA.00 PID 给定源",       NULL,   0,  0,      7,      7,      XVfdParamAccess_RunLocked, 10 },
    { "PA.01 PID 数字给定",     NULL,   0,  0,      100,    3,      XVfdParamAccess_RW,        10 },
    { "PA.02 PID 反馈源",       NULL,   0,  0,      8,      0,      XVfdParamAccess_RW,        10 },
    { "PA.03 PID 作用方向",     NULL,   0,  0,      1,      0,      XVfdParamAccess_RW,        10 },
    { "PA.04 PID 给定反馈量程", NULL,   0,  0,      100,    10,     XVfdParamAccess_RW,        10 },
    { "PC.00 多段指令0",        "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.01 多段指令1",        "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.02 多段指令2",        "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.03 多段指令3",        "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.04 多段指令4",        "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.05 多段指令5",        "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.06 多段指令6",        "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.07 多段指令7",        "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.08 多段指令8",        "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.09 多段指令9",        "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.10 多段指令10",       "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.11 多段指令11",       "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.12 多段指令12",       "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.13 多段指令13",       "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.14 多段指令14",       "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "PC.15 多段指令15",       "%",    2,  -10000, 10000,  0,      XVfdParamAccess_RW,        12 },
    { "Pd.00 通讯波特率",       NULL,   0,  0,      65535,  6005,   XVfdParamAccess_RunLocked, 13 },
    { "Pd.01 MODBUS数据格式",   NULL,   0,  0,      3,      0,      XVfdParamAccess_RunLocked, 13 },
    { "Pd.02 本机地址",         NULL,   0,  0,      247,    1,      XVfdParamAccess_RunLocked, 13 },
    { "Pd.03 MODBUS应答延时",   "ms",   0,  0,      20,     2,      XVfdParamAccess_RW,        13 },
    { "Pd.04 串口通讯超时时间", "s",    1,  0,      600,    0,      XVfdParamAccess_RW,        13 },
    { "Pd.05 通讯数据格式",     NULL,   0,  0,      31,     0,      XVfdParamAccess_RunLocked, 13 },
    { "PP.00 用户密码",         NULL,   0,  0,      65535,  0,      XVfdParamAccess_RW,        14 },
    { "PP.01 参数初始化",       NULL,   0,  0,      501,    0,      XVfdParamAccess_RunLocked, 14 },
    { "A0.01 转矩设定源",       NULL,   0,  0,      7,      0,      XVfdParamAccess_RunLocked, 14 },
    { "A0.03 转矩数字设定",     "%",    1,  -2000,  2000,   1500,   XVfdParamAccess_RW,        14 }
};

#define M512_PARAM_COUNT ((int)(sizeof(s_m512Params) / sizeof(s_m512Params[0])))

/* ==================== 故障码表 ====================
 * 附录1「8000H 变频器故障描述」原文 41 条（权威）。m_name 是**人工对应**的
 * 面板显示码：手册第五章的 Err nn 与 8000H 是**两套编号**（例：面板
 * Err01=E.Igbt 在 8000H 表里根本没有对应项；面板 Err08=E.CPF 在 8000H 里
 * 是 0x0008=缓冲电阻过载），因此不可按数值互推，本表的字母码仅供现场
 * 人工核对；无确定对应的条目留 NULL。 */

static const XVfdFaultEntry s_m512Faults[] = {
    { 0x0000, NULL,      "无故障" },
    { 0x0001, NULL,      "保留" },
    { 0x0002, "E.oCAC",  "加速过电流" },
    { 0x0003, "E.oCdE",  "减速过电流" },
    { 0x0004, "E.oCCo",  "恒速过电流" },
    { 0x0005, "E.oUAC",  "加速过电压" },
    { 0x0006, "E.oUdE",  "减速过电压" },
    { 0x0007, "E.oUCo",  "恒速过电压" },
    { 0x0008, NULL,      "缓冲电阻过载故障" },
    { 0x0009, "E.LU",    "欠压故障" },
    { 0x000A, "E.oL1",   "变频器过载" },
    { 0x000B, "E.oLt",   "电机过载" },
    { 0x000C, "E.ILF",   "输入缺相" },
    { 0x000D, "E.oLF",   "输出缺相" },
    { 0x000E, "E.oH1",   "模块过热" },
    { 0x000F, "E.EIOF",  "外部故障" },
    { 0x0010, "E.CoF1",  "通讯异常" },
    { 0x0011, "E.rECF",  "接触器异常" },
    { 0x0012, "E.HALL",  "电流检测故障" },
    { 0x0013, "E.tUnE",  "电机调谐故障" },
    { 0x0014, "E.PG1",   "编码器/PG卡故障" },
    { 0x0015, "E.EEP",   "参数读写异常" },
    { 0x0016, "E.HArd",  "变频器硬件故障" },
    { 0x0017, "E.SHot",  "电机对地短路故障" },
    { 0x0018, NULL,      "保留" },
    { 0x0019, NULL,      "保留" },
    { 0x001A, "E.ArA",   "运行时间到达" },
    { 0x001B, "E.USt1",  "用户自定义故障1" },
    { 0x001C, "E.USt2",  "用户自定义故障2" },
    { 0x001D, "E.APA",   "上电时间到达" },
    { 0x001E, "E.ULF",   "堵载" },
    { 0x001F, "E.PID",   "运行时PID反馈丢失" },
    { 0x0028, "E.CbC",   "快速限流超时故障" },
    { 0x0029, "E.tSr",   "运行时切换电机故障" },
    { 0x002A, "E.SdL",   "速度偏差过大" },
    { 0x002B, "E.oSF",   "电机超速度" },
    { 0x002D, "E.oHt",   "电机过温" },
    { 0x005A, NULL,      "编码器线数设定错误" },
    { 0x005B, NULL,      "未接编码器" },
    { 0x005C, "E.PoSF",  "初始位置错误" },
    { 0x005E, NULL,      "速度反馈错误" }
};

#define M512_FAULT_COUNT ((int)(sizeof(s_m512Faults) / sizeof(s_m512Faults[0])))

/* ==================== 从站协议约束 ====================
 * 附录1：只支持 FC03（读）与 FC06（写）；单次读 n 最大 12；一帧读不得跨过
 * 本功能码组的最后一个功能码。约束本体由 XVfdM512_unitProtocol() 导出
 * （XVfdM512_Modbus.c），装配层把它翻译成链路的从站配置。 */


/* ==================== 解码 ==================== */

/**
 * @brief DecodePoint 重载：3000H 运行状态与 8000H 故障派生，其余交基类。
 * @param d 设备实例。
 * @param spec 点规格。
 * @param raw 原生值。
 * @return 无。
 */
static void VXVfdM512_DecodePoint(XVfdDevice* d, const XVfdPointSpec* spec, int32_t raw)
{
    XVfdStatus* st;
    if (!d || !spec) return;
    st = XVfdDevice_status(d);
    switch (spec->m_role) {
    case XVfdRole_StatusWord:
        st->m_rawStateWord = (uint16_t)raw;
        st->m_validMask |= XVfdField_RawStateWord | XVfdField_RunState
                         | XVfdField_Running | XVfdField_Reverse;
        switch ((uint16_t)raw) {
        case 1:
            st->m_runState = XVfdRunState_RunningForward;
            st->m_running = true;
            st->m_reverse = false;
            break;
        case 2:
            st->m_runState = XVfdRunState_RunningReverse;
            st->m_running = true;
            st->m_reverse = true;
            break;
        case 3:
            st->m_runState = XVfdRunState_Stopped;
            st->m_running = false;
            st->m_reverse = false;
            break;
        default:
            st->m_runState = XVfdRunState_Unknown;
            st->m_running = false;
            break;
        }
        if (st->m_faulted) st->m_runState = XVfdRunState_Fault;
        XVfdDevice_markDirty(d);
        /* [阶段推导] 状态字解出来的"运行/停机"只是粗粒度；真正的
         * "加速中/减速中/正在停机"要看输出频率与设定频率的差值。状态字
         * 解码在品牌层提前 return，故这里显式再推一次。 */
        XVfdDevice_deriveRunPhase(d);
        return;
    case XVfdRole_FaultCode:
        st->m_faultCode = (uint16_t)raw;
        st->m_faulted = (raw != 0);
        if (st->m_faulted) st->m_runState = XVfdRunState_Fault;
        st->m_validMask |= XVfdField_FaultCode | XVfdField_Faulted;
        XVfdDevice_markDirty(d);
        return;
    default:
        break;
    }
    XVfdDevice_decodePoint_base(d, spec, raw);
}

/* ==================== 频率换算 ==================== */

/**
 * @brief 取频率换算基准（最大频率）：先读点刷新缓存，缺失按 50Hz 兜底。
 * @param dev 实例；不能为 NULL。
 * @return 最大频率（Hz，>0）。
 * @note  [第 4 代] readRole 取回的是**点的工程值**（声明表给 MaxFreq 的
 *        数据描述 NUMDEN(1,10) 已把 0.1Hz 原生码换算成 Hz）——这里直接
 *        用，不再除一次 MaxFreqDiv（旧「原生值÷除率」语义已下沉到通道
 *        层，再除一次会把 50Hz 基准缩成 5Hz，百分比换算全线放大 10 倍）。
 */
static double m512MaxFreq(XVfdM512* dev)
{
    int32_t raw = 0;
    if (!dev) return 50.0;
    if (XVfdDevice_readRole(&dev->m_base.m_base, XVfdRole_MaxFreq, &raw) && raw > 0) {
        XVfdDevice_setMaxFrequency(&dev->m_base.m_base, (double)raw);
    }
    if (XVfdDevice_maxFrequency(&dev->m_base.m_base) > 0.0) {
        return XVfdDevice_maxFrequency(&dev->m_base.m_base);
    }
    return 50.0;
}

/**
 * @brief Hz → 通讯设定值的**点工程值**（最大频率百分比 ±100）。
 * @param dev 实例；不能为 NULL。
 * @param hz 目标频率（Hz）。
 * @return 百分比（±100；小数保真，取整交给通道层编码）。
 * @note  [第 4 代] FreqSet 点的数据描述是 NUMDEN(S16,1,100)：点的工程值
 *        = 原生码 ÷ 100 = 百分比。写入口要的是工程值——原生码（±10000）
 *        由组编码时自动还原（工程值 × 100），不能再在这里先乘。
 */
static double m512FreqPercent(XVfdM512* dev, double hz)
{
    double base = m512MaxFreq(dev);
    double percent = hz / base * 100.0;
    if (percent > 100.0) percent = 100.0;
    if (percent < -100.0) percent = -100.0;
    return percent;
}

/* ==================== 通讯通道前置检查 ==================== */

/**
 * @brief 校验「源选择」是否已指向通讯通道（附录1 的功能可用性前提）。
 * @param d 设备实例。
 * @param role 源选择语义槽。
 * @param required 通讯通道枚举值。
 * @param message 未配置时的提示（静态常量）。
 * @return 已配置返回 true；未配置或**无法证实已配置**返回 false。
 * @note  [2026-12-06 首拍窗口 fail-closed] 命令字/给定在从站侧只在源正确时
 *        生效（2000H 仅 P0.02=2、1000H 仅 P0.03=9），源不对时从站**静默
 *        忽略**——不拒绝就变成「界面发了、变频器没动」的哑命令
 *        （xvfd-m512 的 cmdSourceRejected 三条断言）。
 *        首拍轮询回来之前点名下的源点**无值**（第 4 代的点在解码前
 *        m_hasValue=0），此刻无法证实源已切通讯，按 fail-closed 拒绝：
 *        这是主动拒绝（有 errorOccurred + WriteRejected），不是静默失败，
 *        操作员能立刻看到原因并在源就绪后重试。
 *        源点就绪后（读到值）按实际值判：等于通讯通道放行，否则拒绝。
 */
static bool m512CheckSource(XVfdDevice* d, XVfdPointRole role, int32_t required,
                            const char* message)
{
    int32_t v = 0;
    if (!XVfdDevice_readRole(d, role, &v)) {
        /* 无值 = 源状态未知：拒绝（fail-closed），并把原因交给操作员。 */
        XVfdDevice_setLastError(d, XVfdError_WriteRejected);
        XVfdDevice_emitError(d, message);
        return false;
    }
    if (v == required) return true;
    XVfdDevice_setLastError(d, XVfdError_WriteRejected);
    XVfdDevice_emitError(d, message);
    return false;
}

/* ==================== 动作实现 ==================== */

/**
 * @brief 命令字单写动作（走通用离散命令枚举骨架）。
 * @param dev 实例。
 * @param op 动作类型。
 * @param reverse 是否反转方向。
 * @return 受理返回 true。
 */
static bool m512Command(XVfdM512* dev, XVfdOperation op, bool reverse)
{
    return XVfdCommandEnum_write(&dev->m_base, op, reverse, XVfdRole_CommandWord);
}

static bool VXVfdM512_Start(XVfdDevice* d, bool reverse)
{
    XVfdM512* dev = (XVfdM512*)d;
    if (!dev) return false;
    /* [前置] 2000H 命令字仅在「命令源=通讯」时生效；未配置时从站会静默忽略。 */
    if (!m512CheckSource(d, XVfdRole_CommandSource, XVfdM512_CmdSourceComm,
                         "命令源未切到通讯（P0.02=2）：从站会忽略命令字，"
                         "请先调用 XVfdM512_setCommandSourceComm")) {
        return false;
    }
    return m512Command(dev, XVfdOperation_Start, reverse);
}

static bool VXVfdM512_Stop(XVfdDevice* d)
{
    XVfdM512* dev = (XVfdM512*)d;
    if (!dev) return false;
    return m512Command(dev, XVfdOperation_Stop, false);
}

static bool VXVfdM512_FreeStop(XVfdDevice* d)
{
    XVfdM512* dev = (XVfdM512*)d;
    if (!dev) return false;
    return m512Command(dev, XVfdOperation_FreeStop, false);
}

static bool VXVfdM512_Jog(XVfdDevice* d, bool reverse)
{
    XVfdM512* dev = (XVfdM512*)d;
    if (!dev) return false;
    return m512Command(dev, XVfdOperation_Jog, reverse);
}

static bool VXVfdM512_ResetFault(XVfdDevice* d)
{
    XVfdM512* dev = (XVfdM512*)d;
    if (!dev) return false;
    return m512Command(dev, XVfdOperation_ResetFault, false);
}

/**
 * @brief 写频率给定：Hz → 最大频率百分比（点的工程值）→ 1000H。
 * @param d 设备实例。
 * @param hz 目标频率（Hz）。
 * @return 受理返回 true。
 * @note  [第 4 代标度] FreqSet 点工程值 = 百分比（原生码 ÷100，声明表
 *        NUMDEN(1,100)）；写 double 全程保精度，原生码由组编码时还原
 *        （工程值 ×100 = ±10000 码，四舍五入）。
 */
static bool VXVfdM512_SetFrequency(XVfdDevice* d, double hz)
{
    XVfdM512* dev = (XVfdM512*)d;
    if (!dev) return false;
    /* [前置] 1000H 通讯设定值仅在「主频率源=通讯给定」时生效。 */
    if (!m512CheckSource(d, XVfdRole_FreqSource, XVfdM512_FreqSourceComm,
                         "主频率源未切到通讯给定（P0.03=9）：从站会忽略频率给定，"
                         "请先调用 XVfdM512_setFrequencySourceComm")) {
        return false;
    }
    return XVfdDevice_actionWriteDouble(d, XVfdOperation_SetFrequency,
                                        XVfdRole_FreqSet, m512FreqPercent(dev, hz));
}

/**
 * @brief 写加减速时间（两步：P0.17 → P0.18）。
 * @param d 设备实例。
 * @param index 组号（仅 0 组支持）。
 * @param accelS 加速时间（秒）。
 * @param decelS 减速时间（秒）。
 * @return 受理返回 true。
 */
static bool VXVfdM512_SetAccelDecel(XVfdDevice* d, int index, double accelS, double decelS)
{
    XVfdM512* dev = (XVfdM512*)d;
    if (!dev) return false;
    if (index != 0) {
        XVfdDevice_setLastError(d, XVfdError_InvalidParam);
        return false;
    }
    /* 暂存**原生码**（秒 × TimeDiv）——落定后第二跳按原生码 ÷TimeDiv 还原
     * 成工程秒数下发（writeRoleDouble 保精度），与旧 engineeringToRaw
     * 的码距口径逐位一致。 */
    dev->m_pendingRaw = (uint16_t)XVfdDevice_engineeringToRaw(decelS, XVfdM512_TimeDiv,
                                                                0, 650000);
    dev->m_stage = 0;
    if (!XVfdDevice_beginAction(d, XVfdOperation_SetAccelDecel)) return false;
    /* [第 4 代标度] AccelTime 点工程值 = 秒（声明表 NUMDEN(1,10)），写
     * 工程值，原生码由组编码还原。 */
    if (!XVfdDevice_writeRoleDouble(d, XVfdRole_AccelTime, accelS)) {
        XVfdDevice_finishAction(d, false);
        return false;
    }
    XVfdDevice_armActionTimer(d, XVfdDevice_actionTimeout(d));
    return true;
}

/**
 * @brief 写多段速值（PC.00~PC.15；原生是「最大频率百分数」）。
 * @param d 设备实例。
 * @param index 段号（0~15）。
 * @param hz 段速（Hz）。
 * @return 受理返回 true。
 */
static bool VXVfdM512_SetPresetSpeedHz(XVfdDevice* d, int index, double hz)
{
    XVfdM512* dev = (XVfdM512*)d;
    if (!dev) return false;
    if (index < 0 || index >= XVfdM512_AddrPresetCount) {
        XVfdDevice_setLastError(d, XVfdError_InvalidParam);
        return false;
    }
    /* 16 段速各占一个 PC.xx 地址：点表只绑了 0 段，其余段经参数通道写。
     * [第 4 代标度] PresetSpeed 点工程值 = 百分比（声明表 NUMDEN(1,100)），
     * 写工程值，原生码由组编码还原。 */
    if (index == 0) {
        return XVfdDevice_actionWriteDouble(d, XVfdOperation_SetPresetSpeedHz,
                                            XVfdRole_PresetSpeed,
                                            m512FreqPercent(dev, hz));
    }
    XVfdDevice_setLastError(d, XVfdError_NotSupported);
    XVfdDevice_emitError(d, "多段速 1~15 段请经参数通道写（PC.01~PC.15）");
    return false;
}

/**
 * @brief 写 PID 数字给定（PA.01；单位是「量程」不是 %）。
 * @param d 设备实例。
 * @param value 目标值（量程单位）。
 * @return 受理返回 true。
 */
static bool VXVfdM512_SetPidTarget(XVfdDevice* d, double value)
{
    XVfdM512* dev = (XVfdM512*)d;
    int32_t raw;
    if (!dev) return false;
    if (!m512CheckSource(d, XVfdRole_PidSource, XVfdM512_PidSourceComm,
                         "PID 给定源未切到通讯给定（PA.00=5）：从站会忽略 PID 给定，"
                         "请先调用 XVfdM512_setPidSourceComm")) {
        return false;
    }
    raw = XVfdDevice_engineeringToRaw(value, 1, 0, 100);
    return XVfdDevice_actionWrite(d, XVfdOperation_SetPidTarget, XVfdRole_PidTarget, raw);
}

/**
 * @brief 输出端子通讯强制（2001H 位图整体写）。
 * @param d 设备实例。
 * @param index 端子序号（0~9）。
 * @param on true=置位。
 * @return 受理返回 true。
 */
static bool VXVfdM512_SetDigitalOutput(XVfdDevice* d, int index, bool on)
{
    int32_t bits;
    if (index < 0 || index > 9) {
        XVfdDevice_setLastError(d, XVfdError_InvalidParam);
        return false;
    }
    bits = on ? (int32_t)(1u << index) : 0;
    return XVfdDevice_actionWrite(d, XVfdOperation_SetDigitalOutput, XVfdRole_DoForce, bits);
}

/**
 * @brief 模拟输出强制（2002H/2003H；0~0x7FFF 对应 0~100%）。
 * @param dev 实例。
 * @param which 0=AO1 1=AO2。
 * @param percent 百分比（0~100）。
 * @return 受理返回 true。
 */
static bool m512SetAoForce(XVfdM512* dev, int which, double percent)
{
    int32_t raw;
    XVfdPointRole role = (which == 0) ? XVfdRole_AoForce : XVfdRole_AoForce2;
    if (!dev) return false;
    raw = XVfdDevice_engineeringToRaw(percent, 1, 0, 0x7FFF);
    return XVfdDevice_actionWrite(&dev->m_base.m_base, XVfdOperation_SetDigitalOutput,
                                  role, raw);
}

/**
 * @brief 恢复出厂（1F01H：1=不含电机参数 / 2=含电机参数）。
 * @param d 设备实例。
 * @param scope 范围（0/1）。
 * @return 受理返回 true。
 */
static bool VXVfdM512_FactoryReset(XVfdDevice* d, int scope)
{
    int32_t cmd;
    if (scope != 0 && scope != 1) {
        XVfdDevice_setLastError(d, XVfdError_InvalidParam);
        return false;
    }
    cmd = (scope == 0) ? 1 : 2;
    return XVfdDevice_actionWrite(d, XVfdOperation_FactoryReset, XVfdRole_ParamInit, cmd);
}

/**
 * @brief 密码解锁（1F00H，从站回 8888H 表示通过）。
 * @param d 设备实例。
 * @param password 密码原值。
 * @return 受理返回 true。
 */
static bool VXVfdM512_UnlockPassword(XVfdDevice* d, uint32_t password)
{
    return XVfdDevice_actionWrite(d, XVfdOperation_UnlockPassword, XVfdRole_Password,
                                  (int32_t)(password & 0xFFFFu));
}

/**
 * @brief 记下当前错误枚举的通用文案（供多阶段动作的失败路径用）。
 * @note  XVfdDevice 内部有同名静态函数，跨文件不可见，这里做一层薄封装。
 */
static void xvfdKeepErrorTextPublic(XVfdDevice* d)
{
    XVfdDevice_emitError(d, XVfdDevice_errorText(XVfdDevice_lastError(d)));
}

/**
 * @brief ActionWriteDone 重载：加减速两步写推进，其余默认收口。
 * @param d 设备实例。
 * @param point 落定的点（未用）。
 * @param ok 写落定结果。
 * @return 无。
 */
static void VXVfdM512_ActionWriteDone(XVfdDevice* d, XIoPoint* point, bool ok)
{
    XVfdM512* dev = (XVfdM512*)d;
    (void)point;
    if (!dev) return;
    /* [带给定启动/点动的第二阶段 2026-11-10] 阶段 1（m_stage==1）：给定已
     * 落定，接着写命令字（m_pendingRaw 里存着命令码）。 */
    if (XVfdDevice_currentOp(d) == XVfdOperation_Start ||
        XVfdDevice_currentOp(d) == XVfdOperation_Jog) {
        if (dev->m_stage == 1) {
            dev->m_stage = 2;
            if (!ok) {
                XVfdDevice_finishAction(d, false);
                return;
            }
            if (!XVfdDevice_writeRole(d, XVfdRole_CommandWord,
                                      (int32_t)dev->m_pendingRaw)) {
                xvfdKeepErrorTextPublic(d);
                XVfdDevice_finishAction(d, false);
                return;
            }
            XVfdDevice_armActionTimer(d, XVfdDevice_actionTimeout(d));
            return;
        }
    }
    if (XVfdDevice_currentOp(d) == XVfdOperation_SetAccelDecel) {
        if (!ok) {
            XVfdDevice_finishAction(d, false);
            return;
        }
        if (dev->m_stage == 0) {
            dev->m_stage = 1;
            /* [第 4 代标度] 暂存的是原生码（秒 ×TimeDiv）：写工程值 =
             * 原生码 ÷TimeDiv，由组编码还原（码距不丢）。 */
            if (!XVfdDevice_writeRoleDouble(d, XVfdRole_DecelTime,
                                            (int32_t)dev->m_pendingRaw /
                                                (double)XVfdM512_TimeDiv)) {
                XVfdDevice_finishAction(d, false);
                return;
            }
            XVfdDevice_armActionTimer(d, XVfdDevice_actionTimeout(d));
            return;
        }
    }
    XVfdDevice_finishAction(d, ok);
}

/**
 * @brief 带给定启动/点动（**多阶段单动作**）：先写 1000H 给定，回执后再写 2000H。
 * @details [为什么必须合成一个动作 2026-11-10 板端实机根因] 现场闭环是
 *          「启动时捎带给定」（变频器保留上次给定，只发启动会按旧给定跑）。
 *          若上层分两次调用 setFrequency + start，第二笔会被设备级单飞闸
 *          拒成「设备忙（上一动作在途）」——板端实测 C 客户端点「启动」
 *          恒回设备忙（Python 服务端无此闸所以能控）。
 *          本函数在**同一个 m_busy 周期**内分两阶段推进：先写给定，写落定
 *          回调里再写命令字，最后收口。阶段号 m_stage 区分（0=待写命令字）。
 * @param d 设备实例。
 * @param op Start 或 Jog。
 * @param reverse true=反转。
 * @param hz 给定频率（Hz）；<=0 时跳过给定、直接发命令字。
 * @return 受理返回 true。
 */
static bool VXVfdM512_StartWithGiven(XVfdDevice* d, XVfdOperation op,
                                     bool reverse, double hz)
{
    XVfdM512* dev = (XVfdM512*)d;
    int16_t code = 0;
    const bool isJog = (op == XVfdOperation_Jog);

    if (!dev) return false;
    if (op != XVfdOperation_Start && op != XVfdOperation_Jog) {
        XVfdDevice_setLastError(d, XVfdError_InvalidParam);
        return false;
    }
    /* 命令源闸（与 Start/Jog 同口径）：未切通讯时命令字会被从站静默忽略。 */
    if (!m512CheckSource(d, XVfdRole_CommandSource, XVfdM512_CmdSourceComm,
                         "命令源未切到通讯（P0.02=2）：从站会忽略命令字，"
                         "请先调用 XVfdM512_setCommandSourceComm")) {
        return false;
    }
    if (!XVfdCommandEnum_findCode(&dev->m_base, (uint16_t)op, reverse, &code)) {
        XVfdDevice_setLastError(d, XVfdError_NotSupported);
        XVfdDevice_emitError(d, "该品牌命令码表未登记此动作");
        return false;
    }
    /* 启动/点动都意味着"退出停机窗口"（与 XVfdDevice_start 同口径）。 */
    if (!isJog) {
        d->m_stopRequested = false;
        d->m_hasCmdReverse = true;
        d->m_cmdReverse = reverse;
    }
    if (!(hz > 0.0)) {
        /* 无给定：单阶段直接发命令字。 */
        return XVfdDevice_actionWrite(d, op, XVfdRole_CommandWord, code);
    }
    /* 两阶段：阶段 1 = 给定已下发、等落定后写命令字。
     * [第 4 代标度] 给定走 FreqSet 点的工程值（百分比），由组编码还原成
     * ±10000 原生码；命令字是 RAW 描述点，直接原码。 */
    dev->m_pendingRaw = (uint16_t)(code & 0xFFFF);
    dev->m_stage = 1;
    if (!XVfdDevice_beginAction(d, op)) return false;
    if (!XVfdDevice_writeRoleDouble(d, XVfdRole_FreqSet,
                                    m512FreqPercent(dev, hz))) {
        xvfdKeepErrorTextPublic(d);
        XVfdDevice_finishAction(d, false);
        return false;
    }
    XVfdDevice_armActionTimer(d, XVfdDevice_actionTimeout(d));
    return true;
}

/* ==================== 虚函数表 / 生命周期 ==================== */

XVtable* XVfdM512_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XVfdM512)
    XVTABLE_INHERIT_XCLASS(XVfdCommandEnum);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_DecodePoint, VXVfdM512_DecodePoint);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_ActionWriteDone, VXVfdM512_ActionWriteDone);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_Start, VXVfdM512_Start);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_StartWithGiven, VXVfdM512_StartWithGiven);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_Stop, VXVfdM512_Stop);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_FreeStop, VXVfdM512_FreeStop);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_Jog, VXVfdM512_Jog);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_SetFrequency, VXVfdM512_SetFrequency);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_SetAccelDecel, VXVfdM512_SetAccelDecel);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_SetPresetSpeedHz, VXVfdM512_SetPresetSpeedHz);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_SetPidTarget, VXVfdM512_SetPidTarget);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_ResetFault, VXVfdM512_ResetFault);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_SetDigitalOutput, VXVfdM512_SetDigitalOutput);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_FactoryReset, VXVfdM512_FactoryReset);
    XVTABLE_OVERLOAD_DEFAULT(EXVfdDevice_UnlockPassword, VXVfdM512_UnlockPassword);
    XCLASS_SET_CLASS_NAME_DEFAULT("XVfdM512");
    XCLASS_SHOW_SIZE_DEFAULT(XVfdM512);
    return XVTABLE_DEFAULT;
}

XVfdM512* XVfdM512_create_ex(XMemoryType memory)
{
    XVfdM512* dev = (XVfdM512*)XMemory_malloc(sizeof(XVfdM512), memory);
    if (!dev) return NULL;
    XVfdM512_init(dev);
    Set_Class_Memory(dev, memory);
    Set_Class_IsHeap(dev, true);
    return dev;
}

void XVfdM512_init(XVfdM512* dev)
{
    if (!dev) return;
    XMemset(dev, 0, sizeof(XVfdM512));
    XVfdCommandEnum_init(&dev->m_base);
    XClassGetVtable(dev) = XVfdM512_class_init();
    XVfdCommandEnum_setCommands(&dev->m_base, s_m512Commands, M512_COMMAND_COUNT);
    XVfdDevice_setParamTable(&dev->m_base.m_base, s_m512Params, M512_PARAM_COUNT);
    XVfdDevice_setCapability(&dev->m_base.m_base, XVfdCap_Reverse);
    XVfdDevice_setCapability(&dev->m_base.m_base, XVfdCap_Jog);
    XVfdDevice_setCapability(&dev->m_base.m_base, XVfdCap_FreeStop);
    XVfdDevice_setCapability(&dev->m_base.m_base, XVfdCap_ParamAccess);
    /* 手册缺省：最大频率 50Hz（P0.10 出厂值），先预设可让首次调频即正确换算。 */
    XVfdDevice_setMaxFrequency(&dev->m_base.m_base, 50.0);
    /* [运行阶段推导] M512 的状态字只有 1/2/3（正转/反转/停机），**不报**
     * "正在加速/正在减速/正在停机"这三个过渡态——而现场恰恰要看这段过程
     * （点停止后电机是慢慢停的）。故按"输出频率 vs 设定频率"反推
     * （对齐 Python 侧 VfdDevice._derive_phase）。 */
    XVfdDevice_setPhaseDerivation(&dev->m_base.m_base, true);
}

/* ==================== 点表 / 组表 / 参数表 / 配置 ==================== */

const XVfdPointSpec* XVfdM512_pointSpecs(int* count)
{
    if (count) *count = M512_SPEC_COUNT;
    return s_m512Specs;
}

const XVfdParamDesc* XVfdM512_paramDescs(int* count)
{
    if (count) *count = M512_PARAM_COUNT;
    return s_m512Params;
}

void XVfdM512_setMaxFrequency(XVfdM512* dev, double hz)
{
    if (!dev) return;
    XVfdDevice_setMaxFrequency(&dev->m_base.m_base, hz);
}

double XVfdM512_maxFrequency(const XVfdM512* dev)
{
    if (!dev) return 0.0;
    return XVfdDevice_maxFrequency(&dev->m_base.m_base);
}

/* ==================== 通讯通道前置（附录1 的功能可用性前提） ==================== */

bool XVfdM512_setCommandSourceComm(XVfdM512* dev)
{
    if (!dev) return false;
    return XVfdDevice_actionWrite(&dev->m_base.m_base, XVfdOperation_SetCommandSource,
                                  XVfdRole_CommandSource, XVfdM512_CmdSourceComm);
}

bool XVfdM512_setFrequencySourceComm(XVfdM512* dev)
{
    if (!dev) return false;
    return XVfdDevice_actionWrite(&dev->m_base.m_base, XVfdOperation_SetFrequencySource,
                                  XVfdRole_FreqSource, XVfdM512_FreqSourceComm);
}

bool XVfdM512_setPidSourceComm(XVfdM512* dev)
{
    if (!dev) return false;
    return XVfdDevice_actionWrite(&dev->m_base.m_base, XVfdOperation_SetPidSource,
                                  XVfdRole_PidSource, XVfdM512_PidSourceComm);
}

/**
 * @brief 模拟输出通讯强制（附录1：2002H=AO1、2003H=AO2）。
 * @param dev 实例（不能为 NULL）。
 * @param which 0=AO1 1=AO2。
 * @param percent 百分比（0~100）。
 * @return 受理返回 true；参数非法返回 false。
 * @note 对应输出端子的功能选择须为「通讯控制」时才生效。
 */
bool XVfdM512_setAnalogOutputForce(XVfdM512* dev, int which, double percent)
{
    if (!dev) return false;
    if (which < 0 || which > 1) {
        XVfdDevice_setLastError(&dev->m_base.m_base, XVfdError_InvalidParam);
        return false;
    }
    return m512SetAoForce(dev, which, percent);
}

/* ==================== 故障码查询 ==================== */

const char* XVfdM512_faultName(uint16_t code)
{
    const XVfdFaultEntry* e = XVfdDevice_faultEntry_const(s_m512Faults, M512_FAULT_COUNT, code);
    return e ? e->m_name : NULL;
}

const char* XVfdM512_faultText(uint16_t code)
{
    const XVfdFaultEntry* e = XVfdDevice_faultEntry_const(s_m512Faults, M512_FAULT_COUNT, code);
    return e ? e->m_text : NULL;
}

#endif /* XVFD_M512_ON */
#endif /* XVFD_ON */
