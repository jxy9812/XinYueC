/**
 * @file       XEtherCATLink.c
 * @brief      EtherCAT 链路（XIoLink 后端）实现。
 */
#include "XEtherCATLink.h"

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON

#include "XIoLink_Protected.h"
#include "XDateTime.h"
#include "XObject.h"
#include "XMemory.h"
#include <string.h>

/* ==================== 小助手 ==================== */

static XEtherCATLinkBlock* xethercatLinkBlockAt(XEtherCATLink* self, uint16_t blockId)
{
    int i;
    if (!self) return NULL;
    for (i = 0; i < self->m_blockCount; ++i) {
        if (self->m_blocks[i].m_id == blockId) return &self->m_blocks[i];
    }
    return NULL;
}

static void xethercatLinkEmitBlockData(XEtherCATLink* self, const XEtherCATLinkBlock* block)
{
    XIoLinkEvent ev;
    uint32_t total = 0u;
    const uint8_t* image;

    if (!self || !block || !self->m_master) return;
    image = XEtherCATMaster_inputImage(self->m_master, &total);
    if (!image || block->m_offset > total ||
        block->m_offset + block->m_byteLen > total) {
        memset(&ev, 0, sizeof(ev));
        ev.m_type = XIoLinkEvent_BlockOffline;
        ev.m_blockId = block->m_id;
        XIoLink_emitEvent(&self->m_base, &ev);
        return;
    }
    memset(&ev, 0, sizeof(ev));
    ev.m_type = XIoLinkEvent_BlockData;
    ev.m_blockId = block->m_id;
    ev.m_status = (int)XIoStatus_Ok;
    ev.m_data = image + block->m_offset;
    ev.m_len = block->m_byteLen;
    ev.m_timestampMs = (uint64_t)XDateTime_currentMSecsSinceEpoch();
    XIoLink_emitEvent(&self->m_base, &ev);
}

static void xethercatLinkEmitWriteDone(XEtherCATLink* self, uint32_t reqId, uint16_t blockId,
                                   int status, int32_t nativeError)
{
    XIoLinkEvent ev;
    if (!self) return;
    memset(&ev, 0, sizeof(ev));
    ev.m_type = XIoLinkEvent_WriteDone;
    ev.m_reqId = reqId;
    ev.m_blockId = blockId;
    ev.m_status = status;
    ev.m_nativeError = nativeError;
    XIoLink_emitEvent(&self->m_base, &ev);
}

static void xethercatLinkEmitReadDone(XEtherCATLink* self, uint32_t reqId, uint16_t blockId,
                                  int status, int32_t nativeError)
{
    XIoLinkEvent ev;
    if (!self) return;
    memset(&ev, 0, sizeof(ev));
    ev.m_type = XIoLinkEvent_ReadDone;
    ev.m_reqId = reqId;
    ev.m_blockId = blockId;
    ev.m_status = status;
    ev.m_nativeError = nativeError;
    XIoLink_emitEvent(&self->m_base, &ev);
}

static void xethercatLinkEmitOffline(XEtherCATLink* self)
{
    int i;
    if (!self) return;
    for (i = 0; i < self->m_blockCount; ++i) {
        XIoLinkEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.m_type = XIoLinkEvent_BlockOffline;
        ev.m_blockId = self->m_blocks[i].m_id;
        XIoLink_emitEvent(&self->m_base, &ev);
    }
}

static void xethercatLinkCancelAll(XEtherCATLink* self, int status)
{
    int i;
    if (!self) return;
    for (i = 0; i < (int)XETHERCATLINK_INFLIGHT_CAP; ++i) {
        if (self->m_inFlight[i].m_used) {
            xethercatLinkEmitWriteDone(self, self->m_inFlight[i].m_reqId,
                                   self->m_inFlight[i].m_blockId, status, 0);
            self->m_inFlight[i].m_used = 0u;
        }
    }
}

/* ==================== 主站信号槽 ==================== */

static void xethercatLinkOnCycle(XObject* receiver, XVarList* args)
{
    XEtherCATLink* self = (XEtherCATLink*)receiver;
    uint64_t cycleCount;
    int i;
    (void)args;

    if (!self || !self->m_master) return;
    cycleCount = XEtherCATMaster_cycleCount(self->m_master);

    /* 1) 输入块按声明周期发 BlockData。 */
    for (i = 0; i < self->m_blockCount; ++i) {
        XEtherCATLinkBlock* block = &self->m_blocks[i];
        if (block->m_isOutput || !block->m_scheduled) continue;
        if (block->m_periodMs == 0u) continue;
        ++block->m_divCount;
        if (block->m_divCount < block->m_emitDiv) continue;
        block->m_divCount = 0u;
        xethercatLinkEmitBlockData(self, block);
    }

    /* 2) 在途写按 "等待周期数" 收口：保证写入已经进入某个成功周期。 */
    for (i = 0; i < (int)XETHERCATLINK_INFLIGHT_CAP; ++i) {
        XEtherCATLinkInFlight* fl = &self->m_inFlight[i];
        if (!fl->m_used) continue;
        if (fl->m_waitCycles > 0u) {
            --fl->m_waitCycles;
            continue;
        }
        xethercatLinkEmitWriteDone(self, fl->m_reqId, fl->m_blockId,
                               (int)XIoStatus_Ok, 0);
        fl->m_used = 0u;
    }
    (void)cycleCount;
}

static void xethercatLinkOnState(XObject* receiver, XVarList* args)
{
    XEtherCATLink* self = (XEtherCATLink*)receiver;
    (void)args;
    if (!self || !self->m_master || !self->m_started) return;
    if (XEtherCATMaster_state(self->m_master) != XEtherCATMasterState_Operational) {
        xethercatLinkCancelAll(self, (int)XIoStatus_Offline);
        xethercatLinkEmitOffline(self);
    }
}

/* ==================== XIoLink 虚槽 ==================== */

static bool VXEtherCATLink_bind(XIoLink* base, uint16_t blockId, const void* native,
                            uint16_t byteLen)
{
    XEtherCATLink* self = (XEtherCATLink*)base;
    const XEtherCATBlockAddr* addr = (const XEtherCATBlockAddr*)native;
    XEtherCATLinkBlock* block;

    if (!self || !addr || byteLen == 0u) return false;
    if (addr->m_byteLen != byteLen) return false;
    if (xethercatLinkBlockAt(self, blockId)) return false;
    if (self->m_blockCount >= (int)XETHERCATLINK_MAX_BLOCKS) return false;
    /* 镜像总长要到主站扫描完才确定；Bind 只校验上限，运行期按实际总长再判。 */
    if ((uint32_t)addr->m_offset + byteLen > XETHERCAT_MAX_IMAGE_BYTES)
        return false;
    block = &self->m_blocks[self->m_blockCount++];
    memset(block, 0, sizeof(*block));
    block->m_id = blockId;
    block->m_isOutput = addr->m_isOutput ? 1u : 0u;
    block->m_offset = addr->m_offset;
    block->m_byteLen = byteLen;
    block->m_scheduled = 0u;
    block->m_emitDiv = 1u;
    return true;
}

static bool VXEtherCATLink_unbind(XIoLink* base, uint16_t blockId)
{
    XEtherCATLink* self = (XEtherCATLink*)base;
    int i;
    if (!self) return false;
    for (i = 0; i < self->m_blockCount; ++i) {
        if (self->m_blocks[i].m_id == blockId) {
            int j;
            for (j = 0; j < (int)XETHERCATLINK_INFLIGHT_CAP; ++j) {
                if (self->m_inFlight[j].m_used &&
                    self->m_inFlight[j].m_blockId == blockId) {
                    xethercatLinkEmitWriteDone(self, self->m_inFlight[j].m_reqId,
                                           blockId, (int)XIoStatus_Canceled, 0);
                    self->m_inFlight[j].m_used = 0u;
                }
            }
            if (i + 1 < self->m_blockCount) {
                memmove(&self->m_blocks[i], &self->m_blocks[i + 1],
                        (size_t)(self->m_blockCount - i - 1) * sizeof(XEtherCATLinkBlock));
            }
            --self->m_blockCount;
            return true;
        }
    }
    return false;
}

static bool VXEtherCATLink_start(XIoLink* base)
{
    XEtherCATLink* self = (XEtherCATLink*)base;
    if (!self || !self->m_master) return false;
    if (self->m_started) return true;
    self->m_cycleConn = XObject_connect(
        (XObject*)self->m_master, XSignal(XEtherCATMaster_cycleCompleted_signal),
        (XObject*)self, xethercatLinkOnCycle, XConnectionType_Auto);
    self->m_stateConn = XObject_connect(
        (XObject*)self->m_master, XSignal(XEtherCATMaster_stateChanged_signal),
        (XObject*)self, xethercatLinkOnState, XConnectionType_Auto);
    if (!self->m_cycleConn) return false;
    self->m_started = 1u;
    return true;
}

static void VXEtherCATLink_stop(XIoLink* base)
{
    XEtherCATLink* self = (XEtherCATLink*)base;
    if (!self) return;
    if (self->m_started && self->m_master) {
        XObject_disconnect((XObject*)self->m_master,
                           XSignal(XEtherCATMaster_cycleCompleted_signal),
                           (XObject*)self, xethercatLinkOnCycle);
        if (self->m_stateConn) {
            XObject_disconnect((XObject*)self->m_master,
                               XSignal(XEtherCATMaster_stateChanged_signal),
                               (XObject*)self, xethercatLinkOnState);
        }
        self->m_started = 0u;
    }
    self->m_cycleConn = NULL;
    self->m_stateConn = NULL;
    xethercatLinkCancelAll(self, (int)XIoStatus_Canceled);
    xethercatLinkEmitOffline(self);
}

static bool VXEtherCATLink_read(XIoLink* base, uint32_t reqId, uint16_t blockId)
{
    XEtherCATLink* self = (XEtherCATLink*)base;
    XEtherCATLinkBlock* block = xethercatLinkBlockAt(self, blockId);
    if (!self || !block) {
        if (self) xethercatLinkEmitReadDone(self, reqId, blockId,
                                        (int)XIoStatus_Rejected, 0);
        return false;
    }
    if (block->m_isOutput) {
        xethercatLinkEmitReadDone(self, reqId, blockId, (int)XIoStatus_Rejected, 0);
        return false;
    }
    if (!self->m_master ||
        XEtherCATMaster_state(self->m_master) != XEtherCATMasterState_Operational) {
        xethercatLinkEmitReadDone(self, reqId, blockId, (int)XIoStatus_Offline, 0);
        return false;
    }
    xethercatLinkEmitBlockData(self, block);
    xethercatLinkEmitReadDone(self, reqId, blockId, (int)XIoStatus_Ok, 0);
    return true;
}

static bool VXEtherCATLink_write(XIoLink* base, uint32_t reqId, const XIoWriteData* data)
{
    XEtherCATLink* self = (XEtherCATLink*)base;
    XEtherCATLinkBlock* block;
    const uint8_t* image;
    int i;
    int slot = -1;

    if (!self || !data) return false;
    block = xethercatLinkBlockAt(self, data->m_blockId);
    if (!block || !block->m_isOutput || !data->m_data || data->m_len == 0u)
        return false;
    if (data->m_bitLength == 0u) return false;
    if ((uint64_t)data->m_bitOffset + (uint64_t)data->m_bitLength >
        (uint64_t)block->m_byteLen * 8u)
        return false;
    if (data->m_bitLength != 1u) {
        if ((data->m_bitOffset % 8u) != 0u || (data->m_bitLength % 8u) != 0u ||
            data->m_len != data->m_bitLength / 8u)
            return false;
    }
    if (!self->m_master ||
        XEtherCATMaster_state(self->m_master) != XEtherCATMasterState_Operational)
        return false;
    image = XEtherCATMaster_outputImage(self->m_master, NULL);
    if (!image) return false;

    if (data->m_bitLength == 1u) {
        uint32_t byteIndex = block->m_offset + data->m_bitOffset / 8u;
        uint8_t mask = (uint8_t)(1u << (data->m_bitOffset % 8u));
        uint8_t value = image[byteIndex];
        if (data->m_data[0] & 0x01u)
            value = (uint8_t)(value | mask);
        else
            value = (uint8_t)(value & (uint8_t)~mask);
        if (!XEtherCATMaster_writeOutputs(self->m_master, byteIndex, &value, 1u))
            return false;
    } else {
        if (!XEtherCATMaster_writeOutputs(self->m_master,
                                      block->m_offset + data->m_bitOffset / 8u,
                                      data->m_data, data->m_len))
            return false;
    }

    for (i = 0; i < (int)XETHERCATLINK_INFLIGHT_CAP; ++i) {
        if (!self->m_inFlight[i].m_used) { slot = i; break; }
    }
    if (slot < 0) return false; /* 在途表满：不受理，调用方稍后重试 */
    self->m_inFlight[slot].m_reqId = reqId;
    self->m_inFlight[slot].m_blockId = data->m_blockId;
    self->m_inFlight[slot].m_used = 1u;
    /* 主站当前若已有周期在途，本次写要等该周期之后的下一个周期才进帧，
     * 因此多等一拍；否则下一个周期即包含本次写。 */
    self->m_inFlight[slot].m_waitCycles =
        XEtherCATMaster_cycleInFlight(self->m_master) ? 1u : 0u;
    return true;
}

static void VXEtherCATLink_cancel(XIoLink* base, uint32_t reqId)
{
    XEtherCATLink* self = (XEtherCATLink*)base;
    int i;
    if (!self) return;
    for (i = 0; i < (int)XETHERCATLINK_INFLIGHT_CAP; ++i) {
        if (self->m_inFlight[i].m_used && self->m_inFlight[i].m_reqId == reqId) {
            xethercatLinkEmitWriteDone(self, reqId, self->m_inFlight[i].m_blockId,
                                   (int)XIoStatus_Canceled, 0);
            self->m_inFlight[i].m_used = 0u;
            return;
        }
    }
}

static bool VXEtherCATLink_setSchedule(XIoLink* base, uint16_t blockId,
                                   uint32_t periodMs, bool enabled)
{
    XEtherCATLink* self = (XEtherCATLink*)base;
    XEtherCATLinkBlock* block = xethercatLinkBlockAt(self, blockId);
    uint32_t cycleMs;
    if (!self || !block) return false;
    block->m_scheduled = enabled ? 1u : 0u;
    block->m_periodMs = periodMs;
    block->m_divCount = 0u;
    cycleMs = self->m_master ? XEtherCATMaster_cycleMs(self->m_master) : 0u;
    if (cycleMs == 0u) cycleMs = 1u;
    block->m_emitDiv = periodMs > cycleMs ? (periodMs / cycleMs) : 1u;
    if (block->m_emitDiv == 0u) block->m_emitDiv = 1u;
    return true;
}

static uint32_t VXEtherCATLink_blockPeriod(const XIoLink* base, uint16_t blockId)
{
    const XEtherCATLink* self = (const XEtherCATLink*)base;
    const XEtherCATLinkBlock* block = xethercatLinkBlockAt((XEtherCATLink*)self, blockId);
    uint32_t cycleMs;
    if (!self || !block) return 0u;
    cycleMs = self->m_master ? XEtherCATMaster_cycleMs(self->m_master) : 0u;
    if (cycleMs == 0u) cycleMs = 1u;
    if (!block->m_isOutput && block->m_scheduled)
        return cycleMs * block->m_emitDiv;
    return cycleMs;
}

/* ==================== 类四件套 ==================== */

static void VXEtherCATLink_deinit(XObject* obj)
{
    XEtherCATLink* self = (XEtherCATLink*)obj;
    if (!self) return;
    if (self->m_started) VXEtherCATLink_stop(&self->m_base);
    XClass_Deinit_Parent(XIoLink, (XIoLink*)self);
}

XVtable* XEtherCATLink_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XEtherCATLink)
    XVTABLE_INHERIT_XCLASS(XIoLink);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Bind, VXEtherCATLink_bind);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Unbind, VXEtherCATLink_unbind);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Start, VXEtherCATLink_start);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Stop, VXEtherCATLink_stop);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Read, VXEtherCATLink_read);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Write, VXEtherCATLink_write);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Cancel, VXEtherCATLink_cancel);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_SetSchedule, VXEtherCATLink_setSchedule);
    XVTABLE_OVERLOAD_DEFAULT(EXIoLink_BlockPeriod, VXEtherCATLink_blockPeriod);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXEtherCATLink_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(XEtherCATLink);
    return XVTABLE_DEFAULT;
}

void XEtherCATLink_init(XEtherCATLink* self, XEtherCATMaster* master)
{
    if (!self) return;
    memset(self, 0, sizeof(*self));
    XIoLink_init(&self->m_base);
    XClassGetVtable(self) = XEtherCATLink_class_init();
    self->m_master = master;
}

XEtherCATLink* XEtherCATLink_create(XEtherCATMaster* master)
{
    XEtherCATLink* self;
    if (!master) return NULL;
    self = (XEtherCATLink*)XMemory_calloc(1, sizeof(XEtherCATLink), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XEtherCATLink_init(self, master);
    Set_Class_Memory((XObject*)self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap((XObject*)self, 1);
    return self;
}

void XEtherCATLink_deinit(XEtherCATLink* self)
{
    if (!self) return;
    if (self->m_started) VXEtherCATLink_stop(&self->m_base);
    XClass_Deinit_Parent(XIoLink, (XIoLink*)self);
}

XEtherCATMaster* XEtherCATLink_master(const XEtherCATLink* self)
{
    return self ? self->m_master : NULL;
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON */
