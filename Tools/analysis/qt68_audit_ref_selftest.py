#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""qt68_matrix_audit --check=ref ②b 修法的最小自检（2026-12-06）。

背景：矩阵 L4320（QTextCursor find 行）备注引 `XTextDocument.h:2814`，事实
正确（= XTextDocument_findRegexFromCursor 的声明行）；引擎早先只按行首符号
XTextDocument_find 解析（真 2705）⇒ 误报 1 组漂移。

本脚本证明**同一个锚**：
  1. 行首符号口径（修前，clause_inline=False）解析到 XTextDocument_find，
     声明行 2705 ≠ 2814 且 ±3 行窗口无该符号 ⇒ 判「漂移」（即修前那 1 组误报）；
  2. ②b 行内同一子句口径（修后，clause_inline=True）解析到
     XTextDocument_findRegexFromCursor，声明行盖中 2814 ⇒ 判「未漂移」；
  3. 验证闸：子句里的符号若声明行**不**盖中锚行，不被采纳（照旧退行首符号
     判据）⇒ 修法不吞真漂移。
只读：不改任何文件。用法：python3 -I Tools/analysis/qt68_audit_ref_selftest.py
"""
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "qt68_matrix_audit", os.path.join(HERE, "qt68_matrix_audit.py"))
A = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(A)

REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
MATRIX = os.path.join(REPO, "docs", "XQt68_API对齐矩阵_20261111.md")
ANCHOR = "XTextDocument.h:2814"

_fail = []


def check(name, cond):
    print("%s %s" % ("通过" if cond else "失败", name))
    if not cond:
        _fail.append(name)


def would_drift(sym, body, aline):
    """复刻 scan 对单点 .h 锚的关键判链：±3 行窗口含符号 → 放行；
    否则锚行=该符号声明行 → 放行；都不是 → 漂移（重钉到最近声明行）。"""
    window = "\n".join(body[max(0, aline - 4):min(len(body), aline + 3)])
    if A.sym_in_text(window, sym):
        return False, None
    found = A.decl_lines_ext(body, sym, True)
    if not found:
        return False, None
    new_a = min(found, key=lambda x: abs(x - aline))
    return (new_a != aline), new_a


def main():
    rows = A.read_rows_sectioned(MATRIX)
    row = next((r for r in rows if r[0] == 4320), None)
    check("矩阵 L4320 行存在", row is not None)
    _row_no, section, api, xmap, note = row
    syms = A.x_symbols(xmap)
    check("L4320 行符号 = 行首 XTextDocument_find（多符号行的 ③ 退路只有它）",
          syms == ["XTextDocument_find"])

    idx = A.build_file_index()
    hpath = idx["XTextDocument.h"]
    body = open(hpath, encoding="utf-8", errors="replace").read().split("\n")
    # 事实基线（grep 可复核）：2814=findRegexFromCursor 声明行，2705=find 声明行
    check("XTextDocument.h:2814 是 findRegexFromCursor 的声明行",
          2814 in A.decl_lines_ext(body, "XTextDocument_findRegexFromCursor", True))
    check("XTextDocument.h:2705 是 find 的声明行",
          2705 in A.decl_lines_ext(body, "XTextDocument_find", True))

    start = note.find(ANCHOR)
    check("L4320 备注格含锚 %s" % ANCHOR, start >= 0)
    end = start + len(ANCHOR)
    kw = dict(end=end, xmap_raw=xmap, pair_list=False, aline=2814)

    # ── 修前口径：只按行首符号（③ 退路）⇒ 判错（正是那 1 组误报）──
    sym_old, _ = A.ref_symbol(note, start, syms, body, True, section,
                              "XTextDocument.h", clause_inline=False, **kw)
    check("修前口径把同一锚解析到行首符号 XTextDocument_find",
          sym_old == "XTextDocument_find")
    drift_old, new_old = would_drift(sym_old, body, 2814)
    check("修前口径判漂移 2814 -> %d（即修前唯一 1 组误报）" % new_old,
          drift_old and new_old == 2705)

    # ── 修后口径：②b 行内同一子句解析 ⇒ 判对 ──
    sym_new, _ = A.ref_symbol(note, start, syms, body, True, section,
                              "XTextDocument.h", clause_inline=True, **kw)
    check("②b 行内子句口径把同一锚解析到具体符号 findRegexFromCursor",
          sym_new == "XTextDocument_findRegexFromCursor")
    drift_new, new_new = would_drift(sym_new, body, 2814)
    check("修后口径判未漂移（±3 行窗口含符号 或 声明行盖中锚行 2814）",
          not drift_new)

    # ── 验证闸：子句符号不盖中锚行时不被采纳（不吞真漂移）──
    # 长签名符号被推到 48 字符紧邻窗之外（同 L4320 形态），但锚行写的是
    # find 的声明行 2705 —— findRegexFromCursor 的声明行(2814)盖不中 ⇒
    # ②b 必须拒绝，照旧退 ③ 行首符号 find。
    guard_cell = ("详见 `XTextDocument_findRegexFromCursor(self, pattern, "
                  "const XTDTextCursor*, flags)`（XTextDocument.h:2705）")
    gstart = guard_cell.find("XTextDocument.h:")
    sym_g, _ = A.ref_symbol(guard_cell, gstart, ["XTextDocument_find"], body,
                            True, "XTextDocument", "XTextDocument.h",
                            end=gstart + len("XTextDocument.h:2705"),
                            xmap_raw="XTextDocument_find", pair_list=False,
                            clause_inline=True, aline=2705)
    check("验证闸：子句符号声明行(2814)不盖中锚行(2705)时不被采纳（退行首符号）",
          sym_g == "XTextDocument_find")

    print()
    if _fail:
        print("自检失败：%d 项" % len(_fail))
        return 1
    print("自检全绿：同一锚 %s 对 findRegexFromCursor 判对、对 find 判错，"
          "且验证闸不放行不盖中的候选。" % ANCHOR)
    return 0


if __name__ == "__main__":
    sys.exit(main())
