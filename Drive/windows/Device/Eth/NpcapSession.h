/**
 * @file       NpcapSession.h
 * @brief      Windows Npcap 会话层：wpcap.dll 动态加载 / 会话开关 / BPF /
 *             设备枚举解析——EtherCAT（XDeviceEth）与 lwip netif 共用的
 *             平台内部件（2026-12-15 抽取，此前两侧各有一份）。
 * @details    消费方：
 *             - XDeviceEth_win32.c（EtherCAT L2 帧口，无过滤、逐帧收发）
 *             - XDeviceNetwork_lwip_win32.c（lwip netif，混杂模式 + 内核 BPF
 *               过滤 + pcap_dispatch 批量收帧）
 *
 *             与直接调 Npcap 的差别：本层在运行期 LoadLibraryA("wpcap.dll")
 *             （不依赖 SDK 头/导入库），统一持有函数指针；pcap_t/pkthdr/bpf
 *             用本层声明的最小镜像结构（布局与 libpcap 一致），消费方的
 *             dispatch 回调按本层类型声明签名即可（lwip 侧一行适配）。
 *
 *             线程口径：本层不建线程；load/unload 幂等带计数（多消费者
 *             各自 load/unload 安全），wpcap 句柄在计数归零后才释放。
 */
#ifndef NPCAP_SESSION_H
#define NPCAP_SESSION_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* ---- 最小 libpcap 镜像类型（布局与 libpcap/WinPcap 一致） ---- */

typedef struct NpcapSessionTimeval {
    long tv_sec;
    long tv_usec;
} NpcapSessionTimeval;

typedef struct NpcapSessionPcap NpcapSessionPcap;

/**
 * @brief Npcap 会话实例（完整定义在头文件——两个消费方均按值内嵌）。
 * @note  m_pcap 由本层持有；字段不供消费方直接访问（一律走下方 API）。
 */
typedef struct NpcapSession {
    void* m_pcap;                /**< pcap 句柄（open 后有效）。 */
    char m_deviceName[256];      /**< 解析后的真实设备名。 */
    uint8_t m_open;              /**< 1 = 会话已打开。 */
    uint8_t m_reserved[3];
    void* m_reservedPtr[6];      /**< 内部函数指针驻留区（本层私有）。 */
} NpcapSession;

typedef struct NpcapSessionPktHdr {
    NpcapSessionTimeval ts;
    uint32_t caplen;
    uint32_t len;
} NpcapSessionPktHdr;
typedef struct NpcapSessionDev {
    struct NpcapSessionDev* next;   /**< 下一设备。 */
    char* name;                     /**< Npcap 设备名（\Device\NPF_{GUID}）。 */
    char* description;              /**< 网卡描述（本地化字符串，可为 NULL）。 */
    void* addresses;                /**< 地址链（本层不解析）。 */
    uint32_t flags;                 /**< Npcap PCAP_IF_* 标志。 */
} NpcapSessionDev;
typedef struct NpcapSessionBpfProg {
    uint32_t bf_len;
    void* bf_insns;
} NpcapSessionBpfProg;

/** @brief dispatch/nextEx 的每包回调签名（lwip 侧一行适配到它的原函数）。 */
typedef void (*NpcapSessionPktCb)(void* user, const NpcapSessionPktHdr* hdr,
                                  const uint8_t* data);

/* ==================== 生命周期 ==================== */

/** @brief 加载 wpcap.dll 并解析全部函数指针（幂等；内部引用计数）。 */
bool NpcapSession_load(void);

/** @brief 引用计数归零时释放 wpcap.dll（提前调用只递减）。 */
void NpcapSession_unload(void);

/* ==================== 设备枚举与解析 ==================== */

/**
 * @brief 枚举全部 Npcap 设备（findalldevs）。
 * @param devs 输出链表头（借用；用 NpcapSession_freeDevices 释放）。
 * @return 成功 true（0 台也算成功）。
 */
bool NpcapSession_listDevices(NpcapSessionDev** devs);

/** @brief 释放 listDevices 的链表。 */
void NpcapSession_freeDevices(NpcapSessionDev* devs);

/**
 * @brief 设备名/描述解析：输入"网卡描述或 \Device\NPF_{GUID}"，输出 Npcap
 *        真实设备名（经 findalldevs 精确匹配；无匹配时原样拷回）。
 */
bool NpcapSession_resolveDevice(const char* nameOrDesc, char* out, size_t cap);

/* ==================== 会话 ==================== */

/**
 * @brief 打开会话（open_live + 非阻塞；bpfFilter 非 NULL 时编译并挂内核
 *        过滤器，编译/挂载失败不视为 open 失败——退回用户态过滤）。
 * @param s 会话实例。
 * @param resolvedName Npcap 真实设备名（可先经 resolveDevice）。
 * @param snaplen 抓包快照长度。
 * @param promisc 非 0 = 混杂模式。
 * @param timeoutMs Npcap 读超时（毫秒）。
 * @param bpfFilter BPF 过滤表达式；NULL = 不过滤。
 * @return 成功 true。
 */
bool NpcapSession_open(NpcapSession* s, const char* resolvedName,
                       uint16_t snaplen, int promisc, uint16_t timeoutMs,
                       const char* bpfFilter);

/** @brief 关闭会话（句柄保留可再 open）。 */
void NpcapSession_close(NpcapSession* s);

/** @brief 非阻塞发送一帧完整 Ethernet 帧。 @return 成功 true。 */
bool NpcapSession_send(NpcapSession* s, const uint8_t* frame, int len);

/**
 * @brief 非阻塞取一帧（pcap_next_ex 口径）。
 * @return 1 = 取到一帧；0 = 当前无帧；-1 = 错误/未打开。
 */
int NpcapSession_nextEx(NpcapSession* s, NpcapSessionPktHdr** hdr,
                        const uint8_t** data);

/**
 * @brief 批量处理 Npcap 缓冲区中所有可用包（pcap_dispatch(-1, cb, user)）。
 * @param cnt 传 -1 = 处理全部可用包。
 */
int NpcapSession_dispatch(NpcapSession* s, int cnt, NpcapSessionPktCb cb, void* user);

/** @brief 编译并挂载内核 BPF 过滤器（compile + setfilter + freecode 一把）。
 *  @return 成功 true；失败 = Npcap 缺该能力/表达式非法（调用方退回用户态过滤）。 */
bool NpcapSession_setFilter(NpcapSession* s, const char* bpfExpression);

/**
 * @brief 取会话关联的内核就绪事件（pcap_getevent 口径）。
 * @return 内核事件 HANDLE（以 void* 返回，本头不引 windows.h）；有帧到达
 *         置位、缓冲被读空后由驱动复位——可交给
 *         RegisterWaitForSingleObject 等待。NULL = 缺该能力（老 wpcap.dll
 *         无 pcap_getevent）/未打开，调用方回落轮询。
 * @note  句柄归 pcap 所有：绝不 CloseHandle；NpcapSession_close 前必须先
 *        撤销对它的等待注册。
 */
void* NpcapSession_getEvent(const NpcapSession* s);

#ifdef __cplusplus
}
#endif

#endif /* NPCAP_SESSION_H */
