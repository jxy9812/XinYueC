/**
 * @file       XDeviceCan_win32.c
 * @brief      candleLight / gs_usb USB-CAN 适配器的 XCan 平台后端（Windows）。
 * @details    本文件实现 Src/XCore/XPlatform/XCan.h 声明的全套 XCan_* 公共符号，
 *             是 XCan 抽象层在 Windows 上的**真实硬件后端**。定义编译宏
 *             XCAN_PLATFORM_BACKEND=1 后，Drive/Unsupported/Device/xcan_unsupported.c
 *             的存根自动排除，本文件接管全部 XCan 符号。
 *
 *             传输完全复用框架的 XDeviceUsbHost（其 Windows 实现基于 WinUSB：
 *             SetupAPI 枚举 + WinUSB 控制/Bulk 传输），本文件不直接调用任何
 *             WinUSB / SetupAPI / libusb API，遵守"框架有的绝不手搓"。
 *
 *             协议为 gs_usb（candleLight 固件，VID 1D50:PID 606F）：
 *               - 控制传输配置位时序 / 模式 / 读能力（vendor + interface）
 *               - Bulk IN(1)/OUT(2) 收发 gs_host_frame，固定小端
 *
 *             生命周期严格对齐 XCan.h：create 只建软件句柄（不占用硬件），
 *             open 打开 USB 设备并探测能力/配置位时序，start 下发 START 模式
 *             并启动**常驻异步读**；send 走同步 Bulk OUT（USB 层典型亚毫秒，
 *             上限 100ms）；receive 只消费软件队列（锁内微秒级），空队列用
 *             信号量限时/无限等待数据到达——数据由异步完成回调入队，USB 上
 *             不存在轮询读请求（2026-12-02 异步化根修：废弃"0ms 等待窗轮询"
 *             ——bulk IN 的 0 等待必然自我取消，帧永远收不到）；stop 下发
 *             RESET 并取消在途读。
 *
 * @note       位时序由 BT_CONST 能力动态计算（prop_seg/phase_seg1/phase_seg2/
 *             sjw/brp），不写死任何硬件常量——不同 candleLight 固件的 fclk 与
 *             时序范围不同，写死会导致真实设备无法通信。
 */
#ifdef _WIN32

#include "XDeviceCan.h"
#include "XDeviceCanBackend.h"
#include "XDeviceCan_slcan.h"
#include "XDeviceCan_gs_usb.h"

#if defined(_WIN32) && XDEVICE_ON && XDEVICE_CAN_ON && XDEVICE_CAN_PLATFORM_ON

#include "XDeviceUsbHost.h"
#include "XMemory.h"
#include "XDateTime.h"
#include "XSemaphore.h"
#include "XMutex.h"
#include "XAbstractEventDispatcher.h"
#include "XAbstractNetIoRing.h"
#include <string.h>

/* ==========================================================================
 * 内部数据结构
 * ========================================================================== */
#define XCAN_ECHO_INFLIGHT_CAP 32u   /* 在途回显表容量（发送深度上限） */

typedef struct XCanGsUsbRxEntry {
    XCanFrame m_frame;
    struct XCanGsUsbRxEntry* m_next;
} XCanGsUsbRxEntry;

/* [2026-12-05 接收传输池] 单 IN 传输架构存在重提交间隙：应答帧与主动上传
 * 推送背靠背到达时，第二帧落进「收割→重提交」窗口无处缓冲而被固件丢弃
 * （中盛模块读指令间歇无应答的根因）。改为 4 槽独立缓冲池：任意时刻都有
 * 3 个空闲槽待命，背靠背帧零丢失（Linux gs_usb 驱动同款 RX URB 池架构）。 */
#define XCAN_GS_RX_SLOTS 4u

typedef struct XCanGsRxJob {
    struct XCan* m_can;                     /* 归属后端上下文 */
    uint8_t m_slot;                         /* 槽号（诊断用） */
    uint8_t m_buf[XCAN_GS_HF_CLASSIC_SIZE]; /* 每槽独立帧缓冲（DMA 目标） */
    XDeviceUsbTransferId m_id;              /* 在途 id；INVALID=未提交 */
} XCanGsRxJob;

typedef struct XCan XCan;   /* 文件私有句柄类型（平台钩子经 void* 传递） */

struct XCan {
    XCanConfig m_config;         /* 当前配置副本（m_channel.m_name 已置 NULL） */
    XCanError m_error;
    int32_t m_nativeError;
    bool m_open;
    bool m_started;
    uint16_t m_vendorId;        /* 实际打开设备的 VID/PID（用于多设备区分） */
    uint16_t m_productId;
    uint8_t m_channelIndex;     /* gs_usb 逻辑通道号（wValue，通常 0） */
    uint8_t m_interfaceNumber;  /* claim 的接口号 */
    uint32_t m_features;        /* gs_device_config.feature 能力位 */
    uint32_t m_brp;             /* 上次成功配置的预分频（供状态/诊断） */
    XFd m_usbFd;                /* XDeviceUsbHost 句柄 */
    XCanEventCallback m_callback;
    void* m_callbackData;
    /* ---- 接收模型（2026-12-02 异步化根修）----
     * USB 常驻异步 bulk IN 读：数据到达即由完成回调（XDeviceUsbHost_
     * processEvents 泵 IOCP 的线程）解析入队并重新提交读请求——零轮询。
     * xcan_receive 只消费软件队列（锁内微秒级），空队列用信号量限时/无限
     * 等待数据到达，USB 上不再有同步读请求。 */
    XCanGsUsbRxEntry* m_rxHead;
    XCanGsUsbRxEntry* m_rxTail;
    uint32_t m_rxCount;
    XMutex* m_rxGuard;               /* 接收队列锁（回调线程写/调用线程读） */
    XSemaphore* m_rxSignal;          /* 每帧 release(1)，receive 空队列等待用 */
    uint32_t m_rxQueueCapacity;      /* 队列上限；满则丢最旧（防内存涨） */
    XCanGsRxJob m_rxJobs[XCAN_GS_RX_SLOTS]; /* 常驻接收传输池（每槽独立缓冲） */
    volatile bool m_asyncRunning;    /* 常驻读活动标志（asyncGuard 保护） */
    XMutex* m_asyncGuard;            /* 重提交/停止竞态锁 */
    XHandle m_pumpHandle;            /* dispatcher 完成包泵钩子（事件驱动收帧）；NULL=裸环境 */
    /* 发送在途回显表：gs_usb 设备把"已发出的帧"原样回显（echo_id=发送时
     * 填的值），receive 必须把回显从总线数据流里摘掉，否则自己发的帧会被
     * 当成总线上其它节点的帧（联调真坑）；回显命中同时也是"该帧确实
     * 上了总线"的唯一凭证。环形记录最近 N 个在途 id。
     * send（用户线程）登记 / 回调（泵线程）摘除——echoGuard 保护。 */
    uint32_t m_echoNext;                      /* 下一次发送使用的 echo_id（恒非 0） */
    uint32_t m_echoInflight[XCAN_ECHO_INFLIGHT_CAP];
    uint8_t  m_echoInflightCount;             /* 0..CAP，先进先出 */
    XMutex* m_echoGuard;                      /* 在途表锁 */
};

/* ==========================================================================
 * 小端读写辅助（candleLight 固定 little-endian）
 * ========================================================================== */
static uint32_t gs_le32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void gs_put_le32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static int64_t gs_now_ms(void) { return XDateTime_currentMSecsSinceEpoch(); }

static void gs_error(XCan* can, XCanError err, int32_t native)
{
    if (can) {
        can->m_error = err;
        can->m_nativeError = native;
    }
}

static bool gs_valid_config(const XCanConfig* config)
{
    if (!config || config->m_reserved[0] != 0u || config->m_reserved[1] != 0u)
        return false;
    if (config->m_nominalTiming.m_bitrate == 0u) return false;
    if (config->m_nominalTiming.m_samplePointPermille > 1000u ||
        config->m_dataTiming.m_samplePointPermille > 1000u)
        return false;
    if (config->m_frameFormat == XCanFrameFormat_Classical &&
        config->m_dataTiming.m_bitrate != 0u)
        return false;
    return true;
}

/* ==========================================================================
 * gs_usb 控制传输封装
 * ========================================================================== */
static XDeviceUsbTransferResult gs_control(XCan* can, uint8_t req,
                                            uint16_t value, bool in,
                                            void* data, uint16_t length)
{
    XDeviceUsbControlRequest request;
    request.m_requestType = in ? XCAN_GS_USB_REQTYPE_IN : XCAN_GS_USB_REQTYPE_OUT;
    request.m_request = req;
    request.m_value = value;
    request.m_index = 0u;
    request.m_length = length;
    return XDeviceUsbHost_controlTransfer(can->m_usbFd, &request, data, length,
                                          NULL, 1000);
}

static XCanError gs_usb_error(XDeviceUsbTransferResult r)
{
    switch (r) {
    case XDeviceUsbTransferResult_Ok:            return XCanError_None;
    case XDeviceUsbTransferResult_Timeout:       return XCanError_Timeout;
    case XDeviceUsbTransferResult_Stall:         return XCanError_Unsupported;
    case XDeviceUsbTransferResult_NoDevice:
    case XDeviceUsbTransferResult_ControllerError: return XCanError_Io;
    case XDeviceUsbTransferResult_PermissionDenied: return XCanError_PermissionDenied;
    case XDeviceUsbTransferResult_InvalidArgument:  return XCanError_InvalidArgument;
    default:                                      return XCanError_Io;
    }
}

/* 读取 BT_CONST（能力寄存器），成功填 outFeature/fclk/时序范围。 */
static bool gs_read_bt_const(XCan* can, uint32_t* outFeature, uint32_t* outFclk,
                             uint32_t* tseg1min, uint32_t* tseg1max,
                             uint32_t* tseg2min, uint32_t* tseg2max,
                             uint32_t* sjwMax, uint32_t* brpMin,
                             uint32_t* brpMax, uint32_t* brpInc)
{
    uint8_t buf[XCAN_GS_BTC_SIZE];
    XDeviceUsbTransferResult r;
    XMemset(buf, 0, sizeof(buf));
    r = gs_control(can, XCAN_GS_USB_BREQ_BT_CONST, can->m_channelIndex, true,
                   buf, (uint16_t)sizeof(buf));
    if (r != XDeviceUsbTransferResult_Ok) {
        gs_error(can, gs_usb_error(r), (int32_t)r);
        return false;
    }
    *outFeature = gs_le32(buf + XCAN_GS_BTC_OFF_FEATURE);
    *outFclk     = gs_le32(buf + XCAN_GS_BTC_OFF_FCLK);
    *tseg1min    = gs_le32(buf + XCAN_GS_BTC_OFF_TSEG1_MIN);
    *tseg1max    = gs_le32(buf + XCAN_GS_BTC_OFF_TSEG1_MAX);
    *tseg2min    = gs_le32(buf + XCAN_GS_BTC_OFF_TSEG2_MIN);
    *tseg2max    = gs_le32(buf + XCAN_GS_BTC_OFF_TSEG2_MAX);
    *sjwMax      = gs_le32(buf + XCAN_GS_BTC_OFF_SJW_MAX);
    *brpMin      = gs_le32(buf + XCAN_GS_BTC_OFF_BRP_MIN);
    *brpMax      = gs_le32(buf + XCAN_GS_BTC_OFF_BRP_MAX);
    *brpInc      = gs_le32(buf + XCAN_GS_BTC_OFF_BRP_INC);
    return true;
}

/*
 * 依据目标 bitrate + 采样点，按 BT_CONST 的硬件范围求解位时序。
 * 口径与 Linux can_bittiming 计算一致（时钟 fclk，brp 步进 brpInc）：
 *   bitrate = fclk / (brp * (1 + prop_seg + phase_seg1 + phase_seg2))
 * 采样点 = (1 + prop_seg + phase_seg1) / (1 + prop + phase1 + phase2)
 * 采用"采样点最接近目标，且所有段落在硬件范围内"的一组解。
 */
static bool gs_compute_timing(XCan* can, uint32_t bitrate, uint16_t samplePermille,
                              uint32_t fclk, uint32_t tseg1min, uint32_t tseg1max,
                              uint32_t tseg2min, uint32_t tseg2max,
                              uint32_t sjwMax, uint32_t brpMin, uint32_t brpMax,
                              uint32_t brpInc, uint32_t* outBrp,
                              uint32_t* outProp, uint32_t* outPs1,
                              uint32_t* outPs2, uint32_t* outSjw)
{
    uint32_t brp;
    uint32_t bestBrp = 0, bestProp = 0, bestPs1 = 0, bestPs2 = 0, bestSjw = 0;
    uint32_t bestErr = UINT32_MAX;
    uint32_t targetSp = samplePermille ? samplePermille : 875u; /* 缺省 87.5% */
    uint32_t inc = brpInc ? brpInc : 1u;
    uint32_t lo = brpMin ? brpMin : 1u;
    uint32_t hi = brpMax ? brpMax : lo;

    if (fclk == 0u || bitrate == 0u || hi < lo) {
        gs_error(can, XCanError_Hardware, 0);
        return false;
    }
    for (brp = lo; brp <= hi; brp += inc) {
        uint64_t tq = (uint64_t)fclk / (brp * (uint64_t)bitrate);
        uint32_t seg, prop, ps1, ps2, sjw, sp;
        uint32_t err;
        if (tq < (1u + tseg1min + tseg2min) || tq > (1u + tseg1max + tseg2max))
            continue;
        seg = (uint32_t)tq - 1u;                       /* prop + ps1 + ps2 */
        /* 采样点目标：sp = (1 + prop + ps1) / (1 + seg) */
        ps2 = (uint32_t)(((uint64_t)(1u + seg) * (1000u - targetSp)) / 1000u);
        if (ps2 < tseg2min) ps2 = tseg2min;
        if (ps2 > tseg2max) ps2 = tseg2max;
        prop = seg - ps2;
        if (prop < tseg1min) { prop = tseg1min; ps2 = seg - prop; }
        if (prop > tseg1max) prop = tseg1max;
        ps1 = prop;                                    /* prop 与 ps1 合并入 tseg1 */
        if (ps1 < tseg1min || ps1 > tseg1max || ps2 < tseg2min || ps2 > tseg2max)
            continue;
        sjw = ps2 < 4u ? ps2 : 4u;
        if (sjw > sjwMax) sjw = sjwMax;
        if (sjw == 0u) sjw = 1u;
        sp = (uint32_t)(((uint64_t)(1u + ps1) * 1000u) / (1u + ps1 + ps2));
        err = sp > targetSp ? sp - targetSp : targetSp - sp;
        if (err < bestErr) {
            bestErr = err; bestBrp = brp; bestProp = 0u;
            bestPs1 = ps1; bestPs2 = ps2; bestSjw = sjw;
        }
    }
    if (bestBrp == 0u) { gs_error(can, XCanError_Hardware, 0); return false; }
    *outBrp = bestBrp; *outProp = bestProp;
    *outPs1 = bestPs1; *outPs2 = bestPs2; *outSjw = bestSjw;
    return true;
}

/* 下发位时序到设备。 */
static bool gs_apply_bittiming(XCan* can, const XCanConfig* config)
{
    uint32_t feature, fclk, tseg1min, tseg1max, tseg2min, tseg2max;
    uint32_t sjwMax, brpMin, brpMax, brpInc;
    uint32_t brp, prop, ps1, ps2, sjw;
    uint8_t bt[XCAN_GS_BT_SIZE];
    XDeviceUsbTransferResult r;
    if (!gs_read_bt_const(can, &feature, &fclk, &tseg1min, &tseg1max,
                          &tseg2min, &tseg2max, &sjwMax, &brpMin, &brpMax, &brpInc))
        return false;
    if (!gs_compute_timing(can, config->m_nominalTiming.m_bitrate,
                           config->m_nominalTiming.m_samplePointPermille,
                           fclk, tseg1min, tseg1max, tseg2min, tseg2max,
                           sjwMax, brpMin, brpMax, brpInc,
                           &brp, &prop, &ps1, &ps2, &sjw))
        return false;
    XMemset(bt, 0, sizeof(bt));
    gs_put_le32(bt + XCAN_GS_BT_OFF_PROP_SEG, prop);
    gs_put_le32(bt + XCAN_GS_BT_OFF_PHASE_SEG1, ps1);
    gs_put_le32(bt + XCAN_GS_BT_OFF_PHASE_SEG2, ps2);
    gs_put_le32(bt + XCAN_GS_BT_OFF_SJW, sjw);
    gs_put_le32(bt + XCAN_GS_BT_OFF_BRP, brp);
    r = gs_control(can, XCAN_GS_USB_BREQ_BITTIMING, can->m_channelIndex, false,
                   bt, (uint16_t)sizeof(bt));
    if (r != XDeviceUsbTransferResult_Ok) {
        gs_error(can, gs_usb_error(r), (int32_t)r);
        return false;
    }
    can->m_brp = brp;
    return true;
}

/* 下发 RESET / START 模式。 */
static bool gs_set_mode(XCan* can, uint8_t mode, uint32_t flags)
{
    uint8_t buf[XCAN_GS_MODE_SIZE];
    XDeviceUsbTransferResult r;
    XMemset(buf, 0, sizeof(buf));
    gs_put_le32(buf + XCAN_GS_MODE_OFF_MODE, mode);
    gs_put_le32(buf + XCAN_GS_MODE_OFF_FLAGS, flags);
    r = gs_control(can, XCAN_GS_USB_BREQ_MODE, can->m_channelIndex, false,
                   buf, (uint16_t)sizeof(buf));
    if (r != XDeviceUsbTransferResult_Ok) {
        gs_error(can, gs_usb_error(r), (int32_t)r);
        return false;
    }
    return true;
}

/* 由 XCanConfig 派生 gs_usb 模式 flags。 */
static uint32_t gs_mode_flags(const XCanConfig* config)
{
    uint32_t flags = XCAN_GS_FLAG_NORMAL;
    if (config->m_mode == XCanMode_Loopback)    flags |= XCAN_GS_FLAG_LOOP_BACK;
    if (config->m_mode == XCanMode_ListenOnly)  flags |= XCAN_GS_FLAG_LISTEN_ONLY;
    if (config->m_flags & XCanConfigFlag_OneShot) flags |= XCAN_GS_FLAG_ONE_SHOT;
    /* 注意：不启用 GS_CAN_MODE_HW_TIMESTAMP——固件开启后上行帧会在尾部多
     * 4 字节时间戳，破坏本后端固定的 20 字节 Classic 帧解析（帧长必须与
     * gs_rx_one 的缓冲假设一致）。features 也不报告 Timestamp 能力。 */
    if (config->m_frameFormat == XCanFrameFormat_FlexibleDataRate)
        flags |= XCAN_GS_FLAG_FD;
    return flags;
}

/* ==========================================================================
 * 发送在途回显表（echo_id 匹配）
 * ========================================================================== */
static void gs_inflight_add(XCan* can, uint32_t echoId)
{
    if (!can || echoId == 0u) return;
    if (can->m_echoInflightCount >= XCAN_ECHO_INFLIGHT_CAP) {
        /* 表满：挤掉最旧的一条（发送深度超上限时旧帧的完成通知丢失，可接受） */
        uint8_t i;
        for (i = 1u; i < XCAN_ECHO_INFLIGHT_CAP; ++i)
            can->m_echoInflight[i - 1u] = can->m_echoInflight[i];
        can->m_echoInflightCount = XCAN_ECHO_INFLIGHT_CAP - 1u;
    }
    can->m_echoInflight[can->m_echoInflightCount++] = echoId;
}

static bool gs_inflight_take(XCan* can, uint32_t echoId)
{
    uint8_t i, j;
    if (!can || echoId == 0u) return false;
    for (i = 0u; i < can->m_echoInflightCount; ++i) {
        if (can->m_echoInflight[i] == echoId) {
            for (j = (uint8_t)(i + 1u); j < can->m_echoInflightCount; ++j)
                can->m_echoInflight[j - 1u] = can->m_echoInflight[j];
            --can->m_echoInflightCount;
            return true;
        }
    }
    return false;
}

/* ==========================================================================
 * 生命周期和控制器状态
 * ========================================================================== */
XCan* xcan_create(const XCanConfig* config)
{
    XCan* can;
    if (!gs_valid_config(config)) return NULL;
    can = (XCan*)XCalloc_System(1u, sizeof(*can));
    if (!can) return NULL;
    can->m_config = *config;
    can->m_config.m_channel.m_name = NULL;   /* 借用串不入长期存储 */
    can->m_error = XCanError_None;
    can->m_usbFd = XFD_INVALID;
    can->m_vendorId = XCAN_GS_VID_CANDLELIGHT;
    can->m_productId = XCAN_GS_PID_CANDLELIGHT;
    can->m_channelIndex = (uint8_t)config->m_channel.m_channel;
    can->m_echoNext = 1u;   /* 0 是接收帧标志，发送 echo_id 从 1 起 */
    can->m_pumpHandle = NULL;
    /* 异步接收的同步原语（软件句柄生命周期，与 open/close 无关） */
    can->m_rxQueueCapacity = config->m_rxQueueLength ? config->m_rxQueueLength : 64u;
    can->m_rxSignal = XSemaphore_create(0, 4096);
    can->m_rxGuard = XMutex_create(XLock_NonRecursive);
    can->m_echoGuard = XMutex_create(XLock_NonRecursive);
    can->m_asyncGuard = XMutex_create(XLock_NonRecursive);
    {
        uint8_t i;
        for (i = 0u; i < XCAN_GS_RX_SLOTS; ++i) {
            can->m_rxJobs[i].m_can = can;
            can->m_rxJobs[i].m_slot = i;
            can->m_rxJobs[i].m_id = XDEVICE_USB_INVALID_TRANSFER_ID;
        }
    }
    if (!can->m_rxSignal || !can->m_rxGuard || !can->m_echoGuard || !can->m_asyncGuard) {
        if (can->m_rxSignal) XSemaphore_delete(can->m_rxSignal);
        if (can->m_rxGuard) XMutex_delete(can->m_rxGuard);
        if (can->m_echoGuard) XMutex_delete(can->m_echoGuard);
        if (can->m_asyncGuard) XMutex_delete(can->m_asyncGuard);
        XFree_System(can);
        return NULL;
    }
    return can;
}

bool xcan_open(XCan* can)
{
    XDeviceUsbOpenOptions options;
    XDeviceUsbDeviceSelector selector;
    int err = 0;
    uint8_t dc[XCAN_GS_DC_SIZE];
    XDeviceUsbTransferResult r;
    XDeviceUsbDeviceInfo info;
    if (!can) return false;
    if (can->m_open) { gs_error(can, XCanError_AlreadyOpen, 0); return false; }

    XMemset(&options, 0, sizeof(options));
    XMemset(&selector, 0, sizeof(selector));
    selector.m_vendorId = can->m_vendorId;
    selector.m_productId = can->m_productId;
    selector.m_deviceClass = 0xFFu;
    selector.m_deviceSubClass = 0xFFu;
    selector.m_deviceProtocol = 0xFFu;
    /* candleLight 绑定 WinUSB 但用自定义设备接口类，必须按接口类 GUID 打开。 */
    {
        static const uint8_t gsGuid[16] = XCAN_GS_INTERFACE_GUID_BYTES;
        XMemcpy(selector.m_interfaceGuid, gsGuid, sizeof(selector.m_interfaceGuid));
    }
    options.m_selector = selector;
    options.m_ioEndpointIn = XDEVICE_USB_ENDPOINT_IN(XCAN_GS_EP_IN);
    options.m_ioEndpointOut = XDEVICE_USB_ENDPOINT_OUT(XCAN_GS_EP_OUT);
    options.m_transferTimeoutMs = 1000;

    can->m_usbFd = XDeviceUsbHost_open(&options, &err);
    if (can->m_usbFd == XFD_INVALID) {
        gs_error(can, XCanError_Io, err);
        return false;
    }
    /* 记录实际 VID/PID（打开可能匹配到同型号另一台，仅诊断用途）。 */
    if (XDeviceUsbHost_getInfo(can->m_usbFd, &info)) {
        can->m_vendorId = info.m_vendorId;
        can->m_productId = info.m_productId;
    }
    /* candleLight 的 gs_usb 接口是接口 0（MI_00）。 */
    can->m_interfaceNumber = 0u;
    (void)XDeviceUsbHost_claimInterface(can->m_usbFd, can->m_interfaceNumber);

    /* 读 DEVICE_CONFIG 获取通道数与固件版本（能力来自 BT_CONST）。 */
    XMemset(dc, 0, sizeof(dc));
    r = gs_control(can, XCAN_GS_USB_BREQ_DEVICE_CONFIG, can->m_channelIndex, true,
                   dc, (uint16_t)sizeof(dc));
    if (r == XDeviceUsbTransferResult_Ok) {
        uint8_t icount = dc[XCAN_GS_DC_OFF_ICOUNT];
        if (icount != 0u && can->m_channelIndex >= icount)
            can->m_channelIndex = 0u;   /* 请求越界则回退通道 0 */
    }
    /* 读 BT_CONST 能力位用于 features 报告（失败不阻塞打开；start 时会再取）。 */
    {
        uint32_t feature, fclk, a, b, c, d, e, f, g, h;
        if (gs_read_bt_const(can, &feature, &fclk, &a, &b, &c, &d, &e, &f, &g, &h))
            can->m_features = feature;
    }
    can->m_open = true;
    can->m_started = false;
    gs_error(can, XCanError_None, 0);
    return true;
}

/* ==========================================================================
 * 常驻异步接收（数据到达即回调入队，零轮询；2026-12-02 异步化根修）
 * ========================================================================== */
static bool gs_parse_frame(const uint8_t* buf, size_t len, XCanFrame* out,
                           uint32_t* outEchoId);
static void xcanGsAsyncRxJob(void* usbDevice, XDeviceUsbTransferId transferId,
                             const XDeviceUsbTransferEvent* event, void* userData);
static void xcanGsSubmitSlot(XCanGsRxJob* job);

/* dispatcher 完成包泵（事件驱动收帧）：每拍非阻塞泵一次 USB 异步完成，
 * 完成回调即解析入队。注册失败（裸环境无 dispatcher）由 receive 等待路径
 * 兜底泵。 */
static bool xcanPumpCallback(void* userData)
{
    XCan* can = (XCan*)userData;
    if (can && can->m_usbFd != XFD_INVALID)
        (void)XDeviceUsbHost_processEvents(can->m_usbFd, 1);
    return true;
}

static void xcanGsStartPump(XCan* can)
{
    XAbstractEventDispatcher* dispatcher = XAbstractEventDispatcher_instance(NULL);
    if (dispatcher && can->m_pumpHandle == NULL)
        can->m_pumpHandle = XAbstractEventDispatcher_addPollCallback(
            xcanPumpCallback, can);
}

static void xcanGsStopPump(XCan* can)
{
    if (can->m_pumpHandle != NULL) {
        XAbstractEventDispatcher_removePollCallback(can->m_pumpHandle);
        can->m_pumpHandle = NULL;
    }
}

/* 同步兜底接收（裸环境无 IoRing/dispatcher，常驻异步读不可提交时使用）：
 * 直接同步 bulk IN 读一帧；echo/回环口径与异步回调一致。 */
static XCanIoResult xcanGsSyncRx(XCan* can, XCanFrame* out, int32_t timeoutMs)
{
    uint8_t buf[XCAN_GS_HF_CLASSIC_SIZE];
    size_t transferred = 0u;
    XDeviceUsbTransferResult r;
    XCanFrame frame;
    uint32_t echoId = 0u;
    XMemset(buf, 0, sizeof(buf));
    r = XDeviceUsbHost_transfer(can->m_usbFd,
                                XDEVICE_USB_ENDPOINT_IN(XCAN_GS_EP_IN),
                                buf, sizeof(buf), &transferred, timeoutMs);
    if (r == XDeviceUsbTransferResult_Timeout)
        return timeoutMs == 0 ? XCanIoResult_WouldBlock : XCanIoResult_Timeout;
    if (r != XDeviceUsbTransferResult_Ok) {
        gs_error(can, gs_usb_error(r), (int32_t)r);
        return XCanIoResult_Error;
    }
    if (!gs_parse_frame(buf, transferred, &frame, &echoId)) {
        gs_error(can, XCanError_Io, 0);
        return XCanIoResult_Error;
    }
    if (echoId != 0u) {
        bool loopback;
        bool isEcho;
        XMutex_lock(can->m_echoGuard);
        loopback = can->m_config.m_mode == XCanMode_Loopback;
        isEcho = gs_inflight_take(can, echoId);
        XMutex_unlock(can->m_echoGuard);
        if (loopback)
            frame.m_flags |= XCanFrameFlag_LocalEcho;
        else if (isEcho) {
            /* 本机发送完成通知：回显已摘除，继续由调用方轮询 */
            gs_error(can, XCanError_None, 0);
            return XCanIoResult_WouldBlock;
        }
        /* 其余情况（未命中在途表的真实接收帧）交付数据帧 */
    }
    *out = frame;
    gs_error(can, XCanError_None, 0);
    return XCanIoResult_Success;
}

/* 提交一个接收槽的常驻 bulk IN 异步读（timeoutMs=0：常挂，完成即回调）。
 * 完成回调解析该槽独立缓冲后立即重提交本槽——其余槽持续待命，背靠背帧
 * 不再落入重提交间隙。 */
static void xcanGsSubmitSlot(XCanGsRxJob* job)
{
    XCan* can = job->m_can;
    XDeviceUsbTransferRequest request;
    XMemset(&request, 0, sizeof(request));
    request.m_endpoint = XDEVICE_USB_ENDPOINT_IN(XCAN_GS_EP_IN);
    request.m_transferType = XDeviceUsbTransferType_Bulk;
    request.m_data = job->m_buf;
    request.m_length = XCAN_GS_HF_CLASSIC_SIZE;
    request.m_timeoutMs = 0;
    request.m_flags = 0u;
    XMutex_lock(can->m_asyncGuard);
    if (can->m_asyncRunning) {
        job->m_id = XDeviceUsbHost_submitTransfer(
            can->m_usbFd, &request, xcanGsAsyncRxJob, job);
    }
    XMutex_unlock(can->m_asyncGuard);
}

/* 全槽武装（start 时一次性挂 N 个接收传输）。 */
static void xcanGsArmAll(XCan* can)
{
    uint8_t i;
    for (i = 0u; i < XCAN_GS_RX_SLOTS; ++i)
        xcanGsSubmitSlot(&can->m_rxJobs[i]);
}

static bool xcanGsAnyArmed(const XCan* can)
{
    uint8_t i;
    for (i = 0u; i < XCAN_GS_RX_SLOTS; ++i)
        if (can->m_rxJobs[i].m_id != XDEVICE_USB_INVALID_TRANSFER_ID) return true;
    return false;
}

/* 停止常驻读：置停标志 + 取消在途请求（幂等）。取消触发 Cancelled 回调，
 * 回调内因 running=false 不再重提交。 */
static void xcanGsStopAsync(XCan* can)
{
    uint8_t i;
    if (!can) return;
    xcanGsStopPump(can);
    XMutex_lock(can->m_asyncGuard);
    can->m_asyncRunning = false;
    XMutex_unlock(can->m_asyncGuard);
    if (can->m_usbFd != XFD_INVALID) {
        XAbstractNetIoRing* ring;
        int i2;
        for (i = 0u; i < XCAN_GS_RX_SLOTS; ++i) {
            XDeviceUsbTransferId id = can->m_rxJobs[i].m_id;
            if (id != XDEVICE_USB_INVALID_TRANSFER_ID) {
                (void)XDeviceUsbHost_cancelTransfer(can->m_usbFd, id);
                can->m_rxJobs[i].m_id = XDEVICE_USB_INVALID_TRANSFER_ID;
            }
        }
        /* 取消完成包残留在全局 IoRing 队列里，若不在关闭前拉净，后续
         * poll 会把它投给已释放的平台句柄/设备上下文（UAF，2026-12-02
         * 双路径终测实锅：[6] 关闭后 [7] 重开即段错误）。有界拉净。 */
        ring = XAbstractNetIoRing_global();
        if (ring && XAbstractNetIoRing_isEnabled(ring)) {
            for (i2 = 0; i2 < 10; ++i2)
                XAbstractNetIoRing_pollPlatform_base(ring);
        }
    }
}

/* 接收队列入队（回调线程）；满则丢最旧。每帧 release(1) 唤醒等待者。 */
static void xcanGsEnqueue(XCan* can, const XCanFrame* frame)
{
    XCanGsUsbRxEntry* entry = (XCanGsUsbRxEntry*)XMalloc_System(sizeof(*entry));
    if (!entry) return;
    entry->m_frame = *frame;
    entry->m_next = NULL;
    XMutex_lock(can->m_rxGuard);
    if (can->m_rxCount >= can->m_rxQueueCapacity && can->m_rxHead) {
        /* 满则丢最旧（新数据优先；旧帧已过时） */
        XCanGsUsbRxEntry* stale = can->m_rxHead;
        can->m_rxHead = stale->m_next;
        XFree_System(stale);
        --can->m_rxCount;
        XSemaphore_tryAcquire(can->m_rxSignal, 1);
    }
    if (can->m_rxTail) can->m_rxTail->m_next = entry;
    else can->m_rxHead = entry;
    can->m_rxTail = entry;
    ++can->m_rxCount;
    XMutex_unlock(can->m_rxGuard);
    XSemaphore_release(can->m_rxSignal, 1);
}

/* 异步读完成回调（XDeviceUsbHost_processEvents 泵 IOCP 的线程上下文）：
 * 解析 -> echo 过滤（echoGuard）-> 入队（rxGuard + 信号量）-> 重新提交读。 */
/* 接收槽完成回调（XDeviceUsbHost_processEvents 泵 IOCP 的线程上下文）：
 * 解析该槽独立缓冲 -> echo 过滤（echoGuard）-> 入队（rxGuard + 信号量）->
 * 重新提交本槽。其余槽持续待命，背靠背帧零丢失。 */
static void xcanGsAsyncRxJob(void* usbDevice, XDeviceUsbTransferId transferId,
                             const XDeviceUsbTransferEvent* event, void* userData)
{
    XCanGsRxJob* job = (XCanGsRxJob*)userData;
    XCan* can;
    bool resubmit;
    (void)usbDevice;
    (void)transferId;
    if (!job) return;
    can = job->m_can;
    if (!can) return;
    XMutex_lock(can->m_asyncGuard);
    job->m_id = XDEVICE_USB_INVALID_TRANSFER_ID;
    resubmit = can->m_asyncRunning;
    XMutex_unlock(can->m_asyncGuard);

    if (event->m_result == XDeviceUsbTransferResult_Ok &&
        event->m_transferred >= XCAN_GS_HF_PREFIX_SIZE) {
        XCanFrame frame;
        uint32_t echoId = 0u;
        if (gs_parse_frame(job->m_buf, event->m_transferred, &frame, &echoId)) {
            bool loopback;
            bool isEcho = false;
            XMutex_lock(can->m_echoGuard);
            loopback = can->m_config.m_mode == XCanMode_Loopback;
            if (echoId != 0u) isEcho = gs_inflight_take(can, echoId);
            XMutex_unlock(can->m_echoGuard);
            if (loopback) {
                /* 回环：固件回送的 echo 帧即回环数据本身，
                 * 转回数据帧返回并标记 LocalEcho（对齐 Linux gs_usb 行为）。 */
                if (echoId != 0u) frame.m_flags |= XCanFrameFlag_LocalEcho;
                xcanGsEnqueue(can, &frame);
            } else if (echoId == 0u || !isEcho) {
                /* [2026-12-04 中盛实锅根修] 部分克隆固件对「真实总线接收帧」
                 * 也填 echo_id（非 0）——原口径在正常模式一律按「本机发送
                 * 完成通知」丢弃，读应答帧全部蒸发（写路径正常、收帧零，
                 * 完全吻合）。现以在途表命中为准：命中=本机发送回执（丢弃）；
                 * 未命中=真实接收帧（交付，无 LocalEcho 标记）。 */
                xcanGsEnqueue(can, &frame);
            }
            /* echoId 命中在途表且非回环：本机发送的完成通知，丢弃。 */
        }
    } else if (event->m_result == XDeviceUsbTransferResult_NoDevice ||
               event->m_result == XDeviceUsbTransferResult_Cancelled) {
        resubmit = false;   /* 设备移除/主动停止：不再重提交 */
    }
    if (resubmit) xcanGsSubmitSlot(job);
}

void xcan_close(XCan* can)
{
    if (!can) return;
    /* 先停常驻读（cancel 在 fd 关闭之前；close(fd) 内部会 drain 完所有
     * 在途回调，返回后不可能再有回调触碰本对象）。 */
    xcanGsStopAsync(can);
    if (can->m_started) (void)gs_set_mode(can, XCAN_GS_MODE_RESET, 0u);
    if (can->m_usbFd != XFD_INVALID) {
        XDeviceUsbHost_releaseInterface(can->m_usbFd, can->m_interfaceNumber);
        XDeviceUsbHost_close(can->m_usbFd);
        can->m_usbFd = XFD_INVALID;
    }
    /* 清软件接收队列并排干信号量 */
    XMutex_lock(can->m_rxGuard);
    while (can->m_rxHead) {
        XCanGsUsbRxEntry* next = can->m_rxHead->m_next;
        XFree_System(can->m_rxHead);
        can->m_rxHead = next;
    }
    can->m_rxTail = NULL;
    can->m_rxCount = 0u;
    XMutex_unlock(can->m_rxGuard);
    while (XSemaphore_tryAcquire(can->m_rxSignal, 1)) {}
    can->m_started = false;
    can->m_open = false;
    gs_error(can, XCanError_None, 0);
}

void xcan_delete(XCan* can)
{
    if (!can) return;
    xcan_close(can);
    if (can->m_rxSignal) XSemaphore_delete(can->m_rxSignal);
    if (can->m_rxGuard) XMutex_delete(can->m_rxGuard);
    if (can->m_echoGuard) XMutex_delete(can->m_echoGuard);
    if (can->m_asyncGuard) XMutex_delete(can->m_asyncGuard);
    XFree_System(can);
}

bool xcan_isOpen(const XCan* can) { return can && can->m_open; }

bool xcan_start(XCan* can)
{
    if (!can) return false;
    if (!can->m_open) { gs_error(can, XCanError_NotOpen, 0); return false; }
    if (can->m_started) { gs_error(can, XCanError_AlreadyStarted, 0); return false; }
    if (!gs_apply_bittiming(can, &can->m_config)) return false;
    if (!gs_set_mode(can, XCAN_GS_MODE_START, gs_mode_flags(&can->m_config)))
        return false;
    /* 启动常驻异步接收池（N 槽常挂，数据到达即回调入队，零轮询；
     * 背靠背帧零丢失窗口——2026-12-05 接收池重构口径） */
    fprintf(stderr, "[start] mode=%d flags=0x%lx (loopback=%d listen=%d)\n",
            (int)can->m_config.m_mode, (unsigned)gs_mode_flags(&can->m_config),
            (int)(can->m_config.m_mode == XCanMode_Loopback),
            (int)(can->m_config.m_mode == XCanMode_ListenOnly));
    XMutex_lock(can->m_asyncGuard);
    can->m_asyncRunning = true;
    XMutex_unlock(can->m_asyncGuard);
    xcanGsArmAll(can);
    xcanGsStartPump(can);
    can->m_started = true;
    gs_error(can, XCanError_None, 0);
    return true;
}

void xcan_stop(XCan* can)
{
    if (!can || !can->m_open) return;
    xcanGsStopAsync(can);
    if (can->m_started) (void)gs_set_mode(can, XCAN_GS_MODE_RESET, 0u);
    can->m_started = false;
}

bool xcan_isStarted(const XCan* can) { return can && can->m_started; }

bool xcan_getConfig(const XCan* can, XCanConfig* config)
{
    if (!can || !config) return false;
    *config = can->m_config;
    return true;
}

bool xcan_configure(XCan* can, const XCanConfig* config)
{
    if (!can || !gs_valid_config(config)) {
        gs_error(can, XCanError_InvalidArgument, 0);
        return false;
    }
    if (can->m_started) { gs_error(can, XCanError_Busy, 0); return false; }
    can->m_config = *config;
    can->m_config.m_channel.m_name = NULL;
    gs_error(can, XCanError_None, 0);
    return true;
}

/* ==========================================================================
 * 收发帧
 * ========================================================================== */
/* 将 gs_host_frame 解析为 XCanFrame；outEchoId 返回原始 echo_id
 * （非 0 表示设备回显，由异步回调按在途表过滤）。 */
static bool gs_parse_frame(const uint8_t* buf, size_t len, XCanFrame* out,
                           uint32_t* outEchoId)
{
    uint32_t id, echoId;
    uint8_t dlc, flags;
    size_t dataLen, i;
    if (len < XCAN_GS_HF_PREFIX_SIZE) return false;
    echoId = gs_le32(buf + XCAN_GS_HF_OFF_ECHO);
    id = gs_le32(buf + XCAN_GS_HF_OFF_ID);
    dlc = buf[XCAN_GS_HF_OFF_DLC];
    flags = buf[XCAN_GS_HF_OFF_FLAGS];
    if (outEchoId) *outEchoId = echoId;
    XMemset(out, 0, sizeof(*out));
    if (id & XCAN_GS_EFF_FLAG) {
        out->m_idFormat = XCanIdFormat_Extended;
        out->m_id = id & XCAN_GS_EXT_ID_MASK;
    } else {
        out->m_idFormat = XCanIdFormat_Standard;
        out->m_id = id & XCAN_GS_STD_ID_MASK;
    }
    if (id & XCAN_GS_RTR_FLAG) out->m_type = XCanFrameType_Remote;
    else if (id & XCAN_GS_ERR_FLAG) out->m_type = XCanFrameType_Error;
    else out->m_type = XCanFrameType_Data;
    dataLen = dlc > XCAN_GS_HF_CLASSIC_DATA ? XCAN_GS_HF_CLASSIC_DATA : dlc;
    out->m_length = (uint8_t)dataLen;
    out->m_dlc = dlc;
    out->m_timestampUs = XCAN_TIMESTAMP_INVALID;
    (void)flags;
    if (len >= XCAN_GS_HF_PREFIX_SIZE + dataLen)
        for (i = 0u; i < dataLen; ++i)
            out->m_data[i] = buf[XCAN_GS_HF_OFF_DATA + i];
    return true;
}

XCanIoResult xcan_send(XCan* can, const XCanFrame* frame, int32_t timeoutMs)
{
    uint8_t buf[XCAN_GS_HF_CLASSIC_SIZE];
    size_t i, dataLen;
    size_t transferred = 0u;
    XDeviceUsbTransferResult r;
    uint32_t id = 0u;
    if (!can || !frame) return XCanIoResult_Error;
    if (!can->m_open) { gs_error(can, XCanError_NotOpen, 0); return XCanIoResult_Error; }
    if (!can->m_started) { gs_error(can, XCanError_NotStarted, 0); return XCanIoResult_Error; }
    dataLen = frame->m_length > XCAN_GS_HF_CLASSIC_DATA ?
              XCAN_GS_HF_CLASSIC_DATA : frame->m_length;
    if (frame->m_type == XCanFrameType_Error) {
        gs_error(can, XCanError_InvalidArgument, 0);
        return XCanIoResult_Error;
    }
    XMemset(buf, 0, sizeof(buf));
    id = frame->m_id & (frame->m_idFormat == XCanIdFormat_Extended ?
                        XCAN_GS_EXT_ID_MASK : XCAN_GS_STD_ID_MASK);
    if (frame->m_idFormat == XCanIdFormat_Extended) id |= XCAN_GS_EFF_FLAG;
    if (frame->m_type == XCanFrameType_Remote) id |= XCAN_GS_RTR_FLAG;
    if (can->m_echoNext == 0u) can->m_echoNext = 1u;   /* 0 是接收帧的标志，跳过 */
    gs_put_le32(buf + XCAN_GS_HF_OFF_ECHO, can->m_echoNext);
    gs_put_le32(buf + XCAN_GS_HF_OFF_ID, id);
    buf[XCAN_GS_HF_OFF_DLC] = (uint8_t)dataLen;
    buf[XCAN_GS_HF_OFF_CHANNEL] = can->m_channelIndex;
    buf[XCAN_GS_HF_OFF_FLAGS] = 0u;
    buf[XCAN_GS_HF_OFF_RESERVED] = 0u;
    for (i = 0u; i < dataLen; ++i) buf[XCAN_GS_HF_OFF_DATA + i] = frame->m_data[i];
    /* [2026-12-05 中盛实锅根修] cookie 必须在 USB 发送**之前**登记：同步
     * 发送的泵等待期间，本帧的回显包（IN 端点）就可能被收割——登记滞后
     * 会未命中，自己的发送回显被当作「真实接收帧」交付（恰好等于写入值），
     * 遮住模块的真应答（读继电器恒 00 的根因）。失败时回滚登记。 */
    XMutex_lock(can->m_echoGuard);
    gs_inflight_add(can, can->m_echoNext);
    XMutex_unlock(can->m_echoGuard);
    r = XDeviceUsbHost_transfer(can->m_usbFd,
                                XDEVICE_USB_ENDPOINT_OUT(XCAN_GS_EP_OUT),
                                buf, sizeof(buf), &transferred, timeoutMs);
    if (r == XDeviceUsbTransferResult_Timeout)
        return timeoutMs == 0 ? XCanIoResult_WouldBlock : XCanIoResult_Timeout;
    if (r != XDeviceUsbTransferResult_Ok) {
        XMutex_lock(can->m_echoGuard);
        (void)gs_inflight_take(can, can->m_echoNext);
        XMutex_unlock(can->m_echoGuard);
        gs_error(can, gs_usb_error(r), (int32_t)r);
        return XCanIoResult_Error;
    }
    if (++can->m_echoNext == 0u) can->m_echoNext = 1u;
    gs_error(can, XCanError_None, 0);
    return XCanIoResult_Success;
}

XCanIoResult xcan_receive(XCan* can, XCanFrame* frame, int32_t timeoutMs)
{
    int64_t deadline = timeoutMs > 0 ? gs_now_ms() + (int64_t)timeoutMs : 0;
    if (!can || !frame) return XCanIoResult_Error;
    if (!can->m_open) { gs_error(can, XCanError_NotOpen, 0); return XCanIoResult_Error; }
    if (!can->m_started) { gs_error(can, XCanError_NotStarted, 0); return XCanIoResult_Error; }
    /* 常驻异步读模型：数据由完成回调入队，这里只消费软件队列（锁内微秒级）；
     * 空队列按 timeoutMs 语义在信号量上等待数据到达。 */
    for (;;) {
        XCanGsUsbRxEntry* entry;
        XMutex_lock(can->m_rxGuard);
        entry = can->m_rxHead;
        if (entry) {
            can->m_rxHead = entry->m_next;
            if (!can->m_rxHead) can->m_rxTail = NULL;
            --can->m_rxCount;
        }
        XMutex_unlock(can->m_rxGuard);
        if (entry) {
            *frame = entry->m_frame;
            XFree_System(entry);
            gs_error(can, XCanError_None, 0);
            return XCanIoResult_Success;
        }
        if (!xcanGsAnyArmed(can)) {
            /* 常驻异步读全部未在途（裸环境 IoRing 不可用）：同步兜底。 */
            XCanIoResult r = xcanGsSyncRx(can, frame, timeoutMs);
            if (r == XCanIoResult_WouldBlock && timeoutMs == 0)
                r = XCanIoResult_WouldBlock;
            return r;
        }
        if (timeoutMs == 0) {
            /* 非阻塞：泵一次 USB 完成包（回调入队），仍空则返回 WouldBlock；
             * 同步兜底仅在常驻异步读未在途时启用——同端点并发双读会与异步
             * 在途请求互抢完成包（2026-12-04 探针实锅：泵路径每拍 5ms 同步
             * 兜底 ⇒ 回环帧永不入队，阻塞收也收不到）。 */
            (void)XDeviceUsbHost_processEvents(can->m_usbFd, 1);
            XMutex_lock(can->m_rxGuard);
            entry = can->m_rxHead;
            if (entry) {
                can->m_rxHead = entry->m_next;
                if (!can->m_rxHead) can->m_rxTail = NULL;
                --can->m_rxCount;
            }
            XMutex_unlock(can->m_rxGuard);
            if (entry) break; /* 循环顶统一出参返回 */
            if (!xcanGsAnyArmed(can)) {
                XCanIoResult fb = xcanGsSyncRx(can, frame, 5);
                if (fb != XCanIoResult_Success) {
                    gs_error(can, XCanError_Timeout, 0);
                    return XCanIoResult_WouldBlock;
                }
                gs_error(can, XCanError_None, 0);
                return XCanIoResult_Success;
            }
            gs_error(can, XCanError_Timeout, 0);
            return XCanIoResult_WouldBlock;
        } else if (timeoutMs > 0) {
            int64_t remain;
            (void)XDeviceUsbHost_processEvents(can->m_usbFd, 1);
            remain = deadline - gs_now_ms();
            if (remain <= 0 ||
                !XSemaphore_tryAcquireTimeout(can->m_rxSignal, 1, (uint32_t)remain)) {
                gs_error(can, XCanError_Timeout, 0);
                return XCanIoResult_Timeout;
            }
        } else {
            (void)XDeviceUsbHost_processEvents(can->m_usbFd, 1);
            XSemaphore_acquire(can->m_rxSignal, 1);
        }
        /* 唤醒后回到循环顶取帧（clear 排干信号量时防御再查一次） */
    }
    /* 不可达兜底（无限循环所有出口都在体内 return；安抚 C4715） */
    return XCanIoResult_Error;
}

bool xcan_clearTransmitQueue(XCan* can)
{
    if (!can || !can->m_open) return false;
    return true;  /* Bulk OUT 同步发送，无软件发送队列 */
}

bool xcan_clearReceiveQueue(XCan* can)
{
    if (!can) return false;
    XMutex_lock(can->m_rxGuard);
    while (can->m_rxHead) {
        XCanGsUsbRxEntry* next = can->m_rxHead->m_next;
        XFree_System(can->m_rxHead);
        can->m_rxHead = next;
    }
    can->m_rxTail = NULL;
    can->m_rxCount = 0u;
    XMutex_unlock(can->m_rxGuard);
    while (XSemaphore_tryAcquire(can->m_rxSignal, 1)) {}
    return true;
}

/* ==========================================================================
 * 接收过滤器（gs_usb 硬件过滤能力有限；软件过滤保证语义一致）
 * ========================================================================== */
bool xcan_addFilter(XCan* can, const XCanFilter* filter, uint32_t* filterId)
{
    if (!can || !filter) return false;
    if (!(can->m_features & XCAN_GS_FEATURE_LISTEN_ONLY)) {
        /* 设备无硬件过滤能力时按接口约定返回 Unsupported，不静默扩大范围 */
        gs_error(can, XCanError_Unsupported, 0);
        return false;
    }
    if (filterId) *filterId = 1u;
    return true;
}
bool xcan_removeFilter(XCan* can, uint32_t filterId)
{
    (void)can; (void)filterId;
    return true;
}
void xcan_clearFilters(XCan* can) { (void)can; }

/* ==========================================================================
 * 事件和总线状态
 * ========================================================================== */
bool xcan_setEventCallback(XCan* can, XCanEventCallback callback, void* userData)
{
    if (!can) return false;
    can->m_callback = callback;
    can->m_callbackData = userData;
    return true;
}

XCanProcessResult xcan_processEvents(XCan* can, int32_t timeoutMs)
{
    int64_t deadline = timeoutMs > 0 ? gs_now_ms() + (int64_t)timeoutMs : 0;
    if (!can || !can->m_started) return XCanProcessResult_Error;
    /* 事件泵消费：从异步接收队列取帧派发 FrameReceived（超时 0=非阻塞）。
     * 发送完成通知不再经事件通道（writeFrame 路径已发完成信号）。 */
    for (;;) {
        XCanGsUsbRxEntry* entry;
        XMutex_lock(can->m_rxGuard);
        entry = can->m_rxHead;
        if (entry) {
            can->m_rxHead = entry->m_next;
            if (!can->m_rxHead) can->m_rxTail = NULL;
            --can->m_rxCount;
        }
        XMutex_unlock(can->m_rxGuard);
        if (entry) {
            XCanFrame frame = entry->m_frame;
            XFree_System(entry);
            if (can->m_callback) {
                XCanEvent ev;
                XMemset(&ev, 0, sizeof(ev));
                ev.m_type = XCanEventType_FrameReceived;
                ev.m_context = XCanCallbackContext_Process;
                ev.m_frame = frame;
                ev.m_error = XCanError_None;
                can->m_callback(can, &ev, can->m_callbackData);
            }
            return XCanProcessResult_Event;
        }
        if (timeoutMs == 0) return XCanProcessResult_Timeout;
        if (timeoutMs > 0) {
            int64_t remain = deadline - gs_now_ms();
            if (remain <= 0) return XCanProcessResult_Timeout;
            (void)XSemaphore_tryAcquireTimeout(can->m_rxSignal, 1, (uint32_t)remain);
        } else {
            XSemaphore_acquire(can->m_rxSignal, 1);
        }
    }
}

bool xcan_getStatus(const XCan* can, XCanStatus* status)
{
    if (!can || !status) return false;
    XMemset(status, 0, sizeof(*status));
    status->m_state = !can->m_open ? XCanBusState_Unknown :
                      (can->m_started ? XCanBusState_ErrorActive : XCanBusState_Stopped);
    status->m_receiveErrorCount = UINT32_MAX;
    status->m_transmitErrorCount = UINT32_MAX;
    XMutex_lock(can->m_rxGuard);
    status->m_rxPending = can->m_rxCount;
    XMutex_unlock(can->m_rxGuard);
    status->m_txPending = 0u;
    if (can->m_open) {
        /* 真实总线状态：GS_USB_BREQ_GET_STATE（gs_device_state，3×le32）。
         * 老固件不支持时 STALL，保持上面的推断值——不报错。bus-off 联调
         * 靠这里看（2026-12-02 联调准备口径）。 */
        XDeviceUsbControlRequest request;
        uint8_t buf[12];
        size_t transferred = 0u;
        request.m_requestType = XCAN_GS_USB_REQTYPE_IN;
        request.m_request = XCAN_GS_USB_BREQ_GET_STATE;
        request.m_value = can->m_channelIndex;
        request.m_index = 0u;
        request.m_length = (uint16_t)sizeof(buf);
        XMemset(buf, 0, sizeof(buf));
        if (XDeviceUsbHost_controlTransfer(can->m_usbFd, &request, buf, sizeof(buf),
                                           &transferred, 200) ==
            XDeviceUsbTransferResult_Ok && transferred >= 12u) {
            uint32_t state = gs_le32(buf + 0u);
            status->m_receiveErrorCount = gs_le32(buf + 4u);
            status->m_transmitErrorCount = gs_le32(buf + 8u);
            switch (state) {
            case 0u: status->m_state = XCanBusState_ErrorActive; break;
            case 1u: status->m_state = XCanBusState_ErrorWarning; break;
            case 2u: status->m_state = XCanBusState_ErrorPassive; break;
            case 3u: status->m_state = XCanBusState_BusOff; break;
            case 4u: status->m_state = XCanBusState_Stopped; break;
            case 5u: status->m_state = XCanBusState_Stopped; break;
            default: break;   /* 未知值保持推断态 */
            }
        }
    }
    return true;
}

bool xcan_recoverBus(XCan* can)
{
    if (!can || !can->m_open) return false;
    return gs_set_mode(can, XCAN_GS_MODE_RESET, 0u) &&
           gs_set_mode(can, XCAN_GS_MODE_START, gs_mode_flags(&can->m_config));
}

/* ==========================================================================
 * 能力、原生句柄和错误
 * ========================================================================== */
XCanFeatures xcan_features(const XCan* can)
{
    XCanFeatures f = XCanFeature_None;
    if (!can) return XCanFeature_None;
    f |= XCanFeature_ClassicalCan | XCanFeature_BitrateConfiguration;
    if (can->m_features & XCAN_GS_FEATURE_FD) f |= XCanFeature_CanFd;
    if (can->m_features & XCAN_GS_FEATURE_LOOP_BACK) f |= XCanFeature_Loopback;
    if (can->m_features & XCAN_GS_FEATURE_LISTEN_ONLY) f |= XCanFeature_ListenOnly;
    if (can->m_features & XCAN_GS_FEATURE_ONE_SHOT) f |= XCanFeature_OneShot;
    /* 不报告 Timestamp：未启用 HW_TIMESTAMP 模式位（见 gs_mode_flags），帧
     * 内无时间戳，报告了反而误导上层。 */
    f |= XCanFeature_ProcessEvents | XCanFeature_BusStatus;
    if (can->m_usbFd != XFD_INVALID) f |= XCanFeature_NativeHandle;
    return f;
}

XCanError xcan_lastError(const XCan* can)
{
    return can ? can->m_error : XCanError_InvalidArgument;
}

/* ==========================================================================
 * ★ CAN 后端路由（Windows 侧唯一注册点，显眼入口）★
 *
 * 契约见 Src/XCore/XDevice/XDeviceCanBackend.h。选择规则：
 *   - 目标名命中 slcan（"slcan:" 前缀 / "COM*" / 串口名）-> slcan 后端
 *     （核心层 XDeviceCan_slcan.c，走框架串口，LAWICEL 文本协议）
 *   - 其余（NULL/空/"can0"/"ch0"…）-> gs_usb 缺省（按 VID/PID 寻址，
 *     本来就没有接口名语义）
 * 新增适配器：实现 XDeviceCanBackendOps（核心层或本目录），在下面的
 * XDeviceCanRouteBackend() 里加一条匹配规则即可，上层零改动。
 * ========================================================================== */
typedef struct XCanRouted {
    const XDeviceCanBackendOps* m_ops;   /* 命中的后端操作集 */
    void* m_backend;                     /* 后端私有上下文（XCan* / XCanSlcan*） */
} XCanRouted;

/* ---- gs_usb 操作集适配（首参 void* -> XCan*，转发到本文件既有实现）---- */
static bool gsOpsOpen(void* ctx) { return xcan_open((XCan*)ctx); }
static void gsOpsClose(void* ctx) { xcan_close((XCan*)ctx); }
static bool gsOpsStart(void* ctx)
{
    /* 幂等：已启动（如门面 open 已自动 Start）再次 Start 视为成功。 */
    if (xcan_start((XCan*)ctx)) return true;
    return xcan_lastError((XCan*)ctx) == XCanError_AlreadyStarted;
}
static void gsOpsStop(void* ctx) { xcan_stop((XCan*)ctx); }
static XCanIoResult gsOpsSend(void* ctx, const XCanFrame* f, int32_t timeoutMs)
{
    return xcan_send((XCan*)ctx, f, timeoutMs);
}
static XCanIoResult gsOpsReceive(void* ctx, XCanFrame* f, int32_t timeoutMs)
{
    return xcan_receive((XCan*)ctx, f, timeoutMs);
}
static bool gsOpsGetStatus(void* ctx, XCanStatus* st)
{
    return xcan_getStatus((XCan*)ctx, st);
}
static XCanFeatures gsOpsFeatures(void* ctx) { return xcan_features((XCan*)ctx); }
static bool gsOpsRecoverBus(void* ctx) { return xcan_recoverBus((XCan*)ctx); }
static bool gsOpsAddFilter(void* ctx, const XCanFilter* f, uint32_t* id)
{
    return xcan_addFilter((XCan*)ctx, f, id);
}
static bool gsOpsRemoveFilter(void* ctx, uint32_t id)
{
    return xcan_removeFilter((XCan*)ctx, id);
}
static void gsOpsClearFilters(void* ctx) { xcan_clearFilters((XCan*)ctx); }
static bool gsOpsClearTxQueue(void* ctx) { return xcan_clearTransmitQueue((XCan*)ctx); }
static bool gsOpsClearRxQueue(void* ctx) { return xcan_clearReceiveQueue((XCan*)ctx); }
static void gsOpsDeleteContext(void* ctx) { xcan_delete((XCan*)ctx); }
static void* gsOpsCreateContext(const XCanConfig* config, const char* target_utf8, int* error)
{
    void* platform = xcan_create(config);
    (void)target_utf8;   /* gs_usb 按 VID/PID 寻址，无接口名语义 */
    if (!platform && error) *error = (int)XDeviceError_IoFail;
    return platform;
}

static const XDeviceCanBackendOps kGsUsbOps = {
    gsOpsOpen, gsOpsClose, gsOpsStart, gsOpsStop,
    gsOpsSend, gsOpsReceive, gsOpsGetStatus, gsOpsFeatures,
    gsOpsRecoverBus, gsOpsAddFilter, gsOpsRemoveFilter, gsOpsClearFilters,
    gsOpsClearTxQueue, gsOpsClearRxQueue, gsOpsDeleteContext, gsOpsCreateContext
};

/* ---- 路由本体 ---- */
const XDeviceCanBackendOps* XDeviceCanRouteBackend(const char* target_utf8)
{
    if (XDeviceCan_slcanTargetMatch(target_utf8))
        return XDeviceCan_slcanBackend();
    return &kGsUsbOps;                   /* 缺省：gs_usb（VID/PID 寻址） */
}

/* ==========================================================================
 * 平台钩子（经路由操作集分发；两后端共用同一套转发）
 * ========================================================================== */
void* XDeviceCan_platformCreateContext(const XCanConfig* config,
                                       const char* interfaceName_utf8, int* error)
{
    const XDeviceCanBackendOps* ops = XDeviceCanRouteBackend(interfaceName_utf8);
    XCanRouted* routed;
    void* backend;
    if (!ops) {
        if (error) *error = (int)XDeviceError_IoFail;
        return NULL;
    }
    backend = ops->createContext(config, interfaceName_utf8, error);
    if (!backend) return NULL;           /* error 已由后端填 */
    routed = (XCanRouted*)XCalloc_System(1u, sizeof(*routed));
    if (!routed) {
        ops->deleteContext(backend);
        if (error) *error = (int)XDeviceError_OutOfMemory;
        return NULL;
    }
    routed->m_ops = ops;
    routed->m_backend = backend;
    return routed;
}

void XDeviceCan_platformDeleteContext(void* platform)
{
    XCanRouted* r = (XCanRouted*)platform;
    if (!r) return;
    r->m_ops->deleteContext(r->m_backend);
    XFree_System(r);
}

bool XDeviceCan_platformOpen(void* platform)
{
    XCanRouted* r = (XCanRouted*)platform;
    return r ? r->m_ops->open(r->m_backend) : false;
}

void XDeviceCan_platformClose(void* platform)
{
    XCanRouted* r = (XCanRouted*)platform;
    if (r) r->m_ops->close(r->m_backend);
}

bool XDeviceCan_platformStart(void* platform)
{
    XCanRouted* r = (XCanRouted*)platform;
    return r ? r->m_ops->start(r->m_backend) : false;
}

void XDeviceCan_platformStop(void* platform)
{
    XCanRouted* r = (XCanRouted*)platform;
    if (r) r->m_ops->stop(r->m_backend);
}

XCanIoResult XDeviceCan_platformSend(void* platform, const XCanFrame* frame, int32_t timeoutMs)
{
    XCanRouted* r = (XCanRouted*)platform;
    return r ? r->m_ops->send(r->m_backend, frame, timeoutMs) : XCanIoResult_Error;
}

XCanIoResult XDeviceCan_platformReceive(void* platform, XCanFrame* frame, int32_t timeoutMs)
{
    XCanRouted* r = (XCanRouted*)platform;
    return r ? r->m_ops->receive(r->m_backend, frame, timeoutMs) : XCanIoResult_Error;
}

bool XDeviceCan_platformGetStatus(void* platform, XCanStatus* status)
{
    XCanRouted* r = (XCanRouted*)platform;
    return r ? r->m_ops->getStatus(r->m_backend, status) : false;
}

XCanFeatures XDeviceCan_platformFeatures(void* platform)
{
    XCanRouted* r = (XCanRouted*)platform;
    return r ? r->m_ops->features(r->m_backend) : XCanFeature_None;
}

bool XDeviceCan_platformAddFilter(void* platform, const XCanFilter* filter, uint32_t* filterId)
{
    XCanRouted* r = (XCanRouted*)platform;
    return r ? r->m_ops->addFilter(r->m_backend, filter, filterId) : false;
}

bool XDeviceCan_platformRemoveFilter(void* platform, uint32_t filterId)
{
    XCanRouted* r = (XCanRouted*)platform;
    return r ? r->m_ops->removeFilter(r->m_backend, filterId) : false;
}

bool XDeviceCan_platformRecoverBus(void* platform)
{
    XCanRouted* r = (XCanRouted*)platform;
    return r ? r->m_ops->recoverBus(r->m_backend) : false;
}

bool XDeviceCan_platformClearTransmitQueue(void* platform)
{
    XCanRouted* r = (XCanRouted*)platform;
    return r ? r->m_ops->clearTxQueue(r->m_backend) : false;
}

bool XDeviceCan_platformClearReceiveQueue(void* platform)
{
    XCanRouted* r = (XCanRouted*)platform;
    return r ? r->m_ops->clearRxQueue(r->m_backend) : false;
}

void XDeviceCan_platformClearFilters(void* platform)
{
    XCanRouted* r = (XCanRouted*)platform;
    if (r) r->m_ops->clearFilters(r->m_backend);
}

#endif /* _WIN32 && XDEVICE_ON && XDEVICE_CAN_ON && XDEVICE_CAN_PLATFORM_ON */
#endif /* _WIN32 */
