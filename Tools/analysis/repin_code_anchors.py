#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Qt68 矩阵「代码段锚归属提示」统一重钉器（文档一次性脚本）。

背景（2026-11-30 AC10 归属校验收口）
------------------------------------
`qt68_matrix_audit.py --check=ref` 的「代码段锚归属提示」是**提示级文档欠账**，
不计入 EXIT：工作树 C 源大量未提交重构、矩阵锚按 index 版本书写，二者不同步。
本脚本把工具算出的真实函数块（hint 里的 `真实块 C-D`）统一重钉回矩阵锚，
只改矩阵**备注列**里的代码段锚文本 + 追加一行注记，不动分类/计数/结论/章节号。

用法
----
    python3 -I Tools/analysis/repin_code_anchors.py [矩阵路径]        # 干跑（默认，不写）
    python3 -I Tools/analysis/repin_code_anchors.py [矩阵路径] --apply # 落盘

硬性纪律
--------
* 默认干跑；只有 `--apply` 才写矩阵文件。
* hint 来源复用 `qt68_matrix_audit.check_refs` 自身的提示级生成逻辑（不复制判据）。
* 每条可重钉项做**精确整行替换**：只在该 hint 的矩阵行 L 内、把旧锚 `file:A-B`
  替换成工具算出的 `file:C-D`，并在该行锚区之后追加注记一次。
* 干跑自证：解析数 / 可重钉数 / 跳过数及原因 / 每行只替换目标锚一次 /
  分类计数 [2812,2715,93,0,4,438] 前后不变 / 锚点总数不变；任一不满足则该行
  整行跳过并列 skipped。
* 真实块异常（C>D、跨度>300、符号无法解析、越界/文件缺失）⇒ 跳过。
* 不运行 refsync --apply，不改 C/测试，不动 git 跟踪状态（无 git 命令）。
"""
import os
import re
import io
import sys
import contextlib
import collections

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
MATRIX_REL = "docs/XQt68_API对齐矩阵_20261111.md"
NOTE = "〔2026-11-30 统一重钉〕"
sys.path.insert(0, HERE)          # -I 隔离模式下仍可 import 同目录工具
os.chdir(REPO)                    # 与 audit/recount/verify 的 cwd 口径一致

import qt68_matrix_audit as A     # noqa: E402

# 一条提示级 hint 的输出形如（见 check_refs 的 hint 段）：
#   (L1868 备注·范围) XObject.c:1369-1401（代码段不属于目标符号
#   XObject_installEventFilter（真实块 1378-1416）） `void installEventFilter(...)`
HINT_RE = re.compile(
    r"^\s*\(L(?P<L>\d+)\s+(?P<src>\S+?)·范围\)\s+"
    r"(?P<fname>[A-Za-z0-9_]+\.(?:c|h)):(?P<a>\d+)-(?P<b>\d+)"
    r"（代码段不属于目标(?:符号|类型)\s+(?P<sym>[^\s（]+)"
    r"（真实块\s+(?P<c>\d+)-(?P<d>\d+)））"
)
# verify.py 的分类列词表与期望计数（2026-11-29 五入口收口后）
CLSMAP = {"一致": 1, "映射": 2, "未实现": 3, "偏差": 4, "范围外": 5}
EXPECT_COUNTS = [2812, 2715, 93, 0, 4, 438]
MAX_REAL_SPAN = 300                # 真实块跨度上限（超过视为异常锚）


# ---------------------------------------------------------------- 工具函数
def get_hints(matrix):
    """复用 A.check_refs 的 hint 生成逻辑，从其 stdout 解析四要素。

    返回 (hints, raw_hint_lines)。每条 hint = dict(L,fname,a,b,sym,c,d,raw)。
    """
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        A.check_refs(matrix)
    hints, raws = [], []
    for ln in buf.getvalue().split("\n"):
        m = HINT_RE.match(ln)
        if not m:
            continue
        raws.append(ln.strip())
        hints.append({
            "L": int(m.group("L")),
            "src": m.group("src"),
            "fname": m.group("fname"),
            "a": int(m.group("a")),
            "b": int(m.group("b")),
            "sym": m.group("sym"),
            "c": int(m.group("c")),
            "d": int(m.group("d")),
            "raw": ln.strip(),
        })
    return hints, raws


def class_counts(lines):
    """复刻 verify.py ①b「附录明细行（活账）逐类复算」的计数口径。

    只统计第 3 列是分类词的活账明细行（按 `## 附录·<族>` / `## X<类>` 定上下文），
    与本脚本只改备注列的前提正交 —— 分类列不动则前后必须相等。
    """
    a0 = next((i for i, l in enumerate(lines)
               if l.startswith("## 附录·object")), None)
    if a0 is None:
        return None
    live = {}
    cfam = ccls = None
    for l in lines[a0:]:
        m = re.match(r"^## 附录·(\S+)", l)
        if m:
            cfam, ccls = m.group(1), None
            continue
        m = re.match(r"^## (X[A-Za-z0-9_]+)", l)
        if l.startswith("## ") and cfam:
            ccls = m.group(1) if m else None
            continue
        if not l.startswith("|"):
            continue
        c = [x.strip().strip("*") for x in
             l.strip().strip("|").replace("\\|", "\x00").split("|")]
        c = [x.replace("\x00", "|") for x in c]
        if len(c) < 4 or c[2] not in CLSMAP or ccls is None:
            continue
        v = live.setdefault((cfam, ccls), [0] * 6)
        v[CLSMAP[c[2]]] += 1
        v[0] += 1 if c[2] != "范围外" else 0
    return [sum(v[i] for v in live.values()) for i in range(6)]


def anchor_count(lines):
    """复刻 recount.scan 的 TOTAL_refs：用 A._iter_refs 逐格数锚点。

    与 `python3 -I Tools/analysis/recount.py` 的 TOTAL_refs 同源（实测 7409）。
    """
    a0 = next((i for i, l in enumerate(lines)
               if l.startswith("## 附录·object")), 0)
    total, section = 0, None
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
        c = [x.strip().strip("*") for x in l.strip().strip("|").split("|")]
        if len(c) < 4 or c[0].strip() == "类":
            continue
        if c[1].strip() in ("一致", "映射", "未实现", "偏差", "范围外", "X独有"):
            continue
        xcol = c[1]
        if (re.fullmatch(r"X[A-Za-z0-9_]+", c[0].strip())
                and not A.x_symbols(c[1]) and A.x_symbols(c[2])):
            xcol = c[2]
        for cell in (xcol, c[3]):
            for _it in A._iter_refs(cell, section):
                total += 1
    return total


def boundary_matches(text, anchor):
    """在整行里找 `anchor` 的边界安全出现位置（前不接字母/数字/下划线/点，后不接数字）。"""
    pat = re.compile(r"(?<![A-Za-z0-9_.])" + re.escape(anchor) + r"(?!\d)")
    return [m.span() for m in pat.finditer(text)]


def note_word_safe():
    """自检：注记不得命中 flip/shape 词表的行为差距措辞。"""
    pats = list(A.FLIP_GAP_PATTERNS)
    for name in ("SHAPE_GAP_KW", "SHAPE_GAP_EXTRA"):
        v = getattr(A, name, None)
        if isinstance(v, (list, tuple)):
            pats.extend(v)
        elif isinstance(v, str):
            pats.append(v)
    return [p for p in pats if re.search(p, NOTE)]


# ---------------------------------------------------------------- 主流程
def main(argv):
    apply = "--apply" in argv
    args = [a for a in argv[1:] if not a.startswith("--")]
    matrix = os.path.abspath(args[0]) if args else os.path.join(REPO, MATRIX_REL)

    P = print
    P("=" * 72)
    P("Qt68 矩阵代码段锚统一重钉器 —— %s" % ("落盘（--apply）" if apply else "干跑（默认，不写文件）"))
    P("矩阵：%s   cwd=%s" % (matrix, REPO))
    P("=" * 72)

    raw = open(matrix, encoding="utf-8").read()
    lines = raw.split("\n")
    hints, raws = get_hints(matrix)
    P("[1] hint 解析（来源：qt68_matrix_audit.check_refs 的提示级归属诊断）")
    P("    解析到 hint = %d 条（四要素 L/旧锚/目标符号/真实块齐全）" % len(hints))
    P("    hint 原文行数   = %d" % len(raws))

    # ---- 真实块有效性逐条校验 ----
    fileidx = A.build_file_index()
    body_len = {}
    bad_real = {}                   # idx -> reason
    for i, h in enumerate(hints):
        c, d, sym, fname = h["c"], h["d"], h["sym"], h["fname"]
        if not re.fullmatch(r"X[A-Za-z0-9_]+", sym):
            bad_real[i] = "目标符号无法解析（%s）" % sym
        elif c < 1 or c > d:
            bad_real[i] = "真实块 C>D 或 C<1（%d-%d）" % (c, d)
        elif (d - c) > MAX_REAL_SPAN:
            bad_real[i] = "真实块跨度>%d（%d-%d）" % (MAX_REAL_SPAN, c, d)
        else:
            if fname not in body_len:
                path = fileidx.get(fname)
                if not path:
                    body_len[fname] = 0
                else:
                    body_len[fname] = len(
                        open(path, encoding="utf-8", errors="replace").read().split("\n"))
            if d > body_len[fname]:
                bad_real[i] = "真实块越界（%s 共 %d 行，块尾 %d）" % (
                    fname, body_len[fname], d)
    good_real = len(hints) - len(bad_real)
    P("[2] 真实块校验：有效 %d / 跳过 %d（C>D/跨度>%d/符号无法解析/越界）"
      % (good_real, len(bad_real), MAX_REAL_SPAN))

    # ---- 按矩阵行分组，逐行做精确替换（含唯一性自证） ----
    by_line = collections.defaultdict(list)
    for i, h in enumerate(hints):
        if i in bad_real:
            continue
        by_line[h["L"]].append(i)

    line_skips = {}                 # L -> reason（该行整行跳过）
    edits = {}                      # L -> {"repls":[(s,e,new)], "note":bool}
    hit_once = 0                    # 通过「每个旧锚命中数==该行该锚 hint 数」的 hint 数

    for L, idxs in by_line.items():
        if not (1 <= L <= len(lines)):
            line_skips[L] = "矩阵行号 %d 越界" % L
            continue
        text = lines[L - 1]
        if NOTE in text:
            line_skips[L] = "已含注记（避免重复追加）"
            continue
        # 按旧锚分组：命中数必须 == 该行该旧锚的 hint 数
        groups = collections.defaultdict(list)
        for i in idxs:
            h = hints[i]
            old = "%s:%d-%d" % (h["fname"], h["a"], h["b"])
            groups[old].append(i)
        repls, ok = [], True
        for old, gidx in groups.items():
            matches = boundary_matches(text, old)
            if len(matches) != len(gidx):
                line_skips[L] = ("旧锚 %s 在本行命中 %d 次 ≠ hint 数 %d（无法保证"
                                 "只替换目标锚一次）" % (old, len(matches), len(gidx)))
                ok = False
                break
            for (s, e), i in zip(matches, gidx):
                h = hints[i]
                repls.append((s, e, "%s:%d-%d" % (h["fname"], h["c"], h["d"])))
                hit_once += 1
        if ok:
            edits[L] = {"repls": repls, "note": True}

    P("[3] 逐行精确替换：每行每个旧锚命中数 == 该行该锚 hint 数 -> %d/%d 条"
      % (hit_once, len(hints) - len(bad_real)))

    # ---- 应用好编辑到内存副本（右->左替换，避免位置漂移；注记每行一次） ----
    new_lines = list(lines)
    note_added = 0
    for L, ed in edits.items():
        text = lines[L - 1]
        for s, e, new_anchor in sorted(ed["repls"], key=lambda t: -t[0]):
            text = text[:s] + new_anchor + text[e:]
        pos = text.rfind("|")
        if pos < 0:
            line_skips[L] = "行尾无列分隔符，无法安全追加注记"
            edits.pop(L, None)
            continue
        prefix, tail = text[:pos].rstrip(), text[pos:]
        text = prefix + " " + NOTE + " " + tail
        new_lines[L - 1] = text
        note_added += 1

    # ---- 全局自证：分类计数、锚点总数、行数 ----
    cnt_before = class_counts(lines)
    cnt_after = class_counts(new_lines)
    anchors_before = anchor_count(lines)
    anchors_after = anchor_count(new_lines)
    cnt_ok = (cnt_before == EXPECT_COUNTS and cnt_after == EXPECT_COUNTS
              and cnt_before == cnt_after)
    anchor_ok = anchors_before == anchors_after
    word_hits = note_word_safe()

    P("[4] 注记词表自检：%s 命中 flip/shape 差距措辞 = %d"
      % (NOTE, len(word_hits)))
    P("[5] 分类计数 before = %s" % cnt_before)
    P("            after  = %s   %s" % (cnt_after, "一致 ✓" if cnt_ok else "不一致 ✗"))
    P("[6] 锚点总数 before = %d / after = %d   %s"
      % (anchors_before, anchors_after, "不变 ✓" if anchor_ok else "变化 ✗"))
    P("[7] 矩阵行数 before = %d / after = %d" % (len(lines), len(new_lines)))

    # 全局自证失败 ⇒ 整批作废（全部列 skipped，不落盘）
    global_fail = []
    if not cnt_ok:
        global_fail.append("分类计数前后不一致或不等于期望 %s" % EXPECT_COUNTS)
    if not anchor_ok:
        global_fail.append("锚点总数前后变化")
    if word_hits:
        global_fail.append("注记命中差距词表 %s" % word_hits)
    if global_fail:
        P("!! 全局自证失败：%s —— 全部跳过，不落盘" % "; ".join(global_fail))
        edits.clear()
        note_added = 0

    # ---- skipped 汇总 ----
    skipped = []
    for i, h in enumerate(hints):
        if i in bad_real:
            skipped.append({"line": h["L"],
                            "anchor": "%s:%d-%d" % (h["fname"], h["a"], h["b"]),
                            "reason": bad_real[i]})
        elif h["L"] in line_skips:
            skipped.append({"line": h["L"],
                            "anchor": "%s:%d-%d" % (h["fname"], h["a"], h["b"]),
                            "reason": line_skips[h["L"]]})
    repinnable = len(hints) - len(skipped)
    P("[8] 可重钉 = %d 条（%d 行）/ 跳过 = %d 条 / 解析 = %d 条"
      % (repinnable, len(edits), len(skipped), len(hints)))
    if skipped:
        by_reason = collections.Counter(s["reason"] for s in skipped)
        for reason, n in by_reason.most_common():
            P("    跳过 %3d 条：%s" % (n, reason))
        for s in skipped[:20]:
            P("      L%d %s -> %s" % (s["line"], s["anchor"], s["reason"]))
        if len(skipped) > 20:
            P("      …（其余 %d 条略）" % (len(skipped) - 20))
    else:
        P("    跳过：0 条")

    P("[9] 落盘改动行数 = %d，注记追加 = %d 行（每行一次）"
      % (len(edits), note_added))
    if apply and repinnable and not global_fail:
        open(matrix, "w", encoding="utf-8", newline="").write("\n".join(new_lines))
        P("已写回：%s（%d 行）" % (matrix, len(edits)))
    elif apply:
        P("无可落盘项（repinnable=%d），未写文件" % repinnable)
    else:
        P("[DRY-RUN] 未写任何文件；加 --apply 才落盘")
    P("=" * 72)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
