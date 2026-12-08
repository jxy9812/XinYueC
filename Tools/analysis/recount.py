#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Qt68 矩阵「实测」计数复算器（只读）：一条命令复现 audit/refsync 文件头声明的全部聚合计数。

为什么有这个文件
----------------
qt68_matrix_audit.py 文件头与正文引用了一批「实测」聚合数（裸引用 926/1250、
扩展名不同/相同、节内裸 h:/c: 437、撤销语境 244、refsync R-撤销语境 236、
XFileDialog 71=68+3/64 声明锚…）。这些数过去靠仓库外三个一次性脚本（recount2/recount3/
recount4）复算，且三个脚本各自写了一份几乎相同的扫描循环（改口径
要改三处）。本脚本把三份合并为**一次统一扫描 + 函数化复用**：
  * scan()             —— 唯一的扫描循环，一次算出三个旧脚本的全部计数器；
  * refsync_revoked()  —— 直接调 refsync.plan()（纯干跑规划，绝不 --apply）取
                          其「R-撤销语境」口径；
  * git_line_counts()  —— 矩阵 HEAD/index/工作树行数；
  * report()           —— 把每个计数器映射到文件头声明的措辞后打印。

用法（一条命令复现文件头所有「实测」数）
----------------------------------------
    python3 -I Tools/analysis/recount.py [矩阵路径]

缺省矩阵 = docs/XQt68_API对齐矩阵_20261111.md，cwd 自动切到仓库根。
只读：不写矩阵、不写 refsync（只调 plan() 干跑规划）、不写任何文件。
"""
import os
import re
import sys
import json
import collections
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
MATRIX_REL = "docs/XQt68_API对齐矩阵_20261111.md"
sys.path.insert(0, HERE)          # 让 -I 隔离模式下仍能 import 同目录工具
os.chdir(REPO)                    # 相对路径口径与 audit/refsync 一致

import qt68_matrix_audit as A     # noqa: E402  行解析/引用迭代/声明行判定
import qt68_matrix_refsync as R   # noqa: E402  仅用 plan() 干跑规划取 R-撤销语境


def _body_of(fname, fileidx, cache):
    """按 A 的文件索引读框架文件行缓存（供声明行判定用）。"""
    path = fileidx.get(fname, "")
    if not path:
        return "", []
    if path not in cache:
        try:
            cache[path] = open(path, encoding="utf-8", errors="replace").read().split("\n")
        except OSError:
            cache[path] = []
    return path, cache[path]


def _decls_of(fname, syms, fileidx, cache, decl_cache):
    """fname 内 syms 的声明行集合（.h 放宽到 typedef/enum/#define）。"""
    key = (fname, tuple(syms))
    if key not in decl_cache:
        _p, body = _body_of(fname, fileidx, cache)
        allow = fname.endswith(".h")
        out = set()
        for s in syms:
            out.update(A.decl_lines_ext(body, s, allow))
        decl_cache[key] = out
    return decl_cache[key]


def scan(matrix_path):
    """一次统一扫描，算出 recount2/3/4 三份脚本的全部计数器。

    返回 (Counter, samples, xfd_examples, row_count)。扫描口径与 A.check_refs /
    A._iter_refs 完全一致：ctx = `## X<类>` 节，缺节回退行首类名。
    """
    rows = A.read_rows_sectioned(matrix_path)
    fileidx = A.build_file_index()
    C = collections.Counter()
    samples = collections.defaultdict(list)
    xfd_examples = []
    body_cache, decl_cache = {}, {}

    for row_no, section, api, xmap, note in rows:
        ctx = section
        if ctx is None and re.fullmatch(r"X[A-Za-z0-9_]+", (api or "").strip()):
            ctx = api.strip()
        ctx_kind = "section" if section else ("rowclass" if ctx else None)
        hdr_ctx = bool(ctx)
        syms = A.x_symbols(xmap) or A.x_symbols(note)[:1]
        has_sym = bool(syms)
        inferred_syms = [] if syms else A.infer_row_symbols(xmap, note, ctx, api)
        xmap_syms = A.x_symbols(xmap)
        note_syms = A.x_symbols(note)

        for source, cell in (("映射列", xmap), ("备注", note)):
            cur = None
            for start, end, fname, line, bare, inferred in A._iter_refs(cell, ctx):
                ext = fname.rsplit(".", 1)[-1] if fname else None
                revoked = A.ref_revoked(cell, start)
                is_range = bool(re.match(r"\s*-\s*\d+", cell[end:end + 16]))
                C["TOTAL_refs"] += 1

                # ---- 撤销语境（ref_revoked 全量锚，A 自身口径）----
                if revoked:
                    C["revoked_total"] += 1
                    if has_sym:
                        C["revoked_symrow"] += 1
                    if xmap_syms:
                        C["revoked_xmap_sym"] += 1
                    if inferred_syms and not syms:
                        C["revoked_inferred_row"] += 1
                    C["revoked_%s" % ("bare" if bare else "section" if inferred else "full")] += 1

                if bare:
                    # ---- 裸 .c:NNN / .h:NNN ----
                    C["bare_total"] += 1                      # = recount3 bare_all / recount4 bare_all
                    if revoked:
                        C["bare_revoked"] += 1                # = recount4 bare_rev
                    if ext == "c":
                        C["bare_ext_c"] += 1
                    if ext == "h":
                        C["bare_ext_h"] += 1
                    if cur is None:
                        # 格内无前置完整文件名 ⇒ 按节/行首类名 ctx 推断
                        C["bare_no_cur"] += 1
                        if hdr_ctx:
                            C["bare_no_cur_with_ctx"] += 1    # old_plus_section_infer
                        else:
                            C["bare_no_cur_no_ctx"] += 1
                        if section is None:
                            C["bare_no_cur_sectiononly"] += 1 # 仅-section ctx（不回退行首类名）
                        if ctx_kind == "rowclass":
                            C["bare_no_cur_rowclass"] += 1
                        if fname is None:
                            C["bare_None"] += 1
                        C["bare_nocur_ext_%s" % ext] += 1
                        C["bare_nocur_has_sym" if has_sym else "bare_nocur_inferred"] += 1
                    else:
                        # 格内有前置完整文件名 cur ⇒ 旧口径按 cur 扩展名取舍
                        C["bare_with_cur"] += 1
                        same = cur.endswith("." + ext) if ext else False
                        tag = "same" if same else "diff"
                        C["bare_%s_ext" % tag] += 1           # bare_same_ext / bare_diff_ext
                        C["bare_%s_%s" % (ext, tag)] += 1     # .c/.h × same/diff
                        C["bare_with_cur_%s_hasSym" % tag] += 1 if has_sym else 0
                        if cur.startswith("X"):
                            C["bare_with_cur_%s_Xcur" % tag] += 1
                        else:
                            C["bare_with_cur_%s_nonXcur" % tag] += 1
                            if len(samples["nonXcur"]) < 12:
                                samples["nonXcur"].append(
                                    (row_no, section, source, cell[start:end], cur))
                        if not revoked:
                            C["bare_with_cur_%s_active" % tag] += 1
                            if ext == "c":
                                C["bare_with_cur_%s_active_c" % tag] += 1
                elif inferred:
                    # ---- 节内裸 h:NNN / c:NNN（无点）----
                    C["section_total"] += 1                    # = recount3/4 sec_all
                    C["section_%s" % ext] += 1
                    if revoked:
                        C["section_revoked"] += 1              # = recount4 sec_rev
                    if ctx_kind == "rowclass":
                        C["sec_rowclass"] += 1
                    if section == "XFileDialog":
                        C["xfd_total"] += 1
                        C["xfd_%s" % source] += 1
                        if is_range:
                            C["xfd_range_%s" % source] += 1
                        else:
                            C["xfd_single_%s" % source] += 1
                            if not revoked:
                                C["xfd_single_active_%s" % source] += 1
                                _p, body = _body_of(fname, fileidx, body_cache)
                                if (body and 1 <= line <= len(body)
                                        and not body[line - 1].lstrip().startswith(("/*", "*", "//"))):
                                    C["xfd_single_active_nocomment_%s" % source] += 1
                                ds = _decls_of(fname, syms or inferred_syms,
                                               fileidx, body_cache, decl_cache)
                                if line in ds:
                                    C["xfd_decl_%s" % source] += 1
                                    C["xfd_decl_total"] += 1
                                else:
                                    if len(xfd_examples) < 15:
                                        xfd_examples.append(
                                            (row_no, source, cell[max(0, start - 50):end + 15],
                                             fname, line, sorted(ds)[:8]))
                    if len(samples["section_%s" % section]) < 2:
                        samples["section_%s" % section].append((row_no, source, cell[start:end + 15]))
                else:
                    # ---- 完整文件名 X*.c:NNN / X*.h:NNN ----
                    C["full_total"] += 1
                    if revoked:
                        C["full_revoked"] += 1
                    cur = fname

    # 旧口径「只见同扩展名裸引用」的三个对照数（文件头标注为勿再引用的旧读数口径）
    C["old_seen_bare"] = C["bare_same_ext"]
    C["old_dropped_bare_with_cur"] = C["bare_diff_ext"]
    C["old_plus_section_infer"] = C["bare_no_cur_with_ctx"]
    return C, samples, xfd_examples, len(rows)


def refsync_revoked(matrix_path):
    """refsync 干跑规划（plan()）里 R-撤销语境 的计数——只读，绝不 --apply。"""
    _lines, _edits, skipped = R.plan(matrix_path)
    return collections.Counter(s[2] for s in skipped)


def git_line_counts(matrix_path):
    """矩阵在 HEAD / index / 工作树 的行数（subprocess git，只读）。"""
    out = {"worktree": None, "index": None, "HEAD": None}
    try:
        with open(matrix_path, encoding="utf-8") as fh:
            out["worktree"] = len(fh.read().splitlines())
    except OSError:
        pass
    for key, spec in (("index", ":" + MATRIX_REL), ("HEAD", "HEAD:" + MATRIX_REL)):
        try:
            r = subprocess.run(["git", "-C", REPO, "show", spec],
                               capture_output=True, text=True, timeout=30)
            if r.returncode == 0:
                out[key] = len(r.stdout.splitlines())
        except (OSError, subprocess.SubprocessError):
            pass
    return out


def report(matrix_path):
    C, samples, xfd_examples, row_count = scan(matrix_path)
    g = lambda k: C.get(k, 0)
    lines = []
    P = lines.append

    P("=" * 72)
    P("Qt68 矩阵「实测」计数复算（一条命令复现 audit/refsync 文件头声明）")
    P("矩阵：%s（工作树）  cwd=%s" % (matrix_path, REPO))
    P("=" * 72)

    P("\n[1] 裸引用 / 完整引用（文件头 :16-20、:31-44）")
    P("  扫描表格行 row_count                    = %d" % row_count)
    P("  全部锚点 TOTAL_refs                     = %d" % g("TOTAL_refs"))
    P("  完整文件名引用 full_total               = %d" % g("full_total"))
    P("  裸引用合计 bare_total                   = %d" % g("bare_total"))
    P("    有前置完整文件名 bare_with_cur        = %d" % g("bare_with_cur"))
    P("      扩展名不同 bare_diff_ext            = %d   （.c:%d + .h:%d）"
      % (g("bare_diff_ext"), g("bare_c_diff"), g("bare_h_diff")))
    P("      扩展名相同 bare_same_ext            = %d   （.c:%d + .h:%d）"
      % (g("bare_same_ext"), g("bare_c_same"), g("bare_h_same")))
    P("    无前置完整文件名 bare_no_cur          = %d   （按节/行首类名推断）"
      % g("bare_no_cur"))
    P("      其中有 ctx bare_no_cur_with_ctx     = %d" % g("bare_no_cur_with_ctx"))
    P("      仅-section ctx（不回退行首类名）     = %d" % g("bare_no_cur_sectiononly"))
    P("      无 ctx bare_no_cur_no_ctx           = %d" % g("bare_no_cur_no_ctx"))
    P("  旧口径对照（勿再引用）：旧见同扩展名=%d / 旧丢异扩展名=%d / 旧补节推断=%d"
      % (g("old_seen_bare"), g("old_dropped_bare_with_cur"), g("old_plus_section_infer")))

    P("\n[2] 节内裸 h:/c:（文件头 :54-61）")
    P("  节内裸 h:/c: 合计 section_total         = %d" % g("section_total"))
    P("    .h=%d  .c=%d" % (g("section_h"), g("section_c")))

    P("\n[3] 撤销语境（文件头 :17、:85-92）")
    P("  撤销语境合计 revoked_total              = %d" % g("revoked_total"))
    P("    完整=%d  裸=%d  节内=%d"
      % (g("revoked_full"), g("revoked_bare"), g("revoked_section")))
    P("    限有 X 符号行 revoked_symrow          = %d" % g("revoked_symrow"))
    P("    限 X 列有符号 revoked_xmap_sym        = %d" % g("revoked_xmap_sym"))

    P("\n[4] XFileDialog 节（文件头 :54-61）")
    P("  节内裸 h: 合计 xfd_total                = %d" % g("xfd_total"))
    P("    映射列=%d  备注=%d" % (g("xfd_映射列"), g("xfd_备注")))
    P("    单点锚（映射列）=%d  范围锚：映射列=%d 备注=%d"
      % (g("xfd_single_映射列"), g("xfd_range_映射列"), g("xfd_range_备注")))
    P("    单点锚落在声明行 xfd_decl_total       = %d" % g("xfd_decl_total"))

    P("\n[5] refsync 干跑（plan() 口径，绝不 --apply；文件头 :17、:91）")
    sk = refsync_revoked(matrix_path)
    P("  R-撤销语境                              = %d" % sk.get("R-撤销语境", 0))
    P("  跳过合计（参考）                        = %d" % sum(sk.values()))

    P("\n[6] 矩阵行数（文件头 :20）")
    lc = git_line_counts(matrix_path)
    P("  HEAD=%s  index=%s  工作树=%s"
      % (lc["HEAD"], lc["index"], lc["worktree"]))

    P("\n" + "=" * 72)
    P("原始计数器 JSON（供核对；samples 仅取前若干例）")
    P("=" * 72)
    raw = dict(sorted(C.items()))
    raw["xfd_examples"] = xfd_examples
    raw["samples_nonXcur"] = samples.get("nonXcur", [])
    P(json.dumps(raw, ensure_ascii=False, indent=2))
    return "\n".join(lines)


def main(argv):
    args = [a for a in argv[1:] if not a.startswith("--")]
    matrix = args[0] if args else os.path.join(REPO, MATRIX_REL)
    if not os.path.isabs(matrix):
        matrix = os.path.abspath(matrix)
    print(report(matrix))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
