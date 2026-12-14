#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""qt68_matrix_audit --check=ref ②b「重载行按行内符号解析」自检。

背景（2026-12-06 建）：矩阵 L4320（QTextCursor find 行）备注引
`XTextDocument.h:2814`，事实正确（= XTextDocument_findRegexFromCursor 的
声明行）；引擎早先只按行首符号 XTextDocument_find 解析（真 2705）=> 误报
1 组漂移。

判据（与 qt68_matrix_audit.ref_symbol 的 ②b 同源）：
  1. 行首符号口径（修前，clause_inline=False）解析到行首 XTextDocument_find，
     声明行不盖中锚行且 ±3 行窗口无该符号 => 判「漂移」（修前那 1 组误报）；
  2. ②b 行内同一子句口径（修后，clause_inline=True）解析到**长签名重载**符号，
     声明行/定义块盖中锚行 => 判「未漂移」；
  3. 验证闸：子句里的符号若声明行/定义块**不**盖中锚行，不被采纳（照旧退
     行首符号判据）=> 修法不吞真漂移。

2026-12-09 B11 补强（任务书④：至少 3 个真实重载案例，防误报回潮）
--------------------------------------------------------------------
* 案例从 1 个扩到 **4 个，覆盖 3 个真实重载行**：
    - L4175 `XPlainTextEdit`：`bool find(const QString&, FindFlags)` /
      `bool find(const QRegularExpression&, FindFlags)`（文本/正则两重载）
      -> `XPlainTextEdit_find` / `XPlainTextEdit_findRegex`；
    - L4320 `XTextDocument`：`QTextCursor find(...)` 四入口（文本/正则 ×
      from:int/from:cursor）-> find / findCursorRegex / findRegex /
      findFromCursor / findRegexFromCursor；
    - L4059 `XTextEdit`：与 L4175 同形的文本/正则 find 两重载
      -> `XTextEdit_find` / `XTextEdit_findRegex`。
  其中 L4175 与 L4320（长签名 findRegexFromCursor）是**②b 必走**的案例：
  48 字符紧邻窗装不下行内符号，只有同子句验证式解析才能判对（修前口径
  会判成行首 find 的漂移）；L4320 的 `h:2860`（findFromCursor）与 L4059
  则证明**重载行不塌缩到行首符号**：同一行多个重载锚各归各的符号。
* 行号防锈：2026-12-06 版把 2814/2705 写死，XTextDocument.h 在后续批次
  前移后自检红而无用 => 现在**锚行一律从源码动态解析**
  （decl_lines_ext / def_ranges），矩阵锚字面量只用于**定位格内位置**、
  不依赖其数字（矩阵锚的时效由 `--check=ref` 与 refsync 负责）。
只读：不改任何文件。用法：python3 -I Tools/analysis/qt68_audit_ref_selftest.py
"""
import importlib.util
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "qt68_matrix_audit", os.path.join(HERE, "qt68_matrix_audit.py"))
A = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(A)

REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
MATRIX = os.path.join(REPO, "docs", "XQt68_API对齐矩阵_20261111.md")

# (矩阵行, 节, 格, 锚字面量（只用于定位格内位置）, 行内重载符号, 行首符号,
#  预期类别)
#   "fallback" = 修前口径会塌缩到行首符号并误判漂移（②b 必走案例）
#   "specific" = 紧邻窗已能认出重载符号，断言「不塌缩到行首」仍成立
CASES = [
    (4175, "XPlainTextEdit", "备注", "XPlainTextEdit.c:1908-1918",
     "XPlainTextEdit_findRegex", "XPlainTextEdit_find", "fallback"),
    (4320, "XTextDocument", "备注", "XTextDocument.h:2883",
     "XTextDocument_findRegexFromCursor", "XTextDocument_find", "fallback"),
    (4320, "XTextDocument", "备注", "h:2860",
     "XTextDocument_findFromCursor", "XTextDocument_find", "specific"),
    (4059, "XTextEdit", "备注", "XTextEdit.c:4642-4652",
     "XTextEdit_findRegex", "XTextEdit_find", "specific"),
]

_fail = []
_cache = {}


def check(name, cond):
    print("%s %s" % ("通过" if cond else "失败", name))
    if not cond:
        _fail.append(name)


def load(path):
    if path not in _cache:
        _cache[path] = open(path, encoding="utf-8",
                           errors="replace").read().split("\n")
    return _cache[path]


def would_drift(sym, body, aline):
    """复刻 scan 对单点锚的关键判链：±3/±4 行窗口含符号 -> 放行；
    否则锚行=该符号声明行 -> 放行；都不是 -> 漂移（重钉到最近声明行）。"""
    window = "\n".join(body[max(0, aline - 4):min(len(body), aline + 3)])
    if A.sym_in_text(window, sym):
        return False, None
    found = A.decl_lines_ext(body, sym, True)
    if not found:
        return False, None
    new_a = min(found, key=lambda x: abs(x - aline))
    return (new_a != aline), new_a


def real_line(path, body, fname, sym):
    """符号在目标文件里的**真实**声明行（.h）或定义块首行（.c）。"""
    if fname.endswith(".c"):
        dr = A.def_ranges(path, body).get(sym)
        if dr:
            return dr[0][0]
    ds = A.decl_lines_ext(body, sym, True)
    return ds[0] if ds else None


def overload_count(api):
    """Qt API 格里反引号包裹的签名个数（>=2 = 真实重载行）。"""
    return len(re.findall(r"`[^`]*\([^`]*\)[^`]*`", api))


def main():
    rows = {r[0]: r for r in A.read_rows_sectioned(MATRIX)}
    idx = A.build_file_index()
    n_fallback = 0

    for (rowno, section, cellname, anchor, inline, head, kind) in CASES:
        tag = "L%d %s" % (rowno, inline)
        row = rows.get(rowno)
        check("%s：矩阵行存在" % tag, row is not None)
        if not row:
            continue
        _row_no, _section, api, xmap, note = row
        cell = note if cellname == "备注" else xmap
        check("%s：真实重载行（API 格含 >=2 个重载签名）" % tag,
              overload_count(api) >= 2)
        check("%s：重载行首符号 = %s" % (tag, head),
              A.x_symbols(xmap)[:1] == [head])

        pos = cell.find(anchor)
        check("%s：备注格含锚字面量 %s" % (tag, anchor), pos >= 0)
        if pos < 0:
            continue
        end = pos + len(anchor)

        fname = anchor.split(":", 1)[0]
        if not fname.startswith("X"):
            fname = section + ".h"        # 节内裸 h:/c: 锚
        path = idx.get(fname)
        check("%s：锚文件可解析（%s）" % (tag, fname), path is not None)
        if not path:
            continue
        body = load(path)
        allow_type = fname.endswith(".h")

        aline = real_line(path, body, fname, inline)
        check("%s：行内符号 %s 在 %s 有声明/定义" % (tag, inline, fname),
              aline is not None)
        if aline is None:
            continue
        hline = real_line(path, body, fname, head)
        check("%s：行首符号 %s 在同文件有声明/定义" % (tag, head),
              hline is not None)
        if hline is None:
            continue

        kw = dict(end=end, xmap_raw=xmap, pair_list=False, aline=aline)
        sym_old, _ = A.ref_symbol(cell, pos, A.x_symbols(xmap), body,
                                  allow_type, section, fname,
                                  clause_inline=False, **kw)
        sym_new, uniq = A.ref_symbol(cell, pos, A.x_symbols(xmap), body,
                                     allow_type, section, fname,
                                     clause_inline=True, **kw)
        drift_new, new_at = would_drift(sym_new, body, aline) \
            if sym_new else (True, None)
        check("%s：②b 行内符号口径解析到具体重载 %s（实得 %s）"
              % (tag, inline, sym_new), sym_new == inline and uniq)
        check("%s：解析结果不塌缩到行首符号 %s" % (tag, head), sym_new != head)
        check("%s：②b 判未漂移（声明行/定义块盖中真实锚行 %d）"
              % (tag, aline), not drift_new)

        if kind == "fallback":
            n_fallback += 1
            drift_old, old_at = would_drift(sym_old, body, aline) \
                if sym_old else (False, None)
            check("%s：修前口径塌缩到行首 %s（实得 %s）"
                  % (tag, head, sym_old), sym_old == head)
            check("%s：修前口径判漂移 %d -> %s（即被②b修掉的误报类）"
                  % (tag, aline, old_at), drift_old)
            # 验证闸：把锚行换成行首符号自己的声明行，行内符号不盖中
            # => ②b 必须拒绝（照旧退行首符号），不吞真漂移。
            guard, _ = A.ref_symbol(cell, pos, A.x_symbols(xmap), body,
                                    allow_type, section, fname,
                                    clause_inline=True,
                                    end=end, xmap_raw=xmap, pair_list=False,
                                    aline=hline)
            check("%s：验证闸拒绝不盖中锚行(%d)的 %s（实得 %s）"
                  % (tag, hline, inline, guard), guard != inline)
        else:
            check("%s：紧邻窗口径同样解析到具体重载（实得 %s）"
                  % (tag, sym_old), sym_old == inline)

    check("②b 必走案例数 >= 2（长签名防误报覆盖）", n_fallback >= 2)

    print()
    if _fail:
        print("自检失败：%d 项" % len(_fail))
        return 1
    print("自检全绿：%d 个重载案例（含 %d 个 ②b 必走长签名案例）"
          "按行内符号解析判对、行首符号口径判错，且验证闸不放行"
          "不盖中的候选。" % (len(CASES), n_fallback))
    return 0


if __name__ == "__main__":
    sys.exit(main())
