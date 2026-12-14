#include "XDir.h"
#include "XDeviceFile.h"
#include "XDeviceDir.h"
#include "XSort.h"
#include "XStringUtils.h"
#include "XCompare.h"
#include "XMemory.h"
#include <stdlib.h>
#include <string.h>
#if XFILE_ON
#if XDIR_ON

/* ============================================================================
 * 虚函数实现
 * ============================================================================ */

static void VXDir_copy(XDir* self, const XDir* other)
{
    if (!self || !other) return;
    if (self == other) return;  /* 自拷贝直接返回，避免先释放自身成员再读取已释放内容 */
    if (XClassIsVtableNull(self))
        XDir_init_1(self);
    
    if (self->m_path) {
        XClassDelete(self->m_path);
    }
    self->m_path = other->m_path ? XString_create_copy(other->m_path) : NULL;
    
    if (self->m_nameFilters) {
        XClassDelete(self->m_nameFilters);
    }
    self->m_nameFilters = other->m_nameFilters ? XStringList_create_copy(other->m_nameFilters) : NULL;
    
    self->m_filters = other->m_filters;
    self->m_sorting = other->m_sorting;
}

static void VXDir_move(XDir* self, XDir* other)
{
    if (!self || !other) return;
    if (self == other) return;  /* 自移动直接返回，避免清空自身内容 */
    if (XClassIsVtableNull(self))
        XDir_init_1(self);
    
    if (self->m_path) {
        XClassDelete(self->m_path);
    }
    self->m_path = other->m_path;
    other->m_path = NULL;
    
    if (self->m_nameFilters) {
        XClassDelete(self->m_nameFilters);
    }
    self->m_nameFilters = other->m_nameFilters;
    other->m_nameFilters = NULL;
    
    self->m_filters = other->m_filters;
    self->m_sorting = other->m_sorting;
    other->m_filters = XDir_AllEntries;
    other->m_sorting = XDir_Name | XDir_IgnoreCase;
}

static void VXDir_deinit(XDir* self)
{
    if (!self) return;
    
    if (self->m_path) {
        XClassDelete(self->m_path);
        self->m_path = NULL;
    }
    
    if (self->m_nameFilters) {
        XClassDelete(self->m_nameFilters);
        self->m_nameFilters = NULL;
    }
    
    if (self->m_cachedEntries) {
        XClassDelete(self->m_cachedEntries);
        self->m_cachedEntries = NULL;
    }
}

/* ============================================================================
 * 虚函数表初始化
 * ============================================================================ */

XVtable* XDir_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XDir)
        XVTABLE_INHERIT_XCLASS(XClass);
        XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXDir_copy);
        XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXDir_move);
        XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXDir_deinit);
        XCLASS_SHOW_SIZE_DEFAULT(XDir);
        return XVTABLE_DEFAULT;
}

/* ============================================================================
 * 构造与析构
 * ============================================================================ */

XDir* XDir_create_1(void)
{
    XDir* dir = (XDir*)XClass_Malloc(XDir);
    if (!dir) return NULL;
    
    XDir_init_1(dir);
    Set_Class_IsHeap(dir, true);
    return dir;
}

XDir* XDir_create_2(const XString* path)
{
    XDir* dir = (XDir*)XClass_Malloc(XDir);
    if (!dir) return NULL;
    
    XDir_init_2(dir, path);
    Set_Class_IsHeap(dir, true);
    return dir;
}

XDir* XDir_create_3(const XString* path, const XStringList* nameFilters,
                    XDirSortFlags sort, XDirFilters filters)
{
    XDir* dir = (XDir*)XClass_Malloc(XDir);
    if (!dir) return NULL;
    
    XDir_init_3(dir, path, nameFilters, sort, filters);
    Set_Class_IsHeap(dir, true);
    return dir;
}

void XDir_init_1(XDir* dir)
{
    if (!dir) return;
    
    XClass_init(&dir->m_class);
    XClassSetVtable(dir, XDir);
    
    dir->m_path = XString_create_utf8(".");
    dir->m_nameFilters = XStringList_create();
    dir->m_filters = XDir_AllEntries;
    dir->m_sorting = XDir_Name | XDir_IgnoreCase;
    
    dir->m_cachedEntries = NULL;
    dir->m_cachedFilters = XDir_NoFilter;
    dir->m_cachedSorting = XDir_NoSort;
    dir->m_cacheValid = false;
}

void XDir_init_2(XDir* dir, const XString* path)
{
    if (!dir) return;
    
    XClass_init(&dir->m_class);
    XClassSetVtable(dir, XDir);
    
    dir->m_path = XString_create_copy(path);
    dir->m_nameFilters = XStringList_create();
    dir->m_filters = XDir_AllEntries;
    dir->m_sorting = XDir_Name | XDir_IgnoreCase;
    
    dir->m_cachedEntries = NULL;
    dir->m_cachedFilters = XDir_NoFilter;
    dir->m_cachedSorting = XDir_NoSort;
    dir->m_cacheValid = false;
}

void XDir_init_3(XDir* dir, const XString* path, const XStringList* nameFilters,
                 XDirSortFlags sort, XDirFilters filters)
{
    if (!dir) return;
    
    XClass_init(&dir->m_class);
    XClassSetVtable(dir, XDir);
    
    dir->m_path = XString_create_copy(path);
    dir->m_nameFilters = XStringList_create_copy(nameFilters);
    dir->m_filters = (filters == XDir_NoFilter) ? XDir_AllEntries : filters;
    dir->m_sorting = (sort == XDir_NoSort) ? (XDir_Name | XDir_IgnoreCase) : sort;
    
    dir->m_cachedEntries = NULL;
    dir->m_cachedFilters = XDir_NoFilter;
    dir->m_cachedSorting = XDir_NoSort;
    dir->m_cacheValid = false;
}

/* ============================================================================
 * 路径操作
 * ============================================================================ */

void XDir_setPath(XDir* dir, const XString* path)
{
    if (!dir || !path) return;
    
    if (dir->m_path) {
        XClassDelete(dir->m_path);
    }
    dir->m_path = XString_create_copy(path);
    dir->m_cacheValid = false;
}

const XString* XDir_path(const XDir* dir)
{
    if (!dir) return NULL;
    return dir->m_path;
}

XString* XDir_dirName(const XDir* dir)
{
    if (!dir || !dir->m_path) return NULL;
    
    /* 如果是相对路径，先解析为绝对路径 */
    XString* absPath = XDir_absolutePath((XDir*)dir);
    if (!absPath) return NULL;
    
    const char* pathUtf8 = XString_toUtf8(absPath);
    if (!pathUtf8) {
        XClassDelete(absPath);
        return NULL;
    }
    
    size_t len = strlen(pathUtf8);
    if (len == 0) {
        XClassDelete(absPath);
        return NULL;
    }
    
    /* 统一分隔符并去除末尾斜杠 */
    char* normalized = (char*)XMalloc_System(len + 1);
    if (!normalized) {
        XClassDelete(absPath);
        return NULL;
    }
    
    for (size_t i = 0; i <= len; i++) {
        normalized[i] = (pathUtf8[i] == '\\') ? '/' : pathUtf8[i];
    }
    
    while (len > 1 && normalized[len - 1] == '/') {
        len--;
    }
    normalized[len] = '\0';
    
    char* lastSlash = strrchr(normalized, '/');
    XString* result;
    if (lastSlash) {
        result = XString_create_utf8(lastSlash + 1);
    } else {
        result = XString_create_utf8(normalized);
    }
    
    XFree_System(normalized);
    XClassDelete(absPath);
    return result;
}

XString* XDir_filePath(const XDir* dir, const XString* fileName)
{
    if (!dir || !dir->m_path || !fileName) return NULL;

    /* 对齐 QDir::filePath 语义：fileName 为绝对路径时原样返回
     * （2026-11-02 根修：此前无条件拼接，绝对名产出"盘符路径+绝对路径"
     * 的非法拼接串，下游 mkdir/exists 全数落空）。 */
    if (XDir_isAbsolutePath(fileName))
        return XString_create_copy(fileName);

    const char* pathUtf8 = XString_toUtf8(dir->m_path);
    const char* fileUtf8 = XString_toUtf8(fileName);
    if (!pathUtf8 || !fileUtf8) return NULL;

    size_t pathLen = strlen(pathUtf8);
    size_t fileLen = strlen(fileUtf8);
    
    while (pathLen > 0 && (pathUtf8[pathLen - 1] == '/' || pathUtf8[pathLen - 1] == '\\')) {
        pathLen--;
    }
    
    size_t fileStart = 0;
    while (fileStart < fileLen && (fileUtf8[fileStart] == '/' || fileUtf8[fileStart] == '\\')) {
        fileStart++;
    }
    
    XString* result = XString_create_utf8("");
    XString_append_with_length_utf8(result, pathUtf8, pathLen);
    XString_append_utf8(result, "/");
    XString_append_utf8(result, fileUtf8 + fileStart);
    
    return result;
}

/* ============================================================================
 * 过滤器和排序
 * ============================================================================ */

void XDir_setFilter(XDir* dir, XDirFilters filters)
{
    if (!dir) return;
    
    if (dir->m_filters != filters) {
        dir->m_filters = filters;
        dir->m_cacheValid = false;
    }
}

XDirFilters XDir_filter(const XDir* dir)
{
    if (!dir) return XDir_NoFilter;
    return dir->m_filters;
}

void XDir_setSorting(XDir* dir, XDirSortFlags sort)
{
    if (!dir) return;
    
    if (dir->m_sorting != sort) {
        dir->m_sorting = sort;
        dir->m_cacheValid = false;
    }
}

XDirSortFlags XDir_sorting(const XDir* dir)
{
    if (!dir) return XDir_NoSort;
    return dir->m_sorting;
}

void XDir_setNameFilters(XDir* dir, const XStringList* nameFilters)
{
    if (!dir) return;
    
    if (dir->m_nameFilters) {
        XClassDelete(dir->m_nameFilters);
    }
    dir->m_nameFilters = XStringList_create_copy(nameFilters);
    dir->m_cacheValid = false;
}

const XStringList* XDir_nameFilters(const XDir* dir)
{
    if (!dir) return NULL;
    return dir->m_nameFilters;
}

/* ============================================================================
 * 通配符匹配（平台无关）
 * ============================================================================ */

static bool XDir_matchWildcard(const char* pattern, const char* str, bool ignoreCase)
{
    while (*pattern && *str) {
        if (*pattern == '*') {
            pattern++;
            if (!*pattern) return true;

            while (*str) {
                if (XDir_matchWildcard(pattern, str, ignoreCase)) {
                    return true;
                }
                str++;
            }
            return false;
        } else if (*pattern == '?') {
            pattern++;
            str++;
        } else {
            XChar pc = XChar_fromLatin1(*pattern);
            XChar sc = XChar_fromLatin1(*str);
            if (!XChar_equals(pc, sc, ignoreCase ? XChar_CaseInsensitive : XChar_CaseSensitive)) return false;
            pattern++;
            str++;
        }
    }
    
    while (*pattern == '*') pattern++;
    return !*pattern && !*str;
}

bool XDir_matchWildcardCaseSensitive(const char* pattern, const char* str)
{
    return XDir_matchWildcard(pattern, str, false);
}

bool XDir_match_1(const XString* filter, const XString* fileName)
{
    if (!filter || !fileName) return false;
    
    const char* filterUtf8 = XString_toUtf8(filter);
    const char* fileUtf8 = XString_toUtf8(fileName);
    
    return XDir_matchWildcard(filterUtf8, fileUtf8, true);
}

bool XDir_match_2(const XStringList* filters, const XString* fileName)
{
    if (!filters || !fileName) return false;
    
    size_t count = XStringList_size_base(filters);
    for (size_t i = 0; i < count; i++) {
        const XString* filter = XStringList_at_base(filters, i);
        if (XDir_match_1(filter, fileName)) {
            return true;
        }
    }
    return false;
}

/* ============================================================================
 * 分隔符转换（平台无关）
 * ============================================================================ */

XChar XDir_separator(void)
{
#ifdef _WIN32
    return XChar_from('\\');
#else
    return XChar_from('/');
#endif
}

XChar XDir_listSeparator(void)
{
#ifdef _WIN32
    return XChar_from(';');
#else
    return XChar_from(':');
#endif
}

XString* XDir_toNativeSeparators(const XString* pathName)
{
    if (!pathName) return NULL;

    /* 经 XString_replace_char 修改对象自身内容；
       XString_toUtf8 返回的是内部编码缓存，禁止强转改写 */
    XString* result = XString_create_copy(pathName);
    if (!result) return NULL;

#ifdef _WIN32
    XString_replace_char(result, XChar_from('/'), XChar_from('\\'), XChar_CaseSensitive);
#endif

    return result;
}

XString* XDir_fromNativeSeparators(const XString* pathName)
{
    if (!pathName) return NULL;

    XString* result = XString_create_copy(pathName);
    if (!result) return NULL;

    XString_replace_char(result, XChar_from('\\'), XChar_from('/'), XChar_CaseSensitive);

    return result;
}

/* ============================================================================
 * 名称过滤器解析（平台无关）
 * ============================================================================ */
XStringList* XDir_nameFiltersFromString(const XString* nameFilter)
{
    if (!nameFilter) return XStringList_create();
    
    const char* filterUtf8 = XString_toUtf8(nameFilter);
    if (!filterUtf8) return XStringList_create();
    
    XStringList* result = XStringList_create();
    
    char* dup = XStrdup(filterUtf8);
    if (!dup) return result;

    /* strtok 有静态状态、非线程安全，按外部依赖约束改用可重入的 XStrtokReentrant */
    char* savePtr = NULL;
    char* token = XStrtokReentrant(dup, " ;", &savePtr);
    while (token) {
        XStringList_push_back_utf8(result, token);
        token = XStrtokReentrant(NULL, " ;", &savePtr);
    }
    
    XFree_System(dup);
    return result;
}

/* ============================================================================
 * 排序功能（平台无关）- 使用 XVector 和自定义比较函数
 * ============================================================================ */

typedef struct {
    XString* name;
    bool isDir;
    int64_t size;
    int64_t time;
} XDirEntryInfo;

typedef struct {
    XDirSortFlags flags;
} XDirSortContext;

static XDirSortContext g_sortContext;

static int XDir_compareByName(const XDirEntryInfo* a, const XDirEntryInfo* b, XDirSortFlags flags)
{
    (void)flags;
    return XString_compare(a->name, b->name);
}

static int XDir_compareByTime(const XDirEntryInfo* a, const XDirEntryInfo* b)
{
    if (a->time < b->time) return XCompare_Less;
    if (a->time > b->time) return XCompare_Greater;
    return XCompare_Equality;
}

static int XDir_compareBySize(const XDirEntryInfo* a, const XDirEntryInfo* b)
{
    if (a->size < b->size) return XCompare_Less;
    if (a->size > b->size) return XCompare_Greater;
    return XCompare_Equality;
}

/* 用 XChar 基元逐字符比较两个 C 字符串（可忽略大小写），
   替代 string.h 的 strcmp/_stricmp/strcasecmp（外部依赖约束禁止直用） */
static int XDir_compareUtf8(const char* a, const char* b, bool ignoreCase)
{
    XChar_CaseSensitivity cs = ignoreCase ? XChar_CaseInsensitive : XChar_CaseSensitive;
    while (*a && *b) {
        if (!XChar_equals(XChar_fromLatin1(*a), XChar_fromLatin1(*b), cs)) {
            return ((int)(unsigned char)*a < (int)(unsigned char)*b) ? XCompare_Less : XCompare_Greater;
        }
        ++a;
        ++b;
    }
    if (*a) return XCompare_Greater;
    if (*b) return XCompare_Less;
    return XCompare_Equality;
}

static int XDir_compareByType(const XDirEntryInfo* a, const XDirEntryInfo* b, XDirSortFlags flags)
{
    const char* nameA = XString_toUtf8(a->name);
    const char* nameB = XString_toUtf8(b->name);

    const char* extA = nameA ? strrchr(nameA, '.') : NULL;
    const char* extB = nameB ? strrchr(nameB, '.') : NULL;

    if (!extA) extA = "";
    if (!extB) extB = "";

    bool ignoreCase = (flags & XDir_IgnoreCase) != 0;
    int result = XDir_compareUtf8(extA, extB, ignoreCase);

    if (result == 0) {
        result = XDir_compareByName(a, b, flags);
    }

    return result;
}

static int32_t XDirEntryInfo_compare(const void* lhs, const void* rhs)
{
    const XDirEntryInfo* a = (const XDirEntryInfo*)lhs;
    const XDirEntryInfo* b = (const XDirEntryInfo*)rhs;
    XDirSortFlags flags = g_sortContext.flags;
    
    int result = 0;
    
    if ((flags & XDir_DirsFirst) || (flags & XDir_DirsLast)) {
        if (a->isDir && !b->isDir) {
            return (flags & XDir_DirsFirst) ? XCompare_Less : XCompare_Greater;
        }
        if (!a->isDir && b->isDir) {
            return (flags & XDir_DirsFirst) ? XCompare_Greater : XCompare_Less;
        }
    }
    
    if (flags & XDir_Type) {
        result = XDir_compareByType(a, b, flags);
    } else {
        switch (flags & XDir_SortByMask) {
            case XDir_Time:
                result = XDir_compareByTime(a, b);
                break;
            case XDir_Size:
                result = XDir_compareBySize(a, b);
                break;
            case XDir_Name:
            case XDir_Unsorted:
            default:
                result = XDir_compareByName(a, b, flags);
                break;
        }
    }
    
    if (flags & XDir_Reversed) {
        result = -result;
    }
    
    return result;
}

/* ============================================================================
 * 通用函数（平台无关）
 * ============================================================================ */

bool XDir_isRelative(const XDir* dir)
{
    return !XDir_isAbsolute(dir);
}

bool XDir_makeAbsolute(XDir* dir)
{
    if (!dir || !dir->m_path) return false;
    
    if (XDir_isAbsolute(dir)) return true;
    
    XString* absPath = XDir_absolutePath(dir);
    if (!absPath) return false;
    
    XClassDelete(dir->m_path);
    dir->m_path = absPath;
    return true;
}

size_t XDir_count(const XDir* dir)
{
    if (!dir) return 0;
    
    if (!dir->m_cacheValid || !dir->m_cachedEntries) {
        XStringList* list = XDir_entryList_1(dir, XDir_NoFilter, XDir_NoSort);
        if (!list) return 0;
        
        XDir* mutableDir = (XDir*)dir;
        if (mutableDir->m_cachedEntries) {
            XClassDelete(mutableDir->m_cachedEntries);
        }
        mutableDir->m_cachedEntries = list;
        mutableDir->m_cachedFilters = dir->m_filters;
        mutableDir->m_cachedSorting = dir->m_sorting;
        mutableDir->m_cacheValid = true;
    }
    
    return XStringList_size_base(dir->m_cachedEntries);
}

XString* XDir_at(const XDir* dir, size_t pos)
{
    if (!dir) return NULL;
    
    size_t count = XDir_count(dir);
    
    if (pos >= count || !dir->m_cachedEntries) {
        return NULL;
    }
    
    const XString* entry = XStringList_at_base(dir->m_cachedEntries, pos);
    return XString_create_copy(entry);
}

XStringList* XDir_entryList_1(const XDir* dir, XDirFilters filters, XDirSortFlags sort)
{
    if (!dir) return NULL;
    
    XDirFilters actualFilters = (filters == XDir_NoFilter) ? dir->m_filters : filters;
    XDirSortFlags actualSort = (sort == XDir_NoSort) ? dir->m_sorting : sort;
    
    if (dir->m_cacheValid && dir->m_cachedEntries &&
        dir->m_cachedFilters == actualFilters &&
        dir->m_cachedSorting == actualSort) {
        return XStringList_create_copy(dir->m_cachedEntries);
    }
    
    return XDir_entryList_2(dir, dir->m_nameFilters, filters, sort);
}

bool XDir_isEmpty(const XDir* dir, XDirFilters filters)
{
    if (!dir) return true;
    
    XDirFilters actualFilters = (filters == XDir_NoFilter) ?
        (XDir_AllEntries | XDir_NoDotAndDotDot) : filters;
    
    XStringList* list = XDir_entryList_1(dir, actualFilters, XDir_NoSort);
    if (!list) return true;
    
    bool empty = (XStringList_size_base(list) == 0);
    XClassDelete(list);
    
    return empty;
}

void XDir_refresh(XDir* dir)
{
    if (!dir) return;
    
    dir->m_cacheValid = false;
    
    if (dir->m_cachedEntries) {
        XClassDelete(dir->m_cachedEntries);
        dir->m_cachedEntries = NULL;
    }
}

bool XDir_isRelativePath(const XString* path)
{
    return !XDir_isAbsolutePath(path);
}

XDir* XDir_home(void)
{
    XString* path = XDir_homePath();
    if (!path) return NULL;
    
    XDir* dir = XDir_create_2(path);
    XClassDelete(path);
    return dir;
}

XDir* XDir_root(void)
{
    XString* path = XDir_rootPath();
    if (!path) return NULL;
    
    XDir* dir = XDir_create_2(path);
    XClassDelete(path);
    return dir;
}

XDir* XDir_temp(void)
{
    XString* path = XDir_tempPath();
    if (!path) return NULL;
    
    XDir* dir = XDir_create_2(path);
    XClassDelete(path);
    return dir;
}

XString* XDir_absoluteFilePath(const XDir* dir, const XString* fileName)
{
    if (!dir || !dir->m_path || !fileName) return NULL;
    
    XString* absPath = XDir_absolutePath(dir);
    if (!absPath) return NULL;
    
    /* 临时对象必须先完整初始化再使用，用完 XClassDeinit 收尾（init_2 会拷贝 absPath） */
    XDir tempDir;
    XDir_init_2(&tempDir, absPath);

    XString* result = XDir_filePath(&tempDir, fileName);

    XClassDeinit(&tempDir);
    XClassDelete(absPath);
    return result;
}

XString* XDir_cleanPath(const XString* path)
{
    if (!path) return NULL;
    
    const char* pathUtf8 = XString_toUtf8(path);
    if (!pathUtf8) return NULL;
    
    size_t len = strlen(pathUtf8);
    if (len == 0) return XString_create();
    
    char* buf = (char*)XMalloc_System(len + 1);
    if (!buf) return NULL;
    
    for (size_t i = 0; i <= len; i++) {
        buf[i] = (pathUtf8[i] == '\\') ? '/' : pathUtf8[i];
    }
    
    char** parts = (char**)XMalloc_System(sizeof(char*) * (len + 1));
    if (!parts) {
        XFree_System(buf);
        return NULL;
    }
    
    int partCount = 0;
    char* p = buf;
    
    bool hasDrivePrefix = false;
    if (len >= 2 && buf[1] == ':' && 
        ((buf[0] >= 'A' && buf[0] <= 'Z') || 
         (buf[0] >= 'a' && buf[0] <= 'z'))) {
        hasDrivePrefix = true;
    }
    
    bool isAbsolute = (buf[0] == '/');
    
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        
        char* start = p;
        
        while (*p && *p != '/') p++;
        
        size_t partLen = p - start;
        
        if (partLen == 1 && start[0] == '.') {
            continue;
        }
        
        if (partLen == 2 && start[0] == '.' && start[1] == '.') {
            if (partCount > 0) {
                if (!(isAbsolute && partCount == 1) && !(hasDrivePrefix && partCount == 1)) {
                    partCount--;
                }
            }
            continue;
        }
        
        start[partLen] = '\0';
        parts[partCount++] = start;
    }
    
    char* finalPath = (char*)XMalloc_System(len + 1);
    if (!finalPath) {
        XFree_System(buf);
        XFree_System(parts);
        return NULL;
    }
    
    finalPath[0] = '\0';
    size_t pos = 0;
    
    if (hasDrivePrefix) {
        finalPath[0] = buf[0];
        finalPath[1] = ':';
        finalPath[2] = '\0';
        pos = 2;
    }
    
    if (isAbsolute) {
        finalPath[pos++] = '/';
        finalPath[pos] = '\0';
    }
    
    for (int i = 0; i < partCount; i++) {
        if (pos > 0 && finalPath[pos - 1] != '/') {
            finalPath[pos++] = '/';
        }
        size_t partLen = strlen(parts[i]);
        XMemcpy(finalPath + pos, parts[i], partLen);
        pos += partLen;
    }
    
    finalPath[pos] = '\0';
    
    if (pos == 0) {
        finalPath[0] = '.';
        finalPath[1] = '\0';
    }
    
    XString* cleanStr = XString_create_utf8(finalPath);
    
    XFree_System(buf);
    XFree_System(parts);
    XFree_System(finalPath);
    
    return cleanStr;
}

/* ============================================================================
 * 搜索路径（平台无关）
 * ============================================================================ */

typedef struct {
    XString* prefix;
    XStringList* paths;
} XDirSearchPathEntry;

/* 前缀→搜索路径注册表：使用库内容器 XVector，条目资源经数据反初始化回调释放，
   禁止手工裸数组+计数管理（容器与数据结构规范） */
static XVector* g_searchPaths = NULL;

/* 条目持有 XString/XStringList 堆对象，注册反初始化回调供容器删除/清空时回收 */
static void XDirSearchPathEntry_deinit(void* data)
{
    XDirSearchPathEntry* entry = (XDirSearchPathEntry*)data;
    if (!entry) return;
    if (entry->prefix) {
        XClassDelete(entry->prefix);
        entry->prefix = NULL;
    }
    if (entry->paths) {
        XClassDelete(entry->paths);
        entry->paths = NULL;
    }
}

static XVector* XDir_searchPathRegistry(void)
{
    if (!g_searchPaths) {
        g_searchPaths = XVector_create(sizeof(XDirSearchPathEntry));
        if (g_searchPaths) {
            XContainerSetDataDeinitMethod(g_searchPaths, XDirSearchPathEntry_deinit);
        }
    }
    return g_searchPaths;
}

static XDirSearchPathEntry* XDir_findSearchPathEntry(const XString* prefix)
{
    XVector* registry = XDir_searchPathRegistry();
    if (!registry) return NULL;

    size_t count = XVector_size_base(registry);
    for (size_t i = 0; i < count; i++) {
        XDirSearchPathEntry* entry = (XDirSearchPathEntry*)XVector_at_base(registry, i);
        if (entry && entry->prefix &&
            XString_equals(entry->prefix, prefix, XChar_CaseSensitive)) {
            return entry;
        }
    }
    return NULL;
}

void XDir_setSearchPaths(const XString* prefix, const XStringList* searchPaths)
{
    if (!prefix) return;

    XDirSearchPathEntry* entry = XDir_findSearchPathEntry(prefix);
    if (entry) {
        if (entry->paths) {
            XClassDelete(entry->paths);
        }
        entry->paths = XStringList_create_copy(searchPaths);
        return;
    }

    XVector* registry = XDir_searchPathRegistry();
    if (!registry) return;

    XDirSearchPathEntry newEntry;
    newEntry.prefix = XString_create_copy(prefix);
    newEntry.paths = XStringList_create_copy(searchPaths);
    XVector_push_back_1_base(registry, &newEntry);
}

void XDir_addSearchPath(const XString* prefix, const XString* path)
{
    if (!prefix || !path) return;

    XDirSearchPathEntry* entry = XDir_findSearchPathEntry(prefix);
    if (entry) {
        if (entry->paths) {
            XStringList_push_back_base(entry->paths, path);
        }
        return;
    }

    XVector* registry = XDir_searchPathRegistry();
    if (!registry) return;

    XDirSearchPathEntry newEntry;
    newEntry.prefix = XString_create_copy(prefix);
    newEntry.paths = XStringList_create();
    if (newEntry.paths) {
        XStringList_push_back_base(newEntry.paths, path);
    }
    XVector_push_back_1_base(registry, &newEntry);
}

XStringList* XDir_searchPaths(const XString* prefix)
{
    if (!prefix) return NULL;

    XDirSearchPathEntry* entry = XDir_findSearchPathEntry(prefix);
    if (entry && entry->paths) {
        return XStringList_create_copy(entry->paths);
    }

    return XStringList_create();
}

/* ============================================================================
 * 目录内容（使用 XDeviceDir API）
 * ============================================================================ */

XStringList* XDir_entryList_2(const XDir* dir, const XStringList* nameFilters,
                              XDirFilters filters, XDirSortFlags sort)
{
    if (!dir || !dir->m_path) return NULL;
    
    XDirFilters actualFilters = (filters == XDir_NoFilter) ? dir->m_filters : filters;
    XDirSortFlags actualSort = (sort == XDir_NoSort) ? dir->m_sorting : sort;
    
    XVector* entryInfos = XVector_create(sizeof(XDirEntryInfo));
    if (!entryInfos) return NULL;
    
    XFd iter = XDeviceDir_openPath(dir->m_path, NULL);
    if (iter == XFD_INVALID) {
        XClassDelete(entryInfos);
        return XStringList_create();
    }
    
    XDirEntry entry;
    entry.name = XString_create();
    if (!entry.name) {
        XDeviceDir_close(iter);
        XClassDelete(entryInfos);
        return XStringList_create();
    }
    
    while (XDeviceDir_readNext(iter, &entry)) {
        if ((actualFilters & XDir_NoDotAndDotDot) == XDir_NoDotAndDotDot) {
            if (XString_equals_utf8(entry.name, ".", XChar_CaseSensitive) ||
                XString_equals_utf8(entry.name, "..", XChar_CaseSensitive)) {
                XString_clear_base(entry.name);
                continue;
            }
        }
        
        {
            bool wantFiles = (actualFilters & XDir_Files) != 0;
            bool wantDirs = (actualFilters & XDir_Dirs) != 0;
            if (wantFiles && wantDirs) {
                /* 同时要文件和目录：过滤非文件非目录的条目 */
                if (!entry.isFile && !entry.isDir) {
                    XString_clear_base(entry.name);
                    continue;
                }
            } else if (wantFiles) {
                if (!entry.isFile) {
                    XString_clear_base(entry.name);
                    continue;
                }
            } else if (wantDirs) {
                if (!entry.isDir) {
                    XString_clear_base(entry.name);
                    continue;
                }
            }
        }
        /* 【语义对齐 Qt 2026-11-15】XDir_Hidden = 「额外包含隐藏条目」
         * （QDir::Hidden 文档口径「List hidden files」，qdir.cpp:1219；
         * 不含该位时隐藏条目被排除，含则照列）。旧实现为「只列隐藏
         * 条目」（与 Qt 相反），台账批 9 登记的差异本轮收口。 */
        if (!(actualFilters & XDir_Hidden) && entry.isHidden) {
            XString_clear_base(entry.name);
            continue;
        }
        if ((actualFilters & XDir_NoSymLinks) && entry.isSymLink) {
            XString_clear_base(entry.name);
            continue;
        }
        
        if (nameFilters && XStringList_size_base(nameFilters) > 0) {
            bool matched = XDir_match_2(nameFilters, entry.name);
            if (!matched) {
                XString_clear_base(entry.name);
                continue;
            }
        }
        
        XDirEntryInfo info;
        info.name = XString_create_copy(entry.name);
        info.isDir = entry.isDir;
        info.size = 0;
        info.time = 0;
        if (!XVector_push_back_1_base(entryInfos, &info)) {
            /* 入列失败（COW 分离/扩容分配失败）：元素未进入向量，后续清理
             * 只遍历已入列元素，必须在此释放本次条目名，否则 info.name 泄漏。 */
            XClassDelete(info.name);
            XString_clear_base(entry.name);
            continue;
        }

        XString_clear_base(entry.name);
    }
    
    XClassDelete(entry.name);
    XDeviceDir_close(iter);
    
    if ((actualSort & XDir_SortByMask) != XDir_Unsorted && XVector_size_base(entryInfos) > 1) {
        g_sortContext.flags = actualSort;
        XContainerSetCompare(entryInfos, XDirEntryInfo_compare);
        XVector_sort_base(entryInfos, XSORT_ASC);
    }
    
    XStringList* result = XStringList_create();
    size_t count = XVector_size_base(entryInfos);
    for (size_t i = 0; i < count; i++) {
        XDirEntryInfo* info = (XDirEntryInfo*)XVector_at_base(entryInfos, i);
        if (info->name) {
            XStringList_push_back_move_base(result, info->name);
            XClassDelete(info->name);
            info->name=NULL;
        }
    }
    
    XClassDelete(entryInfos);
    return result;
}

bool XDir_mkdir(XDir* dir, const XString* dirName)
{
    if (!dir || !dirName) return false;
    XString* fullPath = XDir_filePath(dir, dirName);
    if (!fullPath) return false;
    bool result = XDeviceFile_mkdir(fullPath, false);
    XClassDelete(fullPath);
    return result;
}

bool XDir_mkpath(XDir* dir, const XString* dirPath)
{
    if (!dir || !dirPath) return false;
    XString* fullPath = XDir_filePath(dir, dirPath);
    if (!fullPath) return false;
    /* 对齐 QDir::mkpath 语义：目录已存在时返回 true（2026-11-02 根修，
     * 此前对已存在目录返回 false，导致"确保目录存在"类调用全数误判）。
     * 存在性判断用目录对象自身口径（XFileInfo_exists_static 对目录返回
     * false；XDir_exists_2 会把传入路径当相对名再拼接）。 */
    bool result = true;
    {
        XDir* target = XDir_create_2(fullPath);
        bool exists = target ? XDir_exists_1(target) : false;
        if (target)
            XClassDelete(target);
        if (!exists)
            result = XDeviceFile_mkdir(fullPath, true);
    }
    XClassDelete(fullPath);
    return result;
}

bool XDir_rmdir(XDir* dir, const XString* dirName)
{
    if (!dir || !dirName) return false;
    XString* fullPath = XDir_filePath(dir, dirName);
    if (!fullPath) return false;
    bool result = XDeviceFile_rmdir(fullPath, false);
    XClassDelete(fullPath);
    return result;
}

bool XDir_rmpath(XDir* dir, const XString* dirPath)
{
    if (!dir || !dirPath) return false;
    XString* fullPath = XDir_filePath(dir, dirPath);
    if (!fullPath) return false;
    bool result = XDeviceFile_rmdir(fullPath, false);
    XClassDelete(fullPath);
    return result;
}

bool XDir_removeRecursively(XDir* dir)
{
    if (!dir || !dir->m_path) return false;
    return XDeviceFile_rmdir(dir->m_path, true);
}

bool XDir_removePath_static(const XString* path)
{
    XFileStat st;
    if (!path) return false;
    if (!XDeviceFile_stat(path, &st) || !st.exists) return false;
    /* 类型分流对标 C remove：文件→永久删除；目录→仅空目录可删
       （非递归 rmdir 遇非空目录失败，与 C remove 语义一致）。
       嵌入式适配：Src 禁用 C 标准库 remove，统一走本 API。 */
    return st.isDir ? XDeviceFile_rmdir(path, false)
                    : XDeviceFile_removePermanent(path);
}

bool XDir_remove(XDir* dir, const XString* fileName)
{
    if (!dir || !fileName) return false;
    XString* fullPath = XDir_filePath(dir, fileName);
    if (!fullPath) return false;
    bool result = XDeviceFile_removePermanent(fullPath);
    XClassDelete(fullPath);
    return result;
}

bool XDir_rename(XDir* dir, const XString* oldName, const XString* newName)
{
    if (!dir || !oldName || !newName) return false;
    XString* oldPath = XDir_filePath(dir, oldName);
    XString* newPath = XDir_filePath(dir, newName);
    if (!oldPath || !newPath) {
        if (oldPath) XClassDelete(oldPath);
        if (newPath) XClassDelete(newPath);
        return false;
    }
    bool result = XDeviceFile_rename(oldPath, newPath);
    XClassDelete(oldPath);
    XClassDelete(newPath);
    return result;
}

bool XDir_exists_1(const XDir* dir)
{
    if (!dir || !dir->m_path) return false;
    return XDeviceFile_exists(dir->m_path);
}

bool XDir_exists_2(const XDir* dir, const XString* name)
{
    if (!dir || !name) return false;
    XString* fullPath = XDir_filePath(dir, name);
    if (!fullPath) return false;
    bool result = XDeviceFile_exists(fullPath);
    XClassDelete(fullPath);
    return result;
}

bool XDir_isReadable(const XDir* dir)
{
    if (!dir || !dir->m_path) return false;
    XFileStat stat;
    if (!XDeviceFile_stat(dir->m_path, &stat)) return false;
    return stat.isReadable;
}

bool XDir_isAbsolute(const XDir* dir)
{
    if (!dir || !dir->m_path) return false;
    return XDir_isAbsolutePath(dir->m_path);
}

bool XDir_isRoot(const XDir* dir)
{
    if (!dir || !dir->m_path) return false;
    XString* clean = XDir_cleanPath(dir->m_path);
    if (!clean) return false;
    const char* cleanUtf8 = XString_toUtf8(clean);
    size_t len = strlen(cleanUtf8);
    bool isRoot = false;
#ifdef _WIN32
    if (len == 3 && cleanUtf8[1] == ':' && 
        (cleanUtf8[2] == '\\' || cleanUtf8[2] == '/')) {
        isRoot = true;
    }
#else
    isRoot = (len == 1 && cleanUtf8[0] == '/');
#endif
    XClassDelete(clean);
    return isRoot;
}

bool XDir_isAbsolutePath(const XString* path)
{
    if (!path) return false;
    const char* pathUtf8 = XString_toUtf8(path);
    if (!pathUtf8) return false;
    if (pathUtf8[0] == '/') return true;
#ifdef _WIN32
    if (XChar_isLetter(XChar_fromLatin1(pathUtf8[0])) && pathUtf8[1] == ':') return true;
    if (pathUtf8[0] == '\\' && pathUtf8[1] == '\\') return true;
#endif
    return false;
}

XString* XDir_absolutePath(const XDir* dir)
{
    if (!dir || !dir->m_path) return NULL;
    XString* result = XString_create();
    if (!result) return NULL;
    if (!XDeviceFile_resolvePath(dir->m_path, result, XPathStyle_Absolute)) {
        XClassDelete(result);
        return NULL;
    }
    return result;
}

XString* XDir_canonicalPath(const XDir* dir)
{
    if (!dir || !dir->m_path) return NULL;
    XString* result = XString_create();
    if (!result) return NULL;
    if (!XDeviceFile_resolvePath(dir->m_path, result, XPathStyle_Canonical)) {
        XClassDelete(result);
        return NULL;
    }
    return result;
}

XString* XDir_relativeFilePath(const XDir* dir, const XString* fileName)
{
    if (!dir || !dir->m_path || !fileName) return NULL;
    XString* absDir = XDir_absolutePath(dir);
    XString* absFile = XDir_absoluteFilePath(dir, fileName);
    if (!absDir || !absFile) {
        if (absDir) XClassDelete(absDir);
        if (absFile) XClassDelete(absFile);
        return NULL;
    }
    XClassDelete(absDir);
    return absFile;
}

bool XDir_cd(XDir* dir, const XString* dirName)
{
    if (!dir || !dirName) return false;
    XString* newPath = XDir_filePath(dir, dirName);
    if (!newPath) return false;
    if (!XDeviceFile_exists(newPath)) {
        XClassDelete(newPath);
        return false;
    }
    XFileStat stat;
    if (!XDeviceFile_stat(newPath, &stat) || !stat.isDir) {
        XClassDelete(newPath);
        return false;
    }
    XClassDelete(dir->m_path);
    dir->m_path = newPath;
    dir->m_cacheValid = false;
    return true;
}

bool XDir_cdUp(XDir* dir)
{
    if (!dir || !dir->m_path) return false;
    XString* parent = XString_create_utf8("..");
    bool result = XDir_cd(dir, parent);
    XClassDelete(parent);
    return result;
}

XDir* XDir_current(void)
{
    XString* path = XDir_currentPath();
    if (!path) return NULL;
    XDir* dir = XDir_create_2(path);
    XClassDelete(path);
    return dir;
}

XString* XDir_currentPath(void)
{
    XString* path = XString_create();
    if (!path) return NULL;
    if (!XDeviceFile_getSpecialPath(XSpecialPath_Current, path)) {
        XClassDelete(path);
        return NULL;
    }
    return path;
}

bool XDir_setCurrent(const XString* path)
{
    if (!path) return false;
    return XDeviceFile_setCurrentPath(path);
}

XString* XDir_homePath(void)
{
    XString* path = XString_create();
    if (!path) return NULL;
    if (!XDeviceFile_getSpecialPath(XSpecialPath_Home, path)) {
        XClassDelete(path);
        return NULL;
    }
    return path;
}

XString* XDir_rootPath(void)
{
    XString* path = XString_create();
    if (!path) return NULL;
    if (!XDeviceFile_getSpecialPath(XSpecialPath_Root, path)) {
        XClassDelete(path);
        return NULL;
    }
    return path;
}

XString* XDir_tempPath(void)
{
    XString* path = XString_create();
    if (!path) return NULL;
    if (!XDeviceFile_getSpecialPath(XSpecialPath_Temp, path)) {
        XClassDelete(path);
        return NULL;
    }
    return path;
}

static bool xdir_drives_callback(const XString* path, void* userData)
{
    XStringList* result = (XStringList*)userData;
    XString* drivePath = XString_create_copy(path);
    if (!drivePath) return false;
    XStringList_push_back_move_base(result, drivePath);
    XClassDelete(drivePath);
    return true;
}

XStringList* XDir_drives(void)
{
    XStringList* result = XStringList_create();
    if (!result) return NULL;
    if (!XDeviceFile_enumerateDrives(xdir_drives_callback, result) &&
        XStringList_size_base(result) == 0) {
        XClassDelete(result);
        return NULL;
    }
    return result;
}

/* ============================================================================
 * 目录条目信息列表
 * ============================================================================ */

XFileInfoList* XDir_entryInfoList_1(const XDir* dir, XDirFilters filters, XDirSortFlags sort)
{
    return XDir_entryInfoList_2(dir, NULL, filters, sort);
}

XFileInfoList* XDir_entryInfoList_2(const XDir* dir, const XStringList* nameFilters,
                                    XDirFilters filters, XDirSortFlags sort)
{
    if (!dir || !dir->m_path) return NULL;
    
    XStringList* names = XDir_entryList_2(dir, nameFilters, filters, sort);
    if (!names) return NULL;
    
    XFileInfoList* result = XVector_create(sizeof(XFileInfo));
    if (!result) {
        XClassDelete(names);
        return NULL;
    }
    
    XContainerSetDataCopyMethod(result, (XCDataCopyMethod)XClass_copy_base);
    XContainerSetDataMoveMethod(result, (XCDataMoveMethod)XClass_move_base);
    XContainerSetDataDeinitMethod(result, (XCDataDeinitMethod)XClass_deinit_base);
    
    size_t count = XStringList_size_base(names);
    for (size_t i = 0; i < count; i++) {
        const XString* name = XStringList_at_base(names, i);
        XString* fullPath = XDir_filePath(dir, name);
        if (fullPath) {
            XFileInfo info;
            XFileInfo_init_1(&info);
            XFileInfo_setFile_1(&info, fullPath);
            XVector_push_back_1_base(result, &info);
            XClassDeinit(&info);
            XClassDelete(fullPath);
        }
    }
    
    XClassDelete(names);
    return result;
}
#endif // XDIR_ON
#endif /* XFILE_ON */
