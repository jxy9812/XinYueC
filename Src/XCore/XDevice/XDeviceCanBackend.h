/**
 * @file       XDeviceCanBackend.h
 * @brief      XDeviceCan 多后端路由接口——新增 CAN 适配器类型在此注册。
 * @details    XDeviceCan 门面按打开选项 m_target（接口名）自动路由到对应
 *             平台后端。每个后端实现 XDeviceCanBackendOps 操作集；
 *             **路由函数 XDeviceCanRouteBackend 在各平台的钩子文件里定义**
 *             （Windows = Drive/windows/Device/Can/XDeviceCan_win32.c、
 *             Linux = Drive/posix/Device/Can/XDeviceCan_posix.c——两平台
 *             互斥编译，链接时全程序只有一份定义），集中一个函数、一眼
 *             看全所有后端的选择规则。
 *
 *             当前已注册后端：
 *               - Windows 缺省 : gs_usb（candleLight 等 USB 直连适配器）
 *               - Windows 串口 : slcan（XDeviceCan_slcan.c，核心层跨平台实现）
 *               - Linux 缺省   : SocketCAN（XDeviceCan_posix.c）
 *               - Linux 串口   : slcan（目标名命中即用，同一份核心实现）
 *
 *             新增适配器步骤：
 *               ① 实现一份 XDeviceCanBackendOps（纯核心可放 Src/XCore/
 *                 XDevice/，如 XDeviceCan_slcan.c；依赖平台 API 则放
 *                 Drive/<平台>/Device/Can/）
 *               ② 在对应平台文件的 XDeviceCanRouteBackend() 注册目标名
 *                 匹配规则（该函数带显眼横幅注释，全局唯一入口）
 *               ③ 上层通过 InterfaceNameKey 传目标名即可自动路由，零改动
 */
#ifndef XDEVICECANBACKEND_H
#define XDEVICECANBACKEND_H

#include "XDeviceCan.h"

#if XDEVICE_ON && XDEVICE_CAN_ON

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief CAN 平台后端操作集（每个后端实现一份，门面经函数指针分发）。
 * @details 所有函数首参数为后端上下文（CreateContext 返回的 void*）。
 *          后端内部可自由定义上下文结构（门面不感知内部布局）。
 *          全部函数要求 NULL 上下文安全（返回失败/无操作）。
 */
typedef struct XDeviceCanBackendOps {
    /** 打开硬件（创建串口/USB 句柄、下发配置，进入 Stopped 态）。 */
    bool (*open)(void* ctx);
    /** 关闭硬件（停收发、释放句柄；上下文保留可再 Open）。 */
    void (*close)(void* ctx);
    /** 启动参与总线（下发 START/`O`；推荐幂等：已启动返回成功）。 */
    bool (*start)(void* ctx);
    /** 停止（下发 RESET/`C`；未启动安全无操作）。 */
    void (*stop)(void* ctx);
    /** 同步发送一帧（后端保证帧上线后返回或超时）。 */
    XCanIoResult (*send)(void* ctx, const XCanFrame* frame, int32_t timeoutMs);
    /** 接收一帧（消费后端接收队列；空队列限时/无限等待数据到达）。 */
    XCanIoResult (*receive)(void* ctx, XCanFrame* frame, int32_t timeoutMs);
    /** 总线状态快照（state + TEC/REC；不可用返回 false）。 */
    bool (*getStatus)(void* ctx, XCanStatus* status);
    /** 后端能力位（ClassicalCan / FD / Loopback / ListenOnly / …）。 */
    XCanFeatures (*features)(void* ctx);
    /** Bus Off 恢复（RESET + START 序列；不支持返回 false）。 */
    bool (*recoverBus)(void* ctx);
    /** 添加接收过滤器（后端不支持时返回 false + Unsupported）。 */
    bool (*addFilter)(void* ctx, const XCanFilter* filter, uint32_t* filterId);
    /** 删除接收过滤器。 */
    bool (*removeFilter)(void* ctx, uint32_t filterId);
    /** 清全部接收过滤器。 */
    void (*clearFilters)(void* ctx);
    /** 清发送队列（无发送队列的后端返回 true 即可）。 */
    bool (*clearTxQueue)(void* ctx);
    /** 清接收队列。 */
    bool (*clearRxQueue)(void* ctx);
    /** 删除后端上下文（含仍打开的资源）。 */
    void (*deleteContext)(void* ctx);
    /** 创建后端上下文（解析目标名；失败返回 NULL 并填 *error）。 */
    void* (*createContext)(const XCanConfig* config, const char* target_utf8, int* error);
} XDeviceCanBackendOps;

/**
 * @brief ★ CAN 后端路由（显眼入口：定义在各平台钩子文件）★
 * @param target_utf8 接口名 UTF-8（来自打开选项 m_target）；可为 NULL。
 * @return 命中的后端操作集；无匹配返回该平台的缺省后端
 *         （Windows = gs_usb，Linux = SocketCAN）。
 * @note    新增适配器类型在本函数的匹配规则里注册（各平台文件集中一处）。
 */
const XDeviceCanBackendOps* XDeviceCanRouteBackend(const char* target_utf8);

#ifdef __cplusplus
}
#endif

#endif /* XDEVICE_ON && XDEVICE_CAN_ON */
#endif /* XDEVICECANBACKEND_H */
