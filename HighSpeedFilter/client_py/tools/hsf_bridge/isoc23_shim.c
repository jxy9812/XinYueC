/* isoc23 兼容垫片（修正版）
 *
 * [为什么不能 __asm__("strtol")] glibc>=2.38 的 stdlib.h 在 _GNU_SOURCE
 * 下把 strtol 定义重定向到 __isoc23_strtol（__REDIRECT）。于是在同一
 * 编译单元里写 `extern long __shim(...) __asm__("strtol")` 得到的符号名
 * 仍是 __isoc23_strtol ⇒ 调自己 ⇒ 无限递归 ⇒ 爆栈 SEGV（2026-12-04
 * 板端实锅：hsb_power_tick 一调就崩，gdb 栈里 __isoc23_strtol 自递归）。
 *
 * [改法] 用 dlsym(RTLD_NEXT) 在运行期取真正的 glibc 标量解析函数。
 * 注意 RTLD_NEXT 在共享库内按「本库之后」的顺序查找；本文件被链进
 * hsb_bridge.so 时，之后就是 libc ⇒ 拿到的是真 strtol。首次调用时
 * 懒加载并缓存函数指针。
 */
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

typedef long          (*fn_strtol_t)  (const char*, char**, int);
typedef unsigned long (*fn_strtoul_t) (const char*, char**, int);
typedef long long     (*fn_strtoll_t) (const char*, char**, int);
typedef unsigned long long (*fn_strtoull_t)(const char*, char**, int);
typedef int (*fn_vsscanf_t)(const char*, const char*, va_list);
typedef int (*fn_vfscanf_t)(FILE*, const char*, va_list);

static fn_strtol_t   p_strtol;
static fn_strtoul_t  p_strtoul;
static fn_strtoll_t  p_strtoll;
static fn_strtoull_t p_strtoull;
static fn_vsscanf_t  p_vsscanf;
static fn_vfscanf_t  p_vfscanf;

#define RESOLVE(var, name) \
    do { if (!(var)) (var) = (__typeof__(var))dlsym(RTLD_NEXT, (name)); } while (0)

long __isoc23_strtol(const char* n, char** e, int b)
{
    RESOLVE(p_strtol, "strtol");
    return p_strtol ? p_strtol(n, e, b) : 0L;
}
unsigned long __isoc23_strtoul(const char* n, char** e, int b)
{
    RESOLVE(p_strtoul, "strtoul");
    return p_strtoul ? p_strtoul(n, e, b) : 0UL;
}
long long __isoc23_strtoll(const char* n, char** e, int b)
{
    RESOLVE(p_strtoll, "strtoll");
    return p_strtoll ? p_strtoll(n, e, b) : 0LL;
}
unsigned long long __isoc23_strtoull(const char* n, char** e, int b)
{
    RESOLVE(p_strtoull, "strtoull");
    return p_strtoull ? p_strtoull(n, e, b) : 0ULL;
}
int __isoc23_vsscanf(const char* s, const char* f, va_list ap)
{
    RESOLVE(p_vsscanf, "vsscanf");
    return p_vsscanf ? p_vsscanf(s, f, ap) : -1;
}
int __isoc23_sscanf(const char* s, const char* f, ...)
{
    va_list ap; int rc;
    va_start(ap, f); rc = __isoc23_vsscanf(s, f, ap); va_end(ap);
    return rc;
}
int __isoc23_vfscanf(FILE* st, const char* f, va_list ap)
{
    RESOLVE(p_vfscanf, "vfscanf");
    return p_vfscanf ? p_vfscanf(st, f, ap) : -1;
}
int __isoc23_fscanf(FILE* st, const char* f, ...)
{
    va_list ap; int rc;
    va_start(ap, f); rc = __isoc23_vfscanf(st, f, ap); va_end(ap);
    return rc;
}
int __isoc23_vscanf(const char* f, va_list ap)
{
    return __isoc23_vfscanf(stdin, f, ap);
}
int __isoc23_scanf(const char* f, ...)
{
    va_list ap; int rc;
    va_start(ap, f); rc = __isoc23_vscanf(f, ap); va_end(ap);
    return rc;
}
