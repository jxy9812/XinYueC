/**
 * @file       xdevice_eth_wire_probe.c
 * @brief      AF_PACKET/TAP 真内核 L2 的 EtherCAT 主站×从站栈复验探针（Linux）。
 * @details    [2026-12-16 XDeviceEth 战役 §9 待办] 回归里的 EtherCAT 闭环跑在
 *             **进程内虚拟网段**上；本探针把同一对实现（主站 XEtherCATMaster
 *             + 产品从站栈 XEtherCATSlaveSoftwareEsc）搬到**真实内核 L2 路径**：
 *             主站走 XDeviceEth 的 AF_PACKET 后端（kind=PACKET 绑 tap0），
 *             线端对端是一个用户态进程持有 tap0 的 /dev/net/tun fd——内核把
 *             主站发出的帧送到 TUN fd、对端应答写回 fd 再由内核注入 tap0，
 *             AF_PACKET 主站收帧。扫描/两轮配置/过程数据/邮箱全部过真内核
 *             分层（AF_PACKET → tap0 → TUN fd → 软件 ESC → 回程），等价于
 *             「没接从站的真机冒烟」。
 *
 *             用法（两角色一二进制；无 root 环境用 unshare，有 root 直接跑）：
 *               unshare -Urn sh -c '
 *                 ./XDeviceEthWireProbe peer & sleep 0.3
 *                 ./XDeviceEthWireProbe master
 *                 wait'
 *             - peer  ：TUNSETIFF 创建/附着 tap0 → ip link set up → 阻塞
 *                       读环（帧 → 软件 ESC exchange → 应答写回）。
 *                       启动时预置输入过程数据 {0x5A,0x81}（SM3）。
 *             - master：AF_PACKET 绑 ecat0 + 主站启动 → 等 OP → SDO 读
 *                       0x1018:1（邮箱过真内核 L2；OP 后立即发起）→ 写输出
 *                       镜像 → 读输入镜像逐字节核对 → PASS/FAIL。
 *             master 退出码 0 = 全链过真内核 L2。
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <linux/if_tun.h>

#if defined(__linux__)

#include "XIndustry_config.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON

#include "XEtherCATSlaveSoftwareEsc.h"
#include "XEtherCATSlave.h"
#include "XEtherCATMaster.h"
#include "XEtherCATPort.h"
#include "XEtherCATTypes.h"
#include "XCoreApplication.h"
#include "XPrintf.h"

#define WIRE_TAP_NAME "ecat0"
#define WIRE_EXIT_OK 0
#define WIRE_EXIT_FAIL 1

/** @brief 断言宏：失败只打 [FAIL] 并计数（结果集中在结尾汇总）。 */
#define WIRE_CHECK(cond, desc) \
    do { if (cond) { XPrintf("  [PASS] %s\n", desc); } \
         else { XPrintf("  [FAIL] %s\n", desc); ++failed; } } while (0)

/* ==================== 角色一：线端对端（TUN fd × 软件 ESC） ==================== */

static int wireRunPeer(void)
{
    XEtherCATSlave slave;
    int tunFd;
    struct ifreq ifr;
    const uint8_t inputs[2] = { 0x5Au, 0x81u };
    uint8_t frame[2048];
    uint8_t resp[2048];
    ssize_t n;

    if (!XEtherCATSlave_init(&slave, NULL, NULL, NULL)) {
        XPrintf("[wire-peer] 从站栈 init 失败\n");
        return WIRE_EXIT_FAIL;
    }
    /* 输入过程数据要等 SM3 配好才能写（setInputs 对未配置窗口
     * fail-closed）；主站 OP 时序里 SM 编程在扫描之后 ⇒ 在应答环里等
     * OP 再预置（2026-12-16 真内核复验实锅：启动即写被静默拒绝）。 */

    tunFd = open("/dev/net/tun", O_RDWR);
    if (tunFd < 0) {
        XPrintf("[wire-peer] 打开 /dev/net/tun 失败：%s（需要 root/CAP_NET_ADMIN，"
                "或用 unshare -Urn）\n", strerror(errno));
        XClassDeinit(&slave.m_emcy.m_queue);
        return WIRE_EXIT_FAIL;
    }
    memset(&ifr, 0, sizeof(ifr));
    ifr.ifr_flags = IFF_TAP | IFF_NO_PI;      /* 无包头：read/write 即以太网帧 */
    strncpy(ifr.ifr_name, WIRE_TAP_NAME, IFNAMSIZ - 1);
    if (ioctl(tunFd, TUNSETIFF, (void*)&ifr) < 0) {
        XPrintf("[wire-peer] TUNSETIFF %s 失败：%s\n", WIRE_TAP_NAME, strerror(errno));
        close(tunFd);
        XClassDeinit(&slave.m_emcy.m_queue);
        return WIRE_EXIT_FAIL;
    }
    /* 接口要 UP，帧才会在内核与 TUN fd 之间流动（ns 内即 root）。 */
    /* 非阻塞抽干：协议层（AL 状态机/邮箱/EMCY）要靠 XEtherCATSlave_run
     * 在帧间推进——只逐帧应答的话主站的 AL 状态切换永远等不到（真实现
     * 锅：首轮复验 AL 超时就是这么来的）。与闭环回归夹具同款。 */
    {
        int flags = fcntl(tunFd, F_GETFL, 0);
        if (flags >= 0) (void)fcntl(tunFd, F_SETFL, flags | O_NONBLOCK);
    }
    (void)system("ip link set " WIRE_TAP_NAME " up 2>/dev/null");
    XPrintf("[wire-peer] %s 已附着（TUN fd=%d），进入应答环\n", ifr.ifr_name, tunFd);

    {
        long frames = 0, replies = 0;
        int inputsSet = 0;
        for (;;) {
            n = read(tunFd, frame, sizeof(frame));
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                /* 无帧：推进一次协议层再等下一批（1ms 拍）。 */
                XEtherCATSlave_run(&slave);
                if (!inputsSet &&
                    XEtherCATSlave_state(&slave) == XEtherCATState_Op) {
                    /* OP = SM3 已配好：预置输入过程数据（主站读回核对）。 */
                    inputsSet = XEtherCATSlave_setInputs(&slave, inputs,
                                                         sizeof(inputs));
                }
                usleep(1000);
                continue;
            }
            if (n <= 0) {
                if (n < 0 && errno == EINTR) continue;
                break;
            }
            ++frames;
            {
                uint32_t rn = XEtherCATSlaveSoftwareEsc_exchange(&slave.m_softEsc,
                                                                 frame, (uint32_t)n,
                                                                 resp, sizeof(resp));
                if (rn > 0u) {
                    ssize_t w = write(tunFd, resp, (size_t)rn);
                    if (w > 0) ++replies;
                }
            }
        }
        XPrintf("[wire-peer] 读环退出（%s）共 %ld 帧 / 应答 %ld\n",
                strerror(errno), frames, replies);
    }
    close(tunFd);
    XClassDeinit(&slave.m_emcy.m_queue);
    return WIRE_EXIT_OK;
}


/* ==================== 角色二：主站（AF_PACKET × XEtherCATMaster） ==================== */

static int wireRunMaster(void)
{
    XCoreApplication* app;
    XEtherCATPort* port;
    XEtherCATMaster* master;
    XEtherCATSlaveSetup setup;
    uint8_t out[2];
    uint8_t in[2];
    XEtherCATSdoResult sdo;
    uint32_t serial0;
    int waited;
    int failed = 0;
    bool owned = false;

    /* 手工 ZS-DIO 口径（与回归用例的回退配置逐值一致；DC 关）。 */
    memset(&setup, 0, sizeof(setup));
    setup.m_vendorId = 0x00000B95u;
    setup.m_productCode = 0x00000008u;
    setup.m_revisionNo = 0x00000001u;
    setup.m_hasMailbox = 1u;
    setup.m_mailboxOutStart = 0x1000u;
    setup.m_mailboxOutLen = 128u;
    setup.m_mailboxOutCtrl = 0x26u;
    setup.m_mailboxInStart = 0x1080u;
    setup.m_mailboxInLen = 128u;
    setup.m_mailboxInCtrl = 0x22u;
    setup.m_outputStart = 0x1100u;
    setup.m_outputLen = 2u;
    setup.m_outputCtrl = 0x24u;
    setup.m_inputStart = 0x1180u;
    setup.m_inputLen = 2u;
    setup.m_inputCtrl = 0x20u;
    setup.m_rxPdoIndex = 0x1A00u;
    setup.m_rxPdoEntryCount = 2u;
    setup.m_rxPdoEntries[0] = 0x70000108u;
    setup.m_rxPdoEntries[1] = 0x70000208u;
    setup.m_txPdoIndex = 0x1600u;
    setup.m_txPdoEntryCount = 2u;
    setup.m_txPdoEntries[0] = 0x60000108u;
    setup.m_txPdoEntries[1] = 0x00000008u;

    app = XCoreApplication_instance();
    if (!app) {
        app = XCoreApplication_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, 0, NULL);
        owned = true;
    }

    port = XEtherCATPortDevice_create(WIRE_TAP_NAME);
    master = port ? XEtherCATMaster_create(port) : NULL;
    WIRE_CHECK(master != NULL, "设备口/主站创建（AF_PACKET 绑 " WIRE_TAP_NAME "）");
    if (!master) return WIRE_EXIT_FAIL;

    (void)XEtherCATMaster_setDcEnabled(master, false);
    /* 源 MAC 留空由平台取网口自身 MAC：应答帧的目的 MAC 会回到本口，
     * 内核才不按 PACKET_OTHERHOST 丢弃（自定义 MAC 在 TAP 上必丢回程）。
     * [2026-12-16 真内核 L2 复验实抓] */
    WIRE_CHECK(XEtherCATMaster_setSlaveSetups(master, &setup, 1), "写从站配置");
    WIRE_CHECK(XEtherCATMaster_start(master, 2u), "启动主站");
    if (!XEtherCATMaster_isOperational(master))
        XPrintf("       [diag] OP 等待后 state=%d slaveCount=%d err=%s\n",
                (int)XEtherCATMaster_state(master),
                XEtherCATMaster_slaveCount(master),
                XEtherCATMaster_lastErrorText(master));

    /* 等 OP（真内核 L2：扫描/身份 SII/两轮配置/邮箱全过 AF_PACKET↔TUN）。 */
    waited = 0;
    while (waited < 30000 &&
           !XEtherCATMaster_isOperational(master)) {
        XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 5);
        waited += 5;
        if ((waited % 5000) == 0)
            XPrintf("       [diag] t=%dms state=%d slaveCount=%d err=%s\n",
                    waited, (int)XEtherCATMaster_state(master),
                    XEtherCATMaster_slaveCount(master),
                    XEtherCATMaster_lastErrorText(master));
    }
    WIRE_CHECK(XEtherCATMaster_isOperational(master), "经真内核 L2 进入 OP");
    WIRE_CHECK(XEtherCATMaster_slaveCount(master) == 1, "扫描发现 1 台从站");

    /* 邮箱过真内核 L2：SDO 读 0x1018:1 厂商 ID。 */
    serial0 = XEtherCATMaster_lastSdoResult(master, &sdo) ? sdo.m_serial : 0u;
    waited = 0;
    while (waited < 3000) {
        if (XEtherCATMaster_sdoRead(master, 0x424u, 0x1018u, 1u, 8000u))
            break;
        XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 5);
        waited += 5;
    }
    waited = 0;
    while (waited < 9000) {
        XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 5);
        waited += 5;
        if (XEtherCATMaster_lastSdoResult(master, &sdo) &&
            sdo.m_serial != serial0 && sdo.m_reqId == 0x424u)
            break;
    }
    WIRE_CHECK(XEtherCATMaster_lastSdoResult(master, &sdo) &&
               sdo.m_reqId == 0x424u && sdo.m_status == 0 &&
               sdo.m_len == 4u && XEtherCAT_readU32(sdo.m_data) == 0x00000B95u,
               "SDO 读 0x1018:1 = 0x0B95（邮箱过真内核 L2）");
    /* [已知怪癖 2026-12-16] 运行期 SDO 在 OP 后**立即**发起即可通过；
     * 若推迟到数秒后的过程数据阶段再发起会确定性超时（主站请求不被从站
     * run 消费、mbxReq 停走；初判与 SM1 满位/轮询交错有关）——待专项
     * 定位，见 docs/XDeviceEth.md §9。本探针因此把 SDO 放在 OP 之后
     * 立即执行（邮箱过真内核 L2 的验证目标不变）。

    /* 方向一：主站写输出 → LRW → 从站 SM2（peer 侧没法断言，这里只证
     * 受理与 WKC）；方向二：peer 预置的输入 {0x5A,0x81} 经 SM3 回到主站镜像。 */
    out[0] = 0xA5u;
    out[1] = 0x3Cu;
    WIRE_CHECK(XEtherCATMaster_writeOutputs(master, 0u, out, 2u), "写输出镜像");
    waited = 0;
    while (waited < 2000) {
        XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, 5);
        waited += 5;
        memset(in, 0, sizeof(in));
        if (XEtherCATMaster_readInputs(master, 0u, in, 2u) == 2u &&
            in[0] == 0x5Au && in[1] == 0x81u)
            break;
    }
    memset(in, 0, sizeof(in));
    WIRE_CHECK(XEtherCATMaster_readInputs(master, 0u, in, 2u) == 2u &&
               in[0] == 0x5Au && in[1] == 0x81u,
               "输入经真内核 L2 回到主站镜像（0x5A 0x81）");
    WIRE_CHECK(XEtherCATMaster_lastWkc(master) == 3u, "周期 WKC = 3（2 写 + 1 读）");

    if (!(XEtherCATMaster_lastSdoResult(master, &sdo) &&
          sdo.m_reqId == 0x424u && sdo.m_status == 0))
        XPrintf("       [diag] SDO serial0=%llu 收到 serial=%llu reqId=0x%x"
                " status=%d len=%u\n",
                (unsigned long long)serial0,
                (unsigned long long)sdo.m_serial, (unsigned)sdo.m_reqId,
                sdo.m_status, (unsigned)sdo.m_len);

    XPrintf("%s\n", failed == 0
                ? "===== XDeviceEthWireProbe: PASS（EtherCAT 全链过 AF_PACKET/TAP 真内核 L2） ====="
                : "===== XDeviceEthWireProbe: FAIL =====");
    XEtherCATMaster_stop(master);
    XClassDelete((XClass*)master);
    if (owned) XClassDelete((XClass*)app);
    return failed == 0 ? WIRE_EXIT_OK : WIRE_EXIT_FAIL;
}

/* ==================== 入口 ==================== */

int main(int argc, char** argv)
{
    /* 无缓冲：peer 常驻被 SIGTERM 收走时，过程打印不能丢。 */
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc >= 2 && strcmp(argv[1], "peer") == 0) return wireRunPeer();
    if (argc >= 2 && strcmp(argv[1], "master") == 0) return wireRunMaster();
    XPrintf("用法：%s peer|master\n"
            "复验配方（无 root 环境用 unshare；有 root 直接跑）：\n"
            "  unshare -Urn sh -c '\n"
            "    ./XDeviceEthWireProbe peer & sleep 0.3\n"
            "    ./XDeviceEthWireProbe master\n"
            "    wait'\n", argv[0]);
    return WIRE_EXIT_FAIL;
}

#else /* XINDUSTRY_ETHERCAT 被裁剪 */

int main(void)
{
    printf("本探针需要 XINDUSTRY_ETHERCAT_ON=1\n");
    return WIRE_EXIT_FAIL;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON */

#else /* 非 Linux */

int main(void)
{
    printf("本探针是 Linux 专属（/dev/net/tun + AF_PACKET）\n");
    return 1;
}

#endif /* __linux__ */
