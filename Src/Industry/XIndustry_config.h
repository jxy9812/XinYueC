/**
 * @file       XIndustry_config.h
 * @brief      工业设备层（Industry 目录）总配置：模块总开关与各子模块开关。
 * @details    产品适配口径与 Src/XDevice/XDevice_config.h 一致：
 *              - **XINDUSTRY_ON** 是工业设备层总开关；不需要工业设备的产品
 *                置 0，整层（数据接口 XIoData、电磁阀 XSolenoidValve 等）连同
 *                各适配器一并裁掉；
 *              - **XINDUSTRY_CHANNEL_ON** 是数据接口子模块开关（XIoData：
 *                XIoLink + XIoDataGroup，第 4 代；宏名沿用历史 CHANNEL 字样）；
 *                适配器开关再由各自依赖的底层模块
 *                开关派生（如 Modbus 适配器默认跟随 XProtocol_config.h 的
 *                XMODBUS_ON），底层被裁掉时适配器一并裁掉，不产生未定义
 *                符号；
 *              - 各开关独立取默认值，互不反向推导，避免成环。
 *
 *             覆盖时机：产品配置以强制包含方式先于本文件生效时，产品可在
 *             自己的配置里直接 #define 这些开关覆盖默认值。
 */
#ifndef XINDUSTRY_CONFIG_H
#define XINDUSTRY_CONFIG_H

#include "CXinYueConfig.h"

/* ==========================================================================
 * 一、模块开关
 * ========================================================================== */

/** @brief 工业设备层总开关；置 0 时整层裁掉。 */
#ifndef XINDUSTRY_ON
#define XINDUSTRY_ON 1
#endif

/** @brief 数据接口子模块（XIoData：XIoLink + XIoDataGroup；宏名沿用历史 CHANNEL 字样）；工业设备的"插座标准"。 */
#ifndef XINDUSTRY_CHANNEL_ON
#define XINDUSTRY_CHANNEL_ON 1
#endif

/** @brief EtherCAT 主站协议（XEtherCAT：帧/状态机/CoE/周期过程数据 + ESI 解析）。
 *  @note  **协议核心独立运行**：只依赖 XObject/XDevice 等框架底座，不依赖
 *         XIoData。XIoData 是 XEtherCAT 的上层消费者；EtherCAT 的 XIoLink 适配器/
 *         XIoTable 声明表放在 `Src/Industry/XEtherCAT/Adapter/`，单独用
 *         XINDUSTRY_CHANNEL_ON 门控。 */
#ifndef XINDUSTRY_ETHERCAT_ON
#define XINDUSTRY_ETHERCAT_ON XINDUSTRY_ON
#endif

/** @brief 变频器设备层（XVfd）子模块开关；随工业设备层与通道接口派生。
 *  @note   派生点必须留在本文件（而非 XVfd/XVfd_config.h）：XVFD_ON 是**全局
 *          可见**的模块开关——Test 侧 main.c / XTestCommand.c / XProtocolTest.h
 *          的 XVfd 闭环测试派发块用 `#if XPROTOCOL_ON && XVFD_ON` 裁剪，派发
 *          一旦被裁掉，三个闭环测试会「静默不再运行」（2026-11-02 实锅：
 *          XVfd 迁出 XProtocol 时 XVfd_config.h 不再随 XProtocol_config.h
 *          进入全局包含链，XVFD_ON 不可见 → 派发块整体编译掉 → 派发串在
 *          二进制里消失 → `--test xvfd-atv61` 报「未知测试命令」）。
 *          另：派生表达式惰性求值，故本处只需保证 XINDUSTRY_ON 与
 *          XINDUSTRY_CHANNEL_ON 均已定义（排在其后即可），设备级细开关
 *          （XVFD_DEVICE_ON / XVFD_ATV61_ON / XVFD_M512_ON）仍在
 *          XVfd/XVfd_config.h 内按本开关派生。 */
#ifndef XVFD_ON
#define XVFD_ON (XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON)
#endif

/** @brief 电磁阀设备（XSolenoidValve）；依赖 XINDUSTRY_CHANNEL_ON（经 XIoData 通道接口）。 */
#ifndef XSOLENOID_VALVE_ON
#define XSOLENOID_VALVE_ON 1
#endif

/** @brief 温湿度变送器设备（XTempHumTransmitter）；依赖 XINDUSTRY_CHANNEL_ON。 */
#ifndef XTEMP_HUM_ON
#define XTEMP_HUM_ON 1
#endif

/** @brief 压差计设备（XDiffPressureGauge）；依赖 XINDUSTRY_CHANNEL_ON。 */
#ifndef XPRESS_DIFF_ON
#define XPRESS_DIFF_ON 1
#endif

/** @brief 电磁流量计设备（XFlowMeter）；依赖 XINDUSTRY_CHANNEL_ON。
 *  @note   设备层只认通道组（XIoPoint role），Modbus/TCP/CAN 等传输由装配期
 *          注入，故本开关不看 XINDUSTRY_MODBUS_ON——换成 CAN 链路照常可用。 */
#ifndef XFLOW_METER_ON
#define XFLOW_METER_ON 1
#endif

/** @brief 在线浊度仪设备（XTurbidityMeter）；依赖 XINDUSTRY_CHANNEL_ON。
 *  @note   设备层只认通道组（XIoPoint role），**不绑定传输**：数字接口走两个
 *          相邻寄存器拼 32 位量（字序/格式/除数运行期可配），模拟接口走一路
 *          模拟量输入点（4-20mA 等）再做二级标度。走 485、TCP 还是模拟量
 *          完全由装配期决定，本开关不看 XINDUSTRY_MODBUS_ON。 */
#ifndef XTURBIDITY_ON
#define XTURBIDITY_ON 1
#endif

/** @brief 按钮组设备（XButtonStation：急停/启动/停止/复位 + 手自动转换开关 +
 *         按钮指示灯）；依赖 XINDUSTRY_CHANNEL_ON。
 *  @note   读侧是 DI 触点、写侧只有指示灯 DO，两侧都不认识链路类型；触点接在
 *          GPIO 干接点还是 Modbus 离散输入由装配期决定，本开关不看
 *          XINDUSTRY_MODBUS_ON。 */
#ifndef XBUTTON_STATION_ON
#define XBUTTON_STATION_ON 1
#endif

/** @brief 自动运行控制器（XAutoController：运行闸门/急停锁存/步进节流/
 *         报警队列/状态序列化）；**不依赖** XINDUSTRY_CHANNEL_ON。
 *  @note   设备访问归使用方适配层（stepHandler 的 ud 上下文自带"世界"），
 *          本模块不 include 任何通道/传输/设备头文件——故开关不随
 *          XINDUSTRY_CHANNEL_ON 派生：没有通道层的产品照样可以用它跑
 *          "本地逻辑 + 报警 + 远程管理"的组合。 */
#ifndef XAUTO_CONTROL_ON
#define XAUTO_CONTROL_ON 1
#endif

/** @brief 访问控制子模块（XAccessControl：XPermission 权限策略 +
 *         XLoginPolicy 登录策略）；**不依赖**通道层。
 *  @note   权限与登录策略是纯策略面（角色位图/准入闸），不认账户库也
 *          不认链路——与 XAutoControl 同款独立开关口径。 */
#ifndef XACCESS_CONTROL_ON
#define XACCESS_CONTROL_ON 1
#endif

/** @brief 账户管理（XAccountManager）；默认随 XINDUSTRY_ON 与 XLINK_AUTH_ON
 *         派生（复用 XLinkUserStore 记录格式与 JSON 文件互通）。
 *  @note   派生点留在本文件且显式包含 XProtocol_config.h（XLINK_AUTH_ON
 *          定义于其包含的 XLink_config.h）：与 XINDUSTRY_MODBUS_ON 同款
 *          "显式包含再派生"守卫，避免头保护时序导致恒派生为 0
 *          （2026-10-29 实锅同款）。 */
#ifndef XACCOUNT_ON
#include "XProtocol_config.h"
#if XINDUSTRY_ON && defined(XLINK_AUTH_ON) && XLINK_AUTH_ON
#define XACCOUNT_ON 1
#else
#define XACCOUNT_ON 0
#endif
#endif

/** @brief GPIO 通道适配器；实际可用性还取决于平台后端（Drive/ 各平台 XGpio 实现）。 */
#ifndef XINDUSTRY_GPIO_ON
#define XINDUSTRY_GPIO_ON 1
#endif

/** @brief Modbus 通道适配器；默认跟随协议层 XMODBUS_ON 派生，协议层裁掉时一并裁掉。
 *  @note   本文件必须显式包含 XProtocol_config.h 再做派生：XMODBUS_ON 定义于
 *          该文件，而本文件常被 CXinYueConfig.h 中途包含（头保护挡住递归，
 *          派生点未必晚于 XProtocol_config.h 的包含点）——不显式包含会恒
 *          派生为 0、适配器被静默裁掉（2026-10-29 实锅）。 */
#ifndef XINDUSTRY_MODBUS_ON
#include "XProtocol_config.h"
#ifdef XMODBUS_ON
#define XINDUSTRY_MODBUS_ON 1
#else
#define XINDUSTRY_MODBUS_ON 0
#endif
#endif

#endif /* XINDUSTRY_CONFIG_H */
