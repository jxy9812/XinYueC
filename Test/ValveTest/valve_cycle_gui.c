/**
 * @file       valve_cycle_gui.c
 * @brief      两路电动球阀 Modbus-RTU 循环稳定性测试工具（独立 GUI 可执行
 *             ValveCycleGui，不并入 XGuiDemo）。
 * @details    现场口径（2026-12-01）：
 *              - CH343 USB-485，缺省 COM17 @115200 8N1；
 *              - 两个 2DI+2DO 阀控模块，站号缺省 10 / 11；
 *              - 两路输出同时置 1 = 开、同时置 0 = 关；
 *              - DI0 = 开到位，DI1 = 关到位。
 *
 *             工具行为：
 *              - “启动”后两个阀各自循环：下发开 -> 等 DI0 -> 停留 -> 下发关
 *                -> 等 DI1 -> 停留 -> 再开……动作间隔可配（缺省 60s，避免
 *                频繁动作）；
 *              - 每次动作有超时（缺省 15s，可配）；超时记一次“动作超时”并强制输出 0/1 切断电源
 *                并停该阀（红色状态），按“启动”可清除故障继续；
 *              - 界面显示每阀当前状态、DO 输出、DI 输入、开/关次数、反馈
 *                超时次数、通信错误次数、最近反馈用时，以及全局请求/错误
 *                计数和链路状态；
 *              - 日志区记录每次动作/反馈/超时/异常。
 *
 *             实现要点：
 *              - 完全异步：串口接收走框架 XSerialPort 的事件驱动（IOCP），
 *                本工具只有一个 200ms 的业务状态机拍，不是串口轮询；
 *              - 同一时刻只允许一条 Modbus 请求在途（RTU 半双工），应答
 *                由 finished 信号驱动；
 *              - 读 DI/线圈统一按 8 点读（部分 2 路模块 qty<8 会回非标短帧）。
 *
 *             用法：ValveCycleGui [--port COM17] [--baud 115200]
 *                                  [--units 10,11] [--interval 60]
 *                                  [--feedback 15] [--disable 10,11] [--autostart]
 *                                  [--mod] [--calib] [--log-file PATH] [--seconds N]
 *                                  [--pos 50,25,75,0] [--sw] [--gpu]
 *             --autostart 自动连接并启动（无头/联调用）；
 *             --mod 启动即切到“调节定位”模式（不自动启动循环）；
 *             --calib 等价 --mod --autostart，连接后自动跑一次初始化校时；
 *             --pos P[,P…] 无人值守定位序列（2026-12-07 新增，隐含
 *                          --calib）：先初始化校时，再按序列依次把 1 号
 *                          阀定位到各目标开度（0/100=限位反馈，中间位=
 *                          开环定时），步间停留 3s；切电源失败等硬停态
 *                          会停住序列等人工，不自动续跑；
 *             --sw/--software 显式整链软件光栅（缺省走框架缺省 GPU，
 *                          swap 异常由驱动层降级渲染兜底）；--gpu 仅为
 *                          兼容旧脚本，行为=缺省；
 *             --seconds N 到点自动退出；--log-file 同步写文本日志；
 *             --shot PATH 渲染约 1s 后存 PNG 并退出（布局验证用）。
 *
 *             2026-12-02 新增「调节定位」模式：
 *             - 0/1 切电源能把电机停住 ⇒ 用驱动时长把球阀停在中间开度，
 *               模拟调节阀；没有绝对位置反馈，中间位是**开环估算**；
 *             - 每阀目标开度 0~100%，全行程/启动死区可配；
 *             - “初始化校时”自动完整跑 回零→全开→关回，实测全开/全关
 *               用时并取平均自动填入“全行程(ms)”，结束停在 0%；
 *             - 定位前先“初始化/回零（DI1）/全开（DI0）”建立基准；
 *             - 中间位驱动 duration = dead + Δ% × (full - dead) / 100，
 *               到时间立即切 0/1；0/100% 仍用限位反馈提前停；
 *             - 到位/超时/通信失败/切电源失败都切 0/1，失败重试并提示人工断电。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>

#if defined(_WIN32)
#include <windows.h> /* SetThreadExecutionState：长跑测试期间阻止系统休眠 */
#else
#include <unistd.h>
#endif

#include "XGuiApplication.h"
#include "XGpuRenderBackend.h" /* 默认框架缺省（GPU，stall 时驱动层降级渲染兜底）；
                                  --sw 显式降软件光栅 */
#include "XApplication.h"
#include "XWidget.h"
#include "XPalette.h"
#include "XColor.h"
#include "XString.h"
#include "XStyle.h"
#include "XObject.h"
#include "XWidget_Protected.h" /* XWidget_paintImage：--shot 离屏取帧 */
#include "XTitleBar_Protected.h" /* 标题栏条高：内容区顶部让位 */
#include "XLabel.h"
#include "XPushButton.h"
#include "XAbstractButton.h"
#include "XCheckBox.h"
#include "XLineEdit.h"
#include "XSpinBox.h"
#include "XComboBox.h"
#include "XScrollArea.h"
#include "XAbstractScrollArea.h"
#include "XPlainTextEdit.h"
#include "XImage.h"
#include "XBoxLayout.h"
#include "XFont.h"
#include "XEventLoop.h"
#include "XTimer.h"
#include "XDateTime.h"
#include "XMemory.h"
#include "XFileDescriptor.h" /* 心跳/卡死诊断：fd 表占用 */
#include "XModbusClient.h"
#include "XModbusDevice.h"
#include "XModbusReply.h"
#include "XModbusDataUnit.h"
#include "XModbusRtuSerialClient.h"
#include "XSerialPort.h"
#include "XVariant.h"

#define MAX_VALVES        2
#define DI_COUNT          8   /* 2 路模块 qty<8 回非标短帧，统一按 8 点读 */
#define COIL_COUNT        8
#define POLL_INTERVAL_MS  200 /* 等待到位期间的 DI 读取间隔 */
#define TICK_MS           200 /* 业务状态机拍 */
#define RTU_TIMEOUT_MS    1000
#define RTU_RETRIES       3

/* 动作超时/未启用/通信故障时的安全输出：两路一个 0 一个 1，现场口径
 * 这种组合会切断电机电源（此前超时后保持 1/1 或 0/0，电机持续堵转烧毁）。
 * 现场若接线相反，只改这两个宏。 */
#define SAFE_STOP_OUT0    0
#define SAFE_STOP_OUT1    1

typedef enum ValveState {
    VS_IDLE = 0,      /* 待机（未启动/手动动作完成） */
    VS_OPENING,       /* 已下发开，等待开到位 */
    VS_OPEN_REST,     /* 开到位，停留中 */
    VS_CLOSING,       /* 已下发关，等待关到位 */
    VS_CLOSE_REST,    /* 关到位，停留中 */
    VS_FAULT,         /* 动作超时（未到位） */
    VS_COMM_FAULT,    /* 通信连续失败 */
    VS_DISABLED       /* 未勾选，不参与测试 */
} ValveState;

typedef struct Valve {
    int        unit;
    ValveState state;
    int        target;            /* 1=开，0=关（当前动作目标） */
    int        manual;            /* 1=手动单次动作（完成后回 IDLE） */
    uint16_t   di[DI_COUNT];
    uint16_t   coils[COIL_COUNT];
    int        openCount;
    int        closeCount;
    int        fbTimeoutCount;
    int        commErrorCount;
    int        consecutiveCommErr;
    int        enabled;           /* 1=勾选参与测试 */
    int        safeStopPending;   /* 1=待强制输出 SAFE_STOP_OUT0/1 切电源 */
    int        safeStopAttempts;  /* 强制输出尝试次数 */
    int        safeStopMax;       /* 最大尝试次数（未勾选阀 3 次，故障阀 10 次） */
    int        safeStopFailed;    /* 1=到位/故障切电源最终失败，需人工断电 */
    int64_t    nextSafeStopMs;    /* 下次允许重试时刻 */
    int64_t    actionStartMs;
    int64_t    restStartMs;
    int64_t    nextPollMs;
    int64_t    lastFeedbackMs;    /* -1 = 无 */
} Valve;

/* ==================== 调节定位（模拟调节阀） ==================== */
typedef enum ModState {
    MOD_IDLE = 0,     /* 空闲；known 表示估算位置是否可用 */
    MOD_MOVING,       /* 中间位定时驱动中 */
    MOD_STOPPING,     /* 已到目标时长，正在写 0/1 切电源 */
    MOD_FAULT         /* 驱动/切电源/通信故障；位置未知，需回零/全开 */
} ModState;

typedef struct ModInfo {
    int      known;          /* 1=curTenth 是有效估算 */
    int      curTenth;       /* 估算开度，0..1000（0.1%） */
    int      startTenth;     /* 本次动作起点 */
    int      targetTenth;    /* 本次动作目标 */
    ModState state;
    int      dir;            /* +1=开，-1=关 */
    int64_t  moveStartMs;
    int      moveDurationMs;
    int      lastMoveMs;     /* 上次定位实际用时 */
    int      moveCount;      /* 完成的中间位定位次数 */
    int      calibActive;    /* 1=初始化校时进行中 */
    int      calibStep;      /* 0=回零，1=全开，2=关回 */
    int      calibPhase;     /* 0=等安全输出收口，1=等限位反馈 */
    int      calibOpenMs;    /* 实测全开时间 */
    int      calibCloseMs;   /* 实测全关时间 */
} ModInfo;

/* ==================== 全局 UI ==================== */
static XWidget*        g_win = NULL;
static XLabel*         g_title = NULL;
static XLabel*         g_linkLabel = NULL;
static XLabel*         g_statLabel = NULL;
static XLineEdit*      g_portEdit = NULL;
static XComboBox*      g_baudCombo = NULL;
static XSpinBox*       g_unitSpin[MAX_VALVES] = { NULL, NULL };
static XSpinBox*       g_intervalSpin = NULL;
static XSpinBox*       g_feedbackSpin = NULL;
static XPushButton*    g_connectBtn = NULL;
static XPushButton*    g_startBtn = NULL;
static XPushButton*    g_stopBtn = NULL;
static XPushButton*    g_resetBtn = NULL;
static XPushButton*    g_openBtn[MAX_VALVES] = { NULL, NULL };
static XPushButton*    g_closeBtn[MAX_VALVES] = { NULL, NULL };
static XCheckBox*      g_enableCheck[MAX_VALVES] = { NULL, NULL };
static XLabel*         g_stateLabel[MAX_VALVES] = { NULL, NULL };
static XLabel*         g_ioLabel[MAX_VALVES] = { NULL, NULL };
static XLabel*         g_countLabel[MAX_VALVES] = { NULL, NULL };
static XLabel*         g_modLabel[MAX_VALVES] = { NULL, NULL };
static XLabel*         g_cardAccent[MAX_VALVES] = { NULL, NULL };
static XLabel*         g_cardTitle[MAX_VALVES] = { NULL, NULL }; /* 站号改动后刷新 */
static XComboBox*      g_modeCombo = NULL;
static XSpinBox*       g_targetSpin[MAX_VALVES] = { NULL, NULL };
static XSpinBox*       g_fullSpin[MAX_VALVES] = { NULL, NULL };
static XSpinBox*       g_deadSpin[MAX_VALVES] = { NULL, NULL };
static XPushButton*    g_modPosBtn[MAX_VALVES] = { NULL, NULL };
static XPushButton*    g_modHomeBtn[MAX_VALVES] = { NULL, NULL };
static XPushButton*    g_modOpenBtn[MAX_VALVES] = { NULL, NULL };
static XPushButton*    g_modCutBtn[MAX_VALVES] = { NULL, NULL };
static XPushButton*    g_modCalibBtn[MAX_VALVES] = { NULL, NULL };
static XPlainTextEdit* g_log = NULL;
/* 当前行内标签的父控件：配置区=白卡 panel，阀卡=各自白卡容器。
 * 控件坐标相对父控件，嵌套布局必须与父控件一致（2026-12-04 实锅：
 * 控件建在 g_win 却塞进 frame 的布局 ⇒ 全部画到窗口左上角、互相重叠）。 */
static XWidget*        g_rowParent = NULL;

/* ==================== 全局业务 ==================== */
static XModbusRtuSerialClient* g_rtu = NULL;
static XModbusReply*           g_pending = NULL;
static int                     g_pendingUnit = 0;
static int                     g_pendingIsWrite = 0;
static int                     g_pendingSafeStop = 0;
static XModbusDataUnit*        g_diUnit = NULL;
static XModbusDataUnit*        g_writeUnit = NULL;
static Valve                   g_valves[MAX_VALVES];
static ModInfo                 g_mod[MAX_VALVES];
static int                     g_modMode = 0;  /* 0=循环测试，1=调节定位 */
static bool                    g_running = false;
static bool                    g_disconnecting = false;
static bool                    g_connectedPrev = false;
static int                     g_req = 0;
static int                     g_ok = 0;
static int                     g_err = 0;
static int                     g_shortWrite = 0; /* 调节定位驱动写用 500ms/1 次 */
static int64_t                 g_startMs = 0;
static int64_t                 g_lastStatusMs = 0;
static XTimer*                 g_tick = NULL;
static XScrollArea*            g_scroll = NULL; /* 滚动壳（2026-12-08） */
static int                     g_logLines = 0;
static int64_t                 g_pendingSinceMs = 0;
static int64_t                 g_lastHeartbeatMs = 0;
static int                     g_stallCount = 0;
static int                     g_exitSeconds = 0; /* 无头验证用，0=常驻 */
static FILE*                   g_logFile = NULL;     /* --log-file 同步落盘 */
static bool                    g_autoStart = false; /* --autostart：建窗后自动连接并启动 */
static bool                    g_autoMod = false;   /* --mod：启动即切调节定位模式 */
static bool                    g_forceSw = false;   /* --sw：显式降软件光栅（GPU 异常时兜底） */
static bool                    g_autoCalib = false; /* --calib：连接后自动跑初始化校时 */
static int                     g_autoPosSeq[16];    /* --pos 序列：各步目标开度（%） */
static int                     g_autoPosSeqN = 0;   /* 序列步数（0=无） */
static int                     g_autoPosStep = 0;   /* 当前步下标 */
static int64_t                 g_autoPosStepDoneMs = 0; /* 本步完成观测时刻（停留窗计时；0=未观测到） */
static int                     g_autoPosAwait = 0;      /* 1=已发步、等收敛（收敛=发步后外门重新成立） */
static const char*             g_disableList = NULL; /* --disable 10,11：不参与测试的站号 */
static const char*             g_shotPath = NULL;   /* --shot 离屏截图后退出 */
static bool                    g_shotDone = false;

static int64_t nowMs(void)
{
    return XDateTime_currentMSecsSinceEpoch();
}

/** @brief 调节模式用 50ms 拍（定时断电精度），循环模式维持 200ms 拍。 */
static void applyTickInterval(void)
{
    if (g_tick) XTimer_setInterval(g_tick, g_modMode ? 50 : TICK_MS);
}

/** @brief fd 表画像（心跳/卡死诊断用）。 */
static void fdStats(int* used, int* timers)
{
    int i;
    *used = *timers = 0;
    for (i = 0; i < XFD_TABLE_SIZE; ++i) {
        XFileDescriptor* d = XFd_get((XFd)i);
        if (!d) continue;
        ++(*used);
        if (XFd_type((XFd)i) == XFD_TYPE_TIMER) ++(*timers);
    }
}

static void logf(const char* fmt, ...)
{
    char text[1024];
    char line[1200];
    va_list ap;
    if (!g_log) return;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    snprintf(line, sizeof(line), "[+%.1fs] %s",
             (double)(nowMs() - g_startMs) / 1000.0, text);
    XPlainTextEdit_appendPlainText(g_log, line);
    if (g_logFile) {
        fprintf(g_logFile, "%s\n", line);
        fflush(g_logFile);
    }
    if (++g_logLines > 600) {
        /* 一次性工具：日志到 600 行清空重来，防止长时间测试把控件拖大。 */
        XPlainTextEdit_setPlainText(g_log, "");
        XPlainTextEdit_appendPlainText(g_log, "[+... ] 日志过长，已清空早期内容");
        g_logLines = 2;
    }
}

static void setFontPx(XWidget* w, int px, bool bold)
{
    XFont f;
    if (!w) return;
    f = XWidget_font(w);
    XFont_setPixelSize(&f, px);
    XFont_setBold(&f, bold);
    XWidget_setFont(w, &f);
    XClassDeinit((XClass*)&f);
}

/* ==================== 主题（浅色卡片 + 深色日志） ==================== */
#define TH_TEXT     0x0F172Au   /* 主文字 */
#define TH_FIELD    0x475569u   /* 字段/次级文字 */
#define TH_MUTED    0x64748Bu   /* 说明文字 */
#define TH_FAINT    0x94A3B8u   /* 禁用/占位 */
#define TH_BLUE     0x2563EBu   /* 主色/定位 */
#define TH_GREEN    0x15803Du   /* 到位/成功 */
#define TH_AMBER    0xB45309u   /* 动作中/停止 */
#define TH_RED      0xDC2626u   /* 故障/危险 */
#define TH_INDIGO   0x4F46E5u   /* 校时 */

/** @brief 标签/自绘文本走调色板（QSS color 不消费文本色）。 */
static void setLabelColor(XWidget* w, uint32_t rgb)
{
    XPalette p;
    XColor c;
    int g;
    if (!w) return;
    p = XWidget_palette(w);
    c = XColor_create_rgb((int)((rgb >> 16) & 0xFF),
                          (int)((rgb >> 8) & 0xFF),
                          (int)(rgb & 0xFF), 255);
    for (g = (int)XPaletteColorGroup_Active;
         g <= (int)XPaletteColorGroup_Current; ++g) {
        XPalette_setColor(&p, (XPaletteColorGroup)g,
                          XPaletteColorRole_WindowText, c);
        XPalette_setColor(&p, (XPaletteColorGroup)g,
                          XPaletteColorRole_Text, c);
    }
    XWidget_setPalette(w, &p);
}

/** @brief 按钮文字色（Active/Inactive 白字或深色；Disabled 统一灰）。 */
static void setButtonTextColor(XPushButton* b, uint32_t rgb)
{
    XPalette p;
    XColor c;
    XColor dis;
    int g;
    if (!b) return;
    p = XWidget_palette((XWidget*)b);
    c = XColor_create_rgb((int)((rgb >> 16) & 0xFF),
                          (int)((rgb >> 8) & 0xFF),
                          (int)(rgb & 0xFF), 255);
    dis = XColor_create_rgb(0x94, 0xA3, 0xB8, 255);
    for (g = (int)XPaletteColorGroup_Active;
         g <= (int)XPaletteColorGroup_Current; ++g) {
        XPalette_setColor(&p, (XPaletteColorGroup)g,
                          XPaletteColorRole_ButtonText, c);
    }
    XPalette_setColor(&p, XPaletteColorGroup_Disabled,
                      XPaletteColorRole_ButtonText, dis);
    XWidget_setPalette((XWidget*)b, &p);
}

typedef enum BtnKind {
    BTN_PRIMARY = 0,   /* 蓝：连接/定位 */
    BTN_SUCCESS,       /* 绿：启动 */
    BTN_WARNING,       /* 琥珀：停止 */
    BTN_ACCENT,        /* 靛：初始化校时 */
    BTN_DANGER         /* 红描边：切电源 */
} BtnKind;

static void styleButton(XPushButton* b, BtnKind kind)
{
    const char* bg = "#2563EB";
    const char* hover = "#1D4ED8";
    const char* pressed = "#1E40AF";
    const char* border = "#1D4ED8";
    uint32_t text = 0xFFFFFFu;
    char css[640];
    XString* s;
    if (!b) return;
    switch (kind) {
    case BTN_SUCCESS:
        bg = "#15803D"; hover = "#166534"; pressed = "#14532D";
        border = "#166534";
        break;
    case BTN_WARNING:
        bg = "#C2410C"; hover = "#9A3412"; pressed = "#7C2D12";
        border = "#9A3412";
        break;
    case BTN_ACCENT:
        bg = "#4F46E5"; hover = "#4338CA"; pressed = "#3730A3";
        border = "#4338CA";
        break;
    case BTN_DANGER:
        bg = "#FFF1F2"; hover = "#FFE4E6"; pressed = "#FECDD3";
        border = "#FCA5A5"; text = 0xB91C1Cu;
        break;
    case BTN_PRIMARY:
    default:
        break;
    }
    snprintf(css, sizeof(css),
             "XPushButton { background-color:%s; border:1px solid %s;"
             " border-radius:7px; padding:4px 10px; }"
             "XPushButton:hover { background-color:%s; border:1px solid %s;"
             " border-radius:7px; padding:4px 10px; }"
             "XPushButton:pressed { background-color:%s; border:1px solid %s;"
             " border-radius:7px; padding:4px 10px; }"
             "XPushButton:disabled { background-color:#F1F5F9;"
             " border:1px solid #CBD5E1; border-radius:7px;"
             " padding:4px 10px; }",
             bg, border, hover, border, pressed, border);
    s = XString_create_utf8(css);
    if (s) {
        XWidget_setStyleSheet((XWidget*)b, s);
        XClassDelete((XClass*)s);
    }
    setButtonTextColor(b, text);
}

/** @brief 白卡容器：#id 只命中容器自身，靠 QSS 描边/圆角，子控件不受影响。 */
static void styleCardContainer(XWidget* w, const char* id, const char* bg)
{
    char css[256];
    XString* name;
    XString* s;
    if (!w || !id) return;
    name = XString_create_utf8(id);
    if (name) {
        XObject_setObjectName((XObject*)w, name);
        XClassDelete((XClass*)name);
    }
    snprintf(css, sizeof(css),
             "#%s { background-color:%s; border:1px solid #DCE4EF;"
             " border-radius:12px; }", id, bg ? bg : "#FFFFFF");
    s = XString_create_utf8(css);
    if (s) {
        XWidget_setStyleSheet(w, s);
        XClassDelete((XClass*)s);
    }
}

/** @brief 小色条（卡片/标题左侧强调）。 */
static XLabel* makeAccentBar(XWidget* parent, int w, int h)
{
    XLabel* bar = XLabel_create_2("", parent, 0);
    if (bar) {
        XWidget_setFixedWidth((XWidget*)bar, w);
        XWidget_setFixedHeight((XWidget*)bar, h);
        XWidget_setBackgroundRole((XWidget*)bar, XPaletteColorRole_Highlight);
        XWidget_setAutoFillBackground((XWidget*)bar, true);
        XWidget_show((XWidget*)bar);
    }
    return bar;
}

/**
 * @brief 1px 描边宿主：普通 XWidget 填 #DCE4EF，内层白卡四周留 1px。
 * @details XFrame 的 paint 只画边框不填背景，用它做卡片底色会透明；
 *          普通 XWidget 的 autoFill 才可靠，所以用“外框色 + 内白卡”两层。
 */
static XWidget* makeBorderHost(XWidget* parent)
{
    XWidget* host = XWidget_create(parent, 0);
    XPalette p;
    XColor c;
    int g;
    if (!host) return NULL;
    p = XWidget_palette(host);
    c = XColor_create_rgb(0xDC, 0xE4, 0xEF, 255);
    for (g = (int)XPaletteColorGroup_Active;
         g <= (int)XPaletteColorGroup_Current; ++g) {
        XPalette_setColor(&p, (XPaletteColorGroup)g,
                          XPaletteColorRole_Window, c);
    }
    XPalette_setColor(&p, XPaletteColorGroup_Disabled,
                      XPaletteColorRole_Window, c);
    XWidget_setPalette(host, &p);
    XWidget_setBackgroundRole(host, XPaletteColorRole_Window);
    XWidget_setAutoFillBackground(host, true);
    XWidget_setSizePolicy(host, XWidgetSizePolicy_Expanding,
                          XWidgetSizePolicy_Preferred);
    return host;
}

/** @brief 应用调色板 + 全局 QSS。建窗前调用，子控件继承。 */
static void applyAppTheme(void)
{
    static const char* css =
        "XLabel { background-color: transparent; }"
        "XCheckBox { background-color: transparent; }"
        "XPushButton { background-color:#FFFFFF; border:1px solid #CBD5E1;"
        " border-radius:7px; padding:4px 10px; }"
        "XPushButton:hover { background-color:#F8FAFC; border:1px solid #94A3B8;"
        " border-radius:7px; padding:4px 10px; }"
        "XPushButton:pressed { background-color:#E2E8F0;"
        " border:1px solid #94A3B8; border-radius:7px; padding:4px 10px; }"
        "XPushButton:disabled { background-color:#F1F5F9;"
        " border:1px solid #CBD5E1; border-radius:7px; padding:4px 10px; }"
        "XLineEdit { background-color:#FFFFFF; border:1px solid #CBD5E1;"
        " border-radius:7px; padding:3px 8px; }"
        "XLineEdit:disabled { background-color:#F1F5F9;"
        " border:1px solid #D8E0EA; border-radius:7px; padding:3px 8px; }"
        "XSpinBox { background-color:#FFFFFF; border:1px solid #CBD5E1;"
        " border-radius:7px; padding:3px 6px; }"
        "XSpinBox:disabled { background-color:#F1F5F9;"
        " border:1px solid #D8E0EA; border-radius:7px; padding:3px 6px; }"
        "XComboBox { border:1px solid #CBD5E1;"
        " border-radius:7px; padding:3px 8px; }"
        "XComboBox:disabled { background-color:#F1F5F9;"
        " border:1px solid #D8E0EA; border-radius:7px; padding:3px 8px; }";
    XPalette pal;
    XPaletteColorGroup g;
    XPalette_init_default(&pal);
    for (g = XPaletteColorGroup_Active; g <= XPaletteColorGroup_Current; ++g) {
        XPalette_setColor(&pal, g, XPaletteColorRole_Window,
                          XColor_create_rgb(0xEE, 0xF2, 0xF8, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_Base,
                          XColor_create_rgb(0xFF, 0xFF, 0xFF, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_AlternateBase,
                          XColor_create_rgb(0xF8, 0xFA, 0xFC, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_Button,
                          XColor_create_rgb(0xFF, 0xFF, 0xFF, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_WindowText,
                          XColor_create_rgb(0x0F, 0x17, 0x2A, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_Text,
                          XColor_create_rgb(0x0F, 0x17, 0x2A, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_ButtonText,
                          XColor_create_rgb(0x33, 0x41, 0x55, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_Highlight,
                          XColor_create_rgb(0x25, 0x63, 0xEB, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_HighlightedText,
                          XColor_create_rgb(0xFF, 0xFF, 0xFF, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_Accent,
                          XColor_create_rgb(0x25, 0x63, 0xEB, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_Link,
                          XColor_create_rgb(0x25, 0x63, 0xEB, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_PlaceholderText,
                          XColor_create_rgb(0x94, 0xA3, 0xB8, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_Dark,
                          XColor_create_rgb(0xCB, 0xD5, 0xE1, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_Light,
                          XColor_create_rgb(0xFF, 0xFF, 0xFF, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_Mid,
                          XColor_create_rgb(0xE2, 0xE8, 0xF0, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_Midlight,
                          XColor_create_rgb(0xF1, 0xF5, 0xF9, 255));
        XPalette_setColor(&pal, g, XPaletteColorRole_Shadow,
                          XColor_create_rgb(0x94, 0xA3, 0xB8, 255));
    }
    XPalette_setColor(&pal, XPaletteColorGroup_Disabled,
                      XPaletteColorRole_Window,
                      XColor_create_rgb(0xEE, 0xF2, 0xF7, 255));
    XPalette_setColor(&pal, XPaletteColorGroup_Disabled,
                      XPaletteColorRole_Base,
                      XColor_create_rgb(0xFF, 0xFF, 0xFF, 255));
    XPalette_setColor(&pal, XPaletteColorGroup_Disabled,
                      XPaletteColorRole_Button,
                      XColor_create_rgb(0xEE, 0xF2, 0xF7, 255));
    XPalette_setColor(&pal, XPaletteColorGroup_Disabled,
                      XPaletteColorRole_WindowText,
                      XColor_create_rgb(0x94, 0xA3, 0xB8, 255));
    XPalette_setColor(&pal, XPaletteColorGroup_Disabled,
                      XPaletteColorRole_Text,
                      XColor_create_rgb(0x94, 0xA3, 0xB8, 255));
    XPalette_setColor(&pal, XPaletteColorGroup_Disabled,
                      XPaletteColorRole_ButtonText,
                      XColor_create_rgb(0x94, 0xA3, 0xB8, 255));
    XPalette_setColor(&pal, XPaletteColorGroup_Disabled,
                      XPaletteColorRole_Highlight,
                      XColor_create_rgb(0xCB, 0xD5, 0xE1, 255));
    XPalette_setColor(&pal, XPaletteColorGroup_Disabled,
                      XPaletteColorRole_HighlightedText,
                      XColor_create_rgb(0xFF, 0xFF, 0xFF, 255));
    XGuiApplication_setPalette(&pal);
    XApplication_setStyleSheet_2(css);
    /* 首次安装必须直接进样式表样式；只走应用存档路径时，若尚未安装
     * stylesheet style，输入框/默认按钮的全局规则会静默不生效。 */
    XStyle_installStyleSheet(css);
}

static XLabel* makeLabel(XWidget* parent, const char* text, int px, bool bold)
{
    XLabel* lbl = XLabel_create_2(text, parent, 0);
    if (lbl) {
        if (px > 0) {
            setFontPx((XWidget*)lbl, px, bold);
            /* 标签默认 sizeHint 按旧字体算，放大字号后布局只给一行老高度
             * ⇒ 标题/状态被下一行盖住。最小高度按字号钉死。 */
            XWidget_setFixedHeight((XWidget*)lbl, px + 14);
        }
        setLabelColor((XWidget*)lbl, TH_FIELD);
        XWidget_show((XWidget*)lbl);
    }
    return lbl;
}

static XPushButton* makeButton(XWidget* parent, const char* text, int width)
{
    XPushButton* btn = XPushButton_create(parent, 0);
    if (btn) {
        XPushButton_setText_2(btn, text);
        XWidget_setFixedWidth((XWidget*)btn, width);
        XWidget_setFixedHeight((XWidget*)btn, 30);
        XWidget_show((XWidget*)btn);
    }
    return btn;
}

static XSpinBox* makeSpin(XWidget* parent, int minV, int maxV, int value, int width)
{
    XSpinBox* spin = XSpinBox_create(parent, 0);
    if (spin) {
        XSpinBox_setRange(spin, minV, maxV);
        XSpinBox_setValue(spin, value);
        XWidget_setFixedWidth((XWidget*)spin, width);
        XWidget_setFixedHeight((XWidget*)spin, 30);
        XWidget_show((XWidget*)spin);
    }
    return spin;
}

/* ==================== 状态文本 ==================== */
static const char* valveStateText(const Valve* v)
{
    if (!v) return "";
    switch (v->state) {
    case VS_IDLE:        return "待机";
    case VS_OPENING:     return "正在开阀...";
    case VS_OPEN_REST:   return "开到位·已断电源";
    case VS_CLOSING:     return "正在关阀...";
    case VS_CLOSE_REST:  return "关到位·已断电源";
    case VS_FAULT:       return "动作超时（已切电源）";
    case VS_COMM_FAULT:  return "通信故障";
    case VS_DISABLED:    return "未启用（不参与测试）";
    default:             return "未知";
    }
}

static bool linkConnected(void)
{
    return g_rtu && XModbusDevice_state((XModbusDevice*)g_rtu) ==
                    XModbusDevice_ConnectedState;
}

/** @brief 是否有动作/请求在途（切模式与控件使能判断用）。 */
static bool modBusy(void)
{
    int i;
    if (g_pending) return true;
    for (i = 0; i < MAX_VALVES; ++i) {
        if (g_mod[i].state == MOD_MOVING || g_mod[i].state == MOD_STOPPING)
            return true;
        if (g_mod[i].calibActive)
            return true;
        if (g_valves[i].enabled && g_valves[i].safeStopPending)
            return true;
        if (g_valves[i].enabled && g_valves[i].safeStopFailed)
            return true;
        if (g_valves[i].state == VS_OPENING || g_valves[i].state == VS_CLOSING)
            return true;
    }
    return false;
}

static void valveUIUpdate(int idx)
{
    Valve* v = &g_valves[idx];
    ModInfo* m = &g_mod[idx];
    char buf[512];
    int64_t now = nowMs();
    if (!g_stateLabel[idx]) return;

    /* 大状态字带倒计时/已等时长：60s 停留期里用户能一眼看出“不是卡死”。 */
    if (g_modMode && m->state == MOD_MOVING) {
        int64_t elapsed = now - m->moveStartMs;
        if (elapsed < 0) elapsed = 0;
        if (elapsed > m->moveDurationMs) elapsed = m->moveDurationMs;
        snprintf(buf, sizeof(buf), "正在定位 → %.1f%% · 已走 %.1fs/%.1fs",
                 m->targetTenth / 10.0,
                 (double)elapsed / 1000.0,
                 (double)m->moveDurationMs / 1000.0);
        XLabel_setText_2(g_stateLabel[idx], buf);
    } else if (g_modMode && m->state == MOD_STOPPING) {
        snprintf(buf, sizeof(buf), "到目标 %.1f%% · 切 0/1 电源中...",
                 m->targetTenth / 10.0);
        XLabel_setText_2(g_stateLabel[idx], buf);
    } else if (g_modMode && m->state == MOD_FAULT) {
        XLabel_setText_2(g_stateLabel[idx], "调节故障 · 位置未知（请回零/全开）");
    } else if (g_modMode && m->calibActive) {
        const char* step = (m->calibStep == 0)
            ? "回零" : (m->calibStep == 1 ? "全开" : "关回");
        snprintf(buf, sizeof(buf), "初始化校时 %d/3 · %s",
                 m->calibStep + 1, step);
        XLabel_setText_2(g_stateLabel[idx], buf);
    } else if (v->state == VS_OPEN_REST || v->state == VS_CLOSE_REST) {
        int64_t interval = g_intervalSpin ? XSpinBox_value(g_intervalSpin) : 60;
        int64_t left = interval * 1000 - (now - v->restStartMs);
        const char* next = (v->state == VS_OPEN_REST) ? "关阀" : "开阀";
        if (left < 0) left = 0;
        if (v->safeStopFailed) {
            snprintf(buf, sizeof(buf), "%s到位 · 切电源失败（请人工断电）",
                     (v->state == VS_OPEN_REST) ? "开" : "关");
        } else {
            snprintf(buf, sizeof(buf), "%s到位 · 已断电源 · 等待 %llds 后%s",
                     (v->state == VS_OPEN_REST) ? "开" : "关",
                     (long long)(left / 1000), next);
        }
        XLabel_setText_2(g_stateLabel[idx], buf);
    } else if (v->state == VS_OPENING || v->state == VS_CLOSING) {
        int64_t elapsed = (now - v->actionStartMs) / 1000;
        snprintf(buf, sizeof(buf), "%s · 已等 %llds",
                 (v->state == VS_OPENING) ? "正在开阀" : "正在关阀",
                 (long long)elapsed);
        XLabel_setText_2(g_stateLabel[idx], buf);
    } else {
        XLabel_setText_2(g_stateLabel[idx], valveStateText(v));
    }
    {
        uint32_t stateColor = TH_MUTED;
        if (g_modMode && m->calibActive) stateColor = TH_INDIGO;
        else if (g_modMode && m->state == MOD_MOVING) stateColor = TH_BLUE;
        else if (g_modMode && m->state == MOD_STOPPING) stateColor = TH_AMBER;
        else if (g_modMode && m->state == MOD_FAULT) stateColor = TH_RED;
        else if (v->safeStopFailed) stateColor = TH_RED;
        else {
            switch (v->state) {
            case VS_OPENING:
            case VS_CLOSING:     stateColor = TH_AMBER; break;
            case VS_OPEN_REST:
            case VS_CLOSE_REST:  stateColor = TH_GREEN; break;
            case VS_FAULT:
            case VS_COMM_FAULT:  stateColor = TH_RED; break;
            case VS_DISABLED:    stateColor = TH_FAINT; break;
            default:             stateColor = TH_MUTED; break;
            }
        }
        setLabelColor((XWidget*)g_stateLabel[idx], stateColor);
    }

    snprintf(buf, sizeof(buf),
             "DO0=%u DO1=%u    DI: 开到位=%u 关到位=%u",
             (unsigned)v->coils[0], (unsigned)v->coils[1],
             (unsigned)v->di[0], (unsigned)v->di[1]);
    XLabel_setText_2(g_ioLabel[idx], buf);

    if (v->lastFeedbackMs >= 0) {
        snprintf(buf, sizeof(buf),
                 "开 %d 次 | 关 %d 次 | 动作超时 %d | 通信错 %d | 最近反馈 %.2fs",
                 v->openCount, v->closeCount, v->fbTimeoutCount,
                 v->commErrorCount, (double)v->lastFeedbackMs / 1000.0);
    } else {
        snprintf(buf, sizeof(buf),
                 "开 %d 次 | 关 %d 次 | 动作超时 %d | 通信错 %d | 最近反馈 --",
                 v->openCount, v->closeCount, v->fbTimeoutCount,
                 v->commErrorCount);
    }
    XLabel_setText_2(g_countLabel[idx], buf);

    if (g_modLabel[idx]) {
        int targetTenth = m->targetTenth;
        int estTenth = m->curTenth;
        if (m->state == MOD_IDLE && g_targetSpin[idx])
            targetTenth = XSpinBox_value(g_targetSpin[idx]) * 10;
        if (m->state == MOD_MOVING && m->moveDurationMs > 0) {
            int64_t elapsed = now - m->moveStartMs;
            int delta = m->targetTenth - m->startTenth;
            if (elapsed < 0) elapsed = 0;
            if (elapsed > m->moveDurationMs) elapsed = m->moveDurationMs;
            estTenth = m->startTenth +
                       (int)((int64_t)delta * elapsed / m->moveDurationMs);
        }
        if (m->calibActive) {
            if (m->calibOpenMs > 0 || m->calibCloseMs > 0) {
                snprintf(buf, sizeof(buf),
                         "校时：开 %.2fs / 关 %.2fs（进行中）",
                         m->calibOpenMs / 1000.0, m->calibCloseMs / 1000.0);
            } else {
                snprintf(buf, sizeof(buf),
                         "校时：进行中（回零/全开/关回）");
            }
        } else if (v->safeStopFailed) {
            snprintf(buf, sizeof(buf), "调节：切电源失败（请人工断电）");
        } else if (m->state == MOD_MOVING) {
            snprintf(buf, sizeof(buf),
                     "调节：估算 %.1f%% → 目标 %.1f%% | 定位 %d 次",
                     estTenth / 10.0, m->targetTenth / 10.0, m->moveCount);
        } else if (m->state == MOD_STOPPING) {
            snprintf(buf, sizeof(buf), "调节：到目标，切 0/1 电源中...");
        } else if (m->state == MOD_FAULT) {
            snprintf(buf, sizeof(buf), "调节：位置未知（请回零或全开）");
        } else if (v->state == VS_OPENING || v->state == VS_CLOSING) {
            snprintf(buf, sizeof(buf), "调节：%s中（等限位反馈）",
                     v->state == VS_OPENING ? "全开" : "回零");
        } else if (m->known) {
            if (m->calibOpenMs > 0 && m->calibCloseMs > 0) {
                snprintf(buf, sizeof(buf),
                         "调节：估算 %.1f%%（目标 %.1f%%）| 定位 %d 次 | "
                         "校时 开%.1fs/关%.1fs",
                         m->curTenth / 10.0, targetTenth / 10.0, m->moveCount,
                         m->calibOpenMs / 1000.0, m->calibCloseMs / 1000.0);
            } else {
                snprintf(buf, sizeof(buf),
                         "调节：估算 %.1f%%（目标 %.1f%%）| 定位 %d 次",
                         m->curTenth / 10.0, targetTenth / 10.0, m->moveCount);
            }
        } else {
            snprintf(buf, sizeof(buf), "调节：估算 --（先初始化/回零/全开）");
        }
        XLabel_setText_2(g_modLabel[idx], buf);
        {
            uint32_t modColor = TH_MUTED;
            if (m->calibActive) modColor = TH_INDIGO;
            else if (v->safeStopFailed) modColor = TH_RED;
            else if (m->state == MOD_MOVING) modColor = TH_BLUE;
            else if (m->state == MOD_STOPPING) modColor = TH_AMBER;
            else if (m->state == MOD_FAULT) modColor = TH_RED;
            else if (m->known) modColor = TH_FIELD;
            setLabelColor((XWidget*)g_modLabel[idx], modColor);
        }
    }
}

static void uiUpdate(void)
{
    char buf[512];
    int i;
    bool connected = g_rtu && XModbusDevice_state((XModbusDevice*)g_rtu) ==
                                  XModbusDevice_ConnectedState;
    if (g_linkLabel) {
        const char* link = "未连接";
        uint32_t linkColor = TH_MUTED;
        if (g_rtu) {
            switch (XModbusDevice_state((XModbusDevice*)g_rtu)) {
            case XModbusDevice_ConnectedState:
                link = "已连接"; linkColor = TH_GREEN; break;
            case XModbusDevice_ConnectingState:
                link = "连接/重连中"; linkColor = TH_AMBER; break;
            case XModbusDevice_UnconnectedState:
                link = "未连接"; linkColor = TH_FAINT; break;
            default: link = "未知"; break;
            }
        }
        snprintf(buf, sizeof(buf), "● 链路：%s    串口：%s", link,
                 g_portEdit ? XLineEdit_text(g_portEdit) : "-");
        XLabel_setText_2(g_linkLabel, buf);
        setLabelColor((XWidget*)g_linkLabel, linkColor);
    }
    if (g_statLabel) {
        XMemoryStatistics ms = XMemory_statistics_2(XMEMORY_TYPE_MULTIPOOL);
        snprintf(buf, sizeof(buf),
                 "请求 %d | 成功 %d | 错误 %d | 池 %zu/%zu",
                 g_req, g_ok, g_err, ms.poolUsedBytes, ms.poolTotalBytes);
        XLabel_setText_2(g_statLabel, buf);
    }
    for (i = 0; i < MAX_VALVES; ++i) {
        valveUIUpdate(i);
        if (g_cardAccent[i]) {
            XWidget_setBackgroundRole((XWidget*)g_cardAccent[i],
                g_valves[i].enabled ? XPaletteColorRole_Highlight
                                    : XPaletteColorRole_Mid);
            XWidget_update((XWidget*)g_cardAccent[i]);
        }
    }
    {
        bool busy = modBusy();
        if (g_startBtn)
            XWidget_setEnabled((XWidget*)g_startBtn, !g_running && !g_modMode);
        if (g_stopBtn)
            XWidget_setEnabled((XWidget*)g_stopBtn,
                               g_running || (g_modMode && connected));
        if (g_modeCombo)
            XWidget_setEnabled((XWidget*)g_modeCombo, !g_running && !busy);
        /* 运行中锁死节拍/超时输入：窗口可见时滚轮或点箭头会改值，导致
         * “60s 间隔跑成长休息”（2026-12-01 1h GPU 实跑抓到 300s 间隔）。
         * 要改先按“停止”。 */
        if (g_intervalSpin)
            XWidget_setEnabled((XWidget*)g_intervalSpin,
                               !g_running && !g_modMode);
        if (g_feedbackSpin)
            XWidget_setEnabled((XWidget*)g_feedbackSpin,
                               !g_running && !g_modMode);
        if (g_connectBtn) {
            XPushButton_setText_2(g_connectBtn, connected ? "断开" : "连接");
        }
        for (i = 0; i < MAX_VALVES; ++i) {
            Valve* v = &g_valves[i];
            ModInfo* m = &g_mod[i];
            bool cycleManualOk = !g_running && !g_modMode && connected &&
                                 v->enabled;
            bool modIdle = g_modMode && !g_running && connected && v->enabled &&
                           !g_pending && !v->safeStopPending &&
                           !v->safeStopFailed && !m->calibActive &&
                           m->state != MOD_MOVING && m->state != MOD_STOPPING;
            bool modTargetOk = modIdle && m->state == MOD_IDLE && m->known;
            bool modRecoverOk = modIdle &&
                                (m->state == MOD_IDLE || m->state == MOD_FAULT);
            bool modCutOk = g_modMode && connected && v->enabled;
            bool modCalibOk = g_modMode && !g_running && connected &&
                              v->enabled && !g_pending && !v->safeStopPending &&
                              !v->safeStopFailed && !m->calibActive &&
                              m->state != MOD_MOVING &&
                              m->state != MOD_STOPPING &&
                              v->state != VS_OPENING &&
                              v->state != VS_CLOSING;
            if (g_openBtn[i])
                XWidget_setEnabled((XWidget*)g_openBtn[i], cycleManualOk);
            if (g_closeBtn[i])
                XWidget_setEnabled((XWidget*)g_closeBtn[i], cycleManualOk);
            if (g_enableCheck[i])
                XWidget_setEnabled((XWidget*)g_enableCheck[i],
                                   !g_running && !busy);
            if (g_targetSpin[i])
                XWidget_setEnabled((XWidget*)g_targetSpin[i], modTargetOk);
            if (g_modPosBtn[i])
                XWidget_setEnabled((XWidget*)g_modPosBtn[i], modTargetOk);
            if (g_modHomeBtn[i])
                XWidget_setEnabled((XWidget*)g_modHomeBtn[i], modRecoverOk);
            if (g_modOpenBtn[i])
                XWidget_setEnabled((XWidget*)g_modOpenBtn[i], modRecoverOk);
            if (g_modCutBtn[i])
                XWidget_setEnabled((XWidget*)g_modCutBtn[i], modCutOk);
            if (g_modCalibBtn[i])
                XWidget_setEnabled((XWidget*)g_modCalibBtn[i], modCalibOk);
            if (g_fullSpin[i])
                XWidget_setEnabled((XWidget*)g_fullSpin[i],
                                   g_modMode && v->enabled && !g_running &&
                                   !m->calibActive &&
                                   m->state != MOD_MOVING &&
                                   m->state != MOD_STOPPING);
            if (g_deadSpin[i])
                XWidget_setEnabled((XWidget*)g_deadSpin[i],
                                   g_modMode && v->enabled && !g_running &&
                                   !m->calibActive &&
                                   m->state != MOD_MOVING &&
                                   m->state != MOD_STOPPING);
        }
    }
}

/* ==================== 串口/请求 ==================== */
static bool rtuConnect(void)
{
    XVariant* v;
    const char* port;
    int baud;
    int i;
    if (g_rtu) return true;
    /* 站号以界面为准：断开态站号框可编辑，连接前同步一次。此前
     * g_valves[i].unit 只在建页和 --units 时写入 ⇒ 界面改站号后请求仍发
     * 往旧站号，卡片标题也停在旧值（2026-12-07 第十一轮体检修正）。 */
    for (i = 0; i < MAX_VALVES; ++i) {
        if (g_unitSpin[i]) g_valves[i].unit = XSpinBox_value(g_unitSpin[i]);
        if (g_cardTitle[i]) {
            char buf[64];
            snprintf(buf, sizeof(buf), "电动球阀 %d（站号 %d）",
                     i + 1, g_valves[i].unit);
            XLabel_setText_2(g_cardTitle[i], buf);
        }
    }
    port = g_portEdit ? XLineEdit_text(g_portEdit) : "COM17";
    if (!port || !port[0]) port = "COM17";
    baud = 115200;
    if (g_baudCombo) {
        const char* t = XComboBox_currentText_2(g_baudCombo);
        if (t && t[0]) baud = atoi(t);
    }
    g_rtu = XModbusRtuSerialClient_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!g_rtu) {
        logf("RTU 客户端创建失败");
        return false;
    }
    v = XVariant_create_utf8_str(port);
    XModbusDevice_setConnectionParameter((XModbusDevice*)g_rtu,
        XModbusDevice_SerialPortNameParameter, v);
    XClassDelete((XClass*)v);
    v = XVariant_create_int(baud);
    XModbusDevice_setConnectionParameter((XModbusDevice*)g_rtu,
        XModbusDevice_SerialBaudRateParameter, v);
    XClassDelete((XClass*)v);
    v = XVariant_create_int((int)XSerialPort_Data8);
    XModbusDevice_setConnectionParameter((XModbusDevice*)g_rtu,
        XModbusDevice_SerialDataBitsParameter, v);
    XClassDelete((XClass*)v);
    v = XVariant_create_int((int)XSerialPort_NoParity);
    XModbusDevice_setConnectionParameter((XModbusDevice*)g_rtu,
        XModbusDevice_SerialParityParameter, v);
    XClassDelete((XClass*)v);
    v = XVariant_create_int((int)XSerialPort_OneStop);
    XModbusDevice_setConnectionParameter((XModbusDevice*)g_rtu,
        XModbusDevice_SerialStopBitsParameter, v);
    XClassDelete((XClass*)v);
    XModbusClient_setTimeout((XModbusClient*)g_rtu, RTU_TIMEOUT_MS);
    XModbusClient_setNumberOfRetries((XModbusClient*)g_rtu, RTU_RETRIES);
    XModbusClient_setAutoReconnect((XModbusClient*)g_rtu, true);
    XModbusClient_setReconnectInterval((XModbusClient*)g_rtu, 2000);
    if (!XModbusDevice_connectDevice((XModbusDevice*)g_rtu)) {
        logf("串口 %s 打开失败（被占用/不存在/权限不足），错误=%d",
             port, (int)XModbusDevice_error((XModbusDevice*)g_rtu));
        XObject_deleteLater((XObject*)g_rtu);
        g_rtu = NULL;
        return false;
    }
    g_connectedPrev = true;
    for (i = 0; i < MAX_VALVES; ++i) {
        Valve* v = &g_valves[i];
        v->consecutiveCommErr = 0;
        if (v->enabled) {
            v->state = VS_IDLE;
            if (g_modMode) {
                /* 调节模式连上先切一次 0/1，防止上次异常退出留下 1/1/0/0。 */
                v->safeStopPending = 1;
                v->safeStopMax = 3;
                v->safeStopAttempts = 0;
                v->nextSafeStopMs = 0;
                v->safeStopFailed = 0;
            }
        } else {
            /* 未勾选的阀：连上就先请求切电源，避免带着 1/1 或 0/0 通电。 */
            v->state = VS_DISABLED;
            v->safeStopPending = 1;
            v->safeStopMax = 3;
            v->safeStopAttempts = 0;
            v->nextSafeStopMs = 0;
        }
    }
    logf("串口 %s @%d 已打开（站 %d / %d）", port, baud,
         g_valves[0].unit, g_valves[1].unit);
    if (g_portEdit) XWidget_setEnabled((XWidget*)g_portEdit, false);
    if (g_baudCombo) XWidget_setEnabled((XWidget*)g_baudCombo, false);
    for (i = 0; i < MAX_VALVES; ++i)
        if (g_unitSpin[i]) XWidget_setEnabled((XWidget*)g_unitSpin[i], false);
    return true;
}

static void modCalibFail(int idx, const char* why); /* 定义于调节定位节 */

static void rtuDisconnect(void)
{
    int i;
    if (!g_rtu) return;
    g_running = false;
    g_disconnecting = true;
    logf("断开串口");
    /* 先关自动重连：旧客户端即将 deleteLater，重连定时器若还活着会与
     * 新客户端抢同一个 COM 口（强制重连路径必踩）。 */
    XModbusClient_setAutoReconnect((XModbusClient*)g_rtu, false);
    XModbusDevice_disconnectDevice((XModbusDevice*)g_rtu);
    g_disconnecting = false;
    g_pending = NULL;
    g_pendingSinceMs = 0;
    XObject_deleteLater((XObject*)g_rtu);
    g_rtu = NULL;
    g_connectedPrev = false;
    if (g_portEdit) XWidget_setEnabled((XWidget*)g_portEdit, true);
    if (g_baudCombo) XWidget_setEnabled((XWidget*)g_baudCombo, true);
    for (i = 0; i < MAX_VALVES; ++i) {
        if (g_unitSpin[i]) XWidget_setEnabled((XWidget*)g_unitSpin[i], true);
        /* 断链即取消校时：modCalibTick 的「IDLE=到位」判据只对未断链会话
         * 成立——强制重连会把 OPENING/CLOSING 打回 IDLE，不取消的话下一拍
         * 会拿旧 lastFeedbackMs（或 -1）冒充实测行程，错值过 100ms 异常门
         * 后自动填进全行程 ⇒ 之后所有开环定位时长系统性偏差。 */
        if (g_mod[i].calibActive)
            modCalibFail(i, "链路断开，行程数据不可信");
        if (g_mod[i].state == MOD_MOVING || g_mod[i].state == MOD_STOPPING ||
            g_valves[i].state == VS_OPENING || g_valves[i].state == VS_CLOSING) {
            g_mod[i].state = MOD_IDLE;
            g_mod[i].known = 0;
        }
        g_valves[i].state = g_valves[i].enabled ? VS_IDLE : VS_DISABLED;
    }
}

/** @brief 处理一条已收口的 Reply（成功/失败）。 */
static void processReply(XModbusReply* reply, int isWrite, int unit, int safeStop)
{
    Valve* v = NULL;
    int i;
    int vi = -1;
    XModbusDevice_Error err;
    for (i = 0; i < MAX_VALVES; ++i) {
        if (g_valves[i].unit == unit) { v = &g_valves[i]; vi = i; break; }
    }
    if (!reply) { ++g_err; return; }
    err = XModbusReply_error(reply);
    if (err != XModbusDevice_NoError) {
        ++g_err;
        if (v) {
            ++v->commErrorCount;
            ++v->consecutiveCommErr;
            if (safeStop) {
                /* 切电源请求失败：恢复正常超时/重试参数，按次数退避；达到
                 * 上限就停止重试（模块离线时重试只会占着总线，好阀也被拖
                 * 成超时）。 */
                XModbusClient_setTimeout((XModbusClient*)g_rtu, RTU_TIMEOUT_MS);
                XModbusClient_setNumberOfRetries((XModbusClient*)g_rtu, RTU_RETRIES);
                ++v->safeStopAttempts;
                if (vi >= 0 && g_mod[vi].state == MOD_STOPPING)
                    g_mod[vi].known = 0;   /* 停晚了，实际位置已不可信 */
                if (v->safeStopAttempts >= v->safeStopMax) {
                    v->safeStopPending = 0;
                    if (v->enabled) {
                        v->safeStopFailed = 1;
                        logf("站 %d 远程切电源失败 %d 次，停止重试；请人工断电",
                             unit, v->safeStopAttempts);
                    } else {
                        logf("站 %d 未勾选阀远程切电源失败 %d 次（未响应），"
                             "停止重试；请人工断电",
                             unit, v->safeStopAttempts);
                    }
                    if (vi >= 0 && g_mod[vi].state == MOD_STOPPING) {
                        g_mod[vi].state = MOD_FAULT;
                        logf("站 %d 调节切电源失败，位置未知；请人工断电/回零",
                             unit);
                    }
                } else {
                    int shift = v->safeStopAttempts;
                    int64_t delay = (shift >= 5) ? 30000 : (1000LL << shift);
                    v->safeStopPending = 1;
                    v->nextSafeStopMs = nowMs() + delay;
                    logf("站 %d 强制输出失败（第 %d/%d 次，错误=%d），%llds 后重试",
                         unit, v->safeStopAttempts, v->safeStopMax, (int)err,
                         (long long)(delay / 1000));
                }
                return;
            }
            logf("站 %d %s失败：错误=%d（连续 %d 次）", unit,
                 isWrite ? "写线圈" : "读 DI", (int)err,
                 v->consecutiveCommErr);
            if (isWrite && vi >= 0 && g_mod[vi].state == MOD_MOVING) {
                /* 定位驱动写失败（或应答丢失）：不能按时间估算位置。 */
                g_mod[vi].state = MOD_FAULT;
                g_mod[vi].known = 0;
                v->safeStopPending = 1;
                v->safeStopMax = 3;
                v->safeStopAttempts = 0;
                v->nextSafeStopMs = 0;
                logf("站 %d 调节驱动写失败，位置未知；请求切电源", unit);
            }
            if (isWrite && g_modMode && vi >= 0 &&
                (v->state == VS_OPENING || v->state == VS_CLOSING)) {
                /* 调节模式的全开/回零写失败：命令可能已到也可能没到，
                 * 位置不可信；取消等限位并切电源。 */
                g_mod[vi].state = MOD_FAULT;
                g_mod[vi].known = 0;
                if (g_mod[vi].calibActive) {
                    g_mod[vi].calibActive = 0;
                    logf("站 %d 初始化校时失败：限位动作写失败", unit);
                }
                v->state = VS_IDLE;
                v->safeStopPending = 1;
                v->safeStopMax = 3;
                v->safeStopAttempts = 0;
                v->nextSafeStopMs = 0;
                logf("站 %d 调节限位动作写失败，位置未知；请求切电源", unit);
            }
            if (v->consecutiveCommErr >= 3) {
                v->state = VS_COMM_FAULT;
                v->safeStopPending = 1;
                v->safeStopMax = 10;
                v->safeStopAttempts = 0;
                v->nextSafeStopMs = 0;
                if (vi >= 0) {
                    g_mod[vi].state = MOD_FAULT;
                    g_mod[vi].known = 0;
                    if (g_mod[vi].calibActive) {
                        g_mod[vi].calibActive = 0;
                        logf("站 %d 初始化校时失败：通信故障", unit);
                    }
                }
                logf("站 %d 连续 3 次通信失败，停止该阀并强制输出 %d/%d 切电源",
                     unit, SAFE_STOP_OUT0, SAFE_STOP_OUT1);
            }
        }
        return;
    }
    ++g_ok;
    if (v) {
        v->consecutiveCommErr = 0;
        if (isWrite) {
            if (safeStop) {
                /* 安全切电源成功：两路一个 0 一个 1。 */
                int stopHadRetry = v->safeStopAttempts > 0;
                v->coils[0] = SAFE_STOP_OUT0;
                v->coils[1] = SAFE_STOP_OUT1;
                v->safeStopPending = 0;
                v->safeStopAttempts = 0;
                v->safeStopFailed = 0;
                XModbusClient_setTimeout((XModbusClient*)g_rtu, RTU_TIMEOUT_MS);
                XModbusClient_setNumberOfRetries((XModbusClient*)g_rtu, RTU_RETRIES);
                logf("站 %d 已强制输出 %d/%d 切断电机电源", v->unit,
                     SAFE_STOP_OUT0, SAFE_STOP_OUT1);
                if (vi >= 0 && g_mod[vi].state == MOD_STOPPING) {
                    if (stopHadRetry) {
                        /* 切电源写重试过：阀在重试期间可能已经多走，
                         * 不能把目标值当成实际位置。 */
                        g_mod[vi].state = MOD_FAULT;
                        g_mod[vi].known = 0;
                        logf("站 %d 调节切电源曾失败，位置未知，请回零/全开",
                             v->unit);
                    } else {
                        g_mod[vi].curTenth = g_mod[vi].targetTenth;
                        g_mod[vi].known = 1;
                        g_mod[vi].state = MOD_IDLE;
                        g_mod[vi].lastMoveMs =
                            (int)(nowMs() - g_mod[vi].moveStartMs);
                        g_mod[vi].moveCount++;
                        logf("站 %d 调节定位完成：估算开度 %.1f%%（已切 0/1）",
                             v->unit, g_mod[vi].curTenth / 10.0);
                    }
                }
            } else {
                /* 正常写：两路同值（1/1=开，0/0=关）。 */
                v->coils[0] = v->target ? 1u : 0u;
                v->coils[1] = v->target ? 1u : 0u;
            }
        }
        if (!isWrite) {
            const XModbusDataUnit* res = XModbusReply_result_const(reply);
            if (res) {
                size_t n = XModbusDataUnit_valueCount(res);
                size_t k;
                if (n > DI_COUNT) n = DI_COUNT;
                for (k = 0; k < n; ++k)
                    v->di[k] = XModbusDataUnit_value(res, k);
            }
            /* 到位判定：开=DI0，关=DI1 */
            if (v->state == VS_OPENING && v->di[0]) {
                v->openCount++;
                v->lastFeedbackMs = nowMs() - v->actionStartMs;
                if (vi >= 0) {
                    g_mod[vi].curTenth = 1000;
                    g_mod[vi].targetTenth = 1000;
                    g_mod[vi].known = 1;
                    g_mod[vi].state = MOD_IDLE;
                    g_mod[vi].lastMoveMs = (int)v->lastFeedbackMs;
                }
                logf("站 %d 开到位，用时 %.2fs，强制输出 %d/%d 关闭电源",
                     v->unit, (double)v->lastFeedbackMs / 1000.0,
                     SAFE_STOP_OUT0, SAFE_STOP_OUT1);
                if (v->manual || !g_running) {
                    v->state = VS_IDLE;
                } else {
                    v->state = VS_OPEN_REST;
                    v->restStartMs = nowMs();
                }
                /* 到位也断电：两路置成不相同（0/1），电机不再通电。 */
                v->safeStopPending = 1;
                v->safeStopMax = 3;
                v->safeStopAttempts = 0;
                v->nextSafeStopMs = 0;
            } else if (v->state == VS_CLOSING && v->di[1]) {
                v->closeCount++;
                v->lastFeedbackMs = nowMs() - v->actionStartMs;
                if (vi >= 0) {
                    g_mod[vi].curTenth = 0;
                    g_mod[vi].targetTenth = 0;
                    g_mod[vi].known = 1;
                    g_mod[vi].state = MOD_IDLE;
                    g_mod[vi].lastMoveMs = (int)v->lastFeedbackMs;
                }
                logf("站 %d 关到位，用时 %.2fs，强制输出 %d/%d 关闭电源",
                     v->unit, (double)v->lastFeedbackMs / 1000.0,
                     SAFE_STOP_OUT0, SAFE_STOP_OUT1);
                if (v->manual || !g_running) {
                    v->state = VS_IDLE;
                } else {
                    v->state = VS_CLOSE_REST;
                    v->restStartMs = nowMs();
                }
                /* 到位也断电：两路置成不相同（0/1），电机不再通电。 */
                v->safeStopPending = 1;
                v->safeStopMax = 3;
                v->safeStopAttempts = 0;
                v->nextSafeStopMs = 0;
            }
        }
    }
}

static void onReply(XObject* sender, XVarList* args)
{
    XModbusReply* reply = g_pending;
    int isWrite = g_pendingIsWrite;
    int unit = g_pendingUnit;
    int safeStop = g_pendingSafeStop;
    (void)sender;
    (void)args;
    g_pending = NULL;
    g_pendingSinceMs = 0;
    g_pendingSafeStop = 0;
    if (!reply) return;
    if (g_disconnecting) {
        XObject_deleteLater((XObject*)reply);
        return;
    }
    processReply(reply, isWrite, unit, safeStop);
    XObject_deleteLater((XObject*)reply);
    uiUpdate();
}

/** @brief 发一条请求（同一时刻只允许一条在途）。 */
static bool sendRequest(bool isWrite, int unit, int on)
{
    XModbusReply* reply;
    XModbusDataUnit* unitData;
    if (!g_rtu || g_pending) return false;
    if (XModbusDevice_state((XModbusDevice*)g_rtu) !=
        XModbusDevice_ConnectedState)
        return false;
    /* 正常请求恢复缺省超时/重试（防安全输出留下的短参数串到业务请求）。
     * 调节定位的驱动写例外：用 500ms/1 次，写应答丢失时尽快判故障并切电源，
     * 避免长重试把“到点断电”拖后几秒。 */
    if (isWrite && g_shortWrite) {
        XModbusClient_setTimeout((XModbusClient*)g_rtu, 500);
        XModbusClient_setNumberOfRetries((XModbusClient*)g_rtu, 1);
    } else {
        XModbusClient_setTimeout((XModbusClient*)g_rtu, RTU_TIMEOUT_MS);
        XModbusClient_setNumberOfRetries((XModbusClient*)g_rtu, RTU_RETRIES);
    }
    if (isWrite) {
        if (!g_writeUnit) return false;
        XModbusDataUnit_setValue(g_writeUnit, 0, on ? 1u : 0u);
        XModbusDataUnit_setValue(g_writeUnit, 1, on ? 1u : 0u);
        unitData = g_writeUnit;
    } else {
        if (!g_diUnit) return false;
        unitData = g_diUnit;
    }
    ++g_req;
    reply = isWrite
        ? XModbusClient_sendWriteRequest((XModbusClient*)g_rtu, unitData, unit,
                                         XModbusRequestPriority_Normal)
        : XModbusClient_sendReadRequest((XModbusClient*)g_rtu, unitData, unit,
                                        XModbusRequestPriority_Normal);
    if (!reply) {
        ++g_err;
        logf("站 %d 请求发送失败（未连接/客户端忙）", unit);
        return false;
    }
    if (XModbusReply_isFinished(reply)) {
        /* 同步收口（未连接/定时器资源耗尽等）：直接处理，不能挂槽。 */
        processReply(reply, isWrite ? 1 : 0, unit, 0);
        XObject_deleteLater((XObject*)reply);
        return true;
    }
    g_pending = reply;
    g_pendingUnit = unit;
    g_pendingIsWrite = isWrite ? 1 : 0;
    g_pendingSafeStop = 0;
    g_pendingSinceMs = nowMs();
    XObject_connect((XObject*)reply,
                    (size_t)XModbusReply_finished_signal(reply),
                    (XObject*)g_win, onReply, XConnectionType_Direct);
    return true;
}

/** @brief 强制输出 SAFE_STOP_OUT0/1（一个 0 一个 1）切断电机电源。 */
static bool sendSafeStop(int idx)
{
    Valve* v = &g_valves[idx];
    XModbusReply* reply;
    int64_t now = nowMs();
    if (!v || !g_writeUnit) return false;
    if (!g_rtu || g_pending) return false;
    if (XModbusDevice_state((XModbusDevice*)g_rtu) !=
        XModbusDevice_ConnectedState)
        return false;
    if (now < v->nextSafeStopMs) return false;
    if (v->safeStopAttempts >= v->safeStopMax && v->safeStopPending) {
        v->safeStopPending = 0;
        if (v->enabled) v->safeStopFailed = 1;
        if (g_mod[idx].state == MOD_STOPPING) {
            g_mod[idx].state = MOD_FAULT;
            g_mod[idx].known = 0;
        }
        logf("站 %d 远程切电源重试已达上限，停止重试；请人工断电", v->unit);
        return false;
    }
    /* 安全输出用短超时/少重试：坏模块离线时别让一次切电源请求占 4s 总线。 */
    XModbusClient_setTimeout((XModbusClient*)g_rtu, 500);
    XModbusClient_setNumberOfRetries((XModbusClient*)g_rtu, 1);
    XModbusDataUnit_setValue(g_writeUnit, 0, SAFE_STOP_OUT0);
    XModbusDataUnit_setValue(g_writeUnit, 1, SAFE_STOP_OUT1);
    ++g_req;
    reply = XModbusClient_sendWriteRequest((XModbusClient*)g_rtu,
                                           g_writeUnit, v->unit,
                                           XModbusRequestPriority_Normal);
    if (!reply) {
        ++g_err;
        XModbusClient_setTimeout((XModbusClient*)g_rtu, RTU_TIMEOUT_MS);
        XModbusClient_setNumberOfRetries((XModbusClient*)g_rtu, RTU_RETRIES);
        ++v->safeStopAttempts;
        v->safeStopPending = 1;
        v->nextSafeStopMs = now + 1000;
        if (v->safeStopAttempts == 1 || (v->safeStopAttempts % 10) == 0)
            logf("站 %d 强制输出请求发送失败（第 %d 次），1s 后重试",
                 v->unit, v->safeStopAttempts);
        return false;
    }
    if (XModbusReply_isFinished(reply)) {
        processReply(reply, 1, v->unit, 1);
        XObject_deleteLater((XObject*)reply);
        return true;
    }
    g_pending = reply;
    g_pendingUnit = v->unit;
    g_pendingIsWrite = 1;
    g_pendingSafeStop = 1;
    g_pendingSinceMs = now;
    XObject_connect((XObject*)reply,
                    (size_t)XModbusReply_finished_signal(reply),
                    (XObject*)g_win, onReply, XConnectionType_Direct);
    /* 首次下发才记一条（重试路径已有失败/退避日志，不刷屏）。旧条件
     * safeStopPending==0 恒假——三个调用点（tick⓪ :2120 门、tick 超时
     * :2152 置 1 后 :2161 调、退出兜底 :1877 置 1 后 :1898 调）进来前
     * 都已把 pending 置 1 ⇒「下发强制输出」这条现场最关键的审计日志
     * 从未出现过（2026-12-07 第五轮体检修正；行号为 2026-12-08
     * 第十七轮体检时点）。 */
    if (v->safeStopAttempts == 0)
        logf("站 %d 下发强制输出 %d/%d（切断电机电源）", v->unit,
             SAFE_STOP_OUT0, SAFE_STOP_OUT1);
    v->safeStopPending = 1;
    return true;
}

/** @brief 下发一次开/关动作。 */
static bool startAction(int idx, int target, bool manual)
{
    Valve* v = &g_valves[idx];
    int64_t now = nowMs();
    if (!v->enabled) {
        logf("站 %d 未勾选，不参与测试", v->unit);
        return false;
    }
    if (!g_rtu || XModbusDevice_state((XModbusDevice*)g_rtu) !=
                  XModbusDevice_ConnectedState) {
        logf("站 %d 未连接，无法%s", v->unit, target ? "开阀" : "关阀");
        return false;
    }
    /* 先记目标：写应答可能在 sendRequest 内同步收口，processReply 要用
     * v->target 回显 DO。 */
    v->target = target;
    v->manual = manual ? 1 : 0;
    v->safeStopFailed = 0; /* 新动作开始，旧的切电源失败状态作废 */
    if (!sendRequest(true, v->unit, target)) {
        if (v->state != VS_COMM_FAULT)
            v->state = VS_COMM_FAULT;
        logf("站 %d %s命令发送失败", v->unit, target ? "开阀" : "关阀");
        return false;
    }
    v->state = target ? VS_OPENING : VS_CLOSING;
    v->actionStartMs = now;
    v->nextPollMs = now;
    v->consecutiveCommErr = 0;
    logf("站 %d 下发%s%s", v->unit, target ? "开阀" : "关阀",
         manual ? "（手动）" : "");
    return true;
}

/** @brief 调节：全开/回零（等 DI 限位反馈）。 */
static void modStartEndpoint(int idx, int targetOpen)
{
    Valve* v = &g_valves[idx];
    ModInfo* m = &g_mod[idx];
    if (!g_modMode) return;
    if (!v->enabled) {
        logf("站 %d 未勾选，不参与调节", v->unit);
        return;
    }
    if (!linkConnected()) {
        logf("站 %d 未连接", v->unit);
        return;
    }
    if (g_pending) {
        logf("站 %d 总线忙，稍后再试", v->unit);
        return;
    }
    if (m->state == MOD_MOVING || m->state == MOD_STOPPING) {
        logf("站 %d 正在定位中", v->unit);
        return;
    }
    if (m->calibActive) {
        logf("站 %d 初始化校时中", v->unit);
        return;
    }
    m->state = MOD_IDLE;
    m->known = 0;              /* 等限位反馈确认后再置 1 */
    m->targetTenth = targetOpen ? 1000 : 0;
    m->startTenth = m->curTenth;
    m->dir = targetOpen ? 1 : -1;
    m->moveStartMs = nowMs();
    m->moveDurationMs = 0;
    if (!startAction(idx, targetOpen, true)) {
        m->state = MOD_FAULT;
        m->known = 0;
        v->safeStopPending = 1;
        v->safeStopMax = 3;
        v->safeStopAttempts = 0;
        v->nextSafeStopMs = 0;
        logf("站 %d 调节%s命令失败，已请求切电源", v->unit,
             targetOpen ? "全开" : "回零");
        uiUpdate();
        return;
    }
    logf("站 %d 调节%s中（等限位反馈）", v->unit,
         targetOpen ? "全开" : "回零");
    uiUpdate();
}

/** @brief 调节：定位到目标开度（0/100% 走限位，中间位定时切电源）。 */
static void modStartTarget(int idx)
{
    Valve* v = &g_valves[idx];
    ModInfo* m = &g_mod[idx];
    int targetTenth;
    int signedDelta;
    int absDelta;
    int fullMs;
    int deadMs;
    int duration;
    int dir;
    bool sent;
    if (!g_modMode) return;
    if (!v->enabled) {
        logf("站 %d 未勾选，不参与调节", v->unit);
        return;
    }
    if (!linkConnected()) {
        logf("站 %d 未连接", v->unit);
        return;
    }
    if (g_pending) {
        logf("站 %d 总线忙，稍后再试", v->unit);
        return;
    }
    if (m->state == MOD_MOVING || m->state == MOD_STOPPING) {
        logf("站 %d 正在定位中", v->unit);
        return;
    }
    if (m->calibActive) {
        logf("站 %d 初始化校时中", v->unit);
        return;
    }
    targetTenth = g_targetSpin[idx] ? XSpinBox_value(g_targetSpin[idx]) * 10 : 0;
    if (targetTenth <= 0) {
        modStartEndpoint(idx, 0);
        return;
    }
    if (targetTenth >= 1000) {
        modStartEndpoint(idx, 1);
        return;
    }
    if (m->state == MOD_FAULT) {
        logf("站 %d 调节故障：先回零或全开建立基准", v->unit);
        return;
    }
    if (!m->known) {
        logf("站 %d 位置基准未知：先回零/全开", v->unit);
        return;
    }
    signedDelta = targetTenth - m->curTenth;
    absDelta = signedDelta < 0 ? -signedDelta : signedDelta;
    if (absDelta < 5) {
        logf("站 %d 已在目标附近（估算 %.1f%%）", v->unit,
             m->curTenth / 10.0);
        return;
    }
    fullMs = g_fullSpin[idx] ? XSpinBox_value(g_fullSpin[idx]) : 9000;
    deadMs = g_deadSpin[idx] ? XSpinBox_value(g_deadSpin[idx]) : 150;
    if (fullMs < 200) fullMs = 200;
    if (deadMs < 0) deadMs = 0;
    if (deadMs >= fullMs) deadMs = fullMs / 4;
    duration = deadMs +
               (int)((int64_t)absDelta * (fullMs - deadMs) / 1000);
    if (duration < 50) duration = 50;
    dir = signedDelta > 0 ? 1 : -1;

    v->target = dir > 0 ? 1 : 0;
    /* 先置 MOVING 再发写：sendRequest 可能同步收口，processReply 要靠
     * 这个状态识别“定位驱动写失败”；否则失败会被当成正常动作继续计时。 */
    m->startTenth = m->curTenth;
    m->targetTenth = targetTenth;
    m->dir = dir;
    m->moveStartMs = nowMs();
    m->moveDurationMs = duration;
    m->state = MOD_MOVING;
    m->known = 1;
    g_shortWrite = 1;
    sent = sendRequest(true, v->unit, v->target);
    g_shortWrite = 0;
    if (!sent) {
        m->state = MOD_FAULT;
        m->known = 0;
        v->safeStopPending = 1;
        v->safeStopMax = 3;
        v->safeStopAttempts = 0;
        v->nextSafeStopMs = 0;
        logf("站 %d 调节驱动命令发送失败，已请求切电源", v->unit);
        uiUpdate();
        return;
    }
    if (m->state == MOD_FAULT) {
        /* 同步收口的写失败已由 processReply 置 FAULT/请求切电源。 */
        uiUpdate();
        return;
    }
    logf("站 %d 调节定位：%.1f%% → %.1f%%，%s %dms"
         "（全行程 %dms/死区 %dms）",
         v->unit, m->startTenth / 10.0, m->targetTenth / 10.0,
         dir > 0 ? "开" : "关", duration, fullMs, deadMs);
    uiUpdate();
}

/** @brief 调节：立即切 0/1 电源；动作中则位置作废。 */
static void modCut(int idx)
{
    Valve* v = &g_valves[idx];
    ModInfo* m = &g_mod[idx];
    bool moving;
    if (!g_modMode) return;
    if (!v->enabled) {
        logf("站 %d 未勾选，不参与调节", v->unit);
        return;
    }
    if (!linkConnected()) {
        logf("站 %d 未连接", v->unit);
        return;
    }
    if (m->calibActive) {
        m->calibActive = 0;
        logf("站 %d 取消初始化校时", v->unit);
    }
    moving = (m->state == MOD_MOVING || m->state == MOD_STOPPING ||
              v->state == VS_OPENING || v->state == VS_CLOSING);
    if (moving) {
        m->known = 0;
        m->state = MOD_IDLE;
        v->state = VS_IDLE;    /* 取消等限位，直接切电源 */
        logf("站 %d 手动切电源：位置未知，请回零/全开", v->unit);
    } else {
        logf("站 %d 手动切电源", v->unit);
    }
    v->safeStopPending = 1;
    v->safeStopMax = 3;
    v->safeStopAttempts = 0;
    v->nextSafeStopMs = 0;
    v->safeStopFailed = 0;
    uiUpdate();
}

/** @brief 调节定时到点：请求 0/1 切电源；故障/切电源失败清位置。 */
static void modDeadlineTick(int64_t now)
{
    int i;
    for (i = 0; i < MAX_VALVES; ++i) {
        Valve* v = &g_valves[i];
        ModInfo* m = &g_mod[i];
        if (!v->enabled) continue;
        if (m->state == MOD_MOVING) {
            if (v->state == VS_COMM_FAULT || v->state == VS_FAULT) {
                m->state = MOD_FAULT;
                m->known = 0;
                continue;
            }
            if (now - m->moveStartMs >= m->moveDurationMs) {
                m->state = MOD_STOPPING;
                v->safeStopPending = 1;
                v->safeStopMax = 3;
                v->safeStopAttempts = 0;
                v->nextSafeStopMs = 0;
                v->safeStopFailed = 0;
                logf("站 %d 调节到达 %.1f%%（驱动 %lldms），切 0/1 电源",
                     v->unit, m->targetTenth / 10.0,
                     (long long)(now - m->moveStartMs));
            }
        } else if (m->state == MOD_STOPPING) {
            if (v->safeStopFailed) {
                m->state = MOD_FAULT;
                m->known = 0;
            }
        }
    }
}

/** @brief 初始化校时失败收口：取消校时、清位置、请求切 0/1。 */
static void modCalibFail(int idx, const char* why)
{
    Valve* v = &g_valves[idx];
    ModInfo* m = &g_mod[idx];
    if (!m->calibActive) return;
    m->calibActive = 0;
    m->state = MOD_FAULT;
    m->known = 0;
    v->safeStopPending = 1;
    v->safeStopMax = 3;
    v->safeStopAttempts = 0;
    v->nextSafeStopMs = 0;
    logf("站 %d 初始化校时失败：%s；位置未知，已请求切 0/1",
         v->unit, why);
}

/**
 * @brief 开始初始化校时：回零 -> 全开 -> 关回，实测两个全行程。
 * @details 完整跑一遍开关阀，记录全开/全关时间并取平均自动填入
 *          “全行程(ms)”；结束停在关到位（0%）。中间会先写 0/1，
 *          每步到位后也先切电源，再走下一步。
 */
static void modCalibStart(int idx)
{
    Valve* v = &g_valves[idx];
    ModInfo* m = &g_mod[idx];
    if (!g_modMode) return;
    if (!v->enabled) {
        logf("站 %d 未勾选，不参与校时", v->unit);
        return;
    }
    if (!linkConnected()) {
        logf("站 %d 未连接", v->unit);
        return;
    }
    if (g_pending) {
        logf("站 %d 总线忙，稍后再试", v->unit);
        return;
    }
    if (m->calibActive) {
        logf("站 %d 初始化校时已在进行", v->unit);
        return;
    }
    if (m->state == MOD_MOVING || m->state == MOD_STOPPING ||
        v->state == VS_OPENING || v->state == VS_CLOSING) {
        logf("站 %d 正在动作，等完成/按停止后再校时", v->unit);
        return;
    }
    m->calibActive = 1;
    m->calibStep = 0;
    m->calibPhase = 0;
    m->calibOpenMs = 0;
    m->calibCloseMs = 0;
    m->state = MOD_IDLE;
    m->known = 0;
    m->targetTenth = 0;
    /* 校时也是故障恢复路径：清掉循环/调节留下的 FAULT/COMM_FAULT 状态，
     * 否则 modCalibTick 一进来就会把校时判失败。 */
    v->state = VS_IDLE;
    v->consecutiveCommErr = 0;
    v->safeStopPending = 1;
    v->safeStopMax = 3;
    v->safeStopAttempts = 0;
    v->nextSafeStopMs = 0;
    v->safeStopFailed = 0;
    logf("站 %d 开始初始化校时：回零(DI1) → 全开(DI0) → 关回(DI1)",
         v->unit);
    uiUpdate();
}

/**
 * @brief 初始化校时状态机：等 0/1 收口 -> 发动作 -> 等限位 -> 记录时间。
 * @details 在 tick 的 connected&&!g_pending 段最前面调用；每步到位后
 *          processReply 会置 safeStopPending，这里等它收口再走下一步。
 */
static void modCalibTick(void)
{
    int i;
    for (i = 0; i < MAX_VALVES; ++i) {
        Valve* v = &g_valves[i];
        ModInfo* m = &g_mod[i];
        if (!m->calibActive) continue;
        if (!v->enabled) {
            modCalibFail(i, "阀未启用");
            continue;
        }
        if (v->state == VS_FAULT || v->state == VS_COMM_FAULT) {
            modCalibFail(i, v->state == VS_FAULT ? "动作超时" : "通信故障");
            continue;
        }
        if (m->calibPhase == 0) {
            /* 等 0/1 安全输出收口；没有就补发一次。 */
            if (v->safeStopFailed) {
                modCalibFail(i, "切电源失败");
                continue;
            }
            if (g_pending || v->safeStopPending) continue;
            if (v->coils[0] != SAFE_STOP_OUT0 ||
                v->coils[1] != SAFE_STOP_OUT1) {
                v->safeStopPending = 1;
                v->safeStopMax = 3;
                v->safeStopAttempts = 0;
                v->nextSafeStopMs = 0;
                continue;
            }
            {
                int target = (m->calibStep == 1) ? 1 : 0;
                const char* what = (m->calibStep == 0)
                    ? "回零（关到 DI1）"
                    : (m->calibStep == 1 ? "全开（到 DI0）" : "关回（到 DI1）");
                if (!startAction(i, target, true)) {
                    modCalibFail(i, "动作命令发送失败");
                    continue;
                }
                m->calibPhase = 1;
                logf("站 %d 初始化校时 %d/3：%s", v->unit,
                     m->calibStep + 1, what);
            }
        } else if (v->state == VS_IDLE) {
            /* 到位：手动动作回到 IDLE；lastFeedbackMs 是本步实测用时。 */
            int ms = (int)v->lastFeedbackMs;
            if (m->calibStep == 1) m->calibOpenMs = ms;
            else if (m->calibStep == 2) m->calibCloseMs = ms;
            m->calibStep++;
            m->calibPhase = 0;   /* 先等本步到位后的 0/1 收口 */
            if (m->calibStep >= 3) {
                int avg;
                if (m->calibOpenMs < 100 || m->calibCloseMs < 100) {
                    modCalibFail(i, "实测时间异常");
                    continue;
                }
                avg = (m->calibOpenMs + m->calibCloseMs) / 2;
                if (avg < 1000) avg = 1000;
                if (avg > 30000) avg = 30000;
                if (g_fullSpin[i]) XSpinBox_setValue(g_fullSpin[i], avg);
                m->curTenth = 0;
                m->targetTenth = 0;
                m->known = 1;
                m->state = MOD_IDLE;
                m->calibActive = 0;
                logf("站 %d 初始化校时完成：全开 %dms / 全关 %dms / 总 %dms，"
                     "平均 %dms 已填入全行程；位置=0%%",
                     v->unit, m->calibOpenMs, m->calibCloseMs,
                     m->calibOpenMs + m->calibCloseMs, avg);
            }
        }
    }
}

/** @brief 退出前泵事件（主事件循环已退出，用于等切电源应答）。 */
static void guiExitPump(int ms)
{
    int64_t end = nowMs() + ms;
    while (nowMs() < end) {
        XCoreApplication_processEvents(XEventLoop_AllEvents);
#if defined(_WIN32)
        Sleep(1);
#else
        usleep(1000);
#endif
    }
}

/**
 * @brief 退出前兜底：有动作未完成时尝试写 0/1 切电源。
 * @details 正常关闭窗口/--seconds 到点时主循环已退出；这里用
 *          processEvents 再等一小段应答。总线坏了最多等 2.5s，之后
 *          明确提示人工断电。不能保证强杀进程（任务管理器）时执行。
 */
static void guiSafeStopOnExit(void)
{
    int i;
    int any = 0;
    int64_t deadline;
    if (!g_rtu) return;
    for (i = 0; i < MAX_VALVES; ++i) {
        Valve* v = &g_valves[i];
        if (!v->enabled) continue;
        if (v->safeStopPending ||
            g_mod[i].state == MOD_MOVING || g_mod[i].state == MOD_STOPPING ||
            v->state == VS_OPENING || v->state == VS_CLOSING) {
            v->safeStopPending = 1;
            v->safeStopMax = 3;
            v->safeStopAttempts = 0;
            v->nextSafeStopMs = 0;
            v->safeStopFailed = 0;
            any = 1;
        }
    }
    if (!any) return;
    logf("退出前切电源：有动作未完成，尝试 0/1 断电");
    deadline = nowMs() + 2500;
    while (nowMs() < deadline) {
        bool pendingAny = false;
        if (g_pending) {
            guiExitPump(20);
            continue;
        }
        for (i = 0; i < MAX_VALVES; ++i) {
            Valve* v = &g_valves[i];
            if (!v->enabled || !v->safeStopPending) continue;
            pendingAny = true;
            if (sendSafeStop(i)) {
                guiExitPump(20);
                break;
            }
        }
        if (!pendingAny) break;
        guiExitPump(50);
    }
    for (i = 0; i < MAX_VALVES; ++i) {
        Valve* v = &g_valves[i];
        if (v->enabled && v->safeStopPending)
            logf("站 %d 退出切电源未确认，请人工断电", v->unit);
    }
}

/** @brief 在途请求卡死时的最后兜底：断开并重建 RTU 客户端。 */
static void guiForceReconnect(void)
{
    bool wasRunning = g_running;
    int i;
    logf("强制重连：断开并重建 RTU 客户端（当前动作按通信错误计）");
    if (g_rtu) rtuDisconnect();
    for (i = 0; i < MAX_VALVES; ++i) {
        Valve* v = &g_valves[i];
        if (v->state == VS_OPENING || v->state == VS_CLOSING)
            ++v->commErrorCount;
        if (g_mod[i].state == MOD_MOVING || g_mod[i].state == MOD_STOPPING ||
            v->state == VS_OPENING || v->state == VS_CLOSING) {
            g_mod[i].state = MOD_IDLE;
            g_mod[i].known = 0;
        }
        v->state = v->enabled ? VS_IDLE : VS_DISABLED;
        v->consecutiveCommErr = 0;
        if (!v->enabled) {
            v->safeStopPending = 1;
            v->safeStopMax = 3;
            v->safeStopAttempts = 0;
            v->nextSafeStopMs = 0;
        }
    }
    g_pendingSinceMs = 0;
    if (rtuConnect()) {
        g_running = wasRunning;
        g_lastHeartbeatMs = nowMs();
        logf("重连完成，%s", g_running ? "继续循环" : "保持停止");
    } else {
        logf("重连失败：请检查串口/供电后手动连接");
    }
    uiUpdate();
}

/* ==================== 业务状态机 ==================== */
static void onLinkUp(void)
{
    int i;
    int64_t now = nowMs();
    logf("链路恢复（串口重连成功）");
    for (i = 0; i < MAX_VALVES; ++i) {
        Valve* v = &g_valves[i];
        v->consecutiveCommErr = 0;
        if (g_mod[i].state == MOD_MOVING || g_mod[i].state == MOD_STOPPING) {
            /* 断链期间驱动可能已中断/继续，时间估算不再可信。 */
            g_mod[i].state = MOD_IDLE;
            g_mod[i].known = 0;
            v->safeStopPending = 1;
            v->safeStopMax = 3;
            v->safeStopAttempts = 0;
            v->nextSafeStopMs = 0;
            v->safeStopFailed = 0;
            logf("站 %d 断链恢复，调节位置未知；请求切电源", v->unit);
        }
        if (v->state == VS_OPENING || v->state == VS_CLOSING) {
            /* 断链期间不把反馈窗口耗光：恢复后重新计时。 */
            v->actionStartMs = now;
            v->nextPollMs = now;
        }
    }
}

/* [2026-12-08 滚动残影绕开] scrollContentsBy 的视口增量更新不完整
   （滚动后旧位置内容残留：日志标题拖四份残影）——值变化即全视口
   update 兜底正确性（滚动低频，全视口重绘 ~1 次/滚步可接受）。 */
static void onScrollMoved(XObject* s, XVarList* a)
{
    (void)s; (void)a;
    /* 残影在滚动区自身画布（area 层）：update 视口不够，全量刷滚动区。 */
    if (g_scroll) XWidget_update((XWidget*)g_scroll);
}

static void tick(void* userData, XTimerData* timer)
{
    static int geoDumps = 0;
    int64_t now = nowMs();
    int64_t intervalMs;
    int64_t feedbackMs;
    int i;
    bool connected;
    (void)userData;
    (void)timer;

    if (g_scroll) {
        /* [滚动壳对时] 尺寸变化时打一条：视口 vs 内容 hint。 */
        static int lastW = 0, lastH = 0;
        int gw = XWidget_width((XWidget*)g_scroll);
        int gh = XWidget_height((XWidget*)g_scroll);
        if (gw != lastW || gh != lastH) {
            XWidget* vp = XAbstractScrollArea_viewport(
                (XAbstractScrollArea*)g_scroll);
            XSize sh = vp ? XWidget_sizeHint_base(vp) : (XSize){0, 0};
            XSize mh = vp ? XWidget_minimumSizeHint_base(vp) : (XSize){0, 0};
            lastW = gw; lastH = gh;
            fprintf(stderr,
                    "[GEO2] scroll=%dx%d vp_hint=%dx%d vp_min=%dx%d\n",
                    gw, gh, sh.width, sh.height, mh.width, mh.height);
        }
    }

    connected = g_rtu && XModbusDevice_state((XModbusDevice*)g_rtu) ==
                              XModbusDevice_ConnectedState;
    if (connected && !g_connectedPrev) onLinkUp();
    g_connectedPrev = connected;

    /* [2026-12-07 --pos 序列（重写版·停留窗接线）] 无人值守定位序列状态机：
       - 待发（step < seqN 且 mod IDLE 且 known 且 calib 已结束）：
         首步立即发起；后续步等本步收敛（发步后外门重新成立——
         0/100% 走限位反馈不增加 moveCount，不能拿 moveCount 判完成）
         并停留 3s（StepDoneMs 起算）后发起。
       - 发起后 MOD_MOVING/STOPPING：等本步收敛（mod 回 IDLE+known 且
         切电源收口，即外门再次成立）。
       - 前置：连接、无在途请求、无挂起切电源、无切电源失败、阀启用。
       （上一版死锁：首步也被「上一步完成+3s 停留」条件挡住——
       StepDoneMs 只在 step>0 后才置位，step=0 永远不发起。）
       （切电源失败=safeStopFailed「请人工断电」硬停：UI 手动定位
       （modIdle/modTargetOk）与初始化校时（modCalibTick）都有这道闸，
       序列原先没有——0/100% 步到位后切电源失败置 safeStopFailed 但
       不置 MOD_FAULT，外门照样成立，且 startAction 会把
       safeStopFailed 清零 ⇒ 无人值守序列在硬停态自愈续跑、绕过
       「请人工断电」契约（2026-12-08 第十七轮体检修正：外门补
       !safeStopFailed，序列同 UI/校时一样停在硬停态等人工）。） */
    if (g_autoPosSeqN > 0 && connected && !g_pending &&
        g_valves[0].enabled && !g_valves[0].safeStopPending &&
        !g_valves[0].safeStopFailed &&
        !g_mod[0].calibActive && g_mod[0].state == MOD_IDLE &&
        g_mod[0].known) {
        int prevDone;
        if (g_autoPosStep == 0)
            prevDone = 1;   /* 首步：校时/连接就绪即发 */
        else {
            if (g_autoPosAwait) {
                /* 发步后外门首次重新成立 = 本步已收敛：起算 3s 停留窗。 */
                g_autoPosAwait = 0;
                g_autoPosStepDoneMs = now;
            }
            prevDone = (g_autoPosStepDoneMs != 0 &&
                        now - g_autoPosStepDoneMs >= 3000);
        }
        if (prevDone && g_autoPosStep < g_autoPosSeqN) {
            int pct = g_autoPosSeq[g_autoPosStep];
            g_autoPosStep++;
            g_autoPosAwait = 1;        /* 等本步收敛后再起算下一步停留 */
            g_autoPosStepDoneMs = 0;
            if (g_targetSpin[0])
                XSpinBox_setValue(g_targetSpin[0],
                                  pct > 100 ? 100 : (pct < 0 ? 0 : pct));
            logf("--pos 序列 %d/%d：定位到 %d%%",
                 g_autoPosStep, g_autoPosSeqN, pct);
            modStartTarget(0);
        }
    }

    if (g_shotPath && !g_shotDone && now - g_startMs >= 900) {
        /* [2026-12-08 swap 模式截图修正] 原直读 paintImage 在窗口直通
         * swap 会话下是全黑（后备像素图不是呈现真相源，P1-VK 历史限制：
         * 「swap 上屏模式截图内容区全黑」）——改走 XWidget_grab_2 同步
         * 重绘（子树完整派发一次 paintEvent，与 GPU/软件/降级三态呈现
         * 链无关，内容恒正确）。返回堆图，存后释放。 */
        XRect full;
        XImage* img;
        XRect_init(&full, 0, 0, XWidget_width(g_win), XWidget_height(g_win));
        img = XWidget_grab_2(g_win, &full);
        g_shotDone = true;
        if (img && XImage_save_2(img, g_shotPath, "PNG", 95))
            fprintf(stderr, "ValveCycleGui: 截图已保存 %s\n", g_shotPath);
        else
            fprintf(stderr, "ValveCycleGui: 截图失败 %s\n", g_shotPath);
        if (img) XClassDelete(img);
        XGuiApplication_quit();
        return;
    }
    if (g_exitSeconds > 0 && now - g_startMs >= (int64_t)g_exitSeconds * 1000) {
        logf("达到自动退出时间，关闭工具");
        XGuiApplication_quit();
        return;
    }

    /* 在途请求卡死兜底：正常最坏 1s 超时 x4 回合 = 4s，超过 8s 必是
     * 超时定时器/连接坏了。先留全量画像，再重建客户端，避免界面永远
     * 停在“正在开阀”。 */
    if (g_pending && g_pendingSinceMs > 0 && now - g_pendingSinceMs > 8000) {
        int used = 0, timers = 0;
        XMemoryStatistics ms = XMemory_statistics_2(XMEMORY_TYPE_MULTIPOOL);
        fdStats(&used, &timers);
        logf("[STALL] 在途请求 %lld ms 未收口：link=%d fd=%d/%d timers=%d "
             "pool=%zu/%zu，强制重连",
             (long long)(now - g_pendingSinceMs),
             g_rtu ? (int)XModbusDevice_state((XModbusDevice*)g_rtu) : -1,
             used, (int)XFD_TABLE_SIZE, timers,
             ms.poolUsedBytes, ms.poolTotalBytes);
        ++g_stallCount;
        guiForceReconnect();
        return;
    }

    /* 30s 心跳：把“停留 60s”与“真卡死”区分开（日志/落盘可审计）。 */
    if (now - g_lastHeartbeatMs >= 30000) {
        int used = 0, timers = 0;
        XMemoryStatistics ms = XMemory_statistics_2(XMEMORY_TYPE_MULTIPOOL);
        fdStats(&used, &timers);
        g_lastHeartbeatMs = now;
        {
            int intv = g_intervalSpin ? XSpinBox_value(g_intervalSpin) : -1;
            long long r0 = (g_valves[0].state == VS_OPEN_REST ||
                            g_valves[0].state == VS_CLOSE_REST)
                               ? (long long)((now - g_valves[0].restStartMs) / 1000) : -1;
            long long r1 = (g_valves[1].state == VS_OPEN_REST ||
                            g_valves[1].state == VS_CLOSE_REST)
                               ? (long long)((now - g_valves[1].restStartMs) / 1000) : -1;
            logf("HB link=%d pending=%d age=%llds req=%d err=%d fd=%d/%d "
                 "pool=%zu/%zu intv=%ds rest=%lld/%lld en=%d/%d | u%d %s 开%d 关%d 超时%d 错%d | u%d %s 开%d 关%d 超时%d 错%d",
                 g_rtu ? (int)XModbusDevice_state((XModbusDevice*)g_rtu) : -1,
                 g_pending ? 1 : 0,
                 g_pending && g_pendingSinceMs ? (long long)((now - g_pendingSinceMs) / 1000) : 0,
                 g_req, g_err, used, (int)XFD_TABLE_SIZE,
                 ms.poolUsedBytes, ms.poolTotalBytes, intv, r0, r1,
                 g_valves[0].enabled, g_valves[1].enabled,
                 g_valves[0].unit, valveStateText(&g_valves[0]),
                 g_valves[0].openCount, g_valves[0].closeCount,
                 g_valves[0].fbTimeoutCount, g_valves[0].commErrorCount,
                 g_valves[1].unit, valveStateText(&g_valves[1]),
                 g_valves[1].openCount, g_valves[1].closeCount,
                 g_valves[1].fbTimeoutCount, g_valves[1].commErrorCount);
        }
    }

    if (connected && !g_pending) {
        bool acted = false;
        intervalMs = (g_intervalSpin ? XSpinBox_value(g_intervalSpin) : 60) * 1000LL;
        feedbackMs = (g_feedbackSpin ? XSpinBox_value(g_feedbackSpin) : 15) * 1000LL;
        if (intervalMs < 1000) intervalMs = 1000;
        if (feedbackMs < 1000) feedbackMs = 1000;
        /* 初始化校时优先：到步就发动作/记录时间；然后调节定时到点。 */
        if (g_modMode) {
            modCalibTick();
            modDeadlineTick(now);
        }
        /* ⓪ 切电源请求最高优先：超时/未勾选/通信故障的阀先强制输出
         * 一个 0 一个 1，避免电机持续堵转烧毁。 */
        for (i = 0; i < MAX_VALVES && !acted; ++i) {
            Valve* v = &g_valves[i];
            if (v->safeStopPending && now >= v->nextSafeStopMs) {
                if (sendSafeStop(i)) acted = true;
            }
        }
        if (acted) goto tick_done;
        /* ① 已在动作中的阀：即使已按“停止”也继续读到到位/超时，
         * 否则界面会永远停在“正在开阀”。 */
        for (i = 0; i < MAX_VALVES && !acted; ++i) {
            Valve* v = &g_valves[i];
            int64_t timeoutMs = feedbackMs;
            int pollMs;
            if (!v->enabled) continue;
            if (v->state != VS_OPENING && v->state != VS_CLOSING)
                continue;
            if (g_modMode && g_fullSpin[i]) {
                int64_t modTimeout =
                    (int64_t)XSpinBox_value(g_fullSpin[i]) * 3 / 2;
                if (modTimeout > timeoutMs) timeoutMs = modTimeout;
            }
            if (g_modMode && g_mod[i].calibActive) {
                /* 校时就是要测真实行程：给足 30s，别被旧全行程/动作超时卡掉。 */
                if (timeoutMs < 30000) timeoutMs = 30000;
            }
            if (now - v->actionStartMs > timeoutMs) {
                v->fbTimeoutCount++;
                v->state = VS_FAULT;
                if (g_mod[i].calibActive) {
                    g_mod[i].calibActive = 0;
                    logf("站 %d 初始化校时失败：动作超时", v->unit);
                }
                g_mod[i].state = MOD_FAULT;
                g_mod[i].known = 0;
                v->safeStopPending = 1;
                v->safeStopMax = 10;
                v->safeStopAttempts = 0;
                v->nextSafeStopMs = 0;
                logf("站 %d 动作超时（%lld ms 未到位）DI0=%u DI1=%u，"
                     "强制输出 %d/%d 切断电机电源",
                     v->unit, (long long)(now - v->actionStartMs),
                     (unsigned)v->di[0], (unsigned)v->di[1],
                     SAFE_STOP_OUT0, SAFE_STOP_OUT1);
                (void)sendSafeStop(i);
                acted = true;
                break;
            }
            if (now >= v->nextPollMs) {
                pollMs = (g_modMode && g_mod[i].calibActive)
                             ? 50 : POLL_INTERVAL_MS;
                v->nextPollMs = now + pollMs;
                if (sendRequest(false, v->unit, 0)) acted = true;
            }
        }
        if (g_modMode) goto tick_done;
        /* ② 自动循环：只在运行中启动新动作/换向。 */
        if (g_running && !acted) {
            for (i = 0; i < MAX_VALVES; ++i) {
                Valve* v = &g_valves[i];
                if (!v->enabled) continue;
                if (v->state == VS_IDLE) {
                    if (startAction(i, 1, false)) break;
                    continue;
                }
                if (v->state == VS_OPEN_REST || v->state == VS_CLOSE_REST) {
                    if (now - v->restStartMs >= intervalMs) {
                        int target = (v->state == VS_OPEN_REST) ? 0 : 1;
                        if (startAction(i, target, false)) break;
                    }
                    continue;
                }
                /* VS_FAULT / VS_COMM_FAULT：等用户按“启动”清除 */
            }
        }
    }
tick_done:
    if (now - g_lastStatusMs >= 500) {
        g_lastStatusMs = now;
        uiUpdate();
    }
}

/* ==================== 按钮槽 ==================== */
static void onConnectClicked(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    if (g_rtu && g_modMode && modBusy()) {
        logf("调节动作/请求在途：先按“停止”或等完成后再断开");
        return;
    }
    if (g_rtu) rtuDisconnect();
    else rtuConnect();
    uiUpdate();
}

static void onStartClicked(XObject* sender, XVarList* args)
{
    int i;
    int enabledCount = 0;
    (void)sender; (void)args;
    if (g_modMode) {
        logf("当前是调节定位模式，请先切回循环测试");
        return;
    }
    if (!rtuConnect()) { uiUpdate(); return; }
    if (!g_rtu) return;
    for (i = 0; i < MAX_VALVES; ++i) {
        Valve* v = &g_valves[i];
        v->enabled = g_enableCheck[i]
                         ? (XCheckBox_isChecked(g_enableCheck[i]) ? 1 : 0) : 1;
        v->manual = 0;
        v->consecutiveCommErr = 0;
        v->safeStopAttempts = 0;
        v->nextSafeStopMs = 0;
        if (v->enabled) {
            v->state = VS_IDLE;
            v->safeStopPending = 0;
            /* 循环从任意位置重新开到 DI0；调节估算在到位反馈前作废。 */
            g_mod[i].state = MOD_IDLE;
            g_mod[i].known = 0;
            ++enabledCount;
        } else {
            v->state = VS_DISABLED;
            v->safeStopPending = 1;
            v->safeStopMax = 3;
            logf("站 %d 未勾选，不参与测试；先强制输出 %d/%d 切断电源",
                 v->unit, SAFE_STOP_OUT0, SAFE_STOP_OUT1);
        }
    }
    if (enabledCount == 0) {
        logf("没有勾选任何阀，未启动");
        return;
    }
    g_running = true;
    logf("开始循环测试（动作间隔 %ds，动作超时 %ds）",
         g_intervalSpin ? XSpinBox_value(g_intervalSpin) : 60,
         g_feedbackSpin ? XSpinBox_value(g_feedbackSpin) : 15);
    uiUpdate();
}

static void onStopClicked(XObject* sender, XVarList* args)
{
    int i;
    (void)sender; (void)args;
    if (g_modMode) {
        int n = 0;
        for (i = 0; i < MAX_VALVES; ++i) {
            Valve* v = &g_valves[i];
            ModInfo* m = &g_mod[i];
            bool moving;
            if (!v->enabled) continue;
            if (m->calibActive) {
                m->calibActive = 0;
                logf("站 %d 取消初始化校时", v->unit);
            }
            moving = (m->state == MOD_MOVING || m->state == MOD_STOPPING ||
                      v->state == VS_OPENING || v->state == VS_CLOSING);
            if (moving) {
                m->known = 0;
                m->state = MOD_IDLE;
                v->state = VS_IDLE;
            }
            v->safeStopPending = 1;
            v->safeStopMax = 3;
            v->safeStopAttempts = 0;
            v->nextSafeStopMs = 0;
            v->safeStopFailed = 0;
            ++n;
        }
        if (n > 0) logf("停止调节：请求切 0/1 电源");
        else logf("没有启用的阀");
        uiUpdate();
        return;
    }
    g_running = false;
    logf("停止循环（当前动作会继续等到位/超时）");
    uiUpdate();
}

static void onResetClicked(XObject* sender, XVarList* args)
{
    int i;
    (void)sender; (void)args;
    for (i = 0; i < MAX_VALVES; ++i) {
        g_valves[i].openCount = 0;
        g_valves[i].closeCount = 0;
        g_valves[i].fbTimeoutCount = 0;
        g_valves[i].commErrorCount = 0;
        g_valves[i].lastFeedbackMs = -1;
    }
    g_req = g_ok = g_err = 0;
    logf("计数已清零");
    uiUpdate();
}

/* 每个阀/动作单独槽，避免 sender 身份判定。 */
static void onOpen0(XObject* s, XVarList* a)  { (void)s; (void)a; if (!g_running) startAction(0, 1, true); uiUpdate(); }
static void onClose0(XObject* s, XVarList* a) { (void)s; (void)a; if (!g_running) startAction(0, 0, true); uiUpdate(); }
static void onOpen1(XObject* s, XVarList* a)  { (void)s; (void)a; if (!g_running) startAction(1, 1, true); uiUpdate(); }
static void onClose1(XObject* s, XVarList* a) { (void)s; (void)a; if (!g_running) startAction(1, 0, true); uiUpdate(); }

/* 调节定位：每阀/每按钮独立槽（sender 是 receiver，不能按 sender 判向）。 */
static void onModPos0(XObject* s, XVarList* a)  { (void)s; (void)a; modStartTarget(0); }
static void onModPos1(XObject* s, XVarList* a)  { (void)s; (void)a; modStartTarget(1); }
static void onModHome0(XObject* s, XVarList* a) { (void)s; (void)a; modStartEndpoint(0, 0); }
static void onModHome1(XObject* s, XVarList* a) { (void)s; (void)a; modStartEndpoint(1, 0); }
static void onModOpen0(XObject* s, XVarList* a) { (void)s; (void)a; modStartEndpoint(0, 1); }
static void onModOpen1(XObject* s, XVarList* a) { (void)s; (void)a; modStartEndpoint(1, 1); }
static void onModCut0(XObject* s, XVarList* a)  { (void)s; (void)a; modCut(0); }
static void onModCut1(XObject* s, XVarList* a)  { (void)s; (void)a; modCut(1); }
static void onModCalib0(XObject* s, XVarList* a) { (void)s; (void)a; modCalibStart(0); }
static void onModCalib1(XObject* s, XVarList* a) { (void)s; (void)a; modCalibStart(1); }

/** @brief 工作模式切换：循环测试 <-> 调节定位。 */
static void onModeChanged(XObject* s, XVarList* a)
{
    int idx;
    int i;
    (void)s; (void)a;
    if (!g_modeCombo) return;
    idx = XComboBox_currentIndex(g_modeCombo);
    if (idx < 0 || idx > 1) idx = 0;
    if (idx == g_modMode) return;
    if (g_running) {
        logf("循环运行中：先按“停止”再切模式");
        XComboBox_setCurrentIndex(g_modeCombo, g_modMode);
        return;
    }
    if (modBusy()) {
        logf("有动作/请求在途：等完成或按“停止”后再切模式");
        XComboBox_setCurrentIndex(g_modeCombo, g_modMode);
        return;
    }
    g_modMode = idx;
    applyTickInterval();
    if (g_modMode) {
        for (i = 0; i < MAX_VALVES; ++i) {
            Valve* v = &g_valves[i];
            if (!v->enabled) continue;
            if (v->state == VS_FAULT || v->state == VS_COMM_FAULT) {
                /* 循环里超时/通信故障的位置不可信，切调节后必须重新回零。 */
                g_mod[i].state = MOD_FAULT;
                g_mod[i].known = 0;
            }
        }
        if (linkConnected()) {
            for (i = 0; i < MAX_VALVES; ++i) {
                Valve* v = &g_valves[i];
                if (!v->enabled) continue;
                v->safeStopPending = 1;
                v->safeStopMax = 3;
                v->safeStopAttempts = 0;
                v->nextSafeStopMs = 0;
                v->safeStopFailed = 0;
            }
            logf("切换到调节定位：先切 0/1 电源，再“初始化/回零/全开”建立基准");
        } else {
            logf("切换到调节定位：连接后先切 0/1 电源，再“初始化/回零/全开”");
        }
    } else {
        logf("切换到循环测试");
    }
    uiUpdate();
}

/** @brief 勾选/取消某阀参与测试；取消时立即请求切电源。 */
static void valveEnableChanged(int idx)
{
    Valve* v = &g_valves[idx];
    int on;
    if (!g_enableCheck[idx]) return;
    on = XCheckBox_isChecked(g_enableCheck[idx]) ? 1 : 0;
    if (g_running) {
        /* 运行中勾选框应已禁用；防御性恢复原值。 */
        XCheckBox_setChecked(g_enableCheck[idx], v->enabled ? 1 : 0);
        return;
    }
    v->enabled = on;
    /* 勾选状态变化后旧的位置估算不再可信（切换期间可能被切过电源）。 */
    if (g_mod[idx].calibActive) {
        g_mod[idx].calibActive = 0;
        logf("站 %d 取消初始化校时", v->unit);
    }
    g_mod[idx].state = MOD_IDLE;
    g_mod[idx].known = 0;
    if (!on) {
        v->state = VS_DISABLED;
        v->manual = 0;
        v->safeStopPending = 1;
        v->safeStopMax = 3;
        v->safeStopAttempts = 0;
        v->nextSafeStopMs = 0;
        logf("站 %d 取消勾选：不参与测试，强制输出 %d/%d 切电源",
             v->unit, SAFE_STOP_OUT0, SAFE_STOP_OUT1);
    } else {
        if (v->state == VS_DISABLED) v->state = VS_IDLE;
        logf("站 %d 已勾选参与测试", v->unit);
    }
    uiUpdate();
}
static void onEnable0(XObject* s, XVarList* a) { (void)s; (void)a; valveEnableChanged(0); }
static void onEnable1(XObject* s, XVarList* a) { (void)s; (void)a; valveEnableChanged(1); }

/* ==================== UI 构建 ==================== */
static XHBoxLayout* rowNew(void)
{
    return XHBoxLayout_create(NULL);
}

static void rowAddLabel(XHBoxLayout* row, const char* text)
{
    /* fallback g_win 仅在 buildUI 之外调用时可达（当前所有调用点都在
     * buildUI/buildValveCard 内、g_rowParent 已指向 content 容器）——
     * [2026-12-08 嵌套布局同容器铁律] 控件 parent 必须与布局宿主同树，
     * 否则渲染合成错位（标题被盖/文字叠印/滚动条列透底）。 */
    XLabel* lbl = makeLabel(g_rowParent ? g_rowParent : g_win, text, 0, false);
    if (lbl) XBoxLayout_addWidget(row, (XWidget*)lbl);
}

static void buildValveCard(XWidget* parent, XVBoxLayout* root, int idx)
{
    XHBoxLayout* row;
    XLabel* title;
    char buf[128];
    Valve* v = &g_valves[idx];
    g_rowParent = parent;

    snprintf(buf, sizeof(buf), "电动球阀 %d（站号 %d）", idx + 1, v->unit);
    row = rowNew();
    g_cardAccent[idx] = makeAccentBar(parent, 4, 18);
    if (g_cardAccent[idx]) {
        XBoxLayout_addWidget(row, (XWidget*)g_cardAccent[idx]);
        XBoxLayout_addSpacing(row, 8);
    }
    g_enableCheck[idx] = XCheckBox_create(parent, 0);
    if (g_enableCheck[idx]) {
        XAbstractButton_setText_2((XAbstractButton*)g_enableCheck[idx],
                                  "参与测试");
        XAbstractButton_setChecked((XAbstractButton*)g_enableCheck[idx], true);
        XWidget_show((XWidget*)g_enableCheck[idx]);
        XBoxLayout_addWidget(row, (XWidget*)g_enableCheck[idx]);
    }
    title = makeLabel(parent, buf, 18, true);
    g_cardTitle[idx] = title;
    if (title) {
        setLabelColor((XWidget*)title, TH_TEXT);
        XBoxLayout_addWidget(row, (XWidget*)title);
    }
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(root, (XLayout*)row);

    g_stateLabel[idx] = makeLabel(parent, "待机", 26, true);
    if (g_stateLabel[idx]) {
        setLabelColor((XWidget*)g_stateLabel[idx], TH_MUTED);
        XBoxLayout_addWidget(root, (XWidget*)g_stateLabel[idx]);
    }

    g_ioLabel[idx] = makeLabel(parent, "DO: 开=0 关=0    DI: 开到位=0 关到位=0",
                               14, false);
    if (g_ioLabel[idx]) {
        setLabelColor((XWidget*)g_ioLabel[idx], TH_MUTED);
        XBoxLayout_addWidget(root, (XWidget*)g_ioLabel[idx]);
    }

    g_countLabel[idx] = makeLabel(parent,
        "开 0 次 | 关 0 次 | 动作超时 0 | 通信错 0 | 最近反馈 --", 14, false);
    if (g_countLabel[idx]) {
        setLabelColor((XWidget*)g_countLabel[idx], TH_MUTED);
        XBoxLayout_addWidget(root, (XWidget*)g_countLabel[idx]);
    }

    g_modLabel[idx] = makeLabel(parent, "调节：估算 --（先初始化/回零/全开）",
                                14, false);
    if (g_modLabel[idx]) {
        setLabelColor((XWidget*)g_modLabel[idx], TH_MUTED);
        XBoxLayout_addWidget(root, (XWidget*)g_modLabel[idx]);
    }

    /* 调节定位：目标开度 + 回零/全开/切电源 */
    row = rowNew();
    rowAddLabel(row, "目标开度");
    g_targetSpin[idx] = makeSpin(parent, 0, 100, 50, 70);
    if (g_targetSpin[idx]) XBoxLayout_addWidget(row, (XWidget*)g_targetSpin[idx]);
    rowAddLabel(row, "%");
    g_modPosBtn[idx] = makeButton(parent, "定位", 70);
    g_modHomeBtn[idx] = makeButton(parent, "回零", 70);
    g_modOpenBtn[idx] = makeButton(parent, "全开", 70);
    g_modCutBtn[idx] = makeButton(parent, "切电源", 80);
    styleButton(g_modPosBtn[idx], BTN_PRIMARY);
    styleButton(g_modCutBtn[idx], BTN_DANGER);
    if (g_modPosBtn[idx]) XBoxLayout_addWidget(row, (XWidget*)g_modPosBtn[idx]);
    if (g_modHomeBtn[idx]) XBoxLayout_addWidget(row, (XWidget*)g_modHomeBtn[idx]);
    if (g_modOpenBtn[idx]) XBoxLayout_addWidget(row, (XWidget*)g_modOpenBtn[idx]);
    if (g_modCutBtn[idx]) XBoxLayout_addWidget(row, (XWidget*)g_modCutBtn[idx]);
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(root, (XLayout*)row);

    /* 开环定位参数：全行程（含启动死区）/ 启动死区 */
    row = rowNew();
    rowAddLabel(row, "全行程(ms)");
    g_fullSpin[idx] = makeSpin(parent, 1000, 30000, 9000, 90);
    if (g_fullSpin[idx]) XBoxLayout_addWidget(row, (XWidget*)g_fullSpin[idx]);
    rowAddLabel(row, "死区(ms)");
    g_deadSpin[idx] = makeSpin(parent, 0, 2000, 150, 80);
    if (g_deadSpin[idx]) XBoxLayout_addWidget(row, (XWidget*)g_deadSpin[idx]);
    g_modCalibBtn[idx] = makeButton(parent, "初始化校时", 110);
    styleButton(g_modCalibBtn[idx], BTN_ACCENT);
    if (g_modCalibBtn[idx])
        XBoxLayout_addWidget(row, (XWidget*)g_modCalibBtn[idx]);
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(root, (XLayout*)row);

    row = rowNew();
    g_openBtn[idx] = makeButton(parent, "手动开阀", 110);
    g_closeBtn[idx] = makeButton(parent, "手动关阀", 110);
    if (g_openBtn[idx]) XBoxLayout_addWidget(row, (XWidget*)g_openBtn[idx]);
    if (g_closeBtn[idx]) XBoxLayout_addWidget(row, (XWidget*)g_closeBtn[idx]);
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(root, (XLayout*)row);

    /* 槽：每个按钮一个专用槽（sender 传的是 receiver，不能按 sender 判向） */
    if (g_openBtn[idx])
        XObject_connect((XObject*)g_openBtn[idx],
            (size_t)XAbstractButton_clicked_signal(
                (XAbstractButton*)g_openBtn[idx], false),
            (XObject*)g_win, idx == 0 ? onOpen0 : onOpen1,
            XConnectionType_Direct);
    if (g_closeBtn[idx])
        XObject_connect((XObject*)g_closeBtn[idx],
            (size_t)XAbstractButton_clicked_signal(
                (XAbstractButton*)g_closeBtn[idx], false),
            (XObject*)g_win, idx == 0 ? onClose0 : onClose1,
            XConnectionType_Direct);
    if (g_enableCheck[idx])
        XObject_connect((XObject*)g_enableCheck[idx],
            (size_t)XAbstractButton_clicked_signal(
                (XAbstractButton*)g_enableCheck[idx], false),
            (XObject*)g_win, idx == 0 ? onEnable0 : onEnable1,
            XConnectionType_Direct);
    if (g_modPosBtn[idx])
        XObject_connect((XObject*)g_modPosBtn[idx],
            (size_t)XAbstractButton_clicked_signal(
                (XAbstractButton*)g_modPosBtn[idx], false),
            (XObject*)g_win, idx == 0 ? onModPos0 : onModPos1,
            XConnectionType_Direct);
    if (g_modHomeBtn[idx])
        XObject_connect((XObject*)g_modHomeBtn[idx],
            (size_t)XAbstractButton_clicked_signal(
                (XAbstractButton*)g_modHomeBtn[idx], false),
            (XObject*)g_win, idx == 0 ? onModHome0 : onModHome1,
            XConnectionType_Direct);
    if (g_modOpenBtn[idx])
        XObject_connect((XObject*)g_modOpenBtn[idx],
            (size_t)XAbstractButton_clicked_signal(
                (XAbstractButton*)g_modOpenBtn[idx], false),
            (XObject*)g_win, idx == 0 ? onModOpen0 : onModOpen1,
            XConnectionType_Direct);
    if (g_modCutBtn[idx])
        XObject_connect((XObject*)g_modCutBtn[idx],
            (size_t)XAbstractButton_clicked_signal(
                (XAbstractButton*)g_modCutBtn[idx], false),
            (XObject*)g_win, idx == 0 ? onModCut0 : onModCut1,
            XConnectionType_Direct);
    if (g_modCalibBtn[idx])
        XObject_connect((XObject*)g_modCalibBtn[idx],
            (size_t)XAbstractButton_clicked_signal(
                (XAbstractButton*)g_modCalibBtn[idx], false),
            (XObject*)g_win, idx == 0 ? onModCalib0 : onModCalib1,
            XConnectionType_Direct);
}

static void buildUI(void)
{
    XVBoxLayout* root;
    XVBoxLayout* rootWin;      /* 顶层：视口边距 + 滚动区（2026-12-08）。 */
    XScrollArea* scroll;       /* 垂直滚动壳：窗口矮于内容时出滚动条。 */
    XWidget* content;          /* 滚动内容容器（原 root 的宿主）。 */
    XHBoxLayout* row;
    XHBoxLayout* cards;
    XVBoxLayout* card0;
    XVBoxLayout* card1;
    XWidget* panel;
    XVBoxLayout* panelLayout;
    XWidget* panelHost;
    XVBoxLayout* panelHostLayout;
    XWidget* frame0;
    XWidget* frame1;
    XWidget* host0;
    XWidget* host1;
    XVBoxLayout* hostLayout0;
    XVBoxLayout* hostLayout1;
    XWidget* logCard;
    XVBoxLayout* logLayout;
    XWidget* logHost;
    XVBoxLayout* logHostLayout;
    XLabel* lbl;
    XLabel* subtitle;
    XWidget* panelParent;
    int i;

    g_win = XWidget_create(NULL, 0);
    if (!g_win) return;
    XWidget_setWindowTitle_2(g_win, "电动球阀循环/调节测试");
    XWidget_setGeometry(g_win, 80, 60, 1180, 900);
    XWidget_setBackgroundRole(g_win, XPaletteColorRole_Window);
    XWidget_setAutoFillBackground(g_win, true);

    /* [2026-12-08 垂直滚动壳] 内容按 900 高设计，窗口视口更矮（最大化
       1366x728 等）时此前底部（运行日志）直接被裁掉、无滚动条——框架
       现成 XScrollArea 装进去。内容宿主 = 滚动区**视口**（对标 HsfLogin
       的成熟用法：布局直接建在 XAbstractScrollArea_viewport 上，不用
       setWidget/widgetResizable——视口布局天然即「视口 ≥ 内容时拉伸、
       视口 < 内容时出滚动条」语义）。 */
    rootWin = XVBoxLayout_create(g_win);
    if (!rootWin) return;
    /* CSD 标题栏浮在内容区顶部：上边距必须让出条高，否则首行标题会被
     * 标题栏盖住上半截（1180x780 实测）。边距放视口（rootWin）——滚动
     * 条贴窗口右缘、左右留白不随滚动跑。 */
    XLayout_setContentsMargins((XLayout*)rootWin, 20,
                               XTitleBar_defaultHeight() + 14, 20, 16);
    scroll = XScrollArea_create(g_win, 0);
    g_scroll = scroll;
    if (scroll) {
        XWidget_setBackgroundRole((XWidget*)scroll,
                                  XPaletteColorRole_Window);
        XWidget_setAutoFillBackground((XWidget*)scroll, true);
        /* 对标 HsfLogin 三件套：widgetResizable 与 viewport 布局同用。 */
        XScrollArea_setWidgetResizable(scroll, true);
        XBoxLayout_addWidget(rootWin, (XWidget*)scroll);
    }
    content = XWidget_create(scroll ? (XWidget*)scroll : g_win, 0);
    if (!content) return;
    XWidget_setBackgroundRole(content, XPaletteColorRole_Window);
    XWidget_setAutoFillBackground(content, true);
    if (scroll) {
        XScrollBar* vsb;
        XWidget* vp = XAbstractScrollArea_viewport(
            (XAbstractScrollArea*)scroll);
        if (vp) {
            /* [XGui 不填底家族] viewport 不填底 = 滚动后旧帧透出（残影）
               + 滚动条列透桌面。强制 Window 色填充。 */
            XWidget_setBackgroundRole(vp, XPaletteColorRole_Window);
            XWidget_setAutoFillBackground(vp, true);
        }
        XScrollArea_setWidget(scroll, content);
        vsb = XAbstractScrollArea_verticalScrollBar(
                  (XAbstractScrollArea*)scroll);
        if (vsb)
            XObject_connect((XObject*)vsb,
                (size_t)XScrollBar_valueChanged_signal(vsb, 0),
                (XObject*)g_win, onScrollMoved,
                XConnectionType_Direct);
    }
    root = XVBoxLayout_create(content);
    if (!root) return;
    XLayout_setSpacing((XLayout*)root, 14);

    row = rowNew();
    lbl = makeAccentBar(content, 4, 30);
    if (lbl) XBoxLayout_addWidget(row, (XWidget*)lbl);
    XBoxLayout_addSpacing(row, 10);
    g_title = makeLabel(content, "电动球阀测试台", 28, true);
    if (g_title) {
        setLabelColor((XWidget*)g_title, TH_TEXT);
        XBoxLayout_addWidget(row, (XWidget*)g_title);
    }
    XBoxLayout_addSpacing(row, 16);
    subtitle = makeLabel(content,
        "Modbus-RTU · 2DI+2DO · 循环 / 调节定位", 13, false);
    if (subtitle) {
        setLabelColor((XWidget*)subtitle, TH_MUTED);
        XBoxLayout_addWidget(row, (XWidget*)subtitle);
    }
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(root, (XLayout*)row);

    /* 配置区白卡：外框 1px + 内层白卡（普通 XWidget 才会填背景）。 */
    panel = NULL;
    panelLayout = NULL;
    panelHost = makeBorderHost(content);
    if (panelHost) {
        panelHostLayout = XVBoxLayout_create(panelHost);
        if (panelHostLayout) {
            XLayout_setContentsMargins((XLayout*)panelHostLayout, 1, 1, 1, 1);
            XLayout_setSpacing((XLayout*)panelHostLayout, 0);
        }
        panel = XWidget_create(panelHost, 0);
        if (panel) {
            XWidget_setBackgroundRole(panel, XPaletteColorRole_Base);
            XWidget_setAutoFillBackground(panel, true);
            XWidget_setSizePolicy(panel, XWidgetSizePolicy_Expanding,
                                  XWidgetSizePolicy_Preferred);
            styleCardContainer(panel, "configPanel", "#FFFFFF");
            panelLayout = XVBoxLayout_create(panel);
            if (panelLayout) {
                XLayout_setContentsMargins((XLayout*)panelLayout,
                                           16, 14, 16, 14);
                XLayout_setSpacing((XLayout*)panelLayout, 10);
            }
        }
        if (panel && panelHostLayout) {
            XBoxLayout_addWidget(panelHostLayout, panel);
            XBoxLayout_addWidget(root, panelHost);
        }
    }
    if (!panel) {
        panel = XWidget_create(content, 0);
        if (panel) {
            XWidget_setBackgroundRole(panel, XPaletteColorRole_Base);
            XWidget_setAutoFillBackground(panel, true);
            XWidget_setSizePolicy(panel, XWidgetSizePolicy_Expanding,
                                  XWidgetSizePolicy_Preferred);
            styleCardContainer(panel, "configPanel", "#FFFFFF");
            panelLayout = XVBoxLayout_create(panel);
            if (panelLayout) {
                XLayout_setContentsMargins((XLayout*)panelLayout,
                                           16, 14, 16, 14);
                XLayout_setSpacing((XLayout*)panelLayout, 10);
            }
            XBoxLayout_addWidget(root, panel);
        }
    }
    if (!panelLayout) {
        panelLayout = XVBoxLayout_create(NULL);
        XLayout_setSpacing((XLayout*)panelLayout, 10);
        XBoxLayout_addLayout(root, (XLayout*)panelLayout);
    }
    panelParent = panel ? panel : content;
    g_rowParent = panelParent;

    /* 工作模式：循环测试 / 调节定位 */
    row = rowNew();
    rowAddLabel(row, "工作模式");
    g_modeCombo = XComboBox_create(panelParent, 0);
    if (g_modeCombo) {
        XComboBox_addItem_2(g_modeCombo, "循环测试");
        XComboBox_addItem_2(g_modeCombo, "调节定位");
        XComboBox_setCurrentIndex(g_modeCombo, 0);
        XWidget_setFixedWidth((XWidget*)g_modeCombo, 130);
        XWidget_setFixedHeight((XWidget*)g_modeCombo, 30);
        XBoxLayout_addWidget(row, (XWidget*)g_modeCombo);
        XObject_connect((XObject*)g_modeCombo,
            (size_t)XComboBox_activated_signal(g_modeCombo, 0),
            (XObject*)g_win, onModeChanged, XConnectionType_Direct);
    }
    XBoxLayout_addSpacing(row, 16);
    lbl = makeLabel(panelParent,
        "循环=整阀开关长稳；调节=按目标开度定位（先初始化/回零/全开）", 13, false);
    if (lbl) {
        setLabelColor((XWidget*)lbl, TH_MUTED);
        XBoxLayout_addWidget(row, (XWidget*)lbl);
    }
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(panelLayout, (XLayout*)row);

    /* 配置行 1：串口/波特率/站号 */
    row = rowNew();
    rowAddLabel(row, "串口");
    g_portEdit = XLineEdit_create(panelParent, 0);
    if (g_portEdit) {
        XLineEdit_setText(g_portEdit, "COM17");
        XWidget_setFixedWidth((XWidget*)g_portEdit, 110);
        XWidget_setFixedHeight((XWidget*)g_portEdit, 30);
        XBoxLayout_addWidget(row, (XWidget*)g_portEdit);
    }
    rowAddLabel(row, "波特率");
    g_baudCombo = XComboBox_create(panelParent, 0);
    if (g_baudCombo) {
        XComboBox_addItem_2(g_baudCombo, "9600");
        XComboBox_addItem_2(g_baudCombo, "19200");
        XComboBox_addItem_2(g_baudCombo, "38400");
        XComboBox_addItem_2(g_baudCombo, "57600");
        XComboBox_addItem_2(g_baudCombo, "115200");
        XComboBox_setCurrentIndex(g_baudCombo, 4);
        XWidget_setFixedWidth((XWidget*)g_baudCombo, 100);
        XWidget_setFixedHeight((XWidget*)g_baudCombo, 30);
        XBoxLayout_addWidget(row, (XWidget*)g_baudCombo);
    }
    for (i = 0; i < MAX_VALVES; ++i) {
        char buf[32];
        snprintf(buf, sizeof(buf), "站号%d", i + 1);
        rowAddLabel(row, buf);
        g_unitSpin[i] = makeSpin(panelParent, 1, 247, i == 0 ? 10 : 11, 70);
        if (g_unitSpin[i]) XBoxLayout_addWidget(row, (XWidget*)g_unitSpin[i]);
    }
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(panelLayout, (XLayout*)row);

    /* 配置行 2：间隔/超时/按钮 */
    row = rowNew();
    rowAddLabel(row, "动作间隔(秒)");
    g_intervalSpin = makeSpin(panelParent, 5, 3600, 60, 90);
    if (g_intervalSpin) XBoxLayout_addWidget(row, (XWidget*)g_intervalSpin);
    rowAddLabel(row, "动作超时(秒)");
    g_feedbackSpin = makeSpin(panelParent, 1, 120, 15, 90);
    if (g_feedbackSpin) XBoxLayout_addWidget(row, (XWidget*)g_feedbackSpin);

    g_connectBtn = makeButton(panelParent, "连接", 90);
    g_startBtn = makeButton(panelParent, "启动", 90);
    g_stopBtn = makeButton(panelParent, "停止", 90);
    g_resetBtn = makeButton(panelParent, "清零计数", 100);
    styleButton(g_connectBtn, BTN_PRIMARY);
    styleButton(g_startBtn, BTN_SUCCESS);
    styleButton(g_stopBtn, BTN_WARNING);
    if (g_connectBtn) XBoxLayout_addWidget(row, (XWidget*)g_connectBtn);
    if (g_startBtn) XBoxLayout_addWidget(row, (XWidget*)g_startBtn);
    if (g_stopBtn) XBoxLayout_addWidget(row, (XWidget*)g_stopBtn);
    if (g_resetBtn) XBoxLayout_addWidget(row, (XWidget*)g_resetBtn);
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(panelLayout, (XLayout*)row);

    if (g_connectBtn)
        XObject_connect((XObject*)g_connectBtn,
            (size_t)XAbstractButton_clicked_signal((XAbstractButton*)g_connectBtn, false),
            (XObject*)g_win, onConnectClicked, XConnectionType_Direct);
    if (g_startBtn)
        XObject_connect((XObject*)g_startBtn,
            (size_t)XAbstractButton_clicked_signal((XAbstractButton*)g_startBtn, false),
            (XObject*)g_win, onStartClicked, XConnectionType_Direct);
    if (g_stopBtn)
        XObject_connect((XObject*)g_stopBtn,
            (size_t)XAbstractButton_clicked_signal((XAbstractButton*)g_stopBtn, false),
            (XObject*)g_win, onStopClicked, XConnectionType_Direct);
    if (g_resetBtn)
        XObject_connect((XObject*)g_resetBtn,
            (size_t)XAbstractButton_clicked_signal((XAbstractButton*)g_resetBtn, false),
            (XObject*)g_win, onResetClicked, XConnectionType_Direct);

    /* 链路/统计 */
    row = rowNew();
    g_linkLabel = makeLabel(panelParent, "● 链路：未连接    串口：COM17", 14, false);
    g_statLabel = makeLabel(panelParent, "请求 0 | 成功 0 | 错误 0", 14, false);
    if (g_linkLabel) {
        setLabelColor((XWidget*)g_linkLabel, TH_FAINT);
        XBoxLayout_addWidget(row, (XWidget*)g_linkLabel);
    }
    XBoxLayout_addSpacing(row, 30);
    if (g_statLabel) {
        setLabelColor((XWidget*)g_statLabel, TH_MUTED);
        XBoxLayout_addWidget(row, (XWidget*)g_statLabel);
    }
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(panelLayout, (XLayout*)row);
    g_rowParent = g_win;

    /* 两张阀卡并排（1px 外框 + 内层白卡） */
    cards = rowNew();
    XLayout_setSpacing((XLayout*)cards, 16);
    host0 = makeBorderHost(content);
    host1 = makeBorderHost(content);
    frame0 = NULL;
    frame1 = NULL;
    card0 = NULL;
    card1 = NULL;
    if (host0) {
        hostLayout0 = XVBoxLayout_create(host0);
        if (hostLayout0) {
            XLayout_setContentsMargins((XLayout*)hostLayout0, 1, 1, 1, 1);
            XLayout_setSpacing((XLayout*)hostLayout0, 0);
        }
        frame0 = XWidget_create(host0, 0);
        if (frame0) {
            XWidget_setBackgroundRole(frame0, XPaletteColorRole_Base);
            XWidget_setAutoFillBackground(frame0, true);
            XWidget_setSizePolicy(frame0, XWidgetSizePolicy_Expanding,
                                  XWidgetSizePolicy_Preferred);
            styleCardContainer(frame0, "valveCard0", "#FFFFFF");
            card0 = XVBoxLayout_create(frame0);
            if (card0) {
                XLayout_setContentsMargins((XLayout*)card0, 16, 14, 16, 14);
                XLayout_setSpacing((XLayout*)card0, 8);
                buildValveCard(frame0, card0, 0);
                if (hostLayout0) XBoxLayout_addWidget(hostLayout0, frame0);
                XBoxLayout_addWidget(cards, host0);
            }
        }
    }
    if (!card0) {
        card0 = XVBoxLayout_create(NULL);
        if (card0) {
            XLayout_setSpacing((XLayout*)card0, 8);
            buildValveCard(content, card0, 0);
            XBoxLayout_addLayout(cards, (XLayout*)card0);
        }
    }
    if (host1) {
        hostLayout1 = XVBoxLayout_create(host1);
        if (hostLayout1) {
            XLayout_setContentsMargins((XLayout*)hostLayout1, 1, 1, 1, 1);
            XLayout_setSpacing((XLayout*)hostLayout1, 0);
        }
        frame1 = XWidget_create(host1, 0);
        if (frame1) {
            XWidget_setBackgroundRole(frame1, XPaletteColorRole_Base);
            XWidget_setAutoFillBackground(frame1, true);
            XWidget_setSizePolicy(frame1, XWidgetSizePolicy_Expanding,
                                  XWidgetSizePolicy_Preferred);
            styleCardContainer(frame1, "valveCard1", "#FFFFFF");
            card1 = XVBoxLayout_create(frame1);
            if (card1) {
                XLayout_setContentsMargins((XLayout*)card1, 16, 14, 16, 14);
                XLayout_setSpacing((XLayout*)card1, 8);
                buildValveCard(frame1, card1, 1);
                if (hostLayout1) XBoxLayout_addWidget(hostLayout1, frame1);
                XBoxLayout_addWidget(cards, host1);
            }
        }
    }
    if (!card1) {
        card1 = XVBoxLayout_create(NULL);
        if (card1) {
            XLayout_setSpacing((XLayout*)card1, 8);
            buildValveCard(content, card1, 1);
            XBoxLayout_addLayout(cards, (XLayout*)card1);
        }
    }
    XBoxLayout_addLayout(root, (XLayout*)cards);

    row = rowNew();
    lbl = makeAccentBar(content, 4, 20);
    if (lbl) XBoxLayout_addWidget(row, (XWidget*)lbl);
    XBoxLayout_addSpacing(row, 10);
    lbl = makeLabel(content, "运行日志", 17, true);
    if (lbl) {
        setLabelColor((XWidget*)lbl, TH_TEXT);
        XBoxLayout_addWidget(row, (XWidget*)lbl);
    }
    XBoxLayout_addSpacing(row, 12);
    lbl = makeLabel(content,
        "动作 / 反馈 / 超时 / 切电源；每 30 秒一条心跳", 12, false);
    if (lbl) {
        setLabelColor((XWidget*)lbl, TH_MUTED);
        XBoxLayout_addWidget(row, (XWidget*)lbl);
    }
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(root, (XLayout*)row);

    logHost = makeBorderHost(content);
    logCard = NULL;
    logLayout = NULL;
    logHostLayout = NULL;
    if (logHost) {
        XWidget_setSizePolicy(logHost, XWidgetSizePolicy_Expanding,
                              XWidgetSizePolicy_Expanding);
        logHostLayout = XVBoxLayout_create(logHost);
        if (logHostLayout) {
            XLayout_setContentsMargins((XLayout*)logHostLayout, 1, 1, 1, 1);
            XLayout_setSpacing((XLayout*)logHostLayout, 0);
        }
        logCard = logHostLayout ? XWidget_create(logHost, 0) : NULL;
        if (logCard) {
            XWidget_setBackgroundRole(logCard,
                                      XPaletteColorRole_AlternateBase);
            XWidget_setAutoFillBackground(logCard, true);
            XWidget_setSizePolicy(logCard, XWidgetSizePolicy_Expanding,
                                  XWidgetSizePolicy_Expanding);
            styleCardContainer(logCard, "logCard", "#F8FAFC");
            logLayout = XVBoxLayout_create(logCard);
            if (logLayout) {
                XLayout_setContentsMargins((XLayout*)logLayout,
                                           10, 10, 10, 10);
                XLayout_setSpacing((XLayout*)logLayout, 0);
            }
            g_log = XPlainTextEdit_create(logCard, 0);
            if (g_log) {
                XPlainTextEdit_setReadOnly(g_log, true);
                XWidget_setMinimumHeight((XWidget*)g_log, 170);
                setFontPx((XWidget*)g_log, 13, false);
                /* 引擎的 XPlainTextEdit 没有 QSS 绘制点：保持浅色正文，
                 * 靠外层 1px 框+内边距做边界，不做深底浅字。 */
                XWidget_setBackgroundRole((XWidget*)g_log,
                                          XPaletteColorRole_Base);
                XWidget_setAutoFillBackground((XWidget*)g_log, true);
                if (logLayout) {
                    XBoxLayout_addWidget(logLayout, (XWidget*)g_log);
                    XBoxLayout_setStretchFactor(logLayout,
                                                (XWidget*)g_log, 1);
                }
            }
            if (g_log && logLayout) {
                XBoxLayout_addWidget(logHostLayout, logCard);
                XBoxLayout_setStretchFactor(logHostLayout, logCard, 1);
                XBoxLayout_addWidget(root, logHost);
                XBoxLayout_setStretchFactor(root, logHost, 1);
            }
        }
    }
    if (!g_log || !logHostLayout || !logLayout) {
        g_log = XPlainTextEdit_create(content, 0);
        if (g_log) {
            XPlainTextEdit_setReadOnly(g_log, true);
            XWidget_setMinimumHeight((XWidget*)g_log, 170);
            setFontPx((XWidget*)g_log, 13, false);
            XBoxLayout_addWidget(root, (XWidget*)g_log);
            XBoxLayout_setStretchFactor(root, (XWidget*)g_log, 1);
        }
    }

    for (i = 0; i < MAX_VALVES; ++i) {
        g_valves[i].unit = g_unitSpin[i] ? XSpinBox_value(g_unitSpin[i])
                                         : (i == 0 ? 10 : 11);
        g_valves[i].state = VS_IDLE;
        g_valves[i].lastFeedbackMs = -1;
    }
    /* 本工具在加进布局前逐个改了标签字体（大标题/状态字），布局的
     * 缓存度量可能仍是旧字体高度 ⇒ 标题被下一行盖住。建完统一失效重算。 */
    XLayout_invalidate((XLayout*)root);
    XLayout_activate((XLayout*)root);
    XLayout_invalidate((XLayout*)rootWin);
    XLayout_activate((XLayout*)rootWin);
    XWidget_updateGeometry(g_win);
    {
        XRect r;
        r = XWidget_geometry(g_win);
        fprintf(stderr, "[GEO] win=%dx%d\n", r.width, r.height);
        r = XWidget_geometry((XWidget*)scroll);
        fprintf(stderr, "[GEO] scroll=%d,%d %dx%d\n",
                r.x, r.y, r.width, r.height);
        r = XWidget_geometry(content);
        fprintf(stderr, "[GEO] content=%d,%d %dx%d\n",
                r.x, r.y, r.width, r.height);
        {
            XSize sh = XWidget_sizeHint_base(content);
            XSize mh = XWidget_minimumSizeHint_base(content);
            fprintf(stderr, "[GEO] content_hint=%dx%d min=%dx%d\n",
                    sh.width, sh.height, mh.width, mh.height);
        }
        if (g_title) {
            r = XWidget_geometry((XWidget*)g_title);
            fprintf(stderr, "[GEO] title=%d,%d %dx%d\n",
                    r.x, r.y, r.width, r.height);
        }
    }
    logf("工具就绪：请确认串口/站号后按“启动”");
}

/* ==================== 入口 ==================== */
int main(int argc, char** argv)
{
    XGuiApplication* app;
    XFont* appFont;
    int i;
    int unitIdx = 0;
    int ret;

    g_startMs = nowMs();
    g_lastHeartbeatMs = g_startMs;
#if defined(_WIN32)
    /* 长跑（整晚）期间阻止系统自动睡眠；只要求系统保持唤醒，允许显示器
     * 熄灭（不加 ES_DISPLAY_REQUIRED）。退出时清除。 */
    (void)SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
#endif
    /* 命令行仅用于无头验证：--port/--baud/--units/--seconds */
    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
            g_exitSeconds = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            i++;
            /* 推迟到 UI 建好后写入 g_portEdit */
        } else if (strcmp(argv[i], "--baud") == 0 && i + 1 < argc) {
            i++; /* 值在 UI 建好后的第二趟解析里应用（写进波特率下拉） */
        } else if (strcmp(argv[i], "--units") == 0 && i + 1 < argc) {
            i++;
        } else if (strcmp(argv[i], "--shot") == 0 && i + 1 < argc) {
            g_shotPath = argv[++i];
        } else if (strcmp(argv[i], "--autostart") == 0) {
            g_autoStart = true;
        } else if (strcmp(argv[i], "--mod") == 0) {
            g_autoMod = true;
        } else if (strcmp(argv[i], "--gpu") == 0) {
            /* 缺省即 GPU（2026-12-07 第二轮定案），保留此开关只为兼容旧
               脚本（--mod --gpu 等），行为=缺省。显式软件用 --sw。 */
        } else if (strcmp(argv[i], "--sw") == 0 ||
                   strcmp(argv[i], "--software") == 0) {
            g_forceSw = true;
        } else if (strcmp(argv[i], "--calib") == 0) {
            g_autoCalib = true;
        } else if (strcmp(argv[i], "--pos") == 0 && i + 1 < argc) {
            /* --pos 50 或 --pos 50,25,75,0（逗号分隔序列，依次定位） */
            g_autoCalib = true;   /* 定位前先初始化校时 */
            {
                const char* pp = argv[++i];
                char buf[128];
                char* tok;
                snprintf(buf, sizeof(buf), "%s", pp);
                tok = strtok(buf, ",");
                while (tok && g_autoPosSeqN < 16) {
                    int v = atoi(tok);
                    if (v < 0) v = 0;
                    if (v > 100) v = 100;
                    g_autoPosSeq[g_autoPosSeqN++] = v;
                    tok = strtok(NULL, ",");
                }
            }
        } else if (strcmp(argv[i], "--disable") == 0 && i + 1 < argc) {
            g_disableList = argv[++i];
        } else if (strcmp(argv[i], "--log-file") == 0 && i + 1 < argc) {
            const char* path = argv[++i];
            g_logFile = fopen(path, "w");
            if (!g_logFile)
                fprintf(stderr, "ValveCycleGui: 日志文件打开失败（只进界面日志）%s\n",
                        path);
        }
    }
    if (g_autoCalib) {
        /* --calib 是无人值守/联调用：等价 --mod --autostart + 连接后校时。 */
        g_autoMod = true;
        g_autoStart = true;
    }

    app = XGuiApplication_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, argc, argv);
    if (!app) {
        fprintf(stderr, "ValveCycleGui: app create failed\n");
        return 1;
    }
    appFont = XGuiApplication_font();
    if (appFont) {
        XFont_setPixelSize(appFont, 15);
        XGuiApplication_setFont(appFont);
    }
    applyAppTheme();
    /*
     * [2026-12-07 渲染后端定案（第二轮修订）] 默认走**框架缺省（GPU）**，
     * --sw 显式降软件光栅。第一轮曾默认软件（--gpu 切回）：当时 Vulkan
     * swap 腿在向日葵 OrayIdd 虚拟屏上 acquire 每帧 62~110ms 且绘制腿
     * 无降级路径，拖动卡死。第二轮驱动层落地「降级渲染」（stall 粘性 ⇒
     * 整帧渲染进快照图，免 acquire，5s 探测自动回 swap）后，本机实测
     * GPU 拖动 12~40 FPS、每步 47~76ms，**反而快过软件腿**（软件全窗
     * BitBlt ~500ms/步，拖动中 2~8 FPS）——软件缺省的理由消失，且用户
     * 明确口径「我就要默认 GPU」。正常机器上 swap 原生路径不变；异常
     * 显示栈（RDP/OrayIdd）由降级渲染兜底。 */
    {
        const char* be = getenv("XGUI_RENDER_BACKEND");
        if (g_forceSw || (be && be[0] &&
            strncmp(be, "software", 8) == 0))
            XGpuRenderBackend_addRequestedOverride(false);
    }

    XMemset(g_valves, 0, sizeof(g_valves));
    XMemset(g_mod, 0, sizeof(g_mod));
    g_valves[0].unit = 10;
    g_valves[1].unit = 11;
    g_valves[0].lastFeedbackMs = -1;
    g_valves[1].lastFeedbackMs = -1;

    g_diUnit = XModbusDataUnit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                         XModbusDiscreteInputs, 0, DI_COUNT);
    g_writeUnit = XModbusDataUnit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            XModbusCoils, 0, 2);
    if (!g_diUnit || !g_writeUnit) {
        fprintf(stderr, "ValveCycleGui: data unit create failed\n");
        return 1;
    }

    buildUI();
    if (!g_win) {
        fprintf(stderr, "ValveCycleGui: window create failed\n");
        return 1;
    }
    /* 勾选框是“参与测试”的唯一事实源：建页后先同步到 enabled，
     * 否则调节模式在没按过“启动”时所有调节按钮都是灰的。 */
    for (i = 0; i < MAX_VALVES; ++i) {
        g_valves[i].enabled = g_enableCheck[i]
            ? (XCheckBox_isChecked(g_enableCheck[i]) ? 1 : 0) : 1;
    }

    /* 命令行覆盖（UI 建好后） */
    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc && g_portEdit) {
            XLineEdit_setText(g_portEdit, argv[++i]);
        } else if (strcmp(argv[i], "--units") == 0 && i + 1 < argc) {
            const char* p = argv[++i];
            unitIdx = 0;
            while (p && *p && unitIdx < MAX_VALVES) {
                int u = atoi(p);
                if (u >= 1 && u <= 247 && g_unitSpin[unitIdx]) {
                    XSpinBox_setValue(g_unitSpin[unitIdx], u);
                    g_valves[unitIdx].unit = u;
                }
                p = strchr(p, ',');
                if (p) ++p;
                ++unitIdx;
            }
        } else if (strcmp(argv[i], "--baud") == 0 && i + 1 < argc) {
            int baud = atoi(argv[++i]);
            if (g_baudCombo && baud > 0) {
                char want[16];
                int k;
                int n = XComboBox_count(g_baudCombo);
                snprintf(want, sizeof(want), "%d", baud);
                for (k = 0; k < n; ++k) {
                    const char* item = XComboBox_itemText_2(g_baudCombo, k);
                    if (item && strcmp(item, want) == 0) {
                        XComboBox_setCurrentIndex(g_baudCombo, k);
                        break;
                    }
                }
            }
        } else if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc) {
            if (g_intervalSpin) XSpinBox_setValue(g_intervalSpin, atoi(argv[++i]));
        } else if (strcmp(argv[i], "--feedback") == 0 && i + 1 < argc) {
            if (g_feedbackSpin) XSpinBox_setValue(g_feedbackSpin, atoi(argv[++i]));
        }
    }

    /* --disable：把指定站号从测试集合里去掉（界面上等同取消勾选）。 */
    if (g_disableList) {
        const char* p = g_disableList;
        while (p && *p) {
            int u = atoi(p);
            int k;
            for (k = 0; k < MAX_VALVES; ++k) {
                if (g_valves[k].unit == u) {
                    if (g_enableCheck[k])
                        XCheckBox_setChecked(g_enableCheck[k], false);
                    g_valves[k].enabled = 0;
                    g_valves[k].state = VS_DISABLED;
                    break;
                }
            }
            p = strchr(p, ',');
            if (p) ++p;
        }
    }
    if (g_autoMod) {
        g_modMode = 1;
        if (g_modeCombo) XComboBox_setCurrentIndex(g_modeCombo, 1);
        logf("--mod：启动为调节定位模式（连接后先切 0/1 电源，再初始化/回零/全开）");
    }
    g_tick = XTimer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (g_tick) {
        XTimer_setInterval(g_tick, g_modMode ? 50 : TICK_MS);
        XTimer_setTimerCallback(g_tick, tick);
        XTimer_setUserData(g_tick, NULL);
        XTimer_start_base(g_tick);
    }
    uiUpdate();
    XWidget_showNormal(g_win);
    if (g_autoStart) {
        if (g_autoMod) {
            logf("--mod --autostart：自动连接（不启动循环）");
            if (!rtuConnect()) logf("自动连接失败，请检查串口");
            if (g_autoCalib && g_rtu) modCalibStart(0);
            uiUpdate();
        } else {
            logf("--autostart：自动连接并启动");
            onStartClicked(NULL, NULL);
        }
    }
    if (g_exitSeconds > 0)
        logf("无头模式：%d 秒后自动退出", g_exitSeconds);
    ret = XGuiApplication_exec();

    if (g_tick) {
        XTimer_stop_base(g_tick);
        XObject_deleteLater((XObject*)g_tick);
        g_tick = NULL;
    }
    guiSafeStopOnExit();
    if (g_rtu) rtuDisconnect();
    if (g_diUnit) XClassDelete((XClass*)g_diUnit);
    if (g_writeUnit) XClassDelete((XClass*)g_writeUnit);
    g_diUnit = g_writeUnit = NULL;
#if defined(_WIN32)
    (void)SetThreadExecutionState(ES_CONTINUOUS);
#endif
    if (g_logFile) { fclose(g_logFile); g_logFile = NULL; }
    return ret;
}
