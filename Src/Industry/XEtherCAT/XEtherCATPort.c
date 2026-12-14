/**
 * @file       XEtherCATPort.c
 * @brief      EtherCAT 端口基类实现。
 */
#include "XEtherCATPort.h"
#include "XEtherCATPort_Protected.h"
#include "XEtherCATFrame.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON

#include "XMemory.h"
#include "XPrintf.h"
#include <string.h>

/* ==================== 类四件套 ==================== */

static bool VXEtherCATPort_open(XEtherCATPort* self)
{
    if (self) XEtherCATPort_setLastError(self, "端口后端未实现 open");
    return false;
}

static void VXEtherCATPort_close(XEtherCATPort* self)
{
    (void)self;
}

static bool VXEtherCATPort_sendFrame(XEtherCATPort* self, const uint8_t* frame, uint32_t len)
{
    (void)self; (void)frame; (void)len;
    return false;
}

static void VXEtherCATPort_deinit(XObject* obj)
{
    XEtherCATPort* self = (XEtherCATPort*)obj;
    if (!self) return;
    XEtherCATPort_close(self);
    XClass_Deinit_Parent(XObject, obj);
}

XVtable* XEtherCATPort_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XEtherCATPort)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXEtherCATPort_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATPort_Open, VXEtherCATPort_open);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATPort_Close, VXEtherCATPort_close);
    XVTABLE_OVERLOAD_DEFAULT(EXEtherCATPort_SendFrame, VXEtherCATPort_sendFrame);
    XCLASS_SHOW_SIZE_DEFAULT(XEtherCATPort);
    return XVTABLE_DEFAULT;
}

void XEtherCATPort_init(XEtherCATPort* port)
{
    static const uint8_t broadcast[6] = XETHERCAT_BROADCAST_MAC;

    if (!port) return;
    memset(port, 0, sizeof(*port));
    XObject_init((XObject*)port);
    XClassGetVtable(port) = XEtherCATPort_class_init();
    memcpy(port->m_dstMac, broadcast, 6u);
    port->m_opened = 0u;
}

void XEtherCATPort_deinit(XEtherCATPort* port)
{
    if (!port) return;
    XEtherCATPort_close(port);
    XClass_Deinit_Parent(XObject, (XObject*)port);
}

/* ==================== 配置 ==================== */

bool XEtherCATPort_setInterfaceName(XEtherCATPort* port, const char* name)
{
    size_t n;
    if (!port) return false;
    if (!name) {
        port->m_ifName[0] = '\0';
        return true;
    }
    n = strlen(name);
    if (n >= sizeof(port->m_ifName)) return false;
    memcpy(port->m_ifName, name, n + 1u);
    return true;
}

const char* XEtherCATPort_interfaceName(const XEtherCATPort* port)
{
    if (!port) return "";
    return port->m_ifName;
}

bool XEtherCATPort_setSourceMac(XEtherCATPort* port, const uint8_t mac[6])
{
    if (!port || !mac) return false;
    memcpy(port->m_srcMac, mac, 6u);
    return true;
}

bool XEtherCATPort_setDestinationMac(XEtherCATPort* port, const uint8_t mac[6])
{
    if (!port || !mac) return false;
    memcpy(port->m_dstMac, mac, 6u);
    return true;
}

const uint8_t* XEtherCATPort_sourceMac(const XEtherCATPort* port)
{
    return port ? port->m_srcMac : NULL;
}

const uint8_t* XEtherCATPort_destinationMac(const XEtherCATPort* port)
{
    return port ? port->m_dstMac : NULL;
}

/* ==================== 打开/关闭/收发 ==================== */

bool XEtherCATPort_open(XEtherCATPort* port)
{
    bool ok;
    if (!port) return false;
    if (port->m_opened) return true;
    ok = XClassGetVirtualFunc(port, EXEtherCATPort_Open,
                              bool (*)(XEtherCATPort*))(port);
    if (ok)
        port->m_opened = 1u;
    return ok;
}

void XEtherCATPort_close(XEtherCATPort* port)
{
    if (!port) return;
    if (port->m_opened) {
        XClassGetVirtualFunc(port, EXEtherCATPort_Close,
                             void (*)(XEtherCATPort*))(port);
        port->m_opened = 0u;
    }
}

bool XEtherCATPort_isOpen(const XEtherCATPort* port)
{
    return port && port->m_opened != 0u;
}

bool XEtherCATPort_sendFrame(XEtherCATPort* port, const uint8_t* frame, uint32_t len)
{
    bool ok;
    if (!port || !frame) return false;
    if (len < XETHERCAT_ETH_HEADER_LEN || len > XETHERCAT_MAX_FRAME_LEN) {
        XEtherCATPort_setLastError(port, "帧长非法");
        ++port->m_stats.m_txErrors;
        return false;
    }
    if (!port->m_opened) {
        XEtherCATPort_setLastError(port, "端口未打开");
        ++port->m_stats.m_txErrors;
        return false;
    }
    ok = XClassGetVirtualFunc(port, EXEtherCATPort_SendFrame,
                              bool (*)(XEtherCATPort*, const uint8_t*, uint32_t))(port, frame, len);
    if (ok)
        ++port->m_stats.m_txFrames;
    else
        ++port->m_stats.m_txErrors;
    return ok;
}

void XEtherCATPort_setFrameHandler(XEtherCATPort* port, XEtherCATPortFrameFn fn, void* user)
{
    if (!port) return;
    port->m_frameFn = fn;
    port->m_frameUser = user;
}

const char* XEtherCATPort_lastError(const XEtherCATPort* port)
{
    if (!port) return "";
    return port->m_lastError;
}

const XEtherCATPortStats* XEtherCATPort_stats(const XEtherCATPort* port)
{
    return port ? &port->m_stats : NULL;
}

/* ==================== 受保护入口 ==================== */

void XEtherCATPort_emitFrame(XEtherCATPort* port, const uint8_t* frame, uint32_t len)
{
    if (!port || !frame) return;
    if (len < XETHERCAT_ETH_HEADER_LEN || len > XETHERCAT_MAX_FRAME_LEN ||
        !XEtherCATFrame_isEtherCAT(frame, len)) {
        ++port->m_stats.m_rxErrors;
        return;
    }
    ++port->m_stats.m_rxFrames;
    if (port->m_frameFn)
        port->m_frameFn(port->m_frameUser, frame, len);
}

void XEtherCATPort_setLastError(XEtherCATPort* port, const char* text)
{
    size_t n;
    if (!port) return;
    if (!text) {
        port->m_lastError[0] = '\0';
        return;
    }
    n = strlen(text);
    if (n >= sizeof(port->m_lastError)) n = sizeof(port->m_lastError) - 1u;
    memcpy(port->m_lastError, text, n);
    port->m_lastError[n] = '\0';
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON */
