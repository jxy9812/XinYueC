/**
 * @file       XCanIoModule.h
 * @brief      中盛科技数字量输入输出模块（CAN 版）驱动——基于 XCanBusDevice
 *             的 Qt 风格信号槽实现（组合模式）。
 * @details    驱动中盛科技（ZSKJDG）「数字量输入输出系列」CAN 版模块
 *             （8 入 8 出 ~ 48 入 48 出，继电器/晶体管输出）。模块协议为
 *             **裸 CAN 自定义协议**（非 CANopen）：
 *
 *             **帧寻址**：CAN ID 即寻址，无独立站号字节——
 *               - 标准帧（11 位 ID）：ID = 功能码(Bit10-8) + 模块地址(Bit7-0)；
 *                 例：地址 1 写继电器 → ID = (0x01<<8)|0x01 = 0x101；
 *               - 扩展帧（29 位 ID）：ID = 任意(Bit28-24) + 0xAA(Bit23-16) +
 *                 功能码(Bit15-8) + 地址码(Bit7-0)，0xAA 为扩展协议标记；
 *               - 模块应答帧与请求帧**同 ID**；多模块共总线时以地址段区分
 *                 （模块 1=0x1xx、模块 2=0x2xx…），等价于 CAN 版的站号。
 *
 *             **功能码**（ID 高 3 位）：
 *               - 0x01 写继电器：数据字节 1~6 = 通道 1~48 位图（Bit=1 吸合）；
 *               - 0x02 读继电器：发任意数据，应答数据字节 1~6 = 48 通道位图；
 *               - 0x03 读输入口：发任意数据，应答字节 Bit=1 表示该输入触发；
 *               - 0x04 参数设置：数据字节 1 为子码——0xA1 读地址、0xA2 读
 *                 波特率码、0xB1 写地址（字节 2=新地址）、0xB2 写波特率码
 *                 （字节 2=码值）、0xB3 写主动上传间隔（字节 2~3=毫秒，
 *                 **大端：字节 2=高 8 位**，手册示例 10ms=0x00 0x0A；
 *                 最小 5，0=关闭）。
 *
 *             **参数**：通讯地址 1~255（默认 1）、波特率 20k~1M（默认
 *             250k，钣金外壳 500k），均掉电保存；改地址/波特率后**断电
 *             5 秒重上电生效**（本驱动的 writeAddress/writeBaudCode 只发
 *             命令，不含断电动作）。
 *
 * @section 架构（组合模式）
 *
 * 本类为 XObject 派生的**协议驱动**，内部**组合借用**一个 XCanBusDevice
 * （不拥有、不关闭）：
 *   - 一个 XCanBusDevice 实例 = 一条 CAN 总线连接；同总线多个模块按地址
 *     各建一个本类驱动对象共享它（framesReceived 队列按「功能码+地址」
 *     各取所需，互不抢帧）；
 *   - 收帧：构造时订阅设备的 framesReceived 信号（连接前后均可订阅），
 *     收到本模块帧即刷新 48 通道缓存并发射 relayStateChanged /
 *     inputStateChanged 信号——配合 writeUploadInterval 的主动上传，
 *     实现纯推送式 IO 状态监视；
 *   - 同步便捷读（readRelays/readInputs/readAddress/readBaudCode）：发请求
 *     后**阻塞调用线程泵事件**（processEvents 驱动收帧泵），等
 *     framesReceived 槽把响应刷进对应缓存（内部版本号前进 = 响应已被槽
 *     消费）后拷出缓存——**不经队列取帧**：订阅槽会抽干队列刷新缓存，
 *     队列侧永远看不到本模块响应帧（2026-12-04 实锅口径）。
 *
 * @attention  CAN 协议要求发送帧被总线上另一节点 ACK。**总线上只有本驱动
 *             所用适配器一个节点时，Normal 模式发送必失败**——单节点自测
 *             请让设备工作在 loopback 模式（XCanBusDevice 配置键
 *             LoopbackKey，connectDevice 前 setConfigurationParameter），
 *             或接入真实模块/第二节点后再用 Normal 模式。
 *
 * @section 使用示例
 *
 * @code
 *     // 1. 总线设备（直通 XDeviceCan；loopback 自环或真实总线）
 *     XCanBusDevice* dev = XCanBusDevice_create();
 *     XVariant* bitrate = XVariant_create_uint32(250000u);   // 与模块一致
 *     XCanBusDevice_setConfigurationParameter(dev, XCanBusDevice_BitRateKey, bitrate);
 *     XClassDelete(bitrate);
 *     XCanBusDevice_connectDevice(dev);
 *
 *     // 2. 创建驱动（地址 1；自动订阅帧接收信号）
 *     XCanIoModule* io = XCanIoModule_create(dev, 1);
 *     XObject_connect((XObject*)io, XSignal(XCanIoModule_inputStateChanged_signal),
 *                     (XObject*)io, onInputsChanged, XConnectionType_Auto);
 *
 *     // 3. 写继电器 1、2（0x01 功能码，ID=(1<<8)|1=0x101）
 *     XCanIoModule_writeRelays8(io, 0x03, 1000);
 *
 *     // 4. 同步读 8 路输入
 *     XCanIoBitmap inputs;
 *     XCanIoBitmap_init(&inputs);
 *     XCanIoModule_readInputs(io, &inputs, 500);
 *
 *     // 5. 设模块主动上传间隔 100ms（此后输入变化经信号推送）
 *     XCanIoModule_writeUploadInterval(io, 100, 1000);
 *
 *     // 6. 清理（先断开设备，再释放驱动）
 *     XCanBusDevice_disconnectDevice(dev);
 *     XCanIoModule_deinit(io);
 * @endcode
 */
#ifndef XCANIOMODULE_H
#define XCANIOMODULE_H

#include "XCanBusDevice.h"
#include "XCanBusFrame.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ==========================================================================
 * 常量
 * ========================================================================== */

/** @brief 48 通道位图容量（字节）：通道 1~48 = 字节 1~6 的 Bit0~Bit7。
 *  @note  手册口径：数据字节 1 = 通道 1~8（Bit0=通道 1），字节 2 = 通道
 *         9~16，以此类推到字节 6 = 通道 41~48；字节 7~8 保留（发 0）。 */
#define XCANIOMODULE_CHANNEL_BYTES 6u

/** @brief 模块支持的最大通讯地址（1~255，掉电保存，出厂默认 1）。 */
#define XCANIOMODULE_ADDR_MAX 255u

/** @brief CAN 经典帧数据长度（本模块协议固定 8 数据字节）。 */
#define XCANIOMODULE_DATA_LEN 8u

/** @brief 主动上传间隔下限（毫秒）；0 表示不主动上传。 */
#define XCANIOMODULE_UPLOAD_MIN_MS 5u

/* ==========================================================================
 * 值类型
 * ========================================================================== */

/**
 * @brief 48 通道位图（值语义）。
 * @details m_bytes[0] 的 Bit0 = 通道 1，Bit7 = 通道 8；m_bytes[5] 的 Bit7 =
 *          通道 48。对继电器：位=1 表示线圈得电/触点闭合；对输入口：位=1
 *          表示外部开关导通（输入触发）。
 */
typedef struct XCanIoBitmap {
    uint8_t m_bytes[XCANIOMODULE_CHANNEL_BYTES];   /**< 6 字节 = 48 通道。 */
} XCanIoBitmap;

/** @brief 位图安全初始化（全 0 = 全部断开/未触发）。 */
void XCanIoBitmap_init(XCanIoBitmap* bitmap);

/**
 * @brief 设置某通道位。
 * @param bitmap 位图；不能为 NULL。
 * @param channel 通道号（1~48）。
 * @param on true=置位（闭合/触发），false=清位。
 * @return 通道在 1~48 范围内返回 true；越界返回 false 且不修改。
 */
bool XCanIoBitmap_setChannel(XCanIoBitmap* bitmap, uint32_t channel, bool on);

/**
 * @brief 读取某通道位。
 * @param bitmap 位图；不能为 NULL。
 * @param channel 通道号（1~48）。
 * @return 该通道位值；越界返回 false。
 */
bool XCanIoBitmap_channel(const XCanIoBitmap* bitmap, uint32_t channel);

/* ==========================================================================
 * 波特率码与参数子码（手册表 2.6 / §2.3.3）
 * ========================================================================== */

/**
 * @brief 模块波特率码（0xB2 写入用；writeBaudCode 的参数）。
 * @note  改波特率后模块断电 5 秒重上电生效；总线两侧必须同步改，否则失联
 *        （失联后用出厂默认波特率重新寻回：250k，钣金外壳 500k）。
 */
typedef enum XCanIoModuleBaud {
    XCanIoModuleBaud_20k = 0x02,    /**< 20 kbps。 */
    XCanIoModuleBaud_50k = 0x03,    /**< 50 kbps。 */
    XCanIoModuleBaud_100k = 0x04,   /**< 100 kbps。 */
    XCanIoModuleBaud_125k = 0x05,   /**< 125 kbps。 */
    XCanIoModuleBaud_200k = 0x06,   /**< 200 kbps。 */
    XCanIoModuleBaud_250k = 0x07,   /**< 250 kbps（出厂默认）。 */
    XCanIoModuleBaud_400k = 0x08,   /**< 400 kbps。 */
    XCanIoModuleBaud_500k = 0x09,   /**< 500 kbps（钣金外壳默认）。 */
    XCanIoModuleBaud_800k = 0x0a,   /**< 800 kbps。 */
    XCanIoModuleBaud_1M = 0x0b      /**< 1 Mbps。 */
} XCanIoModuleBaud;

/** @brief 0x04 参数设置的数据字节 1 子码（手册 §2.3.3）。 */
typedef enum XCanIoModuleParam {
    XCanIoModuleParam_ReadAddress = 0xA1,             /**< 读模块地址码。 */
    XCanIoModuleParam_ReadBaud = 0xA2,                /**< 读模块波特率码。 */
    XCanIoModuleParam_WriteAddress = 0xB1,            /**< 写新地址（字节 2=新地址）。 */
    XCanIoModuleParam_WriteBaud = 0xB2,               /**< 写波特率码（字节 2=码值）。 */
    XCanIoModuleParam_WriteUploadInterval = 0xB3      /**< 写主动上传间隔（字节 2~3=毫秒）。 */
} XCanIoModuleParam;

/* ==========================================================================
 * 类声明（XObject 派生；组合 XCanBusDevice）
 * ========================================================================== */
XCLASS_DEFINE_BEGING(XCanIoModule)
XCLASS_DEFINE_EXTEND_END(XCanIoModule, XObject)

/**
 * @brief 中盛 CAN IO 模块驱动对象。
 * @details XObject 派生的协议驱动，组合借用一个 XCanBusDevice（不拥有）。
 *          内部维护最近一次已知的继电器/输入状态缓存；收到本模块帧即刷新
 *          缓存并发射状态信号。同一设备实例可派生多个驱动对象（不同地址
 *          = 同总线的不同模块）。
 */
typedef struct XCanIoModule
{
    XObject m_class;                        /**< 基类，第一成员。 */
    XCanBusDevice* m_device;                /**< 借用的总线设备；不拥有。 */
    uint8_t m_address;                      /**< 模块通讯地址（1~255）；0xA1 响应刷新。 */
    uint8_t m_baudCode;                     /**< 波特率码缓存（0xA2 响应刷新；缺省 250k）。 */
    bool m_useExtended;                     /**< 发送用扩展帧（0xAA 前缀）。 */
    XCanIoBitmap m_relays;                  /**< 继电器缓存（最近一次已知状态）。 */
    XCanIoBitmap m_inputs;                  /**< 输入口缓存（最近一次已知状态）。 */
    uint32_t m_relaySeq;                    /**< 继电器缓存版本号（0x01/0x02 帧驱动 +1）。 */
    uint32_t m_inputSeq;                    /**< 输入缓存版本号（0x03 帧驱动 +1）。 */
    uint32_t m_paramSeq;                    /**< 参数缓存版本号（0x04 帧驱动 +1）。 */
    bool m_connected;                       /**< 是否已订阅设备信号。 */
} XCanIoModule;

/* ---- 类四件套 ---- */
XVtable* XCanIoModule_class_init(void);

/**
 * @brief 初始化驱动对象（默认地址 1、标准帧、未订阅设备信号）。
 * @param self 待初始化对象，不能为 NULL。
 */
void XCanIoModule_init(XCanIoModule* self);

/**
 * @brief 创建驱动对象并订阅设备的 framesReceived 信号。
 * @param device 总线设备；借用，生命周期须覆盖本对象。不能为 NULL。
 * @param address 模块通讯地址（1~255）。
 * @return 新驱动对象（堆分配，XClassDelete 释放）；失败返回 NULL。
 */
XCanIoModule* XCanIoModule_create(XCanBusDevice* device, uint8_t address);

/**
 * @brief 反初始化驱动对象（解除设备信号订阅 + 摘父子关系）。
 * @param self 待反初始化对象；可为 NULL。
 * @note  **释放对象走 XClassDelete(self)**：经 vtable 的 EXClass_Deinit
 *        （即本函数）先反初始化再释放堆内存。直接调用本函数只反初始化
 *        不释放（创建方仍持有一块已反初始化的堆对象）。XCanBusDevice
 *        由其创建方管理，本对象不拥有。
 */
void XCanIoModule_deinit(XCanIoModule* self);

/* ==========================================================================
 * 信号
 * ========================================================================== */

/**
 * @brief 继电器状态变化信号。
 * @param self 发射者（XCanIoModule*）。
 * @param relays 最新 48 通道继电器位图（借用，仅在信号处理期间有效）。
 * @note  触发时机：收到本模块的继电器状态帧（读响应/主动上传），或
 *        writeRelays 本地确认后。
 */
void* XCanIoModule_relayStateChanged_signal(XCanIoModule* self, const XCanIoBitmap* relays);

/**
 * @brief 输入口状态变化信号。
 * @param self 发射者（XCanIoModule*）。
 * @param inputs 最新 48 通道输入位图（借用，仅在信号处理期间有效）。
 * @note  触发时机：收到本模块的输入状态帧（输入触发/恢复，含主动上报）。
 */
void* XCanIoModule_inputStateChanged_signal(XCanIoModule* self, const XCanIoBitmap* inputs);

/**
 * @brief 驱动错误信号（一期无参形态；细节以同步 API 返回值为准）。
 * @param self 发射者（XCanIoModule*）。
 */
void* XCanIoModule_errorOccurred_signal(XCanIoModule* self, const char* message);

/* ==========================================================================
 * 操作 API（发送均为异步写经 XCanBusDevice；同步读阻塞调用线程）
 * ========================================================================== */

/**
 * @brief 写继电器（功能码 0x01，48 通道全量位图）。
 * @param self 驱动对象；不能为 NULL，设备须已连接。
 * @param relays 48 通道目标状态；不能为 NULL。
 * @param timeoutMs 基类 writeFrame 的发送超时（毫秒）。
 * @return 帧已提交返回 true（提交成功后本地缓存与信号同步更新）。
 * @note   总线上无第二节点（无 ACK）时 Normal 模式发送会失败——单节点
 *         自测请用 loopback 模式。继电器 45~48 用 m_bytes[5]。
 */
bool XCanIoModule_writeRelays(XCanIoModule* self, const XCanIoBitmap* relays, int32_t timeoutMs);

/**
 * @brief 便捷：写 1~8 通道继电器（单字节掩码）。
 * @param self 驱动对象。
 * @param mask Bit0=通道 1 … Bit7=通道 8（1=吸合）。
 * @param timeoutMs 同 writeRelays。
 * @return 同 writeRelays。
 */
bool XCanIoModule_writeRelays8(XCanIoModule* self, uint8_t mask, int32_t timeoutMs);

/**
 * @brief 同步读继电器状态（功能码 0x02）。
 * @param self 驱动对象。
 * @param relays 输出：48 通道位图；可为 NULL（只判成败）。非 NULL 时同时
 *        刷新驱动内部缓存。
 * @param timeoutMs 总超时（毫秒）：0 非阻塞、正数限时、负数一直等。
 * @return 收到匹配响应（缓存被响应帧刷新）返回 true；超时/设备未连接
 *         返回 false。
 * @note   阻塞调用线程；等待期间本函数自泵事件（processEvents 驱动收帧
 *         泵）。返回值取自最近缓存——响应帧由 framesReceived 槽消费。
 */
bool XCanIoModule_readRelays(XCanIoModule* self, XCanIoBitmap* relays, int32_t timeoutMs);

/**
 * @brief 同步读输入口状态（功能码 0x03）。
 * @param self 驱动对象。
 * @param inputs 输出：48 通道输入位图（Bit=1 触发）；可为 NULL。
 * @param timeoutMs 同 readRelays。
 * @return 收到匹配响应（缓存被响应帧刷新）返回 true。
 * @note   阻塞调用线程，机制同 readRelays；也可不轮询本函数，改用
 *         writeUploadInterval 开启主动上传 + inputStateChanged 信号推送。
 */
bool XCanIoModule_readInputs(XCanIoModule* self, XCanIoBitmap* inputs, int32_t timeoutMs);

/**
 * @brief 读模块地址码（功能码 0x04 子码 0xA1）。
 * @param self 驱动对象。
 * @param address 输出：读回的地址码（0xA1 响应缓存，slot 维护）。
 * @param timeoutMs 同步超时（毫秒）。
 * @return 成功返回 true。
 */
bool XCanIoModule_readAddress(XCanIoModule* self, uint8_t* address, int32_t timeoutMs);

/**
 * @brief 读模块波特率码（功能码 0x04 子码 0xA2）。
 * @param self 驱动对象。
 * @param baudCode 输出：波特率码（对照 XCanIoModuleBaud；0xA2 响应缓存）。
 * @param timeoutMs 同步超时（毫秒）。
 * @return 成功返回 true。
 */
bool XCanIoModule_readBaudCode(XCanIoModule* self, uint8_t* baudCode, int32_t timeoutMs);

/**
 * @brief 写模块地址码（功能码 0x04 子码 0xB1）。
 * @param self 驱动对象。
 * @param newAddress 新地址（1~255）。
 * @param timeoutMs 同步超时（毫秒）。
 * @return 命令发送成功返回 true。
 * @note   模块断电 5 秒重上电后新地址生效；生效后本对象需按新地址重建
 *         （XCanIoModule_create 的 address 参数）。
 */
bool XCanIoModule_writeAddress(XCanIoModule* self, uint8_t newAddress, int32_t timeoutMs);

/**
 * @brief 写模块波特率码（功能码 0x04 子码 0xB2）。
 * @param self 驱动对象。
 * @param baudCode 新波特率码（XCanIoModuleBaud）。
 * @param timeoutMs 同步超时（毫秒）。
 * @return 命令发送成功返回 true。
 * @note   模块断电 5 秒重上电后新波特率生效；总线两侧必须同步改，否则
 *         失联（失联后以出厂默认波特率重新寻回：250k，钣金外壳 500k）。
 */
bool XCanIoModule_writeBaudCode(XCanIoModule* self, XCanIoModuleBaud baudCode, int32_t timeoutMs);

/**
 * @brief 写主动上传间隔（功能码 0x04 子码 0xB3）。
 * @param self 驱动对象。
 * @param intervalMs 上报间隔毫秒（最小 5；0=关闭主动上传）。
 * @param timeoutMs 同步超时（毫秒）。
 * @return 命令发送成功返回 true。
 * @note   开启后模块周期主动上报状态帧——经本类 framesReceived 订阅链路
 *         刷新缓存并发射 inputStateChanged / relayStateChanged 信号。
 */
bool XCanIoModule_writeUploadInterval(XCanIoModule* self, uint16_t intervalMs, int32_t timeoutMs);

#ifdef __cplusplus
}
#endif

#endif /* XCANIOMODULE_H */
