/******************************************************************************************
 * @file       io_relay_probe.c
 * @brief      中盛 CAN IO 模块全 API 实机测评（Normal 模式，真机模块应答）。
 * @details    XCanIoModule 全部 API 逐项真机过一遍：
 *   [A] 探活     readAddress（10 档波特率自动扫描 + 总线嗅探推地址）
 *   [B] 读参数   readBaudCode（并对照当前生效波特率交叉验证）
 *   [C] 写路径   writeAddress(回写同值) / writeBaudCode(回写同值)
 *                ——验证发送通路，不改变模块配置（同值无副作用，不需断电）
 *   [D] 继电器   writeRelays8 逐路吸合 + readRelays 回读模块真实状态比对
 *                → 全开 1s + readRelays 全 FF 断言 → 全关 + 全 00 断言
 *   [E] 输入     readInputs 打印 8 路实时状态
 *   [F] 主动上传 writeUploadInterval(100ms) 监听 2s 推送计数 → 关闭
 *   [G] 清理     全关继电器 + 释放
 * 出厂默认：地址 1、250k（钣金外壳 500k）。真实继电器会物理吸合。
 * 编译：verify/can/build_io_probe.bat。
 ******************************************************************************************/
#include "XCanIoModule.h"
#include "XCanBusDevice.h"
#include "XCanBusFrame.h"
#include "XDeviceCan.h"
#include "XVariant.h"
#include "XCoreApplication.h"
#include "XObject.h"
#include "XByteArray.h"
#include "XMemory.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <psapi.h>

static int g_pass = 0;
static int g_fail = 0;
static int g_relaySig = 0;
static int g_inputSig = 0;

/* 进程工作集/私有内存快照（泄漏长跑观测用） */
static void printWS(const char* tag)
{
    PROCESS_MEMORY_COUNTERS_EX pmc;
    memset(&pmc, 0, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(),
                                (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)))
        printf("  [mem %s] WorkingSet=%.1f MB Private=%.1f MB\n", tag,
               (double)pmc.WorkingSetSize / (1024.0 * 1024.0),
               (double)pmc.PrivateUsage / (1024.0 * 1024.0));
}

#define API_CHECK(cond, desc) \
    do { if (cond) { printf("  [通过] %s\n", desc); g_pass++; } \
         else { printf("  [失败] %s\n", desc); g_fail++; } } while (0)

static void onRelay(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_relaySig;
}

static void onInput(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_inputSig;
}

static void pumpMs(int ms)
{
    XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, ms);
}

static const char* baudText(uint8_t code)
{
    switch (code) {
    case XCanIoModuleBaud_20k:  return "20k";
    case XCanIoModuleBaud_50k:  return "50k";
    case XCanIoModuleBaud_100k: return "100k";
    case XCanIoModuleBaud_125k: return "125k";
    case XCanIoModuleBaud_200k: return "200k";
    case XCanIoModuleBaud_250k: return "250k";
    case XCanIoModuleBaud_400k: return "400k";
    case XCanIoModuleBaud_500k: return "500k";
    case XCanIoModuleBaud_800k: return "800k";
    case XCanIoModuleBaud_1M:   return "1M";
    default:                    return "?";
    }
}

/* 安全网：尽最大努力全关继电器 */
static void allOff(XCanIoModule* io)
{
    XCanIoBitmap off;
    XCanIoBitmap_init(&off);
    if (!XCanIoModule_writeRelays(io, &off, 1000))
        printf("  [警告] 全关继电器发送失败（请手动确认模块输出状态）\n");
    pumpMs(200);
}

int main(int argc, char** argv)
{
    XCoreApplication* app;
    XCanBusDevice* dev = NULL;
    XCanIoModule* io = NULL;
    XCanIoBitmap bm;
    XCanIoBitmap got;
    XVariant* v;
    uint8_t addr = 0u;
    uint8_t baudCode = 0u;
    uint8_t ch;
    uint8_t foundAddr = 1u;
    int baudList[10];
    int baudUsed = 0;
    int b, connected = 0;
    int baudCount = 0;

    setvbuf(stdout, NULL, _IONBF, 0);
    app = XCoreApplication_create(0, NULL);

    /* ---- 持续发帧模式：io_relay_probe.exe tx <波特率> [秒数] —— 对抗
     *     bus-off（无 ACK 时控制器毫秒级停发）：周期性 resetController
     *     恢复 + 每 100ms 发一帧读状态指令，让总线保持有信号，供现场
     *     看模块通讯灯/万用表测 H-L 电压 ---- */
    if (argc >= 3 && strcmp(argv[1], "tx") == 0) {
        int txBaud = atoi(argv[2]);
        int seconds = (argc >= 4) ? atoi(argv[3]) : 60;
        int r, sent = 0, seenTx = 0;
        XVariant* lv;
        dev = XCanBusDevice_create();
        lv = XVariant_create_uint32((uint32_t)txBaud);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, lv);
        XClassDelete(lv);
        if (!XCanBusDevice_connectDevice(dev)) {
            printf("tx: 适配器打开失败 err=%d\n", (int)XCanBusDevice_error(dev));
            return 2;
        }
        printf("tx: %d bps 持续发帧 %d 秒（看模块通讯灯/测 H-L 电压）...\n",
               txBaud, seconds);
        for (r = 0; r < seconds * 10; ++r) {
            XCanBusFrame qf;
            XCanBusFrame_init(&qf, XCanBusFrame_DataFrame);
            XCanBusFrame_setFrameId(&qf, (0x02u << 8) | 1u); /* 读继电器 */
            {
                const uint8_t qp[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
                XCanBusFrame_setPayload(&qf, qp, sizeof(qp));
            }
            if (XCanBusDevice_writeFrame(dev, &qf))
                ++sent;
            XCanBusFrame_deinit(&qf);
            if ((r % 10) == 9) {
                /* 每 1 秒复位一次控制器：从 bus-off 恢复（无 ACK 必然反复
                 * bus-off，不复位则总线上再无信号） */
                XCanBusDevice_resetController(dev);
            }
            pumpMs(100);
            while (XCanBusDevice_framesAvailable(dev) > 0) {
                XCanBusFrame* f = XCanBusDevice_readFrame(dev);
                const XByteArray* pl;
                size_t plen = 0;
                if (!f) break;
                ++seenTx;
                pl = XCanBusFrame_payload_const(f);
                if (pl) plen = XByteArray_size_base(pl);
                printf("  [收到!] id=0x%lx len=%u\n",
                       (unsigned long)XCanBusFrame_frameId(f),
                       (unsigned)plen);
                XCanBusFrame_delete(f);
            }
        }
        printf("tx: 结束，发送 %d 帧，收到 %d 帧（收到>0 = 该波特率下模块在线）\n",
               sent, seenTx);
        XCanBusDevice_disconnectDevice(dev);
        XCanBusDevice_deleteLater((XObject*)dev);
        pumpMs(200);
        return seenTx > 0 ? 0 : 1;
    }

    /* ---- ListenOnly 真机：io_relay_probe.exe listenonly <波特率> <秒数>
     *     —— 三段式：①主会话（Normal）开模块主动上传 200ms（总线有周期帧）
     *     ②独立原生会话 **ListenOnly 模式**纯收（能收到推送 = 只听接收
     *     链路通；ListenOnly 不发帧不 ACK，不干扰总线）③主会话恢复，
     *     0xB3=0 关上传（不留残余推送）。 ---- */
    if (argc >= 4 && strcmp(argv[1], "listenonly") == 0) {
        int loBaud = atoi(argv[2]);
        int seconds = atoi(argv[3]);
        int seen = 0;
        int round;
        XVariant* lv;
        XCanBusFrame wf;

        /* ① 主会话：开上传（正常模式，帧能上总线） */
        dev = XCanBusDevice_create();
        lv = XVariant_create_uint32((uint32_t)loBaud);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, lv);
        XClassDelete(lv);
        lv = XVariant_create_uint32(750u);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_SamplePointKey, lv);
        XClassDelete(lv);
        if (!XCanBusDevice_connectDevice(dev)) {
            printf("listenonly: 主会话打开失败 err=%d\n",
                   (int)XCanBusDevice_error(dev));
            return 2;
        }
        XCanBusFrame_init(&wf, XCanBusFrame_DataFrame);
        XCanBusFrame_setFrameId(&wf, (0x04u << 8) | 1u);   /* 0x401 参数设置 */
        {
            const uint8_t wp[8] = { 0xB3u, 0x00u, 200u, 0, 0, 0, 0, 0 }; /* 大端 200ms */
            XCanBusFrame_setPayload(&wf, wp, sizeof(wp));
        }
        XCanBusDevice_writeFrame(dev, &wf);
        XCanBusFrame_deinit(&wf);
        pumpMs(400);
        XCanBusDevice_disconnectDevice(dev);
        XCanBusDevice_deleteLater((XObject*)dev);
        dev = NULL;
        pumpMs(400);
        printf("listenonly: 模块上传 200ms 已开（主会话已关）\n");

        /* ② ListenOnly 独立原生会话：纯收 */
        {
            XDeviceCanOpenOptions lo;
            int err2 = 0;
            XDeviceCanOpenOptions_init(&lo);
            lo.m_bitrate = (uint32_t)loBaud;
            lo.m_samplePointPermille = 750u;
            lo.m_mode = XCanMode_ListenOnly;
            {
                XFd lfd = XDeviceCan_open(&lo, &err2);
                if (lfd == XFD_INVALID) {
                    printf("listenonly: ListenOnly 打开失败 err=%d\n", err2);
                } else {
                    printf("listenonly: ListenOnly 会话已开，纯收 %d 秒...\n", seconds);
                    for (round = 0; round < seconds * 5; ++round) {
                        XCanFrame rf;
                        XCanIoResult rr = XDeviceCan_receive(lfd, &rf, 200);
                        if (rr == XCanIoResult_Success) {
                            ++seen;
                            if (seen <= 5u)
                                printf("  [帧] id=0x%lx %s dlc=%u data[0]=%02X\n",
                                       (unsigned long)rf.m_id,
                                       rf.m_idFormat == XCanIdFormat_Extended ? "ext" : "std",
                                       (unsigned)rf.m_length,
                                       rf.m_length > 0 ? rf.m_data[0] : 0);
                        }
                    }
                    printf("listenonly: ListenOnly 共收到 %d 帧%s\n", seen,
                           seen > 0 ? "（只听接收链路通 ✓）"
                                    : "（总线静默？上传未生效？）");
                    XDeviceCan_canClose(lfd);
                    pumpMs(600);   /* 等模块重发洪流消退 */
                }
            }
        }

        /* ③ 主会话恢复：关上传 */
        dev = XCanBusDevice_create();
        lv = XVariant_create_uint32((uint32_t)loBaud);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, lv);
        XClassDelete(lv);
        lv = XVariant_create_uint32(750u);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_SamplePointKey, lv);
        XClassDelete(lv);
        if (XCanBusDevice_connectDevice(dev)) {
            XCanBusFrame_init(&wf, XCanBusFrame_DataFrame);
            XCanBusFrame_setFrameId(&wf, (0x04u << 8) | 1u);
            {
                const uint8_t wp[8] = { 0xB3u, 0x00u, 0x00u, 0, 0, 0, 0, 0 };
                XCanBusFrame_setPayload(&wf, wp, sizeof(wp));
            }
            XCanBusDevice_writeFrame(dev, &wf);
            XCanBusFrame_deinit(&wf);
            pumpMs(300);
            printf("listenonly: 上传已关（现场恢复静默）\n");
            XCanBusDevice_disconnectDevice(dev);
        } else {
            printf("listenonly: 恢复会话失败（请手动发 0xB3=0 关上传）\n");
        }
        XCanBusDevice_deleteLater((XObject*)dev);
        pumpMs(200);
        return seen > 0 ? 0 : 1;
    }

    /* ---- 单发全关：io_relay_probe.exe off <波特率>
     *     —— 一次「全关继电器」就退出（安全网/收尾工具；只发一帧，
     *     不构成吸放循环）---- */
    if (argc >= 3 && strcmp(argv[1], "off") == 0) {
        int offBaud = atoi(argv[2]);
        XVariant* lv;
        XCanIoModule* oio;
        XCanIoBitmap obm;
        dev = XCanBusDevice_create();
        lv = XVariant_create_uint32((uint32_t)offBaud);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, lv);
        XClassDelete(lv);
        lv = XVariant_create_uint32(750u);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_SamplePointKey, lv);
        XClassDelete(lv);
        if (!XCanBusDevice_connectDevice(dev)) {
            printf("off: 适配器打开失败 err=%d\n", (int)XCanBusDevice_error(dev));
            return 2;
        }
        oio = XCanIoModule_create(dev, 1u);
        XCanIoBitmap_init(&obm);
        if (XCanIoModule_writeRelays(oio, &obm, 1000))
            printf("off: 全关继电器已发送（地址 1 @ %d bps）\n", offBaud);
        else
            printf("off: 发送失败（模块不在线？请手动确认输出状态）\n");
        pumpMs(200);
        XClassDelete(oio);
        XCanBusDevice_disconnectDevice(dev);
        XCanBusDevice_deleteLater((XObject*)dev);
        pumpMs(200);
        return 0;
    }

    /* ---- 内存长跑：io_relay_probe.exe mem [秒数] （缺省 3600 = 1 小时）
     *     —— **只读命令口径**（2026-12-05 用户实锅教训：适配器
     *     LoopbackKey「自环」在 candleLight=STM32 bxCAN 上**TX 仍出线**
     *     （RM0091：LoopBack 自发自收但 CAN_TX 照常驱动总线）⇒ 总线上
     *     的模块照常执行写继电器命令 ⇒ 「自环长跑」把继电器吸放了一
     *     整场。硬件无伤长跑只能用**无副作用命令**（readRelays/readInputs/
     *     readBaudCode 等 read 类——模块不动作任何继电器），绝不发写命令。
     *     压的是泄漏高发面：设备/模块对象全生命周期建删（USB 句柄、接收
     *     传输池、在途回显表、信号连接、分发槽）+ 持续帧收发。
     *     相一（前 1/3 时长）：每轮 create→connect→建删模块→只读 IO→
     *     断开→delete；相二（余下时长）：常连接持续只读轮询 + 每 5 轮
     *     建删一轮模块。每轮采样 WS/Private，每 20 轮打印；结束打印
     *     首末对比。 ---- */
    if (argc >= 2 && strcmp(argv[1], "mem") == 0) {
        int seconds = (argc >= 3) ? atoi(argv[2]) : 3600;
        int doReads  = (argc >= 4) ? atoi(argv[3]) : 1;  /* A/B 开关：只读收发 */
        int doModCyc = (argc >= 5) ? atoi(argv[4]) : 1;  /* A/B 开关：模块每轮建删 */
        int64_t deadline;
        int64_t phase1End;
        int round = 0;
        double wsFirst = 0.0, privFirst = 0.0;
        XVariant* lv;
        XCanIoModule* mioKeep = NULL;   /* modCyc=0 时常驻模块（只读复用） */
        dev = NULL;
        printf("mem: 启动（%d 秒，只读命令；reads=%d modCyc=%d）\n",
               seconds, doReads, doModCyc);
        XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 50);
        deadline = (int64_t)GetTickCount64() + (int64_t)seconds * 1000;
        phase1End = deadline - ((int64_t)seconds * 1000) / 3;

        while ((int64_t)GetTickCount64() < deadline) {
            int64_t now = (int64_t)GetTickCount64();
            int lifecycle = (doReads && doModCyc && now < phase1End);
            round++;
            if (lifecycle || !dev) {
                if (lifecycle && dev) {
                    /* 全生命周期相：设备+模块整套建删（泄漏高发面） */
                    XCanIoModule* mio;
                    XCanIoBitmap bm;
                    uint8_t pat;
                    XCanBusDevice_disconnectDevice(dev);
                    XCanBusDevice_deleteLater((XObject*)dev);
                    pumpMs(30);
                    dev = NULL;
                    dev = XCanBusDevice_create();
                    lv = XVariant_create_uint32(250000u);
                    XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, lv);
                    XClassDelete(lv);
                    lv = XVariant_create_uint32(750u);
                    XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_SamplePointKey, lv);
                    XClassDelete(lv);
                    lv = XVariant_create_bool(true);
                    XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_LoopbackKey, lv);
                    XClassDelete(lv);
                    if (!XCanBusDevice_connectDevice(dev)) {
                        printf("mem: 适配器打开失败 err=%d\n",
                               (int)XCanBusDevice_error(dev));
                        XCanBusDevice_deleteLater((XObject*)dev);
                        return 2;
                    }
                    mio = XCanIoModule_create(dev, 1u);
                    XObject_connect((XObject*)mio,
                                    XSignal(XCanIoModule_relayStateChanged_signal),
                                    (XObject*)mio, onRelay, XConnectionType_Auto);
                    XObject_connect((XObject*)mio,
                                    XSignal(XCanIoModule_inputStateChanged_signal),
                                    (XObject*)mio, onInput, XConnectionType_Auto);
                    /* 只读命令：readRelays/readInputs 都不动作继电器（write
                     * 类绝不发——见模式头注释的 2026-12-05 教训）。 */
                    for (pat = 0u; pat < 2u; ++pat) {
                        XCanIoBitmap_init(&bm);
                        (void)XCanIoModule_readRelays(mio, &bm, 500);
                        pumpMs(120);
                        {
                            XCanIoBitmap in;
                            XCanIoBitmap_init(&in);
                            (void)XCanIoModule_readInputs(mio, &in, 200);
                            pumpMs(120);
                        }
                    }
                    XClassDelete(mio);
                    XCanBusDevice_disconnectDevice(dev);
                    XCanBusDevice_deleteLater((XObject*)dev);
                    dev = NULL;
                    pumpMs(30);
                }
                if (!dev) {
                    /* 首次/A/B 稳态：建设备并常连 */
                    dev = XCanBusDevice_create();
                    lv = XVariant_create_uint32(250000u);
                    XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, lv);
                    XClassDelete(lv);
                    lv = XVariant_create_uint32(750u);
                    XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_SamplePointKey, lv);
                    XClassDelete(lv);
                    lv = XVariant_create_bool(true);
                    XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_LoopbackKey, lv);
                    XClassDelete(lv);
                    /* MEM_NO_CONNECT=1：门面 create/delete 不连硬件（A/B 二分
                     * 门面层 vs USB 层泄漏面） */
                    if (getenv("MEM_NO_CONNECT") == NULL &&
                        !XCanBusDevice_connectDevice(dev)) {
                        printf("mem: 适配器打开失败 err=%d\n",
                               (int)XCanBusDevice_error(dev));
                        XCanBusDevice_deleteLater((XObject*)dev);
                        return 2;
                    }
                    if (!doModCyc) {
                        mioKeep = XCanIoModule_create(dev, 1u);
                        XObject_connect((XObject*)mioKeep,
                                        XSignal(XCanIoModule_relayStateChanged_signal),
                                        (XObject*)mioKeep, onRelay, XConnectionType_Auto);
                        XObject_connect((XObject*)mioKeep,
                                        XSignal(XCanIoModule_inputStateChanged_signal),
                                        (XObject*)mioKeep, onInput, XConnectionType_Auto);
                    }
                }
            }
            if (!lifecycle) {
                if (!doReads && !doModCyc) {
                    /* A/B-设备相：每轮建删设备（无模块无收发；定位设备
                     * open/close 循环的泄漏面）。MEM_DIRECT_DELETE=1 走立即
                     * XClassDelete（二分 deleteLater 延迟删除链）；
                     * MEM_NO_CFG=1 跳过配置参数（二分深拷贝链）。 */
                    XCanBusDevice_disconnectDevice(dev);
                    if (getenv("MEM_DIRECT_DELETE") != NULL)
                        XClassDelete((XClass*)dev);
                    else
                        XCanBusDevice_deleteLater((XObject*)dev);
                    pumpMs(30);
                    dev = NULL;
                    {
                        dev = XCanBusDevice_create();
                        if (getenv("MEM_NO_CFG") == NULL) {
                        lv = XVariant_create_uint32(250000u);
                        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, lv);
                        XClassDelete(lv);
                        lv = XVariant_create_uint32(750u);
                        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_SamplePointKey, lv);
                        XClassDelete(lv);
                        lv = XVariant_create_bool(true);
                        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_LoopbackKey, lv);
                        XClassDelete(lv);
                        }
                        if (!XCanBusDevice_connectDevice(dev)) {
                            printf("mem: 适配器打开失败 err=%d\n",
                                   (int)XCanBusDevice_error(dev));
                            XCanBusDevice_deleteLater((XObject*)dev);
                            return 2;
                        }
                    }
                    pumpMs(30);
                } else if (doModCyc) {
                    /* A/B-模块相：每轮建删一个模块（可带只读） */
                    XCanIoModule* mio = XCanIoModule_create(dev, 1u);
                    if (mio) {
                        if (getenv("MEM_NO_SELFSIG") == NULL) {
                        XObject_connect((XObject*)mio,
                                        XSignal(XCanIoModule_relayStateChanged_signal),
                                        (XObject*)mio, onRelay, XConnectionType_Auto);
                        XObject_connect((XObject*)mio,
                                        XSignal(XCanIoModule_inputStateChanged_signal),
                                        (XObject*)mio, onInput, XConnectionType_Auto);
                        }
                        if (doReads) {
                            XCanIoBitmap bm;
                            XCanIoBitmap_init(&bm);
                            (void)XCanIoModule_readRelays(mio, &bm, 500);
                            pumpMs(60);
                            {
                                XCanIoBitmap in;
                                XCanIoBitmap_init(&in);
                                (void)XCanIoModule_readInputs(mio, &in, 200);
                                pumpMs(60);
                            }
                        }
                        XClassDelete(mio);
                    }
                    pumpMs(30);
                } else if (doReads && mioKeep) {
                    /* A/B-只读相：常驻模块持续只读轮询 */
                    XCanIoBitmap bm;
                    XCanIoBitmap_init(&bm);
                    (void)XCanIoModule_readRelays(mioKeep, &bm, 500);
                    pumpMs(60);
                    {
                        XCanIoBitmap in;
                        XCanIoBitmap_init(&in);
                        (void)XCanIoModule_readInputs(mioKeep, &in, 200);
                        pumpMs(60);
                    }
                    pumpMs(30);
                } else {
                    pumpMs(50);
                }
            }
            if (round % 20 == 1) {
                PROCESS_MEMORY_COUNTERS_EX pmc;
                XMemoryStatistics st = XMemory_statistics_2(XMEMORY_TYPE_SYSTEM);
                memset(&pmc, 0, sizeof(pmc));
                pmc.cb = sizeof(pmc);
                if (K32GetProcessMemoryInfo(GetCurrentProcess(),
                                            (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc))) {
                    double ws = (double)pmc.WorkingSetSize / (1024.0 * 1024.0);
                    double priv = (double)pmc.PrivateUsage / (1024.0 * 1024.0);
                    if (round == 1) { wsFirst = ws; privFirst = priv; }
                    printf("mem: 第 %d 轮 (%s) WS=%.2fMB Private=%.2fMB liveHeap=%.1fKB\n",
                           round, lifecycle ? "生命周期相" : "稳态相", ws, priv,
                           (double)st.systemBytes / 1024.0);
                }
            }
            /* 泵事件 + 延迟删除显式冲刷。注意：processEvents 泵**不投**
             * DeferredDelete（Qt 口径门禁 explicitlyRequested=false，裸环境
             * loopLevel 恒 0 时 eventLevel==currentLevel 不放行）⇒
             * deleteLater 的对象要 sendPostedEvents(NULL, DEFERRED_DELETE)
             * 显式冲刷才真释放（长跑实锅：门面对象每轮漏 ~0.7KB=本体）。 */
            XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 20);
            XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
        }
        if (mioKeep) XClassDelete(mioKeep);
        if (dev) {
            XCanBusDevice_disconnectDevice(dev);
            XCanBusDevice_deleteLater((XObject*)dev);
            pumpMs(200);
        }
        {
            PROCESS_MEMORY_COUNTERS_EX pmc;
            memset(&pmc, 0, sizeof(pmc));
            pmc.cb = sizeof(pmc);
            if (K32GetProcessMemoryInfo(GetCurrentProcess(),
                                        (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)))
                printf("mem: 结束（共 %d 轮）首 WS=%.2fMB Private=%.2fMB → "
                       "末 WS=%.2fMB Private=%.2fMB\n", round, wsFirst, privFirst,
                       (double)pmc.WorkingSetSize / (1024.0 * 1024.0),
                       (double)pmc.PrivateUsage / (1024.0 * 1024.0));
        }
        return 0;
    }

    /* ---- 开主动上传+全帧监听：io_relay_probe.exe up <波特率> [间隔ms]
     *     —— 发 0xB3（大端）后打印收到的任何帧；间隔 0=关闭主动上传 ---- */
    if (argc >= 3 && strcmp(argv[1], "up") == 0) {
        int upBaud = atoi(argv[2]);
        int upInterval = (argc >= 4) ? atoi(argv[3]) : 100;
        int round;
        int seen = 0;
        XVariant* lv;
        dev = XCanBusDevice_create();
        lv = XVariant_create_uint32((uint32_t)upBaud);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, lv);
        XClassDelete(lv);
        if (!XCanBusDevice_connectDevice(dev)) {
            printf("up: 适配器打开失败 err=%d\n", (int)XCanBusDevice_error(dev));
            return 2;
        }
        {
            XCanBusFrame wf;
            XCanBusFrame_init(&wf, XCanBusFrame_DataFrame);
            XCanBusFrame_setFrameId(&wf, (0x04u << 8) | 1u); /* 0x401 参数设置 */
            {
                /* 手册 §2.3.3 示例：10ms = 0x00 0x0A（高字节在前=大端）！
                 * 间隔值经 argv[3] 传入（0=关闭主动上传）。此前按小端发
                 * 0x64 0x00 = 25600ms（25.6 秒的推送间隔——监听窗口全部
                 * 短于它，完美错过）。 */
                const uint8_t wp[8] = { 0xB3u, (uint8_t)((upInterval >> 8) & 0xFFu),
                                        (uint8_t)(upInterval & 0xFFu), 0, 0, 0, 0, 0 };
                XCanBusFrame_setPayload(&wf, wp, sizeof(wp));
            }
            XCanBusDevice_writeFrame(dev, &wf);
            XCanBusFrame_deinit(&wf);
        }
        printf("up: 0xB3 主动上传 %d ms（大端）已发（地址 1 @ %d bps）"
               "——监听 15s...\n", upInterval, upBaud);
        for (round = 0; round < 30; ++round) {
            pumpMs(500);
            while (XCanBusDevice_framesAvailable(dev) > 0) {
                XCanBusFrame* f = XCanBusDevice_readFrame(dev);
                const XByteArray* pl;
                unsigned char d0 = 0, d1 = 0, d2 = 0, d3 = 0, d4 = 0, d5 = 0,
                              d6 = 0, d7 = 0;
                size_t plen = 0;
                if (!f) break;
                pl = XCanBusFrame_payload_const(f);
                if (pl) plen = XByteArray_size_base(pl);
                if (plen > 0u) d0 = XByteArray_at_base(pl, 0);
                if (plen > 1u) d1 = XByteArray_at_base(pl, 1);
                if (plen > 2u) d2 = XByteArray_at_base(pl, 2);
                if (plen > 3u) d3 = XByteArray_at_base(pl, 3);
                if (plen > 4u) d4 = XByteArray_at_base(pl, 4);
                if (plen > 5u) d5 = XByteArray_at_base(pl, 5);
                if (plen > 6u) d6 = XByteArray_at_base(pl, 6);
                if (plen > 7u) d7 = XByteArray_at_base(pl, 7);
                printf("  [推送!] id=0x%lx %s dlc=%u data=%02X %02X %02X %02X %02X %02X %02X %02X\n",
                       (unsigned long)XCanBusFrame_frameId(f),
                       XCanBusFrame_hasExtendedFrameFormat(f) ? "ext" : "std",
                       (unsigned)plen, d0, d1, d2, d3, d4, d5, d6, d7);
                ++seen;
                XCanBusFrame_delete(f);
            }
        }
        printf("up: 结束，共收到 %d 帧\n", seen);
        XCanBusDevice_disconnectDevice(dev);
        XCanBusDevice_deleteLater((XObject*)dev);
        pumpMs(200);
        return seen > 0 ? 0 : 1;
    }

    /* ---- 轮询模式：io_relay_probe.exe poll <波特率> <秒数> —— 每 300ms
     *     发一次读继电器指令并打印收到的任何帧（边调接线边问）----
     *     另有 poke（写继电器+监听）与 listen（纯监听）两种模式 ---- */
    if ((argc >= 4 && strcmp(argv[1], "poll") == 0) ||
        (argc >= 4 && strcmp(argv[1], "poke") == 0) ||
        (argc >= 4 && strcmp(argv[1], "listen") == 0)) {
        int modePoll = strcmp(argv[1], "poll") == 0;
        int modePoke = strcmp(argv[1], "poke") == 0;
        int mBaud = atoi(argv[2]);
        int seconds = modePoll ? atoi(argv[3]) : atoi(argv[2]);
        int r, seen = 0, asked = 0;
        XVariant* lv;
        dev = XCanBusDevice_create();
        lv = XVariant_create_uint32((uint32_t)mBaud);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, lv);
        XClassDelete(lv);
        if (!XCanBusDevice_connectDevice(dev)) {
            printf("%s: 适配器打开失败 err=%d\n", argv[1],
                   (int)XCanBusDevice_error(dev));
            return 2;
        }
        if (modePoll) {
            printf("poll: %d bps 每 300ms 读一次继电器状态（问 %d 秒）...\n",
                   mBaud, seconds);
            for (r = 0; r < seconds * 3; ++r) {
                XCanBusFrame qf;
                XCanBusFrame_init(&qf, XCanBusFrame_DataFrame);
                XCanBusFrame_setFrameId(&qf, (0x02u << 8) | 1u);
                {
                    const uint8_t qp[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
                    XCanBusFrame_setPayload(&qf, qp, sizeof(qp));
                }
                XCanBusDevice_writeFrame(dev, &qf);
                XCanBusFrame_deinit(&qf);
                ++asked;
                pumpMs(300);
                while (XCanBusDevice_framesAvailable(dev) > 0) {
                    XCanBusFrame* f = XCanBusDevice_readFrame(dev);
                    const XByteArray* pl;
                    unsigned char d0 = 0, d1 = 0, d2 = 0, d3 = 0, d4 = 0,
                                  d5 = 0, d6 = 0, d7 = 0;
                    size_t plen = 0;
                    if (!f) break;
                    pl = XCanBusFrame_payload_const(f);
                    if (pl) plen = XByteArray_size_base(pl);
                    if (plen > 0u) d0 = XByteArray_at_base(pl, 0);
                    if (plen > 1u) d1 = XByteArray_at_base(pl, 1);
                    if (plen > 2u) d2 = XByteArray_at_base(pl, 2);
                    if (plen > 3u) d3 = XByteArray_at_base(pl, 3);
                    if (plen > 4u) d4 = XByteArray_at_base(pl, 4);
                    if (plen > 5u) d5 = XByteArray_at_base(pl, 5);
                    if (plen > 6u) d6 = XByteArray_at_base(pl, 6);
                    if (plen > 7u) d7 = XByteArray_at_base(pl, 7);
                    printf("  [收到#%d] id=0x%lx %s dlc=%u data=%02X %02X %02X %02X %02X %02X %02X %02X\n",
                           seen + 1, (unsigned long)XCanBusFrame_frameId(f),
                           XCanBusFrame_hasExtendedFrameFormat(f) ? "ext" : "std",
                           (unsigned)plen, d0, d1, d2, d3, d4, d5, d6, d7);
                    ++seen;
                    XCanBusFrame_delete(f);
                }
            }
            printf("poll: 结束——问了 %d 次，收到 %d 帧\n", asked, seen);
            XCanBusDevice_disconnectDevice(dev);
            XCanBusDevice_deleteLater((XObject*)dev);
            pumpMs(200);
            return seen > 0 ? 0 : 1;
        }
        if (modePoke) {
            int pokeBaud = mBaud;
            int round;
            (void)seconds;
            printf("poke: %d bps——持续写继电器 + 打印一切收到的帧...\n", pokeBaud);
            for (round = 0; round < 6; ++round) {
                const uint8_t state = (round & 1u) ? 0x00u : 0x01u;
                XCanBusFrame wf;
                XCanBusFrame_init(&wf, XCanBusFrame_DataFrame);
                XCanBusFrame_setFrameId(&wf, (0x01u << 8) | 1u);
                {
                    const uint8_t wp[8] = { state, 0, 0, 0, 0, 0, 0, 0 };
                    XCanBusFrame_setPayload(&wf, wp, sizeof(wp));
                }
                XCanBusDevice_writeFrame(dev, &wf);
                XCanBusFrame_deinit(&wf);
                printf("  [poke #%d] 继电器 %s 已发\n",
                       round + 1, (round & 1u) ? "全关" : "通道1吸合");
                pumpMs(1200);
                while (XCanBusDevice_framesAvailable(dev) > 0) {
                    XCanBusFrame* f = XCanBusDevice_readFrame(dev);
                    const XByteArray* pl;
                    unsigned char d0 = 0, d1 = 0, d2 = 0, d3 = 0, d4 = 0,
                                  d5 = 0, d6 = 0, d7 = 0;
                    size_t plen = 0;
                    if (!f) break;
                    pl = XCanBusFrame_payload_const(f);
                    if (pl) plen = XByteArray_size_base(pl);
                    if (plen > 0u) d0 = XByteArray_at_base(pl, 0);
                    if (plen > 1u) d1 = XByteArray_at_base(pl, 1);
                    if (plen > 2u) d2 = XByteArray_at_base(pl, 2);
                    if (plen > 3u) d3 = XByteArray_at_base(pl, 3);
                    if (plen > 4u) d4 = XByteArray_at_base(pl, 4);
                    if (plen > 5u) d5 = XByteArray_at_base(pl, 5);
                    if (plen > 6u) d6 = XByteArray_at_base(pl, 6);
                    if (plen > 7u) d7 = XByteArray_at_base(pl, 7);
                    printf("  [收到!] id=0x%lx %s dlc=%u data=%02X %02X %02X %02X %02X %02X %02X %02X\n",
                           (unsigned long)XCanBusFrame_frameId(f),
                           XCanBusFrame_hasExtendedFrameFormat(f) ? "ext" : "std",
                           (unsigned)plen, d0, d1, d2, d3, d4, d5, d6, d7);
                    ++seen;
                    XCanBusFrame_delete(f);
                }
                pumpMs(600);
            }
            printf("poke: 结束，共收到 %d 帧\n", seen);
            XCanBusDevice_disconnectDevice(dev);
            XCanBusDevice_deleteLater((XObject*)dev);
            pumpMs(200);
            return seen > 0 ? 0 : 1;
        }
    }

    /* ---- 纯监听模式：io_relay_probe.exe listen <波特率> <秒数> ---- */
    if (argc >= 4 && strcmp(argv[1], "listen") == 0) {
        int listenBaud = atoi(argv[2]);
        int seconds = atoi(argv[3]);
        int r, seen = 0;
        XVariant* lv;
        dev = XCanBusDevice_create();
        lv = XVariant_create_uint32((uint32_t)listenBaud);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, lv);
        XClassDelete(lv);
        if (!XCanBusDevice_connectDevice(dev)) {
            printf("listen: 适配器打开失败 err=%d\n", (int)XCanBusDevice_error(dev));
            return 2;
        }
        printf("listen: %d bps 纯监听 %d 秒（零发送）...\n", listenBaud, seconds);
        for (r = 0; r < seconds * 5; ++r) {
            pumpMs(200);
            while (XCanBusDevice_framesAvailable(dev) > 0) {
                XCanBusFrame* f = XCanBusDevice_readFrame(dev);
                const XByteArray* pl;
                unsigned char d0 = 0, d1 = 0, d2 = 0, d3 = 0, d4 = 0, d5 = 0,
                              d6 = 0, d7 = 0;
                size_t plen = 0;
                if (!f) break;
                pl = XCanBusFrame_payload_const(f);
                if (pl) plen = XByteArray_size_base(pl);
                if (plen > 0u) d0 = XByteArray_at_base(pl, 0);
                if (plen > 1u) d1 = XByteArray_at_base(pl, 1);
                if (plen > 2u) d2 = XByteArray_at_base(pl, 2);
                if (plen > 3u) d3 = XByteArray_at_base(pl, 3);
                if (plen > 4u) d4 = XByteArray_at_base(pl, 4);
                if (plen > 5u) d5 = XByteArray_at_base(pl, 5);
                if (plen > 6u) d6 = XByteArray_at_base(pl, 6);
                if (plen > 7u) d7 = XByteArray_at_base(pl, 7);
                printf("  [帧] id=0x%lx %s dlc=%u data=%02X %02X %02X %02X %02X %02X %02X %02X\n",
                       (unsigned long)XCanBusFrame_frameId(f),
                       XCanBusFrame_hasExtendedFrameFormat(f) ? "ext" : "std",
                       (unsigned)plen, d0, d1, d2, d3, d4, d5, d6, d7);
                ++seen;
                XCanBusFrame_delete(f);
            }
        }
        printf("listen: 结束，共收到 %d 帧\n", seen);
        XCanBusDevice_disconnectDevice(dev);
        XCanBusDevice_deleteLater((XObject*)dev);
        pumpMs(200);
        return seen > 0 ? 0 : 1;
    }

    /* ---- 继电器演示模式：io_relay_probe.exe demo —— 250k/地址1 写驱动 ---- */
    if (argc >= 2 && strcmp(argv[1], "demo") == 0) {
        XCanBusDevice* ddev;
        XCanIoModule* dio;
        XCanIoBitmap dbm;
        XVariant* dv;
        uint8_t dc;
        dev = NULL;
        ddev = XCanBusDevice_create();
        dv = XVariant_create_uint32(250000u);
        XCanBusDevice_setConfigurationParameter(ddev, XCanBusDevice_BitRateKey, dv);
        XClassDelete(dv);
        dv = XVariant_create_uint32(750u);
        XCanBusDevice_setConfigurationParameter(ddev, XCanBusDevice_SamplePointKey, dv);
        XClassDelete(dv);
        if (!XCanBusDevice_connectDevice(ddev)) {
            printf("demo: 适配器打开失败 err=%d\n", (int)XCanBusDevice_error(ddev));
            return 2;
        }
        dio = XCanIoModule_create(ddev, 1u);
        if (!dio) { printf("demo: create 失败\n"); return 2; }
        printf("demo: 250k/地址1 继电器走灯——通道 1→8 逐路吸合 600ms...\n");
        for (dc = 1u; dc <= 8u; ++dc) {
            XCanIoBitmap_init(&dbm);
            XCanIoBitmap_setChannel(&dbm, dc, true);
            if (XCanIoModule_writeRelays8(dio, (uint8_t)(1u << (dc - 1u)), 1000))
                printf("  通道 %u 吸合\n", dc);
            else
                printf("  通道 %u 发送失败\n", dc);
            pumpMs(600);
            XCanIoBitmap_setChannel(&dbm, dc, false);
            (void)XCanIoModule_writeRelays8(dio, 0u, 1000);
            pumpMs(200);
        }
        printf("demo: 全开 1.5 秒...\n");
        XCanIoBitmap_init(&dbm);
        for (dc = 1u; dc <= 8u; ++dc)
            XCanIoBitmap_setChannel(&dbm, dc, true);
        (void)XCanIoModule_writeRelays(dio, &dbm, 1000);
        pumpMs(1500);
        printf("demo: 全关...\n");
        XCanIoBitmap_init(&dbm);
        (void)XCanIoModule_writeRelays(dio, &dbm, 1000);
        pumpMs(300);
        printf("demo: 第二轮全开 1.5 秒 → 全关...\n");
        for (dc = 1u; dc <= 8u; ++dc)
            XCanIoBitmap_setChannel(&dbm, dc, true);
        (void)XCanIoModule_writeRelays(dio, &dbm, 1000);
        pumpMs(1500);
        XCanIoBitmap_init(&dbm);
        (void)XCanIoModule_writeRelays(dio, &dbm, 1000);
        pumpMs(300);
        printf("demo: 全部继电器已释放，演示完成\n");
        XClassDelete(dio);
        XCanBusDevice_disconnectDevice(ddev);
        XCanBusDevice_deleteLater((XObject*)ddev);
        pumpMs(200);
        return 0;
    }

    printf("=== 中盛 CAN IO 模块全 API 实机测评（Normal 模式） ===\n");

    /* [2026-12-05 重要] 只扫 250k（复位后出厂值）：扫描错误波特率会向
     * 模块灌无效帧，其 CAN 控制器 TEC 暴涨进 BUS-OFF 保护（不 ACK、
     * 不应答、通讯灯不闪，断电才恢复）——多波特率扫描是自伤行为。 */
    baudList[baudCount++] = 250000;

    /* ==== [A] 探活：波特率扫描 + 总线嗅推地址 ==== */
    for (b = 0; b < baudCount && !connected; ++b) {
        int sniffed = 0;
        dev = XCanBusDevice_create();
        v = XVariant_create_uint32((uint32_t)baudList[b]);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, v);
        XClassDelete(v);
        /* 该模块 CAN 控制器需 75% 采样点（875‰ 下只能断续收帧） */
        v = XVariant_create_uint32(750u);
        XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_SamplePointKey, v);
        XClassDelete(v);
        if (!XCanBusDevice_connectDevice(dev)) {
            printf("[baud %d] 适配器打开失败 err=%d\n",
                   baudList[b], (int)XCanBusDevice_error(dev));
            XCanBusDevice_deleteLater((XObject*)dev);
            dev = NULL;
            continue;
        }
        {
            int r;
            for (r = 0; r < 4; ++r) {
                pumpMs(500);
                while (XCanBusDevice_framesAvailable(dev) > 0) {
                    XCanBusFrame* f = XCanBusDevice_readFrame(dev);
                    if (!f) break;
                    if (!sniffed) {
                        uint8_t low = (uint8_t)(XCanBusFrame_frameId(f) & 0xFFu);
                        if (low >= 1u && low <= 255u) {
                            foundAddr = low;
                            printf("  [嗅探] 总线有帧 id=0x%lx（推导地址 %u）%s\n",
                                   (unsigned long)XCanBusFrame_frameId(f),
                                   foundAddr,
                                   XCanBusFrame_hasExtendedFrameFormat(f) ? "扩展" : "标准");
                        } else {
                            printf("  [嗅探] 帧地址段为 0，忽略 id=0x%lx\n",
                                   (unsigned long)XCanBusFrame_frameId(f));
                        }
                    }
                    ++sniffed;
                    XCanBusFrame_delete(f);
                }
            }
        }
        io = XCanIoModule_create(dev, foundAddr);
        if (!io) {
            printf("  推导地址 %u 非法，跳过该波特率\n", foundAddr);
            XCanBusDevice_disconnectDevice(dev);
            XCanBusDevice_deleteLater((XObject*)dev);
            dev = NULL;
            pumpMs(300);
            continue;
        }
        XObject_connect((XObject*)io, XSignal(XCanIoModule_relayStateChanged_signal),
                        (XObject*)io, onRelay, XConnectionType_Auto);
        XObject_connect((XObject*)io, XSignal(XCanIoModule_inputStateChanged_signal),
                        (XObject*)io, onInput, XConnectionType_Auto);
        printf("[baud %d] readAddress 探活（地址 %u）...\n", baudList[b], foundAddr);
        if (XCanIoModule_readAddress(io, &addr, 5000)) {
            baudUsed = baudList[b];
            connected = 1;
            printf("  模块在线（波特率 %d）\n", baudUsed);
        } else {
            /* 扩展帧探活（防该型号固件只认扩展帧指令：0xAA0401） */
            io->m_useExtended = true;
            if (XCanIoModule_readAddress(io, &addr, 1500)) {
                baudUsed = baudList[b];
                connected = 1;
                printf("  模块在线（扩展帧，波特率 %d）\n", baudUsed);
            }
            io->m_useExtended = false;
        }
        if (!connected) {
            /* [A1'] 写→读回定位：写继电器 0x01（模块收到会吸合）→
             * readRelays 回读（模块在线则应答 bit0=1）——自判定波特率 */
            XCanIoBitmap probe;
            XCanIoBitmap_init(&probe);
            probe.m_bytes[0] = 0x01u;
            if (XCanIoModule_writeRelays8(io, 0x01u, 500)) {
                pumpMs(400);
                XCanIoBitmap_init(&got);
                if (XCanIoModule_readRelays(io, &got, 800)) {
                    baudUsed = baudList[b];
                    connected = 1;
                    printf("  [命中] 写读配对成功（回读 = %02X）——波特率 %d，"
                           "接续全 API 测试\n", got.m_bytes[0], baudUsed);
                } else {
                    printf("  [A1'] write 已发、readRelays 无应答\n");
                }
                /* 关回继电器 */
                (void)XCanIoModule_writeRelays8(io, 0x00u, 500);
                pumpMs(150);
            }
        }
        if (!connected) {
            /* 写继电器探针：总线上若有模块会物理咔嗒一声（不可程序判定，
             * 供现场听声辨波特率）；随后立即关回 */
            (void)XCanIoModule_writeRelays8(io, 0x01u, 500);
            pumpMs(250);
            (void)XCanIoModule_writeRelays8(io, 0x00u, 500);
            pumpMs(250);
            /* 总线诊断：TEC 持续增长 = 帧已上总线但无节点应答（模块侧
             * 波特率/未供电/未接线）；TEC 恒 0 = 帧未离开放大器 */
            {
                XCanStatus st;
                memset(&st, 0xFFu, sizeof(st));
                if (dev->m_nativeFd != XFD_INVALID &&
                    XDeviceCan_getStatus(dev->m_nativeFd, &st)) {
                    printf("  [总线诊断] state=%d TEC=%lu REC=%lu "
                           "txPending=%lu rxPending=%lu\n",
                           (int)st.m_state,
                           (unsigned long)st.m_transmitErrorCount,
                           (unsigned long)st.m_receiveErrorCount,
                           (unsigned long)st.m_txPending,
                           (unsigned long)st.m_rxPending);
                }
            }
            XClassDelete(io);
            io = NULL;
            XCanBusDevice_disconnectDevice(dev);
            XCanBusDevice_deleteLater((XObject*)dev);
            dev = NULL;
            pumpMs(300);
        }
    }
    if (!connected) {
        /* ==== [A2] 采样点扫描（原生门面，500k/250k × 87.5/80/75‰）：
         * 部分廉价 CAN 模块控制器对采样点敏感，87.5% 固定点可能兼容不了 ==== */
        {
            static const int spList[3] = { 875, 800, 750 };
            static const int spBaud[2] = { 500000, 250000 };
            int si, sb;
            for (sb = 0; sb < 2; ++sb) {
                for (si = 0; si < 3; ++si) {
                    XCanFrame tx = XCAN_FRAME_INIT;
                    XCanFrame rx;
                    XCanIoResult rr;
                    int r;
                    XFd sfd;
                    int src = 0;
                    {
                        XDeviceCanOpenOptions so;
                        XDeviceCanOpenOptions_init(&so);
                        so.m_bitrate = (uint32_t)spBaud[sb];
                        so.m_samplePointPermille = (uint32_t)spList[si];
                        so.m_mode = XCanMode_Normal;
                        sfd = XDeviceCan_open(&so, &src);
                    }
                    if (sfd == XFD_INVALID) {
                        printf("[A2] %d bps @ %d‰ open 失败 err=%d\n",
                               spBaud[sb], spList[si], src);
                        continue;
                    }
                    tx.m_id = (0x04u << 8) | foundAddr;
                    tx.m_idFormat = XCanIdFormat_Standard;
                    tx.m_type = XCanFrameType_Data;
                    tx.m_length = 8u;
                    tx.m_dlc = 8u;
                    tx.m_data[0] = 0xA1u;
                    rr = XDeviceCan_send(sfd, &tx, 500);
                    if (rr != XCanIoResult_Success) {
                        printf("[A2] %d bps @ %d‰ send => %d\n",
                               spBaud[sb], spList[si], (int)rr);
                        XDeviceCan_canClose(sfd);
                        continue;
                    }
                    for (r = 0; r < 20; ++r) {
                        rr = XDeviceCan_receive(sfd, &rx, 150);
                        if (rr == XCanIoResult_Success &&
                            rx.m_id == tx.m_id && rx.m_data[0] == 0xA1u) {
                            printf("  [A2 命中] %d bps @ %d‰ 模块应答（地址 %u）——"
                                   "采样点是兼容性根因！\n",
                                   spBaud[sb], spList[si], (unsigned)rx.m_data[1]);
                            break;
                        }
                    }
                    XDeviceCan_canClose(sfd);
                    printf("[A2] %d bps @ %d‰ 无应答\n", spBaud[sb], spList[si]);
                    pumpMs(300);
                }
            }
        }

        /* ==== [A3] 地址扫描（250k/500k × 地址 1~20）：模块地址可能被改过
         * （掉电保存），只探地址 1 会漏。每地址带继电器咔嗒探针供听声定位 ==== */
        {
            static const int abBaud[2] = { 250000, 500000 };
            int ab, a3;
            for (ab = 0; ab < 2 && !connected; ++ab) {
                dev = XCanBusDevice_create();
                v = XVariant_create_uint32((uint32_t)abBaud[ab]);
                XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, v);
                XClassDelete(v);
                if (!XCanBusDevice_connectDevice(dev)) {
                    XCanBusDevice_deleteLater((XObject*)dev);
                    dev = NULL;
                    continue;
                }
                io = XCanIoModule_create(dev, 1u);
                XObject_connect((XObject*)io,
                                XSignal(XCanIoModule_relayStateChanged_signal),
                                (XObject*)io, onRelay, XConnectionType_Auto);
                XObject_connect((XObject*)io,
                                XSignal(XCanIoModule_inputStateChanged_signal),
                                (XObject*)io, onInput, XConnectionType_Auto);
                printf("[A3] 地址扫描 @ %d bps（地址 1~20，逐地址发读+写探针）...\n",
                       abBaud[ab]);
                for (a3 = 1; a3 <= 40 && !connected; ++a3) {
                    io->m_address = (uint8_t)a3;
                    if (XCanIoModule_readAddress(io, &addr, 300)) {
                        foundAddr = (uint8_t)a3;
                        baudUsed = abBaud[ab];
                        connected = 1;
                        printf("  [A3 命中] readAddress 应答：地址 %u @ %d bps\n",
                               a3, abBaud[ab]);
                        break;
                    }
                    /* 写探针：命中时继电器物理咔嗒（现场听声定位） */
                    (void)XCanIoModule_writeRelays8(io, 0x01u, 200);
                    pumpMs(120);
                    (void)XCanIoModule_writeRelays8(io, 0x00u, 200);
                    pumpMs(120);
                }
                if (!connected) {
                    XClassDelete(io);
                    io = NULL;
                    XCanBusDevice_disconnectDevice(dev);
                    XCanBusDevice_deleteLater((XObject*)dev);
                    dev = NULL;
                    pumpMs(300);
                }
            }
        }

        if (!connected) {
            /* ==== [A4] CANopen 探测：产品线同时支持裸 CAN 与 CANOpen 固件。
             * CANopen 节点对裸协议帧完全静默（与全部现象吻合）。发 SDO 快速
             * 读 0x1000（设备类型），节点 1~20 × 250k/500k，应答 COB=0x580+N ==== */
            static const int coBaud[2] = { 250000, 500000 };
            int cb, node;
            for (cb = 0; cb < 2; ++cb) {
                XCanFrame tx = XCAN_FRAME_INIT;
                XCanFrame rx;
                XCanIoResult rr;
                XFd sfd;
                int src = 0;
                {
                    XDeviceCanOpenOptions so;
                    XDeviceCanOpenOptions_init(&so);
                    so.m_bitrate = (uint32_t)coBaud[cb];
                    so.m_mode = XCanMode_Normal;
                    sfd = XDeviceCan_open(&so, &src);
                }
                if (sfd == XFD_INVALID) continue;
                printf("[A4] CANopen SDO 探测 @ %d bps（节点 1~20）...\n", coBaud[cb]);
                for (node = 1; node <= 20; ++node) {
                    int r;
                    tx.m_id = (uint32_t)(0x600u + node);
                    tx.m_idFormat = XCanIdFormat_Standard;
                    tx.m_type = XCanFrameType_Data;
                    tx.m_length = 8u;
                    tx.m_dlc = 8u;
                    tx.m_data[0] = 0x40u;   /* SDO 快速读请求 */
                    tx.m_data[1] = 0x00u;   /* index 0x1000 lo */
                    tx.m_data[2] = 0x10u;   /* index 0x1000 hi */
                    tx.m_data[3] = 0x00u;   /* subindex 0 */
                    tx.m_data[4] = 0u; tx.m_data[5] = 0u;
                    tx.m_data[6] = 0u; tx.m_data[7] = 0u;
                    rr = XDeviceCan_send(sfd, &tx, 200);
                    if (rr != XCanIoResult_Success) break;
                    for (r = 0; r < 8; ++r) {
                        rr = XDeviceCan_receive(sfd, &rx, 25);
                        if (rr == XCanIoResult_Success) {
                            if (rx.m_id == (uint32_t)(0x580u + node) &&
                                rx.m_length >= 4u) {
                                printf("  [A4 命中] CANopen 节点 %u @ %d bps！"
                                       "设备类型 0x%02X%02X%02X%02X——本模块是 "
                                       "CANopen 固件\n",
                                       node, coBaud[cb],
                                       rx.m_data[4], rx.m_data[3],
                                       rx.m_data[2], rx.m_data[1]);
                                XDeviceCan_canClose(sfd);
                                printf("\n=== 结论：请改用 XCanOpenMaster 驱动"
                                       "本模块（CANopen 一期栈已就绪）===\n");
                                return 3;
                            }
                            /* 其它帧（心跳 0x7xx 等）也报告 */
                            if (rx.m_id >= 0x700u && rx.m_id <= 0x77Fu)
                                printf("  [A4] 心跳帧 id=0x%lx（node=%u）\n",
                                       (unsigned long)rx.m_id,
                                       (unsigned)(rx.m_id - 0x700u));
                        }
                    }
                }
                XDeviceCan_canClose(sfd);
                printf("[A4] %d bps：节点 1~20 无 SDO 应答\n", coBaud[cb]);
                pumpMs(300);
            }
            printf("FAILED: 全波特率×全地址×CANopen 探测均无应答——排查：①模块"
                   "电源灯是否亮（DC 6~36V）②H/L 与 CANH/CANL③用中盛官方综合"
                   "测试系统交叉验证模块本体\n");
            return 2;
        }
        printf("\n[A3] 命中：地址 %u @ %d bps——接续全 API 测试\n",
               foundAddr, baudUsed);
    }
    printf("\n[A] 探活完成：地址 %u @ %d bps\n", foundAddr, baudUsed);

    /* ==== [B] readBaudCode：应与当前生效波特率交叉一致 ==== */
    printf("\n[B] readBaudCode...\n");
    {
        uint8_t code = 0u;
        API_CHECK(XCanIoModule_readBaudCode(io, &baudCode, 5000),
                  "readBaudCode 收到应答");
        printf("  模块波特率码 = 0x%02X（%s bps）\n",
               baudCode, baudText(baudCode));
        code = baudCode;
        (void)code;
    }

    /* ==== [C] 写路径验证：回写同值（无副作用，不需断电） ==== */
    printf("\n[C] 写路径（回写同值）...\n");
    API_CHECK(!XCanIoModule_writeAddress(io, 0u, 1000), "writeAddress(0) 越界拒");
    API_CHECK(!XCanIoModule_writeAddress(io, 256u, 1000), "writeAddress(256) 越界拒");
    API_CHECK(XCanIoModule_writeAddress(io, foundAddr, 1000),
              "writeAddress(回写同值) 发送成功");
    pumpMs(150);
    API_CHECK(XCanIoModule_writeBaudCode(io, baudCode, 1000),
              "writeBaudCode(回写同码) 发送成功");
    pumpMs(150);

    /* ==== [D] 继电器：逐路走灯 + 每路灯 readRelays 回读比对 ==== */
    printf("\n[D] 继电器逐路走灯（每路灯后回读模块真实状态）...\n");
    for (ch = 1u; ch <= 8u; ++ch) {
        uint8_t expectMask = (uint8_t)(1u << (ch - 1u));
        XCanIoBitmap_init(&bm);
        XCanIoBitmap_setChannel(&bm, ch, true);
        if (!XCanIoModule_writeRelays8(io, expectMask, 1000)) {
            API_CHECK(false, "writeRelays8 通道写失败");
            continue;
        }
        pumpMs(400);
        XCanIoBitmap_init(&got);
        if (XCanIoModule_readRelays(io, &got, 5000)) {
            char desc[96];
            snprintf(desc, sizeof(desc),
                     "通道 %u 吸合后回读 = %02X（期望 %02X）",
                     ch, got.m_bytes[0], expectMask);
            API_CHECK(got.m_bytes[0] == expectMask, desc);
        } else {
            API_CHECK(false, "readRelays 回读超时");
        }
        printf("  （继电器 %u 应处于吸合状态）\n", ch);
        pumpMs(300);
        XCanIoBitmap_setChannel(&bm, ch, false);
        (void)XCanIoModule_writeRelays8(io, (uint8_t)(got.m_bytes[0] & ~expectMask), 1000);
        pumpMs(150);
    }

    /* ==== [D2] 全开 1s → readRelays 全 FF → 全关 → 全 00 ==== */
    printf("\n[D2] 全开 1s → 回读断言 → 全关 → 回读断言...\n");
    XCanIoBitmap_init(&bm);
    for (ch = 1u; ch <= 8u; ++ch)
        XCanIoBitmap_setChannel(&bm, ch, true);
    API_CHECK(XCanIoModule_writeRelays(io, &bm, 1000), "全开发送成功");
    pumpMs(1000);
    XCanIoBitmap_init(&got);
    if (XCanIoModule_readRelays(io, &got, 5000))
        API_CHECK(got.m_bytes[0] == 0xFFu, "全开回读 = FF");
    else
        API_CHECK(false, "全开回读超时");
    printf("  （8 路继电器当前全部吸合）\n");
    pumpMs(800);
    allOff(io);
    XCanIoBitmap_init(&got);
    if (XCanIoModule_readRelays(io, &got, 5000))
        API_CHECK(got.m_bytes[0] == 0x00u, "全关回读 = 00");
    else
        API_CHECK(false, "全关回读超时");

    /* ==== [E] 输入：读 8 路实时状态 ==== */
    printf("\n[E] readInputs（如需验证输入，可在监听期间短接/断开输入端子）...\n");
    XCanIoBitmap_init(&got);
    if (XCanIoModule_readInputs(io, &got, 5000)) {
        int i;
        printf("  输入位图 = %02X：", got.m_bytes[0]);
        for (i = 0; i < 8; ++i)
            printf("IN%d=%d ", i + 1, (got.m_bytes[0] >> i) & 1u);
        printf("\n");
        API_CHECK(true, "readInputs 收到应答");
    } else {
        API_CHECK(false, "readInputs 超时");
    }

    /* ==== [F] 主动上传：100ms 间隔，窗口内制造状态变化（此类固件为
     * 状态变化触发推送，无变化不推）==== */
    printf("\n[F] writeUploadInterval(100ms) + 状态变化触发推送...\n");
    g_relaySig = 0;
    g_inputSig = 0;
    API_CHECK(XCanIoModule_writeUploadInterval(io, 100u, 1000),
              "writeUploadInterval(100) 发送成功");
    {
        int r;
        XCanIoBitmap_init(&bm);
        XCanIoBitmap_setChannel(&bm, 1u, true);
        (void)XCanIoModule_writeRelays(io, &bm, 1000);
        for (r = 0; r < 8; ++r)
            pumpMs(200);
        printf("  继电器1吸合后：relaySig=%d inputSig=%d\n",
               g_relaySig, g_inputSig);
        XCanIoBitmap_setChannel(&bm, 1u, false);
        (void)XCanIoModule_writeRelays(io, &bm, 1000);
        for (r = 0; r < 8; ++r)
            pumpMs(200);
        printf("  继电器1释放后：relaySig=%d inputSig=%d\n",
               g_relaySig, g_inputSig);
        API_CHECK(g_relaySig + g_inputSig > 0, "状态变化触发推送到达");
        API_CHECK(XCanIoModule_writeUploadInterval(io, 0u, 1000),
                  "writeUploadInterval(0) 关闭成功");
    }

    /* ==== [H] ListenOnly 真机（独立原生会话：收模块应答，不 ACK，快速关闭）==== */
    printf("\n[H] ListenOnly 真机（250k/750‰，原生门面）...\n");
    {
        XDeviceCanOpenOptions lo;
        XCanIoResult rr;
        int err2 = 0;
        int r2;
        int gotLo = 0;
        XDeviceCanOpenOptions_init(&lo);
        lo.m_bitrate = 250000u;
        lo.m_samplePointPermille = 750u;
        lo.m_mode = XCanMode_ListenOnly;
        {
            XFd lfd = XDeviceCan_open(&lo, &err2);
            XCanFrame qf = XCAN_FRAME_INIT;
            if (lfd == XFD_INVALID) {
                printf("  [跳过] ListenOnly 打开失败 err=%d\n", err2);
            } else {
                qf.m_id = (0x02u << 8) | 1u;
                qf.m_idFormat = XCanIdFormat_Standard;
                qf.m_type = XCanFrameType_Data;
                qf.m_length = 8u;
                qf.m_dlc = 8u;
                rr = XDeviceCan_send(lfd, &qf, 500);
                if (rr == XCanIoResult_Success) {
                    for (r2 = 0; r2 < 10 && !gotLo; ++r2) {
                        XCanFrame rf;
                        rr = XDeviceCan_receive(lfd, &rf, 150);
                        if (rr == XCanIoResult_Success) {
                            gotLo = 1;
                            printf("  [通过] ListenOnly 收到模块应答 id=0x%lx dlc=%u "
                                   "data[0]=%02X\n",
                                   (unsigned long)rf.m_id, (unsigned)rf.m_dlc,
                                   rf.m_length > 0 ? rf.m_data[0] : 0);
                        }
                    }
                    if (!gotLo) printf("  [失败] ListenOnly 未收到应答\n");
                } else {
                    printf("  [跳过] ListenOnly 发送返回 %d（ListenOnly 亦可发送）\n", (int)rr);
                }
                XDeviceCan_canClose(lfd);
                pumpMs(500);   /* 等模块的重发洪流消退 */
            }
        }
    }

    /* ==== [G] 清理 ==== */
    printf("\n[G] 清理：全关继电器 + 释放...\n");
    allOff(io);
    XCanIoBitmap_init(&bm);
    XCanIoBitmap_init(&got);
    XClassDelete(io);
    io = NULL;
    XCanBusDevice_disconnectDevice(dev);
    XCanBusDevice_deleteLater((XObject*)dev);
    dev = NULL;
    pumpMs(300);

    printf("\n=== 全 API 实机测评完成：通过 %d / 失败 %d ===\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
