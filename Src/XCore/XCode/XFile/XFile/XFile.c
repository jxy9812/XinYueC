#include "XFile.h"
#include "XDeviceFile.h"
#include "XMemory.h"
#include "XIODevice_Protected.h"  /* XIODevice_setFd */
#include <stdlib.h>
#include <string.h>
#if XFILE_ON
#if XFILE_OBJECT_ON

/* ============================================================================
 * 打开失败的**系统原因文案**（对标 Qt 引擎的 errorString）
 * ============================================================================
 * Qt 6.8 `QFile::open` 失败走 `d->setError(err, fileEngine->errorString())`
 * （qfile.cpp:924-931），而 QFileDevicePrivate::setError 把文案写进
 * **QIODevice 的 errorString**（qfiledevice.cpp:41-45；`errorString()`
 * 由 QIODevice 继承，qiodevice.cpp:2129-2135）——所以 QFile::errorString()
 * 给出的是引擎的 strerror(errno) 文本（"No such file or directory" 等）。
 *
 * X 的引擎层（XDeviceFile）open 失败只回框架错误码，不把平台 errno 带上来
 * ⇒ 本层按**失败现场的文件系统事实**还原 Qt 的同款系统文案（与 POSIX
 * strerror 同字）：
 *   - 不存在，且创建路径的父目录也不存在/不可写 → ENOENT/EACCES 文案
 *   - 目标是目录                                → "Is a directory"  (EISDIR)
 *   - 存在但不可写（写模式）/不可读（只读模式）  → "Permission denied"(EACCES)
 *   - 其余                                      → "Input/output error"(EIO)
 * 只在失败路径调用（一次 XFileInfo 探测），不影响成功路径。
 */
static const char* xfile_openErrorText(const XString* name, XIODeviceBaseMode mode)
{
    XFileInfo* info;
    bool exists;
    bool writeWanted;

    if (!name) return "No such file or directory";
    writeWanted = (mode & XIODevice_WriteOnly) != 0;
    info = XFileInfo_create_2(name);
    if (!info) return "Input/output error";
    exists = XFileInfo_exists(info);
    if (!exists) {
        if (writeWanted) {
            /* 写模式隐含创建：创建失败的原因通常在父目录（不存在/不可写）。 */
            XString* dirPath = XFileInfo_path(info);
            XFileInfo* dirInfo = dirPath ? XFileInfo_create_2(dirPath) : NULL;
            const char* text = NULL;
            if (!dirInfo || !XFileInfo_exists(dirInfo))
                text = "No such file or directory";
            else if (!XFileInfo_isWritable(dirInfo))
                text = "Permission denied";
            if (dirInfo) XClassDelete((XClass*)dirInfo);
            if (dirPath) XClassDelete((XClass*)dirPath);
            XClassDelete((XClass*)info);
            return text ? text : "Input/output error";
        }
        XClassDelete((XClass*)info);
        return "No such file or directory";
    }
    if (XFileInfo_isDir(info)) {
        XClassDelete((XClass*)info);
        return "Is a directory";
    }
    if (writeWanted && !XFileInfo_isWritable(info)) {
        XClassDelete((XClass*)info);
        return "Permission denied";
    }
    if (!writeWanted && !XFileInfo_isReadable(info)) {
        XClassDelete((XClass*)info);
        return "Permission denied";
    }
    XClassDelete((XClass*)info);
    return "Input/output error";
}

/* ============================================================================
 * 虚函数实现（重写父类虚函数）
 * ============================================================================ */

static const XString* VXFile_fileName(const XFileDevice* device)
{
    const XFile* file = (const XFile*)device;
    if (!file || !file->m_fileName) {
        static XString emptyString;
        static bool initialized = false;
        if (!initialized) {
            XString_init(&emptyString);
            initialized = true;
        }
        return &emptyString;
    }
    return file->m_fileName;
}

static bool VXFile_open(XIODevice* device, XIODeviceBaseMode mode)
{
    XFile* file = (XFile*)device;
    XDeviceOpenOptions options;
    int error = 0;
    XFd fd;

    if (!file || !file->m_fileName) return false;

    /* 对齐 QFile::open（qfile.cpp:906-932）：**已打开直接拒绝**——Qt 打印
     * "QFile::open: File (...) already open" 并返回 false，原句柄与位置
     * 保持不变（本机 Qt 6.8 实测：二次 open 返回 false 后继续 read 仍读到
     * 原句柄的数据）。基类 QIODevice::open 允许重复 open，QFile 这一层必须
     * 自己拦：原实现无守卫，二次 open 把新句柄盖在旧句柄上 ⇒ 旧 OS 句柄
     * （及其 IoRing 注册）永久泄漏（对齐台账 gaps #24）。 */
    if (XIODevice_isOpen(device) || XIODevice_fd(device) >= 0)
        return false;
    /* 对齐 QFile::open：必须至少指定 ReadOnly/WriteOnly（本机实测
     * open(NotOpen) 返回 false，Qt 打印 "File access not specified"）。 */
    if ((mode & (XIODevice_ReadOnly | XIODevice_WriteOnly)) == 0)
        return false;

    /* 对齐 QFile::open 的 `unsetError()`（qfile.cpp:914）：尝试前清掉上一次
     * 的错误码与**文案**（QFileDevicePrivate::setError(NoError) 会
     * errorString.clear()，qfiledevice.cpp:35-39）。 */
    XFileDevice_unsetError(&file->m_parent);

    XMemset(&options, 0, sizeof(options));
    options.m_openMode = (int)mode;
    options.m_target = file->m_fileName;
    fd = XDevice_open(XDeviceType_File, &options, &error);

    if (fd < 0) {
        /* Qt：`d->setError(err, fileEngine->errorString())`，err 为
         * UnspecifiedError 时折成 OpenError（qfile.cpp:924-931）。 */
        XFileDevice_setError(&file->m_parent, XFileDevice_OpenError,
                             xfile_openErrorText(file->m_fileName, mode));
        return false;
    }

    XIODevice_setFd(device, fd);
    file->m_parent.m_handleFlags = XFileDevice_AutoCloseHandle;
    file->m_parent.m_error = XFileDevice_NoError;
    /* 交给基类 open 收口（对齐 QFile::open 里 engine->open() 之后调
     * QIODevice::open(mode)，qfile.cpp:922）：openMode / pos / 清读缓冲 /
     * 通道数 / errorString 全由基类复位。原实现直接写 device->m_openMode
     * 再单独 setTextModeEnabled ⇒ 读通道数恒 0、上一会话的预读与事务残留、
     * errorString 不清（对齐台账 gaps #24/#25）。 */
    if (!XIODevice_open(device, mode)) {
        /* 基类拒绝（NotOpen 已在上面拦掉，此处只剩私有数据缺失）：回滚
         * 句柄，不留「fd 有效但设备未打开」的半开态。 */
        XDeviceFile_close(fd);
        XIODevice_setFd(device, XFD_INVALID);
        XFileDevice_setError(&file->m_parent, XFileDevice_OpenError,
                             "Input/output error");
        return false;
    }
    /* 对齐 QFile::open：Append ⇒ seek(size())（qfile.cpp:923-924）。本机
     * Qt 6.8 实测 open(WriteOnly|Append) 后 pos() == size()。只设 d->pos
     * 不移动描述符会让 pos()（XFileDevice 重载 Pos 取 fd 位置）与逻辑
     * 位置分叉。 */
    if (mode & XIODevice_Append)
        (void)XIODevice_seek_base(device, XIODevice_size_base(device));
    XFileDevice_registerAsync(&file->m_parent);
    return true;
}

static void VXFile_close(XIODevice* device)
{
    XFile* file = (XFile*)device;
    XFd fd;
    if (!file) return;

    fd = XIODevice_fd(device);
    /* 对齐 QFileDevice::close（qfiledevice.cpp:326-346）：
     * ① `QIODevice::close()`（发 aboutToClose、置 NotOpen、pos/事务/读通道
     *    数全部复位）→ ② 关引擎句柄。
     * 本框架的文件写路径没有用户态写缓冲（write 直下发），Qt close 里的
     * flush() 只刷 QIODevice 写缓冲（qfiledevice.cpp:289-309，不是 fsync），
     * 因此无需补 flush；需要落盘时显式调 XFileDevice_flush。
     * 原实现自己发 aboutToClose 再只置 m_openMode ⇒ 读通道数、pos、事务
     * 全不复位，同一对象重开后带着上一会话状态（对齐台账 gaps #25）。 */
    XIODevice_close(device);
    if (fd >= 0) {
        XFileDevice_unregisterAsync(&file->m_parent);
        if (file->m_parent.m_handleFlags & XFileDevice_AutoCloseHandle)
            XDeviceFile_close(fd);
        XIODevice_setFd(device, XFD_INVALID);
    }
    file->m_parent.m_cachedSize = -1;
}

static bool VXFile_resize(XFileDevice* device, int64_t sz)
{
    bool ok;
    if (!device || XIODevice_fd(&device->m_parent) < 0) return false;
    ok = XDeviceFile_resize(XIODevice_fd(&device->m_parent), sz);
    /* Qt QFileDevice::resize（qfiledevice.cpp:630-648）：失败落
     * ResizeError + 引擎文案，成功 unsetError。 */
    if (!ok)
        XFileDevice_setError(device, XFileDevice_ResizeError,
                             "Input/output error");
    else
        XFileDevice_unsetError(device);
    return ok;
}

static XFilePermissions VXFile_permissions(const XFileDevice* device)
{
    const XFile* file = (const XFile*)device;
    if (!file || !file->m_fileName) return 0;
    
    XFileStat stat;
    if (!XDeviceFile_stat(file->m_fileName, &stat)) return 0;
    return stat.permissions;
}

static bool VXFile_setPermissions(XFileDevice* device, XFilePermissions permissions)
{
    const XFile* file = (const XFile*)device;
    bool ok;
    if (!file || !file->m_fileName) return false;
    
    ok = XDeviceFile_setPermissions(file->m_fileName, permissions);
    /* Qt QFileDevice::setPermissions（qfiledevice.cpp:673-684）：失败落
     * PermissionsError + 引擎文案，成功 unsetError。 */
    if (!ok)
        XFileDevice_setError(device, XFileDevice_PermissionsError,
                             "Permission denied");
    else
        XFileDevice_unsetError(device);
    return ok;
}

static void VXFile_deinit(XFile* file)
{
    if (!file) return;
    if (file->m_fileName) {
        XClassDelete(file->m_fileName);
        file->m_fileName = NULL;
    }
    XClass_Deinit_Parent(XFileDevice, file);
}

/* ============================================================================
 * 虚函数表初始化
 * ============================================================================ */

XVtable* XFile_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XFile)
    XVTABLE_INHERIT_XCLASS(XFileDevice);

    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXFile_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXFileDevice_FileName, VXFile_fileName);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Open, VXFile_open);
    XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Close, VXFile_close);
    XVTABLE_OVERLOAD_DEFAULT(EXFileDevice_Resize, VXFile_resize);
    XVTABLE_OVERLOAD_DEFAULT(EXFileDevice_Permissions, VXFile_permissions);
    XVTABLE_OVERLOAD_DEFAULT(EXFileDevice_SetPermissions, VXFile_setPermissions);

    XCLASS_SHOW_SIZE_DEFAULT(XFile);
    return XVTABLE_DEFAULT;
}

/* ============================================================================
 * 构造与析构
 * ============================================================================ */

XFile* XFile_create_ex(XMemoryType memory)
{
    XFile* file = (XFile*)XMemory_malloc(sizeof(XFile), memory);
    if (!file) return NULL;
    XFile_init(file);
    Set_Class_Memory(file, memory); Set_Class_IsHeap(file, true);
    return file;
}

XFile* XFile_create_2(const XString* name)
{
    XFile* file = XFile_create();
    if (file && name) XFile_setFileName(file, name);
    return file;
}

void XFile_init(XFile* file)
{
    if (!file) return;
    XFileDevice_init(&file->m_parent);
    XClassSetVtable(file, XFile);
    file->m_fileName = NULL;
}

void XFile_init_2(XFile* file, const XString* name)
{
    XFile_init(file);
    if (file && name) XFile_setFileName(file, name);
}

/* ============================================================================
 * 文件名操作
 * ============================================================================ */

void XFile_setFileName(XFile* file, const XString* name)
{
    if (!file || !name) return;
    /* Qt 行为（qfile.cpp 的 QFile::setFileName）：文件已打开时先 close 再更新名。
     * 判据用 isOpen（与 Qt 一致）——只看 fd 会漏掉「openMode 已置位但句柄
     * 尚未落地」的中间态。 */
    if (XIODevice_isOpen((XIODevice*)&file->m_parent.m_parent) ||
        XIODevice_fd(&file->m_parent.m_parent) >= 0) {
        XIODevice_close_base((XIODevice*)&file->m_parent.m_parent);
    }

    if (file->m_fileName) XClassDelete(file->m_fileName);
    file->m_fileName = XString_create_copy(name);
}

/* ============================================================================
 * 打开文件
 * ============================================================================ */

bool XFile_open_2(XFile* file, XIODeviceBaseMode mode, XFilePermissions permissions)
{
    /* Qt 行为: Append/NewOnly 隐含 WriteOnly */
    if (mode & (XIODevice_Append | XIODevice_NewOnly)) {
        mode |= XIODevice_WriteOnly;
    }
    if (!XFile_open_base(file, mode)) return false;
    if (permissions != 0) XFile_setPermissions_base(file, permissions);
    return true;
}

bool XFile_open_3(XFile* file, int fd, XIODeviceBaseMode mode, XFileDeviceFileHandleFlags handleFlags)
{
    XIODevice* io;
    if (!file || fd < 0) return false;
    io = (XIODevice*)&file->m_parent.m_parent;
    /* Qt 行为: Append/NewOnly 隐含 WriteOnly */
    if (mode & (XIODevice_Append | XIODevice_NewOnly)) {
        mode |= XIODevice_WriteOnly;
    }
    /* 对齐 QFile::open(int fd, ...)：已打开时拒绝（Qt 同样打印
     * "File already open" 并返回 false）。原实现先 close 再接管，会让
     * 「接管失败也不丢原文件」的调用方语义反过来。 */
    if (XIODevice_isOpen(io) || XIODevice_fd(io) >= 0) return false;
    if ((mode & (XIODevice_ReadOnly | XIODevice_WriteOnly)) == 0) return false;
    /* 关闭传入 fd 的 AutoClose: open_3 不会自动关闭外部传入的 fd, 由 handleFlags 控制 */
    XIODevice_setFd(io, (XFd)fd);
    file->m_parent.m_handleFlags = handleFlags;
    file->m_parent.m_error = XFileDevice_NoError;
    /* 与 VXFile_open 同口径：基类 open 收口 openMode/pos/通道数/errorString。 */
    if (!XIODevice_open(io, mode)) {
        XIODevice_setFd(io, XFD_INVALID);
        return false;
    }
    if (mode & XIODevice_Append)
        (void)XIODevice_seek_base(io, XIODevice_size_base(io));
    XFileDevice_registerAsync(&file->m_parent);
    return true;
}

/* ============================================================================
 * 文件操作（静态函数使用 XDeviceFile API）
 * ============================================================================ */

bool XFile_exists(const XFile* file)
{
    if (!file || !file->m_fileName) return false;
    return XFile_exists_static(file->m_fileName);
}

bool XFile_exists_static(const XString* fileName)
{
    if (!fileName) return false;
    return XDeviceFile_exists(fileName);
}

bool XFile_remove(XFile* file)
{
    if (!file || !file->m_fileName) return false;
    /* Qt 行为: 成员 remove 先关闭文件再删除 */
    if (XIODevice_fd(&file->m_parent.m_parent) >= 0) {
        XIODevice_close_base((XIODevice*)&file->m_parent.m_parent);
    }
    return XFile_remove_static(file->m_fileName);
}

bool XFile_remove_static(const XString* fileName)
{
    if (!fileName) return false;
    return XDeviceFile_removePermanent(fileName);
}

bool XFile_rename(XFile* file, const XString* newName)
{
    if (!file || !file->m_fileName || !newName) return false;
    /* Qt 行为: 成员 rename 先关闭再改名 */
    if (XIODevice_fd(&file->m_parent.m_parent) >= 0) {
        XIODevice_close_base((XIODevice*)&file->m_parent.m_parent);
    }
    return XFile_rename_static(file->m_fileName, newName);
}

bool XFile_rename_static(const XString* oldName, const XString* newName)
{
    if (!oldName || !newName) return false;
    return XDeviceFile_rename(oldName, newName);
}

bool XFile_copy(XFile* file, const XString* newName)
{
    if (!file || !file->m_fileName || !newName) return false;
    /* Qt 行为: 成员 copy 先关闭 */
    if (XIODevice_fd(&file->m_parent.m_parent) >= 0) {
        XIODevice_close_base((XIODevice*)&file->m_parent.m_parent);
    }
    return XFile_copy_static(file->m_fileName, newName);
}

bool XFile_copy_static(const XString* fileName, const XString* newName)
{
    if (!fileName || !newName) return false;
    return XDeviceFile_copy(fileName, newName);
}

bool XFile_link(XFile* file, const XString* linkName)
{
    if (!file || !file->m_fileName || !linkName) return false;
    return XFile_link_static(file->m_fileName, linkName);
}

bool XFile_link_static(const XString* fileName, const XString* linkName)
{
    if (!fileName || !linkName) return false;
    return XDeviceFile_link(fileName, linkName, XLinkType_Symbolic);
}

bool XFile_moveToTrash(XFile* file)
{
    if (!file || !file->m_fileName) return false;
    /* Qt 行为: 成员 moveToTrash 先关闭文件再放入回收站 */
    if (XIODevice_fd(&file->m_parent.m_parent) >= 0) {
        XIODevice_close_base((XIODevice*)&file->m_parent.m_parent);
    }
    return XFile_moveToTrash_static(file->m_fileName, NULL);
}

bool XFile_moveToTrash_static(const XString* fileName, XString* pathInTrash)
{
    /*
     * Qt 行为: QFile::moveToTrash() 在 Windows 上用 SHFileOperation(FO_DELETE|FOF_ALLOWUNDO),
     * 在 Unix 上 (Freedesktop.org Trash v1.0) 把文件 move 到 ~/.local/share/Trash/files.
     * 平台层已经实现 XDeviceFile_remove(Trash), 这里仅做一次抽象调用;
     * 不可用时平台层自行退化到永久删除。
     */
    return XDeviceFile_remove(fileName, XRemoveMode_Trash, pathInTrash);
}

XString* XFile_symLinkTarget(const XFile* file)
{
    if (!file || !file->m_fileName) return XString_create();
    return XFile_symLinkTarget_static(file->m_fileName);
}

XString* XFile_symLinkTarget_static(const XString* fileName)
{
    if (!fileName) return XString_create();
    XString* target = XString_create();
    if (!target) return NULL;
    
    if (!XDeviceFile_readLink(fileName, target)) {
        XClassDelete(target);
        return NULL;
    }
    return target;
}

/* ============================================================================
 * 静态便捷函数
 * ============================================================================ */

bool XFile_resize_static(const XString* fileName, int64_t sz)
{
    XFile file;
    XFile_init_2(&file, fileName);
    /* Qt 行为: 静态 resize 内部打开文件再调整大小 */
    bool result = false;
    if (XIODevice_open_base((XIODevice*)&file, XIODevice_ReadWrite)) {
        result = XFile_resize_base((XFileDevice*)&file, sz);
        XIODevice_close_base((XIODevice*)&file);
    }
    XClassDeinit(&file);
    return result;
}

XFilePermissions XFile_permissions_static(const XString* fileName)
{
    XFile file;
    XFile_init_2(&file, fileName);
    XFilePermissions perms = XFile_permissions_base(&file);
    XClassDeinit(&file);
    return perms;
}

bool XFile_setPermissions_static(const XString* fileName, XFilePermissions permissions)
{
    XFile file;
    XFile_init_2(&file, fileName);
    bool result = XFile_setPermissions_base(&file, permissions);
    XClassDeinit(&file);
    return result;
}

/* ============================================================================
 * 文件名编码转换
 * ============================================================================ */

XByteArray* XFile_encodeName(const XString* fileName)
{
    if (!fileName) return XByteArray_create();
    const char* local = XString_toLocal(fileName);
    if (!local) return XByteArray_create();
    return XByteArray_create_utf8(local);
}

XString* XFile_decodeName(const XByteArray* localFileName)
{
    if (!localFileName) return XString_create();
    int64_t sz = XByteArray_size_base((XByteArray*)localFileName);
    if (sz <= 0) return XString_create();
    const char* data = (const char*)XByteArray_data((XByteArray*)localFileName);
    if (!data) return XString_create();
    /* XByteArray 不保证 NUL 终止, 拷贝到临时 NUL 终止缓冲再 assign */
    char* tmp = (char*)XMalloc_System((size_t)sz + 1);
    if (!tmp) return XString_create();
    XMemcpy(tmp, data, (size_t)sz);
    tmp[sz] = '\0';
    XString* s = XString_create_utf8(tmp);
    XFree_System(tmp);
    return s;
}

XString* XFile_decodeName_2(const char* localFileName)
{
    if (!localFileName) return XString_create();
    return XString_create_utf8(localFileName);
}
#endif // XFILE_OBJECT_ON
#endif /* XFILE_ON */
