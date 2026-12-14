/**
 * @file       XDeviceCan_slcan.c
 * @brief      SLCan/LAWICEL 串口-CAN 后端实现（跨平台；框架 XDeviceSerialPort 门面）。
 * @details    协议与能力口径见 XDeviceCan_slcan.h。本文件要点：
 *               - **串口全部走框架**：XDevice_open(XDeviceType_Serial)（即
 *                 XDeviceSerialPort_open），读写 XDevice_read/write——不碰
 *                 任何平台串口 API（铁律：框架有的绝不手搓）。
 *               - **收帧模型**：串口是字节流，按 '\r'（兼容 '\n'）切行；
 *                 事件循环泵（XAbstractEventDispatcher poll 回调）持续把
 *                 字节排干、行解析入队；receive 只消费软件队列，裸环境
 *                 （无 dispatcher）由 receive 自身在等待循环里排干。
 *               - **命令应答**：SLCan 成功=空行、失败=响铃行；V/F 等信息
 *                 应答按行捕获。命令交换期间到达的 t/T/r/R 帧行照常入队，
 *                 一次不丢（读串口全程持队列锁）。
 *               - **fail-closed**：Loopback/受限模式明确拒（协议没有）；
 *                 位速率不在 S 码表且无显式 BTR 时明确拒——绝不猜一个
 *                 "接近"的波特率（错误波特率会打崩对端模块进 BUS-OFF，
 *                 2026-12-05 实锅口径）。
 */
#include "XDeviceCan_slcan.h"

#if XDEVICE_ON && XDEVICE_CAN_ON

#include "XDeviceCanBackend.h"
#include "XDeviceSerialPort.h"
#include "XIODevice.h"
#include "XMemory.h"
#include "XMutex.h"
#include "XSemaphore.h"
#include "XAbstractEventDispatcher.h"
#include "XDateTime.h"
#include "XThread.h"
#include "XString.h"
#include <string.h>
#include <stdlib.h>

/* ==========================================================================
 * 内部结构
 * ========================================================================== */
#define SLCAN_LINE_CAP       96u   /* 单行上限（T + 8hex + 1 + 64*2 = 138 > 96 只会是损坏行，直接丢弃） */
#define SLCAN_TXLINE_CAP     160u  /* FD 64 字节也不该走这里；上限取宽防越界写 */
#define SLCAN_PORT_CAP       56u
#define SLCAN_RING_DEF       64u   /* 接收队列缺省深度（0 时取缺省） */
#define SLCAN_SYNC_MS        300   /* 命令应答等待窗 */

typedef struct XCanSlcan {
    XCanConfig m_config;         /* 配置副本（m_channel.m_name 已置 NULL） */
    XCanError m_error;
    int32_t m_nativeError;
    bool m_serialOpen;           /* 串口已打开（fd 有效） */
    bool m_started;              /* 总线已 O/L 打开（参与收发） */
    XFd m_fd;
    char m_port[SLCAN_PORT_CAP]; /* COM5 / /dev/ttyUSB0 */
    int32_t m_serialBaud;        /* 串口波特率（非 CAN 波特率），缺省 115200 */
    char m_btr[8];               /* 非空 = 显式 s 命令 BTR（4 位 hex） */
    char m_line[SLCAN_LINE_CAP]; /* 行装配缓冲（pump/receive 侧，guard 保护） */
    uint32_t m_lineLen;
    XCanFrame* m_ring;           /* 接收帧环形队列 */
    uint32_t m_ringCap;
    uint32_t m_ringHead;
    uint32_t m_ringCount;
    XMutex* m_guard;             /* 队列/行缓冲锁（读串口全程持锁，防两个读者撕行） */
    XSemaphore* m_signal;        /* 每帧 release(1)；receive 空队列等数据 */
    XHandle m_pumpHandle;        /* dispatcher poll 回调句柄；NULL=裸环境 */
} XCanSlcan;

/* 行分类结果 */
#define SLCAN_RESP_EMPTY  0   /* 空行 = 命令成功 */
#define SLCAN_RESP_BELL   1   /* 响铃 = 命令失败 */
#define SLCAN_RESP_FRAME  2   /* 帧行（已入队） */
#define SLCAN_RESP_INFO   3   /* 其它信息行（V/F/版本…） */

/* 前向声明（deleteContext 复用 close；recoverBus 复用 start） */
static bool slcan_open(void* ctx);
static void slcan_close(void* ctx);
static bool slcan_start(void* ctx);
static void slcan_stop(void* ctx);

/* ==========================================================================
 * 小工具
 * ========================================================================== */
static void slcan_error(XCanSlcan* c, XCanError err, int32_t native)
{
    if (c) {
        c->m_error = err;
        c->m_nativeError = native;
    }
}

static uint8_t slcanHexVal(char ch)
{
    if (ch >= '0' && ch <= '9') return (uint8_t)(ch - '0');
    if (ch >= 'A' && ch <= 'F') return (uint8_t)(ch - 'A' + 10);
    if (ch >= 'a' && ch <= 'f') return (uint8_t)(ch - 'a' + 10);
    return 0xFFu;
}

static char slcanHexHi(uint8_t v) { return "0123456789ABCDEF"[(v >> 4) & 0x0Fu]; }
static char slcanHexLo(uint8_t v) { return "0123456789ABCDEF"[v & 0x0Fu]; }

static int64_t slcanNowMs(void) { return XDateTime_currentMSecsSinceEpoch(); }

/* ==========================================================================
 * 行编解码（公共导出，单元测试直驱）
 * ========================================================================== */
int XCanSlcan_baudIndex(uint32_t bitrate)
{
    /* LAWICEL S 码表：S0..S8（无 200k，别硬凑）。 */
    static const uint32_t kTable[] = {
        10000u, 20000u, 50000u, 100000u, 125000u,
        250000u, 500000u, 800000u, 1000000u
    };
    uint32_t i;
    for (i = 0u; i < sizeof(kTable) / sizeof(kTable[0]); ++i)
        if (kTable[i] == bitrate) return (int)i;
    return -1;
}

int XCanSlcan_encodeFrame(char* out, uint32_t cap, const XCanFrame* frame)
{
    uint32_t used = 0u;
    char head;
    uint8_t i;

    if (!out || cap < 24u || !frame) return -1;
    if (frame->m_type != XCanFrameType_Data && frame->m_type != XCanFrameType_Remote)
        return -1;                       /* 错误帧不编（协议没有） */
    if (frame->m_length > XCAN_CLASSIC_DATA_LENGTH)
        return -1;                       /* Classical 上限 8；FD 不走串口协议 */

    /* 类型字符：小写=标准帧，大写=扩展帧；r/R=远程帧 */
    if (frame->m_idFormat == XCanIdFormat_Extended) {
        head = (frame->m_type == XCanFrameType_Remote) ? 'R' : 'T';
        out[used++] = head;
        {
            uint32_t id = frame->m_id & 0x1FFFFFFFu;
            int shift;
            for (shift = 28; shift >= 0; shift -= 4)
                out[used++] = "0123456789ABCDEF"[(id >> shift) & 0x0Fu];
        }
    } else {
        head = (frame->m_type == XCanFrameType_Remote) ? 'r' : 't';
        out[used++] = head;
        {
            uint32_t id = frame->m_id & 0x7FFu;
            out[used++] = "0123456789ABCDEF"[(id >> 8) & 0x0Fu];
            out[used++] = "0123456789ABCDEF"[(id >> 4) & 0x0Fu];
            out[used++] = "0123456789ABCDEF"[id & 0x0Fu];
        }
    }
    out[used++] = "0123456789ABCDEF"[frame->m_length & 0x0Fu];  /* 长度 = 1 位 hex */
    if (frame->m_type == XCanFrameType_Data) {
        for (i = 0u; i < frame->m_length; ++i) {
            out[used++] = slcanHexHi(frame->m_data[i]);
            out[used++] = slcanHexLo(frame->m_data[i]);
        }
    }
    out[used++] = '\r';
    return (int)used;
}

bool XCanSlcan_parseLine(const char* line, uint32_t len, XCanFrame* out)
{
    char head;
    uint8_t idHexLen;
    uint32_t pos = 1u;
    uint32_t id = 0u;
    uint8_t dlc;
    uint8_t i;

    if (!line || !out || len < (1u + 3u + 1u)) return false;
    head = line[0];
    if (head == 't' || head == 'r') idHexLen = 3u;
    else if (head == 'T' || head == 'R') idHexLen = 8u;
    else return false;                   /* 非帧行（命令应答/信息行） */
    if (len < 1u + idHexLen + 1u) return false;

    for (i = 0; i < (uint8_t)idHexLen; ++i) {
        uint8_t v = slcanHexVal(line[pos + (uint32_t)i]);
        if (v == 0xFFu) return false;
        id = (id << 4) | (uint32_t)v;
    }
    pos += (uint32_t)idHexLen;
    dlc = slcanHexVal(line[pos]);
    if (dlc > XCAN_CLASSIC_DATA_LENGTH) return false;
    ++pos;

    XMemset(out, 0, sizeof(*out));
    out->m_id = id;
    out->m_idFormat = (head == 'T' || head == 'R') ? XCanIdFormat_Extended
                                                   : XCanIdFormat_Standard;
    out->m_type = (head == 'r' || head == 'R') ? XCanFrameType_Remote
                                               : XCanFrameType_Data;
    out->m_length = dlc;
    out->m_dlc = dlc;
    out->m_timestampUs = 0u;             /* 无时间戳口径（未启用 ts 模式） */
    if (out->m_type == XCanFrameType_Data) {
        if (len < pos + (uint32_t)dlc * 2u) return false;   /* 行截断（损坏行） */
        for (i = 0; i < dlc; ++i) {
            uint8_t hi = slcanHexVal(line[pos + (uint32_t)i * 2u]);
            uint8_t lo = slcanHexVal(line[pos + (uint32_t)i * 2u + 1u]);
            if (hi == 0xFFu || lo == 0xFFu) return false;
            out->m_data[i] = (uint8_t)((hi << 4) | lo);
        }
        /* 时间戳模式的附加 hex 字段（行尾多余部分）忽略——协议可选。 */
    }
    return true;
}

/* ==========================================================================
 * 行分类与队列
 * ========================================================================== */

/* 单行处理：帧行入队；返回分类。调用方持 guard。 */
static int slcan_classifyLineLocked(XCanSlcan* c, const char* line, uint32_t len)
{
    if (len == 0u) return SLCAN_RESP_EMPTY;
    if (line[0] == '\a') return SLCAN_RESP_BELL;
    {
        XCanFrame frame;
        if (XCanSlcan_parseLine(line, len, &frame)) {
            /* 队列满丢最旧（防内存涨，同 gs_usb 口径） */
            if (c->m_ringCount >= c->m_ringCap) {
                c->m_ringHead = (c->m_ringHead + 1u) % c->m_ringCap;
                --c->m_ringCount;
            }
            c->m_ring[(c->m_ringHead + c->m_ringCount) % c->m_ringCap] = frame;
            ++c->m_ringCount;
            return SLCAN_RESP_FRAME;
        }
    }
    return SLCAN_RESP_INFO;
}

/* 从串口读可用字节并按行装配（'\r' 兼容 '\n'）。调用方持 guard。 */
static void slcan_drainLocked(XCanSlcan* c)
{
    uint8_t buf[128];
    for (;;) {
        int64_t n = XDevice_read(c->m_fd, buf, (int64_t)sizeof(buf));
        uint32_t i;
        if (n <= 0) break;
        for (i = 0u; i < (uint32_t)n; ++i) {
            uint8_t ch = buf[i];
            if (ch == '\r' || ch == '\n') {
                int cls = slcan_classifyLineLocked(c, c->m_line, c->m_lineLen);
                (void)cls;
                c->m_lineLen = 0u;
            } else if (c->m_lineLen + 1u < SLCAN_LINE_CAP) {
                c->m_line[c->m_lineLen++] = (char)ch;
            } else {
                c->m_lineLen = 0u;       /* 超长=损坏行，丢弃 */
            }
        }
        if (n < (int64_t)sizeof(buf)) break;   /* 读干了 */
    }
}

/* 泵回调：事件循环每拍把串口排干（帧即入队 + 信号量）。 */
static bool xcanSlcanPumpCallback(void* userData)
{
    XCanSlcan* c = (XCanSlcan*)userData;
    if (!c || c->m_fd == XFD_INVALID) return true;
    XMutex_lock(c->m_guard);
    slcan_drainLocked(c);
    XMutex_unlock(c->m_guard);
    return true;
}

static void xcanSlcanStartPump(XCanSlcan* c)
{
    XAbstractEventDispatcher* dispatcher = XAbstractEventDispatcher_instance(NULL);
    if (dispatcher && c->m_pumpHandle == NULL)
        c->m_pumpHandle = XAbstractEventDispatcher_addPollCallback(
            xcanSlcanPumpCallback, c);
}

static void xcanSlcanStopPump(XCanSlcan* c)
{
    if (c->m_pumpHandle != NULL) {
        XAbstractEventDispatcher_removePollCallback(c->m_pumpHandle);
        c->m_pumpHandle = NULL;
    }
}

/* ==========================================================================
 * 命令交换（写命令行 + 等应答；期间帧行照常入队）
 * ========================================================================== */
static bool slcan_transact(XCanSlcan* c, const char* cmd, int32_t timeoutMs)
{
    char tx[SLCAN_TXLINE_CAP];
    char line[SLCAN_LINE_CAP];
    uint32_t lineLen = 0u;
    int n;
    int64_t deadline;

    if (!c || c->m_fd == XFD_INVALID) return false;
    n = (int)strlen(cmd);
    if (n < 0 || (uint32_t)n + 1u > sizeof(tx)) return false;
    XMemcpy(tx, cmd, (size_t)n);
    tx[n] = '\r';
    if (XDevice_write(c->m_fd, tx, (int64_t)n + 1) != (int64_t)n + 1) {
        slcan_error(c, XCanError_Io, 0);
        return false;
    }

    deadline = slcanNowMs() + (timeoutMs < 0 ? 0x7FFFFFFF : timeoutMs);
    for (;;) {
        uint8_t buf[64];
        int64_t got;
        uint32_t i;
        XMutex_lock(c->m_guard);
        got = XDevice_read(c->m_fd, buf, (int64_t)sizeof(buf));
        if (got <= 0) {
            XMutex_unlock(c->m_guard);
            if (slcanNowMs() >= deadline) return false;
            XThread_msleep(2u);
            continue;
        }
        for (i = 0u; i < (uint32_t)got; ++i) {
            uint8_t ch = buf[i];
            int cls;
            if (ch != '\r' && ch != '\n') {
                if (lineLen + 1u < sizeof(line)) line[lineLen++] = (char)ch;
                else lineLen = 0u;
                continue;
            }
            /* 一行完成：帧行入队（持锁复用分类），命令应答在此判定 */
            cls = slcan_classifyLineLocked(c, line, lineLen);
            lineLen = 0u;
            XMutex_unlock(c->m_guard);
            if (cls == SLCAN_RESP_EMPTY) return true;
            if (cls == SLCAN_RESP_BELL) {
                slcan_error(c, XCanError_InvalidArgument, 0);
                return false;
            }
            /* 帧行/信息行：继续等真正的命令应答 */
            goto continueWait;
        }
        XMutex_unlock(c->m_guard);
    continueWait:
        if (slcanNowMs() >= deadline) return false;
    }
}

/* 带应答捕获的命令交换（F/V 等信息应答命令用）：返回 true 表示拿到应答
 * （空行 -> resp=""，信息行 -> 捕获原文；响铃/超时 -> false）。 */
static bool slcan_query(XCanSlcan* c, const char* cmd,
                        char* resp, uint32_t respCap, int32_t timeoutMs)
{
    char tx[SLCAN_TXLINE_CAP];
    char line[SLCAN_LINE_CAP];
    uint32_t lineLen = 0u;
    int n;
    int64_t deadline;

    if (!c || c->m_fd == XFD_INVALID || !resp || respCap == 0u) return false;
    resp[0] = '\0';
    n = (int)strlen(cmd);
    if (n < 0 || (uint32_t)n + 1u > sizeof(tx)) return false;
    XMemcpy(tx, cmd, (size_t)n);
    tx[n] = '\r';
    if (XDevice_write(c->m_fd, tx, (int64_t)n + 1) != (int64_t)n + 1) {
        slcan_error(c, XCanError_Io, 0);
        return false;
    }
    deadline = slcanNowMs() + (timeoutMs < 0 ? 0x7FFFFFFF : timeoutMs);
    for (;;) {
        uint8_t buf[64];
        int64_t got;
        uint32_t i;
        XMutex_lock(c->m_guard);
        got = XDevice_read(c->m_fd, buf, (int64_t)sizeof(buf));
        if (got <= 0) {
            XMutex_unlock(c->m_guard);
            if (slcanNowMs() >= deadline) return false;
            XThread_msleep(2u);
            continue;
        }
        for (i = 0u; i < (uint32_t)got; ++i) {
            uint8_t ch = buf[i];
            int cls;
            if (ch != '\r' && ch != '\n') {
                if (lineLen + 1u < sizeof(line)) line[lineLen++] = (char)ch;
                else lineLen = 0u;
                continue;
            }
            cls = slcan_classifyLineLocked(c, line, lineLen);
            XMutex_unlock(c->m_guard);
            if (cls == SLCAN_RESP_BELL) {
                slcan_error(c, XCanError_InvalidArgument, 0);
                return false;
            }
            /* 空行/信息行都是有效应答；帧行（已入队）继续等 */
            if (cls != SLCAN_RESP_FRAME) {
                if (lineLen >= respCap) lineLen = respCap - 1u;
                XMemcpy(resp, line, lineLen);
                resp[lineLen] = '\0';
                return true;
            }
            lineLen = 0u;
            goto continueWait;
        }
        XMutex_unlock(c->m_guard);
    continueWait:
        if (slcanNowMs() >= deadline) return false;
    }
}

/* ==========================================================================
 * 目标名解析与生命周期
 * ========================================================================== */
static bool slcan_parseTarget(XCanSlcan* c, const char* target, int* error)
{
    char buf[SLCAN_PORT_CAP + 16u];
    const char* p = target;
    size_t len;

    if (!target || !target[0]) {
        if (error) *error = (int)XDeviceError_InvalidArgument;
        return false;
    }
    if (strncmp(p, "slcan:", 6) == 0) p += 6;
    len = strlen(p);
    if (len == 0u || len >= sizeof(buf)) {
        if (error) *error = (int)XDeviceError_InvalidArgument;
        return false;
    }
    XMemcpy(buf, p, len + 1u);

    /* '@' 切段：段1=端口名；后续段 纯数字=串口波特率、btr=HHHH=显式 BTR */
    {
        char* seg = buf;
        char* next;
        int segIndex = 0;
        for (seg = buf; seg; seg = next, ++segIndex) {
            next = strchr(seg, '@');
            if (next) *next = '\0';
            if (segIndex == 0) {
                size_t plen = strlen(seg);
                if (plen == 0u || plen >= sizeof(c->m_port)) {
                    if (error) *error = (int)XDeviceError_InvalidArgument;
                    return false;
                }
                XMemcpy(c->m_port, seg, plen + 1u);
            } else if (strncmp(seg, "btr=", 4) == 0) {
                const char* hex = seg + 4;
                if (strlen(hex) != 4u ||
                    slcanHexVal(hex[0]) == 0xFFu || slcanHexVal(hex[1]) == 0xFFu ||
                    slcanHexVal(hex[2]) == 0xFFu || slcanHexVal(hex[3]) == 0xFFu) {
                    if (error) *error = (int)XDeviceError_InvalidArgument;
                    return false;
                }
                XMemcpy(c->m_btr, hex, 5u);
            } else {
                int baud = atoi(seg);
                if (baud <= 0) {
                    if (error) *error = (int)XDeviceError_InvalidArgument;
                    return false;
                }
                c->m_serialBaud = baud;
            }
        }
    }
    return true;
}

static void* slcan_create(const XCanConfig* config, const char* target_utf8, int* error)
{
    XCanSlcan* c;
    uint32_t ringCap;

    if (!config) {
        if (error) *error = (int)XDeviceError_InvalidArgument;
        return NULL;
    }
    c = (XCanSlcan*)XCalloc_System(1u, sizeof(*c));
    if (!c) {
        if (error) *error = (int)XDeviceError_OutOfMemory;
        return NULL;
    }
    ringCap = config->m_rxQueueLength ? config->m_rxQueueLength : SLCAN_RING_DEF;
    c->m_ring = (XCanFrame*)XCalloc_System(ringCap, sizeof(XCanFrame));
    c->m_guard = XMutex_create(XLock_NonRecursive);
    c->m_signal = XSemaphore_create(0, 4096);
    if (!c->m_ring || !c->m_guard || !c->m_signal) {
        if (c->m_ring) XFree_System(c->m_ring);
        if (c->m_guard) XMutex_delete(c->m_guard);
        if (c->m_signal) XSemaphore_delete(c->m_signal);
        XFree_System(c);
        if (error) *error = (int)XDeviceError_OutOfMemory;
        return NULL;
    }
    c->m_config = *config;
    c->m_config.m_channel.m_name = NULL;
    c->m_error = XCanError_None;
    c->m_fd = XFD_INVALID;
    c->m_serialBaud = 115200;            /* SLCan 适配器缺省串口波特率 */
    c->m_ringCap = ringCap;

    if (!slcan_parseTarget(c, target_utf8, error)) {
        XFree_System(c->m_ring);
        XMutex_delete(c->m_guard);
        XSemaphore_delete(c->m_signal);
        XFree_System(c);
        return NULL;                     /* error 已填 */
    }
    return c;
}

static void slcan_deleteContext(void* ctx)
{
    XCanSlcan* c = (XCanSlcan*)ctx;
    if (!c) return;
    slcan_close(ctx);                    /* 仍开着就先收摊（含停泵/关串口） */
    xcanSlcanStopPump(c);
    if (c->m_ring) XFree_System(c->m_ring);
    if (c->m_guard) XMutex_delete(c->m_guard);
    if (c->m_signal) XSemaphore_delete(c->m_signal);
    XFree_System(c);
}

static bool slcan_open(void* ctx)
{
    XCanSlcan* c = (XCanSlcan*)ctx;
    XDeviceSerialPortOpenOptions options;
    XString* target;
    int err = 0;
    int idx;
    char cmd[16];

    if (!c) return false;
    if (c->m_serialOpen) { slcan_error(c, XCanError_AlreadyOpen, 0); return false; }

    XDeviceSerialPortOpenOptions_init(&options);
    options.m_base.m_openMode = XIODevice_ReadWrite;
    target = XString_create_utf8(c->m_port);
    if (!target) { slcan_error(c, XCanError_Io, 0); return false; }
    options.m_base.m_target = target;
    options.m_baudRate = c->m_serialBaud;
    c->m_fd = XDevice_open(XDeviceType_Serial, &options.m_base, &err);
    XClassDelete((XClass*)target);
    if (c->m_fd == XFD_INVALID) {
        slcan_error(c, XCanError_Io, err);
        return false;
    }
    c->m_serialOpen = true;
    c->m_lineLen = 0u;

    /* 同步 + 版本探测：尽力而为，失败不阻塞（部分克隆固件对裸 CR/V 静默） */
    (void)slcan_transact(c, "", SLCAN_SYNC_MS);
    (void)slcan_transact(c, "V", SLCAN_SYNC_MS);

    /* 位速率：显式 BTR 优先（@btr=HHHH）；否则必须命中 S 码表——
     * 不在码表且无 BTR 就明确拒，绝不猜"接近"值（错误波特率会把
     * 对端模块打进 BUS-OFF，2026-12-05 实锅口径）。 */
    if (c->m_btr[0]) {
        XMemcpy(cmd, "s", 1u);
        XMemcpy(cmd + 1, c->m_btr, 4u);
        cmd[5] = '\0';
    } else {
        idx = XCanSlcan_baudIndex(c->m_config.m_nominalTiming.m_bitrate);
        if (idx < 0) {
            slcan_error(c, XCanError_InvalidArgument, 0);
            XDevice_close(c->m_fd);
            c->m_fd = XFD_INVALID;
            c->m_serialOpen = false;
            return false;
        }
        cmd[0] = 'S';
        cmd[1] = (char)('0' + idx);
        cmd[2] = '\0';
    }
    if (!slcan_transact(c, cmd, SLCAN_SYNC_MS)) {
        XCanError e = c->m_error != XCanError_None ? c->m_error : XCanError_Io;
        XDevice_close(c->m_fd);
        c->m_fd = XFD_INVALID;
        c->m_serialOpen = false;
        slcan_error(c, e, 0);
        return false;
    }
    return true;
}

static void slcan_close(void* ctx)
{
    XCanSlcan* c = (XCanSlcan*)ctx;
    if (!c) return;
    slcan_stop(ctx);                     /* 总线开着先关（幂等安全） */
    if (c->m_fd != XFD_INVALID) {
        XDevice_close(c->m_fd);
        c->m_fd = XFD_INVALID;
    }
    c->m_serialOpen = false;
}

static bool slcan_start(void* ctx)
{
    XCanSlcan* c = (XCanSlcan*)ctx;
    const char* cmd;

    if (!c) return false;
    if (!c->m_serialOpen) { slcan_error(c, XCanError_NotOpen, 0); return false; }
    if (c->m_started) return true;       /* 幂等（同 gs_usb 包装口径） */
    switch (c->m_config.m_mode) {
    case XCanMode_Normal:    cmd = "O"; break;
    case XCanMode_ListenOnly: cmd = "L"; break;
    default:                                 /* Loopback/Restricted 协议没有 */
        slcan_error(c, XCanError_Unsupported, 0);
        return false;
    }
    if (!slcan_transact(c, cmd, SLCAN_SYNC_MS)) {
        if (c->m_error == XCanError_None) slcan_error(c, XCanError_Io, 0);
        return false;
    }
    c->m_started = true;
    slcan_error(c, XCanError_None, 0);
    xcanSlcanStartPump(c);
    return true;
}

static void slcan_stop(void* ctx)
{
    XCanSlcan* c = (XCanSlcan*)ctx;
    if (!c || !c->m_started) return;
    (void)slcan_transact(c, "C", SLCAN_SYNC_MS);   /* 已关/线断都算停 */
    c->m_started = false;
    xcanSlcanStopPump(c);
}

static XCanIoResult slcan_send(void* ctx, const XCanFrame* frame, int32_t timeoutMs)
{
    XCanSlcan* c = (XCanSlcan*)ctx;
    char tx[SLCAN_TXLINE_CAP];
    int n;
    (void)timeoutMs;                     /* 写串口即刻完成；z 应答在收帧侧解包丢弃 */

    if (!c || !frame) { slcan_error(c, XCanError_InvalidArgument, 0); return XCanIoResult_Error; }
    if (!c->m_serialOpen) { slcan_error(c, XCanError_NotOpen, 0); return XCanIoResult_Error; }
    if (!c->m_started) { slcan_error(c, XCanError_NotStarted, 0); return XCanIoResult_Error; }
    n = XCanSlcan_encodeFrame(tx, sizeof(tx), frame);
    if (n <= 0) { slcan_error(c, XCanError_InvalidArgument, 0); return XCanIoResult_Error; }
    if (XDevice_write(c->m_fd, tx, (int64_t)n) != (int64_t)n) {
        slcan_error(c, XCanError_Io, 0);
        return XCanIoResult_Error;
    }
    slcan_error(c, XCanError_None, 0);
    return XCanIoResult_Success;
}

static XCanIoResult slcan_receive(void* ctx, XCanFrame* frame, int32_t timeoutMs)
{
    XCanSlcan* c = (XCanSlcan*)ctx;
    int64_t deadline;
    bool infinite;

    if (!c || !frame) return XCanIoResult_Error;
    if (!c->m_serialOpen) { slcan_error(c, XCanError_NotOpen, 0); return XCanIoResult_Error; }
    infinite = timeoutMs < 0;
    deadline = infinite ? 0 : slcanNowMs() + timeoutMs;

    for (;;) {
        bool got = false;
        XMutex_lock(c->m_guard);
        if (c->m_ringCount > 0u) {
            *frame = c->m_ring[c->m_ringHead];
            c->m_ringHead = (c->m_ringHead + 1u) % c->m_ringCap;
            --c->m_ringCount;
            got = true;
        } else if (c->m_pumpHandle == NULL) {
            slcan_drainLocked(c);        /* 裸环境：receive 自己排干 */
            if (c->m_ringCount > 0u) {
                *frame = c->m_ring[c->m_ringHead];
                c->m_ringHead = (c->m_ringHead + 1u) % c->m_ringCap;
                --c->m_ringCount;
                got = true;
            }
        }
        XMutex_unlock(c->m_guard);
        if (got) {
            slcan_error(c, XCanError_None, 0);
            return XCanIoResult_Success;
        }
        if (!infinite && slcanNowMs() >= deadline)
            return timeoutMs == 0 ? XCanIoResult_WouldBlock : XCanIoResult_Timeout;
        XThread_msleep(2u);              /* 泵在跑时让出 CPU；裸环境 2ms 轮询 */
    }
}

static bool slcan_getStatus(void* ctx, XCanStatus* status)
{
    XCanSlcan* c = (XCanSlcan*)ctx;
    char resp[24];
    uint32_t flags = 0u;
    uint32_t i;

    if (!c || !status) return false;
    if (!c->m_serialOpen) return false;
    XMemset(status, 0, sizeof(*status));
    status->m_receiveErrorCount = UINT32_MAX;   /* 协议无 TEC/REC */
    status->m_transmitErrorCount = UINT32_MAX;
    status->m_txPending = UINT32_MAX;
    XMutex_lock(c->m_guard);
    status->m_rxPending = c->m_ringCount;
    XMutex_unlock(c->m_guard);

    /* F 状态字（LAWICEL）：bit0 RX队列满 / bit1 TX队列满 / bit2 错误被动(ERP)
     * / bit3 数据溢出 / bit5 总线错误 / bit6 Bus Off。 */
    if (!slcan_query(c, "F", resp, sizeof(resp), SLCAN_SYNC_MS)) return false;
    if (resp[0] == 'F' && resp[1]) {
        for (i = 1u; resp[i] && i < 10u; ++i) {
            uint8_t v = slcanHexVal(resp[i]);
            if (v == 0xFFu) break;
            flags = (flags << 4) | (uint32_t)v;
        }
    }
    if (!c->m_started) {
        status->m_state = XCanBusState_Stopped;
    } else if (flags & 0x40u) {
        status->m_state = XCanBusState_BusOff;
    } else if (flags & 0x04u) {
        status->m_state = XCanBusState_ErrorPassive;
    } else if (flags & (0x20u | 0x08u | 0x03u)) {
        status->m_state = XCanBusState_ErrorWarning;   /* 总线错/溢出/队列满 */
    } else {
        status->m_state = XCanBusState_ErrorActive;
    }
    status->m_nativeFlags = flags;
    return true;
}

static XCanFeatures slcan_features(void* ctx)
{
    (void)ctx;
    /* 诚实口径：无 Loopback、无采样点配置（S 码表固定）、无硬件过滤器。 */
    return XCanFeature_ClassicalCan | XCanFeature_BitrateConfiguration |
           XCanFeature_ListenOnly | XCanFeature_BusStatus |
           XCanFeature_BusRecovery | XCanFeature_ProcessEvents;
}

static bool slcan_recoverBus(void* ctx)
{
    XCanSlcan* c = (XCanSlcan*)ctx;
    char cmd[16];

    if (!c || !c->m_serialOpen) return false;
    /* 全套重来：关总线 -> 重置位速率 -> 重新 O/L（C 序列让控制器退出 Bus Off） */
    (void)slcan_transact(c, "C", SLCAN_SYNC_MS);
    c->m_started = false;
    if (c->m_btr[0]) {
        XMemcpy(cmd, "s", 1u);
        XMemcpy(cmd + 1, c->m_btr, 4u);
        cmd[5] = '\0';
    } else {
        int idx = XCanSlcan_baudIndex(c->m_config.m_nominalTiming.m_bitrate);
        if (idx < 0) { slcan_error(c, XCanError_InvalidArgument, 0); return false; }
        cmd[0] = 'S';
        cmd[1] = (char)('0' + idx);
        cmd[2] = '\0';
    }
    if (!slcan_transact(c, cmd, SLCAN_SYNC_MS)) return false;
    return slcan_start(c);
}

static bool slcan_addFilter(void* ctx, const XCanFilter* filter, uint32_t* filterId)
{
    (void)ctx; (void)filter; (void)filterId;
    if (ctx) slcan_error((XCanSlcan*)ctx, XCanError_Unsupported, 0);
    return false;                        /* 协议无过滤器；不假成功 */
}

static bool slcan_removeFilter(void* ctx, uint32_t filterId)
{
    (void)ctx; (void)filterId;
    if (ctx) slcan_error((XCanSlcan*)ctx, XCanError_Unsupported, 0);
    return false;
}

static void slcan_clearFilters(void* ctx)
{
    if (ctx) slcan_error((XCanSlcan*)ctx, XCanError_None, 0);
}

static bool slcan_clearTxQueue(void* ctx)
{
    /* 串口写即刻下沉，无软件发送队列 */
    return ctx != NULL;
}

static bool slcan_clearRxQueue(void* ctx)
{
    XCanSlcan* c = (XCanSlcan*)ctx;
    if (!c) return false;
    XMutex_lock(c->m_guard);
    c->m_ringHead = 0u;
    c->m_ringCount = 0u;
    c->m_lineLen = 0u;
    XMutex_unlock(c->m_guard);
    while (XSemaphore_tryAcquire(c->m_signal, 1)) {
        /* 排干残余计数 */
    }
    return true;
}

/* ==========================================================================
 * 操作集（成员顺序与 XDeviceCanBackendOps 逐位对应）
 * ========================================================================== */
static const XDeviceCanBackendOps kSlcanOps = {
    slcan_open,                          /* open */
    slcan_close,                         /* close */
    slcan_start,                         /* start */
    slcan_stop,                          /* stop */
    slcan_send,                          /* send */
    slcan_receive,                       /* receive */
    slcan_getStatus,                     /* getStatus */
    slcan_features,                      /* features */
    slcan_recoverBus,                    /* recoverBus */
    slcan_addFilter,                     /* addFilter */
    slcan_removeFilter,                  /* removeFilter */
    slcan_clearFilters,                  /* clearFilters */
    slcan_clearTxQueue,                  /* clearTxQueue */
    slcan_clearRxQueue,                  /* clearRxQueue */
    slcan_deleteContext,                 /* deleteContext */
    slcan_create                         /* createContext */
};

const XDeviceCanBackendOps* XDeviceCan_slcanBackend(void)
{
    return &kSlcanOps;
}

bool XDeviceCan_slcanTargetMatch(const char* target_utf8)
{
    if (!target_utf8 || !target_utf8[0]) return false;
    if (strncmp(target_utf8, "slcan:", 6) == 0) return true;
    if (strncmp(target_utf8, "COM", 3) == 0) return true;       /* Windows COM 口 */
    if (strncmp(target_utf8, "/dev/tty", 8) == 0) return true;  /* posix 串口 */
    if (strncmp(target_utf8, "tty", 3) == 0) return true;       /* ttyUSB0/ttyACM0 */
    return false;
}

#endif /* XDEVICE_ON && XDEVICE_CAN_ON */
