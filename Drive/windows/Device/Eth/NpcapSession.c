/**
 * @file       NpcapSession.c
 * @brief      Windows Npcap 会话层实现（动态加载 + 引用计数 + 会话/BPF/枚举）。
 * @details    [2026-12-15 抽取] 此前 XDeviceEtherCAT_win32.c（EtherCAT L2 帧口）
 *             与 XDeviceNetwork_lwip_win32.c（lwip netif）各自持有一份
 *             wpcap.dll 加载 + 函数指针表 + 会话管理；本模块收编为单一实现。
 *             两个消费方（XDeviceEth_win32.c / XDeviceNetwork_lwip_win32.c）
 *             都只认本层声明的最小镜像类型。
 */
#include "NpcapSession.h"

#ifdef _WIN32

#include <winsock2.h>
#include <windows.h>
#include <string.h>

/* ---- libpcap 原型（与 NpcapSession.h 的镜像类型布局一致） ---- */
typedef NpcapSessionPcap pcap_t;
typedef NpcapSessionPktHdr pcap_pkthdr_t;
typedef NpcapSessionDev pcap_if_t;
typedef NpcapSessionBpfProg bpf_program_t;

typedef pcap_t* (*pcap_open_live_fn)(const char*, int, int, int, char*);
typedef int (*pcap_setnonblock_fn)(pcap_t*, int, char*);
typedef int (*pcap_next_ex_fn)(pcap_t*, pcap_pkthdr_t**, const unsigned char**);
typedef int (*pcap_sendpacket_fn)(pcap_t*, const unsigned char*, int);
typedef void (*pcap_close_fn)(pcap_t*);
typedef int (*pcap_findalldevs_fn)(pcap_if_t**, char*);
typedef void (*pcap_freealldevs_fn)(pcap_if_t*);
typedef int (*pcap_dispatch_fn)(pcap_t*, int,
                                void (*)(unsigned char*, const pcap_pkthdr_t*,
                                         const unsigned char*),
                                unsigned char*);
typedef int (*pcap_compile_fn)(pcap_t*, bpf_program_t*, const char*, int, uint32_t);
typedef int (*pcap_setfilter_fn)(pcap_t*, const bpf_program_t*);
typedef void (*pcap_freecode_fn)(bpf_program_t*);
typedef void* (*pcap_getevent_fn)(pcap_t*);   /* Win32 扩展：内核就绪事件 */

/* ---- 进程级 Npcap 底座（DLL + 函数指针；load/unload 引用计数） ---- */
static HMODULE g_npcapLib = NULL;
static int g_npcapRefs = 0;
static pcap_open_live_fn g_fnOpen = NULL;
static pcap_setnonblock_fn g_fnSetNonblock = NULL;
static pcap_next_ex_fn g_fnNext = NULL;
static pcap_dispatch_fn g_fnDispatch = NULL;
static pcap_sendpacket_fn g_fnSend = NULL;
static pcap_close_fn g_fnClose = NULL;
static pcap_findalldevs_fn g_fnFindAll = NULL;
static pcap_freealldevs_fn g_fnFreeAll = NULL;
static pcap_compile_fn g_fnCompile = NULL;
static pcap_setfilter_fn g_fnSetFilter = NULL;
static pcap_freecode_fn g_fnFreeCode = NULL;
static pcap_getevent_fn g_fnGetEvent = NULL;

bool NpcapSession_load(void)
{
    if (g_npcapRefs > 0 && g_npcapLib) {
        ++g_npcapRefs;
        return true;
    }
    g_npcapLib = LoadLibraryA("wpcap.dll");
    if (!g_npcapLib) return false;
    g_fnOpen = (pcap_open_live_fn)(void*)GetProcAddress(g_npcapLib, "pcap_open_live");
    g_fnSetNonblock = (pcap_setnonblock_fn)(void*)GetProcAddress(g_npcapLib, "pcap_setnonblock");
    g_fnNext = (pcap_next_ex_fn)(void*)GetProcAddress(g_npcapLib, "pcap_next_ex");
    g_fnDispatch = (pcap_dispatch_fn)(void*)GetProcAddress(g_npcapLib, "pcap_dispatch");
    g_fnSend = (pcap_sendpacket_fn)(void*)GetProcAddress(g_npcapLib, "pcap_sendpacket");
    g_fnClose = (pcap_close_fn)(void*)GetProcAddress(g_npcapLib, "pcap_close");
    g_fnFindAll = (pcap_findalldevs_fn)(void*)GetProcAddress(g_npcapLib, "pcap_findalldevs");
    g_fnFreeAll = (pcap_freealldevs_fn)(void*)GetProcAddress(g_npcapLib, "pcap_freealldevs");
    g_fnCompile = (pcap_compile_fn)(void*)GetProcAddress(g_npcapLib, "pcap_compile");
    g_fnSetFilter = (pcap_setfilter_fn)(void*)GetProcAddress(g_npcapLib, "pcap_setfilter");
    g_fnFreeCode = (pcap_freecode_fn)(void*)GetProcAddress(g_npcapLib, "pcap_freecode");
    /* pcap_getevent 是可缺省导出（能力探测）：缺失不判 load 失败，
     * getEvent 返回 NULL 让消费方回落轮询。 */
    g_fnGetEvent = (pcap_getevent_fn)(void*)GetProcAddress(g_npcapLib, "pcap_getevent");
    if (!g_fnOpen || !g_fnSetNonblock || !g_fnNext || !g_fnSend || !g_fnClose) {
        FreeLibrary(g_npcapLib);
        g_npcapLib = NULL;
        return false;
    }
    ++g_npcapRefs;
    return true;
}

void NpcapSession_unload(void)
{
    if (g_npcapRefs > 0 && --g_npcapRefs == 0 && g_npcapLib) {
        FreeLibrary(g_npcapLib);
        g_npcapLib = NULL;
        g_fnOpen = NULL;
        g_fnSetNonblock = NULL;
        g_fnNext = NULL;
        g_fnDispatch = NULL;
        g_fnSend = NULL;
        g_fnClose = NULL;
        g_fnFindAll = NULL;
        g_fnFreeAll = NULL;
        g_fnCompile = NULL;
        g_fnSetFilter = NULL;
        g_fnFreeCode = NULL;
    }
}

/* ==================== 设备枚举与解析 ==================== */

bool NpcapSession_listDevices(NpcapSessionDev** devs)
{
    char errbuf[256];
    if (!devs) return false;
    *devs = NULL;
    if (!NpcapSession_load()) return false;
    return g_fnFindAll((pcap_if_t**)devs, errbuf) == 0;
}

void NpcapSession_freeDevices(NpcapSessionDev* devs)
{
    if (devs && g_fnFreeAll) g_fnFreeAll((pcap_if_t*)devs);
}

bool NpcapSession_resolveDevice(const char* nameOrDesc, char* out, size_t cap)
{
    NpcapSessionDev* all = NULL;
    NpcapSessionDev* it;

    if (!nameOrDesc || !out || cap == 0u) return false;
    if (!NpcapSession_load()) return false;
    if (g_fnFindAll && g_fnFreeAll) {
        char errbuf[256];
        memset(errbuf, 0, sizeof(errbuf));
        if (g_fnFindAll((pcap_if_t**)&all, errbuf) == 0 && all) {
            for (it = all; it; it = it->next) {
                if ((it->name && strcmp(it->name, nameOrDesc) == 0) ||
                    (it->description && strcmp(it->description, nameOrDesc) == 0)) {
                    if (it->name && strlen(it->name) < cap)
                        memcpy(out, it->name, strlen(it->name) + 1u);
                    else
                        memcpy(out, nameOrDesc, cap - 1u), out[cap - 1u] = '\0';
                    NpcapSession_freeDevices(all);
                    return true;
                }
            }
            NpcapSession_freeDevices(all);
        }
    }
    /* 无匹配：原样拷回（调用方按名字直接 open）。 */
    {
        size_t n = strlen(nameOrDesc);
        if (n >= cap) n = cap - 1u;
        memcpy(out, nameOrDesc, n);
        out[n] = '\0';
    }
    return true;
}

/* ==================== 会话 ==================== */

bool NpcapSession_open(NpcapSession* s, const char* resolvedName,
                       uint16_t snaplen, int promisc, uint16_t timeoutMs,
                       const char* bpfFilter)
{
    char errbuf[256];

    if (!s || !resolvedName) return false;
    if (!NpcapSession_load()) return false;
    memset(errbuf, 0, sizeof(errbuf));
    s->m_pcap = g_fnOpen(resolvedName, (int)snaplen, promisc, (int)timeoutMs, errbuf);
    if (!s->m_pcap) return false;
    memset(errbuf, 0, sizeof(errbuf));
    if (g_fnSetNonblock(s->m_pcap, 1, errbuf) != 0) {
        g_fnClose(s->m_pcap);
        s->m_pcap = NULL;
        return false;
    }
    if (bpfFilter && g_fnCompile && g_fnSetFilter) {
        bpf_program_t fp;
        if (g_fnCompile(s->m_pcap, &fp, bpfFilter, 1, 0) == 0) {
            if (g_fnSetFilter(s->m_pcap, &fp) != 0) {
                /* 挂载失败：退回用户态过滤（调用方口径），不视为 open 失败。 */
            }
            if (g_fnFreeCode) g_fnFreeCode(&fp);
        }
    }
    s->m_open = 1u;
    return true;
}

void NpcapSession_close(NpcapSession* s)
{
    if (!s) return;
    if (s->m_pcap && g_fnClose) {
        g_fnClose(s->m_pcap);
        s->m_pcap = NULL;
    }
    s->m_open = 0u;
}

bool NpcapSession_send(NpcapSession* s, const uint8_t* frame, int len)
{
    if (!s || !s->m_pcap || !g_fnSend || !frame || len < 14) return false;
    return g_fnSend(s->m_pcap, frame, len) == 0;
}

int NpcapSession_nextEx(NpcapSession* s, NpcapSessionPktHdr** hdr,
                        const uint8_t** data)
{
    if (!s || !s->m_pcap || !g_fnNext || !hdr || !data) return -1;
    return g_fnNext(s->m_pcap, (pcap_pkthdr_t**)hdr, (const unsigned char**)data);
}

int NpcapSession_dispatch(NpcapSession* s, int cnt, NpcapSessionPktCb cb, void* user)
{
    if (!s || !s->m_pcap || !g_fnDispatch || !cb) return -1;
    return g_fnDispatch(s->m_pcap, cnt,
                        (void (*)(unsigned char*, const pcap_pkthdr_t*,
                                  const unsigned char*))cb,
                        (unsigned char*)user);
}

bool NpcapSession_setFilter(NpcapSession* s, const char* bpfExpression)
{
    bpf_program_t fp;
    if (!s || !s->m_pcap || !bpfExpression) return false;
    if (!g_fnCompile || !g_fnSetFilter) return false;
    if (g_fnCompile(s->m_pcap, &fp, bpfExpression, 1, 0) != 0) return false;
    if (g_fnSetFilter(s->m_pcap, &fp) != 0) {
        if (g_fnFreeCode) g_fnFreeCode(&fp);
        return false;
    }
    if (g_fnFreeCode) g_fnFreeCode(&fp);
    return true;
}

void* NpcapSession_getEvent(const NpcapSession* s)
{
    if (!s || !s->m_open || !s->m_pcap || !g_fnGetEvent) return NULL;
    return g_fnGetEvent(s->m_pcap);
}

#endif /* _WIN32 */
