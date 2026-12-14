/**
 * @file       HsfVfdDemoSim.c
 * @brief      变频器模拟源实现：XMemoryLink（进程内假链路）+ ATV61 装配。
 * @details    [链路职责] 2026-12-06 XIoData 第 4 代：手写的 XIoLink 子类
 *               （整套按 role 的链路虚槽）删除，改用
 *               框架的 XMemoryLink——进程内假链路是「往里 push 一块字节就等于
 *               设备上报了一帧」的参考实现，演示与测试共用一份。演示侧只剩
 *               两件事：
 *               1) 上报：每拍把剧本推进出的遥测寄存器按 ATV61 声明表
 *                  （XVfdAtv61_ioTable）的块/字节偏移摆成大端 16 位，
 *                  XMemoryLink_pushBlock 逐块上报——内存链路没有后台节拍，
 *                  数据由演示逻辑主动 push，采集启动走 XIoDataGroup_start
 *                  （起链路服务 + 质量巡检）；
 *               2) 收写：从写记录（XMemoryLink_writeAt，按绝对序号回放）里
 *                  取设备发来的写（命令字/频率给定/转速给定/加减速），更新
 *                  虚拟从站的给定寄存器；setWriteEcho(true) 让写入同时拷进
 *                  块缓冲，显式读能读回（模拟真设备把给定存进寄存器）。
 *               设备装配一行：XVfdDevice_mount(dev, group, link, 表)——声明表
 *               校验、块/点登记、语义槽绑定、组信号订阅全部由它完成。
 *               全异步契约：写受理与落定分离（落定经 writeFinished 信号回到
 *               设备层，且永远晚于写调用返回），不再有「同步链路」特判。
 *
 *             [剧本状态机] STOPPED（停机待命 0.8s）→ RAMP_UP（0→50Hz 斜坡 5s）
 *             → RUN（恒速 + 遥测摆动 6s）→ RAMP_DOWN（减速回 0 4s）→ 循环；
 *             每第 3 圈在恒速段注入故障 OCF(9) 3s 后自动复位（演示故障
 *             横幅与复位交互）。
 *
 *             [为什么不复用 Test 的从站模拟器] Test/xvfd_slave_emu.h 是
 *             真实 Modbus TCP 从站（测试用），这里要的是「无网络栈、零端口、
 *             随 HsfClient 进程内跑」的演示源，两者目标不同；语义（ETA 位、
 *             0.1Hz 定点、LFT 码）严格对齐 ATV61 手册与 Test 侧同款。
 */
#include "HsfVfdDemoSim.h"

#if XVFD_ON

#include "XIoDataGroup.h"
#include "XIoLink.h"
#include "XIoTypes.h"
#include "XMemoryLink.h"
#include "XVfdAtv61.h"
#include "XObject.h"
#include "XMemory.h"
#include "XSystem.h"
#include "XDateTime.h"
#include <string.h>
#include <stdint.h>
#include <math.h>

/* ==================== 模拟源完整类型 ==================== */

/**
 * @brief 变频器模拟源：通道组 + 内存链路 + ATV61 设备 + 剧本状态机。
 */
struct HsfVfdDemoSim {
    XIoDataGroup* m_group;           /**< 通道组（块/点托管；解码与质量在组）。 */
    XMemoryLink* m_link;                /**< 进程内内存链路（演示用假从站）。 */
    XVfdAtv61* m_drive;                 /**< ATV61 设备（继承 XVfdDevice）。 */
    /* ---- 通知桥 ---- */
    HsfVfdNotifyFn m_cb;                /**< 页面回调（单页注册即覆盖）。 */
    void* m_page;                       /**< 页面令牌。 */
    /* ---- 写回放 ---- */
    int m_writeCursor;                  /**< 已消费的写记录绝对序号（链路侧累计计数）。 */
    /* ---- 仿真剧本 ---- */
    int m_phase;                        /**< 剧本阶段（Phase 枚举）。 */
    int64_t m_phaseMs;                  /**< 当前阶段已推进毫秒。 */
    int m_cycle;                        /**< 已完成圈数。 */
    int m_faultMs;                      /**< 故障剩余毫秒（0=无故障）。 */
    /* ---- 遥测槽（原生口径，ATV61 定点；每拍按声明表 push 成块） ---- */
    uint16_t m_eta;                     /**< 3201 状态字。 */
    uint16_t m_eti;                     /**< 3206 辅助状态字。 */
    uint16_t m_lft;                     /**< 7121 故障码。 */
    uint16_t m_rfr;                     /**< 3202 输出频率 0.1Hz。 */
    uint16_t m_frh;                     /**< 3203 斜坡前给定 0.1Hz。 */
    uint16_t m_lcr;                     /**< 3204 电流 A。 */
    uint16_t m_otr;                     /**< 3205 转矩 0.1%。 */
    uint16_t m_uln;                     /**< 3207 电网电压 0.1V。 */
    uint16_t m_uop;                     /**< 3208 输出电压 1V。 */
    uint16_t m_thd;                     /**< 3209 变频器热状态 %。 */
    uint16_t m_vbus;                    /**< 3243 母线电压 0.1V。 */
    uint16_t m_rfrd;                    /**< 8604 输出转速 rpm。 */
    uint16_t m_thr;                     /**< 9630 电机热状态 %。 */
    /* ---- 给定寄存器（从内存链路的写记录回放） ---- */
    uint16_t m_cmd;                     /**< 8501 命令字。 */
    uint16_t m_lfr1;                    /**< 8521 频率给定 0.1Hz。 */
    uint16_t m_lfrd;                    /**< 8602 转速给定 rpm。 */
    uint16_t m_acc;                     /**< 9001 加速时间 0.01s。 */
    uint16_t m_dec;                     /**< 9002 减速时间 0.01s。 */
    bool m_reverse;                     /**< 方向位缓存（CMD bit11）。 */
};

/* ==================== 剧本阶段 ==================== */

enum { Phase_RampUp = 0, Phase_Run = 1, Phase_RampDown = 2, Phase_Stopped = 3, Phase_COUNT = 4 };
#define SIM_TICK_MS      200     /**< 链路推进拍（与页面驱动定时器一致）。 */
#define SIM_RAMPUP_MS    5000    /**< 0→50Hz 斜坡时长。 */
#define SIM_RUN_MS       6000    /**< 恒速运行时长。 */
#define SIM_RAMPDOWN_MS  4000    /**< 减速回零时长。 */
#define SIM_STOPPED_MS   800     /**< 停机待命时长（短：截图落在斜坡段）。 */
#define SIM_FAULT_EVERY  3       /**< 每 3 圈注入一次故障。 */
#define SIM_FAULT_MS     3000    /**< 故障持续时间。 */
#define SIM_TARGET_HZ10  500     /**< 目标频率 50.0Hz（0.1Hz 定点）。 */

/* ==================== 遥测生成（ATV61 品牌语义） ==================== */

/** @brief 依当前剧本相位推进全部遥测槽（原生口径）。 */
static void simGenerateTelemetry(HsfVfdDemoSim* sim, int64_t nowMs)
{
    int targetHz10 = SIM_TARGET_HZ10;
    int hz10 = 0;
    bool running = false;

    /* ---- 剧本相位推进 ---- */
    if (sim->m_lft) {
        /* 故障中：输出频率沿减速到 0，不推进正常剧本。 */
        if (sim->m_faultMs > 0) {
            sim->m_faultMs -= SIM_TICK_MS;
            if (sim->m_faultMs <= 0) sim->m_lft = 0;    /* 自动复位（演示）。 */
        }
        sim->m_eta = XVfdAtv61_EtaStateFault | 0x0010u;
        targetHz10 = sim->m_rfr;                /* 故障即冻结/滑落。 */
        hz10 = sim->m_rfr > 40 ? sim->m_rfr - 40 : 0;
    } else {
        switch (sim->m_phase) {
        case Phase_RampUp:
            running = true;
            hz10 = (int)(SIM_TARGET_HZ10 * sim->m_phaseMs / SIM_RAMPUP_MS);
            if (sim->m_phaseMs >= SIM_RAMPUP_MS) {
                sim->m_phase = Phase_Run; sim->m_phaseMs = 0;
            }
            break;
        case Phase_Run:
            running = true;
            hz10 = SIM_TARGET_HZ10;
            if (sim->m_phaseMs >= SIM_RUN_MS) {
                sim->m_phase = Phase_RampDown; sim->m_phaseMs = 0;
            }
            break;
        case Phase_RampDown:
            running = true;
            hz10 = SIM_TARGET_HZ10 -
                   (int)(SIM_TARGET_HZ10 * sim->m_phaseMs / SIM_RAMPDOWN_MS);
            if (sim->m_phaseMs >= SIM_RAMPDOWN_MS) {
                sim->m_phase = Phase_Stopped; sim->m_phaseMs = 0;
                ++sim->m_cycle;
            }
            break;
        default:                                /* Phase_Stopped。 */
            hz10 = 0;
            if (sim->m_phaseMs >= SIM_STOPPED_MS) {
                sim->m_phase = Phase_RampUp; sim->m_phaseMs = 0;
            }
            break;
        }
        if (sim->m_phaseMs < 0) sim->m_phaseMs = 0;
        sim->m_phaseMs += SIM_TICK_MS;
    }
    if (hz10 < 0) hz10 = 0;
    if (hz10 > SIM_TARGET_HZ10) hz10 = SIM_TARGET_HZ10;
    sim->m_rfr = (uint16_t)hz10;
    sim->m_frh = (uint16_t)targetHz10;

    /* ---- ETA 状态字 ---- */
    {
        uint16_t eta = 0x0010u;                 /* Voltage enabled 恒置。 */
        if (running) {
            eta |= XVfdAtv61_EtaStateRunning | XVfdAtv61_EtaOperationEnabled;
            eta |= XVfdAtv61_EtaRemote;         /* 命令来自总线。 */
            if (hz10 >= SIM_TARGET_HZ10) eta |= XVfdAtv61_EtaTargetReached;
        } else if (sim->m_lft) {
            eta |= XVfdAtv61_EtaFault;
        } else {
            eta |= XVfdAtv61_EtaStateSwitched;  /* Switched on（待机）。 */
        }
        if (sim->m_reverse && running) eta |= XVfdAtv61_EtaReverse;
        sim->m_eta = eta;
    }

    /* ---- 随动遥测（演示曲线有生命感；正弦摆动） ---- */
    {
        double frac = (double)hz10 / (double)SIM_TARGET_HZ10;   /* 0..1。 */
        double osc = sin((double)nowMs / 900.0);                /* -1..1。 */
        double oscSlow = sin((double)nowMs / 2100.0);
        /* 电流：比例负载 + 摆动（8~26A）。 */
        sim->m_lcr = (uint16_t)(8.0 + 18.0 * frac + 2.0 * osc);
        /* 转矩：0.1% 定点（15%~95%）。 */
        sim->m_otr = (uint16_t)((15.0 + 80.0 * frac + 6.0 * oscSlow) * 10.0);
        /* 输出电压随频率（0~380V）。 */
        sim->m_uop = (uint16_t)(380.0 * frac);
        /* 母线电压：轻摆（530~560V，0.1V 定点）。 */
        sim->m_vbus = (uint16_t)((545.0 + 12.0 * oscSlow) * 10.0);
        /* 电网电压恒定 380.0V。 */
        sim->m_uln = 3800;
        /* 转速：40 极对演示（rpm = Hz × 30）。 */
        sim->m_rfrd = (uint16_t)((double)hz10 / 10.0 * 30.0 + 0.5);
        /* 热状态缓升缓降。 */
        {
            int thd = sim->m_thd;
            if (running && thd < 62) thd += 1;
            else if (!running && thd > 25) thd -= 1;
            sim->m_thd = (uint16_t)thd;
        }
        {
            int thr = sim->m_thr;
            if (running && thr < 55) thr += 1;
            else if (!running && thr > 30) thr -= 1;
            sim->m_thr = (uint16_t)thr;
        }
        /* ETI：加减速位（斜坡相位）。 */
        sim->m_eti = (sim->m_phase == Phase_RampUp && running) ? XVfdAtv61_EtiAccel
                   : ((sim->m_phase == Phase_RampDown && running) ? XVfdAtv61_EtiDecel : 0);
    }

    /* ---- 周期故障注入（恒速段；展示横幅/复位按钮） ---- */
    if (!sim->m_lft && running &&
        sim->m_phase == Phase_Run && sim->m_faultMs == 0 &&
        sim->m_cycle > 0 && (sim->m_cycle % SIM_FAULT_EVERY) == 0) {
        sim->m_lft = 9;                         /* OCF 过流。 */
        sim->m_faultMs = SIM_FAULT_MS;
        sim->m_cycle++;                         /* 防同圈重复注入。 */
    }
}

/* ==================== 上报（按声明表摆字节，push 进内存链路） ==================== */

/**
 * @brief 取某语义槽的遥测原生码（ATV61 定点口径）。
 * @param sim 模拟源。
 * @param role 语义槽号。
 * @param outRaw 输出 16 位原生码。
 * @return 本仿真建了该槽返回 true；未建模返回 false（对应字节保持 0）。
 */
static bool simRoleRaw(HsfVfdDemoSim* sim, uint16_t role, uint16_t* outRaw)
{
    switch (role) {
    case XVfdRole_StatusWord:    *outRaw = sim->m_eta;  return true;
    case XVfdRole_AuxStateWord:  *outRaw = sim->m_eti;  return true;
    case XVfdRole_FaultCode:     *outRaw = sim->m_lft;  return true;
    case XVfdRole_OutputFreq:    *outRaw = sim->m_rfr;  return true;
    case XVfdRole_SetFreq:       *outRaw = sim->m_frh;  return true;
    case XVfdRole_OutputCurrent: *outRaw = sim->m_lcr;  return true;
    case XVfdRole_OutputVoltage: *outRaw = sim->m_uop;  return true;
    case XVfdRole_MainsVoltage:  *outRaw = sim->m_uln;  return true;
    case XVfdRole_BusVoltage:    *outRaw = sim->m_vbus; return true;
    case XVfdRole_Torque:        *outRaw = sim->m_otr;  return true;
    case XVfdRole_SpeedRpm:      *outRaw = sim->m_rfrd; return true;
    case XVfdRole_DriveThermal:  *outRaw = sim->m_thd;  return true;
    case XVfdRole_MotorThermal:  *outRaw = sim->m_thr;  return true;
    default: return false;
    }
}

/**
 * @brief 每拍上报：把遥测槽按 ATV61 声明表的块/偏移摆成大端 16 位后逐块 push。
 * @details 块 id、字节偏移、块字节数全部从 XVfdAtv61_ioTable() 读——不在演示
 *          里手抄地址（声明表是唯一事实源）。只写块（周期 0，命令/给定区）
 *          从站不上报，跳过。内存链路无后台节拍：push 就是设备的「一帧」。
 */
static void simPushAll(HsfVfdDemoSim* sim)
{
    const XIoTable* table = XVfdAtv61_ioTable();
    uint8_t buf[XMEMORYLINK_MAX_BLOCK_BYTES];
    int bi;

    if (!sim || !sim->m_link) return;
    for (bi = 0; bi < table->m_blockCount; ++bi) {
        const XIoBlockSpec* bs = &table->m_blocks[bi];
        int pi;
        if (bs->m_periodMs == 0u) continue;     /* 只写块：从站不上报。 */
        memset(buf, 0, sizeof(buf));            /* 未建模槽的字节保持 0。 */
        for (pi = 0; pi < table->m_pointCount; ++pi) {
            const XIoPointSpec* ps = &table->m_points[pi];
            uint16_t raw;
            if (ps->m_blockId != bs->m_id) continue;
            if (ps->m_access != XIoAccess_Read) continue;
            /* 本仿真只建 16 位寄存器（ATV61 表全部点即此口径）。 */
            if (ps->m_desc.m_format != (uint8_t)XIoFormat_U16) continue;
            if (!simRoleRaw(sim, ps->m_role, &raw)) continue;
            buf[ps->m_offset] = (uint8_t)(raw >> 8);            /* 大端：高字节在前 */
            buf[ps->m_offset + 1] = (uint8_t)(raw & 0xFFu);
        }
        (void)XMemoryLink_pushBlock(sim->m_link, bs->m_id, buf, bs->m_byteLen);
    }
}

/* ==================== 收写（从内存链路写记录回放给定） ==================== */

/**
 * @brief 按写单元头找声明表里对应的可写点声明。
 * @param table 声明表。
 * @param head 写单元头（块 id + 位偏移）。
 * @return 点声明；没有可写点落在此位偏移返回 NULL。
 */
static const XIoPointSpec* simWritePointAt(const XIoTable* table, const XIoWriteData* head)
{
    int i;
    for (i = 0; i < table->m_pointCount; ++i) {
        const XIoPointSpec* ps = &table->m_points[i];
        if (ps->m_blockId != head->m_blockId) continue;
        if (ps->m_access != XIoAccess_Write && ps->m_access != XIoAccess_ReadWrite) continue;
        if ((uint32_t)ps->m_offset * 8u != head->m_bitOffset) continue;
        return ps;
    }
    return NULL;
}

/**
 * @brief 回放链路收到的写：更新虚拟从站的给定寄存器（命令字带方向位）。
 * @details 写记录按绝对序号保存（环形覆盖，只留最近 XMEMORYLINK_WRITE_RECORDS
 *          条）：演示用游标 m_writeCursor 记「消费到哪」，落后出窗口只能跳到
 *          窗口头（更旧的记录已被覆盖取不到）。写回放与旧 WriteRole 槽同语义：
 *          命令字只记账（值 + bit11 方向位），剧本相位不受远程命令驱动——
 *          演示页的曲线由剧本主导，与历史行为一致。
 */
static void simConsumeWrites(HsfVfdDemoSim* sim)
{
    const XIoTable* table = XVfdAtv61_ioTable();
    int total;

    if (!sim || !sim->m_link) return;
    total = XMemoryLink_writeCount(sim->m_link);
    if (sim->m_writeCursor + XMEMORYLINK_WRITE_RECORDS < total)
        sim->m_writeCursor = total - XMEMORYLINK_WRITE_RECORDS;
    while (sim->m_writeCursor < total) {
        XIoWriteData head;
        uint8_t buf[8];
        const XIoPointSpec* ps;
        uint32_t byteOff;
        uint16_t raw;
        if (!XMemoryLink_writeAt(sim->m_link, sim->m_writeCursor, &head,
                                 buf, (uint32_t)sizeof(buf))) {
            ++sim->m_writeCursor;       /* 记录已被覆盖取不到：跳过并推进游标。 */
            continue;
        }
        ++sim->m_writeCursor;
        ps = simWritePointAt(table, &head);
        if (!ps) continue;
        if ((head.m_bitOffset % 8u) != 0u) continue;
        byteOff = head.m_bitOffset / 8u;
        if (byteOff + 2u > (uint32_t)sizeof(buf) || byteOff + 2u > head.m_len) continue;
        raw = (uint16_t)(((uint16_t)buf[byteOff] << 8) | (uint16_t)buf[byteOff + 1u]);
        switch (ps->m_role) {
        case XVfdRole_CommandWord:
            sim->m_cmd = raw;
            sim->m_reverse = ((raw >> 11) & 1) != 0;
            break;
        case XVfdRole_FreqSet:   sim->m_lfr1 = raw; break;
        case XVfdRole_SpeedSet:  sim->m_lfrd = raw; break;
        case XVfdRole_AccelTime: sim->m_acc = raw; break;
        case XVfdRole_DecelTime: sim->m_dec = raw; break;
        default: break;                 /* 读点没有写路径。 */
        }
    }
}

/* ==================== 设备信号桥 ==================== */

/* 单通知槽（模拟源单例语义：同刻只有一页在册；connect_2 无接收者路径）。 */
static HsfVfdNotifyFn g_simNotifyCb = NULL;
static void* g_simNotifyPage = NULL;
static const HsfVfdProvider* g_simNotifyProvider = NULL;

/** @brief 设备快照发布 → 页面回调（桥接信号 → 函数表通知）。
 *  @note  connect_2 无接收者对象：sender 即发射方。 */
static void simOnStatusUpdated(XObject* sender, XVarList* args)
{
    (void)args; (void)sender;
    if (g_simNotifyCb && g_simNotifyPage)
        g_simNotifyCb(g_simNotifyProvider, g_simNotifyPage);
}

/* ==================== 对外接口 ==================== */

/* 模块级单例（tick(NULL) 的解析目标；HsfVfdProvider_demo 懒创建后登记）。 */
static HsfVfdDemoSim* g_simInstance = NULL;

void hsfVfdSimSetInstance(HsfVfdDemoSim* sim)
{
    g_simInstance = sim;
}

const XVfdDevice* hsfVfdSimDevice(const HsfVfdDemoSim* sim)
{
    /* NULL=取单例（页面定时器只管拍，不管装配）。 */
    if (!sim) sim = g_simInstance;
    return (sim && sim->m_drive) ? (const XVfdDevice*)sim->m_drive : NULL;
}

XVfdDevice* hsfVfdSimDeviceMut(HsfVfdDemoSim* sim)
{
    return (sim && sim->m_drive) ? (XVfdDevice*)sim->m_drive : NULL;
}

const char* hsfVfdSimFaultText(const HsfVfdDemoSim* sim, uint16_t code)
{
    (void)sim;
    /* 品牌文本查询（ATV61 字母码 + 中文说明）。 */
    return XVfdAtv61_faultText(code);
}

void hsfVfdSimTick(HsfVfdDemoSim* sim)
{
    if (!sim) sim = g_simInstance;      /* NULL=推进模块单例。 */
    if (!sim) return;
    simConsumeWrites(sim);              /* 虚拟从站收写：回放给定寄存器。 */
    simGenerateTelemetry(sim, XDateTime_currentMSecsSinceEpoch());
    simPushAll(sim);                    /* 按声明表逐块上报（设备层照常解码）。 */
}

bool hsfVfdSimSubscribe(HsfVfdDemoSim* sim, HsfVfdNotifyFn cb, void* page)
{
    if (!sim || !cb) return false;
    g_simNotifyCb = cb;
    g_simNotifyPage = page;
    /* provider 表指针由 Provider.c 在注册时经本回填（见 hsfVfdSimSetProvider）。 */
    return true;
}

void hsfVfdSimSetProvider(const HsfVfdProvider* provider)
{
    g_simNotifyProvider = provider;
}

void hsfVfdSimUnsubscribe(HsfVfdDemoSim* sim, void* page)
{
    if (!sim || g_simNotifyPage != page) return;
    g_simNotifyCb = NULL;
    g_simNotifyPage = NULL;
}

HsfVfdDemoSim* hsfVfdSimCreate(void)
{
    HsfVfdDemoSim* sim;

    sim = (HsfVfdDemoSim*)XMemory_malloc(sizeof(HsfVfdDemoSim),
                                         XCLASS_DEFAULT_MEMORY_TYPE);
    if (!sim) return NULL;
    XMemset(sim, 0, sizeof(*sim));
    /* 演示开场即恒速运行（截图/首屏即满数据；后续按剧本循环）。
     * XHSF_VFD_IDLE=1：恒停机态（验证「启动」字样/点动使能等停止态 UI）。 */
    if (XSystem_environment("XHSF_VFD_IDLE")) {
        sim->m_phase = Phase_Stopped;
        sim->m_phaseMs = 0;
    } else {
        sim->m_phase = Phase_Run;
        sim->m_phaseMs = SIM_RAMPUP_MS;
    }
    sim->m_thd = 45;
    sim->m_thr = 40;

    /* ---- 通道组 + 进程内内存链路（演示与测试共用的假从站） ---- */
    sim->m_group = XIoDataGroup_create();
    sim->m_link = XMemoryLink_create();
    if (!sim->m_group || !sim->m_link) goto fail;

    /* ---- ATV61 设备装配：mount = 表校验 + 块/点登记 + 语义槽绑定 + 订阅 ---- */
    sim->m_drive = XVfdAtv61_create();
    if (!sim->m_drive) goto fail;
    if (!XVfdDevice_mount((XVfdDevice*)sim->m_drive, sim->m_group,
                          (XIoLink*)sim->m_link, XVfdAtv61_ioTable())) goto fail;
    /* 写回读拷贝：模拟真设备把给定写进寄存器（显式读能读回）。 */
    XMemoryLink_setWriteEcho(sim->m_link, true);
    XVfdDevice_setStatusInterval((XVfdDevice*)sim->m_drive, 100);
    XObject_connect_2((XObject*)sim->m_drive,
                      XSignal(XVfdDevice_statusUpdated_signal),
                      simOnStatusUpdated);
    /* 内存链路没有后台节拍：start 只起链路服务与质量巡检，
     * 数据由页面定时器 hsfVfdSimTick 每拍 push 上报。 */
    if (!XIoDataGroup_start(sim->m_group)) goto fail;
    return sim;

fail:
    /* 析构顺序：设备先解挂（退订组信号），再删组（组析构只注销链路 sink、
     * 不删链路），最后删链路——链路生命周期须覆盖借用它的组。 */
    if (sim->m_drive) {
        XVfdDevice_detach((XVfdDevice*)sim->m_drive);
        XClassDelete((XClass*)sim->m_drive);
    }
    if (sim->m_group) XClassDelete((XClass*)sim->m_group);
    if (sim->m_link) XClassDelete((XClass*)sim->m_link);
    XMemory_free(sim, XCLASS_DEFAULT_MEMORY_TYPE);
    return NULL;
}

#endif /* XVFD_ON */
