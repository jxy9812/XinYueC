#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""分配器配对审计（**只读**，不改任何文件）。

背景（2026-12-13 用户口径）：框架规定业务/平台代码**禁止直接使用 libc
malloc/calloc/realloc/free**——统一走 XMalloc_System / XCalloc_System /
XRealloc_System / XFree_System；对齐分配走 XAlignedMalloc_System +
XAlignedFree_System。历史债里出现过两类真实崩溃：

  · `malloc` 分配 + `XFree_System` 释放：框架系统堆指针带 16B 头，
    `free` 直接打用户指针 ⇒ `free(): invalid pointer`（XRingChunkTest 实锅）；
  · `XAlignedMalloc_System` / `posix_memalign` 分配 + `XFree_System` 释放：
    对齐块前 8B 是原始分配指针（XMemory.h:218 契约要求 XAlignedFree_System），
    按普通系统块头解析 ⇒ free 错地址（FatFS diskio 两平台实锅）。

本脚本做七类检查：
  ① 业务/测试代码里的**裸 libc 分配器全族**（malloc/calloc/realloc/
     reallocarray/strdup/strndup/posix_memalign/aligned_alloc/memalign/
     valloc/pvalloc/alloca/cfree/malloc_usable_size）；
  ② **裸 libc free**（即使本文件无 malloc 也要报，避免指针来自外部/框架）；
  ③ libc 分配器控制/诊断 API（malloc_trim/mallopt/malloc_stats/mallinfo/
     mallinfo2/mcheck/mtrace/muntrace）直接调用；
  ④ **跨族释放**（对齐分配→普通 free、libc 分配→框架 free、框架分配→libc free）；
  ⑤ 池释放族（XFree_Hybrid/MultiPool/VariablePool）出现但同文件无同族分配；
  ⑥ 外部 API 契约例外（backtrace_symbols/realpath(NULL)）若被框架释放则报错；
  ⑦ 标准库内存复制/填充/比较直连（memcpy/memmove/memset/memcmp → XMem*）。

用法：python3 -I Tools/analysis/allocator_pair_audit.py [--verbose]
退出码 0=无违规；1=有违规（逐条打印 file:line）。
"""
import io
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SCAN_DIRS = ["Src", "Drive", "platforms", "HighSpeedFilter", "Test"]
ROOT_C_GLOBS = ["main.c", "ftp_e2e_test.c", "xgui_regression_test.c",
                "xupgrade_e2e_test.c", "xgui_gpu_parity_test.c"]
# 目录级豁免（第三方/独立诊断工具/本审计脚本目录）
EXEMPT_DIRS = [
    "Library/", "Drive/FreeRTOS/", "Tools/", "verify/", "out/", "build/",
    "build_android_arm64/", "bin/", "bin-asan-night/",
]
# 文件级豁免：框架分配器实现本身 / libc→框架平台 shim
# 注：XWidget 的 backtrace_symbols 已改用 backtrace_symbols_fd（不再分配、
# 不再 libc free），故不再需要豁免；新增裸 free 检查防止例外回潮。
EXEMPT_FILES = {
    "Src/XCore/XMemory/XMemory.c": "框架系统堆适配层本身（唯一合法 libc 分配点）",
    "platforms/esp8266/nonos/platform/stubs.c": "把 libc malloc/free 映射到框架的 shim",
}

BARE_ALLOC_RE = re.compile(
    r"(?<!->)\b(malloc|calloc|realloc|reallocarray|strdup|strndup|"
    r"posix_memalign|aligned_alloc|memalign|valloc|pvalloc|alloca|"
    r"cfree|malloc_usable_size)\s*\(")
BARE_FREE_RE = re.compile(r"(?<!->)\bfree\s*\(")
# 分配器控制/诊断 API（不分配但直接操控 libc 堆，同样必须收口到 XMemory）
BARE_ALLOC_CTL_RE = re.compile(
    r"(?<!->)\b(malloc_trim|mallopt|malloc_stats|mallinfo|mallinfo2|"
    r"mcheck|mtrace|muntrace)\s*\(")
# 标准库内存复制/填充/比较函数：第一方代码统一走 XMemcpy/XMemmove/
# XMemset/XMemcmp（实现集中在 XMemory.c，第三方/独立工具目录豁免）。
BARE_MEMFUNC_RE = re.compile(r"(?<![\w])(memcpy|memmove|memset|memcmp)\s*\(")
FRAMEWORK_ALLOC_RE = re.compile(
    r"\b(XMalloc_System|XCalloc_System|XRealloc_System|XAlignedMalloc_System)\s*\(")
XFREE_RE = re.compile(r"\bXFree_System\s*\(")
XALIGNED_ALLOC_RE = re.compile(r"\bXAlignedMalloc_System\s*\(")
XALIGNED_FREE_RE = re.compile(r"\bXAlignedFree_System\s*\(")
EXTERNAL_ALLOC_RE = re.compile(
    r"\bbacktrace_symbols\s*\(|\brealpath\s*\([^;]*\bNULL\b|\bposix_memalign\s*\(")

# 同族池分配/释放配对：释放族出现但文件内没有任何同族分配名（允许把
# XMalloc_MultiPool 作为函数指针实参传给容器创建器，故按裸名字匹配）。
POOL_PAIRS = [
    ("XFree_Hybrid", ["XMalloc_Hybrid", "XCalloc_Hybrid", "XRealloc_Hybrid"]),
    ("XFree_MultiPool", ["XMalloc_MultiPool", "XCalloc_MultiPool", "XRealloc_MultiPool"]),
    ("XFree_VariablePool", ["XMalloc_VariablePool", "XCalloc_VariablePool",
                            "XRealloc_VariablePool"]),
]

COMMENT_RE = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)
STRING_RE = re.compile(r'"(\\.|[^"\\])*"', re.S)


def strip_comments(text):
    """去掉块注释与行注释，保留行号（换行保留）。"""
    def repl(m):
        return re.sub(r"[^\n]", " ", m.group(0))
    return COMMENT_RE.sub(repl, text)


def strip_strings(text):
    """去掉字符串/字符字面量内容（避免 printf 文案里的 malloc( 被当成调用）。"""
    def repl(m):
        return '"' + re.sub(r"[^\n]", " ", m.group(0)[1:-1]) + '"'
    return STRING_RE.sub(repl, text)


def rel(path):
    return os.path.relpath(path, ROOT).replace("\\", "/")


def is_exempt(path):
    r = rel(path)
    if r in EXEMPT_FILES:
        return True
    return any(r.startswith(d) or ("/" + d) in r for d in EXEMPT_DIRS)


def iter_c_files():
    for d in SCAN_DIRS:
        base = os.path.join(ROOT, d)
        for dp, _, fs in os.walk(base):
            for f in fs:
                if f.endswith((".c", ".h")):
                    yield os.path.join(dp, f)
    for f in ROOT_C_GLOBS:
        p = os.path.join(ROOT, f)
        if os.path.exists(p):
            yield p


def main():
    verbose = "--verbose" in sys.argv
    violations = []
    inventory = []
    scanned = 0
    for path in iter_c_files():
        if not os.path.exists(path):
            continue
        r = rel(path)
        if any(x in ("/" + r) for x in ("/out/", "/build/", "/bin/")):
            continue
        try:
            raw = io.open(path, encoding="utf-8", errors="replace").read()
        except OSError:
            continue
        code = strip_comments(raw)
        code = strip_strings(code)
        scanned += 1
        bare_alloc = [(m.start(), m.group(1)) for m in BARE_ALLOC_RE.finditer(code)]
        if bare_alloc and not is_exempt(path):
            for pos, name in bare_alloc:
                line = code[:pos].count("\n") + 1
                violations.append((r, line, "裸 libc 分配器 %s（应用 X*_System）" % name))
        elif bare_alloc and verbose:
            for pos, name in bare_alloc:
                line = code[:pos].count("\n") + 1
                inventory.append((r, line, name, EXEMPT_FILES.get(r, "豁免目录")))
        # 裸 libc free（即使本文件没有 malloc 也必须报：指针可能来自外部
        # API 或框架分配，XFree_System/XAlignedFree_System 才能配对）。
        if BARE_FREE_RE.search(code) and not is_exempt(path):
            for m in BARE_FREE_RE.finditer(code):
                line = code[:m.start()].count("\n") + 1
                violations.append((r, line, "裸 libc free（应用 XFree_System/"
                                  "XAlignedFree_System；外部契约须集中到豁免适配层）"))
        # libc 分配器控制/诊断 API（malloc_trim/mallopt/mallinfo 等）只能
        # 留在 XMemory.c 适配层；业务/测试代码经 XMemory_system* 封装。
        if BARE_ALLOC_CTL_RE.search(code) and not is_exempt(path):
            for m in BARE_ALLOC_CTL_RE.finditer(code):
                line = code[:m.start()].count("\n") + 1
                violations.append((r, line, "直接调用 libc 分配器控制 API "
                                  "%s（应经 XMemory_system* 封装）" % m.group(1)))
        # 标准库内存复制/填充/比较直连（第一方代码必须走 XMem* 封装）。
        if BARE_MEMFUNC_RE.search(code) and not is_exempt(path):
            for m in BARE_MEMFUNC_RE.finditer(code):
                line = code[:m.start()].count("\n") + 1
                violations.append((r, line, "裸 libc 内存函数 %s（应用 XMemcpy/"
                                  "XMemmove/XMemset/XMemcmp）" % m.group(1)))

        # 跨族释放：对齐分配 + 普通 XFree_System（同文件内无 XAlignedFree_System）
        if XALIGNED_ALLOC_RE.search(code) and XFREE_RE.search(code) \
                and not XALIGNED_FREE_RE.search(code) and not is_exempt(path):
            for m in XFREE_RE.finditer(code):
                line = code[:m.start()].count("\n") + 1
                violations.append((r, line, "XAlignedMalloc_System 的块用 XFree_System 释放"
                                  "（应 XAlignedFree_System）"))
        # posix_memalign 是 libc 对齐分配：不得与框架释放混用
        if re.search(r"\bposix_memalign\s*\(", code) and XFREE_RE.search(code) \
                and not is_exempt(path):
            for m in XFREE_RE.finditer(code):
                line = code[:m.start()].count("\n") + 1
                violations.append((r, line, "posix_memalign 的块用 XFree_System 释放"
                                  "（应改 XAlignedMalloc_System/XAlignedFree_System）"))
        # libc 分配 + 框架释放
        if bare_alloc and XFREE_RE.search(code) and not is_exempt(path):
            pass  # 已在裸分配器检查中报过，避免重复
        # 框架分配 + libc free（含 XAlignedMalloc_System + free）
        if FRAMEWORK_ALLOC_RE.search(code) and BARE_FREE_RE.search(code) \
                and not is_exempt(path):
            for m in BARE_FREE_RE.finditer(code):
                line = code[:m.start()].count("\n") + 1
                violations.append((r, line, "框架分配的块用 libc free 释放"
                                  "（应 XFree_System/XAlignedFree_System）"))
        # 外部 API 拥有内存 + 框架释放
        if EXTERNAL_ALLOC_RE.search(code) and XFREE_RE.search(code) and not is_exempt(path):
            for m in XFREE_RE.finditer(code):
                line = code[:m.start()].count("\n") + 1
                violations.append((r, line, "外部 API（backtrace_symbols/realpath/posix_memalign）"
                                  " 的内存用框架释放（应 libc free 或改用框架对齐分配）"))
        # 池释放族出现但同文件无同族分配 ⇒ 可能是系统堆/别的池的块被错池释放
        if not is_exempt(path):
            for free_name, alloc_names in POOL_PAIRS:
                if re.search(r"\b" + free_name + r"\s*\(", code) and \
                        not any(re.search(r"\b" + a + r"\b", code) for a in alloc_names):
                    for m in re.finditer(r"\b" + free_name + r"\s*\(", code):
                        line = code[:m.start()].count("\n") + 1
                        violations.append((r, line, "%s 无同文件同族分配（疑似跨族释放）"
                                          % free_name))

    print("扫描 C/H 文件：%d（豁免：%d 文件 + 第三方/独立工具目录）"
          % (scanned, len(EXEMPT_FILES)))
    if inventory:
        print("\n豁免清单内仍见裸 libc 分配器（按契约保留）：")
        for r, line, name, why in inventory:
            print("  %s:%d  %s（%s）" % (r, line, name, why))
    if violations:
        print("\n违规 %d 条：" % len(violations))
        for r, line, why in violations:
            print("  %s:%d  %s" % (r, line, why))
        return 1
    print("分配器配对审计：全绿（无裸 libc 分配、无跨族释放）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
