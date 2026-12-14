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
* **范围锚（`:NNN-MMM`）按审计器同判据处置（2026-12-08 B11 扩规则；
  2026-12-09 复核返修收紧 hint 口子）**：
  早先一律「C-范围引用需人工」跳过（2026-11-29 定案：范围首行可能是代码段，
  按符号重钉会指错）。B11 起直接调审计器同一个 `A.range_anchor_report`
  （函数/类型/代码段三路判据全复用，不是另写一份）：报 drift ⇒ 回刷到报告
  的新区间；报 manual 或解析不出新锚 ⇒ **维持 C-范围跳过**（fail-closed）。
  **报 hint 不再无条件回刷**：hint 是审计器按**该行 Qt API 方法名**解析目标
  符号后的提示级诊断，而代码段锚常写的是**辅助函数/子段**——盲刷到 API 主
  符号块会破坏引用语义（2026-12-09 复核 B11-high 实测：168 处 hint 回刷中
  33 处锚前有反引号辅助名、22 处新范围不含该辅助；`xtv_rowLevel` 269-274 被
  改成 setAnimated 块 2446-2459、`xte_applyBlockAlignment` 2488-2519 被改成
  setAlignment 块 3368-3434、L4336 三处不同引用被塌成同一块）。现只当锚前
  **最近的具名符号（反引号）在本文件解析不出函数/类型块、或就是目标符号
  本人**时才按 hint 回刷；否则维持人工（`C-范围锚旁符号（需人工）`）。
  另两道后置闸：① 同一行多个**不同旧区间**被指向同一新区间（多锚塌缩）⇒
  全部人工（`C-范围多锚塌缩（需人工）`）；② 同一旧区间在映射列/备注列判定
  不一致（一列有辅助名、一列没有）⇒ 全部不改写，避免只刷半边
  （`X-同行同锚判定不一致（需人工）`）。
  **裸范围**（`.c:487-503`）仍不进符号判据——审计器 bare 分支只做端点硬
  校验 ⇒ 本工具同判据（端点坏跳过、端点好
  `B-裸范围端点校验过（不判符号）`），否则同行单点锚会被误判成行内冲突。
  换算细节见 `_classify` 的 B11 注记（左侧偏移换算的坑 2026-12-08 实测踩过：
  把尾部剥掉的字符计入 delta 会让锚点左移过头、整类代码段锚漏判）。
  **None 不再冒充未漂移**：`range_anchor_report` 返回 None 的类别是审计器
  明确「不判」（.h 多声明区间 / 只有原型/宏 / 代码段锚目标符号解析不出），
  只说明「没有符号级结论」，**不等于未漂移**——旧文案统一标「范围锚未漂移
  （审计器同判据）」把 1002 处不判锚冒充为已收编（复核 B11-medium 点名）。
  现单列 `U-范围未判定（审计器不判）` 并计入跳过项。

跳过项按类别计数打印（`U-范围未判定` / `R-撤销语境` / `M-裸引用…` /
`X-行内引用冲突` / `C-范围锚旁符号` / `C-范围多锚塌缩` /
`X-同行同锚判定不一致` / `D-无候选`），**不静默**；放行项也全量计数打印
（含 `B-裸范围端点校验过（不判符号）`）。

**B11 批跳过清单处置（2026-12-08 扩规则；2026-12-09 复核返修后口径）**
------------------------------------------------------------------
任务书口径：跳过清单只做两类（C-范围里能唯一解析的、M-无法解析里真拼写
错误的），**其余只登记**。扩规则前干跑基线（2026-12-08，首轮回刷前）：
C-范围 1583 / M-裸引用不在符号块 568 / R-撤销语境 246 / M-无法解析符号
196 / X-行内冲突 120 / M-裸引用无法唯一解析 19 / D-无候选 14。
首轮 `--apply` 回刷 211 处 / 192 组（A-范围真实块 168 + A-唯一符号 30 +
A-节内声明 8 + A-范围锚判漂移 5）。**2026-12-09 复核认定首轮
「hint ⇒ 真实块」越权**（见上）：59 处辅助/塌缩锚已回退为旧锚并单列人工，
109 处 hint 保留。**终态**（复算命令
`python3 -I Tools/analysis/qt68_matrix_refsync.py`，无 --apply；数随源码
编辑漂移，以复算为准）：

* **计划 0 处 / 0 组（幂等）**；跳过 **2326 处** =
  `U-范围未判定（审计器不判）` 1115 + `M-裸引用不在符号块（需人工）` 569
  + `R-撤销语境` 249 + `M-无法解析符号` 196 + `X-行内引用冲突` 101 +
  `C-范围锚旁符号（需人工）` 28 + `C-范围多锚塌缩（需人工）` 20 +
  `M-裸引用无法唯一解析` 19 + `D-无候选` 18 +
  `X-同行同锚判定不一致（需人工）` 11；另有放行
  `B-裸范围端点校验过（不判符号）` 407（只做端点校验，**不判符号**）。
  审计器 `--check=ref` = **0 组 / 0 处**；「代码段锚归属」提示级仍会逐条
  打印 **59 处**（辅助函数/子段引用，提示级、不计入 EXIT）。
  **不再声称「168 -> 0」**：那 168 处按首轮 hint 口径回刷后必然清零，
  不能作为锚正确的证据（复核 B11-high 原话）。
* **C-范围不再写「0 / 收编完成」**（2026-12-09 复核 B11-medium）：
  - 能唯一解析的走 `range_anchor_report`——drift 回刷（本次 5 处）；hint
    仅在「锚旁最近具名符号不是本文件里的别的函数/类型」时回刷（保留
    109 处）；辅助锚 28 + 多锚塌缩 20 + 同锚判定不一致 11 = **59 处
    维持人工**；`range_anchor_report` 返回 None 的 **1115 处单列「未判定」**
    （审计器明确不判，不等于未漂移）；
  - **裸范围 407 处只做端点硬校验**（`B-…（不判符号）`），未做符号级
    归属判定——不再混入「已收编」。
* **R-撤销语境 249 -> 只登记、不回刷**：锚落在 `〔…旧引/旧写…〕` 里的是
  复核台账的历史记录，按现符号重钉 = 篡改台账（2026-11-29 定案不变，
  fail-closed 是对的）。
* **M-裸引用（不在符号块 569 + 无法唯一解析 19）-> 只登记、不回刷**：
  裸 `.c:NNN` 是「函数体内某行/调用点/注释块首」的代码位置，不是符号
  声明锚；按「最近出现」重钉实测会指到别的符号（2026-11-29 实测
  `.c:4216` → `XLabel_movie` 定义 :4029）。能唯一解析且落在符号块内的
  本工具已放行（`ok`），剩下的跳过是对的。
* **X-行内引用冲突 101 -> 只登记、不回刷**：同一行同一符号配多个行号 =
  重载简写/「定义+发射点」并列，工具无法判定谁对谁错（2026-11-29 实测
  `XObject.c:1307` 定义 vs `:82` 析构期发射点）。剩余仍是重载/并列锚。
* **M-无法解析符号 196 -> 逐条核对拼写（2026-12-08 初核；2026-12-09 B11
  独立复算）**：196 条锚的**行 X 对应符号 100% 命中源码标识符全集**
  （矩阵 3955 个 X 符号 vs Src/Drive/HighSpeedFilter 40752 个 X 标识符，
  196/196 均非幽灵）；锚前 260 字符内仅 1 个幽灵 token
  `XTextFormatSurfaceSp05AlignTest`（= `Test/QtAlign` 对齐测试文件名，
  无近邻候选）=> **零「符号名拼错」**。解析不出的成因是 48 字符窗截断/
  多符号歧义/行号另有漂移，归行号欠账不归拼写（例 L4156
  `XTextDocument_setCharFormatRange` 真存在于 `XTextDocument.h:2260`，
  只是 48 字符窗装不下长名 + 行号另有漂移）。=> ②b 零改动是**核对后的
  结论**，不是没做。
* **D-无候选 18 -> 维持跳过**（目标文件里连近邻都没有，非拼写问题）。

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
* **hint 级范围锚不是回刷授权**（2026-12-09 复核 B11-high）：审计器按该行
  Qt API 主符号判「代码段不属于目标符号」只是提示；锚可能引辅助函数/子段。
  本工具只在复核锚旁具名符号后才回刷，剩余 59 处维持人工。
* **「未判定」不等于「未漂移」**（2026-12-09 复核 B11-medium）：审计器对
  `.h` 多声明区间/只有原型或宏/代码段锚目标符号解析不出等类别返回 None，
  本工具单列 `U-范围未判定（审计器不判）`，不冒充已收编。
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


def _ref_text(fname, new_a, bare, inferred, nb=None):
    """按原引用形态拼新串（节内 `h:` 保持不长成 `XFileDialog.h:`）。

    nb 非 None ⇒ 拼范围形态 `前缀:新起-新止`（B11 范围锚回刷用）。
    """
    ext = fname.rsplit(".", 1)[1]
    tail = ":%d" % new_a if nb is None else ":%d-%d" % (new_a, nb)
    if inferred:
        return "%s%s" % (ext, tail)
    if bare:
        return ".%s%s" % (ext, tail)
    return "%s%s" % (fname, tail)


def _blocks(body, path, sym):
    """符号在文件里的「块区间」：函数体，或类型声明块/单行声明。"""
    dr = A.def_ranges(path, body).get(sym)
    if dr:
        return list(dr)
    return [(d, A._brace_block_end(body, d))
            for d in A.decl_lines_ext(body, sym, True)]


_SYM_BLOCK_CACHE = {}


def _sym_block(path, body, name):
    """符号在本文件内的函数/类型块 → (起, 止) | None（2026-12-09 返修）。"""
    key = (path, name)
    if key in _SYM_BLOCK_CACHE:
        return _SYM_BLOCK_CACHE[key]
    blk = A.func_body_range(path, body, name)
    if not blk:
        ds = A.type_decl_lines(body, name)
        if ds:
            blk = (ds[0], A._brace_block_end(body, ds[0]))
    _SYM_BLOCK_CACHE[key] = blk
    return blk


def _nearest_named_block(cell, start, path, body):
    """锚前最近的「本文件有函数/类型块」的具名符号（反引号形式）→ (名, 块)。

    2026-12-09 返修（复核 B11-high）：审计器 `range_anchor_report` 的 hint 是
    **按该行 Qt API 方法名**解析目标符号后的提示级诊断；矩阵代码段锚常写成
    「`辅助函数` X.c:N-M」，锚的语义属于辅助函数而非 API 主符号。回刷前必须
    用锚旁具名符号复核归属——最近的具名符号能在本文件解析出块时就按它判，
    不能盲刷到 API 主符号块（实测 `xtv_rowLevel`/`xte_applyBlockAlignment`/
    `xdt_rezoneWall` 等 33 处）。
    """
    best = None
    for m in re.finditer(r"`([A-Za-z_][A-Za-z0-9_]*)`", cell[:start]):
        name = m.group(1)
        blk = _sym_block(path, body, name)
        if blk:
            best = (name, blk)
    return best


def _classify(cell, start, end, fname, a, bare, inferred, body, path,
              syms, section, xmap_raw, pair_list=True, api=""):
    """单锚分类 → (status, sym, new_a, 类别)。

    status：`ok`（未漂移/语义位置，不动）、`edit`（可安全回刷）、
    `skip`（fail-closed，交人工）。
    new_a：单点锚是**新行号**（int）；范围锚是**新区间**（(新起, 新止) 元组），
    由 plan() 按原格形态（`X*.c:` / `.c:` / 节内 `c:` `h:`）拼回。
    """
    allow_type = fname.endswith(".h")
    m_rng = re.match(r"\s*-\s*(\d+)", cell[end:end + 16])
    if m_rng:
        # 2026-12-08 B11 扩规则（②a「C-范围里能唯一解析的」）：范围锚不再
        # 一律 C-跳过——**与审计器 check_refs 完全同判据**（refsync 铁律：
        # 按「审计器发现的漂移」按同一判据回刷）：
        #   · **裸范围**（`.c:N-M`）：审计器 bare 分支只做**端点硬校验**
        #     （倒序/越界列待人工），不按符号判 ⇒ 同判据：端点坏 → 维持
        #     C-范围跳过；端点好 → ok（审计器本就放行，无可回刷）。
        #   · **完整名/节内范围**：直接调审计器同一个 `A.range_anchor_report`
        #     （函数/类型/代码段三路判据全复用，不是本工具另写一份）：
        #     返回 drift ⇒ 回刷到报告的新区间；返回 hint（代码段归属
        #     「真实块 S-E」，即 2026-11-30 定案的提示级欠账，168 处那批）
        #     ⇒ 回刷到真实块——真实块是 `func_body_range`/类型块在**当前
        #     源码**上的实测区间，盖入后提示按构造消失；返回 manual 或
        #     解析不出新锚 ⇒ **维持 C-范围跳过**（fail-closed，交人工）。
        # 2026-11-29 的顾虑仍成立并保留：裸 `.c:487-503` 这类**范围**不按
        # 符号块判（会把同行单点锚误判成行内冲突），故裸范围不进符号判据。
        b = int(m_rng.group(1))
        if bare:
            if b < a or b > len(body):
                return "skip", None, None, "C-范围引用需人工"
            # 裸范围审计器只做端点硬校验（不按符号判）⇒ 本工具同判据；
            # 分类名显式写「不判符号」，不再让人误读为符号级放行。
            return "ok", None, None, "B-裸范围端点校验过（不判符号）"
        # 审计器传的是「剥首尾空白/星号」后的格文本（read_rows_sectioned），
        # 本工具持有**原格**文本（替换要按格内绝对偏移）⇒ 换算**左侧**剥掉
        # 的偏移后传同构文本，两个工具判据逐字一致。（2026-12-08 实测坑：
        # 偏移换算若把**尾部**剥掉的字符也计进去，start 会左移过头——锚点
        # 落在 `（(` 判定与 `_clause_symbols` 的子句切片双双错位 ⇒ 整类
        # 代码段锚漏判；只算左侧空白+星号。）
        s2 = cell.lstrip()
        core = s2.lstrip("*")
        delta = (len(cell) - len(s2)) + (len(s2) - len(core))
        rep = A.range_anchor_report(core, start - delta, end - delta, fname,
                                    a, body, syms, path, api=api)
        if rep is None:
            # 2026-12-09 返修（复核 B11-medium）：`range_anchor_report` 返回
            # None 的类别是审计器**明确「不判」**（.h 多声明区间 / 只有原型/
            # 宏 / 代码段锚目标符号解析不出）——它只说明「没有符号级结论」，
            # **不等于「未漂移」**。旧文案把 None 统一标成「范围锚未漂移
            # （审计器同判据）」，896 处此类锚被冒充为已收编（1583 中的
            # 1002 处），是本轮复核点名的事实性错误。现单列「未判定」。
            return "skip", None, None, "U-范围未判定（审计器不判）"
        kind, detail = rep
        if kind == "manual":
            return "skip", None, None, "C-范围引用需人工"
        if kind == "hint":
            # 2026-12-09 返修（复核 B11-high）：提示级「代码段锚归属」不是
            # 回刷授权。审计器按 Qt API 方法名解析目标符号，而代码段锚可能
            # 在引**辅助函数/子段**（`xtv_rowLevel`、`xte_applyBlockAlignment`、
            # `xdt_rezoneWall`…）⇒ 盲刷到目标符号块会破坏引用语义（实测 33
            # 处锚前有辅助名，22 处新范围不含该辅助）。回刷前先复核锚旁最近
            # 的具名符号：它若能在本文件解析出函数/类型块且不是目标符号，
            # 该锚归它，hint 不成立 ⇒ 维持人工；无此类符号才按提示回刷。
            mh = re.search(r"真实块 (\d+)-(\d+)", detail)
            if not mh:
                return "skip", None, None, "C-范围引用需人工"
            tsym = A._resolve_code_anchor_symbol(fname, api, syms, body, path)
            if not tsym:
                return "skip", None, None, \
                    "C-范围提示级目标符号解析不出（需人工）"
            near = _nearest_named_block(cell, start, path, body)
            if near and near[0] != tsym:
                return "skip", None, None, "C-范围锚旁符号（需人工）"
            return "edit", None, (int(mh.group(1)), int(mh.group(2))), \
                "A-范围真实块"
        md = re.match(r"[A-Za-z0-9_]+\.[ch]:(\d+)-(\d+)$", detail)
        if not md:
            return "skip", None, None, "C-范围引用需人工"
        return "edit", None, (int(md.group(1)), int(md.group(2))), \
            "A-范围锚判漂移"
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


def plan(matrix, only_section=None, stats=None):
    """→ (lines, [(行号, 旧串, 新串, 符号, API, 类别, 行内偏移)], 跳过项)

    stats 非 None 时就地累计**全部锚**的分类计数（含放行/不判/编辑），
    供主报告透明打印——2026-12-09 返修：旧报告只打印「编辑 + 跳过」，
    1002 处「审计器不判」被并进 ok 后不可见，才有了「C-范围 0 收编完成」
    的假象。
    """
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
        refs = []             # 非 skip（edit/ok）
        skip_refs = []        # _classify 直接判 skip 的锚（保留供同锚一致性闸）
        for ci in ((1, 2, 3) if xmap_ci == 2 else (1, 3)):
            cell, cstart, _cend = cells[ci]
            for start, end, fname, a, bare, inferred in A._iter_refs(cell, section):
                if not fname or not fname.startswith("X"):
                    continue
                if A.ref_revoked(cell, start):
                    skipped.append((i, "%s:%d" % (fname, a), "R-撤销语境",
                                    api[:40]))
                    if stats is not None:
                        stats["R-撤销语境"] = stats.get("R-撤销语境", 0) + 1
                    continue
                path = fileidx.get(fname, "")
                if not path:
                    continue
                body = load(path)
                if not body or a > len(body):
                    continue
                st, sym, new_a, note_k = _classify(
                    cell, start, end, fname, a, bare, inferred, body, path,
                    syms, section, xmap, pair_list=(ci == xmap_ci),
                    api=vals[0])
                r = {"ci": ci, "cell": cell, "cstart": cstart,
                     "start": start, "end": end, "fname": fname,
                     "a": a, "bare": bare, "inferred": inferred,
                     "sym": sym, "status": st, "new_a": new_a,
                     "kind": note_k}
                if st == "skip":
                    skip_refs.append(r)
                else:
                    refs.append(r)
        # ---- 2026-12-09 返修（复核 B11-high）：提示级范围锚的两道后置闸 ----
        # ① 多锚塌缩：同一行多个**不同旧区间**被 hint 指向同一新区间 ⇒ 审计器
        #    按 API 主符号把它们并成一块（实测 L4336~L4341 三处不同引用全塌到
        #    setSuperScriptBaseline 块），无法判定谁对谁错 ⇒ 全部维持人工。
        # ② 同行同锚判定不一致：同一格/同一行的同一旧区间在不同列得出不同
        #    结论（一列锚旁有辅助名、另一列没有）⇒ 不改写，避免只刷半边。
        def _old_rng(r):
            mr = re.match(r"\s*-\s*(\d+)",
                          r["cell"][r["end"]:r["end"] + 16])
            return (r["a"], int(mr.group(1))) if mr else None

        hint_edits = [r for r in refs if r["kind"] == "A-范围真实块"]
        by_new = {}
        for r in hint_edits:
            by_new.setdefault((r["fname"], r["new_a"]), []).append(r)
        for members in by_new.values():
            if len({_old_rng(m) for m in members}) > 1:
                for m in members:
                    m["status"], m["kind"] = "skip", "C-范围多锚塌缩（需人工）"
        # 同锚一致性要同时看「已判 skip」的锚：同一旧区间在映射列/备注列
        # 可能一列有辅助名、一列没有；只刷半边会造成同一行自相矛盾。
        range_all = [r for r in refs + skip_refs
                     if _old_rng(r) is not None]
        by_same = {}
        for r in range_all:
            by_same.setdefault((r["fname"],) + _old_rng(r), []).append(r)
        for members in by_same.values():
            if len({m["status"] for m in members}) > 1:
                for m in members:
                    if m["status"] == "edit":
                        m["status"], m["kind"] = "skip", \
                            "X-同行同锚判定不一致（需人工）"
        # 预跳过 + 被降级的锚统一入 skipped/stats；剩余 refs 只留 edit/ok。
        for r in skip_refs + [r for r in refs if r["status"] == "skip"]:
            skipped.append((i, "%s:%d" % (r["fname"], r["a"]), r["kind"],
                            api[:40]))
            if stats is not None:
                stats[r["kind"]] = stats.get(r["kind"], 0) + 1
        refs = [r for r in refs if r["status"] != "skip"]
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
                if stats is not None:
                    stats["X-行内引用冲突"] = \
                        stats.get("X-行内引用冲突", 0) + 1
                continue
            if stats is not None:
                stats[r["kind"]] = stats.get(r["kind"], 0) + 1
            if r["status"] != "edit" or r["new_a"] is None:
                continue
            abs_s = r["cstart"] + r["start"]
            # 范围锚（new_a 是 (新起, 新止) 元组）：替换段必须**含 `-M` 尾**，
            # 否则刷成 `X.c:新起-新止-旧止`。单点锚行为不变（B11 前口径）。
            nb = None
            abs_e = r["cstart"] + r["end"]
            if isinstance(r["new_a"], tuple):
                na, nb = r["new_a"]
                mr = re.match(r"\s*-\s*(\d+)", r["cell"][r["end"]:r["end"] + 16])
                if not mr:
                    continue
                abs_e = r["cstart"] + r["end"] + mr.end()
                new_a = na
            else:
                new_a = r["new_a"]
            edits.append((i, l[abs_s:abs_e],
                          _ref_text(r["fname"], new_a, r["bare"],
                                    r["inferred"], nb),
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
    stats = {}
    lines, edits, skipped = plan(matrix, only_section, stats=stats)
    groups = {}
    for row, old_s, new_s, sym, api, kind, pos in edits:
        groups[(old_s, new_s)] = groups.get((old_s, new_s), 0) + 1
    kinds = {}
    for e in edits:
        kinds[e[5]] = kinds.get(e[5], 0) + 1
    scope = ("节 %s" % only_section) if only_section else "全矩阵"
    print("计划回刷（%s）：%d 处 / %d 组（%d 行）；分类：%s"
          % (scope, len(edits), len(groups), len({e[0] for e in edits}), kinds))
    print("全部锚分类（含放行/未判定/跳过；2026-12-09 返修："
          "「审计器不判」单列，不再冒充未漂移）：")
    for k, c in sorted(stats.items(), key=lambda kv: (-kv[1], kv[0])):
        print("   %-38s %d 处" % (k, c))
    print("跳过（fail-closed，需人工判断）：%d 处" % len(skipped))
    s_kinds = {}
    for s in skipped:
        s_kinds[s[2]] = s_kinds.get(s[2], 0) + 1
    for k, c in sorted(s_kinds.items(), key=lambda kv: -kv[1]):
        print("   %-38s %d 处" % (k, c))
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
