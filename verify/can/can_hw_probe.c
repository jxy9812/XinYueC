/**
 * @file can_hw_probe.c
 * @brief candleLight / gs_usb CAN 硬件验证——双路径终测。
 * @details 两条调用路径共用同一硬件（XDeviceCan 平台钩子）：
 *   [1]-[6] XFd 门面直连（Src/XCore/XDevice/XDeviceCan.h）
 *   [7]     Qt 风格信号槽（Src/Industry/XCan/XCanBusDevice 直通 XDeviceCan）
 * 验证项：open/getStatus/features、非阻塞语义、回环自发自收、stop/start
 * 再控停、信号槽链路（framesReceived 收到回环帧）。
 * 编译链接：见同目录 build_probe.bat。
 */
#include "XDeviceCan.h"
#include "XCanBusDevice.h"
#include "XCanBusFrame.h"
#include "XVariant.h"
#include "XCoreApplication.h"
#include "XAbstractEventDispatcher.h"
#include <stdio.h>
#include <stdlib.h>

/* ==========================================================================
 * Qt 信号槽路径的收帧统计
 * ========================================================================== */
static int g_qtFrames = 0;
static XCanBusFrame* g_qtFirst456 = NULL;   /* 保留 id=0x456 的首帧用于校验 */
static int g_pollBeats = 0;                  /* 独立 poll 回调拍计数（分发活性证明） */

static bool onPollBeat(void* userData)
{
    (void)userData;
    ++g_pollBeats;
    return true;
}

static void onQtFramesReceived(XObject* receiver, XVarList* args)
{
    XCanBusDevice* dev = (XCanBusDevice*)receiver;
    (void)args;
    while (XCanBusDevice_framesAvailable(dev) > 0) {
        XCanBusFrame* frame = XCanBusDevice_readFrame(dev);
        if (!frame) break;
        ++g_qtFrames;
        /* 只保留本用例发出的 0x456（设备固件缓冲可能残留跨运行帧） */
        if (XCanBusFrame_frameId(frame) == 0x456u) {
            if (g_qtFirst456) XCanBusFrame_delete(g_qtFirst456);
            g_qtFirst456 = frame;
        } else {
            XCanBusFrame_delete(frame);
        }
    }
}

int main(void)
{
    XCoreApplication* app;
    XDeviceCanOpenOptions options;
    XCanStatus status;
    XCanFrame tx = XCAN_FRAME_INIT;
    XCanFrame rx;
    XCanIoResult rr;
    int round;
    XFd fd;
    int rc = 0;

    setvbuf(stdout, NULL, _IONBF, 0);
    app = XCoreApplication_create(0, NULL);   /* Qt 路径的事件环境 */

    printf("=== candleLight / gs_usb CAN 硬件验证（双路径） ===\n");

    /* ============ 路径一：XFd 门面直连 ============ */
    printf("[1] XDeviceCan_open（500k 回环，门面即启动）...\n");
    XDeviceCanOpenOptions_init(&options);
    options.m_bitrate = 500000u;
    options.m_samplePointPermille = 875u;
    options.m_mode = XCanMode_Loopback;
    options.m_channel = 0u;
    fd = XDeviceCan_open(&options, &rc);
    if (fd == XFD_INVALID) {
        printf("  FAILED: open (err=%d)\n", rc);
        return 2;
    }
    printf("  OK, fd=%d\n", (int)fd);

    printf("[2] XDeviceCan_getStatus / features ...\n");
    if (XDeviceCan_getStatus(fd, &status))
        printf("  state=%d (2=ErrorActive)\n", (int)status.m_state);
    printf("  features=0x%08lx Classic=%d Loopback=%d Bitrate=%d\n",
           (unsigned)XDeviceCan_features(fd),
           (XDeviceCan_features(fd) & XCanFeature_ClassicalCan) ? 1 : 0,
           (XDeviceCan_features(fd) & XCanFeature_Loopback) ? 1 : 0,
           (XDeviceCan_features(fd) & XCanFeature_BitrateConfiguration) ? 1 : 0);

    printf("[3] 非阻塞语义（timeout=0 排干后 -> WouldBlock）...\n");
    {
        int drain;
        for (drain = 0; drain < 16; ++drain) {
            XCanIoResult dr = XDeviceCan_receive(fd, &rx, 0);
            if (dr != XCanIoResult_Success) break;
            printf("  排干残留: id=0x%lx len=%u\n",
                   (unsigned long)rx.m_id, (unsigned)rx.m_length);
        }
    }
    rr = XDeviceCan_receive(fd, &rx, 0);
    printf("  receive(timeout=0) => %d (期望 WouldBlock=%d)\n",
           (int)rr, (int)XCanIoResult_WouldBlock);
    if (rr != XCanIoResult_WouldBlock) {
        printf("  FAILED: 非阻塞语义不成立\n");
        XDeviceCan_canClose(fd);
        return 3;
    }

    printf("[4] send / receive（回环自发自收）...\n");
    tx.m_id = 0x123u;
    tx.m_idFormat = XCanIdFormat_Standard;
    tx.m_type = XCanFrameType_Data;
    tx.m_length = 4u;
    tx.m_dlc = 4u;
    tx.m_data[0] = 0xDEu; tx.m_data[1] = 0xADu;
    tx.m_data[2] = 0xBEu; tx.m_data[3] = 0xEFu;
    rr = XDeviceCan_send(fd, &tx, 1000);
    printf("  send(id=0x123) => %d\n", (int)rr);
    if (rr != XCanIoResult_Success) { XDeviceCan_canClose(fd); return 4; }
    for (round = 0; round < 5; ++round) {
        rr = XDeviceCan_receive(fd, &rx, 300);
        if (rr == XCanIoResult_Success) {
            printf("  receive => id=0x%lx len=%u data=%02X %02X %02X %02X%s\n",
                   (unsigned long)rx.m_id, (unsigned)rx.m_length,
                   rx.m_data[0], rx.m_data[1], rx.m_data[2], rx.m_data[3],
                   (rx.m_flags & XCanFrameFlag_LocalEcho) ? " [LocalEcho]" : "");
            break;
        }
    }
    if (rr != XCanIoResult_Success || rx.m_id != 0x123u || rx.m_length != 4u) {
        printf("  FAILED: 回环未收到匹配帧\n");
        XDeviceCan_canClose(fd);
        return 5;
    }

    printf("[5] stop / start 再控停 ...\n");
    if (!XDeviceCan_stop(fd) || !XDeviceCan_start(fd)) {
        printf("  FAILED\n");
        XDeviceCan_canClose(fd);
        return 6;
    }
    printf("  OK\n");

    printf("[6] 关闭 ...\n");
    XDeviceCan_canClose(fd);
    printf("  OK\n");

    /* PROBE_SKIP_6B=1 可跳过本段：bisect「多次 open/close 循环」对后续
     * 会话 RX 的影响（2026-12-04：[6b] 之后的 [7] 收不到回环帧） */
    if (!getenv("PROBE_SKIP_6B")) {
    printf("[6b] 双实例实验：第二个 XDeviceCan 实例重新 open 同一 USB 设备...\n");
    {
        XFd fd2;
        XDeviceCanOpenOptions o2 = options;
        fd = XDeviceCan_open(&o2, &rc);
        printf("  第二次 open => fd=%d (err=%d)\n", (int)fd, rc);
        if (fd != XFD_INVALID) {
            printf("  第二实例可用，收帧测试...\n");
            rr = XDeviceCan_send(fd, &tx, 1000);
            printf("  send => %d\n", (int)rr);
            for (round = 0; round < 5; ++round) {
                rr = XDeviceCan_receive(fd, &rx, 300);
                if (rr == XCanIoResult_Success) {
                    printf("  receive => id=0x%lx len=%u data=%02X %02X %02X %02X\n",
                           (unsigned long)rx.m_id, (unsigned)rx.m_length,
                           rx.m_data[0], rx.m_data[1], rx.m_data[2], rx.m_data[3]);
                    break;
                }
            }
            printf("  第二实例收帧 %s\n", rr == XCanIoResult_Success ? "OK" : "FAIL");
            XDeviceCan_canClose(fd);
            fd = XFD_INVALID;
            /* 顺序恢复第一实例再关闭：验证顺序重开无残留后，把总线让给
             * [7] 段（gs_usb 单适配器单并发句柄——残留实例会让 [7] 的
             * connectDevice 报 ConnectionError=3，2026-12-04 实验结论） */
            fd = XDeviceCan_open(&options, &rc);
            printf("  顺序恢复第一实例 fd=%d\n", (int)fd);
            XDeviceCan_canClose(fd);
            fd = XFD_INVALID;
            printf("  已全部关闭，[7] 从干净总线开始\n");
        } else {
            printf("  FAILED: 第二次 open 失败——双实例互斥\n");
        }
    }
    } /* !PROBE_SKIP_6B */

    /* ============ 路径二：Qt 信号槽（XCanBusDevice 直通） ============ */
    {
        XCanBusDevice* dev;
        XVariant* bitrate;
        XVariant* loopback;
        XCanBusFrame txq;
        const uint8_t payload[3] = { 0xAAu, 0xBBu, 0xCCu };

        printf("[7] Qt 信号槽（XCanBusDevice 直通 XDeviceCan）...\n");
        dev = XCanBusDevice_create();
        if (!dev) { printf("  FAILED: create\n"); return 7; }

        bitrate = XVariant_create_uint32(500000u);
        loopback = XVariant_create_bool(true);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, bitrate);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_LoopbackKey, loopback);
        XClassDelete(bitrate);
        XClassDelete(loopback);

        if (!XObject_connect((XObject*)dev,
                             XSignal(XCanBusDevice_framesReceived_signal),
                             (XObject*)dev, onQtFramesReceived,
                             XConnectionType_Auto)) {
            printf("  FAILED: framesReceived 连接\n");
            XCanBusDevice_deleteLater(dev);
            return 7;
        }
        if (!XCanBusDevice_connectDevice(dev)) {
            printf("  FAILED: connectDevice (state=%d err=%d)\n",
                   (int)dev->m_state, (int)dev->m_error);
            XCanBusDevice_deleteLater(dev);
            return 7;
        }
        printf("  connectDevice OK, state=%d (Connected=%d) pollHandle=%p\n",
               (int)dev->m_state, (int)XCanBusDevice_ConnectedState,
               (void*)dev->m_pollHandle);
        /* 独立拍计数回调：证明 dispatcher 确实在每拍跑 poll 回调
         * （泵没跑 vs 泵跑了但收不到数据的分域判据） */
        XAbstractEventDispatcher_addPollCallback(onPollBeat, NULL);

        XCanBusFrame_init(&txq, XCanBusFrame_DataFrame);
        XCanBusFrame_setFrameId(&txq, 0x456u);
        XCanBusFrame_setPayload(&txq, payload, sizeof(payload));
        if (!XCanBusDevice_writeFrame(dev, &txq)) {
            printf("  FAILED: writeFrame (err=%d)\n", (int)dev->m_error);
            XCanBusFrame_deinit(&txq);
            XCanBusDevice_deleteLater(dev);
            return 7;
        }
        printf("  writeFrame(0x456, AA BB CC) OK\n");
        /* 决定性实验（PROBE_FACADE_RX=1 才做）：绕过 Qt pump，门面 receive
         * 多次采样——缺省不做，让 framesReceived 泵当唯一读者（诊断泵链路） */
        if (getenv("PROBE_FACADE_RX")) {
            XCanFrame probe;
            XCanIoResult pr = XCanIoResult_Timeout;
            int k;
            for (k = 0; k < 8 && pr != XCanIoResult_Success; ++k) {
                pr = XDeviceCan_receive(dev->m_nativeFd, &probe, 120);
                printf("  [门面直收#%d] receive(120) => %d", k, (int)pr);
                if (pr == XCanIoResult_Success)
                    printf(" id=0x%lx len=%u data=%02X %02X %02X %02X",
                           (unsigned long)probe.m_id, (unsigned)probe.m_length,
                           probe.m_data[0], probe.m_data[1],
                           probe.m_data[2], probe.m_data[3]);
                printf("\n");
            }
        }
        XCanBusFrame_deinit(&txq);

        for (round = 0; round < 120 && g_qtFrames == 0; ++round) {
            XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 40);
            if (round % 30 == 29)
                printf("  [等待] round=%d frames=%d framesAvailable=%d pollBeats=%d\n",
                       round + 1, g_qtFrames,
                       (int)XCanBusDevice_framesAvailable(dev),
                       g_pollBeats);
        }

        if (g_qtFrames > 0 && g_qtFirst456 &&
            XCanBusFrame_frameId(g_qtFirst456) == 0x456u) {
            const XByteArray* pl = XCanBusFrame_payload_const(g_qtFirst456);
            printf("  framesReceived 信号收到 %d 帧, id=0x%lx len=%u payload=%02X %02X %02X\n",
                   g_qtFrames,
                   (unsigned long)XCanBusFrame_frameId(g_qtFirst456),
                   (unsigned)XByteArray_size_base(pl),
                   pl ? XByteArray_at_base(pl, 0) : 0u,
                   pl ? XByteArray_at_base(pl, 1) : 0u,
                   pl ? XByteArray_at_base(pl, 2) : 0u);
            rc = (XByteArray_size_base(pl) == 3u) ? 0 : 8;
        } else {
            printf("  FAILED: 信号未收到回环帧 (frames=%d framesAvailable=%d)\n",
                   g_qtFrames, (int)XCanBusDevice_framesAvailable(dev));
            /* 分域诊断：泵没入队（framesAvailable=0）还是没发信号？
               门面直收还能不能拿到（回环帧到底到没到）？ */
            {
                XCanFrame diag;
                XCanIoResult dr;
                int k;
                for (k = 0; k < 3; ++k) {
                    dr = XDeviceCan_receive(dev->m_nativeFd, &diag, 150);
                    printf("  [诊断#%d] 门面 receive(150) => %d\n", k, (int)dr);
                    if (dr == XCanIoResult_Success) break;
                }
            }
            rc = 8;
        }

        XCanBusDevice_disconnectDevice(dev);
        {
            int r2;
            for (r2 = 0; r2 < 5; ++r2)
                XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 30);
        }
        XCanBusDevice_deleteLater(dev);
        {
            int r3;
            for (r3 = 0; r3 < 5; ++r3)
                XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 30);
        }
        if (g_qtFirst456) { XCanBusFrame_delete(g_qtFirst456); g_qtFirst456 = NULL; }
        printf("  Qt 信号槽路径 %s\n", rc == 0 ? "OK" : "FAILED");
        if (rc != 0) return rc;
    }

    printf("=== 验证完成（双路径全绿） ===\n");
    return 0;
}
