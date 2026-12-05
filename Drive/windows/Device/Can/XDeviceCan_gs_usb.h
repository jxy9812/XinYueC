/**
 * @file       XCan_gs_usb.h
 * @brief      gs_usb 协议常量与帧布局（candleLight / Geschwister Schneider USB-CAN 固件）。
 * @details    candleLight 开源固件（VID 1D50:PID 606F，本机已插入的 USB-CAN 适配器）
 *             与 Geschwister Schneider USB2CAN 共用一套 gs_usb 协议：USB 控制传输做
 *             配置（位时序 / 模式 / 能力查询），Bulk IN/OUT 端点做 CAN 帧收发。
 *
 *             所有多字节字段固定**小端**字节序——candleLight 固件不支持
 *             GS_USB_BREQ_HOST_FORMAT 的字节序协商，整机按 little-endian 交换。
 *
 *             本头只含整数常量，不含任何平台 API、不含结构体对齐假设（帧与位时序
 *             一律用字节缓冲 + 显式小端读写，规避 packed 结构的编译器差异），
 *             仅供 XCan 后端实现内部使用。
 *
 * @note       协议逐值转写自 Linux 内核 drivers/net/can/usb/gs_usb.c 与
 *             include/linux/can/usb/gs_usb.h；字段含义以该处为准。
 */
#ifndef XCAN_GS_USB_H
#define XCAN_GS_USB_H

#ifdef __cplusplus
extern "C" {
#endif

/* ==========================================================================
 * USB 控制请求 bRequest（GS_USB_BREQ_*）
 * 注意：编号必须与 Linux gs_usb.c 的 enum gs_usb_breq 逐值一致
 *      （2026-12-02 实测：MODE 写成 3 会被固件 STALL——真机验证口径）。
 * ========================================================================== */
#define XCAN_GS_USB_BREQ_HOST_FORMAT      0u
#define XCAN_GS_USB_BREQ_BITTIMING        1u
#define XCAN_GS_USB_BREQ_MODE             2u
#define XCAN_GS_USB_BREQ_BERR             3u
#define XCAN_GS_USB_BREQ_BT_CONST         4u
#define XCAN_GS_USB_BREQ_DEVICE_CONFIG    5u
#define XCAN_GS_USB_BREQ_TIMESTAMP        6u
#define XCAN_GS_USB_BREQ_IDENTIFY         7u
#define XCAN_GS_USB_BREQ_GET_USER_ID      8u
#define XCAN_GS_USB_BREQ_SET_USER_ID      9u
#define XCAN_GS_USB_BREQ_DATA_BITTIMING   10u
#define XCAN_GS_USB_BREQ_BT_CONST_EXT     11u
#define XCAN_GS_USB_BREQ_SET_TERMINATION  12u
#define XCAN_GS_USB_BREQ_GET_TERMINATION  13u
#define XCAN_GS_USB_BREQ_GET_STATE        14u

/* bmRequestType = USB_DIR | USB_TYPE_VENDOR(0x40) | USB_RECIP_INTERFACE(0x01) */
#define XCAN_GS_USB_REQTYPE_OUT           0x41u
#define XCAN_GS_USB_REQTYPE_IN            0xC1u

/* ==========================================================================
 * 通道模式（GS_USB_BREQ_MODE 的 wValue）
 * ========================================================================== */
#define XCAN_GS_MODE_RESET                0u
#define XCAN_GS_MODE_START                1u

/* gs_device_mode.flags 模式标志位 */
#define XCAN_GS_FLAG_NORMAL               0u
#define XCAN_GS_FLAG_LISTEN_ONLY          (1u << 0)
#define XCAN_GS_FLAG_LOOP_BACK            (1u << 1)
#define XCAN_GS_FLAG_TRIPLE_SAMPLE        (1u << 2)
#define XCAN_GS_FLAG_ONE_SHOT             (1u << 3)
#define XCAN_GS_FLAG_HW_TIMESTAMP         (1u << 4)
#define XCAN_GS_FLAG_FD                   (1u << 8)

/* gs_device_config.feature 能力位 */
#define XCAN_GS_FEATURE_LISTEN_ONLY       (1u << 0)
#define XCAN_GS_FEATURE_LOOP_BACK         (1u << 1)
#define XCAN_GS_FEATURE_TRIPLE_SAMPLE     (1u << 2)
#define XCAN_GS_FEATURE_ONE_SHOT          (1u << 3)
#define XCAN_GS_FEATURE_HW_TIMESTAMP      (1u << 4)
#define XCAN_GS_FEATURE_IDENTIFY          (1u << 5)
#define XCAN_GS_FEATURE_USER_ID           (1u << 6)
#define XCAN_GS_FEATURE_PAD_PKTS          (1u << 7)
#define XCAN_GS_FEATURE_FD                (1u << 8)

/* ==========================================================================
 * CAN 帧 ID 标志（与 Linux linux/can.h 同值，gs_usb 固件直接复用）
 * ========================================================================== */
#define XCAN_GS_EFF_FLAG                  0x80000000u /**< 扩展帧（29 位 ID）。 */
#define XCAN_GS_RTR_FLAG                  0x40000000u /**< 远程帧。 */
#define XCAN_GS_ERR_FLAG                  0x20000000u /**< 错误帧。 */
#define XCAN_GS_STD_ID_MASK               0x000007FFu
#define XCAN_GS_EXT_ID_MASK               0x1FFFFFFFu

/* ==========================================================================
 * 端点与帧布局
 * ========================================================================== */
#define XCAN_GS_EP_IN                     1u   /**< Bulk IN 端点号（设备 -> 主机）。 */
#define XCAN_GS_EP_OUT                    2u   /**< Bulk OUT 端点号（主机 -> 设备）。 */

/* gs_host_frame(Classic) = echo_id(4) + can_id(4) + dlc(1) + channel(1)
 *                          + flags(1) + reserved(1) + data[8]
 * 共 20 字节；candleLight 固件按 CLASSIC 帧长（8 字节数据）收发。 */
#define XCAN_GS_HF_PREFIX_SIZE            12u
#define XCAN_GS_HF_CLASSIC_DATA           8u
#define XCAN_GS_HF_CLASSIC_SIZE           (XCAN_GS_HF_PREFIX_SIZE + XCAN_GS_HF_CLASSIC_DATA)

/* echo_id / can_id 在帧内的字节偏移 */
#define XCAN_GS_HF_OFF_ECHO               0u
#define XCAN_GS_HF_OFF_ID                 4u
#define XCAN_GS_HF_OFF_DLC                8u
#define XCAN_GS_HF_OFF_CHANNEL            9u
#define XCAN_GS_HF_OFF_FLAGS              10u
#define XCAN_GS_HF_OFF_RESERVED           11u
#define XCAN_GS_HF_OFF_DATA               12u

/* ==========================================================================
 * 控制传输数据块尺寸与字段偏移（全部 le32，显式小端读写）
 * ========================================================================== */
/* gs_device_bt_const: feature,fclk,tseg1_min,tseg1_max,tseg2_min,tseg2_max,
 *                     sjw_max,brp_min,brp_max,brp_inc —— 10 × le32 = 40 字节 */
#define XCAN_GS_BTC_SIZE                  40u
#define XCAN_GS_BTC_OFF_FEATURE           0u
#define XCAN_GS_BTC_OFF_FCLK              4u
#define XCAN_GS_BTC_OFF_TSEG1_MIN         8u
#define XCAN_GS_BTC_OFF_TSEG1_MAX         12u
#define XCAN_GS_BTC_OFF_TSEG2_MIN         16u
#define XCAN_GS_BTC_OFF_TSEG2_MAX         20u
#define XCAN_GS_BTC_OFF_SJW_MAX           24u
#define XCAN_GS_BTC_OFF_BRP_MIN           28u
#define XCAN_GS_BTC_OFF_BRP_MAX           32u
#define XCAN_GS_BTC_OFF_BRP_INC           36u

/* gs_device_bittiming: prop_seg,phase_seg1,phase_seg2,sjw,brp —— 5 × le32 = 20 字节 */
#define XCAN_GS_BT_SIZE                   20u
#define XCAN_GS_BT_OFF_PROP_SEG           0u
#define XCAN_GS_BT_OFF_PHASE_SEG1         4u
#define XCAN_GS_BT_OFF_PHASE_SEG2         8u
#define XCAN_GS_BT_OFF_SJW                12u
#define XCAN_GS_BT_OFF_BRP                16u

/* gs_device_mode: mode(le32) + flags(le32) = 8 字节 */
#define XCAN_GS_MODE_SIZE                 8u
#define XCAN_GS_MODE_OFF_MODE             0u
#define XCAN_GS_MODE_OFF_FLAGS            4u

/* gs_device_config: 4×u8 + sw_version(le32) + hw_version(le32) = 12 字节 */
#define XCAN_GS_DC_SIZE                   12u
#define XCAN_GS_DC_OFF_ICOUNT             3u
#define XCAN_GS_DC_OFF_SW_VERSION         4u
#define XCAN_GS_DC_OFF_HW_VERSION         8u

/* ==========================================================================
 * 目标设备身份（本机插入的 candleLight）
 * ========================================================================== */
#define XCAN_GS_VID_CANDLELIGHT           0x1D50u
#define XCAN_GS_PID_CANDLELIGHT           0x606Fu

/** @brief candleLight/gs_usb 设备的 WinUSB 设备接口类 GUID
 *         {c15b4308-04d3-11e6-b3ea-6057189e6443} 的 16 字节内存布局
 *         （微软 GUID：Data1/Data2/Data3 小端，Data4 原序）。
 *         供 XDeviceUsbHost 的 selector.m_interfaceGuid 使用——该设备绑定
 *         WinUSB 但使用自定义接口类，不在 USB 标准/HID/COM 缺省枚举内。 */
#define XCAN_GS_INTERFACE_GUID_BYTES { 0x08u,0x43u,0x5Bu,0xC1u, 0xD3u,0x04u, 0xE6u,0x11u, \
                                       0xB3u,0xEAu,0x60u,0x57u,0x18u,0x9Eu,0x64u,0x43u }

#ifdef __cplusplus
}
#endif

#endif /* XCAN_GS_USB_H */
