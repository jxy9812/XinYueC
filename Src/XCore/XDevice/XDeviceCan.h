/**
 * @file       XDeviceCan.h
 * @brief      CAN 总线统一设备类（XDevice 体系；统一 XFd 文件描述符管理）。
 * @details    分层（跨平台框架只碰本头的 XFd 门面，零平台感知）：
 *
 *               业务（任意平台）
 *                 -> XDeviceCan（本文件：平台无关骨架 + 数据类型 + 钩子声明）
 *                    -> Drive/<平台>/Device/Can/XDeviceCan_<平台>.c（钩子实现；
 *                       Windows 为 candleLight/gs_usb + 常驻异步读）
 *                    -> Drive/Unsupported/.../XDeviceCan_unsupported.c（安全桩）
 *
 *             CAN 是**帧语义**设备：read/write 字节流虚槽不重载，帧收发与
 *             控制统一走 XDevice_control 命令（同 XDeviceUsbHost 把控制传
 *             输做成命令的口径），并配便捷函数直发。
 *
 *             接收为常驻异步模型（Windows 平台）：start 后 USB 读请求常挂
 *             设备，数据到达即由完成回调解析入队（零轮询），receive 只消费
 *             软件队列（锁内微秒级），空队列在信号量上限时/无限等待。
 *
 *             数据类型沿用原 XCan 平台契约的命名（XCAN_* 宏 / XCanFrame 等，
 *             2026-12-02 自 Src/XCore/XPlatform/XCan.h 按实际消费合并——
 *             去掉不透明句柄/原生句柄/无消费宏与废弃函数声明），**平台差异
 *             全部收敛为 XDeviceCan_platform* 钩子**（本文件尾部声明，由
 *             Drive 侧实现；本文件只声明不实现）。
 */
#ifndef XDEVICECAN_H
#define XDEVICECAN_H

#include "XDevice.h"
#include "XDevice_config.h"

#if XDEVICE_ON && XDEVICE_CAN_ON

/* ==========================================================================
 * 常量（自原 XCan 平台契约按需合并）
 * ========================================================================== */
/** @brief Classical CAN 最大有效负载长度，单位字节。 */
#define XCAN_CLASSIC_DATA_LENGTH 8u

/** @brief CAN FD 最大有效负载长度，单位字节。 */
#define XCAN_FD_DATA_LENGTH 64u

/** @brief CAN 标识符最大值，适用于 11 位标准帧。 */
#define XCAN_STANDARD_ID_MAX UINT32_C(0x000007ff)

/** @brief CAN 标识符最大值，适用于 29 位扩展帧。 */
#define XCAN_EXTENDED_ID_MAX UINT32_C(0x1fffffff)

/** @brief 接收时间戳不可用时使用的值。 */
#define XCAN_TIMESTAMP_INVALID UINT64_MAX

/** @brief 发送帧中表示由后端自动计算 DLC 的值。 */
#define XCAN_DLC_AUTO UINT8_C(0xff)

/** @brief 添加过滤器后端自动分配过滤器标识时返回的无效值。 */
#define XCAN_INVALID_FILTER_ID UINT32_MAX

/* ==========================================================================
 * 数据类型（自原 XCan 平台契约按需合并）
 * ========================================================================== */
/**
 * @brief CAN 帧标识符格式。
 */
typedef enum XCanIdFormat {
    XCanIdFormat_Standard = 0, /**< 11 位标准标识符。 */
    XCanIdFormat_Extended      /**< 29 位扩展标识符。 */
} XCanIdFormat;

/**
 * @brief CAN 帧类型。
 */
typedef enum XCanFrameType {
    XCanFrameType_Data = 0, /**< 数据帧。 */
    XCanFrameType_Remote,   /**< 远程帧，仅 Classical CAN 支持。 */
    XCanFrameType_Error     /**< 错误帧或控制器错误事件映射帧。 */
} XCanFrameType;

/**
 * @brief CAN 帧标志。
 * @details 标志可以按位组合。发送时调用者只能设置当前后端和帧格式支持
 *          的标志；接收时后端将总线上的控制位和本地回显状态写入这些标志。
 */
typedef enum XCanFrameFlag {
    XCanFrameFlag_None = 0,                    /**< 无特殊标志。 */
    XCanFrameFlag_FlexibleDataRate = 1u << 0,  /**< CAN FD 帧。 */
    XCanFrameFlag_BitrateSwitch = 1u << 1,     /**< CAN FD 数据段使用更高位速率。 */
    XCanFrameFlag_ErrorStateIndicator = 1u << 2, /**< CAN FD ESI 状态位。 */
    XCanFrameFlag_LocalEcho = 1u << 3,         /**< 本帧是本地发送回显。 */
    XCanFrameFlag_ErrorPassive = 1u << 4,      /**< 接收时表示控制器处于 Error Passive。 */
    XCanFrameFlag_BusOff = 1u << 5            /**< 接收时表示控制器处于 Bus Off。 */
} XCanFrameFlag;

/** @brief XCanFrameFlag 按位组合后的 CAN 帧标志集合。 */
typedef uint32_t XCanFrameFlags;

/**
 * @brief CAN 控制器工作模式。
 * @details 模式是互斥配置。额外行为使用 XCanConfigFlag 表达。
 */
typedef enum XCanMode {
    XCanMode_Normal = 0, /**< 正常收发模式。 */
    XCanMode_Loopback,   /**< 内部回环模式，不要求总线上有其他节点。 */
    XCanMode_ListenOnly, /**< 只监听总线，不主动发送 ACK 或数据。 */
    XCanMode_Restricted  /**< 受限正常模式，具体语义由后端和硬件定义。 */
} XCanMode;

/**
 * @brief CAN 帧格式配置。
 */
typedef enum XCanFrameFormat {
    XCanFrameFormat_Classical = 0, /**< 只允许 Classical CAN 帧。 */
    XCanFrameFormat_FlexibleDataRate, /**< 允许 CAN FD 帧。 */
    XCanFrameFormat_Auto             /**< 由后端按硬件默认值选择。 */
} XCanFrameFormat;

/**
 * @brief CAN 控制器配置标志。
 * @details 标志可以按位组合。后端不支持的标志必须使打开或配置操作失败。
 */
typedef enum XCanConfigFlag {
    XCanConfigFlag_None = 0,                    /**< 无特殊配置。 */
    XCanConfigFlag_AutoRestart = 1u << 0,       /**< Bus Off 后自动尝试恢复。 */
    XCanConfigFlag_OneShot = 1u << 1,           /**< 发送失败时不自动重试。 */
    XCanConfigFlag_ReceiveOwn = 1u << 2,        /**< 接收本控制器发送的本地回显。 */
    XCanConfigFlag_Timestamp = 1u << 3,         /**< 为接收帧提供硬件或软件时间戳。 */
    XCanConfigFlag_ErrorFrames = 1u << 4,       /**< 接收错误帧或错误事件。 */
    XCanConfigFlag_NonIsoCanFd = 1u << 5,       /**< 使用非 ISO CAN FD 格式。 */
    XCanConfigFlag_DisableAutomaticRetransmission = 1u << 6, /**< 禁用自动重发。 */
    XCanConfigFlag_ListenErrorFrames = 1u << 7 /**< 将总线错误作为事件回调。 */
} XCanConfigFlag;

/** @brief XCanConfigFlag 按位组合后的 CAN 控制器配置标志集合。 */
typedef uint32_t XCanConfigFlags;

/**
 * @brief CAN 后端能力位标志。
 * @details 后端必须报告当前控制器和驱动实际支持的能力，而不是报告接口
 *          中存在的所有函数。能力位可以按位组合。
 */
typedef enum XCanFeature {
    XCanFeature_None = 0,                    /**< 没有可报告的能力。 */
    XCanFeature_ClassicalCan = 1u << 0,      /**< 支持 Classical CAN。 */
    XCanFeature_CanFd = 1u << 1,             /**< 支持 CAN FD。 */
    XCanFeature_BitrateConfiguration = 1u << 2, /**< 支持通过本接口配置位时序。 */
    XCanFeature_SamplePointConfiguration = 1u << 3, /**< 支持配置采样点。 */
    XCanFeature_Loopback = 1u << 4,          /**< 支持内部回环模式。 */
    XCanFeature_ListenOnly = 1u << 5,        /**< 支持只监听模式。 */
    XCanFeature_RestrictedMode = 1u << 6,   /**< 支持受限正常模式。 */
    XCanFeature_OneShot = 1u << 7,           /**< 支持单次发送模式。 */
    XCanFeature_ReceiveOwn = 1u << 8,        /**< 支持接收本地发送回显。 */
    XCanFeature_Filters = 1u << 9,           /**< 支持接收过滤器。 */
    XCanFeature_HardwareFilters = 1u << 10,  /**< 过滤器由硬件执行。 */
    XCanFeature_ErrorFrames = 1u << 11,      /**< 支持接收错误帧或错误事件。 */
    XCanFeature_BusStatus = 1u << 12,        /**< 支持读取总线状态和错误计数。 */
    XCanFeature_AutoRestart = 1u << 13,      /**< 支持 Bus Off 自动恢复。 */
    XCanFeature_Timestamp = 1u << 14,       /**< 支持接收时间戳。 */
    XCanFeature_EventCallback = 1u << 15,   /**< 支持事件回调。 */
    XCanFeature_ProcessEvents = 1u << 16,   /**< 支持由 processEvents 分发事件。 */
    XCanFeature_NativeHandle = 1u << 17,    /**< 支持获取借用的原生句柄。 */
    XCanFeature_MultipleFilters = 1u << 18, /**< 支持同时安装多个过滤器。 */
    XCanFeature_BusRecovery = 1u << 19      /**< 支持显式执行 Bus Off 恢复。 */
} XCanFeature;

/** @brief XCanFeature 按位组合后的 CAN 后端能力集合。 */
typedef uint32_t XCanFeatures;

/**
 * @brief CAN 总线状态。
 */
typedef enum XCanBusState {
    XCanBusState_Unknown = 0, /**< 后端无法确定状态。 */
    XCanBusState_Stopped,     /**< 控制器已打开但尚未启动，或已经停止。 */
    XCanBusState_ErrorActive, /**< 错误主动状态。 */
    XCanBusState_ErrorWarning, /**< 错误警告状态。 */
    XCanBusState_ErrorPassive, /**< 错误被动状态。 */
    XCanBusState_BusOff,      /**< 控制器已经进入 Bus Off。 */
    XCanBusState_Recovering   /**< 后端正在执行 Bus Off 恢复。 */
} XCanBusState;

/**
 * @brief CAN 通用错误。
 * @details 后端可以同时保存原生错误码，调用者通过 XCan_nativeError 获取。
 */
typedef enum XCanError {
    XCanError_None = 0,             /**< 没有错误。 */
    XCanError_InvalidArgument,      /**< 参数为 NULL、越界或组合无效。 */
    XCanError_NotOpen,              /**< 句柄尚未打开控制器资源。 */
    XCanError_AlreadyOpen,          /**< 句柄已经打开。 */
    XCanError_NotStarted,           /**< 控制器尚未启动。 */
    XCanError_AlreadyStarted,       /**< 控制器已经启动。 */
    XCanError_Unsupported,          /**< 当前控制器或后端不支持该能力。 */
    XCanError_Busy,                 /**< 控制器、队列或过滤器资源正在使用。 */
    XCanError_Timeout,              /**< 等待发送、接收或状态变化超时。 */
    XCanError_WouldBlock,           /**< 非阻塞操作当前不能立即完成。 */
    XCanError_BusOff,               /**< 总线已经 Bus Off，不能继续发送。 */
    XCanError_ArbitrationLost,      /**< 发送仲裁丢失。 */
    XCanError_ErrorPassive,         /**< 控制器处于 Error Passive。 */
    XCanError_BusError,             /**< 检测到总线错误。 */
    XCanError_Overflow,             /**< 硬件或软件接收队列溢出。 */
    XCanError_Underrun,             /**< 发送队列或硬件资源不足。 */
    XCanError_PermissionDenied,     /**< 当前进程没有访问 CAN 设备的权限。 */
    XCanError_Interrupted,          /**< 等待操作被系统或后端中断。 */
    XCanError_Hardware,              /**< CAN 控制器或收发器发生硬件错误。 */
    XCanError_Io,                   /**< 底层驱动或设备 I/O 失败。 */
    XCanError_Closed,               /**< 资源已经关闭或设备已经断开。 */
    XCanError_Unknown               /**< 未分类错误。 */
} XCanError;

/**
 * @brief CAN 同步收发结果。
 * @details Success 表示完整发送或成功取出一帧。Timeout 表示在正数超时时间
 *          内没有完成；WouldBlock 表示 timeoutMs 为 0 且操作不能立即完成。
 *          更具体的失败原因通过 XCan_lastError 获取。
 */
typedef enum XCanIoResult {
    XCanIoResult_Error = -1,  /**< 操作失败，详细原因见 XCan_lastError。 */
    XCanIoResult_Timeout = 0, /**< 等待超时，未完成本次操作。 */
    XCanIoResult_Success = 1, /**< 操作成功。 */
    XCanIoResult_WouldBlock  /**< 非阻塞操作当前不能立即完成。 */
} XCanIoResult;

/**
 * @brief CAN 事件处理结果。
 */
typedef enum XCanProcessResult {
    XCanProcessResult_Error = -1,  /**< 事件处理失败。 */
    XCanProcessResult_Timeout = 0, /**< 在指定时间内没有待处理事件。 */
    XCanProcessResult_Event = 1    /**< 至少分发了一个事件。 */
} XCanProcessResult;

/**
 * @brief CAN 回调执行上下文。
 * @details STM32 裸机后端可能在 ISR 中回调，ESP32 后端可能在驱动任务中
 *          回调，Linux/Windows 后端也可能在 processEvents 调用线程中回调。
 */
typedef enum XCanCallbackContext {
    XCanCallbackContext_Unknown = 0, /**< 后端无法说明执行上下文。 */
    XCanCallbackContext_Interrupt,   /**< 中断上下文，禁止阻塞或分配内存。 */
    XCanCallbackContext_Task,        /**< RTOS 任务或普通线程上下文。 */
    XCanCallbackContext_Process      /**< XCan_processEvents 调用线程。 */
} XCanCallbackContext;

/**
 * @brief CAN 逻辑通道。
 * @details controller 和 channel 由板级配置或平台后端定义。Linux 可以将
 *          name 映射为 SocketCAN 接口名，例如 can0；Windows 可以将 name
 *          映射为供应商适配器通道；STM32/ESP32 通常使用 controller 和
 *          channel 数字。name 仅作展示用途，后端不需要保存。
 */
typedef struct XCanChannel {
    uint32_t m_controller; /**< CAN 控制器逻辑编号。 */
    uint32_t m_channel;    /**< 控制器内通道逻辑编号。 */
    const char* m_name;    /**< 可选 UTF-8 平台名称；可为 NULL。 */
} XCanChannel;

/**
 * @brief CAN 单阶段位时序配置。
 * @details bitrate 以 bit/s 为单位。samplePointPermille 为千分比，例如
 *          875 表示 87.5%；填 0 表示由后端自动选择。其余字段为可选的
 *          精确时序约束，填 0 表示不指定。后端不支持精确时序时，可以只
 *          使用 bitrate 和 samplePointPermille。
 */
typedef struct XCanBitTiming {
    uint32_t m_bitrate;              /**< 目标位速率，单位 bit/s，0 表示自动。 */
    uint16_t m_samplePointPermille;  /**< 采样点千分比，0 表示自动。 */
    uint16_t m_syncJumpWidth;        /**< 同步跳转宽度，0 表示自动。 */
    uint16_t m_timeSegment1;         /**< 时间段 1，0 表示自动。 */
    uint16_t m_timeSegment2;         /**< 时间段 2，0 表示自动。 */
    uint16_t m_prescaler;            /**< 时钟预分频值，0 表示自动。 */
} XCanBitTiming;

/**
 * @brief CAN 控制器配置。
 * @details create 会复制结构体内容。m_name 是调用期间借用字符串；队列长度
 *          为 0 时使用后端默认值。nominalTiming 是 Classical CAN 和 CAN FD
 *          仲裁段位时序，dataTiming 只用于 CAN FD 数据段，Classic CAN 下必须
 *          保持全 0。flags 中的能力必须由后端通过 XCan_features 报告。
 */
typedef struct XCanConfig {
    XCanChannel m_channel;          /**< 逻辑控制器、通道和可选平台名称。 */
    XCanFrameFormat m_frameFormat;  /**< Classical CAN、CAN FD 或自动选择。 */
    XCanMode m_mode;                /**< 控制器工作模式。 */
    XCanBitTiming m_nominalTiming;  /**< 仲裁段位时序。 */
    XCanBitTiming m_dataTiming;     /**< CAN FD 数据段位时序。 */
    uint32_t m_rxQueueLength;       /**< 接收队列长度，0 表示后端默认值。 */
    uint32_t m_txQueueLength;       /**< 发送队列长度，0 表示后端默认值。 */
    uint32_t m_autoRestartDelayMs;  /**< 自动恢复延迟；0 使用后端默认值。 */
    XCanConfigFlags m_flags;        /**< XCanConfigFlag 按位组合。 */
    uint32_t m_reserved[2];         /**< 保留字段，当前必须全部为 0。 */
} XCanConfig;

/**
 * @brief CAN 帧。
 * @details m_length 表示实际数据字节数；接收帧的 m_dlc 保存原始 DLC，发送
 *          帧将 m_dlc 设置为 XCAN_DLC_AUTO 时由后端根据 m_length 计算。CAN FD
 *          的 9、10、11、12、13、14、15 DLC 分别对应 12、16、20、24、32、
 *          48、64 字节，后端可以按协议补齐数据。Remote 帧的 m_length 表示
 *          请求长度，m_data 不使用。Error 帧的 m_data 内容由后端定义。
 */
typedef struct XCanFrame {
    uint32_t m_id;                  /**< 11 位或 29 位 CAN 标识符。 */
    XCanIdFormat m_idFormat;        /**< 标识符格式。 */
    XCanFrameType m_type;           /**< 数据帧、远程帧或错误帧。 */
    XCanFrameFlags m_flags;         /**< XCanFrameFlag 按位组合。 */
    uint8_t m_length;               /**< 实际数据长度或 Remote 请求长度。 */
    uint8_t m_dlc;                  /**< 原始 DLC；发送时可使用 XCAN_DLC_AUTO。 */
    uint8_t m_reserved[2];          /**< 保留字段，当前必须全部为 0。 */
    uint64_t m_timestampUs;         /**< 接收时间戳，单位微秒；不可用时为无效值。 */
    uint8_t m_data[XCAN_FD_DATA_LENGTH]; /**< 数据区；未使用部分必须置 0。 */
} XCanFrame;

/**
 * @brief 接收过滤器的帧类型匹配方式。
 */
typedef enum XCanFilterFrameType {
    XCanFilterFrameType_All = 0, /**< 匹配所有允许的帧类型。 */
    XCanFilterFrameType_Data,     /**< 只匹配数据帧。 */
    XCanFilterFrameType_Remote,   /**< 只匹配远程帧。 */
    XCanFilterFrameType_Error     /**< 只匹配错误帧。 */
} XCanFilterFrameType;

/**
 * @brief CAN 过滤器标志。
 */
typedef enum XCanFilterFlag {
    XCanFilterFlag_None = 0,   /**< 无特殊行为。 */
    XCanFilterFlag_Invert = 1u << 0 /**< 对本过滤器匹配结果取反。 */
} XCanFilterFlag;

/** @brief XCanFilterFlag 按位组合后的 CAN 接收过滤器标志集合。 */
typedef uint32_t XCanFilterFlags;

/**
 * @brief CAN 接收过滤器。
 * @details 普通掩码匹配规则为：
 *          (frame.id & m_mask) == (m_id & m_mask)。m_mask 为 0 时匹配指定
 *          标识符格式下的全部帧。m_idFormat、m_frameType 和 m_flags 还会
 *          参与匹配。硬件不支持的复杂过滤器必须返回 Unsupported，不能
 *          静默扩大接收范围。
 */
typedef struct XCanFilter {
    uint32_t m_id;                 /**< 过滤器标识符。 */
    uint32_t m_mask;               /**< 标识符掩码，0 表示该格式全部标识符。 */
    XCanIdFormat m_idFormat;       /**< 标准或扩展标识符格式。 */
    XCanFilterFrameType m_frameType; /**< 数据、远程、错误或全部帧。 */
    XCanFilterFlags m_flags;       /**< XCanFilterFlag 按位组合。 */
} XCanFilter;

/**
 * @brief CAN 总线状态和错误计数快照。
 * @details 计数值是后端或硬件提供的快照，不保证在两次调用之间保持一致。
 *          不支持某个计数的后端应将对应值设置为 UINT32_MAX。
 */
typedef struct XCanStatus {
    XCanBusState m_state;           /**< 当前总线状态。 */
    uint32_t m_receiveErrorCount;   /**< 接收错误计数。 */
    uint32_t m_transmitErrorCount;  /**< 发送错误计数。 */
    uint32_t m_rxPending;           /**< 待处理接收帧数；未知时为 UINT32_MAX。 */
    uint32_t m_txPending;           /**< 待处理发送帧数；未知时为 UINT32_MAX。 */
    uint32_t m_nativeFlags;         /**< 后端原生状态位，公共层不解释。 */
} XCanStatus;

/**
 * @brief CAN 事件类型。
 */
typedef enum XCanEventType {
    XCanEventType_FrameReceived = 0, /**< 收到一帧。 */
    XCanEventType_FrameTransmitted,   /**< 一帧已经完成发送。 */
    XCanEventType_BusStateChanged,    /**< 总线状态发生变化。 */
    XCanEventType_Error               /**< 控制器或总线发生错误。 */
} XCanEventType;

/**
 * @brief CAN 事件快照。
 * @details 事件指针只在回调执行期间有效。FrameReceived 和 FrameTransmitted
 *          使用 m_frame；其他事件只保证 m_status、m_error 和 m_nativeError
 *          有效。未使用字段由后端置零。
 */
typedef struct XCanEvent {
    XCanEventType m_type;            /**< 事件类型。 */
    XCanCallbackContext m_context;   /**< 本次回调的执行上下文。 */
    XCanFrame m_frame;               /**< 收发事件对应的帧。 */
    XCanStatus m_status;             /**< 事件发生时的总线状态快照。 */
    XCanError m_error;               /**< 通用错误；无错误时为 None。 */
    int32_t m_nativeError;           /**< 平台原生错误码；无错误时为 0。 */
} XCanEvent;

/**
 * @brief CAN 事件回调函数类型。
 * @param can 产生事件的 CAN 句柄；借用，回调期间有效，不能释放。
 * @param event 事件快照；借用，仅在回调期间有效，不能异步保存。
 * @param userData 注册回调时传入的用户数据；后端只借用，不负责释放。
 * @return 无。中断上下文中不得调用可能阻塞的 API。
 */
typedef void (*XCanEventCallback)(void* can, const XCanEvent* event, void* userData);
/**
 * @brief CAN 默认控制器配置。
 * @details 默认使用逻辑通道 0、500 kbit/s Classical CAN、正常模式和后端
 *          默认队列。使用该宏初始化后，调用者仍应根据实际硬件修改通道。
 */
#define XCAN_CONFIG_INIT                                                        {                                                                               { 0u, 0u, NULL }, XCanFrameFormat_Classical, XCanMode_Normal,               { 500000u, 0u, 0u, 0u, 0u, 0u },                                            { 0u, 0u, 0u, 0u, 0u, 0u }, 0u, 0u, 0u, XCanConfigFlag_None,                { 0u, 0u }                                                              }

/**
 * @brief CAN 数据帧默认值。
 * @details 默认创建标准 Classical CAN 数据帧，标识符为 0，数据长度为 0，
 *          DLC 由后端自动计算，时间戳标记为不可用。
 */
#define XCAN_FRAME_INIT                                                          {                                                                               0u, XCanIdFormat_Standard, XCanFrameType_Data, XCanFrameFlag_None,          0u, XCAN_DLC_AUTO, { 0u, 0u }, XCAN_TIMESTAMP_INVALID,                      { 0u }                                                                  }

/**
 * @brief CAN 掩码过滤器默认值。
 * @details 默认匹配指定标识符格式下的全部帧；调用者可以设置 m_id 和
 *          m_mask，将匹配范围收窄到目标标识符。
 */
#define XCAN_FILTER_INIT                                                         { 0u, 0u, XCanIdFormat_Standard, XCanFilterFrameType_All,                      XCanFilterFlag_None }

/* ==========================================================================
 * 设备类专有（属性 / 命令 / 打开选项 / 上下文 / 类四件套 / 便捷 API）
 * ========================================================================== */
/** @brief 专有属性（从 XDeviceProperty_Count 起编号）。 */
typedef enum {
    XDeviceCanProperty_BitRate = XDeviceProperty_Count,   /**< 位速率 bps（uint32）。 */
    XDeviceCanProperty_SamplePoint,                       /**< 采样点千分比（uint16）。 */
    XDeviceCanProperty_Mode,                              /**< XCanMode（int）。 */
    XDeviceCanProperty_FrameFormat,                       /**< XCanFrameFormat（int）。 */
    XDeviceCanProperty_ChannelIndex,                      /**< 逻辑通道号（uint32）。 */
    XDeviceCanProperty_Status                             /**< XCanStatus 值。 */
} XDeviceCanProperty;

/** @brief 专有命令（从 XDeviceCommand_Count 起编号；XDevice_control 分派）。 */
typedef enum {
    XDeviceCanCommand_Start = XDeviceCommand_Count,       /* 启动参与总线。 */
    XDeviceCanCommand_Stop,                               /* 停发 RESET。 */
    XDeviceCanCommand_SendFrame,        /* in: const XCanFrame*, int32_t timeoutMs。 */
    XDeviceCanCommand_ReceiveFrame,     /* in: int32_t timeoutMs; out: XCanFrame*, XCanIoResult*。 */
    XDeviceCanCommand_AddFilter,        /* in: const XCanFilter*; out: uint32_t*。 */
    XDeviceCanCommand_RemoveFilter,     /* in: uint32_t filterId。 */
    XDeviceCanCommand_RecoverBus,       /* Bus Off 恢复。 */
    XDeviceCanCommand_GetStatus,        /* out: XCanStatus*。 */
    XDeviceCanCommand_GetFeatures,      /* out: XCanFeatures*。 */
    XDeviceCanCommand_ClearTransmitQueue,
    XDeviceCanCommand_ClearReceiveQueue,
    XDeviceCanCommand_ClearFilters       /* 清全部接收过滤器。 */
} XDeviceCanCommand;

/** @brief CAN 设备打开选项；首成员必须为 XDeviceOpenOptions。 */
typedef struct XDeviceCanOpenOptions
{
    XDeviceOpenOptions m_base;            /**< 通用打开选项（m_target 可选接口名）。 */
    uint32_t m_bitrate;                   /**< 位速率 bps；0 取缺省 500000。 */
    uint16_t m_samplePointPermille;       /**< 采样点千分比；0 取缺省 875。 */
    XCanMode m_mode;                      /**< Normal / Loopback / ListenOnly。 */
    XCanFrameFormat m_frameFormat;        /**< Classical / FD / Auto。 */
    uint32_t m_channel;                   /**< gs_usb 逻辑通道号（缺省 0）。 */
    uint32_t m_rxQueueLength;             /**< 接收队列上限；0 取后端缺省 64。 */
    uint32_t m_txQueueLength;             /**< 发送队列上限；0 取后端缺省。 */
    XCanConfigFlags m_flags;              /**< XCanConfigFlag 按位组合。 */
} XDeviceCanOpenOptions;

/** @brief 初始化打开选项安全默认值（500k / 87.5% / Normal / Classical）。 */
void XDeviceCanOpenOptions_init(XDeviceCanOpenOptions* options);

/** @brief CAN 设备打开上下文；平台句柄不透明，由钩子解释。 */
typedef struct XDeviceCanContext
{
    XDeviceContext m_base;                /**< 通用设备上下文，首成员。 */
    void* m_platform;                     /**< 平台钩子句柄（open 创建，close 销毁）。 */
    XCanConfig m_config;                  /**< 生效配置副本（诊断/getProperty）。 */
} XDeviceCanContext;

/** @brief 类对象；基类必须是第一个成员。 */
typedef struct XDeviceCan
{
    XDevice m_base;
} XDeviceCan;

/* ---- 类四件套（框架惯例） ---- */
XVtable* XDeviceCan_class_init(void);
void XDeviceCan_init(XDeviceCan* self);
XDeviceCan* XDeviceCan_create(void);
bool XDeviceCan_register(void);

/* ---- 便捷 API（XFd 门面；转发 XDevice_control） ---- */
/** @brief 按类别名 "can" 打开；返回统一句柄，用完 XDeviceCan_canClose。 */
#define XDeviceCan_open(options, error)     XDevice_openClass("can", (const XDeviceOpenOptions*)(options), (error))

/** @brief 关闭设备（门面转发；上下文与 fd 由门面统一回收）。 */
#define XDeviceCan_canClose(fd) XDevice_close(fd)

XCanIoResult XDeviceCan_send(XFd fd, const XCanFrame* frame, int32_t timeoutMs);
XCanIoResult XDeviceCan_receive(XFd fd, XCanFrame* frame, int32_t timeoutMs);
bool XDeviceCan_start(XFd fd);
bool XDeviceCan_stop(XFd fd);
bool XDeviceCan_getStatus(XFd fd, XCanStatus* status);
XCanFeatures XDeviceCan_features(XFd fd);
bool XDeviceCan_addFilter(XFd fd, const XCanFilter* filter, uint32_t* filterId);
bool XDeviceCan_removeFilter(XFd fd, uint32_t filterId);
bool XDeviceCan_recoverBus(XFd fd);
/** @brief 清全部接收过滤器。 */
void XDeviceCan_clearFilters(XFd fd);

/* ==========================================================================
 * 平台钩子（本文件只声明；Drive/<平台>/Device/Can/ 实现，Unsupported 提供桩）
 * ========================================================================== */
/** @brief 创建平台句柄（只建软件状态，不占用硬件）；失败返回 NULL 并填 error。
 * @param interfaceName_utf8 接口名 UTF-8（如 "can0"，来自打开选项 m_target）；
 *        可为 NULL（无接口名语义的平台，如 gs_usb 按 VID/PID 寻址）。 */
void* XDeviceCan_platformCreateContext(const XCanConfig* config,
                                       const char* interfaceName_utf8, int* error);
/** @brief 销毁平台句柄（含仍打开的资源；可为 NULL）。 */
void XDeviceCan_platformDeleteContext(void* platform);
/** @brief 打开硬件（成功后处于 Stopped 态，等待 platformStart）。 */
bool XDeviceCan_platformOpen(void* platform);
/** @brief 关闭硬件（停收发；句柄保留可再 Open）。 */
void XDeviceCan_platformClose(void* platform);
/** @brief 启动参与总线（下发位时序 + START + 启动常驻异步接收）。 */
bool XDeviceCan_platformStart(void* platform);
/** @brief 停止（下发 RESET + 停常驻接收）。 */
void XDeviceCan_platformStop(void* platform);
/** @brief 同步发送一帧。 */
XCanIoResult XDeviceCan_platformSend(void* platform, const XCanFrame* frame, int32_t timeoutMs);
/** @brief 接收一帧（消费常驻异步读入队的软件队列）。 */
XCanIoResult XDeviceCan_platformReceive(void* platform, XCanFrame* frame, int32_t timeoutMs);
/** @brief 总线状态快照。 */
bool XDeviceCan_platformGetStatus(void* platform, XCanStatus* status);
/** @brief 后端能力位。 */
XCanFeatures XDeviceCan_platformFeatures(void* platform);
/** @brief 添加接收过滤器。 */
bool XDeviceCan_platformAddFilter(void* platform, const XCanFilter* filter, uint32_t* filterId);
/** @brief 删除接收过滤器。 */
bool XDeviceCan_platformRemoveFilter(void* platform, uint32_t filterId);
/** @brief 请求 Bus Off 恢复。 */
bool XDeviceCan_platformRecoverBus(void* platform);
/** @brief 清发送队列。 */
bool XDeviceCan_platformClearTransmitQueue(void* platform);
/** @brief 清接收队列。 */
bool XDeviceCan_platformClearReceiveQueue(void* platform);
/** @brief 清全部接收过滤器。 */
void XDeviceCan_platformClearFilters(void* platform);

#ifdef __cplusplus
}
#endif

#endif /* XDEVICE_ON && XDEVICE_CAN_ON */

#endif /* XDEVICECAN_H */
