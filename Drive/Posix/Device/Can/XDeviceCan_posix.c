/**
 * @file       XDeviceCan_posix.c
 * @brief      XDeviceCan 平台钩子的 Linux SocketCAN 后端。
 * @details    走内核 SocketCAN 协议栈（PF_CAN RAW socket + `can0` 接口），
 *             对齐 XDeviceCan.h 钩子契约（RK3568 等板端 / 任意带 SocketCAN
 *             的 Linux 主机）。
 *
 *             与 Windows(gs_usb) 后端的模型差异：
 *               - **位时序**：SocketCAN 的 bitrate 由系统层配置——本后端在
 *                 Start 时经 `ip link set dev <if> type can bitrate N`
 *                 （合并 loopback/listen-only 模式）下发，需要 root；接口
 *                 已由系统预配置好时命令失败会被忽略，不阻塞启动。
 *               - **收帧**：`read()` 阻塞语义由 select 超时实现
 *                 （timeoutMs：0 非阻塞 / 正数限时 / 负数一直等），内核
 *                 接收队列即软件队列——无需常驻异步读/信号量。
 *               - **无发送回显**：CAN_RAW_RECV_OWN_MSGS 默认关，本 socket
 *                 发出的帧不会回到本 socket，receive 只见总线数据——
 *                 无 Windows 后端的 echo_id 在途表。
 *
 *             总线状态：第一版为推断态（started -> ErrorActive），真实
 *             错误计数可用 sysfs（/sys/class/net/<if>/statistics/）扩展。
 */
/* [2026-12-06 根修] 条件求值顺序：XDEVICE_ON/XDEVICE_CAN_ON/XDEVICE_CAN_PLATFORM_ON
 * 定义在 CXinYueConfig.h / XDevice_config.h（经 XDeviceCan.h 引入）——本文件
 * 原先把整个条件写在 include 之前，三个宏按 C 规则当作 0 ⇒ 整个翻译单元被
 * 裁成空 TU ⇒ XDeviceCan_platformClearFilters 等平台钩子缺失 ⇒ 板端链接
 * undefined reference（Windows 侧门禁不暴露：__linux__ 恒假本就不参与）。
 * 对齐 win32/unsupported 两份同僚的写法：先做编译器内置平台分诊，取到宏
 * 定义链后再求值能力宏。 */
#if defined(__linux__)

#include "XDeviceCan.h"

#if XDEVICE_ON && XDEVICE_CAN_ON && XDEVICE_CAN_PLATFORM_ON

/* ifreq/IFF_UP 是 BSD/GNU 扩展：strict C99（-std=c99）下 glibc 默认隐藏，
 * 必须在一切系统头之前开启特性宏。 */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <stdio.h>
#include "XMemory.h"

#define XDEVICE_CAN_IFNAME_DEF    "can0"

/* 旧内核头可能缺 CAN_EFF_RTR_MASK（= EFF 标志 + RTR 标志） */
#ifndef CAN_EFF_RTR_MASK
#define CAN_EFF_RTR_MASK (CAN_EFF_FLAG | CAN_RTR_FLAG)
#endif
#define XDEVICE_CAN_FILTER_CAP    16u   /* 内部过滤器表容量 */

struct XDeviceCanPlatform {
    int m_socketFd;                          /* PF_CAN RAW socket；-1 未打开 */
    bool m_open;
    bool m_started;
    char m_ifName[IFNAMSIZ];                 /* 接口名（NUL 结尾） */
    XCanConfig m_config;                     /* 生效配置副本 */
    XCanError m_error;
    /* 软件过滤器表（setsockopt CAN_RAW_FILTER 整表重设） */
    struct can_filter m_filters[XDEVICE_CAN_FILTER_CAP];
    uint32_t m_filterCount;
};

static void posix_error(struct XDeviceCanPlatform* plat, XCanError err)
{
    if (plat) plat->m_error = err;
}

/* 执行一条系统命令（位时序/模式/接口 up 走 ip link；需 root）。
 * 返回命令退出码；调用方按需忽略失败（接口可能已由系统预配置）。 */
static int posix_system_cmd(const char* cmd)
{
    return system(cmd);
}

/* ==========================================================================
 * 生命周期钩子
 * ========================================================================== */
void* XDeviceCan_platformCreateContext(const XCanConfig* config,
                                       const char* interfaceName_utf8, int* error)
{
    struct XDeviceCanPlatform* plat =
        (struct XDeviceCanPlatform*)XCalloc_System(1u, sizeof(*plat));
    if (!plat) {
        if (error) *error = (int)XDeviceError_OutOfMemory;
        return NULL;
    }
    plat->m_socketFd = -1;
    plat->m_config = *config;
    plat->m_config.m_channel.m_name = NULL;
    if (interfaceName_utf8 && interfaceName_utf8[0]) {
        size_t len = strlen(interfaceName_utf8);
        if (len >= IFNAMSIZ) len = IFNAMSIZ - 1u;
        XMemcpy(plat->m_ifName, interfaceName_utf8, len);
        plat->m_ifName[len] = '\0';
    } else {
        XMemcpy(plat->m_ifName, XDEVICE_CAN_IFNAME_DEF, sizeof(XDEVICE_CAN_IFNAME_DEF));
    }
    plat->m_error = XCanError_None;
    if (error) *error = (int)XDeviceError_None;
    return plat;
}

void XDeviceCan_platformDeleteContext(void* platform)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    if (!plat) return;
    if (plat->m_socketFd >= 0) close(plat->m_socketFd);
    XFree_System(plat);
}

bool XDeviceCan_platformOpen(void* platform)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    struct sockaddr_can addr;
    struct ifreq ifr;
    if (!plat) return false;
    if (plat->m_open) { posix_error(plat, XCanError_AlreadyOpen); return false; }

    plat->m_socketFd = socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (plat->m_socketFd < 0) {
        posix_error(plat, XCanError_PermissionDenied);
        return false;
    }
    XMemset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, plat->m_ifName, IFNAMSIZ - 1u);
    if (ioctl(plat->m_socketFd, SIOCGIFINDEX, &ifr) < 0) {
        posix_error(plat, XCanError_Hardware);   /* 接口不存在（未加载/未插） */
        close(plat->m_socketFd);
        plat->m_socketFd = -1;
        return false;
    }
    XMemset(&addr, 0, sizeof(addr));
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;
    if (bind(plat->m_socketFd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        posix_error(plat, XCanError_Io);
        close(plat->m_socketFd);
        plat->m_socketFd = -1;
        return false;
    }
    plat->m_open = true;
    posix_error(plat, XCanError_None);
    return true;
}

void XDeviceCan_platformClose(void* platform)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    if (!plat) return;
    if (plat->m_socketFd >= 0) {
        close(plat->m_socketFd);
        plat->m_socketFd = -1;
    }
    plat->m_open = false;
    plat->m_started = false;
    posix_error(plat, XCanError_None);
}

bool XDeviceCan_platformStart(void* platform)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    struct ifreq ifr;
    char cmd[192];
    int rc;
    if (!plat || !plat->m_open) { posix_error(plat, XCanError_NotOpen); return false; }
    if (plat->m_started) { posix_error(plat, XCanError_AlreadyStarted); return false; }

    /* 位时序 + 模式：经系统 ip link 下发（需 root）。接口已由系统预配置
     * 好时命令失败会被忽略——两种用法都支持。 */
    if (plat->m_config.m_nominalTiming.m_bitrate != 0u) {
        uint32_t modeFlags = 0u;
        if (plat->m_config.m_mode == XCanMode_Loopback)
            modeFlags |= (1u << 1);   /* CAN_CTRLMODE_LOOPBACK */
        if (plat->m_config.m_mode == XCanMode_ListenOnly)
            modeFlags |= (1u << 0);   /* CAN_CTRLMODE_LISTEN_ONLY */
        rc = snprintf(cmd, sizeof(cmd),
                      "ip link set dev %s down 2>/dev/null; "
                      "ip link set dev %s type can bitrate %u%s%s 2>/dev/null; ",
                      plat->m_ifName, plat->m_ifName,
                      (unsigned)plat->m_config.m_nominalTiming.m_bitrate,
                      (modeFlags & (1u << 0)) ? " listen-only on" : "",
                      (modeFlags & (1u << 1)) ? " loopback on" : "");
        if (rc > 0 && (size_t)rc < sizeof(cmd)) (void)posix_system_cmd(cmd);
    }
    rc = snprintf(cmd, sizeof(cmd), "ip link set dev %s up 2>/dev/null",
                  plat->m_ifName);
    if (rc > 0 && (size_t)rc < sizeof(cmd)) (void)posix_system_cmd(cmd);

    /* 接口 up 确认 */
    XMemset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, plat->m_ifName, IFNAMSIZ - 1u);
    if (ioctl(plat->m_socketFd, SIOCGIFFLAGS, &ifr) < 0 ||
        (ifr.ifr_flags & IFF_UP) == 0) {
        posix_error(plat, XCanError_Io);
        return false;
    }
    plat->m_started = true;
    posix_error(plat, XCanError_None);
    return true;
}

void XDeviceCan_platformStop(void* platform)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    char cmd[128];
    if (!plat || !plat->m_open) return;
    if (plat->m_started) {
        int rc = snprintf(cmd, sizeof(cmd),
                          "ip link set dev %s down 2>/dev/null", plat->m_ifName);
        if (rc > 0 && (size_t)rc < sizeof(cmd)) (void)posix_system_cmd(cmd);
    }
    plat->m_started = false;
}

/* ==========================================================================
 * 收发
 * ========================================================================== */
XCanIoResult XDeviceCan_platformSend(void* platform, const XCanFrame* frame, int32_t timeoutMs)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    struct can_frame cf;
    size_t length;
    ssize_t written;
    if (!plat || !plat->m_open) { posix_error(plat, XCanError_NotOpen); return XCanIoResult_Error; }
    if (!plat->m_started) { posix_error(plat, XCanError_NotStarted); return XCanIoResult_Error; }
    if (!frame || frame->m_type == XCanFrameType_Error) {
        posix_error(plat, XCanError_InvalidArgument);
        return XCanIoResult_Error;
    }
    length = frame->m_length > XCAN_CLASSIC_DATA_LENGTH ?
             XCAN_CLASSIC_DATA_LENGTH : frame->m_length;
    XMemset(&cf, 0, sizeof(cf));
    cf.can_id = frame->m_id & (frame->m_idFormat == XCanIdFormat_Extended ?
                               XCAN_EXTENDED_ID_MAX : XCAN_STANDARD_ID_MAX);
    if (frame->m_idFormat == XCanIdFormat_Extended) cf.can_id |= CAN_EFF_FLAG;
    if (frame->m_type == XCanFrameType_Remote) cf.can_id |= CAN_RTR_FLAG;
    cf.can_dlc = (uint8_t)length;
    if (frame->m_type != XCanFrameType_Remote && length > 0u)
        XMemcpy(cf.data, frame->m_data, length);
    /* SocketCAN 写路径：内核 txq 满时阻塞；timeoutMs>0 的限时发送经
     * SO_SNDTIMEO 全局近似（CAN 网卡发送亚毫秒级，第一版从简）。 */
    (void)timeoutMs;
    written = write(plat->m_socketFd, &cf, sizeof(cf));
    if (written == (ssize_t)sizeof(cf)) {
        posix_error(plat, XCanError_None);
        return XCanIoResult_Success;
    }
    posix_error(plat, errno == EAGAIN ? XCanError_Overflow : XCanError_Io);
    return XCanIoResult_Error;
}

XCanIoResult XDeviceCan_platformReceive(void* platform, XCanFrame* frame, int32_t timeoutMs)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    struct can_frame cf;
    fd_set readSet;
    struct timeval tv;
    struct timeval* tvPtr = NULL;
    ssize_t got;
    if (!plat || !plat->m_open) { posix_error(plat, XCanError_NotOpen); return XCanIoResult_Error; }
    if (!plat->m_started) { posix_error(plat, XCanError_NotStarted); return XCanIoResult_Error; }

    if (timeoutMs == 0) {
        tv.tv_sec = 0; tv.tv_usec = 0; tvPtr = &tv;
    } else if (timeoutMs > 0) {
        tv.tv_sec = (long)(timeoutMs / 1000);
        tv.tv_usec = (long)((timeoutMs % 1000) * 1000);
        tvPtr = &tv;
    } /* 负数：tvPtr=NULL 阻塞直到帧到达 */

    FD_ZERO(&readSet);
    FD_SET(plat->m_socketFd, &readSet);
    if (select(plat->m_socketFd + 1, &readSet, NULL, NULL, tvPtr) < 0) {
        posix_error(plat, errno == EINTR ? XCanError_Interrupted : XCanError_Io);
        return XCanIoResult_Error;
    }
    if (!FD_ISSET(plat->m_socketFd, &readSet)) {
        posix_error(plat, XCanError_Timeout);
        return timeoutMs == 0 ? XCanIoResult_WouldBlock : XCanIoResult_Timeout;
    }
    got = read(plat->m_socketFd, &cf, sizeof(cf));
    if (got != (ssize_t)sizeof(cf)) {
        posix_error(plat, XCanError_Io);
        return XCanIoResult_Error;
    }
    XMemset(frame, 0, sizeof(*frame));
    if (cf.can_id & CAN_EFF_FLAG) {
        frame->m_idFormat = XCanIdFormat_Extended;
        frame->m_id = cf.can_id & XCAN_EXTENDED_ID_MAX;
    } else {
        frame->m_idFormat = XCanIdFormat_Standard;
        frame->m_id = cf.can_id & XCAN_STANDARD_ID_MAX;
    }
    if (cf.can_id & CAN_RTR_FLAG) frame->m_type = XCanFrameType_Remote;
    else frame->m_type = XCanFrameType_Data;
    frame->m_length = cf.can_dlc > XCAN_CLASSIC_DATA_LENGTH ?
                      XCAN_CLASSIC_DATA_LENGTH : cf.can_dlc;
    frame->m_dlc = cf.can_dlc;
    frame->m_timestampUs = XCAN_TIMESTAMP_INVALID;
    if (frame->m_length > 0u && frame->m_type == XCanFrameType_Data)
        XMemcpy(frame->m_data, cf.data, frame->m_length);
    posix_error(plat, XCanError_None);
    return XCanIoResult_Success;
}

bool XDeviceCan_platformClearTransmitQueue(void* platform)
{
    /* 内核 txq 无法由用户态清空；RAW socket 无待发队列（write 同步入队）。 */
    return platform != NULL;
}

bool XDeviceCan_platformClearReceiveQueue(void* platform)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    struct can_frame cf;
    ssize_t got;
    if (!plat || plat->m_socketFd < 0) return false;
    do {
        got = recv(plat->m_socketFd, &cf, sizeof(cf), MSG_DONTWAIT);
    } while (got == (ssize_t)sizeof(cf));
    return true;
}

/* ==========================================================================
 * 过滤器（内部表 + CAN_RAW_FILTER 整表重设）
 * ========================================================================== */
static void posix_apply_filters(struct XDeviceCanPlatform* plat)
{
    if (plat->m_socketFd < 0) return;
    if (plat->m_filterCount == 0u)
        setsockopt(plat->m_socketFd, SOL_CAN_RAW, CAN_RAW_FILTER, NULL, 0);
    else
        setsockopt(plat->m_socketFd, SOL_CAN_RAW, CAN_RAW_FILTER,
                   plat->m_filters,
                   plat->m_filterCount * sizeof(struct can_filter));
}

bool XDeviceCan_platformAddFilter(void* platform, const XCanFilter* filter, uint32_t* filterId)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    canid_t match, mask;
    if (!plat || !filter || !plat->m_open) {
        posix_error(plat, XCanError_InvalidArgument);
        return false;
    }
    if (plat->m_filterCount >= XDEVICE_CAN_FILTER_CAP) {
        posix_error(plat, XCanError_Overflow);
        return false;
    }
    match = filter->m_id & (filter->m_idFormat == XCanIdFormat_Extended ?
                            XCAN_EXTENDED_ID_MAX : XCAN_STANDARD_ID_MAX);
    mask = filter->m_mask;
    if (filter->m_idFormat == XCanIdFormat_Extended) {
        match |= CAN_EFF_FLAG;
        mask |= CAN_EFF_RTR_MASK;
    } else {
        mask |= CAN_SFF_MASK >> 18u;   /* 对齐 SFF 位宽语义（标准帧匹配） */
        mask &= ~CAN_EFF_FLAG;
    }
    plat->m_filters[plat->m_filterCount].can_id = match;
    plat->m_filters[plat->m_filterCount].can_mask = mask;
    if (filter->m_frameType == XCanFilterFrameType_Remote)
        plat->m_filters[plat->m_filterCount].can_id |= CAN_RTR_FLAG;
    ++plat->m_filterCount;
    posix_apply_filters(plat);
    if (filterId) *filterId = (uint32_t)plat->m_filterCount;   /* 1 起，0 无效 */
    posix_error(plat, XCanError_None);
    return true;
}

bool XDeviceCan_platformRemoveFilter(void* platform, uint32_t filterId)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    uint32_t idx;
    if (!plat || filterId == 0u || filterId > plat->m_filterCount) return false;
    idx = filterId - 1u;
    XMemmove(&plat->m_filters[idx], &plat->m_filters[idx + 1u],
            (plat->m_filterCount - idx - 1u) * sizeof(struct can_filter));
    --plat->m_filterCount;
    posix_apply_filters(plat);
    return true;
}

/* [2026-12-06 补齐] 361ba6ea 的 XDeviceCan.c 引入了 XDeviceCanCommand_ClearFilters
 * 并调用本钩子，win32/unsupported 两份后端都实现了，唯独 SocketCAN 后端漏写
 * ⇒ 板端（及一切 Linux）链接 undefined reference（Windows 门禁不暴露）。
 * 语义对齐 win32：清空内部过滤器表 + CAN_RAW_FILTER 空表重设
 * （setsockopt(NULL,0) = 移除全部过滤器，恢复接收所有帧；count=0 时
 * posix_apply_filters 下发 NULL/0，与 RemoveFilter 的逐条删除口径一致）。
 * 头文件 XDeviceCan.h:539 已声明。 */
void XDeviceCan_platformClearFilters(void* platform)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    if (!plat) return;
    plat->m_filterCount = 0u;
    posix_apply_filters(plat);
}

/* ==========================================================================
 * 状态 / 能力 / 恢复
 * ========================================================================== */
bool XDeviceCan_platformGetStatus(void* platform, XCanStatus* status)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    if (!plat || !status) return false;
    XMemset(status, 0, sizeof(*status));
    status->m_state = !plat->m_open ? XCanBusState_Unknown :
                      (plat->m_started ? XCanBusState_ErrorActive : XCanBusState_Stopped);
    /* 真实错误计数扩展点：/sys/class/net/<if>/statistics/{rx,tx}_errors。
     * 第一版报未知（接口契约：UINT32_MAX=未知，不谎报）。 */
    status->m_receiveErrorCount = UINT32_MAX;
    status->m_transmitErrorCount = UINT32_MAX;
    status->m_rxPending = UINT32_MAX;
    status->m_txPending = UINT32_MAX;
    return true;
}

XCanFeatures XDeviceCan_platformFeatures(void* platform)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    XCanFeatures f = XCanFeature_None;
    if (!plat) return XCanFeature_None;
    f |= XCanFeature_ClassicalCan |
         XCanFeature_BitrateConfiguration |      /* 经 ip link（需 root） */
         XCanFeature_Loopback |
         XCanFeature_ListenOnly |
         XCanFeature_BusStatus |
         XCanFeature_ProcessEvents |
         XCanFeature_NativeHandle;
    return f;
}

bool XDeviceCan_platformRecoverBus(void* platform)
{
    struct XDeviceCanPlatform* plat = (struct XDeviceCanPlatform*)platform;
    char cmd[192];
    int rc;
    if (!plat || !plat->m_ifName[0]) return false;
    rc = snprintf(cmd, sizeof(cmd),
                  "ip link set dev %s down 2>/dev/null && "
                  "ip link set dev %s up 2>/dev/null", plat->m_ifName, plat->m_ifName);
    if (rc <= 0 || (size_t)rc >= sizeof(cmd)) return false;
    return posix_system_cmd(cmd) == 0;
}


#endif /* XDEVICE_ON && XDEVICE_CAN_ON && XDEVICE_CAN_PLATFORM_ON */
#endif /* __linux__ */
