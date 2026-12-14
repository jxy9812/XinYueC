#include "XFileDevice.h"
#include "XDeviceFile.h"
#include "XMemory.h"
#include "XIODevice_Protected.h"  /* XIODevice_setFd */
#include "XIODevicePrivate.h"   /* XIODevicePrivate_getOrCreateReadBuffer */
#include "XRingBuffer.h"        /* XRingBuffer_available */
#include "XFileDescriptor.h"   /* XFd_setObject */
#include "XAbstractNetIoRing.h"  /* XAbstractNetIoRing_global, registerEvent_base */
#include "XVarList.h"

#include <stdlib.h>
#include <string.h>
#if XFILE_ON
#if XFILEDEVICE_ON

static bool xfiledevice_setFileTime(XFd fd, XFileTime timeType, int64_t timeValue)
{
    XVarList* input;
    bool ok;
    input = XVarList_Create(XVar(XFileTime, timeType), XVar(int64_t, timeValue));
    if (!input) return false;
    ok = XDevice_control(fd, XDeviceFileCommand_SetFileTime, input, NULL);
    XVarList_delete(input);
    return ok;
}

static bool xfiledevice_getFileStat(XFd fd, XFileStat* stat)
{
    XFileStat result;
    XVarList* output;
    bool ok;
    if (!stat) return false;
    XMemset(&result, 0, sizeof(result));
    output = XVarList_Create(XVar(XFileStat, result));
    if (!output) return false;
    ok = XDevice_control(fd, XDeviceFileCommand_GetFileStat, NULL, output);
    if (ok) {
        XVarList_start(output);
        *stat = XVarList_arg(output, XFileStat);
    }
    XVarList_delete(output);
    return ok;
}

/* ============================================================================
 * 虚函数实现（重写父类虚函数）
 * ============================================================================ */

/**
 * @brief 虚函数：析构
 */
static void VXFileDevice_deinit(XFileDevice* device)
{
    if (!device) return;

    // 关闭文件（调用 close 虚函数，由子类实现具体关闭逻辑）
    if (XIODevice_fd(&device->m_parent) >= 0) {
        XIODevice_close_base(&device->m_parent);
    }

    // 释放父对象
    XClass_Deinit_Parent(XIODevice, device);
}

/**
 * @brief 虚函数：判断是否为顺序设备
 * @return 文件设备始终返回 false（支持随机访问）
 */
static bool VXFileDevice_isSequential(const XFileDevice* device)
{
    (void)device;
    return false;
}

/**
 * @brief 虚函数：获取当前文件位置
 */
static int64_t VXFileDevice_pos(const XFileDevice* device)
{
    if (!device || XIODevice_fd(&device->m_parent) < 0) {
        return 0;
    }
    int64_t rawPos = XDeviceFile_pos(XIODevice_fd(&device->m_parent));
    /* Qt 行为: pos 需要减去读缓冲区中尚未消费的数据量。
     * unget 栈也属于逻辑输入流前端（Qt 把 ungetChar 的字节插回读缓冲），
     * 描述符停在「放回字符之后」，逻辑位置必须再减掉未消费的放回字节——
     * 否则基类读入口的 Pos 校准（xioRead 的 isPosOverridden 分支）会把
     * pos() 判成比 d->pos 大、进而 clearReadBuffers 丢掉刚放回的字符
     * （XFileTest 8.4 锁定「ungetChar 后 getChar 读到放回字符」）。 */
    const XIODevice* io = &device->m_parent;
    if (io->m_d) {
        /* const 查询只统计**现有**缓冲字节：缓冲不存在时 ungetCount 之外
         * 可读性为 0，绝不走 getOrCreateReadBuffer 建 4KB 环（P0-57 同
         * 口径，XIODevicePrivate_bufferedBytes 用 xioReadRingConst 只查
         * 不建；QFileDevice::pos() const 亦为无副作用的纯查询）。 */
        int64_t buffered = XIODevicePrivate_bufferedBytes(
            io->m_d, io->m_currentReadChannel);
        rawPos -= buffered;
        if (rawPos < 0) rawPos = 0;
    }
    return rawPos;
}

/**
 * @brief 虚函数：获取文件大小
 */
static int64_t VXFileDevice_size(const XFileDevice* device)
{
    if (!device || XIODevice_fd(&device->m_parent) < 0) {
        return -1;
    }
    /* 外部进程可在设备保持打开时追加文件，不能以旧缓存作为当前大小。 */
    XFileStat stat;
    if (!xfiledevice_getFileStat(XIODevice_fd(&device->m_parent), &stat)) return -1;
    ((XFileDevice*)device)->m_cachedSize = stat.size;
    return stat.size;
}

/**
 * @brief 虚函数：定位文件指针
 */
static bool VXFileDevice_seek(XFileDevice* device, int64_t pos)
{
    bool result;
    if (!device || XIODevice_fd(&device->m_parent) < 0 || pos < 0) {
        return false;
    }
    
    // 顺序设备不支持 seek
    if (XFileDevice_isSequential_base(device)) {
        return false;
    }
    
    result = XDeviceFile_seek(XIODevice_fd(&device->m_parent), pos, XSeekSet) >= 0;
    if (!result) {
        /* Qt QFileDevice::seek（qfiledevice.cpp:411-430）：引擎 seek 失败 ⇒
         * `PositionError` + 引擎错误文案。 */
        XFileDevice_setError(device, XFileDevice_PositionError,
                             "Input/output error");
        return false;
    }
    if (device->m_parent.m_d) {
        /* 描述符已移动：seek() invalidates QIODevice's read-ahead buffer.
           Keeping bytes prefetched by peek() after moving the file descriptor
           would make the next read duplicate the prefix and truncate the
           payload. */
        struct XRingBuffer* readBuf = XIODevicePrivate_getOrCreateReadBuffer(
            device->m_parent.m_d, device->m_parent.m_currentReadChannel);
        if (readBuf)
            XRingBuffer_reset(readBuf);
        /* 注意**不要**在这里清 unget 栈：`XIODevice_ungetChar` 只把 d->pos
           回退一格并把字符压栈，随后 `getChar` 会因 d->pos != devicePos 走到
           本函数——栈里的字符正是调用方期待的下一个字节（XFileTest 8.4 锁定
           该行为）。XIODevice_seek 的 seekBuffer 会在回退/越界 seek 时用
           clearReadBuffers 统一清栈。 */
    }
    /* 对齐 QFileDevice::seek（qfiledevice.cpp:410-430）：`fileEngine->seek(off)`
     * 之后必须调 `QIODevice::seek(off)` 登记——它把 d->pos/devicePos 置为
     * 目标并同步预读缓冲。原实现只动描述符、不通知基类，基类只能靠
     * 「重载了 Pos 就按 pos() 校准」兜底：ungetChar / 事务 / skip 这些直接
     * 读写 d->pos 的路径会看到陈旧位置（对齐台账 gaps #26）。
     * 注意必须调**非虚**的 XIODevice_seek——`XIODevice_seek_base` 是虚表
     * 派发，会回到本函数造成无限递归。 */
    if (!XIODevice_seek(&device->m_parent, pos)) {
        /* Qt 同处（qfiledevice.cpp:424-430）：引擎 seek 成功但基类 seek
         * 拒绝（顺序设备/负位置）同样落 PositionError。 */
        XFileDevice_setError(device, XFileDevice_PositionError,
                             "Input/output error");
        return false;
    }
    /* Qt seek 成功路径 `unsetError()`（qfiledevice.cpp:429）。 */
    XFileDevice_unsetError(device);
    return true;
}

/**
 * @brief 虚函数：判断是否到达文件末尾
 */
static bool VXFileDevice_atEnd(const XFileDevice* device)
{
    if (!device || XIODevice_fd(&device->m_parent) < 0) {
        return true;
    }
    
    if (!XIODevice_isOpen(&device->m_parent)) {
        return true;
    }
    
    int64_t currentPos = XFileDevice_pos_base(device);
    int64_t fileSize = XFileDevice_size_base(device);
    
    return currentPos >= fileSize;
}

/**
 * @brief 虚函数：重置文件指针到开头
 */
static bool VXFileDevice_reset(XFileDevice* device)
{
    if (!device || XIODevice_fd(&device->m_parent) < 0) {
        return false;
    }
    
    if (XFileDevice_isSequential_base(device)) {
        return false;
    }
    
    return XFileDevice_seek_base(device, 0);
}

/**
 * @brief 虚函数：获取可读取的字节数
 */
static int64_t VXFileDevice_bytesAvailable(const XFileDevice* device)
{
    if (!device || XIODevice_fd(&device->m_parent) < 0) {
        return 0;
    }
    
    int64_t fileSize = XFileDevice_size_base(device);
    int64_t currentPos = XFileDevice_pos_base(device);
    
    /* VXFileDevice_pos() already subtracts the unread ring-buffer bytes from
       the raw descriptor position, so this is the logical QIODevice position
       and must not add the buffer a second time. 对齐 Qt 基类
       `QIODevice::bytesAvailable()` 的 qMax(size()-pos, 0)（qiodevice.cpp:957）：
       文件允许 seek 到 EOF 之外（QFileDevice::seek 的文档语义），此时差值为
       负，不能把负数当可读字节数上报。 */
    {
        int64_t avail = fileSize - currentPos;
        return avail > 0 ? avail : 0;
    }
}

/**
 * @brief 虚函数：获取待写入的字节数
 * @return 文件设备通常不需要写缓冲，返回 0
 */
static int64_t VXFileDevice_bytesToWrite(const XFileDevice* device)
{
    (void)device;
    return 0;
}

/**
 * @brief 虚函数：读取数据
 * @note 对齐 Qt 6.8 `QFileDevice::readData`（qfiledevice.cpp:462-483）：
 *       开头 `unsetError()`（清错误码与文案），底层读失败（<0）落
 *       `ReadError` + 引擎错误文案 ⇒ `XIODevice_errorString()` 有真实来源。
 *       `maxlen==0` 是基类读缓冲的「读后钩子」（XIODevice.c:315/447），
 *       Qt 对 len==0 直接返回 0、不涉错误，故本函数对 0 也保持早退。
 */
static int64_t VXFileDevice_readData(XFileDevice* device, char* data, int64_t maxlen)
{
    int64_t ret;
    if (!device || !data || maxlen <= 0) {
        return -1;
    }
    
    if (XIODevice_fd(&device->m_parent) < 0) {
        return -1;
    }
    
    if (!XIODevice_isReadable(&device->m_parent)) {
        return -1;
    }

    XFileDevice_unsetError(device);
    ret = XDeviceFile_read(XIODevice_fd(&device->m_parent), data, maxlen);
    if (ret < 0) {
        /* Qt 取 `fileEngine->errorString()`（errno 文本）；XDeviceFile 只回
         * 负值，系统级文案按通用 I/O 错误落（与 strerror(EIO) 同字）。 */
        XFileDevice_setError(device, XFileDevice_ReadError, "Input/output error");
    }
    return ret;
}

/**
 * @brief 虚函数：写入数据
 * @note 对齐 Qt 6.8 `QFileDevice::writeData`（qfiledevice.cpp:547-577）：
 *       开头 `unsetError()`，底层写失败（<0）落 `WriteError` + 文案。
 */
static int64_t VXFileDevice_writeData(XFileDevice* device, const char* data, int64_t len)
{
    int64_t ret;
    if (!device || !data || len <= 0) {
        return -1;
    }
    
    if (XIODevice_fd(&device->m_parent) < 0) {
        return -1;
    }
    
    if (!XIODevice_isWritable(&device->m_parent)) {
        return -1;
    }
    
    XFileDevice_unsetError(device);
    ret = XDeviceFile_write(XIODevice_fd(&device->m_parent), data, len);
    if (ret < 0) {
        XFileDevice_setError(device, XFileDevice_WriteError, "Input/output error");
    }
    return ret;
}

/**
 * @brief 虚函数：读取一行数据
 * @note 底层读失败（<0）落 `ReadError` + 文案（Qt 的 readLineData 经
 *       readData 路径，错误文案同源）。
 */
static int64_t VXFileDevice_readLineData(XFileDevice* device, char* data, int64_t maxlen)
{
    if (!device || !data || maxlen <= 0) {
        return -1;
    }
    
    if (XIODevice_fd(&device->m_parent) < 0) {
        return -1;
    }
    
    // 逐字节读取直到遇到换行符或达到最大长度
        int64_t bytesRead = 0;  // 声明并初始化
        char c;

        XFileDevice_unsetError(device);
        while (bytesRead < maxlen - 1) {
        int64_t n = XDeviceFile_read(XIODevice_fd(&device->m_parent), &c, 1);
        if (n < 0) {
            XFileDevice_setError(device, XFileDevice_ReadError, "Input/output error");
            break;
        }
        if (n == 0) {
            break;
        }
        data[bytesRead++] = c;
        if (c == '\n') {
            break;
        }
    }
    
    if (bytesRead > 0) {
        data[bytesRead] = '\0';
    }
    
    return bytesRead;
}

/**
 * @brief 虚函数：跳过指定字节数
 */
static int64_t VXFileDevice_skipData(XFileDevice* device, int64_t maxSize)
{
    if (!device || maxSize <= 0) {
        return 0;
    }
    
    if (XIODevice_fd(&device->m_parent) < 0) {
        return 0;
    }
    
    if (XFileDevice_isSequential_base(device)) {
        // 顺序设备：需要读取并丢弃数据
        char temp[4096];
        int64_t skipped = 0;
        
        XFileDevice_unsetError(device);
        while (skipped < maxSize) {
            int64_t remaining = maxSize - skipped;
            int64_t toRead = (remaining > (int64_t)sizeof(temp)) ? (int64_t)sizeof(temp) : remaining;

            int64_t n = XDeviceFile_read(XIODevice_fd(&device->m_parent), temp, toRead);
            if (n < 0) {
                /* 底层读失败：与 readData 同口径落 ReadError + 文案。 */
                XFileDevice_setError(device, XFileDevice_ReadError,
                                     "Input/output error");
                break;
            }
            if (n == 0) break;
            skipped += n;
        }
        
        return skipped;
    }
    
    // 随机访问设备：直接 seek
        int64_t currentPos = XFileDevice_pos_base(device);
    int64_t fileSize = XFileDevice_size_base(device);
    
    int64_t newPos = currentPos + maxSize;
    if (newPos > fileSize) {
        newPos = fileSize;
    }
    
    int64_t actualSkip = newPos - currentPos;
    if (actualSkip > 0) {
        /* 走本类的 seek 虚槽（而不是裸 XDeviceFile_seek）：位置变更必须
         * 通知基类并作废预读，与 VXFileDevice_seek 同口径（gaps #26）。 */
        if (!XFileDevice_seek_base(device, newPos))
            return 0;
    }
    
    return actualSkip;
}

/* ============================================================================
 * mmap 跟踪: 维护 address -> size 映射
 * 注: 真实 Qt 用 QFileEnginePrivate 跟踪, 这里使用进程级简单线性表
 * ============================================================================ */
/* [2026-10-18 嵌入式防呆] #ifndef：小内存目标可收缩 mmap 跟踪表。 */
#ifndef XFILE_MMAP_TRACK_MAX
#define XFILE_MMAP_TRACK_MAX 32
#endif
typedef struct XFileMmapEntry { void* addr; int64_t size; bool inUse; } XFileMmapEntry;
static XFileMmapEntry g_mmapEntries[XFILE_MMAP_TRACK_MAX] = {0};

static void mmapTrack(void* addr, int64_t size) {
    if (!addr) return;
    for (int i = 0; i < XFILE_MMAP_TRACK_MAX; ++i) {
        if (!g_mmapEntries[i].inUse) {
            g_mmapEntries[i].addr = addr;
            g_mmapEntries[i].size = size;
            g_mmapEntries[i].inUse = true;
            return;
        }
    }
}

static int64_t mmapLookupSize(void* addr) {
    if (!addr) return 0;
    for (int i = 0; i < XFILE_MMAP_TRACK_MAX; ++i) {
        if (g_mmapEntries[i].inUse && g_mmapEntries[i].addr == addr) {
            return g_mmapEntries[i].size;
        }
    }
    return 0;
}

static void mmapUntrack(void* addr) {
    if (!addr) return;
    for (int i = 0; i < XFILE_MMAP_TRACK_MAX; ++i) {
        if (g_mmapEntries[i].inUse && g_mmapEntries[i].addr == addr) {
            g_mmapEntries[i].inUse = false;
            g_mmapEntries[i].addr = NULL;
            g_mmapEntries[i].size = 0;
            return;
        }
    }
}

/* ============================================================================
 * XFileDevice 特有虚函数实现
 * ============================================================================ */

/**
 * @brief 虚函数：获取文件名（默认返回空字符串）
 */
static const XString* VXFileDevice_fileName(const XFileDevice* device)
{
    (void)device;
    static XString emptyString;
    static bool initialized = false;
    if (!initialized) {
        XString_init(&emptyString);
        initialized = true;
    }
    return &emptyString;
}

/**
 * @brief 虚函数：调整文件大小（默认返回 false）
 */
static bool VXFileDevice_resize(XFileDevice* device, int64_t sz)
{
    (void)device;
    (void)sz;
    return false;
}

/**
 * @brief 虚函数：获取文件权限（默认返回 0）
 */
static XFilePermissions VXFileDevice_permissions(const XFileDevice* device)
{
    (void)device;
    return 0;
}

/**
 * @brief 虚函数：设置文件权限（默认返回 false）
 */
static bool VXFileDevice_setPermissions(XFileDevice* device, XFilePermissions permissions)
{
    (void)device;
    (void)permissions;
    return false;
}

/* ============================================================================
 * 虚函数表初始化
 * ============================================================================ */

XVtable* XFileDevice_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XFileDevice)
    XVTABLE_INHERIT_XCLASS(XIODevice);

    // 重写 XIODevice 虚函数
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXFileDevice_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_IsSequential, VXFileDevice_isSequential);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Pos, VXFileDevice_pos);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Size, VXFileDevice_size);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Seek, VXFileDevice_seek);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_AtEnd, VXFileDevice_atEnd);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Reset, VXFileDevice_reset);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_BytesAvailable, VXFileDevice_bytesAvailable);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_BytesToWrite, VXFileDevice_bytesToWrite);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_ReadData, VXFileDevice_readData);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_WriteData, VXFileDevice_writeData);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_ReadLineData, VXFileDevice_readLineData);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_SkipData, VXFileDevice_skipData);

    // 设置 XFileDevice 特有虚函数的默认实现
    XVTABLE_OVERLOAD_DEFAULT(EXFileDevice_FileName, VXFileDevice_fileName);
    XVTABLE_OVERLOAD_DEFAULT(EXFileDevice_Resize, VXFileDevice_resize);
    XVTABLE_OVERLOAD_DEFAULT(EXFileDevice_Permissions, VXFileDevice_permissions);
    XVTABLE_OVERLOAD_DEFAULT(EXFileDevice_SetPermissions, VXFileDevice_setPermissions);

    XCLASS_SHOW_SIZE_DEFAULT(XFileDevice);

    return XVTABLE_DEFAULT;
}

/* ============================================================================
 * 构造与析构
 * ============================================================================ */

XFileDevice* XFileDevice_create_ex(XMemoryType memory)
{
    XFileDevice* device = (XFileDevice*)XMemory_malloc(sizeof(XFileDevice), memory);
    if (!device) return NULL;

    XFileDevice_init(device);
    Set_Class_Memory(device, memory); Set_Class_IsHeap(device, true);
    return device;
}

void XFileDevice_init(XFileDevice* device)
{
    if (!device) return;

    // 初始化基类
    XIODevice_init(&device->m_parent);
    XClassSetVtable(device, XFileDevice);

    // 初始化成员
    device->m_error = XFileDevice_NoError;
    XIODevice_setFd(&device->m_parent, XFD_INVALID);
    device->m_handleFlags = XFileDevice_DontCloseHandle;
    device->m_cachedSize = -1;  // -1 表示无缓存
}

/* ============================================================================
 * IoRing 异步注册（将 fd 关联到全局 XAbstractNetIoRing）
 * ============================================================================ */

void XFileDevice_registerAsync(XFileDevice* device)
{
#if XAbstractNetIoRing_ON
    if (!device) return;
    XFd fd = XIODevice_fd(&device->m_parent);
    if (fd < 0) return;
    /* 设置 object 为 device 指针，供 IoRing 完成事件分发查找 owner */
    XFd_setObject(fd, (void*)device);
    XAbstractNetIoRing* ring = XAbstractNetIoRing_global();
    if (ring) {
        XAbstractNetIoRing_registerEvent_base(ring, fd);
    }
#endif
}

void XFileDevice_unregisterAsync(XFileDevice* device)
{
#if XAbstractNetIoRing_ON
    if (!device) return;
    XFd fd = XIODevice_fd(&device->m_parent);
    if (fd < 0) return;
    XAbstractNetIoRing* ring = XAbstractNetIoRing_global();
    if (ring) {
        XAbstractNetIoRing_unregisterEvent_base(ring, fd);
    }
#endif
}

/* ============================================================================
 * 错误处理
 * ============================================================================ */

XFileDeviceError XFileDevice_error(const XFileDevice* device)
{
    if (!device) return XFileDevice_UnspecifiedError;
    return device->m_error;
}

void XFileDevice_unsetError(XFileDevice* device)
{
    if (device) {
        device->m_error = XFileDevice_NoError;
        /* Qt 6.8 `QFileDevicePrivate::setError(QFileDevice::NoError)`
         * （qfiledevice.cpp:35-39）同时 `errorString.clear()`。 */
        XIODevice_setErrorString(&device->m_parent, NULL);
    }
}

/* 对标 Qt 6.8 protected `QFileDevice::setError(err, errStr)` 的落点
 * （QFileDevicePrivate::setError，qfiledevice.cpp:41-45）：错误码与
 * QIODevice 错误文案**同时**写。文件类失败路径统一经此，使
 * `XIODevice_errorString()` 有真实来源（矩阵 §2 X1 缺口）。 */
void XFileDevice_setError(XFileDevice* device, XFileDeviceError error,
                          const char* errorString)
{
    if (!device) return;
    device->m_error = error;
    XIODevice_setErrorString(&device->m_parent, errorString);
}

/* ============================================================================
 * 文件信息（虚函数调用）
 * ============================================================================ */

const XString* XFileDevice_fileName_base(const XFileDevice* device)
{
    if (!device) return NULL;
    return XClassGetVirtualFunc(device, EXFileDevice_FileName, const XString * (*)(const XFileDevice*))(device);
}

/* ============================================================================
 * 文件操作（虚函数调用）
 * ============================================================================ */

bool XFileDevice_resize_base(XFileDevice* device, int64_t sz)
{
    if (!device) return false;
    return XClassGetVirtualFunc(device, EXFileDevice_Resize, bool (*)(XFileDevice*, int64_t))(device, sz);
}

XFilePermissions XFileDevice_permissions_base(const XFileDevice* device)
{
    if (!device) return 0;
    return XClassGetVirtualFunc(device, EXFileDevice_Permissions, XFilePermissions(*)(const XFileDevice*))(device);
}

bool XFileDevice_setPermissions_base(XFileDevice* device, XFilePermissions permissions)
{
    if (!device) return false;
    return XClassGetVirtualFunc(device, EXFileDevice_SetPermissions, bool (*)(XFileDevice*, XFilePermissions))(device, permissions);
}

/* ============================================================================
 * 非虚函数 - 使用 XDeviceFile API 实现
 * ============================================================================ */

bool XFileDevice_flush(XFileDevice* device)
{
    if (!device || XIODevice_fd(&device->m_parent) < 0) return false;
    return XDeviceFile_flush(XIODevice_fd(&device->m_parent));
}

XFd XFileDevice_handle(const XFileDevice* device)
{
    if (!device) return XFD_INVALID;
    return XIODevice_fd(&device->m_parent);
}

XDateTime XFileDevice_fileTime(const XFileDevice* device, XFileTime time)
{
    XDateTime result = XDateTime_create();
    if (!device || XIODevice_fd(&device->m_parent) < 0) return result;
    
    XFileStat stat;
    if (!xfiledevice_getFileStat(XIODevice_fd(&device->m_parent), &stat)) return result;
    
    int64_t timestamp = 0;
    switch (time) {
        case XFile_BirthTime: timestamp = stat.birthTime; break;
        case XFile_MetadataChangeTime: timestamp = stat.metadataChangeTime; break;
        case XFile_ModificationTime: timestamp = stat.modificationTime; break;
        case XFile_AccessTime: timestamp = stat.accessTime; break;
    }
    
    if (timestamp > 0) {
        XDateTime_setSecsSinceEpoch(&result, timestamp);
    }
    return result;
}

bool XFileDevice_setFileTime(XFileDevice* device, const XDateTime* newDate, XFileTime time)
{
    if (!device || XIODevice_fd(&device->m_parent) < 0 || !newDate) return false;
    /* 时间参数按命令约定作为 XVarList(XFileTime, int64_t) 传入。 */
    int64_t timestamp = XDateTime_toSecsSinceEpoch(newDate);
    XFd fd = XIODevice_fd(&device->m_parent);

    if (xfiledevice_setFileTime(fd, time, timestamp))
        return true;

    /* 回退到路径版：打开文件→设置时间→关闭 */
    const XString* fileName = XFileDevice_fileName_base(device);
    if (!fileName) return false;
    int openErr = 0;
    XDeviceOpenOptions options;
    XMemset(&options, 0, sizeof(options));
    options.m_openMode = XDeviceFile_WriteOnly;
    options.m_target = fileName;
    XFd tempFd = XDevice_open(XDeviceType_File, &options, &openErr);
    if (tempFd == XFD_INVALID) return false;
    bool result = xfiledevice_setFileTime(tempFd, time, timestamp);
    XDevice_close(tempFd);
    return result;
}

void* XFileDevice_map(XFileDevice* device, int64_t offset, int64_t size, XFileDeviceMemoryMapFlags flags)
{
    if (!device || XIODevice_fd(&device->m_parent) < 0) return NULL;
    /* Qt 行为: mapping 的可写性继承自打开模式, 但 MapPrivateOption 强制可写 */
    bool writable = (device->m_parent.m_openMode & XIODevice_WriteOnly) != 0;
    int mapFlags = (flags & XFileDevice_MapPrivateOption) ? 0x1 : 0x0;
    if (flags & XFileDevice_MapPrivateOption) writable = true;
    if (writable) mapFlags |= 0x2;
    void* addr = XDeviceFile_map(XIODevice_fd(&device->m_parent), offset, size, mapFlags);
    if (addr) mmapTrack(addr, size);
    return addr;
}

bool XFileDevice_unmap(XFileDevice* device, void* address)
{
    if (!device || !address) return false;
    int64_t sz = mmapLookupSize(address);
    bool ok = XDeviceFile_unmap(XIODevice_fd(&device->m_parent), address, sz);
    if (ok) mmapUntrack(address);
    return ok;
}
#endif // XFILEDEVICE_ON
#endif /* XFILE_ON */
