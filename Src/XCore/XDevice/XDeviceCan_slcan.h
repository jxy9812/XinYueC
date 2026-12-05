/**
 * @file       XDeviceCan_slcan.h
 * @brief      SLCan/LAWICEL 串口-CAN 后端（跨平台；内部走框架 XDeviceSerialPort）。
 * @details    事实标准的 SLCan/LAWICEL 文本协议（CANable slcan 固件、CANUSB、
 *             usb2can、CANaxy、各 DIY 适配器通用）：
 *               - 命令/应答均为 '\r' 结尾的 ASCII 行：`S5\r` 置 250k、
 *                 `O\r` 打开总线、`L\r` 只听打开、`C\r` 关闭、`F\r` 读状态；
 *                 成功应答 = 空行（'\r'），失败应答 = 响铃（'\a\r'）。
 *               - 数据帧 `t`（标准）/`T`（扩展）+ 十六进制 id + 1 位长度 +
 *                 数据；远程帧 `r`/`R` 同形。
 *             本后端**只用框架核心 API**（XDeviceSerialPort 的 XFd 门面 +
 *             XMutex/XSemaphore），不碰任何平台串口 API——Windows/posix
 *             通用，由各平台路由函数（XDeviceCanRouteBackend，见
 *             XDeviceCanBackend.h）按目标名前缀选中：
 *               - Windows：`COM*` 或 `slcan:` 前缀
 *               - Linux：  `/dev/tty*` 或 `slcan:` 前缀（路由接线由各平台
 *                 钩子文件完成；posix SocketCAN 路径本轮未动，后续接入）
 *             目标名扩展语法（XDeviceCanOpenOptions.m_base.m_target）：
 *               - `COM5` / `slcan:/dev/ttyUSB0`        缺省串口波特率 115200
 *               - `COM5@921600`                          指定串口波特率
 *               - `COM5@115200@btr=032B`                 显式 s 命令 BTR0/BTR1
 *                 （十六进制 4 位；按适配器晶振自行计算，替代 S 码表——用于
 *                 S 码表固定采样点满足不了的场合，如中盛模块需 750‰）
 *
 *             能力口径（诚实报告，不假成功）：
 *               - 无 CAN 内部回环（协议没有该命令）——Loopback 请求明确拒
 *                 （XCanError_Unsupported），绝不静默降级。
 *               - S 码表的采样点固定（典型 ~87.5%），**无法满足采样点键**；
 *                 features() 不报告 SamplePointConfiguration。需要特定采样
 *                 点（中盛 750‰）必须用 `@btr=` 显式 BTR。
 *               - 无硬件过滤器（addFilter 返回 Unsupported）。
 *               - 发送为"写入串口即成功"，`z` 应答只做解包丢弃（协议无
 *                 每帧硬件 ACK 回执）。
 */
#ifndef XDEVICECAN_SLCAN_H
#define XDEVICECAN_SLCAN_H

#include "XDeviceCan.h"

#if XDEVICE_ON && XDEVICE_CAN_ON

#include "XDeviceCanBackend.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ==========================================================================
 * 路由与后端入口（由各平台 XDeviceCanRouteBackend 调用）
 * ========================================================================== */

/**
 * @brief 目标名是否归 slcan 后端（`slcan:` 前缀 / COM* / /dev/tty* / tty*）。
 * @param target_utf8 接口名 UTF-8；NULL 恒 false（NULL/空 = 平台缺省后端）。
 */
bool XDeviceCan_slcanTargetMatch(const char* target_utf8);

/** @brief slcan 后端操作集（单例静态表；供路由函数注册）。 */
const XDeviceCanBackendOps* XDeviceCan_slcanBackend(void);

/* ==========================================================================
 * SLCan 行编解码（公共导出：单元测试直接驱动，无需真实适配器）
 * ========================================================================== */

/** @brief 位速率 -> LAWICEL S 码表序号（S0..S8）；无对应返回 -1。 */
int XCanSlcan_baudIndex(uint32_t bitrate);

/**
 * @brief 帧编码为一条 SLCan 发送行（含结尾 '\r'，不含 C 字符串结束符也要容量）。
 * @param out   输出缓冲。
 * @param cap   输出缓冲容量（字节；标准数据帧最长 1+3+1+16+1=22，取 32 安全）。
 * @param frame 待编码帧（Classical：m_length<=8；FD/错误帧拒）。
 * @return 写入长度（>0）；参数非法/帧不合法返回 -1。
 */
int XCanSlcan_encodeFrame(char* out, uint32_t cap, const XCanFrame* frame);

/**
 * @brief 解析一条收到的 SLCan 行（不含结尾 '\r'）。
 * @details 只认 `t/T/r/R` 帧行；命令应答行（空/z/V/F…）返回 false 但不是
 *          错误。行尾多余十六进制（时间戳模式附加字段）忽略。
 * @param line 行内容（无需 NUL 结尾）。
 * @param len  行长度。
 * @param out  解析输出帧。
 * @return 产出数据帧返回 true；否则 false。
 */
bool XCanSlcan_parseLine(const char* line, uint32_t len, XCanFrame* out);

#ifdef __cplusplus
}
#endif

#endif /* XDEVICE_ON && XDEVICE_CAN_ON */
#endif /* XDEVICECAN_SLCAN_H */
