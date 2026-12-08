#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Qt68 矩阵取证链行号**回刷**工具（默认只读，`--apply` 才写盘）。

背景
----
`Tools/analysis/qt68_matrix_audit.py --check=ref` 报「矩阵依据列引用的框架侧
`X*.c/.h:行号` 是否仍指向所述符号」的漂移。战役多批改码后该数持续增长
（2026-11-21 收口前 1529 组），手工刷不现实（B28 曾刷掉 1192 处，仍留下大片）。
本工具把「审计器发现的漂移」**按同一判据**回刷进矩阵。

用法
----
    python3 -I Tools/analysis/qt68_matrix_refsync.py            # 干跑：报告将改什么
    python3 -I Tools/analysis/qt68_matrix_refsync.py --apply    # 写盘
    python3 -I Tools/analysis/qt68_matrix_refsync.py --apply --verify   # 写盘后复验
    python3 -I Tools/analysis/qt68_matrix_refsync.py --section=XFileDialog --apply
        # 只回刷 `## XFileDialog` 一节（2026-11-29 新增；其余节不动）

判据（2026-11-29 安全化后）
--------------------------
1. 只处理**附录明细行**（§附录·object 之后的表格行）的「X 对应」与「依据」两列；
2. 只改**框架侧**引用（`X*.c` / `X*.h`），Qt 侧 `q*.h:行号` 一律不动
   （Qt 源码不在本仓库变动）；
3. 每个锚先判**具体符号**（与审计器 `ref_symbol` 同源）：紧邻标识符 →
   本格已在引用文件声明者 → 该行 X 列非类型符号 → X 列全部符号。
   **类型名不当符号**（`XVector`/`XImage`/`XWizard` 只是行内类型，
   2026-11-29 实测它们把真漂移吞成「未漂移」）；
4. 放行判据是「±3 行窗口内出现**该具体符号**」——不是「任一 X 符号」；
   注释行分支同判据（节内 `h:` 落注释区时该符号必须就在这块注释里）；
5. 目标行号取「该文件内离原行最近的**声明行**」（`decl_lines_ext`：函数原型、
   `typedef enum/struct/union`、`typedef … sym;` / 函数指针 typedef、
   `#define sym`；**注释行与别的宏体不算声明**）。

**三道 fail-closed 闸（2026-11-29 新增；不满足就不写盘、记入「跳过」）**
------------------------------------------------------------------
* **撤销语境整段跳过**：锚点落在 `〔…旧引/旧记/旧注/旧写/旧「…〕` 或
  `旧「…」` 引号内 ⇒ 那是复核台账里的历史锚，不是活锚（2026-11-29
  当前工作树实测：本工具干跑按自身扫描行口径报 R-撤销语境 236 处
  `python3 -I Tools/analysis/qt68_matrix_refsync.py`，无 --apply；审计器
  A 对 A.read_rows_sectioned + A._iter_refs 全量锚逐锚判定为 244 处 =
  完整 22 + 裸 84 + 节内 138；二者均由 `python3 -I Tools/analysis/recount.py`
  一条命令复算（revoked_total 与 R-撤销语境两栏）。旧读数 237 系快照，
  不再复现）。
  按现符号重钉会**篡改历史记录**（`:3151` `h:270`→`h:82`、`:3039`
  `.c:590`→`.c:536` 都是这一类）；
* **裸 `.c:NNN` / `.h:NNN` 一律不回刷**：矩阵惯例是「函数体内某行 / 注释块首 /
  调用点」的代码位置（`label_buddyDestroyedSlot .c:4216`、`调用点 .c:1612`），
  按「该行符号最近出现」重钉会改到**别的符号**（实测 `.c:4216` 被改成
  `XLabel_movie` 的定义 :4029）。只做符号校验：能唯一解析且落在该符号块内
  ⇒ 放行；否则跳过并报告；
* **行内引用一致**：同一行、同一符号、同一文件出现**不同**行号 ⇒ 整组拒绝
  改写（一个符号名配多个锚是重载简写/定义+发射点，工具无法判定谁对谁错；
  实测 `:1878` 的 `XObject.c:1307`（`XObject_destroyed_signal` 定义）与
  `XObject.c:82`（析构期发射点）同符号两锚 ⇒ 整组留人工）。
  **`:6782` 不属这一类**（2026-11-29 归因订正）：该行 `h:710` 落在
  `〔2026-11-22 复核：旧写「…」…〕` 撤销语境里，**先**被 `R-撤销语境` 跳过、
  根本不参与行内冲突闸；早先把它记成「行内冲突只改 X 列」是误判。
* **范围锚（`:NNN-MMM`）不自动改**：审计器已按**起始符号**报告漂移，范围首行
  可能是代码段，按符号重钉会指错 ⇒ 交人工核对（裸 `.c:487-503` 这类
  **裸范围**同样按本类跳过，不能当单点实现锚去做符号块校验——否则同行的
  单点锚 `.c:484` 会被误判成行内冲突）。

跳过项按类别计数打印（`R-撤销语境` / `M-裸引用…` / `X-行内引用冲突` /
`C-范围引用需人工` / `D-无候选`），**不静默**。

三种引用形态（与审计器 `_iter_refs` 同源）
------------------------------------------
* **完整文件名** `XFileDialog.c:5895`；
* **裸 `.c:NNN` / `.h:NNN`**（文件取同格最近完整名；**只校验不回刷**）；
* **节内裸 `h:NNN` / `c:NNN`**（无点；文件按当前 `## X<类>` 节推断为
  `X<类>.h` / `X<类>.c`，2026-11-29 补）。节内 `h:` 是**声明行**语义 ⇒
  按「该符号的声明行」重钉；节内 `c:` 若已在该符号自己的函数体内则不动，
  落在别的函数里才按定义行重钉。早先只认前两种 ⇒ XFileDialog 一节 **71 处**
  `h:NNN`（X 列 68 + 依据列 3；**64 个单点锚均在声明行**）完全不被本工具
  看见（审计器同样 0 组，假绿）。

安全约束
--------
* 只在**该行自己的单元格里**做替换，不跨行、不跨列（按格内绝对偏移替换）；
* 写盘前先在内存里改完并统计；`--apply` 才落盘；
* 替换模式是 `文件名:旧行号` → `文件名:新行号`（节内引用保留 `h:`/`c:` 形态）；
* **回刷目标自证**：每条 edit 的新行必须命中该符号的 `decl_lines_ext`（它是
  真实声明行，不是「最近的某次出现」）；
* 落盘后建议跑 `qt68_matrix_verify.py`（五源复验）与 `audit --check=ref`（复验）。

已知局限（勿当判官）
--------------------
* 回刷保证「目标行是该符号的声明行」，**不保证语义指向完全一致**（如「先发
  destroyed（XObject.c:82）」这类**句中精确引用**会被重锚到声明行，读者仍需
  在函数内定位）。
* 本工具**只刷行号，不改分类、不改依据文字**。
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import qt68_matrix_audit as A  # 复用审计器的行解析/文件索引/节内推断

MATRIX_DEFAULT = "docs/XQt68_API对齐矩阵_20261111.md"
_CELL_SKIP = ("一致", "映射", "未实现", "偏差", "范围外", "X独有")


def _cells_with_pos(line):
    """`|` 分隔的表格行 → [(单元格原文, 起偏移, 止偏移)]；`\\|` 不切。

    回刷要**按格内绝对偏移**替换（同一行里 `h:542` 可能出现两次：
    setLabelText 与 setSupportedSchemes）⇒ 必须先知道每格在行内的位置。
    """
    out = []
    n = len(line)
    i = 0
    while i < n and line[i] == " ":
        i += 1
    if i >= n or line[i] != "|":
        return out
    seg = i + 1
    i = seg
    while i < n:
        ch = line[i]
        if ch == "\\" and i + 1 < n:
            i += 2
            continue
        if ch == "|":
            out.append((line[seg:i], seg, i))
            seg = i + 1
        i += 1
    return out


def _ref_text(fname, new_a, bare, inferred):
    """按原引用形态拼新串（节内 `h:` 保持不长成 `XFileDialog.h:`）。"""
    ext = fname.rsplit(".", 1)[1]
    if inferred:
        return "%s:%d" % (ext, new_a)
    if bare:
        return ".%s:%d" % (ext, new_a)
    return "%s:%d" % (fname, new_a)


def _blocks(body, path, sym):
    """符号在文件里的「块区间」：函数体，或类型声明块/单行声明。"""
    dr = A.def_ranges(path, body).get(sym)
    if dr:
        return list(dr)
    return [(d, A._brace_block_end(body, d))
            for d in A.decl_lines_ext(body, sym, True)]


def _classify(cell, start, end, fname, a, bare, inferred, body, path,
              syms, section, xmap_raw, pair_list=True):
    """单锚分类 → (status, sym, new_a, 类别)。

    status：`ok`（未漂移/语义位置，不动）、`edit`（可安全回刷）、
    `skip`（fail-closed，交人工）。
    """
    allow_type = fname.endswith(".h")
    if re.match(r"\s*-\s*\d+", cell[end:end + 16]):
        # 范围锚语义是代码段/声明块，起点未必是符号声明行 ⇒ 不自动改；
        # audit 已按**起始符号**报告漂移，交人工核对后改。
        # 2026-11-29：先于裸引用分支判——裸 `.c:487-503` 这类**范围**也不是
        # 单点实现锚，按符号块判会把同行的单点锚（`.c:484`）误判成行内冲突。
        return "skip", None, None, "C-范围引用需人工"
    if bare:
        # **裸 `.c:`/`.h:` 一律不回刷**：矩阵惯例是「函数体内某行 / 注释块首 /
        # 调用点」的代码位置（`label_buddyDestroyedSlot .c:4216` 是注释块首、
        # `调用点 .c:1612` 是调用行）——按「该行符号最近出现」重钉会改到**别的
        # 符号**（2026-11-29 实测 .c:4216 被改成 XLabel_movie 定义 :4029）。
        # 只做符号校验：能唯一解析且落在该符号块内 ⇒ 放行；否则 fail-closed。
        sym, uniq = A.ref_symbol(cell, start, syms, body, allow_type, section,
                                 fname, end=end, xmap_raw=xmap_raw,
                                 pair_list=pair_list)
        if not sym or not uniq:
            return "skip", sym, None, "M-裸引用无法唯一解析"
        if any(s <= a <= e for s, e in _blocks(body, path, sym)):
            return "ok", sym, None, "裸引用在符号块内"
        return "skip", sym, None, "M-裸引用不在符号块（需人工）"
    sym, uniq = A.ref_symbol(cell, start, syms, body, allow_type, section,
                             fname, end=end, xmap_raw=xmap_raw,
                             pair_list=pair_list)
    if not sym:
        return "skip", None, None, "M-无法解析符号"
    if not uniq:
        return "skip", sym, None, "M-符号解析不唯一"
    window = "\n".join(body[max(0, a - 4):min(len(body), a + 3)])
    if A.sym_in_text(window, sym):
        return "ok", sym, None, "窗口含符号"
    if body[a - 1].lstrip().startswith(("/*", "*", "//")) and not inferred:
        return "ok", sym, None, "注释行（非节内）"
    if inferred and fname.endswith(".c"):
        # 节内 `.c:` 紧跟符号名 ⇒ 语义是「该符号的实现行」：必须落在该符号
        # 自己的函数区间内；落在别的函数里才按定义行重钉。
        dr = A.def_ranges(path, body).get(sym)
        if dr and not any(s <= a <= e for s, e in dr):
            return ("edit", sym,
                    min((s for s, _e in dr), key=lambda x: abs(x - a)),
                    "B-节内定义")
    if any(s <= a <= e for s, e in A._func_ranges(path, body)):
        return "ok", sym, None, "函数体内代码位置"
    found = A.decl_lines_ext(body, sym, allow_type)
    if not found:
        return "skip", sym, None, "D-无候选"
    new_a = min(found, key=lambda x: abs(x - a))
    if new_a == a:
        return "ok", sym, None, "已在声明行"
    return ("edit", sym, new_a,
            "A-节内声明" if inferred else "A-唯一符号")


def plan(matrix, only_section=None):
    """→ (lines, [(行号, 旧串, 新串, 符号, API, 类别, 行内偏移)], 跳过项)"""
    lines = open(matrix, encoding="utf-8").read().split("\n")
    fileidx = A.build_file_index()
    cache = {}
    edits = []
    skipped = []
    section = None
    try:
        a0 = next(i for i, l in enumerate(lines) if l.startswith("## 附录·object"))
    except StopIteration:
        a0 = 0

    def load(path):
        if path not in cache:
            try:
                cache[path] = open(path, encoding="utf-8",
                                   errors="replace").read().split("\n")
            except OSError:
                cache[path] = []
        return cache[path]

    for i in range(a0, len(lines)):
        l = lines[i]
        m = re.match(r"^## (X[A-Za-z0-9_]+)\b", l)
        if m and not l.startswith("## 附录"):
            section = m.group(1)
            continue
        if l.startswith("## "):
            section = None
            continue
        if not l.startswith("|"):
            continue
        if only_section and section != only_section:
            continue
        cells = _cells_with_pos(l)
        if len(cells) < 4:
            continue
        vals = [c[0].strip().strip("*") for c in cells]
        if vals[1] in _CELL_SKIP:
            continue
        api = vals[0]
        # 「附：Qt protected 钩子」表是 `| 类 | Qt API | X 对应 | 说明 |`：
        # X 对应在 **c[2]**（2026-11-29 修 C）——审计器同判据取列，refsync
        # 必须同改，否则该表 X 列引用永远不回刷、也看不见。
        xmap_ci = 1
        if (re.fullmatch(r"X[A-Za-z0-9_]+", vals[0])
                and not A.x_symbols(vals[1]) and A.x_symbols(vals[2])):
            xmap_ci = 2
        xmap, note = vals[xmap_ci], vals[3]
        syms = A.x_symbols(xmap) or A.x_symbols(note)[:1]
        if not syms:
            continue
        # ---- 第一遍：本行所有锚分类（冲突检测需要整行视野） ----
        refs = []
        for ci in ((1, 2, 3) if xmap_ci == 2 else (1, 3)):
            cell, cstart, _cend = cells[ci]
            for start, end, fname, a, bare, inferred in A._iter_refs(cell, section):
                if not fname or not fname.startswith("X"):
                    continue
                if A.ref_revoked(cell, start):
                    skipped.append((i, "%s:%d" % (fname, a), "R-撤销语境",
                                    api[:40]))
                    continue
                path = fileidx.get(fname, "")
                if not path:
                    continue
                body = load(path)
                if not body or a > len(body):
                    continue
                st, sym, new_a, note_k = _classify(
                    cell, start, end, fname, a, bare, inferred, body, path,
                    syms, section, xmap, pair_list=(ci == xmap_ci))
                if st == "skip":
                    skipped.append((i, "%s:%d" % (fname, a), note_k,
                                    api[:40]))
                    continue
                refs.append({"ci": ci, "cell": cell, "cstart": cstart,
                             "start": start, "end": end, "fname": fname,
                             "a": a, "bare": bare, "inferred": inferred,
                             "sym": sym, "status": st, "new_a": new_a,
                             "kind": note_k})
        # ---- 冲突闸：同一行、同一符号、同一文件出现**不同**行号 ⇒ 拒绝改写
        #      （矩阵一个符号名配多个锚是重载简写，工具无法判定谁对谁错；
        #      2026-11-29 实测 :6782 X 列 710 与备注旧写 710 口径冲突）。
        groups = {}
        for r in refs:
            if r["sym"]:
                groups.setdefault((r["sym"], r["fname"]), set()).add(r["a"])
        conflict = {k for k, v in groups.items() if len(v) > 1}
        for r in refs:
            key = (r["sym"], r["fname"]) if r["sym"] else None
            if key in conflict:
                skipped.append((i, "%s:%d" % (r["fname"], r["a"]),
                                "X-行内引用冲突", api[:40]))
                continue
            if r["status"] != "edit" or r["new_a"] is None:
                continue
            abs_s = r["cstart"] + r["start"]
            abs_e = r["cstart"] + r["end"]
            edits.append((i, l[abs_s:abs_e],
                          _ref_text(r["fname"], r["new_a"], r["bare"],
                                    r["inferred"]),
                          r["sym"], api[:44], r["kind"], abs_s))
    return lines, edits, skipped


def apply_edits(lines, edits):
    """就地替换（按行内绝对偏移；同格多改不串位 ⇒ 从右往左替换）。"""
    by_line = {}
    for row, old_s, new_s, sym, api, kind, pos in edits:
        by_line.setdefault(row, []).append((pos, old_s, new_s))
    n = 0
    for row, items in by_line.items():
        l = lines[row]
        for pos, old_s, new_s in sorted(items, key=lambda t: -t[0]):
            if l[pos:pos + len(old_s)] != old_s:
                continue
            l = l[:pos] + new_s + l[pos + len(old_s):]
            n += 1
        lines[row] = l
    return n


def main(argv):
    matrix = MATRIX_DEFAULT
    do_apply = "--apply" in argv
    verify = "--verify" in argv
    only_section = None
    for a in argv[1:]:
        if a.startswith("--section="):
            only_section = a.split("=", 1)[1]
            continue
        if a.startswith("--"):
            continue
        matrix = a
    lines, edits, skipped = plan(matrix, only_section)
    groups = {}
    for row, old_s, new_s, sym, api, kind, pos in edits:
        groups[(old_s, new_s)] = groups.get((old_s, new_s), 0) + 1
    kinds = {}
    for e in edits:
        kinds[e[5]] = kinds.get(e[5], 0) + 1
    scope = ("节 %s" % only_section) if only_section else "全矩阵"
    print("计划回刷（%s）：%d 处 / %d 组（%d 行）；分类：%s"
          % (scope, len(edits), len(groups), len({e[0] for e in edits}), kinds))
    print("跳过（fail-closed，需人工判断）：%d 处" % len(skipped))
    s_kinds = {}
    for s in skipped:
        s_kinds[s[2]] = s_kinds.get(s[2], 0) + 1
    for k, c in sorted(s_kinds.items(), key=lambda kv: -kv[1]):
        print("   %-30s %d 处" % (k, c))
    for (o, n), c in sorted(groups.items(), key=lambda kv: -kv[1])[:15]:
        print("   %-34s → %-34s (%d 处)" % (o, n, c))
    if len(groups) > 15:
        print("   …… 其余 %d 组略" % (len(groups) - 15))
    if not do_apply:
        print("（干跑：加 --apply 落盘）")
        return 0
    n = apply_edits(lines, edits)
    open(matrix, "w", encoding="utf-8").write("\n".join(lines))
    print("已回刷 %d 处 → %s" % (n, matrix))
    if verify:
        rc, n_manual = A.check_refs(matrix)
        print("复验：审计器仍报 %d 组（另有 %d 处待人工；应只剩范围锚/行内冲突/"
              "裸引用等待人工项）" % (rc, n_manual))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
