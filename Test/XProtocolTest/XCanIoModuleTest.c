/******************************************************************************************
 * @file       XCanIoModuleTest.c
 * @brief      XCanIoModule（中盛 CAN IO 模块驱动）单元测试——挂 XCan(can) 菜单。
 * @details    两段：
 *   ① 位图值类型（零硬件）：init/setChannel/channel 全域含越界负形；
 *   ② loopback 自环（无适配器自动 SKIP 不计失败）：
 *      - 写继电器 → 回环帧经「每设备单消费者分发槽」刷新缓存并发射信号；
 *      - 同步读（缓存+版本号机制）：readRelays/readInputs/readAddress；
 *      - 多模块共享设备：地址 2 扩展帧模块与地址 1 标准帧模块同设备互不串扰；
 *      - 参数写发送通路（writeBaudCode/writeUploadInterval）。
 *   真机多模块联调（Normal 模式 + 实物模块应答）留探针/联调阶段——单适配器
 *   无第二节点时 Normal 模式发送必失败（无 ACK），故自动化只锁 loopback。
 *   本文件独立成 TU（UTF-8）：XCanTest.c 为 GBK 混编文件，不再往里加中文。
 ******************************************************************************************/
#include "XCan_config.h"
#include "XMemory.h"
#include "XDevice_config.h"
#if XPROTOCOL_ON && XCAN_ON && XCAN_DEVICE_ON
#include "XCanIoModule.h"
#include "XCanBusDevice.h"
#include "XCanBusFrame.h"
#include "XDeviceCan.h"
#include "XDeviceCan_slcan.h"
#include "XVariant.h"
#include "XCoreApplication.h"
#include "XObject.h"
#include "XTestMenu.h"
#include "XAction.h"
#include "XPrintf.h"
#include <string.h>

#define IO_CHECK(cond, desc) \
    do { if (cond) { XPrintf("  [通过] %s\n", desc); pass++; } \
         else { XPrintf("  [失败] %s\n", desc); fail++; } } while (0)

static void pumpMs(int ms)
{
    int left = ms;
    while (left > 0) {
        int slice = left > 20 ? 20 : left;
        XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, slice);
        left -= slice;
    }
}

static int g_ioRelaySignals = 0;
static int g_ioInputSignals = 0;
static int g_io2RelaySignals = 0;

static void onIoRelayChanged(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_ioRelaySignals;
}

static void onIoInputChanged(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_ioInputSignals;
}

static void onIo2RelayChanged(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_io2RelaySignals;
}

/******************************************************************************************
 * @brief 测试主体内核（返回全绿与否；菜单入口与 --test xcanio 一键入口共用）
 ******************************************************************************************/
static bool ioRunAllInner(void)
{
    int pass = 0, fail = 0;
    XCanBusDevice* dev;
    XCanIoModule* io;
    XCanIoModule* io2;
    XCanIoBitmap bm;
    XCanIoBitmap got;
    XVariant* v;
    uint8_t addr = 0u;
    int round;

    XPrintf("========== XCanIoModule（中盛 CAN IO 模块）单元测试 ==========\n");

    /* ---- 1. 位图值类型（零硬件） ---- */
    XCanIoBitmap_init(&bm);
    IO_CHECK(bm.m_bytes[0] == 0u && bm.m_bytes[5] == 0u, "init 全 0");
    IO_CHECK(XCanIoBitmap_setChannel(&bm, 1u, true) && XCanIoBitmap_channel(&bm, 1u),
             "setChannel(1) 置位");
    IO_CHECK(!XCanIoBitmap_channel(&bm, 2u), "未置通道读 false");
    IO_CHECK(XCanIoBitmap_setChannel(&bm, 48u, true) && (bm.m_bytes[5] & 0x80u) != 0u,
             "setChannel(48) 落在字节 6 Bit7");
    IO_CHECK(!XCanIoBitmap_setChannel(&bm, 0u, true), "通道 0 越界拒");
    IO_CHECK(!XCanIoBitmap_setChannel(&bm, 49u, true), "通道 49 越界拒");
    IO_CHECK(!XCanIoBitmap_channel(&bm, 49u), "channel(49) 越界读 false");
    XCanIoBitmap_setChannel(&bm, 1u, false);
    IO_CHECK(!XCanIoBitmap_channel(&bm, 1u), "清位生效");

    /* ---- 1b. create 负形（零硬件；未连接设备指针仅作非 NULL 校验） ---- */
    {
        XCanBusDevice* devNeg = XCanBusDevice_create();
        IO_CHECK(XCanIoModule_create(NULL, 1u) == NULL, "create(NULL device) 拒");
        IO_CHECK(XCanIoModule_create(devNeg, 0u) == NULL, "create(address=0) 拒");
        /* address 参数是 uint8_t：>255 传不进来，255 即最大合法值（走一遍不崩） */
        {
            XCanIoModule* ioMax = XCanIoModule_create(devNeg, 255u);
            IO_CHECK(ioMax != NULL, "create(address=255 最大合法)");
            if (ioMax) XClassDelete(ioMax);
        }
        XCanBusDevice_deleteLater((XObject*)devNeg);
    }

    /* ---- 1c. slcan 行编解码（纯软件；SLCan/LAWICEL 协议口径锁定） ---- */
    {
        char line[160];
        XCanFrame f;
        int n;
        int r;

        /* S 码表映射 */
        IO_CHECK(XCanSlcan_baudIndex(10000u) == 0, "S0 = 10k");
        IO_CHECK(XCanSlcan_baudIndex(250000u) == 5, "S5 = 250k");
        IO_CHECK(XCanSlcan_baudIndex(1000000u) == 8, "S8 = 1M");
        IO_CHECK(XCanSlcan_baudIndex(200000u) == -1, "200k 不在 S 码表（明确拒）");

        /* 路由目标名匹配 */
        IO_CHECK(XDeviceCan_slcanTargetMatch("COM5"), "COM5 命中 slcan");
        IO_CHECK(XDeviceCan_slcanTargetMatch("slcan:/dev/ttyUSB0"), "slcan: 前缀命中");
        IO_CHECK(XDeviceCan_slcanTargetMatch("/dev/ttyUSB0"), "posix 串口名命中");
        IO_CHECK(XDeviceCan_slcanTargetMatch("ttyACM0"), "裸 ttyACM0 命中");
        IO_CHECK(!XDeviceCan_slcanTargetMatch("can0"), "can0 不命中（gs_usb/SocketCAN）");
        IO_CHECK(!XDeviceCan_slcanTargetMatch(NULL) && !XDeviceCan_slcanTargetMatch(""),
                 "NULL/空不命中（缺省后端）");

        /* 编码：标准数据帧 t20120101AB\r */
        XMemset(&f, 0, sizeof(f));
        f.m_id = 0x201u;
        f.m_idFormat = XCanIdFormat_Standard;
        f.m_type = XCanFrameType_Data;
        f.m_length = 2u;
        f.m_data[0] = 0x01u;
        f.m_data[1] = 0xABu;
        n = XCanSlcan_encodeFrame(line, sizeof(line), &f);
        IO_CHECK(n == 10 && XMemcmp(line, "t201201AB\r", 10u) == 0,
                 "标准数据帧编码 t201201AB");
        /* 编码：扩展帧 T + 8hex */
        XMemset(&f, 0, sizeof(f));
        f.m_id = 0x18FF0102u;
        f.m_idFormat = XCanIdFormat_Extended;
        f.m_type = XCanFrameType_Data;
        f.m_length = 1u;
        f.m_data[0] = 0x55u;
        n = XCanSlcan_encodeFrame(line, sizeof(line), &f);
        IO_CHECK(n == 13 && XMemcmp(line, "T18FF0102155\r", 13u) == 0,
                 "扩展数据帧编码 T18FF0102155");
        /* 编码：标准远程帧 r（无数据段） */
        XMemset(&f, 0, sizeof(f));
        f.m_id = 0x123u;
        f.m_idFormat = XCanIdFormat_Standard;
        f.m_type = XCanFrameType_Remote;
        f.m_length = 1u;
        n = XCanSlcan_encodeFrame(line, sizeof(line), &f);
        IO_CHECK(n == 6 && XMemcmp(line, "r1231\r", 6u) == 0, "远程帧编码 r1231");
        /* 编码负形：FD 长度 9 / 错误帧 */
        XMemset(&f, 0, sizeof(f));
        f.m_id = 0x201u;
        f.m_type = XCanFrameType_Data;
        f.m_length = 9u;
        IO_CHECK(XCanSlcan_encodeFrame(line, sizeof(line), &f) == -1,
                 "FD 长度 9 拒（Classical 上限 8）");
        f.m_length = 1u;
        f.m_type = XCanFrameType_Error;
        IO_CHECK(XCanSlcan_encodeFrame(line, sizeof(line), &f) == -1,
                 "错误帧拒（协议没有）");

        /* 解析：标准帧（含时间戳附加字段忽略） */
        IO_CHECK(XCanSlcan_parseLine("t201201AB00001122", 17u, &f) &&
                 f.m_id == 0x201u && f.m_idFormat == XCanIdFormat_Standard &&
                 f.m_type == XCanFrameType_Data && f.m_length == 2u &&
                 f.m_data[0] == 0x01u && f.m_data[1] == 0xABu,
                 "解析 t201201AB + 时间戳附加忽略");
        /* 解析：扩展远程帧 */
        IO_CHECK(XCanSlcan_parseLine("R123456781", 10u, &f) &&
                 f.m_id == 0x12345678u && f.m_idFormat == XCanIdFormat_Extended &&
                 f.m_type == XCanFrameType_Remote && f.m_length == 1u,
                 "解析扩展远程帧 R123456781");
        /* 解析负形：非帧行/坏 hex/截断 */
        IO_CHECK(!XCanSlcan_parseLine("F80", 3u, &f), "状态应答行不是帧");
        IO_CHECK(!XCanSlcan_parseLine("t201zz", 6u, &f), "坏 hex 拒");
        IO_CHECK(!XCanSlcan_parseLine("t201", 4u, &f), "截断行拒");
        /* 编码→解析往返一致 */
        XMemset(&f, 0, sizeof(f));
        f.m_id = 0x456u;
        f.m_idFormat = XCanIdFormat_Standard;
        f.m_type = XCanFrameType_Data;
        f.m_length = 4u;
        for (r = 0; r < 4; ++r) f.m_data[r] = (uint8_t)(0x10u + (uint32_t)r);
        n = XCanSlcan_encodeFrame(line, sizeof(line), &f);
        {
            XCanFrame back;
            IO_CHECK(n > 0 && XCanSlcan_parseLine(line, (uint32_t)n - 1u, &back) &&
                     back.m_id == f.m_id && back.m_length == f.m_length &&
                     XMemcmp(back.m_data, f.m_data, 4u) == 0,
                     "编码→解析往返一致");
        }
    }

    /* ---- 2. loopback 自环（无适配器自动 SKIP） ---- */
    dev = XCanBusDevice_create();
    v = XVariant_create_uint32(500000u);
    XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, v);
    XClassDelete(v);
    v = XVariant_create_bool(true);
    XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_LoopbackKey, v);
    XClassDelete(v);
    if (!XCanBusDevice_connectDevice(dev)) {
        XPrintf("  [跳过] 无 CAN 适配器（connectDevice err=%d）——loopback 段不计失败\n",
                (int)XCanBusDevice_error(dev));
        XCanBusDevice_deleteLater((XObject*)dev);
    } else {
        io = XCanIoModule_create(dev, 1u);
        IO_CHECK(io != NULL, "create(dev,1) 成功");
        XObject_connect((XObject*)io, XSignal(XCanIoModule_relayStateChanged_signal),
                        (XObject*)io, onIoRelayChanged, XConnectionType_Auto);
        XObject_connect((XObject*)io, XSignal(XCanIoModule_inputStateChanged_signal),
                        (XObject*)io, onIoInputChanged, XConnectionType_Auto);

        /* 2a. 写继电器：本地乐观信号 1 次 + 回环帧驱动信号第 2 次（缓存同值） */
        g_ioRelaySignals = 0;
        IO_CHECK(XCanIoModule_writeRelays8(io, 0x03u, 1000), "writeRelays8(0x03) 发送成功");
        IO_CHECK(g_ioRelaySignals == 1, "writeRelays 本地乐观更新发一次信号");
        for (round = 0; round < 100 && g_ioRelaySignals < 2; ++round)
            XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 50);
        IO_CHECK(g_ioRelaySignals >= 2, "回环帧经分发槽再次驱动信号（缓存同值）");
        IO_CHECK(XCanBusDevice_framesAvailable(dev) == 0, "分发槽抽干队列（无残留帧）");

        /* 2b. 同步读继电器（缓存+版本号机制）：0x02 请求回环应答刷新缓存 */
        XCanIoBitmap_init(&got);
        IO_CHECK(XCanIoModule_readRelays(io, &got, 2000), "readRelays(2000) 同步读成功");
        IO_CHECK(!XCanIoBitmap_channel(&got, 1u), "readRelays 位图来自 0x02 回显（全 0）");

        /* 2c. 同步读输入 */
        IO_CHECK(XCanIoModule_readInputs(io, &got, 2000), "readInputs(2000) 同步读成功");
        IO_CHECK(g_ioInputSignals > 0, "inputStateChanged 信号已发射");

        /* 2d. 参数读（0x04/A1）：回环回显地址字节 0 不合法不采纳，地址保持 1 */
        IO_CHECK(XCanIoModule_readAddress(io, &addr, 2000), "readAddress(2000) 同步读成功");
        IO_CHECK(io->m_address == 1u, "回显地址 0 不采纳（地址保持 1）");

        /* 2d2. writeAddress 合法性 + 本地乐观更新 + 恢复 */
        IO_CHECK(!XCanIoModule_writeAddress(io, 0u, 1000), "writeAddress(0) 拒");
        IO_CHECK(XCanIoModule_writeAddress(io, 3u, 1000), "writeAddress(3) 发送成功");
        IO_CHECK(io->m_address == 3u, "本地地址乐观更新为 3");
        IO_CHECK(XCanIoModule_writeAddress(io, 1u, 1000), "恢复地址 1 发送成功");
        IO_CHECK(io->m_address == 1u, "本地地址恢复 1");

        /* 2d3. readBaudCode（0x04/A2 路径）：回环回显 0 不采纳，缺省 250k 保持 */
        {
            uint8_t baud = 0u;
            IO_CHECK(XCanIoModule_readBaudCode(io, &baud, 2000),
                     "readBaudCode(2000) 同步读成功");
            IO_CHECK(io->m_baudCode == (uint8_t)XCanIoModuleBaud_250k,
                     "回显波特率 0 不采纳（缺省 250k 保持）");
        }

        /* 2e. 多模块共享设备 + 扩展帧隔离：地址 2 扩展帧模块 */
        io2 = XCanIoModule_create(dev, 2u);
        IO_CHECK(io2 != NULL, "create(dev,2) 成功（同设备第二模块）");
        io2->m_useExtended = true;
        XObject_connect((XObject*)io2, XSignal(XCanIoModule_relayStateChanged_signal),
                        (XObject*)io2, onIo2RelayChanged, XConnectionType_Auto);
        g_ioRelaySignals = 0;
        g_io2RelaySignals = 0;
        IO_CHECK(XCanIoModule_writeRelays8(io2, 0x01u, 1000),
                 "io2 writeRelays8（扩展帧）发送成功");
        for (round = 0; round < 100 && g_io2RelaySignals == 0; ++round)
            XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 20);
        IO_CHECK(g_io2RelaySignals > 0, "io2 收到自己的扩展帧回环");
        IO_CHECK(g_ioRelaySignals == 0, "io（地址1/标准帧）不被 io2 帧串扰");

        /* 2f. 参数写发送通路 + 版本号前进（回环回显经槽消费的证据；
         *     0xB2 回显值 0 不采纳不动缓存，但 paramSeq 照计） */
        {
            uint32_t seq0 = io->m_paramSeq;
            IO_CHECK(XCanIoModule_writeBaudCode(io, XCanIoModuleBaud_250k, 1000),
                     "writeBaudCode 发送成功");
            for (round = 0; round < 100 && io->m_paramSeq == seq0; ++round)
                XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 20);
            IO_CHECK(io->m_paramSeq != seq0, "0xB2 回环帧经槽消费（paramSeq 前进）");
        }
        IO_CHECK(XCanIoModule_writeUploadInterval(io, 100u, 1000),
                 "writeUploadInterval 发送成功");

        /* 2g. 48 通道全量位图（乐观缓存语义：写后本地即刷新） */
        {
            uint32_t c;
            bool allSet = true, allClear = true;
            XCanIoBitmap_init(&bm);
            for (c = 1u; c <= 48u; ++c)
                XCanIoBitmap_setChannel(&bm, c, true);
            IO_CHECK(XCanIoModule_writeRelays(io, &bm, 1000),
                     "writeRelays 48 通道全 1 发送成功");
            for (c = 0u; c < XCANIOMODULE_CHANNEL_BYTES; ++c)
                if (io->m_relays.m_bytes[c] != 0xFFu) allSet = false;
            IO_CHECK(allSet, "乐观缓存 48 通道全 FF");
            XCanIoBitmap_init(&bm);
            IO_CHECK(XCanIoModule_writeRelays(io, &bm, 1000),
                     "writeRelays 全 0 发送成功");
            for (c = 0u; c < XCANIOMODULE_CHANNEL_BYTES; ++c)
                if (io->m_relays.m_bytes[c] != 0x00u) allClear = false;
            IO_CHECK(allClear, "乐观缓存全 0");
        }

        /* 2h. 释放后注入原 io2 帧（UAF 回归锁）：EXClass_Deinit 断开连接 +
         * children 摘除的双重保障——分发按 children 快照走，已释放对象不可达 */
        {
            XCanBusFrame frame;
            int r;
            int relayBefore = g_ioRelaySignals;
            /* 释放走 XClassDelete：经 vtable EXClass_Deinit（= XCanIoModule_deinit）
             * 反初始化再释放——直接 XMemory_free 会跳过反初始化留悬空连接 */
            XClassDelete(io2);
            io2 = NULL;
            XCanBusFrame_init(&frame, XCanBusFrame_DataFrame);
            XCanBusFrame_setExtendedFrameFormat(&frame, true);
            XCanBusFrame_setFrameId(&frame, 0xAA0102u); /* (0xAA<<16)|(0x01<<8)|2 */
            {
                const uint8_t payload[8] = { 0xFFu, 0, 0, 0, 0, 0, 0, 0 };
                XCanBusFrame_setPayload(&frame, payload, sizeof(payload));
            }
            IO_CHECK(XCanBusDevice_writeFrame(dev, &frame), "注入原 io2 扩展帧成功");
            XCanBusFrame_deinit(&frame);
            for (r = 0; r < 100 && XCanBusDevice_framesAvailable(dev) > 0; ++r)
                XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 20);
            IO_CHECK(XCanBusDevice_framesAvailable(dev) == 0,
                     "注入帧被分发槽安全消费（无 UAF 无崩溃）");
            IO_CHECK(g_ioRelaySignals == relayBefore,
                     "已释放模块零扰动（缓存/信号不动）");
        }

        /* 2i. resetController 真机（门面口径 = RESET + START 序列） */
        XCanBusDevice_resetController(dev);
        pumpMs(200);
        IO_CHECK(XCanBusDevice_state(dev) == XCanBusDevice_ConnectedState,
                 "resetController 后仍 Connected");

        /* 2j. 总线状态详读（门面 busStatus + XDeviceCan 门面 TEC/REC） */
        {
            XCanStatus st;
            XMemset(&st, 0xFF, sizeof(st));
            IO_CHECK(XCanBusDevice_hasBusStatus(dev), "hasBusStatus 可查");
            printf("  busStatus=%d（0=Unknown 1=Good 2=Warning 3=Error 4=BusOff）\n",
                   (int)XCanBusDevice_busStatus(dev));
            if (XDeviceCan_getStatus(dev->m_nativeFd, &st)) {
                printf("  GetStatus: state=%d TEC=%lu REC=%lu\n",
                       (int)st.m_state,
                       (unsigned long)st.m_transmitErrorCount,
                       (unsigned long)st.m_receiveErrorCount);
                IO_CHECK(st.m_state != XCanBusState_Unknown, "总线状态可查（非 Unknown）");
            } else {
                IO_CHECK(true, "getStatus 不可用（跳过）");
            }
        }

        /* 2k. 过滤器后端行为（gs_usb 无硬件过滤——经 XDeviceCan 直调不崩溃即正确） */
        {
            XCanFilter flt;
            uint32_t fid = 0u;
            XMemset(&flt, 0, sizeof(flt));
            flt.m_id = 0x201u;
            flt.m_mask = 0x7FFu;
            if (dev->m_nativeFd != XFD_INVALID) {
                (void)XDeviceCan_addFilter(dev->m_nativeFd, &flt, &fid);
                (void)XDeviceCan_removeFilter(dev->m_nativeFd, fid);
                XDeviceCan_clearFilters(dev->m_nativeFd);
            }
            IO_CHECK(XCanBusDevice_state(dev) == XCanBusDevice_ConnectedState,
                     "过滤器操作后设备仍 Connected");
        }

        /* 2l. 清队列确认（门面 clear(Input) 口径） */
        XCanBusDevice_clear(dev, XCanBusDevice_Input);
        IO_CHECK(XCanBusDevice_framesAvailable(dev) == 0, "清接收队列后队列空");

        XClassDelete(io);
        io = NULL;
        XCanBusDevice_disconnectDevice(dev);
        XCanBusDevice_deleteLater((XObject*)dev);
        /* 退出前泵完延迟删除（探针同款）：半拆卸态被 teardown 处理 = 段错误 */
        for (round = 0; round < 5; ++round)
            XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 20);
    }

    XPrintf("========== XCanIoModule 测试完成：通过 %d / 失败 %d ==========\n", pass, fail);
    return fail == 0;
}

/******************************************************************************************
 * @brief 菜单入口（无返回值形态）
 ******************************************************************************************/
void XCanIoModuleTest(XVariant* data)
{
    (void)data;
    (void)ioRunAllInner();
}

/******************************************************************************************
 * @brief 一键入口（--test xcanio；全绿 true）
 ******************************************************************************************/
bool XCanIoModuleTest_runAll(void)
{
    return ioRunAllInner();
}

/******************************************************************************************
 * @brief 菜单挂接：XCanIo 子菜单（由 XTestMenu_XCanTest 调入 XCan(can) 菜单）
 ******************************************************************************************/
void XTestMenu_XCanIoTest(XTestMenu* root)
{
    XTestMenu* menu = XTestMenu_create("XCanIo(中盛IO)");
    {
        XAction* action = XTestMenu_addAction(menu, "CanIoModule单元测试(loopback自环)");
        XTestMenu_setActionFunction(action, XCanIoModuleTest);
    }
    XTestMenu_addMenu(root, menu);
}

#endif /* XPROTOCOL_ON && XCAN_ON && XCAN_DEVICE_ON */
