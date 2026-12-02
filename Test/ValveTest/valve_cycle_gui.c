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
 *                                  [--log-file PATH] [--seconds N]
 *             --autostart 自动连接并启动（无头/联调用）；
 *             --seconds N 到点自动退出；--log-file 同步写文本日志；
 *             --shot PATH 渲染约 1s 后存 PNG 并退出（布局验证用）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>

#if defined(_WIN32)
#include <windows.h> /* SetThreadExecutionState：长跑测试期间阻止系统休眠 */
#endif

#include "XGuiApplication.h"
#include "XWidget.h"
#include "XWidget_Protected.h" /* XWidget_paintImage：--shot 离屏取帧 */
#include "XTitleBar_Protected.h" /* 标题栏条高：内容区顶部让位 */
#include "XLabel.h"
#include "XPushButton.h"
#include "XAbstractButton.h"
#include "XCheckBox.h"
#include "XLineEdit.h"
#include "XSpinBox.h"
#include "XComboBox.h"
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
static XPlainTextEdit* g_log = NULL;

/* ==================== 全局业务 ==================== */
static XModbusRtuSerialClient* g_rtu = NULL;
static XModbusReply*           g_pending = NULL;
static int                     g_pendingUnit = 0;
static int                     g_pendingIsWrite = 0;
static int                     g_pendingSafeStop = 0;
static XModbusDataUnit*        g_diUnit = NULL;
static XModbusDataUnit*        g_writeUnit = NULL;
static Valve                   g_valves[MAX_VALVES];
static bool                    g_running = false;
static bool                    g_disconnecting = false;
static bool                    g_connectedPrev = false;
static int                     g_req = 0;
static int                     g_ok = 0;
static int                     g_err = 0;
static int64_t                 g_startMs = 0;
static int64_t                 g_lastStatusMs = 0;
static XTimer*                 g_tick = NULL;
static int                     g_logLines = 0;
static int64_t                 g_pendingSinceMs = 0;
static int64_t                 g_lastHeartbeatMs = 0;
static int                     g_stallCount = 0;
static int                     g_exitSeconds = 0; /* 无头验证用，0=常驻 */
static FILE*                   g_logFile = NULL;     /* --log-file 同步落盘 */
static bool                    g_autoStart = false; /* --autostart：建窗后自动连接并启动 */
static const char*             g_disableList = NULL; /* --disable 10,11：不参与测试的站号 */
static int                     g_autoBaud = 0;      /* --baud 覆盖 */
static const char*             g_shotPath = NULL;   /* --shot 离屏截图后退出 */
static bool                    g_shotDone = false;

static int64_t nowMs(void)
{
    return XDateTime_currentMSecsSinceEpoch();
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

static const char* valveStateTip(const Valve* v)
{
    if (!v) return "";
    switch (v->state) {
    case VS_OPENING:    return "等待 DI0 开到位";
    case VS_CLOSING:    return "等待 DI1 关到位";
    case VS_OPEN_REST:
    case VS_CLOSE_REST: return "停留结束后自动反向";
    case VS_FAULT:      return "已强制输出 0/1 切电源；按“启动”清除后继续";
    case VS_COMM_FAULT: return "检查 485 接线/适配器后按“启动”";
    case VS_DISABLED:   return "未勾选，不参与测试；已请求切电源";
    default:            return "";
    }
}

static void valveUIUpdate(int idx)
{
    Valve* v = &g_valves[idx];
    char buf[512];
    int64_t now = nowMs();
    if (!g_stateLabel[idx]) return;

    /* 大状态字带倒计时/已等时长：60s 停留期里用户能一眼看出“不是卡死”。 */
    if (v->state == VS_OPEN_REST || v->state == VS_CLOSE_REST) {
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
}

static void uiUpdate(void)
{
    char buf[512];
    int i;
    bool connected = g_rtu && XModbusDevice_state((XModbusDevice*)g_rtu) ==
                                  XModbusDevice_ConnectedState;
    if (g_linkLabel) {
        const char* link = "未连接";
        if (g_rtu) {
            switch (XModbusDevice_state((XModbusDevice*)g_rtu)) {
            case XModbusDevice_ConnectedState:    link = "已连接"; break;
            case XModbusDevice_ConnectingState:   link = "连接/重连中"; break;
            case XModbusDevice_UnconnectedState:  link = "未连接"; break;
            default: link = "未知"; break;
            }
        }
        snprintf(buf, sizeof(buf), "链路：%s    串口：%s", link,
                 g_portEdit ? XLineEdit_text(g_portEdit) : "-");
        XLabel_setText_2(g_linkLabel, buf);
    }
    if (g_statLabel) {
        XMemoryStatistics ms = XMemory_statistics_2(XMEMORY_TYPE_MULTIPOOL);
        snprintf(buf, sizeof(buf),
                 "请求 %d | 成功 %d | 错误 %d | 池 %zu/%zu",
                 g_req, g_ok, g_err, ms.poolUsedBytes, ms.poolTotalBytes);
        XLabel_setText_2(g_statLabel, buf);
    }
    for (i = 0; i < MAX_VALVES; ++i)
        valveUIUpdate(i);
    if (g_startBtn) XWidget_setEnabled((XWidget*)g_startBtn, !g_running);
    if (g_stopBtn)  XWidget_setEnabled((XWidget*)g_stopBtn, g_running);
    /* 运行中锁死节拍/超时输入：窗口可见时滚轮或点箭头会改值，导致
     * “60s 间隔跑成长休息”（2026-12-01 1h GPU 实跑抓到 300s 间隔）。
     * 要改先按“停止”。 */
    if (g_intervalSpin)
        XWidget_setEnabled((XWidget*)g_intervalSpin, !g_running);
    if (g_feedbackSpin)
        XWidget_setEnabled((XWidget*)g_feedbackSpin, !g_running);
    if (g_connectBtn) {
        XPushButton_setText_2(g_connectBtn, connected ? "断开" : "连接");
    }
    for (i = 0; i < MAX_VALVES; ++i) {
        bool manualOk = !g_running && connected && g_valves[i].enabled;
        if (g_openBtn[i])  XWidget_setEnabled((XWidget*)g_openBtn[i], manualOk);
        if (g_closeBtn[i]) XWidget_setEnabled((XWidget*)g_closeBtn[i], manualOk);
        if (g_enableCheck[i])
            XWidget_setEnabled((XWidget*)g_enableCheck[i], !g_running);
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
        g_valves[i].state = g_valves[i].enabled ? VS_IDLE : VS_DISABLED;
    }
}

/** @brief 处理一条已收口的 Reply（成功/失败）。 */
static void processReply(XModbusReply* reply, int isWrite, int unit, int safeStop)
{
    Valve* v = NULL;
    int i;
    XModbusDevice_Error err;
    for (i = 0; i < MAX_VALVES; ++i) {
        if (g_valves[i].unit == unit) { v = &g_valves[i]; break; }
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
            if (v->consecutiveCommErr >= 3) {
                v->state = VS_COMM_FAULT;
                v->safeStopPending = 1;
                v->safeStopMax = 10;
                v->safeStopAttempts = 0;
                v->nextSafeStopMs = 0;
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
                v->coils[0] = SAFE_STOP_OUT0;
                v->coils[1] = SAFE_STOP_OUT1;
                v->safeStopPending = 0;
                v->safeStopAttempts = 0;
                v->safeStopFailed = 0;
                XModbusClient_setTimeout((XModbusClient*)g_rtu, RTU_TIMEOUT_MS);
                XModbusClient_setNumberOfRetries((XModbusClient*)g_rtu, RTU_RETRIES);
                logf("站 %d 已强制输出 %d/%d 切断电机电源", v->unit,
                     SAFE_STOP_OUT0, SAFE_STOP_OUT1);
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
    /* 正常请求恢复缺省超时/重试（防安全输出留下的短参数串到业务请求）。 */
    XModbusClient_setTimeout((XModbusClient*)g_rtu, RTU_TIMEOUT_MS);
    XModbusClient_setNumberOfRetries((XModbusClient*)g_rtu, RTU_RETRIES);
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
    if (v->safeStopPending == 0)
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
        if (v->state == VS_OPENING || v->state == VS_CLOSING) {
            /* 断链期间不把反馈窗口耗光：恢复后重新计时。 */
            v->actionStartMs = now;
            v->nextPollMs = now;
        }
    }
}

static void tick(void* userData, XTimerData* timer)
{
    int64_t now = nowMs();
    int64_t intervalMs;
    int64_t feedbackMs;
    int i;
    bool connected;
    (void)userData;
    (void)timer;

    connected = g_rtu && XModbusDevice_state((XModbusDevice*)g_rtu) ==
                              XModbusDevice_ConnectedState;
    if (connected && !g_connectedPrev) onLinkUp();
    g_connectedPrev = connected;

    if (g_shotPath && !g_shotDone && now - g_startMs >= 900) {
        XImage* img = XWidget_paintImage(g_win);
        g_shotDone = true;
        if (img && XImage_save_2(img, g_shotPath, "PNG", 95))
            fprintf(stderr, "ValveCycleGui: 截图已保存 %s\n", g_shotPath);
        else
            fprintf(stderr, "ValveCycleGui: 截图失败 %s\n", g_shotPath);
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
            if (!v->enabled) continue;
            if (v->state != VS_OPENING && v->state != VS_CLOSING)
                continue;
            if (now - v->actionStartMs > feedbackMs) {
                v->fbTimeoutCount++;
                v->state = VS_FAULT;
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
                v->nextPollMs = now + POLL_INTERVAL_MS;
                if (sendRequest(false, v->unit, 0)) acted = true;
            }
        }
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
    if (g_rtu) rtuDisconnect();
    else rtuConnect();
    uiUpdate();
}

static void onStartClicked(XObject* sender, XVarList* args)
{
    int i;
    int enabledCount = 0;
    (void)sender; (void)args;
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
    (void)sender; (void)args;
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
    XLabel* lbl = makeLabel(g_win, text, 0, false);
    if (lbl) XBoxLayout_addWidget(row, (XWidget*)lbl);
}

static void buildValveCard(XWidget* parent, XVBoxLayout* root, int idx)
{
    XHBoxLayout* row;
    XLabel* title;
    char buf[128];
    Valve* v = &g_valves[idx];

    snprintf(buf, sizeof(buf), "电动球阀 %d（站号 %d）", idx + 1, v->unit);
    row = rowNew();
    g_enableCheck[idx] = XCheckBox_create(parent, 0);
    if (g_enableCheck[idx]) {
        XAbstractButton_setText_2((XAbstractButton*)g_enableCheck[idx],
                                  "参与测试");
        XAbstractButton_setChecked((XAbstractButton*)g_enableCheck[idx], true);
        XWidget_show((XWidget*)g_enableCheck[idx]);
        XBoxLayout_addWidget(row, (XWidget*)g_enableCheck[idx]);
    }
    title = makeLabel(parent, buf, 18, true);
    if (title) XBoxLayout_addWidget(row, (XWidget*)title);
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(root, (XLayout*)row);

    g_stateLabel[idx] = makeLabel(parent, "待机", 26, true);
    if (g_stateLabel[idx]) XBoxLayout_addWidget(root, (XWidget*)g_stateLabel[idx]);

    g_ioLabel[idx] = makeLabel(parent, "DO: 开=0 关=0    DI: 开到位=0 关到位=0",
                               14, false);
    if (g_ioLabel[idx]) XBoxLayout_addWidget(root, (XWidget*)g_ioLabel[idx]);

    g_countLabel[idx] = makeLabel(parent,
        "开 0 次 | 关 0 次 | 动作超时 0 | 通信错 0 | 最近反馈 --", 14, false);
    if (g_countLabel[idx]) XBoxLayout_addWidget(root, (XWidget*)g_countLabel[idx]);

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
}

static void buildUI(void)
{
    XVBoxLayout* root;
    XHBoxLayout* row;
    XHBoxLayout* cards;
    XVBoxLayout* card0;
    XVBoxLayout* card1;
    XLabel* lbl;
    int i;

    g_win = XWidget_create(NULL, 0);
    if (!g_win) return;
    XWidget_setWindowTitle_2(g_win, "电动球阀循环稳定性测试");
    XWidget_setGeometry(g_win, 80, 60, 1180, 780);

    root = XVBoxLayout_create(g_win);
    if (!root) return;
    /* CSD 标题栏浮在内容区顶部：上边距必须让出条高，否则首行标题会被
     * 标题栏盖住上半截（1180x780 实测）。 */
    XLayout_setContentsMargins((XLayout*)root, 14,
                               XTitleBar_defaultHeight() + 10, 14, 12);
    XLayout_setSpacing((XLayout*)root, 10);

    g_title = makeLabel(g_win, "两路电动球阀 Modbus-RTU 循环测试", 24, true);
    if (g_title) XBoxLayout_addWidget(root, (XWidget*)g_title);

    /* 配置行 1：串口/波特率/站号 */
    row = rowNew();
    rowAddLabel(row, "串口");
    g_portEdit = XLineEdit_create(g_win, 0);
    if (g_portEdit) {
        XLineEdit_setText(g_portEdit, "COM17");
        XWidget_setFixedWidth((XWidget*)g_portEdit, 110);
        XWidget_setFixedHeight((XWidget*)g_portEdit, 30);
        XBoxLayout_addWidget(row, (XWidget*)g_portEdit);
    }
    rowAddLabel(row, "波特率");
    g_baudCombo = XComboBox_create(g_win, 0);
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
        g_unitSpin[i] = makeSpin(g_win, 1, 247, i == 0 ? 10 : 11, 70);
        if (g_unitSpin[i]) XBoxLayout_addWidget(row, (XWidget*)g_unitSpin[i]);
    }
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(root, (XLayout*)row);

    /* 配置行 2：间隔/超时/按钮 */
    row = rowNew();
    rowAddLabel(row, "动作间隔(秒)");
    g_intervalSpin = makeSpin(g_win, 5, 3600, 60, 90);
    if (g_intervalSpin) XBoxLayout_addWidget(row, (XWidget*)g_intervalSpin);
    rowAddLabel(row, "动作超时(秒)");
    g_feedbackSpin = makeSpin(g_win, 1, 120, 15, 90);
    if (g_feedbackSpin) XBoxLayout_addWidget(row, (XWidget*)g_feedbackSpin);

    g_connectBtn = makeButton(g_win, "连接", 90);
    g_startBtn = makeButton(g_win, "启动", 90);
    g_stopBtn = makeButton(g_win, "停止", 90);
    g_resetBtn = makeButton(g_win, "清零计数", 100);
    if (g_connectBtn) XBoxLayout_addWidget(row, (XWidget*)g_connectBtn);
    if (g_startBtn) XBoxLayout_addWidget(row, (XWidget*)g_startBtn);
    if (g_stopBtn) XBoxLayout_addWidget(row, (XWidget*)g_stopBtn);
    if (g_resetBtn) XBoxLayout_addWidget(row, (XWidget*)g_resetBtn);
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(root, (XLayout*)row);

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
    g_linkLabel = makeLabel(g_win, "链路：未连接", 14, false);
    g_statLabel = makeLabel(g_win, "请求 0 | 成功 0 | 错误 0", 14, false);
    if (g_linkLabel) XBoxLayout_addWidget(row, (XWidget*)g_linkLabel);
    XBoxLayout_addSpacing(row, 30);
    if (g_statLabel) XBoxLayout_addWidget(row, (XWidget*)g_statLabel);
    XBoxLayout_addStretch(row, 1);
    XBoxLayout_addLayout(root, (XLayout*)row);

    /* 两张阀卡并排 */
    cards = rowNew();
    card0 = XVBoxLayout_create(NULL);
    card1 = XVBoxLayout_create(NULL);
    if (card0) {
        XLayout_setSpacing((XLayout*)card0, 6);
        buildValveCard(g_win, card0, 0);
        XBoxLayout_addLayout(cards, (XLayout*)card0);
    }
    if (card1) {
        XLayout_setSpacing((XLayout*)card1, 6);
        buildValveCard(g_win, card1, 1);
        XBoxLayout_addLayout(cards, (XLayout*)card1);
    }
    XBoxLayout_addLayout(root, (XLayout*)cards);

    lbl = makeLabel(g_win, "运行日志", 16, true);
    if (lbl) XBoxLayout_addWidget(root, (XWidget*)lbl);
    g_log = XPlainTextEdit_create(g_win, 0);
    if (g_log) {
        XPlainTextEdit_setReadOnly(g_log, true);
        XWidget_setMinimumHeight((XWidget*)g_log, 190);
        setFontPx((XWidget*)g_log, 13, false);
        XBoxLayout_addWidget(root, (XWidget*)g_log);
        XBoxLayout_setStretchFactor(root, (XWidget*)g_log, 1);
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
    XWidget_updateGeometry(g_win);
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
            g_autoBaud = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--units") == 0 && i + 1 < argc) {
            i++;
        } else if (strcmp(argv[i], "--shot") == 0 && i + 1 < argc) {
            g_shotPath = argv[++i];
        } else if (strcmp(argv[i], "--autostart") == 0) {
            g_autoStart = true;
        } else if (strcmp(argv[i], "--disable") == 0 && i + 1 < argc) {
            g_disableList = argv[++i];
        } else if (strcmp(argv[i], "--log-file") == 0 && i + 1 < argc) {
            const char* path = argv[++i];
            g_logFile = fopen(path, "w");
        }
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

    memset(g_valves, 0, sizeof(g_valves));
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
    g_tick = XTimer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (g_tick) {
        XTimer_setInterval(g_tick, TICK_MS);
        XTimer_setTimerCallback(g_tick, tick);
        XTimer_setUserData(g_tick, NULL);
        XTimer_start_base(g_tick);
    }
    uiUpdate();
    XWidget_showNormal(g_win);
    if (g_autoStart) {
        logf("--autostart：自动连接并启动");
        onStartClicked(NULL, NULL);
    }
    if (g_exitSeconds > 0)
        logf("无头模式：%d 秒后自动退出", g_exitSeconds);
    ret = XGuiApplication_exec();

    if (g_tick) {
        XTimer_stop_base(g_tick);
        XObject_deleteLater((XObject*)g_tick);
        g_tick = NULL;
    }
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
