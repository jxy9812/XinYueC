/******************************************************************************
 * @file       XUrl.c
 * @brief      XUrl URL 类实现（对标 Qt 6.8 QUrl）
 * @author     XinYueC 团队
 ******************************************************************************/
#include "XUrl.h"
#include <string.h>
#include <stdint.h>
#include "XMemory.h"
#include "XStringUtils.h"

/* ========== 内部 URL 解析函数 ========== */

/**
 * @brief      将十六进制字符转换为数值
 * @param c    十六进制字符
 * @return     数值（0~15），无效返回 -1
 */
static int XUrl_hexCharToInt(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/**
 * @brief      判断字符是否为 URL 保留字符
 * @param c    字符
 * @return     保留字符返回 true
 */
/* [死码清理] isReservedChar 已删除：全仓无调用点（见审计清单）。
 */

/**
 * @brief      判断字符是否为 URL 非保留字符（可不用编码）
 * @param c    字符
 * @return     非保留字符返回 true
 */
static bool XUrl_isUnreservedChar(char c)
{
    return XIsAlnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == '~';
}

/**
 * @brief      URL 百分比编码一个字符
 * @param c    字符
 * @param out  输出缓冲区（至少 4 字节）
 * @return     编码后的字符数
 */
static int XUrl_percentEncode(char c, char* out)
{
    if (XUrl_isUnreservedChar(c)) {
        out[0] = c;
        out[1] = '\0';
        return 1;
    }
    XSnprintf(out, 4, "%%%02X", (unsigned char)c);
    return 3;
}

/**
 * @brief      URL 百分比解码
 * @param src  输入字符串
 * @param dst  输出缓冲区
 * @return     解码后的字符数
 */
static int XUrl_percentDecode(const char* src, char* dst)
{
    int i = 0, j = 0;
    while (src[i]) {
        if (src[i] == '%' && src[i+1] && src[i+2]) {
            int hi = XUrl_hexCharToInt(src[i+1]);
            int lo = XUrl_hexCharToInt(src[i+2]);
            if (hi >= 0 && lo >= 0) {
                dst[j++] = (char)((hi << 4) | lo);
                i += 3;
                continue;
            }
        }
        dst[j++] = src[i++];
    }
    dst[j] = '\0';
    return j;
}

/**
 * @brief      解析 URL 字符串（基本实现）
 * @param self 目标 XUrl 对象指针
 * @param urlString URL 字符串
 * @param mode 解析模式
 */
static void XUrl_parseUrl(XUrl* self, const char* urlString, XUrl_ParsingMode mode)
{
    if (!self || !urlString) return;
    
    /* 清除旧数据 */
    if (self->m_scheme) XString_clear_base(self->m_scheme);
    if (self->m_userName) XString_clear_base(self->m_userName);
    if (self->m_password) XString_clear_base(self->m_password);
    if (self->m_host) XString_clear_base(self->m_host);
    if (self->m_path) XString_clear_base(self->m_path);
    if (self->m_query) XString_clear_base(self->m_query);
    if (self->m_fragment) XString_clear_base(self->m_fragment);
    self->m_port = -1;
    self->m_isValid = true;

    const char* p = urlString;
    const char* end = p + XStrlen(p);
    
    /* 1. 解析方案（scheme） */
    const char* schemeEnd = XStrstr(p, "://");
    if (schemeEnd && schemeEnd > p) {
        char scheme[64];
        size_t len = (size_t)(schemeEnd - p);
        if (len < sizeof(scheme)) {
            XStrncpy(scheme, p, len);
            scheme[len] = '\0';
            XString_append_utf8(self->m_scheme, scheme);
        }
        p = schemeEnd + 3;
    }
    
    /* 2. 解析权限部分（authority = userinfo@host:port） */
    const char* pathStart = NULL;
    const char* slashPos = XStrchr(p, '/');
    const char* queryPos = XStrchr(p, '?');
    const char* fragPos = XStrchr(p, '#');
    
    /* 查找路径开始位置 */
    if (slashPos) {
        pathStart = slashPos;
    } else if (queryPos) {
        pathStart = queryPos;
    } else if (fragPos) {
        pathStart = fragPos;
    } else {
        pathStart = end;
    }
    
    /* 解析 authority */
    if (p < pathStart) {
        const char* atPos = NULL;
        const char* scan = p;
        while (scan < pathStart) {
            if (*scan == '@') {
                atPos = scan;
            } else if (*scan == '/' || *scan == '?' || *scan == '#') {
                break;
            }
            scan++;
        }
        
        if (atPos) {
            /* 解析 userinfo */
            const char* colonPos = NULL;
            scan = p;
            while (scan < atPos) {
                if (*scan == ':') { colonPos = scan; break; }
                scan++;
            }
            if (colonPos) {
                /* username:password */
                char userName[256], password[256];
                size_t ulen = (size_t)(colonPos - p);
                size_t plen = (size_t)(atPos - colonPos - 1);
                if (ulen < sizeof(userName) && plen < sizeof(password)) {
                    XStrncpy(userName, p, ulen); userName[ulen] = '\0';
                    XStrncpy(password, colonPos + 1, plen); password[plen] = '\0';
                    XString_append_utf8(self->m_userName, userName);
                    XString_append_utf8(self->m_password, password);
                }
            } else {
                /* 只有用户名 */
                char userName[256];
                size_t ulen = (size_t)(atPos - p);
                if (ulen < sizeof(userName)) {
                    XStrncpy(userName, p, ulen); userName[ulen] = '\0';
                    XString_append_utf8(self->m_userName, userName);
                }
            }
            p = atPos + 1;
        }
        
        /* 解析 host:port */
        const char* hostStart = p;
        const char* hostEnd = pathStart;
        
        /* IPv6 地址 */
        if (*hostStart == '[') {
            const char* bracketEnd = XStrchr(hostStart, ']');
            if (bracketEnd && bracketEnd < hostEnd) {
                char host[256];
                size_t hlen = (size_t)(bracketEnd - hostStart - 1);
                if (hlen < sizeof(host)) {
                    XStrncpy(host, hostStart + 1, hlen); host[hlen] = '\0';
                    XString_append_utf8(self->m_host, host);
                }
                hostStart = bracketEnd + 1;
            }
        }
        
        /* 解析端口 */
        const char* portColon = NULL;
        scan = hostStart;
        while (scan < hostEnd) {
            if (*scan == ':') { portColon = scan; break; }
            scan++;
        }
        
        if (portColon) {
            /* 有主机和端口 */
            if (self->m_host && XString_size(self->m_host) == 0) {
                /* 不是 IPv6，需要提取主机 */
                char host[256];
                size_t hlen = (size_t)(portColon - hostStart);
                if (hlen < sizeof(host)) {
                    XStrncpy(host, hostStart, hlen); host[hlen] = '\0';
                    XString_append_utf8(self->m_host, host);
                }
            }
            self->m_port = (int)XStrtol(portColon + 1, NULL, 10);
        } else {
            /* 没有端口，只有主机 */
            if (hostStart < hostEnd) {
                char host[256];
                size_t hlen = (size_t)(hostEnd - hostStart);
                if (hlen < sizeof(host)) {
                    XStrncpy(host, hostStart, hlen); host[hlen] = '\0';
                    XString_append_utf8(self->m_host, host);
                }
            }
        }
        p = pathStart;
    }
    
    /* 3. 解析路径 */
    if (p < end && (*p == '/')) {
        const char* pathEnd = queryPos ? queryPos : (fragPos ? fragPos : end);
        if (pathEnd > p) {
            char path[4096];
            size_t plen = (size_t)(pathEnd - p);
            if (plen < sizeof(path)) {
                XStrncpy(path, p, plen); path[plen] = '\0';
                XString_append_utf8(self->m_path, path);
            }
        }
        p = pathEnd;
    } else if (p < end && *p != '?' && *p != '#') {
        /* 相对路径 */
        const char* pathEnd = queryPos ? queryPos : (fragPos ? fragPos : end);
        if (pathEnd > p) {
            char path[4096];
            size_t plen = (size_t)(pathEnd - p);
            if (plen < sizeof(path)) {
                XStrncpy(path, p, plen); path[plen] = '\0';
                XString_append_utf8(self->m_path, path);
            }
        }
        p = pathEnd;
    }
    
    /* 4. 解析查询 */
    if (queryPos && queryPos < (fragPos ? fragPos : end)) {
        const char* qEnd = fragPos ? fragPos : end;
        if (qEnd > queryPos + 1) {
            char query[4096];
            size_t qlen = (size_t)(qEnd - queryPos - 1);
            if (qlen < sizeof(query)) {
                XStrncpy(query, queryPos + 1, qlen); query[qlen] = '\0';
                XString_append_utf8(self->m_query, query);
            }
        }
    }
    
    /* 5. 解析片段 */
    if (fragPos && fragPos + 1 < end) {
        char fragment[4096];
        size_t flen = XStrlen(fragPos + 1);
        if (flen < sizeof(fragment)) {
            XStrncpy(fragment, fragPos + 1, flen); fragment[flen] = '\0';
            XString_append_utf8(self->m_fragment, fragment);
        }
    }
}

/* ========== 内部静态虚函数实现 ========== */

static void VXUrl_deinit(XUrl* self)
{
    if (!self) return;
    XClassDelete(self->m_scheme);   self->m_scheme = NULL;
    XClassDelete(self->m_userName); self->m_userName = NULL;
    XClassDelete(self->m_password); self->m_password = NULL;
    XClassDelete(self->m_host);     self->m_host = NULL;
    XClassDelete(self->m_path);     self->m_path = NULL;
    XClassDelete(self->m_query);    self->m_query = NULL;
    XClassDelete(self->m_fragment); self->m_fragment = NULL;
    XClassDelete(self->m_userInfo); self->m_userInfo = NULL;
    XClassDelete(self->m_authority); self->m_authority = NULL;
}

static void VXUrl_copy(XUrl* dest, const XUrl* src)
{
    if (!dest || !src || dest == src) return;
    /* 目标未 init 则自动 init，让 copy_base 可在未初始化目标上安全调用 */
    if (XClassIsVtableNull(dest)) {
        XUrl_init(dest);
    }
    if (!dest->m_scheme || !dest->m_userName || !dest->m_password || !dest->m_host ||
        !dest->m_path || !dest->m_query || !dest->m_fragment || !dest->m_userInfo ||
        !dest->m_authority)
        return;
    if (src->m_scheme) XClassCopy(dest->m_scheme, src->m_scheme);
    else XString_clear_base(dest->m_scheme);
    if (src->m_userName) XClassCopy(dest->m_userName, src->m_userName);
    else XString_clear_base(dest->m_userName);
    if (src->m_password) XClassCopy(dest->m_password, src->m_password);
    else XString_clear_base(dest->m_password);
    if (src->m_host) XClassCopy(dest->m_host, src->m_host);
    else XString_clear_base(dest->m_host);
    if (src->m_path) XClassCopy(dest->m_path, src->m_path);
    else XString_clear_base(dest->m_path);
    if (src->m_query) XClassCopy(dest->m_query, src->m_query);
    else XString_clear_base(dest->m_query);
    if (src->m_fragment) XClassCopy(dest->m_fragment, src->m_fragment);
    else XString_clear_base(dest->m_fragment);
    /* 缓存由 const 访问按需重建，复制时不能共享临时视图。 */
    XString_clear_base(dest->m_userInfo);
    XString_clear_base(dest->m_authority);
    dest->m_port = src->m_port;
    dest->m_isValid = src->m_isValid;
}

static void VXUrl_move(XUrl* dest, XUrl* src)
{
    if (!dest || !src || dest == src) return;
    /* 目标未 init 则自动 init */
    if (XClassIsVtableNull(dest)) {
        XUrl_init(dest);
    }
    if (!dest->m_scheme || !dest->m_userName || !dest->m_password || !dest->m_host ||
        !dest->m_path || !dest->m_query || !dest->m_fragment || !dest->m_userInfo ||
        !dest->m_authority || !src->m_scheme || !src->m_userName || !src->m_password ||
        !src->m_host || !src->m_path || !src->m_query || !src->m_fragment ||
        !src->m_userInfo || !src->m_authority)
        return;
    /* 移动各字符串内容，源 URL 仍保持已初始化且可继续使用。 */
    XClassMove(dest->m_scheme, src->m_scheme);
    XClassMove(dest->m_userName, src->m_userName);
    XClassMove(dest->m_password, src->m_password);
    XClassMove(dest->m_host, src->m_host);
    XClassMove(dest->m_path, src->m_path);
    XClassMove(dest->m_query, src->m_query);
    XClassMove(dest->m_fragment, src->m_fragment);
    XString_clear_base(dest->m_userInfo);
    XString_clear_base(dest->m_authority);
    XString_clear_base(src->m_userInfo);
    XString_clear_base(src->m_authority);
    dest->m_port = src->m_port;
    dest->m_isValid = src->m_isValid;
    src->m_port = -1;
    src->m_isValid = false;
}

/* ========== 虚函数表初始化 ========== */

XVtable* XUrl_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XUrl)
    XVTABLE_INHERIT_XCLASS(XClass);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXUrl_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXUrl_move);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXUrl_deinit);
    return XVTABLE_DEFAULT;
}

/* ========== 创建与初始化 ========== */

XUrl* XUrl_create_copy(const XUrl* other)
{
    if (!other) return NULL;
    XUrl* self = XUrl_create();
    if (!self) return NULL;
    XClassCopy(self, other);
    return self;
}

XUrl* XUrl_create_move(XUrl* other)
{
    if (!other) return NULL;
    XUrl* self = XUrl_create();
    if (!self) return NULL;
    XClassMove(self, other);
    return self;
}

XUrl* XUrl_create_ex(XMemoryType memory, const XString* urlString, XUrl_ParsingMode mode)
{
    XUrl* self = (XUrl*)XMemory_malloc(sizeof(XUrl), memory);
    if (!self) return NULL;
    XUrl_init(self);
    Set_Class_Memory(self, memory); Set_Class_IsHeap(self, true);
    if (urlString)
        XUrl_setUrl(self, urlString, mode);
    return self;
}

void XUrl_init(XUrl* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(XUrl));
    XClass_init((XClass*)self);
    XClassSetVtable(self, XUrl);
    self->m_scheme   = XString_create();
    self->m_userName = XString_create();
    self->m_password = XString_create();
    self->m_host     = XString_create();
    self->m_path     = XString_create();
    self->m_query    = XString_create();
    self->m_fragment = XString_create();
    self->m_userInfo = XString_create();
    self->m_authority = XString_create();
    self->m_port = -1;
    self->m_isValid = false;
}

void XUrl_init_ex(XUrl* self, const XString* urlString, XUrl_ParsingMode mode)
{
    XUrl_init(self);
    XUrl_setUrl(self, urlString, mode);
}

/* XUrl_copy / XUrl_move / XClassCopy / XClassMove / XClassDeinit / XClassDelete
   通过宏映射到 XClass_*_base，使用前需确保目标已初始化（XUrl_init） */

/* ========== 虚函数调度 ========== */
/* copy_base / move_base / deinit_base / delete_base 全部通过宏映射到 XClass_*_base */

/* ========== 设置 URL ========== */

void XUrl_setUrl(XUrl* self, const XString* urlString, XUrl_ParsingMode mode)
{
    if (!self) return;
    if (!urlString || XString_isEmpty_base(urlString)) {
        XString_clear_base(self->m_scheme);
        XString_clear_base(self->m_userName);
        XString_clear_base(self->m_password);
        XString_clear_base(self->m_host);
        XString_clear_base(self->m_path);
        XString_clear_base(self->m_query);
        XString_clear_base(self->m_fragment);
        self->m_port = -1;
        self->m_isValid = false;
        return;
    }
    XUrl_parseUrl(self, XString_toUtf8(urlString), mode);
}

void XUrl_setEncodedUrl(XUrl* self, const XString* urlString, XUrl_ParsingMode mode)
{
    if (!urlString) return;
    /* 先解码再设置 */
    char decoded[4096];
    XUrl_percentDecode(XString_toUtf8(urlString), decoded);
    XUrl_setUrl(self, urlString, mode);
}

/* ========== 查询方法 ========== */

bool XUrl_isValid(const XUrl* self)
{
    return self && self->m_isValid;
}

bool XUrl_isEmpty(const XUrl* self)
{
    if (!self) return true;
    return XString_size(self->m_scheme) == 0 &&
           XString_size(self->m_host) == 0 &&
           XString_size(self->m_path) == 0 &&
           XString_size(self->m_query) == 0 &&
           XString_size(self->m_fragment) == 0;
}

bool XUrl_isRelative(const XUrl* self)
{
    return self && XString_size(self->m_scheme) == 0;
}

bool XUrl_isLocalFile(const XUrl* self)
{
    if (!self) return false;
    const XString* scheme = XUrl_scheme_const(self);
    return XString_equals_utf8(scheme, "file", XChar_CaseSensitive);
}

/* ========== 组件访问 ========== */

const XString* XUrl_scheme_const(const XUrl* self)
{
    return self ? self->m_scheme : NULL;
}

void XUrl_setScheme(XUrl* self, const XString* scheme)
{
    if (!self) return;
    XString_clear_base(self->m_scheme);
    if (scheme) XString_append(self->m_scheme, scheme);
}

const XString* XUrl_userName_const(const XUrl* self)
{
    return self ? self->m_userName : NULL;
}

void XUrl_setUserName(XUrl* self, const XString* userName)
{
    if (!self) return;
    XString_clear_base(self->m_userName);
    if (userName) XString_append(self->m_userName, userName);
}

const XString* XUrl_password_const(const XUrl* self)
{
    return self ? self->m_password : NULL;
}

void XUrl_setPassword(XUrl* self, const XString* password)
{
    if (!self) return;
    XString_clear_base(self->m_password);
    if (password) XString_append(self->m_password, password);
}

const XString* XUrl_host_const(const XUrl* self)
{
    return self ? self->m_host : NULL;
}

void XUrl_setHost(XUrl* self, const XString* host)
{
    if (!self) return;
    XString_clear_base(self->m_host);
    if (host) XString_append(self->m_host, host);
}

int XUrl_port(const XUrl* self)
{
    return self ? self->m_port : -1;
}

void XUrl_setPort(XUrl* self, int port)
{
    if (self) self->m_port = port;
}

const XString* XUrl_path_const(const XUrl* self)
{
    return self ? self->m_path : NULL;
}

void XUrl_setPath(XUrl* self, const XString* path)
{
    if (!self) return;
    XString_clear_base(self->m_path);
    if (path) XString_append(self->m_path, path);
}

const XString* XUrl_query_const(const XUrl* self)
{
    return self ? self->m_query : NULL;
}

void XUrl_setQuery(XUrl* self, const XString* query)
{
    if (!self) return;
    XString_clear_base(self->m_query);
    if (query) XString_append(self->m_query, query);
}

const XString* XUrl_fragment_const(const XUrl* self)
{
    return self ? self->m_fragment : NULL;
}

void XUrl_setFragment(XUrl* self, const XString* fragment)
{
    if (!self) return;
    XString_clear_base(self->m_fragment);
    if (fragment) XString_append(self->m_fragment, fragment);
}


const XString* XUrl_userInfo_const(const XUrl* self)
{
    if (!self) return NULL;
    XString* result = ((XUrl*)self)->m_userInfo;
    if (!result) return NULL;
    XString_clear_base(result);
    const XString* user = XUrl_userName_const(self);
    const XString* pass = XUrl_password_const(self);
    bool hasUser = user && !XString_isEmpty_base(user);
    bool hasPass = pass && !XString_isEmpty_base(pass);
    if (hasUser) XString_append(result, user);
    if (hasUser && hasPass) XString_append_utf8(result, ":");
    if (hasPass) XString_append(result, pass);
    return result;
}

void XUrl_setUserInfo(XUrl* self, const XString* userInfo)
{
    if (!self) return;
    XString_clear_base(self->m_userName);
    XString_clear_base(self->m_password);
    if (!userInfo) return;
    const char* utf8 = XString_toUtf8(userInfo);
    const char* colon = XStrchr(utf8, ':');
    if (colon) {
        char user[256];
        size_t ulen = (size_t)(colon - utf8);
        if (ulen < sizeof(user)) {
            XStrncpy(user, utf8, ulen); user[ulen] = '\0';
            XString_append_utf8(self->m_userName, user);
        }
        XString_append_utf8(self->m_password, colon + 1);
    } else {
        XString_append(self->m_userName, userInfo);
    }
}

const XString* XUrl_authority_const(const XUrl* self)
{
    if (!self) return NULL;
    XString* result = ((XUrl*)self)->m_authority;
    if (!result) return NULL;
    XString_clear_base(result);
    const XString* user = XUrl_userName_const(self);
    const XString* pass = XUrl_password_const(self);
    const XString* host = XUrl_host_const(self);
    int port = XUrl_port(self);
    bool hasUser = user && !XString_isEmpty_base(user);
    bool hasPass = pass && !XString_isEmpty_base(pass);
    bool hasHost = host && !XString_isEmpty_base(host);
    if (hasUser) {
        XString_append(result, user);
        if (hasPass) {
            XString_append_utf8(result, ":");
            XString_append(result, pass);
        }
        XString_append_utf8(result, "@");
    }
    if (hasHost) {
        XString_append(result, host);
    }
    if (port >= 0) {
        char portBuf[16];
        XSnprintf(portBuf, sizeof(portBuf), ":%d", port);
        XString_append_utf8(result, portBuf);
    }
    return result;
}

XString* XUrl_toString(const XUrl* self)
{
    if (!self) return NULL;
    XString* result = XString_create();
    if (!result) return NULL;
    const XString* scheme = XUrl_scheme_const(self);
    const XString* authority = XUrl_authority_const(self);
    const XString* path = XUrl_path_const(self);
    const XString* query = XUrl_query_const(self);
    const XString* fragment = XUrl_fragment_const(self);
    bool hasScheme = scheme && !XString_isEmpty_base(scheme);
    if (hasScheme) {
        XString_append(result, scheme);
        XString_append_utf8(result, "://");
    }
    if (authority) XString_append(result, authority);
    if (path) XString_append(result, path);
    if (query && !XString_isEmpty_base(query)) {
        XString_append_utf8(result, "?");
        XString_append(result, query);
    }
    if (fragment && !XString_isEmpty_base(fragment)) {
        XString_append_utf8(result, "#");
        XString_append(result, fragment);
    }
    return result;
}

XString* XUrl_toEncoded(const XUrl* self)
{
    if (!self) return NULL;
    XString* plain = XUrl_toString(self);
    if (!plain) return NULL;
    XString* result = XString_create();
    if (!result) { XClassDelete(plain); return NULL; }
    const char* utf8 = XString_toUtf8(plain);
    for (int i = 0; utf8[i]; i++) {
        char enc[4];
        int n = XUrl_percentEncode(utf8[i], enc);
        XString_append_utf8(result, enc);
    }
    XClassDelete(plain);
    return result;
}

XString* XUrl_toDisplayString(const XUrl* self, int options)
{
    if (!self) return NULL;
    XString* result = XUrl_toString(self);
    if (!result) return NULL;
    char* temp = XStrdup(XString_toUtf8(result));
    if (!temp) { XClassDelete(result); return NULL; }
    if (options & XUrl_RemoveScheme) {
        const XString* scheme = XUrl_scheme_const(self);
        if (scheme && !XString_isEmpty_base(scheme)) {
            const char* sp = XStrstr(temp, "://");
            if (sp) {
                size_t remain = XStrlen(sp + 3) + 1;
                XMemmove(temp, sp + 3, remain);
            }
        }
    }
    if (options & XUrl_RemovePassword) {
        const char* at = XStrchr(temp, '@');
        const char* colon = XStrchr(temp, ':');
        if (colon && at && colon < at) {
            size_t remain = XStrlen(at) + 1;
            XMemmove(temp + (colon - temp), at, remain);
        }
    }
    if (options & XUrl_RemoveFragment) {
        const char* hash = XStrchr(temp, '#');
        if (hash) temp[hash - temp] = '\0';
    }
    if (options & XUrl_RemoveQuery) {
        const char* qm = XStrchr(temp, '?');
        if (qm) temp[qm - temp] = '\0';
    }
    if (options & XUrl_StripTrailingSlash) {
        size_t len = XStrlen(temp);
        if (len > 0 && temp[len-1] == '/') temp[len-1] = '\0';
    }
    XString_assign_utf8(result, temp);
    XFree_System(temp);
    return result;
}
XUrl* XUrl_fromLocalFile(const XString* localfile)
{
    if (!localfile) return NULL;
    XString* urlBuf = XString_create();
    if (!urlBuf) return NULL;
    XString_append_utf8(urlBuf, "file:///");
    XString_append(urlBuf, localfile);
    XUrl* url = XUrl_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, urlBuf, XUrl_TolerantMode);
    XClassDelete(urlBuf);
    return url;
}


const XString* XUrl_toLocalFile_const(const XUrl* self)
{
    if (!self) return NULL;
    if (!XUrl_isLocalFile(self)) return NULL;
    /* _const 语义：返回内部 m_path 借用指针（禁止释放），不新建对象；
       路径保留原始形式（含前导 '/'，对齐 QUrl::toLocalFile）。 */
    return XUrl_path_const(self);
}

void XUrl_resolved(const XUrl* self, const XString* relative, XUrl* out)
{
    if (!self || !out) return;
    /* out 未初始化（vtable 为空）时兜底 init（同 VXUrl_copy/move 约定）：
       已初始化的 out 不再重复 init 覆盖旧成员，未初始化的 out 也保证
       后续 XClassCopy/setUrl 不会解引用未初始化成员。 */
    if (XClassIsVtableNull(out)) {
        XUrl_init(out);
    }
    if (!relative || XString_isEmpty_base(relative)) {
        XClassCopy(out, self);
        return;
    }
    const char* relUtf8 = XString_toUtf8(relative);
    if (XStrstr(relUtf8, "://")) {
        XUrl_setUrl(out, relative, XUrl_TolerantMode);
        return;
    }
    XString* base = XUrl_toString(self);
    if (!base) return;
    char* baseUtf8 = XStrdup(XString_toUtf8(base));
    XClassDelete(base);
    if (!baseUtf8) return;
    const char* lastSlash = XStrrchr(baseUtf8, '/');
    size_t baseLength = XStrlen(baseUtf8);
    size_t relativeLength = XStrlen(relUtf8);
    size_t prefixLength;
    bool hasDirectoryPrefix = lastSlash && lastSlash > baseUtf8 + 6;
    if (hasDirectoryPrefix)
        prefixLength = (size_t)(lastSlash - baseUtf8) + 1;
    else
        prefixLength = baseLength + 1;
    if (prefixLength > SIZE_MAX - relativeLength - 1) {
        XFree_System(baseUtf8);
        return;
    }
    char* combinedUtf8 = (char*)XMalloc_System(prefixLength + relativeLength + 1);
    if (!combinedUtf8) {
        XFree_System(baseUtf8);
        return;
    }
    if (hasDirectoryPrefix)
        XMemcpy(combinedUtf8, baseUtf8, prefixLength);
    else {
        XMemcpy(combinedUtf8, baseUtf8, baseLength);
        combinedUtf8[baseLength] = '/';
    }
    XMemcpy(combinedUtf8 + prefixLength, relUtf8, relativeLength);
    combinedUtf8[prefixLength + relativeLength] = '\0';
    XString* combined = XString_create_utf8(combinedUtf8);
    XFree_System(combinedUtf8);
    XFree_System(baseUtf8);
    XUrl_setUrl(out, combined, XUrl_TolerantMode);
    XClassDelete(combined);
}

XString* XUrl_toPercentEncoding(const XString* input, const XString* exclude, const XString* include)
{
    if (!input) return NULL;
    XString* result = XString_create();
    if (!result) return NULL;
    const char* inUtf8 = XString_toUtf8(input);
    const char* exUtf8 = exclude ? XString_toUtf8(exclude) : NULL;
    const char* inUtf8Inc = include ? XString_toUtf8(include) : NULL;
    for (int i = 0; inUtf8[i]; i++) {
        char c = inUtf8[i];
        bool shouldEncode = true;
        if (XUrl_isUnreservedChar(c)) shouldEncode = false;
        if (exUtf8 && XStrchr(exUtf8, c)) shouldEncode = false;
        if (inUtf8Inc && XStrchr(inUtf8Inc, c)) shouldEncode = true;
        if (shouldEncode) {
            char enc[4];
            XUrl_percentEncode(c, enc);
            XString_append_utf8(result, enc);
        } else {
            char str[2] = {c, '\0'};
            XString_append_utf8(result, str);
        }
    }
    return result;
}
XString* XUrl_fromPercentEncoding(const XString* input)
{
    if (!input) return NULL;
    char decoded[4096];
    XUrl_percentDecode(XString_toUtf8(input), decoded);
    return XString_create_utf8(decoded);
}

bool XUrl_equals(const XUrl* a, const XUrl* b)
{
    if (a == b) return true;
    if (!a || !b) return false;
    if (a->m_port != b->m_port) return false;
    if (a->m_isValid != b->m_isValid) return false;
    return XString_equals(XUrl_scheme_const(a), XUrl_scheme_const(b), XChar_CaseSensitive) &&
           XString_equals(XUrl_host_const(a), XUrl_host_const(b), XChar_CaseSensitive) &&
           XString_equals(XUrl_path_const(a), XUrl_path_const(b), XChar_CaseSensitive) &&
           XString_equals(XUrl_query_const(a), XUrl_query_const(b), XChar_CaseSensitive) &&
           XString_equals(XUrl_fragment_const(a), XUrl_fragment_const(b), XChar_CaseSensitive) &&
           XString_equals(XUrl_userName_const(a), XUrl_userName_const(b), XChar_CaseSensitive) &&
           XString_equals(XUrl_password_const(a), XUrl_password_const(b), XChar_CaseSensitive);
}

void XUrl_swap(XUrl* a, XUrl* b)
{
    if (!a || !b) return;
    /* 逐成员交换对象自有资源（9 个 XString* 与值成员）；整体结构体赋值会连同
       m_class 的分配器/堆所有权标记一起搬运，swap 后 XClassDelete 将按错误的
       分配器释放对方资源，故 m_class 保持原样，仅交换成员指针完成所有权转移。 */
    XString* tmpString;
    int tmpPort;
    bool tmpValid;
    tmpString = a->m_scheme;    a->m_scheme = b->m_scheme;       b->m_scheme = tmpString;
    tmpString = a->m_userName;  a->m_userName = b->m_userName;   b->m_userName = tmpString;
    tmpString = a->m_password;  a->m_password = b->m_password;   b->m_password = tmpString;
    tmpString = a->m_host;      a->m_host = b->m_host;           b->m_host = tmpString;
    tmpString = a->m_path;      a->m_path = b->m_path;           b->m_path = tmpString;
    tmpString = a->m_query;     a->m_query = b->m_query;         b->m_query = tmpString;
    tmpString = a->m_fragment;  a->m_fragment = b->m_fragment;   b->m_fragment = tmpString;
    tmpString = a->m_userInfo;  a->m_userInfo = b->m_userInfo;   b->m_userInfo = tmpString;
    tmpString = a->m_authority; a->m_authority = b->m_authority; b->m_authority = tmpString;
    tmpPort = a->m_port;        a->m_port = b->m_port;           b->m_port = tmpPort;
    tmpValid = a->m_isValid;    a->m_isValid = b->m_isValid;     b->m_isValid = tmpValid;
}
