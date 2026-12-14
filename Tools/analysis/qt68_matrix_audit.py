#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Qt68 矩阵审计器（只读）：六项可复跑的自动核查。

用法：
    python3 -I Tools/analysis/qt68_matrix_audit.py [矩阵路径]
        [--check=ref|virtual|state|claim|shape|flip|all] [--strict]
    未知 `--check` 值 fail-closed（stderr 报错 + 退出码 2）：早先未知值不跑
    任何检查、只打印「合计 0」并 return 0 ⇒ `--check=refsync` 空跑假绿
    （2026-12-09 复核 B11-medium 实测修复）。

「实测」数字复算口径（2026-11-29 工作树矩阵；本文件所有计数均按此复现）：
    m = docs/XQt68_API对齐矩阵_20261111.md（当前工作树），cwd = 仓库根；
    A.read_rows_sectioned(m) + A._iter_refs(cell, ctx)，ctx 与 A.check_refs
    一致 = `## X<类>` 节，缺节回退行首类名。复算（两条独立命令，均已入库
    Tools/analysis，不再引用 /tmp）：
    python3 -I Tools/analysis/recount.py               # 一条命令复现下述全部实测数
    python3 -I Tools/analysis/qt68_matrix_refsync.py   # 干跑（plan() 口径），无 --apply
    带前置完整文件名裸引用 926 = 扩展名不同 634 + 相同 292；无前置完整名
    按节/行首类名推断 324；全矩阵裸引用 1250；撤销语境 244（refsync 干跑
    按自身扫描行口径报 R-撤销语境 236）。文件头与正文的 631/918/287/298/
    917/237/81/14 均为 HEAD/index 快照旧读数，勿再引用（矩阵为 MM：HEAD
    6272 行、index 7178 行、工作树 7593 行）。上述工作树数在 2026-11-29
    22:14 矩阵又改动后由 recount.py 重校正（635→634 / 291→292 / 327→324 /
    1253→1250），复算以 recount.py 输出为准。

六项检查：
  1) ref     —— **取证链行号漂移**：矩阵「X 对应」（映射列）与「依据/备注」两列引用的框架侧
                `X*.c/.h:行号` 是否仍指向所述符号；
                Qt 侧行号（q*.h）不查（Qt 源码不在本仓库变动）。
                **三种引用形态都扫**（2026-11-29 AD/AE-fix 终审后扩面；同日再补第三种）：
                  · 完整文件名：`XSlider.c:501-539`（按符号判漂移）；
                  · **裸 `.c:NNN` / `.h:NNN`**（矩阵惯例 `XSlider.c:501-539 …，注册 .c:943`）：
                    文件取同格内**最近一个完整文件名的同主干兄弟**（`XWidget.h:1534
                    + .c:8567` ⇒ `XWidget.c`；扩展名不同不再丢弃，2026-11-29 修：
                    旧口径 `cur.endswith(fname)` 把扩展名不同的 **634 处**整片丢掉
                    （口径：A.read_rows_sectioned + A._iter_refs(cell, ctx)，
                    cwd=仓库根、m 为当前工作树矩阵；带前置完整文件名的裸引用中
                    `cur.endswith('.'+ext)` 为假者；.c:634 + .h:0；不限可解析
                    X 文件——含 12 处前置为 q*.h；不排除撤销语境——旧读数 631
                    仅在 git index 快照复现）；——全矩阵带前置完整文件名的此类
                    裸引用 **926 处**（不同扩展名 634 + 相同 292，相同者 .c:284 +
                    .h:8），旧口径只见同扩展名的 292 处；另 **324 处**格内无前置
                    完整名、按 `## X<类>` 节/行首类名 ctx 推断；裸引用合计
                    **1250 处**）；格内还没完整文件名时按当前 `## X<类>` 节推断
                    （`XGraphicsEffect_boundingRectFor_base（.h:490 / .c:420）` ⇒
                    `XGraphicsEffect.h/.c`，**324 处**；带 `## X<类>` 节/行首类名
                    ctx 后 `None` **0 处**——早先「另 4 处无任何上下文」是未把
                    行首类名当 ctx 的旧读数，当前仅-section ctx 下为 21 处）；
                    两者都无从推断 ⇒ 列为**待人工**并计入（不静默丢）。**配对**
                    `X*.h:NNN；.c:NNN` 的 `.c` 半边按**所属函数块**校验（2026-11-29
                    修 B）：落在函数体/紧邻签名的文档块内放行，否则列待人工；
                    非配对裸引用是矩阵的「函数体内某行/调用点」代码位置，只做
                    **文件可解析 + 行号在界内**校验（按符号判会把
                    「函数体内某行」整片误报成漂移；实测 `XDialogButtonBox.c:1278`
                    位于 clear 体内 60 行处）；
                  · **节内裸 `h:NNN` / `c:NNN`**（无点，矩阵惯例 `XFileDialog_setViewMode`（h:218））：
                    文件按当前 `## X<类>` 节推断（`h:`→`X<类>.h`、`c:`→`X<类>.c`）。
                    早先只认前两种 ⇒ XFileDialog 一节 **71 处** `h:NNN`（X 列 68 +
                    依据列 3；其中 **64 个单点锚均在声明行**）**整片不解析**
                    ⇒ 审计报「0 组 / 0 处」的**假绿**（2026-11-29 实测；71 =
                    A._iter_refs 的 inferred 分支节内裸 h: 计数，64 单点锚用
                    A.decl_lines_ext(body, syms, allow_type=True) 验证 64/64
                    全命中声明行，备注 3 个均为范围锚；复算 recount.py 的
                    xfd_total/xfd_映射列/xfd_备注/xfd_decl_total）。全矩阵
                    节内裸 `h:`/`c:` 共 **437 处**（.h 373 + .c 64）。现：
                      – `h:` 按符号声明判漂移（含 `typedef enum/struct`、`#define` 形态，
                        枚举块与宏锚点不再漏检）；
                      – `c:` 若落在**该符号自己的函数体内**放行；直接跟在符号名后的
                        单行 `c:` 若落在**别的函数**里 ⇒ 按符号重钉到定义行（矩阵对
                        「函数体内某行」仍不逐行判，见上）。
     **整行无 `X*` 符号不再静默跳过**（2026-11-29 修 A）：X 列常写虚表槽/注册短语
     （`EXClass_Deinit`、`VXFocusFrame_deinit`、`EXWidget_SizeHint`、『无』）⇒
     旧 `check_refs` 在 `syms` 为空时直接 `continue`，实测至少 10 行 stale 从不进
     scan（:2474/:3560/:3561/:3690/:3692/:5743/:7256/:7336/:7365/:7366）。现按
     **节内类名 + 邻近标识符 + 虚表槽短语 + 行内文件名主干**推断候选
     （`infer_row_symbols`），候选在目标文件里有声明且唯一才放行；推断不出/不唯一
     ⇒ 逐锚列待人工并计数，**不静默丢**。
     **protected 表 X 对应在 c[2]**（2026-11-29 修 C）：`| 类 | Qt API | X 对应 | 说明 |`
     表早先只取 c[1]/c[3] ⇒ X 列整列丢失；现首列是 X 类名且 c[1] 无 X 符号、c[2] 有
     ⇒ 用 c[2] 当 X 对应（refsync 同判据扫 ci=2）。
     **放行判据（2026-11-29 修假绿的关键）**：±3/±4 行窗口内必须出现**该锚点的
     具体符号**——不是「任一 X 符号」。早先符号集含类型名（`XVector`/`XImage`/
     `XFont`/`XWizard`），相邻注释一提类型名就吞掉真漂移：实测 7 处假绿
     （`:6353` `XMessageBox_buttons` h:441 真 446、`:6368` h:513 真 518、`:6386`
     h:575 真 580、`:6387` h:584 真 589、`:6394` h:615 真 620、`:7302`
     `XFontComboBox_currentFamily` h:237 真 262、`:6782` `XWizard.h:710` 真 720）
     ⇒ `ref_symbol` 解析「紧邻标识符 → 本格已声明者 → X 列非类型符号 → X 列全部」
     并**剔除类型名**（`is_type_name`）；注释行分支同判据。
     **重载/多符号行按行内具体符号解析（2026-12-06 修 L4320 误报，`ref_symbol`
     步骤 ②b）**：48 字符紧邻窗装不下**长签名**符号——`XTextDocument_findRegex
     FromCursor(self, pattern, const XTDTextCursor*, flags)`（XTextDocument.h:2814）
     符号本体距锚 ~80 字符 ⇒ ② 落空、③ 只剩行首符号 `XTextDocument_find`
     （真 2705）⇒ 事实正确的锚（2814 = findRegexFromCursor 声明行）被误判成
     find 的漂移（实测唯一 1 组）。修法：锚点前**同一子句**（。；| 界）里的
     X 符号 + 节类名补全的裸方法名候选，**逐个验证**——声明行（.h）/定义块
     （.c）盖中锚行才采纳。「行号盖中才放行」的验证式解析，不是「任一符号
     放行」，不重开 2026-11-29 那个假绿口子（它输在不验行号，这里恰以盖中为
     唯一放行据）。推断行（修 A）不走 ②b；`qt68_matrix_refsync.py` 经缺省
     参数保持原判据。自检：`python3 -I Tools/analysis/qt68_audit_ref_selftest.py`。
     **撤销语境不判**：`〔…复核：旧引 h:267（…）已订正〕`、`旧「…X.c:5716…」作废`
     里的行号是历史记录，按现符号重钉会篡改复核台账 ⇒ `ref_revoked` 整段跳过
    （口径：A.ref_revoked(cell, start) 对 A.read_rows_sectioned + A._iter_refs
    全量锚逐锚判定，按函数自身判据、不额外限定可解析 X 文件：全矩阵撤销语境
    **244 处** = 完整 22 + 裸 84 + 节内 138；限有 X 符号行 239、限 X 列有符号
    225。旧口径已扫描行当前为 239 处（非旧读数 237）；refsync 干跑按自身
    扫描行口径报 R-撤销语境 **236 处**（当前复跑，无 --apply；旧读数
    「81 处里 14 处」不再复现）。符号解析同时认「裸方法名 +
     当前节类名」形式（`发射点 beginResetModel，h:1375`），并把锚点所在**格内**
     出现的辅助/构造宏符号纳入候选（`XOffscreenSurface_create()`（h:93））。
     **范围锚（`:NNN-MMM`）按起始符号校验**（2026-11-29 补函数锚，闭「范围锚不判」盲区）：
       · **端点硬校验（所有范围锚，含裸 `.c:N-M`）**：`start <= end` 且终点在文件行数内，
         不满足即列待人工（倒序区间实测 6 处，如 `XToolButton.c:781-752`、
         `XMenu.c:976-960`、`XComboBox.c:4645-3641`）；
       · **函数范围锚**（`符号（X.c:NNN-MMM）`、符号在该 **.c** 内有定义）：起点须在
         定义行 / 函数体内 / 定义前的文档块首行，漂移即报新锚「定义块起-止」
         （实测 `XMenuBar_clear` .c:955 真 1328-1389、`XTextDocument_toRawText`
         .c:1354 真 1443-1453）；起点在函数内但终点越过右花括号 ⇒ 待人工；
       · **类型范围锚**（枚举/结构体/别名块）以声明行或文档块首行为准，起点漂移即
         报告（实测 `XAbstractItemViewSelectionMode` h:53-60 真 63-70、`SelectionBehavior`
         h:65-70 真 75-80）；**终点必须落在该类型块内**（2026-11-29 修 D：早先只保证
         `b>=a` 且 `b<=文件行数` ⇒ 终点漂到块外也放行；越界列待人工）；注释段锚只在
         文档块内放行；
       · 代码段锚（`，X.c:NNN-MMM`，2026-11-30 补归属诊断）：若 Qt API 描述里
         有**唯一**方法名、且 `<文件主干>_<方法名>` 就是同行 X 列唯一符号、
         该符号在本 .c 有定义/类型声明 ⇒ 诊断 N-M 是否落在该符号函数/类型块内。
         **这是提示级诊断、不计入 total/不影响 EXIT**：当前工作树 C 源大量
         未提交重构、矩阵锚按 index 书写，严格判会命中数百处「引用一段代码」
         的正常锚（大面积误报）。门禁级真错位（探测清单 10 条，如 :7220
         `XComboBox.c:4893-4921` 实落 applyItemIconLocal/setItemIcon、真定义
         5352-5381；XToolButton 六处落 `toolbutton_mirrorFromAction`）已按工作树
         真实符号重钉在矩阵文本里；这里只逐条打印登记、给成因。解析不到目标
         符号者维持原端点硬校验、完全不诊断（不新增任何计数）；
       · `.h` 的多声明区间、符号只在本文件有原型/宏 ⇒ 不按符号判（只受端点硬校验）；
       · 无法解析起始符号（X 符号在本文件无声明）⇒ 列待人工，**不静默跳过**。
  2) virtual —— **虚函数面缺口**：Qt 侧声明为 `virtual`、而 X 侧对应入口**不在 XVTABLE 虚表**
                ⇒ 派生类无法按 Qt 方式覆写（能力面缺口）。
  3) state   —— **仅状态承载**：矩阵记「一致/映射」的 setter 写入的字段，在**本类文件内**只被 getter 读、
                无其它消费端 ⇒ 该 API 的状态无任何效果。
  4) claim   —— **假笔记**：依据**声称**有消费端（「承载/真消费/消费端」），但对应字段实际只被存取
                ⇒ 笔记与实现不符。**定性必须查 Qt**：实战（2026-11-21）`XCompleter::setWrapAround`
                的旧注写「环绕由消费方导航层承载」，实际 X 只存取——而 **Qt 6.8 自己也只存取**
                （qcompleter.h:85-86 + :1683）⇒ 笔记假但**不是缺口**（X 与 Qt 同款）。
  5) shape   —— **形状差异不得记映射**（2026-11-25 用户税则）：附录明细里分类=「映射」的行，
                备注必须写明**行为层面差距**（仅状态承载/消费端未接线/有界子集/不可达）；
                一条差距措辞都没有 ⇒ 该行只可能是**形状差异**（两段式构造/_2/_base/出参/
                借用/信号令牌/类型窄化/重载合并/模板/默认参数）⇒ 报红，提示应记「一致」。
                备注含 `〔…形状差异…〕` 标记的行跳过（显式登记「形状差异计一致」）。
  6) flip    —— **防误翻（flip-guard，2026-11-26 F 批新增；2026-11-29 AD/AE-fix 扩表）**：与 5) 反向——扫
                **分类=「一致」**的附录明细行，备注里若仍写着**行为差距措辞**（无正则重载/无 role 维度/
                容量 N 条/表满丢弃/只给首字节/分支未建/未派发/仅状态承载/未接线/未回读/**有界差异/
                有界子集/超集/映射维持/保持映射/仍记映射/残余/登记残余/登记差异/已登记的有意差异/
                与 Qt 差异/未接/子集/缺口/不可达/无消费端/仅回读/未落地/近似/简化**），提示人工复核。
                背景：5) 与 `qt68_matrix_verify.py` ⑦ 只扫「映射」行 ⇒ 抓不到「把有行为差距的行
                误翻成一致」（H 批 7 行即如此漏出，靠终审人工抽回；2026-11-29 AD-fix 终审又抓出
                13 行「一致」备注自述有界差异/超集/未接）。本闸**提示级**：命中不影响退出码；
                `--strict` 时才计入（EXIT 1）。
                〔2026-11-29 AF-fix〕再补「残余/登记残余/登记差异/已登记的有意差异/与 Qt 差异」——
                这五类措辞是同一形状的另一批自述差距（终审在本轮 60 行里大量出现），
                命中仍须人工判「现行差距（应改映射）vs 旧叙述（删旧句）」。

设计约定（踩过的坑，勿改）：
  * Qt 头索引：**跳过前置声明**（`class X;`）、**忽略 `Q_*_EXPORT` 宏**、**文件名同名者优先**
    （否则会被 `qabstractitemdelegate.h` 里对 QAbstractItemModel 的前置声明劫持）。
  * 字段名**跨类重名**（如 `m_openExternalLinks` 在 XLabel 与 XTextControl 各有一份）⇒ 状态检查
    必须**限定在 setter 所在文件内**。
  * 虚表槽名多为首字母大写（`EXAbstractItemModel_Flags`）⇒ 比对须**大小写无关**。
  * 跨文件的消费端会让「状态检查」假阳（如 XDialog 读 XPushButton 的 `m_autoDefault`）⇒
    状态检查报出的候选**必须人工跨文件复核**再定性。

输出：每项一节，末尾给统计与「人工复核清单」。**只读**：不改任何文件。
退出码：0 = 未发现问题（仅提示）；1 = 有待人工复核项。
  〔2026-11-29〕ref 的**待人工**与漂移组数**一起计入**「合计待人工复核项」并令
  EXIT=1（早先只回漂移组数 ⇒ 5 处范围锚待人工打印了但计数仍 0、退出码 0，属假绿）。
"""
import os
import re
import subprocess
import sys
import collections

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
QT = "/home/xinyue/Qt-src/6.8.3/Src/qtbase/src"
SRC_DIRS = ["Src", "Drive", "HighSpeedFilter"]

# 2026-11-21 state-only / claim 全量复核登记。
#
# 背景：这两个检查天然是「候选清单」，靠人工跨文件复核定性。审计器只扫
# setter 所在文件，天然漏掉三类真消费端：① 子类文件（m_correctionMode 在
# XSpinBox.c）；② 同文件跨函数（m_selectionBehavior 在 XTabBar_removeTab）；
# ③ 调用链转推（m_useDesignMetrics 写进 option 再转推布局器）。另有大量
# 「Qt 自己也不消费 / 平台专有 / 类型不映射」的不可达项。
#
# 本登记表把逐条复核结论固化，让已复核项从「待人工复核」降级为「已复核」。
# 防漂移口径（复验器铁律）：
#   - kind="cross"：必须给出 (文件, 宿主函数)，审计时**在函数体内实测该字段
#     仍在被读**；消费端被删/改名 ⇒ 登记失效并报出（不静默掩盖真缺口）。
#   - 其它 kind：给出 Qt 原文/类型缺口证据，纯说明性登记。
# 每条登记在矩阵依据栏另有 `〔state-only 2026-11-21〕` 注记（文档侧取证）。
STATE_MARKER = "〔state-only 2026-11-21〕"

# key = (setter 函数名, 字段名)
# value = {"kind": ..., "why": ..., "consumers": [(rel_path, host_func), ...]}
STATE_REGISTRY = {
    # ---- 跨文件 / 跨函数真消费（setter 非死属性） ----
    # 下面两条是「跨文件经公开 getter 消费」：审计器只在本类文件内扫 setters 字段
    # 读点，看不到另一文件里的 getter 调用 ⇒ 按 documented 登记（证据在 why）。
    ("XTextDocument_setSubScriptBaseline", "m_subScriptBaseline"): {
        "kind": "documented",
        "why": "跨文件经公开 getter 消费：XTextDocumentLayout.c 的 xtdl_drawRow:1099 调 "
               "XTextDocument_subScriptBaseline(doc)，按 height*sub/100 下移（qtextlayout.cpp:2746-2750）"
               "⇒ 非死属性，claim 审计跨文件假阳"},
    ("XTextDocument_setBaselineOffset", "m_baselineOffset"): {
        "kind": "documented",
        "why": "跨文件经公开 getter 消费：XTextDocumentLayout.c 的 xtdl_drawRow:1100 调 "
               "XTextDocument_baselineOffset(doc)，baseOffPct 参与 drawBase 上移（qtextlayout.cpp:2741-2755）"
               "⇒ 非死属性，claim 审计跨文件假阳"},
    ("XWidget_setStyle", "m_styleSet"): {
        "kind": "cross", "why": "Qt WA_SetStyle：app 换样式据此跳过显式设样式的控件",
        "consumers": [("Src/XGui/Application/XApplication.c", "xapp_deliverStyleChange")]},
    ("XAbstractSpinBox_setCorrectionMode", "m_correctionMode"): {
        "kind": "cross", "why": "Qt qabstractspinbox.cpp:1903 interpret 纠正路径",
        "consumers": [("Src/XGui/Widget/XSpinBox.c", "VXSpinBox_interpret")]},
    ("XAbstractSpinBox_setWrapping", "m_wrapping"): {
        "kind": "cross", "why": "Qt stepEnabled/bound 越界折回",
        "consumers": [("Src/XGui/Widget/XSpinBox.c", "VXSpinBox_stepBy"),
                      ("Src/XGui/Widget/XSpinBox.c", "VXSpinBox_stepEnabled")]},
    ("XAbstractSpinBox_setKeyboardTracking", "m_keyboardTracking"): {
        "kind": "cross", "why": "Qt qabstractspinbox.cpp:1518 editorTextChanged",
        "consumers": [("Src/XGui/Widget/XSpinBox.c", "spinbox_onTextChanged")]},
    ("XTextEdit_setCursorWidth", "m_cursorWidth"): {
        "kind": "cross", "why": "Qt qwidgettextcontrol.cpp:2469 光标矩形宽度",
        "consumers": [("Src/XGui/Text/XTextControl.c", "XTextControl_cursorRectAt")]},
    ("XTextEdit_setAlignment", "m_alignment"): {
        "kind": "cross", "why": "Qt qtextedit.cpp:750 块级对齐 + relayout",
        "consumers": [("Src/XGui/Text/XTextControl.c", "XTextControl_setAlignment")]},
    ("XTextDocument_setDefaultCursorMoveStyle", "m_defaultCursorMoveStyle"): {
        "kind": "cross", "why": "2026-11-21 根修：Qt qtextcursor.cpp:386/509 LTR 选区折叠亦受此风格影响（探针 Logical=1/Visual=3）",
        "consumers": [("Src/XGui/Text/XTextCursor.c", "XTextCursor_movePosition")]},
    ("XAbstractItemView_setAlternatingRowColors", "m_alternatingRowColors"): {
        "kind": "cross", "why": "2026-11-21 根修：可见行奇偶交替底色",
        "consumers": [("Src/XGui/Widget/XListView.c", "VXListView_paintEvent"),
                      ("Src/XGui/Widget/XTableView.c", "VXTableView_paintEvent"),
                      ("Src/XGui/Widget/XTreeView.c", "VXTreeView_paintEvent")]},
    ("XTabBar_setSelectionBehaviorOnRemove", "m_selectionBehavior"): {
        "kind": "cross", "why": "Qt qtabbar.cpp:1049 removeTab 三分支（同文件跨函数，审计器漏判）",
        "consumers": [("Src/XGui/Widget/XTabBar.c", "XTabBar_removeTab")]},
    ("XTabWidget_setTabsClosable", "m_tabsClosable"): {
        "kind": "cross", "why": "Qt tabsClosable 直接读 tabBar；X setter 转发 XTabBar_setTabsClosable（真实副作用）",
        "consumers": [("Src/XGui/Widget/XTabBar.c", "xtabbar_syncCloseButtons")]},

    # ---- Qt 同款 / 字段忠实存取（非缺口） ----
    ("XDateTimeEdit_setTimeZone", "m_timeSpec"): {
        "kind": "qt-same",
        "why": "Qt 无独立 int spec（timeSpec()=timeZone.timeSpec()）；m_timeSpec 是规格镜像，真消费在 m_timeZone（'t' 显示段）。行为层「换时区重表达整值」是已登记不可达（XDateTime 仅墙上钟）"},
    ("XTableWidget_setSortingEnabled", "m_headerSortEnabled"): {
        "kind": "documented",
        "why": "冗余镜像无读点；真消费在 m_base.m_sortingEnabled（setter 双写，P0-76），查询/排序门闸均正常"},
    ("XTextDocument_setUseDesignMetrics", "m_useDesignMetrics"): {
        "kind": "documented",
        "why": "2026-11-21 已闭合：写 m_textOption + 转推布局器 + documentChanged（XTextDocument.c:7363/7370-7371）"},

    # ---- 类型不映射 / 平台专有 / 范围外（不可达，非可修缺口） ----
    ("XCalendarWidget_setHeaderTextFormat", "m_headerTextFormat"): {
        "kind": "unreachable",
        "why": "Qt 真实消费 QCalendarModel::formatForCell 的 format.merge(m_headerFormat)（字体/前景/背景/sizeHint）；X 的 int 位无法承载 QTextCharFormat，无 bit→视觉语义，须改公共签名 ⇒ 范围外"},
    ("XCalendarWidget_setWeekdayTextFormat", "m_weekdayTextFormat"): {
        "kind": "unreachable",
        "why": "Qt 按 Qt::DayOfWeek 键存 m_dayFormats 逐日 merge；X 签名 setWeekdayTextFormat(int) 连星期键都没有，不可达 ⇒ 范围外"},
    ("XTextDocument_setDocumentMargin", "m_documentMargin"): {
        "kind": "unreachable",
        "why": "Qt 消费根 frame 的 frameFormat.setMargin + HTML 导出；X 的 XTextFrame 无 frameFormat，XTextDocumentLayout 只有 print 页边距（不同概念，不可混用）⇒ 属性承载"},
    ("XItemDelegate_setItemEditorFactory", "m_itemEditorFactory"): {
        "kind": "unreachable",
        "why": "Qt QItemDelegate::createEditor 读工厂建编辑器；X 框架无 XItemEditorFactory 类型，createEditor 恒走内嵌行编辑器（头文件已明示）⇒ 有界差异"},
    ("XMenu_setPlatformMenu", "m_platformMenu"): {
        "kind": "unreachable",
        "why": "Qt QPlatformMenu 原生菜单后端（平台主题创建）；XGui 无对应抽象，void* 仅不透明登记 ⇒ 平台抽象不可达"},
    ("XMenu_setAsDockMenu", "m_platformMenu"): {
        "kind": "unreachable",
        "why": "Qt 原文在 #if Q_OS_MACOS（qmenu_mac.mm:55 dynamic_cast QCocoaMenu），Linux 构建无此函数；X 写哨兵仅记录调用 ⇒ macOS 专有范围外"},
    ("XInputDialog_setDoubleStep", "m_doubleStep"): {
        "kind": "unreachable",
        "why": "Qt QDoubleSpinBox::setSingleStep；X 框架无 XDoubleSpinBox（DoubleInput 用行编辑，XSpinBox 仅 int），无法兑现步进 ⇒ 有界差异"},
    ("XFileDialog_setIconProvider", "m_iconProvider"): {
        "kind": "unreachable",
        "why": "Qt 经 QFileSystemModel::icon(QFileInfo) 喂 DecorationRole；X 无 QAbstractFileIconProvider 对应物，图标走固定标准位图（itemDelegate/proxyModel 不同族，有装配消费）⇒ 类型不映射"},
}


# ---------------------------------------------------------------- Qt 侧索引
def build_qt_index():
    idx, fallback = {}, {}
    for root, dirs, files in os.walk(QT):
        for f in files:
            if not (f.startswith("q") and f.endswith(".h")):
                continue
            p = os.path.join(root, f)
            try:
                head = open(p, encoding="utf-8", errors="replace").read()
            except OSError:
                continue
            for m in re.finditer(r"^\s*class\s+(?:Q_[A-Z]+_EXPORT\s+)?(Q\w+)\b[^;]*$", head, re.M):
                name = m.group(1)
                if f == name.lower() + ".h":
                    idx[name] = p
                else:
                    fallback.setdefault(name, p)
    return idx, fallback


QT_IDX, QT_FALLBACK = build_qt_index()
_QT_DECL = {}


def qt_decl(cls, meth):
    """→ (is_virtual|None, 行号|None)"""
    key = (cls, meth)
    if key in _QT_DECL:
        return _QT_DECL[key]
    p = QT_IDX.get(cls) or QT_FALLBACK.get(cls)
    if not p:
        _QT_DECL[key] = (None, None)
        return _QT_DECL[key]
    body = open(p, encoding="utf-8", errors="replace").read().split("\n")
    virt = ln = None
    for i, line in enumerate(body):
        if not re.search(r"\b%s\s*\(" % re.escape(meth), line):
            continue
        s = line.strip()
        if s.startswith("*") or s.startswith("//") or "Q_SIGNALS" in line or "signals:" in line:
            continue
        if re.search(r"\b%s\s*\([^;{]*\)\s*(const)?\s*(noexcept)?\s*(=\s*0)?\s*(override)?\s*;" % re.escape(meth), line):
            ln, virt = i + 1, ("virtual" in line)
            break
    _QT_DECL[key] = (virt, ln)
    return _QT_DECL[key]


# ---------------------------------------------------------------- 框架侧
_XV = {}


def x_vtable_slots(cls):
    if cls in _XV:
        return _XV[cls]
    hit = subprocess.run(["rg", "-l", "--no-messages", r"EX%s_\w+" % re.escape(cls[1:]), "Src"],
                         capture_output=True, text=True)
    slots = set()
    for f in hit.stdout.split("\n"):
        if not f.strip():
            continue
        body = open(f, encoding="utf-8", errors="replace").read()
        for m in re.finditer(r"\bEX%s_(\w+)" % re.escape(cls[1:]), body):
            slots.add(m.group(1).lower())
    _XV[cls] = slots
    return slots


def read_rows(matrix):
    """→ [(QtAPI, X对应, 依据)]"""
    lines = open(matrix, encoding="utf-8").read().split("\n")
    try:
        a0 = next(i for i, l in enumerate(lines) if l.startswith("## 附录·object"))
    except StopIteration:
        a0 = 0
    rows = []
    for l in lines[a0:]:
        if not l.startswith("|"):
            continue
        c = [x.strip().strip("*") for x in l.strip().strip("|").split("|")]
        if len(c) < 4 or c[0].strip() == "类":
            continue
        if c[1].strip() in ("一致", "映射", "未实现", "偏差", "范围外", "X独有"):
            continue
        rows.append((c[0], c[1], c[3]))
    return rows


def read_rows_sectioned(matrix):
    """→ [(矩阵行号, 节名, QtAPI, X对应, 依据)]；节名 = 最近的 `## X<类>` 标题。

    只给 ① ref 用：节内裸 `h:NNN` / `c:NNN` 必须知道「当前是哪个类」才能
    推断文件名（`h:` → `X<类>.h`）。早先 `check_refs` 用 `read_rows`（不带
    节上下文）⇒ XFileDialog 一节的 **71 处** `h:NNN`（X 列 68 + 依据列 3；
    其中 64 个单点锚均在声明行）全被跳过 ⇒ 「0 组 / 0 处」
    假绿（2026-11-29）。行号用于「逐条改锚」时定位（2026-11-29 补）：
    同一节里 `h:512` 可能出现在两行、目标不同，只按锚串搜索会改错行。
    """
    lines = open(matrix, encoding="utf-8").read().split("\n")
    try:
        a0 = next(i for i, l in enumerate(lines) if l.startswith("## 附录·object"))
    except StopIteration:
        a0 = 0
    rows, section = [], None
    for i in range(a0, len(lines)):
        l = lines[i]
        m = re.match(r"^## (X[A-Za-z0-9_]+)\b", l)
        if m and not l.startswith("## 附录"):
            section = m.group(1)
            continue
        if l.startswith("## "):
            section = None            # 族标题/非类标题 ⇒ 清上下文
            continue
        if not l.startswith("|"):
            continue
        c = [x.strip().strip("*") for x in l.strip().strip("|").split("|")]
        if len(c) < 4 or c[0].strip() == "类":
            continue
        if c[1].strip() in ("一致", "映射", "未实现", "偏差", "范围外", "X独有"):
            continue
        # 「附：Qt protected 钩子」表是 `| 类 | Qt API | X 对应 | 说明 |`
        # （2026-11-29 修）：X 对应在 **c[2]**，早先只取 c[1]/c[3] ⇒ 该表
        # 9 行（另 1 行 X 独有）的 X 列引用整列丢失。判据：首列是 X 类名、
        # c[1] 无 X 符号而 c[2] 有（普通明细行 c[1] 就是 X 对应）。
        xcol = c[1]
        if (re.fullmatch(r"X[A-Za-z0-9_]+", c[0].strip())
                and not x_symbols(c[1]) and x_symbols(c[2])):
            xcol = c[2]
        rows.append((i + 1, section, c[0], xcol, c[3]))
    return rows


def api_method(api):
    m = re.search(r"\b([A-Za-z_]\w*)\s*\(", api)
    if not m:
        return None
    if m.group(1) in ("if", "for", "while", "return", "sizeof"):
        return None
    return m.group(1)


def x_entry(xmap):
    m = re.search(r"\b(X[A-Za-z0-9_]*?)\s*\(", xmap)
    return m.group(1) if m else None


# ---------------------------------------------------------------- 检查 1：行号漂移
_FULL_REF_RE = re.compile(r"([A-Za-z0-9_]+\.(?:c|h))\s*:\s*(\d+)")
_BARE_REF_RE = re.compile(r"(?<![A-Za-z0-9_])\.(c|h)\s*:\s*(\d+)")
_SECTION_REF_RE = re.compile(r"(?<![A-Za-z0-9_.])(c|h)\s*:\s*(\d+)")


def _iter_refs(text, section=None):
    """遍历一格文本里的框架侧行号引用 → [(起, 止, 文件名, 行号, 是否裸, 是否节内)].

    三种形态（见文件头 1)）：
      · 完整文件名 `XSlider.c:501`；
      · **裸 `.c:501` / `.h:501`** —— 文件取同格内**最近一个**完整文件名的
        **同目录同主干**（`XWidget.h:1534 + .c:8567` ⇒ `XWidget.c`）；格内
        还没有完整文件名时按当前 `## X<类>` 节推断为 `X<类>.c/.h`
        （`XGraphicsEffect_boundingRectFor_base（.h:490 / .c:420）`）。
        两者都没有 ⇒ 文件名返回 **None**（调用方列入「待人工」，不静默丢）。
      · **节内裸 `h:501` / `c:501`**（无点） —— 文件按当前 `## X<类>` 节
        推断为 `X<类>.h` / `X<类>.c`（XFileDialog 等节的矩阵惯例）。
    裸引用落在完整引用内部（`XSlider.c:501` 的 `.c:501`）时不重复计。
    2026-11-29 修：早先裸 `.c:` 只接受「与当前文件名扩展名一致」（`cur.
    endswith(".c")`），而 `X*.h:NNN；.c:NNN` 是矩阵最常见写法 ⇒ `.c:NNN`
    整片被丢（当前工作树实测 **634 处**，口径同文件头 :16：带前置完整名、
    扩展名不同、A._iter_refs，不排除撤销语境；旧读数 917 系快照）；格内
    无完整文件名的 `（.h:490 / .c:420）` 同样被丢（当前 **324 处**，口径同
    :16-17：按节/行首类名 ctx 推断；旧读数 298 系快照）。两处数与文件头
    :16-17 同源，复算以 `python3 -I Tools/analysis/recount.py` 为准，勿再
    出现 631/917/298 三个旧读数。
    """
    items, taken = [], []
    for m in _FULL_REF_RE.finditer(text):
        items.append((m.start(), m.end(), m.group(1), int(m.group(2)), False, False))
        taken.append((m.start(), m.end()))
    for m in _BARE_REF_RE.finditer(text):
        if any(a <= m.start() < b for a, b in taken):
            continue                      # 完整引用的后半段，别重复计
        items.append((m.start(), m.end(), "." + m.group(1), int(m.group(2)),
                      True, False))
        taken.append((m.start(), m.end()))
    if section:
        for m in _SECTION_REF_RE.finditer(text):
            if any(a <= m.start() < b for a, b in taken):
                continue                  # `qfiledialog.h:30` / `.h:30` 的尾部
            items.append((m.start(), m.end(),
                          "%s.%s" % (section, m.group(1)), int(m.group(2)),
                          False, True))
    items.sort(key=lambda t: t[0])
    cur = None
    for start, end, fname, line, bare, inferred in items:
        if bare:
            base = cur
            if base is None and section:
                base = section + ".h"     # 只借主干；扩展名由裸引用给出
            if base is None:
                yield start, end, None, line, bare, inferred
                continue
            root = base.rsplit(".", 1)[0] if "." in base else base
            fname = root + fname
        elif not inferred:
            cur = fname
        yield start, end, fname, line, bare, inferred


def build_file_index():
    """按**文件名**索引框架侧源码 ⇒ {basename: 绝对路径}。

    教训（2026-11-21）：早先按「文件里含该字符串」定位源文件（`rg -l
    "XTabBar.h"`），命中的是**只是提到该文件名的别的文件** ⇒ 拿到的行号
    相对**错文件** ⇒ 映射全假（实测「XTabBar.h:261 → XTabBar.h:4131」，
    而 XTabBar.h 只有 716 行）⇒ 721 组「漂移」大半是噪声。
    ⇒ 改为按文件名精确索引；同名文件取第一个（框架内同名极少）。
    """
    idx = {}
    for d in SRC_DIRS:
        for root, _dirs, files in os.walk(d):
            for f in files:
                if f.endswith((".c", ".h")) and f not in idx:
                    idx[f] = os.path.join(root, f)
    return idx


_FUNC_RANGES = {}


def _func_ranges(path, lines):
    """→ [(起行, 止行)]（1-based，含定义行）：文件里各函数体的行区间（朴素花括号配平）。

    用途：矩阵大量引用「函数体内某一行」（`XListView.c:300` 的判定行、
    `XTreeView.c:1555` 的消费点、`XTextDocument.c:12808` 的输出分支），
    这类引用**本就不该指向符号声明行** ⇒ 按「在函数体内」放行（文件头 1) 的口径）。
    结构体/枚举体不匹配（正则要求签名后跟 `(`），故「引到结构体字段」仍会被
    判漂移（实测 `XTextDocument.h:686` 曾是结构体字段行、真声明在 :1383）。
    """
    if path in _FUNC_RANGES:
        return _FUNC_RANGES[path]
    text = strip_comments_strings("\n".join(lines))
    out = []
    for m in re.finditer(
            r"\n[A-Za-z_][\w \t\*]*?\b([A-Za-z_]\w*)\s*\([^;{}]*\)\s*\n?\{", text):
        start = m.end()
        depth, i = 1, start
        while i < len(text) and depth > 0:
            if text[i] == "{":
                depth += 1
            elif text[i] == "}":
                depth -= 1
            i += 1
        out.append((text[:m.start()].count("\n") + 1,
                    text[:i].count("\n") + 1))
    _FUNC_RANGES[path] = out
    return out


def def_ranges(path, body):
    """→ {符号名: [(函数起, 函数止)]}（签名行上出现 `V?X…(` 的函数区间）。

    2026-11-29 修：`_func_ranges` 的起点可能比签名早一行；且静态虚槽写成
    `static void VXFocusFrame_deinit(...)` 时 `\\bX` 在 `VX` 里不命中 ⇒
    在区间头几行按「行首返回类型 + V?X 符号(」取签名行（旧口径对绝大多数
    函数返回 None，B 的 `.c` 函数块校验会整片落空）。
    """
    out = collections.defaultdict(list)
    # `_func_ranges` 的起点可能比签名早一行（`\n` 匹配），而静态虚槽常写成
    # `static void VXFocusFrame_deinit(...)`（`\bX` 在 `VX` 里不命中）⇒
    # 在区间头几行里按「行首返回类型 + V?X 符号(」取签名行。
    sig_re = re.compile(
        r"^[ \t]*(?:static\s+|inline\s+|extern\s+|XCLASS_\w+\s+)*"
        r"(?:[A-Za-z_]\w*\s*\*?\s+)*([V]?X[A-Za-z0-9_]+)\s*\(")
    for s, e in _func_ranges(path, body):
        for k in range(max(0, s - 1), min(len(body), s + 6)):
            ln = body[k]
            if ln.lstrip().startswith(("/*", "*", "//")):
                continue
            m = sig_re.match(ln)
            if m:
                out[m.group(1)].append((k + 1, e))
                break
    return out


def func_body_range(path, body, sym):
    """`sym` 在该文件里的**定义块** → (签名行, 右花括号行)；没有定义返回 None。

    与 `_func_ranges` 的区别（2026-11-29 为范围锚校验新增）：
      · **签名行取真正的定义行**（`_func_ranges` 的 `\\n` 匹配让起点比签名早
        一行；本函数按行首锚定，`body[s-1]` 就是签名）；
      · **只认定义、不认调用**：行首须是「返回类型 + 符号（」，且配对括号后
        （跳过限定符）须接 `{`；调用行 `XWidget_setSizeHint(self);` 后面是
        `;` ⇒ 不算定义（实测按「任意出现」会把调用的宿主函数当成目标函数）。
    矩阵范围锚（`符号（X.c:NNN-MMM）`）按它判「起点是否还在该函数内」；
    声明（原型/宏）不在本函数管辖内，调用方另判。
    """
    text = strip_comments_strings("\n".join(body))
    pat = re.compile(
        r"(?m)^[ \t]*(?:static\s+|inline\s+|extern\s+|XCLASS_\w+\s+)*"
        r"(?:[A-Za-z_]\w*\s*\*?\s+)*%s\s*\(" % re.escape(sym))
    for m in pat.finditer(text):
        # 行首前缀里出现控制关键字 ⇒ 是 `if (XFoo(...)) {` 这类调用，不是定义。
        head = text[text.rfind("\n", 0, m.start()) + 1:m.start()]
        if re.search(r"\b(if|for|while|switch|return|else|do)\b", head):
            continue
        j, depth = m.end() - 1, 0
        while j < len(text):
            if text[j] == "(":
                depth += 1
            elif text[j] == ")":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        if depth:
            continue
        lb = text.find("{", j + 1, j + 300)
        semi = text.find(";", j + 1, j + 300)
        if lb < 0 or (0 <= semi < lb):
            continue                       # 原型（`);`）或宏体（无 `{`）
        # `)` 与 `{` 之间只允许限定符（`const`/`noexcept`/`override`/宏）：
        # `if (XFoo(x)) {` 这里还有 `)` ⇒ 不是定义。
        if not re.fullmatch(r"[\s\w]*", text[j + 1:lb]):
            continue
        d, e = 1, lb + 1
        while e < len(text) and d > 0:
            if text[e] == "{":
                d += 1
            elif text[e] == "}":
                d -= 1
            e += 1
        return (text[:m.start()].count("\n") + 1,
                text[:e].count("\n") + 1)
    return None


def decl_lines(body, sym, allow_type):
    """符号在文件里的**声明行**（1-based）。

    `allow_type=True` 时把 `typedef enum/struct/union <sym>` 与
    `#define <sym>` 也算声明（矩阵常用 `h:NNN` 指枚举块 / 宏：
    `XFileDialogViewMode`、`XFileDialog_create_2`）。2026-11-29 补。

    **两道噪声闸**（2026-11-29 补，修「具体符号」判据时实测踩到）：
      · **注释行不算声明**：头文件文档常写「`XMessageBox_standardIcon(int)`」
        ⇒ 早先把文档行当声明，漂移目标被钉到 :191（真 :620）；
      · **别的宏体不算声明**：`#define XAbstractButton_create(...)
        XAbstractButton_create_ex(...)` 里的 `create_ex(` 是**使用**不是声明
        ⇒ 早先把宏行算成 create_ex 的声明（:140，真 :151）。只认
        `#define <sym>` 本身（且仅 `allow_type=True` 时）。
    """
    pats = [r"\b%s\s*\(" % re.escape(sym)]
    if allow_type:
        pats += [r"\b(?:typedef\s+)?(?:enum|struct|union)\s+%s\b"
                 % re.escape(sym)]
    out = []
    for i, ln in enumerate(body):
        s = ln.lstrip()
        if s.startswith("#"):
            if allow_type and re.match(
                    r"^\s*#\s*define\s+%s\b" % re.escape(sym), ln):
                out.append(i + 1)
            continue                       # 别的预处理行：宏体使用，不是声明
        if s.startswith(("/*", "*", "//")):
            continue                       # 注释行：文档提及，不是声明
        if any(re.search(p, ln) for p in pats):
            out.append(i + 1)
    return out


# ---------------------------------------------------------------- 类型名 / 引用语境
_TYPE_INDEX = None


def build_type_index():
    """X 侧**类型名**集合（结构体/联合/枚举/类/typedef 别名/函数指针 typedef）。

    为什么需要：矩阵 X 列常写「`XMessageBox_buttons` → 新建 `XVector`」，
    `XVector`/`XImage`/`XFont`/`XWizard` 是**类型名**，不是该行的入口符号。
    放行判据若用「窗口内出现任一 X 符号」，相邻注释里出现一个类型名就会
    吞掉真漂移（2026-11-29 实测：`XMessageBox_buttons`（h:441）窗口里的
    `XVector`、`XMessageBox_iconPixmap`（h:513）窗口里的 `XImage` 等 7 处
    全被判「未漂移」）⇒ 必须把类型名排除在「具体符号」之外。
    """
    idx = set()
    for d in SRC_DIRS:
        for root, _dirs, files in os.walk(d):
            for f in files:
                if not f.endswith(".h"):
                    continue
                try:
                    body = open(os.path.join(root, f), encoding="utf-8",
                                errors="replace").read()
                except OSError:
                    continue
                for m in re.finditer(
                        r"^\s*(?:typedef\s+)?(?:struct|union|enum|class)\s+"
                        r"(X[A-Za-z0-9_]+)\b", body, re.M):
                    idx.add(m.group(1))
                for m in re.finditer(
                        r"^\s*typedef\b[^;{}]*?\b(X[A-Za-z0-9_]+)\s*;",
                        body, re.M):
                    idx.add(m.group(1))
                for m in re.finditer(
                        r"^\s*typedef\b[^;{}]*?\(\s*\*+\s*(X[A-Za-z0-9_]+)"
                        r"\s*\)", body, re.M):
                    idx.add(m.group(1))
    return idx


def is_type_name(sym):
    global _TYPE_INDEX
    if _TYPE_INDEX is None:
        _TYPE_INDEX = build_type_index()
    return sym in _TYPE_INDEX


def type_decl_lines(body, sym):
    """类型符号的声明行（`typedef enum/struct/union <sym>`、`typedef … <sym>;`、
    函数指针 `typedef … (*<sym>)(…)`）。"""
    out = []
    for i, ln in enumerate(body):
        if re.search(r"\b(?:typedef\s+)?(?:enum|struct|union)\s+%s\b"
                     % re.escape(sym), ln):
            out.append(i + 1)
            continue
        if not re.match(r"^\s*typedef\b", ln):
            continue
        if re.search(r"\(\s*\*+\s*%s\s*\)" % re.escape(sym), ln) or \
                re.search(r"\b%s\s*;" % re.escape(sym), ln):
            out.append(i + 1)
    return sorted(set(out))


def decl_lines_ext(body, sym, allow_type):
    """`decl_lines` + 函数指针 typedef 别名（矩阵 X 列常把这类类型当锚）。"""
    found = decl_lines(body, sym, allow_type)
    if allow_type:
        found += type_decl_lines(body, sym)
    return sorted(set(found))


_REVOKE_KW = ("旧引", "旧记", "旧注", "旧写", "旧「")


def ref_revoked(cell, start):
    """锚点是否落在**撤销语境**（不是活锚）。

    矩阵用 `〔2026-11-22 复核：旧引 h:267（…）已订正〕`、`旧「…X.c:5716…」作废`
    记录历史锚点；按现符号重钉会**篡改复核台账**（当前工作树实测：全矩阵撤销
    语境 **244 处**（A._iter_refs 全量锚，A 推断行纳入后）；限有 X 符号行 239、
    限 X 列有符号 225；refsync 干跑按自身扫描行口径报 R-撤销语境 236 处。
    旧读数「81 处里 14 处」「237 处」为快照，不再复现）。判据：
      · 在 `旧「…」` 引号内 ⇒ 撤销；
      · 最内层 `〔…〕` 段含 `旧引/旧记/旧注/旧写/旧「` ⇒ **整段**撤销。
    """
    q = cell.rfind("旧「", 0, start)
    if q >= 0 and cell.find("」", q + 2) >= start:
        return True
    depth, op = 0, -1
    for i in range(start - 1, -1, -1):
        ch = cell[i]
        if ch == "〕":
            depth += 1
        elif ch == "〔":
            if depth == 0:
                op = i
                break
            depth -= 1
    if op < 0:
        return False
    depth, cp = 0, -1
    for i in range(start, len(cell)):
        ch = cell[i]
        if ch == "〔":
            depth += 1
        elif ch == "〕":
            if depth == 0:
                cp = i
                break
            depth -= 1
    if cp < 0:
        return False
    seg = cell[op:cp + 1]
    return any(k in seg for k in _REVOKE_KW)


def sym_in_text(text, sym):
    """`sym` 是否作为**独立符号**出现在文本里（接受 `_2`/`_base` 重载变体）。

    矩阵用 `（h:584,593）` 这类「一个符号名 + 两个锚」写重载：593 属于
    `XMessageBox_setButtonText_2`。用词边界避免 `XLabel_movie` 命中
    `XLabel_movieDestroyedSlot`。
    """
    return re.search(r"\b%s(?:_\d+|_base(?:_\d+)?)?\b" % re.escape(sym),
                     text) is not None


def _nearest_of(cell, start, cands, has_decl, back=200):
    """锚点前最近的**有声明**候选 → (符号|None, 是否唯一)。"""
    pre = cell[max(0, start - back):start]
    found = []
    for s in cands:
        if not has_decl(s):
            continue
        pos = -1
        for m in re.finditer(r"\b%s\b" % re.escape(s), pre):
            after = pre[m.end():m.end() + 3].lstrip()
            if after[:1] in ("*", ",", ")"):
                continue
            pos = m.start()
        if pos >= 0:
            found.append((pos, s))
    if not found:
        return None, False
    found.sort()
    best = found[-1][0]
    tied = [s for p, s in found if p == best]
    return found[-1][1], len(tied) == 1


def x_symbols(text):
    r"""文本里的 X 符号（**排除文件名**：`XHeaderView.h` 里的 `XHeaderView`）。

    矩阵一格内既写符号又写文件名（`XHeaderViewResizeMode`（XHeaderView.h:111））
    ⇒ 朴素 `\bX\w+\b` 会把文件名主干当符号，范围锚的候选集被污染（实测
    枚举锚被钉到同名结构体）。
    """
    return [m.group(0) for m in
            re.finditer(r"\bX[A-Za-z0-9_]{3,}\b(?!\.(?:c|h)\b)", text)]


def entry_symbols(xmap):
    """X 列里的**入口符号序列**（按出现顺序；展开 `_2` 重载简写）。

    矩阵用 `XAbstractButton_init` / `XAbstractButton_create_ex`（h:130,151）
    这类「逗号行号表」：第 k 个行号对第 k 个符号。展开 `_2` 简写
    （`XMessageBox_setButtonText` / `_2`（h:584,593）⇒ 第二个锚是
    `XMessageBox_setButtonText_2`）。类型名剔除（全类型行保留）。
    """
    out, last_non_type = [], None
    for m in re.finditer(r"\bX[A-Za-z0-9_]{3,}\b(?!\.(?:c|h)\b)|"
                         r"(?<![A-Za-z0-9_])_(\d+)\b", xmap):
        if m.group(1):
            if last_non_type:
                out.append("%s_%s" % (last_non_type, m.group(1)))
            continue
        s = m.group(0)
        out.append(s)
        if not is_type_name(s):
            last_non_type = s
    uniq = list(dict.fromkeys(out))
    non_type = [s for s in uniq if not is_type_name(s)]
    return non_type or uniq


def _lower_camel(name):
    return name[:1].lower() + name[1:] if name else name


def infer_row_symbols(xmap, note, section, api=""):
    """整行无 `X*` 符号时，按**节内类名 / 邻近标识符 / 虚表槽短语**推断候选。

    2026-11-29 修（A）：`X 对应` 列常写虚表槽或注册短语（`EXClass_Deinit`、
    `VXFocusFrame_deinit`、`EXWidget_SizeHint`、『无』），整行没有 `X*` 符号
    ⇒ 旧 `check_refs` 直接 `continue`，这些行的锚**从不进 scan**（实测
    :2474/:3560/:3561/:3690/:3692/:5743/:7256/:7336/:7365/:7366 等）。
    现在的候选来源：

      ① `VX…` / `EX…` 词（`VXFocusFrame_deinit` → 本词 + 去 V 的
         `XFocusFrame_deinit`；`EXWidget_SizeHint` → 按 `Widget` 前缀换成
         `<节类>_sizeHint` / `<节类>_sizeHintSlot` / `V<节类>_sizeHintSlot`）；
      ② Qt API 名 / 枚举名 + 节类名（`sizeHint` ⇒ `XDateTimeEdit_sizeHint`、
         `XDateTimeEdit_sizeHintSlot`、`VXDateTimeEdit_sizeHintSlot`；
         `enum TabShape` ⇒ `XTabWidget_setTabShape` 一类 `set/is` 变体）；
      ③ 行内标识符 + 节类名（`startId` ⇒ `XWizard_startId`）。

    候选**不是**判据：调用方还要在目标文件里按 `decl_lines_ext` 过滤
    （不在该文件声明者剔除），过滤后为空 ⇒ 列待人工并计数。
    """
    text = "%s %s" % (xmap or "", note or "")
    out = []

    def add(s):
        if s and (s.startswith("X") or s.startswith("VX")) and s not in out:
            out.append(s)

    # 类名来源：当前节 + 行内所有 `X*.c/.h` 文件名主干（`:3560` 一节是
    # XAbstractSpinBox，但锚分别落在 XSpinBox.c / XDateTimeEdit.c ⇒ 候选必须
    # 按**目标文件主干**生成，不能只用节类名）。
    stems = []
    if section:
        stems.append(section)
    for m in re.finditer(r"\b(X[A-Za-z0-9_]+)\.(?:c|h)\b", text):
        if m.group(1) not in stems:
            stems.append(m.group(1))

    for m in re.finditer(r"\b(VX[A-Za-z0-9_]+)\b", text):
        add(m.group(1))
        add(m.group(1)[1:])
    tails = []
    for m in re.finditer(r"\b(EX[A-Za-z0-9_]+)\b", text):
        rest = m.group(1)[2:]
        add("X" + rest)
        add("VX" + rest)
        if "_" not in rest:
            continue
        head, tail = rest.split("_", 1)
        low = _lower_camel(tail)
        if low not in tails:
            tails.append(low)
        add("X%s_%s" % (head, tail))
        add("VX%s_%s" % (head, tail))
        add("X%s_%s" % (head, low))
        add("VX%s_%s" % (head, low))
    names = []
    mm = re.search(r"\b(?:enum|struct|union|class)\s+([A-Za-z_]\w*)", api or "")
    if mm:
        names.append(mm.group(1))
    mm = re.search(r"\b([A-Za-z_]\w*)\s*\(", api or "")
    if mm and mm.group(1) not in ("if", "for", "while", "return", "sizeof"):
        names.append(mm.group(1))
    tokens = []
    for m in re.finditer(r"\b([A-Za-z_][A-Za-z0-9_]{3,})\b", text):
        tok = m.group(1)
        if tok not in tokens:
            tokens.append(tok)
    for st in stems:
        for low in tails:
            add("%s_%s" % (st, low))
            add("%s_%sSlot" % (st, low))
            add("V%s_%s" % (st, low))
            add("V%s_%sSlot" % (st, low))
        for name in names:
            low = _lower_camel(name)
            variants = [name, low]
            if name[:1].isupper():
                variants += ["set" + name, "is" + name]
            for v in variants:
                add("%s_%s" % (st, v))
                add("%s_%sSlot" % (st, _lower_camel(v)))
                add("V%s_%s" % (st, _lower_camel(v)))
                add("V%s_%sSlot" % (st, _lower_camel(v)))
        for tok in tokens:
            add("%s_%s" % (st, tok))
            add("%s_%s" % (st, _lower_camel(tok)))
            add("V%s_%s" % (st, _lower_camel(tok)))
    return out


def _num_list(cell, end):
    """该锚是否属于「逗号行号表」（`h:130,151`）——只解析到第一个数。"""
    return re.match(r"\s*,\s*\d+", cell[end:end + 16]) is not None


def ref_symbol(cell, start, xmap_syms, body, allow_type, section, fname,
               end=None, xmap_raw="", pair_list=True, clause_inline=False,
               aline=None):
    """锚点对应的**具体符号** → (sym|None, 唯一?)。

    判据顺序（2026-11-29 定，实测修正两轮；2026-12-06 补 ②b）：
    ① **逗号行号表**：第 1 个数对应 X 列第 1 个入口符号（`h:130,151`）；
    ② **紧邻标识符**（只跳过空白/反引号/`（(,，;；:：`）：`符号`（h:..）` /
       `符号`, X.h:.. / `符号`（X.h:..）——这是矩阵最常见的锚定形态；
       紧邻是**类型**也认（`XWidgetHeightForWidthHandler`, XWidget.h:165）；
       裸方法名按当前节类名前缀补全（`findFromCursor`（h:2560）⇒
       `XTextDocument_findFromCursor`）；
    ②b **行内同一子句的具体符号（验证式）**：② 的 48 字符窗装不下**长签名**
       符号（`XTextDocument_findRegexFromCursor(self, pattern, const
       XTDTextCursor*, flags)`（XTextDocument.h:2814），符号本体距锚 ~80 字符）
       ⇒ ② 解析不到、③ 只剩行首符号 ⇒ 事实正确的锚被误判成行首符号的漂移
       （L4320：2814 是 findRegexFromCursor 声明行，却被钉到 find 的 2705）。
       修法：候选取锚点前**同一子句**（。；| 界）里的 X 符号 + 节类名补全的
       裸方法名（`_clause_inline_candidates`），**逐个验证**——候选的声明行
       （.h）/定义块（.c）盖中锚行 `aline` 才采纳。「行号盖中才放行」的验证式
       解析，不是「任一符号放行」：不重开 2026-11-29 修掉的「±3 行窗口出现
       任一符号/类型名就吞漂移」假绿口子（那个口子输在不验行号）。
       `clause_inline` 缺省 **False**：只有审计器 `check_refs.scan` 对非推断行
       显式开启；`qt68_matrix_refsync.py` 复用本函数走缺省 ⇒ 回刷工具判据不变
       （回刷保守，且其冲突闸本就把该锚判 skip）。
    ③ 紧邻标识符不可用 ⇒ 退回**该行 X 列**符号（先非类型，再全部）——
       `XMessageBox_buttons` → 新建 `XVector`（h:441）里的 `XVector` 不在
       XMessageBox.h ⇒ 用行符号；枚举/结构体行全是类型 ⇒ 用类型名。
    """
    if pair_list and end is not None and _num_list(cell, end):
        es = entry_symbols(xmap_raw or " ".join(xmap_syms))
        if es and decl_lines_ext(body, es[0], allow_type):
            return es[0], True
    has = lambda s: bool(decl_lines_ext(body, s, allow_type))
    # 锚点前**短窗**（48 字符）内最近的已声明符号：容忍中文限定语
    # （`findFromCursor`（光标起点，h:2560））但不容忍隔着整句的别的符号
    # （`XTD_MAX_RESOURCES`（XTextDocument.h:92-94）。XTextDocument.h:1478）。
    WIN = 48
    pre = cell[max(0, start - WIN):start]
    cands = []
    for s in x_symbols(pre):
        if not has(s):
            continue
        for m in re.finditer(r"\b%s\b" % re.escape(s), pre):
            after = pre[m.end():m.end() + 3].lstrip()
            if after[:1] in ("*", ",", ")"):
                continue
            cands.append((m.end(), s))
    pref = section if section and section == fname.rsplit(".", 1)[0] else None
    if pref:
        # 裸方法名按节类名前缀补全（`findFromCursor` / 发射点 beginResetModel）。
        # 只认两种形态：① **反引号包裹**的裸名；② 后面紧跟 `，（(、。` 且
        # **含大写字母**的裸名（驼峰方法名）。不能把函数签名里的形参当方法
        # （`XMessageBox_standardIcon(int icon)` 的 `icon` 会被补成
        # `XMessageBox_icon` 劫持锚点，实测 615→191）。
        for m in re.finditer(
                r"`([A-Za-z][A-Za-z0-9_]{3,})`"
                r"|(?<![A-Za-z0-9_`])([A-Za-z][A-Za-z0-9_]{3,})"
                r"(?=\s*[，,（(、。])", pre):
            name = m.group(1) or m.group(2)
            if not m.group(1) and not re.search(r"[A-Z]", name):
                continue
            d = "%s_%s" % (pref, name)
            if has(d):
                cands.append((m.end(), d))
    if cands:
        cands.sort()
        best = cands[-1][0]
        tied = [s for p, s in cands if p == best]
        return cands[-1][1], len(tied) == 1
    # ②b 行内同一子句的具体符号（2026-12-06 修 L4320 误报；判据见函数头）。
    # 验证式：声明行（.h，含 typedef/宏形态）/定义块（.c，def_ranges 用
    # 缓存的 _func_ranges，不重算）盖中锚行才采纳；盖不中 ⇒ 照旧退 ③。
    if clause_inline and aline is not None:
        for s in _clause_inline_candidates(cell, start, section, fname):
            if aline in decl_lines_ext(body, s, allow_type):
                return s, True
            if fname.endswith(".c"):
                dr = def_ranges(fname, body).get(s)
                if dr and any(s0 <= aline <= e0 for s0, e0 in dr):
                    return s, True
    non_type = [s for s in xmap_syms if not is_type_name(s)]
    cands = non_type or list(xmap_syms)
    if not cands:
        return None, False
    sym, uniq = _nearest_of(cell, start, cands, has)
    if sym:
        return sym, uniq
    return (cands[0], True) if len(cands) == 1 else (None, False)


_TYPE_BLOCKS = {}


def type_blocks(path, body):
    """文件里各类型声明（struct/union/enum/typedef 块）的行区间（1-based）。

    用途：矩阵依据列大量引「结构体字段 / 枚举值所在行」（`m_gridVisible` 位
    于 XTableView 结构体内 ⇒ `XTableView.h:79`）。这类锚不是符号声明行，但
    落在某个类型块内 ⇒ 是合法代码位置，不能按符号声明判漂移。
    """
    if path in _TYPE_BLOCKS:
        return _TYPE_BLOCKS[path]
    out = []
    for i, ln in enumerate(body):
        if not re.search(r"\b(?:typedef\s+)?(?:struct|union|enum)\s+"
                         r"[A-Za-z_]\w*", ln):
            continue
        e = _brace_block_end(body, i + 1)
        if e > i + 1:
            out.append((i + 1, e))
    _TYPE_BLOCKS[path] = out
    return out


def _doc_block_start(body, decl):
    """声明行**上方紧邻**的文档注释块起始行（1-based）；无注释返回 decl。

    矩阵范围锚常从文档注释首行起算（`XFileDialogViewMode`（h:145-150），
    typedef 在 :146）⇒ 判「未漂移」时两处都认。
    """
    j = decl - 2
    while j >= 0:
        s = body[j].strip()
        if s.endswith("*/") or s.startswith("/*") or \
                s.startswith("*") or s.startswith("//"):
            j -= 1
            continue
        break
    return j + 2


def _brace_block_end(body, decl):
    """从声明行起花括号配平的块结束行；单行 `typedef … <sym>;` 返回 decl。"""
    depth, seen = 0, False
    for i in range(decl - 1, len(body)):
        for ch in body[i]:
            if ch == "{":
                depth += 1
                seen = True
            elif ch == "}":
                depth -= 1
                if seen and depth == 0:
                    return i + 1
        if not seen and ";" in body[i]:
            return decl
    return decl


def _clause_symbols(cell, start):
    """锚点前**同一子句**里的 X 符号（`XFileDialogOption` / `XFileDialogOptions`）。"""
    pre = cell[:start]
    cut = max(pre.rfind("；"), pre.rfind(";"), pre.rfind("。"),
              pre.rfind("|"), pre.rfind("、"))
    seg = pre[cut + 1:] if cut >= 0 else pre
    return re.findall(r"\bX[A-Za-z0-9_]{3,}\b", seg)


def _clause_inline_candidates(cell, start, section, fname):
    """锚点前**同一子句**（。；| 界）里的行内符号候选 → [符号…]（离锚最近优先）。

    2026-12-06 为 `ref_symbol` 步骤 ②b 新增（修矩阵 L4320 误报）：候选只是
    **待验证名单**，是否采纳由调用方按「声明行（.h）/定义块（.c）盖中锚行」
    判定，这里不含正确性判据 ⇒ 宽一些无妨。两个来源：
      · 子句里的 X 符号（`x_symbols` 同款正则，排除 `X*.c/.h` 文件名）；
      · 节类名补全的裸方法名（反引号包裹，或含大写驼峰且后随
        `，,（(、。` ——与步骤 ② 认的两形态一致）。
    同名候选取**离锚最近**一次出现；不去声明过滤（调用方验证）。
    """
    pre = cell[:start]
    cut = max(pre.rfind("。"), pre.rfind("；"), pre.rfind(";"), pre.rfind("|"))
    seg = pre[cut + 1:] if cut >= 0 else pre
    pref = section if section and section == fname.rsplit(".", 1)[0] else None
    found = []                       # [(出现末位, 符号)]
    for m in re.finditer(r"\bX[A-Za-z0-9_]{3,}\b(?!\.(?:c|h)\b)", seg):
        found.append((m.end(), m.group(0)))
    if pref:
        for m in re.finditer(
                r"`([A-Za-z][A-Za-z0-9_]{3,})`"
                r"|(?<![A-Za-z0-9_`])([A-Za-z][A-Za-z0-9_]{3,})"
                r"(?=\s*[，,（(、。])", seg):
            name = m.group(1) or m.group(2)
            if not m.group(1) and not re.search(r"[A-Z]", name):
                continue             # 非反引号须是驼峰方法名（同步骤 ② 的口径）
            found.append((m.end(), "%s_%s" % (pref, name)))
    best = {}
    for pos, s in found:
        if s not in best or pos > best[s]:
            best[s] = pos
    # best: {符号: 离锚最近的出现末位} —— 按位置降序（离锚最近优先）
    return [sym for sym, _pos in
            sorted(best.items(), key=lambda kv: -kv[1])]


def _resolve_code_anchor_symbol(fname, api, xmap_syms, body, path):
    """为代码段锚 `X.c:N-M` **保守**解析目标 X 符号 → 符号 | None。

    只有「明确解析」才返回符号（2026-11-30 补，闭「代码段锚落在邻近函数内」
    盲区，如矩阵 :7220 的 `XComboBox.c:4893-4921` 实落 applyItemIconLocal /
    setItemIcon、真定义在 :5352-5381）：
      · 目标文件须是 .c；
      · Qt API 描述里的**方法名**（第一个 `标识符(`）+ 文件主干拼出
        `<stem>_<method>`；
      · 该期望符号**就在同行 X 列符号集里**，且在本文件有函数定义或类型声明。
    任一步不满足 ⇒ None（维持端点硬校验口径，**不新增待人工**——避免把
    「引用一段代码」的正常锚大面积误报）。
    """
    if not fname.endswith(".c") or path is None or not api:
        return None
    # Qt API 里必须有**唯一**方法名（多个 ⇒ 该行是重载/族描述，映射不唯一，
    # 不解析，例：`void render(QPaintDevice*)` / `void render(QPainter*)`）。
    methods = [x for x in re.findall(r"\b([A-Za-z_]\w*)\s*\(", api)
               if x not in ("if", "for", "while", "switch", "return",
                            "sizeof")]
    if len(methods) != 1:
        return None
    expected = ("%s_%s" % (fname[:-2], methods[0])).lower()
    hit = [s for s in (xmap_syms or [])
           if s.startswith("X") and s.lower() == expected]
    if len(hit) != 1:
        return None
    sym = hit[0]
    if not (func_body_range(path, body, sym) or type_decl_lines(body, sym)):
        return None
    return sym


def _code_seg_owner_report(fname, a, b, body, xmap_syms, path, api):
    """代码段锚 `X.c:N-M` 的**归属诊断** → None / ("hint", 原因)。

    2026-11-30 定案（AC 收口）：本项是**提示级诊断**，不是门禁级待人工——
    当前工作树 C 源码有大量未提交重构，矩阵锚按 index 版本书写，二者不同步，
    严格归属校验会命中数百处「引用一段代码」的正常锚（大面积误报）。故：
      · 目标符号由 `_resolve_code_anchor_symbol` 明确解析时才诊断；解析不到
        ⇒ None（维持端点硬校验，不新增任何计数）；
      · 落在目标符号函数/类型块内 ⇒ None；否则 ⇒ ("hint", ...)，由 check_refs
        单独一段逐条打印、给成因，**不计入 total、不影响 EXIT**。
    门禁级真错位（探测清单 10 条）已按工作树真实符号重钉在矩阵文本里，与本
    提示互不混淆。
    """
    sym = _resolve_code_anchor_symbol(fname, api, xmap_syms, body, path)
    if not sym:
        return None
    fb = func_body_range(path, body, sym)
    if fb:
        fs, fe = fb
        if not (fs <= a and b <= fe):
            return ("hint", "代码段不属于目标符号 %s（真实块 %d-%d）"
                    % (sym, fs, fe))
        return None
    ds = type_decl_lines(body, sym)
    if ds:
        d, de = ds[0], _brace_block_end(body, ds[0])
        if not (d <= a and b <= de):
            return ("hint", "代码段不属于目标类型 %s（真实块 %d-%d）"
                    % (sym, d, de))
    return None


def range_anchor_report(cell, start, end, fname, a, body, xmap_syms, path=None,
                        api=""):
    """范围锚（`:NNN-MMM`）按**起始符号**校验 → None / ("manual", 原因) / ("drift", 新锚串)。

    判据（2026-11-29 补，闭「范围锚不判」盲区）：
      · **端点硬校验（所有范围锚）**：`start <= end` 且终点在文件行数内；
        不满足 ⇒ 待人工（倒序区间实测 6 处，如 `XToolButton.c:781-752`）；
      · **函数范围锚**（`符号（X.c:NNN-MMM）`，且 `符号` 在该 **.c** 内有定义）：
        按 `func_body_range` 校验起点（定义行 / 函数体内 / 定义前的文档块首行），
        漂移 ⇒ 报新锚「定义块起-止」；起点在函数内但终点越过函数右花括号
        ⇒ 待人工（「终点落在同函数内」）；
      · **类型范围锚**（枚举/结构体/别名块）：原判据（声明行 / 文档块首行 /
        注释段锚）保留；
      · **代码段锚**（`符号，X.c:NNN-MMM`）：2026-11-30 补——若 Qt API 方法名
        + 文件主干能明确解析到目标符号（且该符号在本文件有定义/类型声明），
        校验 N-M 是否落在该符号函数/类型块内，不在 ⇒ **提示级 hint（逐条
        打印、不计入待人工/EXIT）**；解析不到目标符号者维持原端点硬校验，
        **不新增任何计数**（避免大面积误报）。2026-12-09 复核 B11 定案：
        hint 不是回刷授权（refsync 只在其锚旁无可归属符号时才按 hint 回刷）；
      · **其它**（`.h` 内的多声明区间、符号在本文件只有原型/宏）：起点本就
        不是符号声明行 ⇒ 不按符号判，只受端点硬校验。
    无法解析起始符号的声明锚（X 符号在本文件无声明）⇒ 待人工，不静默跳过。
    """
    m = re.match(r"\s*-\s*(\d+)", cell[end:end + 16])
    if not m:
        return None
    try:
        b = int(m.group(1))
    except ValueError:                   # pragma: no cover - 正则保证纯数字
        return ("manual", "终点无法解析")
    if b < a:
        return ("manual", "终点小于起点（倒序区间）")
    if b > len(body):
        return ("manual", "终点超出文件（共 %d 行）" % len(body))
    is_comment = body[a - 1].lstrip().startswith(("/*", "*", "//"))
    j = start
    while j > 0 and cell[j - 1] in " \t":
        j -= 1
    if j == 0 or cell[j - 1] not in "（(":
        # `符号，X.c:NNN-MMM` 代码段锚：原来只做端点硬校验（上面已做）。
        # 2026-11-30 补：若能从 Qt API 方法名 + 文件主干明确解析出目标符号，
        # 则校验 N-M 是否落在该符号函数/类型块内；解析不出维持原口径。
        return _code_seg_owner_report(fname, a, b, body, xmap_syms, path, api)
    j -= 1
    while j > 0 and cell[j - 1] in " \t":
        j -= 1
    if j > 0 and cell[j - 1] == "`":
        j -= 1
    mm = re.search(r"([A-Za-z_]\w*)$", cell[:j])
    ident = mm.group(1) if mm else None
    if not ident or not ident.startswith("X"):
        return None
    if not type_decl_lines(body, ident):
        # ---- 函数范围锚：只对 .c 里**真有定义**的符号判（.h 内的声明区间
        #      常一条锚覆盖两三个原型：`XMessageBox_create_ex（h:167-171）`
        #      同时含 init 的声明，按「最近符号」判会误报）。
        fb = None
        if fname.endswith(".c") and path is not None:
            fb = func_body_range(path, body, ident)
        if fb:
            fs, fe = fb
            doc = _doc_block_start(body, fs)
            if a == fs or fs <= a <= fe or a == doc:
                if b < fs or b > fe:
                    return ("manual", "终点不在同函数内（%d-%d）" % (fs, fe))
                return None
            return ("drift", "%s:%d-%d" % (fname, fs, fe))
        if decl_lines_ext(body, ident, True):
            return None                  # 本文件只有原型/宏 ⇒ 代码段/声明区间，不判
        return ("manual", "起始符号在本文件无声明")   # X 符号无声明 ⇒ 待人工
    cands = []
    # 子句顺序优先（`XInputDialogOption` / `XInputDialogOptions`（h:56-62）的
    # 起点是对**第一个**符号；按最近声明挑会落到第二个）。
    for s in _clause_symbols(cell, start) + [ident] + list(xmap_syms):
        if s.startswith("X") and s not in cands:
            cands.append(s)
    typed = [(s, type_decl_lines(body, s)) for s in cands
             if type_decl_lines(body, s)]
    if not typed:
        return None
    # 任一候选的声明行/文档块首行命中 ⇒ 起点未漂移。
    # 「注释段锚」（`h:682-685 注`）语义是**该符号文档块内的注释**：起点落在
    # 声明的文档块区间里就放行；落在别人的注释区 ⇒ 是真漂移（枚举块被代码
    # 顶走时旧起点常落进注释——不能静默当「注释锚」跳过）。
    for _s, ds in typed:
        for d in ds:
            ds0 = _doc_block_start(body, d)
            if a == d or a == ds0:
                # 终点必须落在**该类型块内**（2026-11-29 修 D：早先只保证
                # b>=a 且 b<=文件行数 ⇒ 枚举/结构体范围锚的终点漂到块外也放行）。
                de = _brace_block_end(body, d)
                if b < d or b > de:
                    return ("manual", "终点不在该类型块内（%d-%d）"
                            % (d, de))
                return None
            if is_comment and ds0 < a < d:
                de = _brace_block_end(body, d)
                if b < d or b > de:
                    return ("manual", "终点不在该类型块内（%d-%d）"
                            % (d, de))
                return None
    # 起点漂移：钉到**子句里第一个**类型符号的声明块（它就是「起始符号」）。
    ds = typed[0][1]
    ns = min(ds, key=lambda x: abs(x - a))
    return ("drift", "%s:%d-%d" % (fname, ns, _brace_block_end(body, ns)))


def nearest_symbol(cell, start, syms, has_decl, back=120, prefix=None):
    """锚点前最近的**有声明**的 X 符号；跳过签名里的类型名。

    矩阵写法是「`符号名`（h:行号）」或「`符号名(self,类型*)`（h:行号）」，
    签名里的类型名（`XAbstractFileIconProvider`）也命中 X 符号正则 ⇒
    只按「最近」会挑到类型名（实测 setIconProvider 锚被判到
    XAbstractFileIconProvider 的枚举块 460 → 208）。判据：
      · 有声明（`sym(` / `enum sym` / `#define sym`）才算候选；
      · 排除后面紧跟 `*` / `,` / `)` 的出现（那是类型使用，不是符号本体）；
      · `prefix`（当前节类名）给出时，把锚点前的**裸方法名**补全为
        `<prefix>_<name>` 参与候选——矩阵常写「发射点 beginResetModel，
        h:1375」这类省略 `X<类>_` 前缀的形式（2026-11-29 补，避免把
        该类锚点判到类名 typedef 上）。
    """
    pre = cell[max(0, start - back):start]
    cands = []
    for s in syms:
        if not has_decl(s):
            continue
        pos = -1
        for m in re.finditer(r"\b%s\b" % re.escape(s), pre):
            after = pre[m.end():m.end() + 3].lstrip()
            if after[:1] in ("*", ",", ")"):
                continue
            pos = m.start()
        if pos >= 0:
            cands.append((pos, s))
    if prefix:
        for m in re.finditer(r"(?<![A-Za-z0-9_])([A-Za-z][A-Za-z0-9_]{3,})", pre):
            d = "%s_%s" % (prefix, m.group(1))
            if has_decl(d):
                cands.append((m.start(), d))
    return max(cands)[1] if cands else None


def check_refs(matrix):
    rows = read_rows_sectioned(matrix)
    fileidx = build_file_index()
    cache = {}
    stale = []
    manual = []
    hint = []                 # 代码段锚归属**提示级**诊断（不计入 EXIT）

    def scan(cell, syms, source, section, row_no, xmap_raw="",
             inferred_syms=None, api=""):
        """扫一格文本里的框架侧引用；`source` 只用于报告（映射列/备注列）。

        符号候选 = 本行「X 对应」符号（`ref_symbol` 再叠加锚点**紧邻**符号 /
        本格裸方法名，覆盖矩阵「备注里引辅助/构造宏」的写法：
        `XOffscreenSurface_create()`（h:93）、`findFromCursor`（h:2560)）。
        `inferred_syms` 非空表示**整行本来没有 X 符号**，候选由节类名/邻近
        短语推断（2026-11-29 修 A）——此时按目标文件过滤后的候选必须唯一，
        且 `.c` 锚必须落在该符号的函数块内（否则重钉/待人工）。
        """
        inferred_row = bool(inferred_syms)
        # 放行用的**具体符号**：类型名不算符号（`XMessageBox_buttons` 行里的
        # `XVector`、`XLabel_movie` 行里的 `XMovie`）——只有整行全是类型名
        # （枚举/结构体行）时才退回类型集（2026-11-29 修假绿）。
        syms = list(syms or [])
        eff = [s for s in syms if not is_type_name(s)] or list(syms)
        for start, end, fname, a, bare, inferred in _iter_refs(cell, section):
            # ⓪ **撤销语境里的行号不是活锚**：矩阵大量「〔…复核：旧引 h:267（…）
            #    已订正〕」「旧「…X.c:5716…」作废」记的是**历史锚点**，把它按
            #    现符号重钉会篡改复核记录（实测 XFileDialog 波后 114 组里 30 组
            #    属此类）。判据见 `ref_revoked`。
            if ref_revoked(cell, start):
                continue
            if not fname:
                # 裸 `.c:NNN` / `.h:NNN` 但格内既无完整文件名、也不在
                # `## X<类>` 节（如「附：Qt protected 钩子」表）⇒ 无法唯一
                # 推断文件。**列入待人工并计数**，不静默丢（2026-11-29）。
                manual.append(("(L%d %s·裸引用无上下文) %s"
                               % (row_no, source, cell[start:end]), api))
                continue
            if not fname.startswith("X"):      # 只查框架侧
                continue
            if not syms and not inferred_syms:
                # 整行无 X 符号、也推断不出候选：**不静默丢**，逐锚列待人工。
                manual.append(("(L%d %s·无X符号上下文) %s:%d"
                               % (row_no, source, fname, a), api))
                continue
            path = fileidx.get(fname, "")
            if not path:
                continue                      # 框架里没有这个文件名（Qt 侧或已删）
            if path not in cache or not isinstance(cache[path], list):
                try:
                    cache[path] = open(path, encoding="utf-8",
                                       errors="replace").read().split("\n")
                except OSError:
                    cache[path] = []
            body = cache[path]
            if not body:
                continue
            if a > len(body) and bare and section:
                # 裸引用按「最近完整文件名」换扩展名推断，但矩阵也会出现
                # 「同格前面只是顺带提到别的类」的情形（`.c:914` 在 XSlider
                # 一节里、前一个完整名却是 XStyleOption.h）⇒ 换出来的文件
                # 行号越界时改按**本节类**推断（仍越界才列待人工）。
                alt = "%s.%s" % (section, fname.rsplit(".", 1)[1])
                apath = fileidx.get(alt, "")
                if apath and apath != path:
                    if apath not in cache or not isinstance(cache[apath], list):
                        try:
                            cache[apath] = open(apath, encoding="utf-8",
                                                errors="replace").read().split("\n")
                        except OSError:
                            cache[apath] = []
                    if a <= len(cache[apath]):
                        fname, path, body = alt, apath, cache[apath]
            if a > len(body):
                manual.append(("(L%d %s·行号越界) %s:%d（文件共 %d 行）"
                               % (row_no, source, fname, a, len(body)), api))
                continue
            allow_type = fname.endswith(".h")
            # 整行无 X 符号（A）⇒ 候选先按目标文件过滤；过滤后必须唯一，
            # 否则列待人工（不拿「任一推断符号」放行）。
            ref_syms = syms
            if inferred_row:
                local = [s for s in inferred_syms
                         if decl_lines_ext(body, s, allow_type)]
                pre = cell[max(0, start - 200):start]
                mentioned = [s for s in local
                             if re.search(r"\b%s\b" % re.escape(s), pre)]
                if mentioned:
                    local = mentioned
                if not local:
                    manual.append(("(L%d %s·推断符号不在 %s) %s:%d"
                                   % (row_no, source, fname, fname, a), api))
                    continue
                if len(local) > 1:
                    near, _u = _nearest_of(
                        cell, start, local,
                        lambda s: bool(decl_lines_ext(body, s, allow_type)))
                    if near:
                        local = [near]
                    else:
                        # 没在锚点前文出现 ⇒ 按 Qt API 方法名收窄：
                        # `…_sizeHintSlot` 优先于 `…_tabSizeHint`；
                        # `…_stepBy` 精确匹配；`event` 是 `eventFilter` 前缀。
                        mm = re.search(r"\b([a-z][A-Za-z0-9_]*)\s*\(", api or "")
                        kw = mm.group(1) if mm else ""
                        if kw:
                            slot = [s for s in local
                                    if s.lower().endswith(kw.lower() + "slot")]
                            hit = [s for s in local if kw.lower() in s.lower()]
                            if slot:
                                local = [min(slot, key=len)]
                            elif hit:
                                local = hit
                        if len(local) > 1:
                            pref = [s for s in local
                                    if all(o.startswith(s) for o in local)]
                            if pref:
                                local = [min(pref, key=len)]
                        if len(local) > 1:
                            manual.append(("(L%d %s·推断符号不唯一) %s:%d（%s）"
                                           % (row_no, source, fname, a,
                                              "/".join(local[:4])), api))
                            continue
                ref_syms = local
            sym0, _uniq = ref_symbol(cell, start, ref_syms, body, allow_type,
                                     section, fname, end=end,
                                     xmap_raw=xmap_raw,
                                     pair_list=(source == "映射列"),
                                     # ②b（2026-12-06）：非推断行按「行内同一
                                     # 子句的具体符号（验证式）」解析，不只按
                                     # 行首符号；推断行（修 A）候选集已按
                                     # 「过滤后唯一」收口 ⇒ 不走 ②b。
                                     clause_inline=not inferred_row,
                                     aline=a)
            om = re.match(r"\s*-\s*(\d+)", cell[end:end + 16])
            b = int(om.group(1)) if om else None
            # **`.c` 半边按函数块校验**（2026-11-29 修 B）：
            # 只针对 `X*.h:NNN；.c:NNN` 的**配对形态**（同一格、紧邻的
            # `.h` 全名 + 同主干 `.c` 裸引用）——其他裸 `.c:NNN` 是矩阵的
            # 「函数体内某行 / 调用点」代码位置（`XDialogButtonBox.c:1278`
            # 在 clear 体内 60 行处），按符号判会整片误报（实测 700+）。
            # 配对 `.c` 判：① 在任一函数体 / 紧邻签名的文档块内 ⇒ 放行；
            # ② 块外（游离行/宏块）⇒ 待人工。**不**做「.c 所在函数名 vs .h
            # 符号」硬匹配：矩阵大量 `.c` 锚是登记/消费点（class_init 行、
            # 调用点），硬匹配会把它们整片误报（实测 200+ 假红）。
            # 整行无 X 符号的**推断行**另对 `.c` 全名单行锚走严格符号块
            # 校验（A/B 交叉：EXClass_Deinit/VXFocusFrame_deinit 行）。
            paired = False
            if bare and fname.endswith(".c"):
                mp = re.search(
                    r"([A-Za-z0-9_]+)\.h\s*:\s*\d+(?:\s*-\s*\d+)?"
                    r"\s*[；;，,]\s*$", cell[:start])
                paired = bool(mp and mp.group(1) + ".c" == fname)
            dr = None
            if (inferred_row and not bare and b is None) \
                    and fname.endswith(".c") and sym0:
                dr = def_ranges(path, body).get(sym0)
                if dr:
                    hit = [(s, e) for s, e in dr if s <= a <= e]
                    window = "\n".join(
                        body[max(0, a - 4):min(len(body), a + 3)])
                    if hit:
                        s0, e0 = hit[0]
                        if b is not None and (b < s0 or b > e0):
                            manual.append(("(L%d %s·范围) %s:%d-%d（终点不在"
                                           "同函数内（%d-%d））"
                                           % (row_no, source, fname, a, b,
                                              s0, e0), api))
                        continue
                    if any(sym_in_text(window, s) for s in [sym0]):
                        if b is not None and (b < a or b > len(body)):
                            manual.append(("(L%d %s·范围) %s:%d-%d（端点越界）"
                                           % (row_no, source, fname, a, b),
                                           api))
                        continue          # 登记/调用点
                    ns, ne = min(dr, key=lambda se: abs(se[0] - a))
                    if b is not None:
                        stale.append(("(L%d %s·范围) %s:%d-%d"
                                      % (row_no, source, fname, a, b),
                                      "%s:%d-%d" % (fname, ns, ne), sym0, api))
                    else:
                        stale.append(("(L%d %s·.c块) %s:%d"
                                      % (row_no, source, fname, a),
                                      "%s:%d" % (fname, ns), sym0, api))
                    continue
                if inferred_row:
                    manual.append(("(L%d %s·推断符号在 .c 无定义) %s"
                                   % (row_no, source, sym0), api))
                    continue
            if bare:
                # 非配对裸 `.c:NNN` 仍只查文件可解析 + 行号在界内（见文件头
                # 1) 的口径）；**端点硬校验**对所有范围锚都做（倒序区间/终点
                # 越界是客观错误，不因「裸」而放过）。
                if b is not None:
                    if b < a:
                        manual.append(("(L%d %s·范围) %s:%d-%d（终点小于起点"
                                       "（倒序区间））"
                                       % (row_no, source, fname, a, b), api))
                    elif b > len(body):
                        manual.append(("(L%d %s·范围) %s:%d-%d（终点超出文件"
                                       "（共 %d 行））"
                                       % (row_no, source, fname, a, b,
                                          len(body)), api))
                    continue
                if paired and not any(
                        (s <= a <= e) or (_doc_block_start(body, s) <= a <= s)
                        for s, e in _func_ranges(path, body)):
                    # B：`X*.h:NNN；.c:NNN` 的 `.c` 半边按**所属函数块**校验
                    # ——函数体、或紧邻其签名的文档块（矩阵常引「函数说明
                    # 首行」）之外（游离行/宏块）⇒ 待人工。
                    manual.append(("(L%d %s·裸 .c 不在函数块) %s:%d"
                                   % (row_no, source, fname, a), api))
                continue
            # ① 范围锚（`:NNN-MMM`）：**按起始符号校验**（2026-11-29 起不再
            #    一律按代码段跳过——枚举块锚实测 :53-60 真 :63-70）。函数锚
            #    按定义块判起点、终点须同函数内；类型锚按声明/文档块判；
            #    代码段锚只做端点硬校验（见 `range_anchor_report`）。
            rng = range_anchor_report(cell, start, end, fname, a, body,
                                      ref_syms, path, api=api)
            if re.match(r"\s*-\s*\d+", cell[end:end + 16]):
                # 范围锚：只走上面这一条判据；不落到单点锚逻辑（注释段锚
                # `h:682-685 注` 会因此被误钉到声明行）。
                if rng:
                    kind, detail = rng
                    om = re.match(r"\s*-\s*(\d+)", cell[end:end + 16])
                    label = "(L%d %s·范围) %s:%d-%d" % (
                        row_no, source, fname, a, int(om.group(1)))
                    if kind == "hint":
                        # 提示级：逐条打印、给成因，不计入 total/EXIT（见
                        # `_code_seg_owner_report` 的 2026-11-30 定案）。
                        hint.append((label + (("（%s）" % detail)
                                              if detail else ""), api))
                    elif kind == "manual":
                        manual.append((label + (("（%s）" % detail)
                                                if detail else ""), api))
                    else:
                        stale.append((label, detail, "范围锚", api))
                continue
            # ② **具体符号**：窗口内要出现「该行 X 列/本格锚点对应的符号」，
            #    不是「任一 X 符号」（类型名放行是 2026-11-29 实测的 7 处假绿
            #    根因）。注释行分支同判据（节内 `h:` 落注释区时只有符号真在
            #    注释块里才放过）。
            probe = [sym0] if sym0 else eff
            window = "\n".join(body[max(0, a - 4):min(len(body), a + 3)])
            if body[a - 1].lstrip().startswith(("/*", "*", "//")):
                # 注释行号：完整引用里矩阵常有意引「某注释行说明…」⇒ 跳过；
                # 但**节内 `h:NNN` 的语义就是声明行**，落在注释里说明行号已
                # 漂到别的注释块（实测 XFileDialog 71 处 h 锚（X 列 68 + 依据列 3）大半落在旧版
                # 注释区）⇒ 只有该符号就在这块注释里才放过（`h:1248 注`）。
                if not inferred:
                    continue
            if any(sym_in_text(window, s) for s in probe):
                continue
            # ③b 类型块内的代码位置（结构体字段 / 枚举值行）：依据列常引
            #     「某字段在头文件哪一行」——那不是符号声明行，不判漂移。
            if any(s <= a <= e for s, e in type_blocks(path, body)):
                continue
            # ③ 节内 `.c:NNN` 紧跟符号名（`Xxx`（h:..；.c:NNN））⇒ 语义是
            #    「该符号的实现行」：必须落在该符号自己的函数区间内。落在
            #    别的函数里 = 漂移 ⇒ 按符号重钉到定义行（2026-11-29 补）。
            if inferred and fname.endswith(".c") and sym0:
                dr = def_ranges(path, body).get(sym0)
                if dr and not any(s <= a <= e for s, e in dr):
                    new_a = min((s for s, _e in dr), key=lambda x: abs(x - a))
                    stale.append(("(L%d %s·节内) %s:%d"
                                  % (row_no, source, fname, a),
                                  "%s:%d" % (fname, new_a), sym0, api))
                    continue
            # ④ 函数体内的单行引用（含「被引符号的消费点/判定行」与「另一函数的
            #    定义行」）：语义是代码位置，不可能是符号声明行 ⇒ 放行。
            if any(s <= a <= e for s, e in _func_ranges(path, body)):
                continue
            found = []
            for s in probe:
                found += decl_lines_ext(body, s, allow_type)
            if not found and probe is not eff:
                # 最近符号在该文件里没有声明 ⇒ 退回整行符号集（矩阵很多
                # 「符号A → 新建 `XString*`（h:282）」写法，最近的是类型名）。
                for s in eff:
                    found += decl_lines_ext(body, s, allow_type)
            if not found:
                continue
            new_a = min(found, key=lambda x: abs(x - a))
            if new_a == a:
                continue
            stale.append(("(L%d %s%s) %s:%d"
                          % (row_no, source, "·节内" if inferred else "",
                             fname, a),
                          "%s:%d" % (fname, new_a),
                          (sym0 or (eff[0] if eff else "")), api))

    for row_no, section, api, xmap, note in rows:
        # 行首列是**类名**的表（如「附：Qt protected 钩子」`| 类 | Qt API | X 对应 | 说明 |`）
        # 没有 `## X<类>` 节标题 ⇒ 用行内类名当上下文（裸 `.c:/.h:` 据此推断文件）。
        ctx = section
        if ctx is None and re.fullmatch(r"X[A-Za-z0-9_]+", (api or "").strip()):
            ctx = api.strip()
        syms = x_symbols(xmap) or x_symbols(note)[:1]
        inferred_syms = []
        if not syms:
            # A：整行无 X 符号（`EXClass_Deinit`/`VXFocusFrame_deinit`/
            # `EXWidget_SizeHint`/『无』）⇒ 按节类名/邻近短语推断；推断结果
            # 为空时 scan 内逐锚列待人工（不再 `continue` 静默丢）。
            inferred_syms = infer_row_symbols(xmap, note, ctx, api)
        scan(xmap, syms, "映射列", ctx, row_no, xmap, inferred_syms, api)
        scan(note, syms, "备注", ctx, row_no, xmap, inferred_syms, api)
    agg = collections.Counter((o, n) for o, n, s, a in stale)
    print("### ① 取证链行号漂移（框架侧）")
    if not agg:
        print("   无。")
    for (o, n), c in sorted(agg.items(), key=lambda kv: -kv[1]):
        print("   %-32s → %-32s (%d 处)" % (o, n, c))
    print("   小计：%d 组 / %d 处" % (len(agg), len(stale)))
    if manual:
        print("   待人工（推断无上下文/不唯一、起点无声明、终点越界、裸 .c 不在"
              "函数块，未静默跳过）：%d 处"
              % len(manual))
        for o, a in manual:
            print("      %-52s %s" % (o, a))
    # 代码段锚归属**提示级诊断**（2026-11-30 定案）：逐条列出、给成因，
    # **不计入 total / 不影响 EXIT**。门禁级真错位已按工作树真实符号重钉在
    # 矩阵文本里（探测清单 10 条）；这里登记的是另一类文档欠账——版本不同步。
    if hint:
        print("   代码段锚归属提示（提示级，不计入 EXIT）：%d 处" % len(hint))
        print("     成因：① 工作树 C 源大量未提交重构、矩阵锚按 index 版本书写，"
              "二者不同步（锚随后续源码推移）；② 历史遗留近似锚（index 也对"
              "不上）。逐条计数以本次打印的 %d 处为准——旧文案里的 66/171 是"
              "旧快照读数，不再复现。" % len(hint))
        print("     定性：已登记、待专门工作流按最终版本统一重钉的文档欠账，"
              "不是忽略、不是放宽判据；门禁级真错位（探测清单 10 条）已修。")
        for o, a in hint:
            print("      %-52s %s" % (o, a))
    return len(agg), len(manual)


# ---------------------------------------------------------------- 检查 2：虚函数面
def check_virtual(matrix):
    rows = read_rows(matrix)
    lines = open(matrix, encoding="utf-8").read().split("\n")
    fam_qt = []
    out = set()
    for l in lines:
        m2 = re.search(r"对标 Qt 6\.8\s*(.*)$", l)
        if m2:
            fam_qt = []
            for mm in re.finditer(r"`(Q[A-Za-z0-9_]+)`", m2.group(1)):
                if mm.group(1) not in fam_qt:
                    fam_qt.append(mm.group(1))
        if not l.startswith("|"):
            continue
        c = [x.strip().strip("*") for x in l.strip().strip("|").split("|")]
        if len(c) < 4 or c[0].strip() == "类":
            continue
        if c[1].strip() in ("一致", "映射", "未实现", "偏差", "范围外", "X独有"):
            continue
        api, xmap = c[0], c[1]
        meth = api_method(api)
        xfn = x_entry(xmap)
        if not meth or not xfn:
            continue
        xcls = xfn.split("_")[0]
        cand = ["Q" + xcls[1:]] + [q for q in fam_qt if q != "Q" + xcls[1:]]
        virt = ln = qtname = None
        for q in cand:
            v, l2 = qt_decl(q, meth)
            if l2 is not None:
                virt, ln, qtname = v, l2, q
                break
        if not virt:
            continue
        slots = x_vtable_slots(xcls)
        tail = xfn[len(xcls) + 1:] if xfn.startswith(xcls + "_") else xfn
        base = (tail[:-5] if tail.endswith("_base") else tail).lower()
        if any(base == s or base.startswith(s) or s.startswith(base) for s in slots):
            continue
        out.add((qtname, meth, xcls, xfn, ln))
    print("### ② 虚函数面缺口（Qt virtual ↔ X 不在虚表 ⇒ 派生类无法覆写）")
    for qt, meth, xcls, xfn, ln in sorted(out):
        print("   %-22s %-22s → %-34s (Qt 头第 %s 行)" % (qt, meth, xfn, ln))
    print("   小计：%d 条" % len(out))
    return len(out)


# ---------------------------------------------------------------- 检查 3：仅状态承载
def strip_comments_strings(src):
    """把注释与字符串字面量的**内容**抹成空格（保留换行与字符数）。

    教训（2026-11-21）：本检查早先用**朴素花括号配平**切函数体 ⇒ 注释或
    字符串里出现一个 `{`/`}` 就会把函数边界切错 ⇒ 读点归属到空函数名 ⇒
    「仅状态承载」整片假阳（实测 `XProgressDialog_setAutoReset` 的
    `m_autoReset` 明明在 `XProgressDialog_setValue` 末尾被消费，
    `m_cursorWidth`/`m_wordWrapMode`/`m_allowedAreas` 同类），已被误报。
    ⇒ 一切靠花括号配平的地方都改在**抹掉注释/字符串**的文本上做。
    """
    out = []
    i = 0
    n = len(src)
    while i < n:
        c = src[i]
        if c == "/" and i + 1 < n and src[i + 1] == "/":
            j = src.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
            continue
        if c == "/" and i + 1 < n and src[i + 1] == "*":
            j = src.find("*/", i + 2)
            j = n if j < 0 else j + 2
            seg = src[i:j]
            out.append("".join(ch if ch == "\n" else " " for ch in seg))
            i = j
            continue
        if c in "\"'":
            q = c
            j = i + 1
            while j < n:
                if src[j] == "\\":
                    j += 2
                    continue
                if src[j] == q:
                    j += 1
                    break
                if src[j] == "\n":
                    break
                j += 1
            seg = src[i:j]
            out.append("".join(ch if ch == "\n" else " " for ch in seg))
            i = j
            continue
        out.append(c)
        i += 1
    return "".join(out)


def _load_body(path, cache):
    if path not in cache:
        try:
            cache[path] = open(path, encoding="utf-8", errors="replace").read()
        except OSError:
            cache[path] = ""
    return cache[path]


def _host_reads_field(body, host_fn, fld):
    """宿主函数体内是否**读**（非写）该字段。用于 cross 登记防漂移。"""
    stripped = strip_comments_strings(body)
    m = re.search(r"\n[A-Za-z_][\w \*]*\b%s\s*\([^)]*\)\s*\n?\{" % re.escape(host_fn),
                  stripped)
    if not m:
        # 允许 static 前缀之外的返回类型（上面已用 \w \* 覆盖）；再退一步
        # 按裸名 + `{` 定位（宏定义/多行签名场景）。
        m = re.search(r"\b%s\s*\([^;{}]*\)\s*\{" % re.escape(host_fn), stripped)
    if not m:
        return None  # 宿主找不到 ⇒ 登记失效
    start = m.end()
    depth = 1
    i = start
    while i < len(stripped) and depth > 0:
        if stripped[i] == "{":
            depth += 1
        elif stripped[i] == "}":
            depth -= 1
        i += 1
    fbody = stripped[start:i]
    for line in re.finditer(r"(?:->|\.)%s\b(?!\s*=[^=])" % re.escape(fld), fbody):
        return True
    return False


_REGISTRY_VERIFIED = []      # [(fn, fld, kind)] 已复核降级
_REGISTRY_BROKEN = []        # [(fn, fld, reason)] 登记失效（消费端被删/改名）


def registry_verdict(fn, fld, cache):
    """→ True=已复核（从候选剔除）/ False=未登记（仍为候选）。
    cross 类消费端失效时记入 _REGISTRY_BROKEN，**不静默剔除**。"""
    rec = STATE_REGISTRY.get((fn, fld))
    if not rec:
        return False
    kind = rec["kind"]
    if kind == "cross":
        problems = []
        for rel, host in rec.get("consumers", []):
            path = os.path.join(REPO, rel)
            body = _load_body(path, cache)
            ok = _host_reads_field(body, host, fld)
            if ok is not True:
                problems.append("%s::%s（%s）" % (rel, host,
                                "宿主函数未找到" if ok is None else "字段已无读点"))
        if problems:
            _REGISTRY_BROKEN.append((fn, fld, "；".join(problems)))
            return False
    _REGISTRY_VERIFIED.append((fn, fld, kind))
    return True


def report_registry():
    if _REGISTRY_VERIFIED:
        print("### ⑤ state-only/claim 已复核登记（%d 条，非缺口）" % len(_REGISTRY_VERIFIED))
        kinds = collections.Counter(k for _, _, k in _REGISTRY_VERIFIED)
        print("   " + "；".join("%s %d" % (k, n) for k, n in sorted(kinds.items())))
    if _REGISTRY_BROKEN:
        print("### ⑥ 登记失效（消费端被删/改名，须重审）")
        for fn, fld, reason in _REGISTRY_BROKEN:
            print("   %-34s %-24s %s" % (fn, fld, reason))
    return len(_REGISTRY_BROKEN)


def check_state(matrix):
    rows = read_rows(matrix)
    cache = {}

    def func_index(body):
        idx = []
        stripped = strip_comments_strings(body)
        pat = r"\n([A-Za-z_][\w \*]*?)\b(X[A-Za-z0-9_]+)\s*\([^)]*\)\s*\n?\{"
        for m in re.finditer(pat, stripped):
            start = m.end()
            depth = 1
            i = start
            while i < len(stripped) and depth > 0:
                if stripped[i] == "{":
                    depth += 1
                elif stripped[i] == "}":
                    depth -= 1
                i += 1
            idx.append((m.group(2), stripped[:m.start()].count("\n") + 1,
                        stripped[:i].count("\n") + 1))
        return idx

    def func_body(body, fn):
        stripped = strip_comments_strings(body)
        m = re.search(r"\n[A-Za-z_][\w \*]*\b%s\s*\([^)]*\)\s*\n?\{" % re.escape(fn),
                      stripped)
        if not m:
            return None
        start = m.end()
        depth = 1
        i = start
        while i < len(stripped) and depth > 0:
            if stripped[i] == "{":
                depth += 1
            elif stripped[i] == "}":
                depth -= 1
            i += 1
        return body[start:i]

    cands = []
    for api, xmap, note in rows:
        if "映射" not in note and "一致" not in note:
            pass
        mm = re.search(r"\bX[A-Za-z0-9_]*set[A-Za-z0-9_]*\b", xmap)
        if not mm:
            continue
        fn = mm.group(0)
        hit = subprocess.run(["rg", "-l", "--no-messages", r"\b%s\s*\(" % re.escape(fn)] + SRC_DIRS,
                             capture_output=True, text=True)
        files = [f for f in hit.stdout.split("\n") if f.strip()]
        if not files:
            continue
        # **优先取 .c**：声明头里也有同名原型（`...setX(T*);`），若误取头
        # 文件，正则在该文件里找不到字段写入 ⇒ 整条候选被静默跳过
        # （实测 `XTextEdit::setAcceptRichText` 因此漏报）。早先取
        # files[0]（rg 输出顺序不定）⇒ 漏报与误报都有。
        src = next((f for f in files if f.endswith(".c")), files[0])
        if src not in cache:
            cache[src] = open(src, encoding="utf-8", errors="replace").read()
        body = cache[src]
        fb = func_body(body, fn)
        if not fb:
            continue
        fields = sorted(set(re.findall(r"(?:->|\.)(m_[A-Za-z0-9_]+)\s*=", fb)))
        if not fields:
            continue
        idx = func_index(body)
        for fld in fields:
            # setter 自身若**读了**该字段（同值早退 / 变更判定 / 把值透传
            # 给别的对象），说明这个 setter 在用这个值 ⇒ 不是「只写不读」
            # 的死存储（实测 `XTextEdit::setTextColor` 的 m_textColor：
            # 壳里只留镜像，真动作是把值下发控制器 ⇒ 早先口径误报）。
            if re.search(r"(?:->|\.)%s\b(?!\s*=[^=])" % re.escape(fld), fb):
                continue
            reads = []
            for mm2 in re.finditer(r"^.*\b%s\b.*$" % re.escape(fld), body, re.M):
                code = mm2.group(0)
                ln = body[:mm2.start()].count("\n") + 1
                fname = ""
                for nm, a, b in idx:
                    if a <= ln <= b:
                        fname = nm
                        break
                if re.search(r"\b%s\s*=[^=]" % re.escape(fld), code):
                    continue                      # 写
                reads.append((ln, fname))
            if not reads:
                # 只写不读（连 getter 都没有）⇒ **死存储的更强形态**：
                # 该 setter 没有任何可观察效果。早先口径在此直接跳过
                # ⇒ 漏掉「写了没人读」的字段（实测
                # `XTextEdit::setAcceptRichText` 的 m_acceptRichText：
                # 壳里写了从不读，也从不下发控制器 ⇒ API 实为死开关）。
                cands.append((cls, fn, fld, src, []))
                continue
            cls = fn.split("_")[0]
            # getter 命名约定：X<Class>_<字段去 m_ 前缀>（m_autoReset →
            # XProgressDialog_autoReset）；字段也可能没有公开 getter。
            getter_names = {"%s_%s" % (cls, fld[2:] if fld.startswith("m_") else fld),
                            "%s_%s" % (cls, fld)}
            # 消费端**经 getter 间接读**也是消费（实测
            # `XTextDocument::indentWidth`：排版器经
            # `XTextDocument_indentWidth(doc)` 取值 ⇒ 字段在本文件里
            # 只有 getter 读，但属性是活的）。⇒ getter 若在别处被**调用**，
            # 该字段即算有消费端，不报候选。
            # ⚠ 口径（2026-11-21 二次订正）：**定义行不算调用**——早先只按
            # 「行尾是 {」排除定义，而 getter 的定义行长这样
            # `bool XAbstractSpinBox_keyboardTracking(const XAbstractSpinBox* self)`
            # （行尾是 `)` 不是 `{`）⇒ 定义被当成调用 ⇒ **所有真缺口被
            # 全部掩盖**（手核清单里的 spin box 三项 / TabBar /
            # InputDialog / Completer / ItemDelegate 全被吞）。
            # ⇒ 改为「出现次数 − 定义次数」判调用。
            getter_used = False
            for gname in getter_names:
                if gname == fn:
                    continue
                hit2 = subprocess.run(
                    ["rg", "-l", "--no-messages", r"\b%s\s*\(" % re.escape(gname)] + SRC_DIRS,
                    capture_output=True, text=True)
                gfiles = [f for f in hit2.stdout.split("\n")
                          if f.strip() and f.endswith(".c")]
                for gf in gfiles:
                    gbody = open(gf, encoding="utf-8", errors="replace").read()
                    gstrip = strip_comments_strings(gbody)
                    occ = len(re.findall(r"\b%s\s*\(" % re.escape(gname), gstrip))
                    defs = len(re.findall(
                        r"\n[A-Za-z_][\w \*]*\b%s\s*\(" % re.escape(gname), gstrip))
                    if occ > defs:
                        getter_used = True
                        break
                if getter_used:
                    break
            if getter_used:
                continue
            # 判定口径（2026-11-21 订正）：读点若落在**别的** API 里（如
            # `XProgressDialog_setValue` 消费 `m_autoReset`）就是**消费端**
            # ⇒ 不算「仅状态承载」。早先口径把「同类的 set* 函数」一律
            # 当成写点排除 ⇒ 把**槽函数消费别的 API 的开关**误判成死存储
            # （实测 m_autoReset / m_cursorWidth / m_wordWrapMode /
            # m_allowedAreas 四条全是这么被误报的）。
            # ⚠ 口径二（2026-11-21 二次订正）：**簿记性读点不算消费**——
            # copy/clone/move/init/deinit/assign 里的读只是把字段搬来搬去
            # （实测 `XAbstractSpinBox::keyboardTracking`：copy/move 里
            # 读它、getter 里读它，**唯独没有任何行为消费它** ⇒ 键入不
            # 更新值、Qt 的 editorTextChanged 语义缺失）。
            # 〔2026-11-21 收窄〕原表含 "reset"，把 `XProgressDialog_reset`
            # 里的**真消费**（读 m_autoClose 决定 hide，Qt 同位置同语义
            # qprogressdialog.cpp:554-558）当成簿记性读排除 ⇒ 该条每轮必被
            # 误报。reset() 里的读多半带语义（复位即行为），故移出该表。
            BOOKKEEPING = ("copy", "clone", "move", "init", "deinit", "assign",
                           "destroy")
            bad = [(ln, f2) for ln, f2 in reads
                   if f2 != fn and f2 not in getter_names
                   and not any(k in f2.lower() for k in BOOKKEEPING)]
            if not bad:
                cands.append((cls, fn, fld, src, reads))
    # 已复核登记过滤（2026-11-21）：cross 类实测消费端仍在才剔除，
    # 消费端被删则登记失效并继续报候选（防登记掩盖真缺口）。
    pending = []
    for cls, fn, fld, src, reads in cands:
        if not registry_verdict(fn, fld, cache):
            pending.append((cls, fn, fld, src, reads))
    print("### ③ 仅状态承载（setter 写入的字段在本类文件内只被 getter 读）")
    for cls, fn, fld, src, reads in pending:
        print("   %-20s %-32s %-24s %s" % (cls, fn, fld, src))
    print("   小计：%d 条 —— **必须人工跨文件复核**（消费端可能在别的文件）" % len(pending))
    return len(pending)


def check_claims(matrix):
    """依据**声称**有消费端（「承载/真消费/被消费」），但对应字段实际只被存取 ⇒ 笔记可能是假的。
    实战教训（2026-11-21）：`XCompleter::setWrapAround` 的依据写「环绕由消费方导航层承载」，
    实际 X 侧只有存取；而 **Qt 6.8 自己也只存取**（qcompleter.h:85-86 + :1683）⇒ 笔记是假的但
    **不是缺口**（X 与 Qt 同款）。⇒ 本检查只报「笔记与实现不符」，定性仍须查 Qt。"""
    rows = read_rows(matrix)
    cache = {}
    cands = []
    for api, xmap, note in rows:
        if not re.search(r"承载|真消费|被消费|消费端", note):
            continue
        if re.search(r"旧注|已过时|旧「|旧称", note):
            continue          # 引用历史旧注的说明不算「声称有消费端」
        mm = re.search(r"\bX[A-Za-z0-9_]*set[A-Za-z0-9_]*\b", xmap)
        if not mm:
            continue
        fn = mm.group(0)
        hit = subprocess.run(["rg", "-l", "--no-messages", r"\b%s\s*\(" % re.escape(fn)] + SRC_DIRS,
                             capture_output=True, text=True)
        files = [f for f in hit.stdout.split("\n") if f.strip()]
        if not files:
            continue
        # 同上：优先 .c（头文件里只有原型）。
        src = next((f for f in files if f.endswith(".c")), files[0])
        if src not in cache:
            cache[src] = open(src, encoding="utf-8", errors="replace").read()
        body = cache[src]
        m = re.search(r"\n[A-Za-z_][\w \*]*\b%s\s*\([^)]*\)\s*\n?\{" % re.escape(fn), body)
        if not m:
            continue
        start = m.end()
        depth = 1
        i = start
        while i < len(body) and depth > 0:
            if body[i] == "{":
                depth += 1
            elif body[i] == "}":
                depth -= 1
            i += 1
        fbody = body[start:i]
        fields = sorted(set(re.findall(r"(?:->|\.)(m_[A-Za-z0-9_]+)\s*=", fbody)))
        for fld in fields:
            uses = len(re.findall(r"\b%s\b" % re.escape(fld), body))
            # ≤3 次 ⇒ 只有「初始化 + 赋值 + getter」⇒ 无消费端；4 次可能已含一处真消费
            # （如 XToolBar.c:498 的 `if (!bar->m_floatable)`）
            if uses <= 3:
                cands.append((fn, fld, src, uses, note[:90]))
    pending = []
    for fn, fld, src, uses, note in cands:
        if not registry_verdict(fn, fld, cache):
            pending.append((fn, fld, src, uses, note))
    print("### ④ 依据声称有消费端、但字段实际只被存取（笔记可能是假的）")
    for fn, fld, src, uses, note in pending:
        print("   %-34s %-24s 出现%d次  %s" % (fn, fld, uses, note))
    print("   小计：%d 条 —— 定性须查 Qt：**Qt 自己也不消费 ⇒ X 与 Qt 同款、不是缺口**" % len(pending))
    return len(pending)


# ---------------------------------------------------------------- 检查 5：形状差异不得记映射
#
# 2026-11-25 用户裁定：「形状差异不扣分、一律记一致」＋「映射只留给行为层面差距」。
# 本检查是该税则的可复跑机器闸（与 `qt68_matrix_verify.py` ⑦ 同判据，但独立跑、可单独
# `--check=shape`）：
#   · 分类=「映射」且备注**不含任何行为差距措辞** ⇒ 报红（该行只可能是形状差异 ⇒ 应记一致）；
#   · 标了〔…形状差异…〕却仍记「映射」的行同样报红（标记不得掩盖行为差距）。
#   · 撤销语境（`旧「…」`、`「…」` 后紧跟 作废/推翻/不成立/已过时/陈旧）先剔除再判 ——
#     明细备注里大量「旧「仅状态承载」作废」型句子不代表现状（2026-11-25 实测 40 行）。
# 判据来源：矩阵 §2.2「行为差距清单」四类（仅状态承载 / 消费端未接线 / 有界子集 / 不可达）。
SHAPE_SKIP_RE = re.compile(r"〔[^〕]*形状差异[^〕]*〕")
# 措辞表与 `qt68_matrix_verify.py` ⑦ 的 GAP_KW/GAP_EXTRA **逐字一致**（两闸必须同判据，
# 否则同一行会被一个工具判红、另一个放行；改一处务必同改另一处）。
SHAPE_GAP_KW = ["仅状态", "未接线", "有界差异", "不可达", "不消费", "未镜像", "有界", "子集", "未接", "未派发"]
SHAPE_GAP_EXTRA = [
    r"未消费|无消费|消费端缺失|无消费方|无消费端|没有消费|未被消费",
    r"未落地|未生效|不生效", r"缺口", r"尚未", r"未支持|不支持|未覆盖",
    r"简化", r"近似", r"超集", r"不冒充一致", r"行为差|语义差|时机差|不同|相反",
    r"未实现", r"不发射", r"不读|未读|不绘制|无绘制", r"无载荷", r"未建树|不建树",
    r"不接管", r"未登记", r"空操作桩|空壳|仅存|只存|仅回读|仅记录",
    r"不校验|未校验", r"不参与|未参与|不镜像",
]
SHAPE_GAP_RE = [re.compile(p) for p in SHAPE_GAP_EXTRA]


def _row_cells(line):
    """切列：`\\|` 不切；行首/行尾缺竖线的畸形行按实际列返回（附录里有 1 行无尾竖线）。"""
    parts, cur, i = [], [], 0
    while i < len(line):
        ch = line[i]
        if ch == "\\" and i + 1 < len(line) and line[i + 1] == "|":
            cur.append("\\|"); i += 2; continue
        if ch == "|":
            parts.append("".join(cur)); cur = []; i += 1; continue
        cur.append(ch); i += 1
    parts.append("".join(cur))
    if parts and parts[0].strip() == "":
        parts = parts[1:]
    if parts and parts[-1].strip() == "":
        parts = parts[:-1]
    return [x.strip().strip("*").replace("\\|", "|").strip() for x in parts]


def _strip_revoked(note):
    out = re.sub(r"旧(?:注|记|口径|表述)?「[^」]*」", "", note)

    def drop(m):
        tail = out[m.end():m.end() + 30]
        return "" if re.search(r"作废|推翻|不成立|已过时|陈旧|不再是", tail) else m.group(0)
    return re.sub(r"「[^」]*」", drop, out)


def check_shape(matrix):
    """分类=映射的行必须写明**行为层面**差距；否则只是形状差异（应记一致）。"""
    lines = open(matrix, encoding="utf-8").read().split("\n")
    try:
        a0 = next(i for i, l in enumerate(lines) if l.startswith("## 附录·object"))
    except StopIteration:
        a0 = 0
    cfam = ccls = None
    n_map = n_skip = 0
    viol = []
    for i in range(a0, len(lines)):
        l = lines[i]
        m = re.match(r"^## 附录·(\S+)", l)
        if m:
            cfam, ccls = m.group(1), None
            continue
        if l.startswith("## ") and cfam:
            m2 = re.match(r"^## (X[A-Za-z0-9_]+)", l)
            ccls = m2.group(1) if m2 else None      # 非类标题（如 QSignalBlocker 附录）⇒ 不计
            continue
        if not l.startswith("|") or ccls is None:
            continue
        c = _row_cells(l)
        if len(c) < 4 or c[2] != "映射":
            continue
        note = c[3]
        # **不再按〔…形状差异…〕标记跳过**：该标记的语义是「已按形状差异计一致」，
        # 若一行仍分类为「映射」，本身就是自相矛盾（标记掩盖行为差距）⇒
        # 与 `qt68_matrix_verify.py` ⑦ 同判据，一律按备注措辞判定。
        # （2026-11-26 修复两闸分歧：旧版此处跳过 ⇒ 同一行 audit 放行、verifier 判红。）
        n_map += 1
        s = _strip_revoked(note)
        hits = [k for k in SHAPE_GAP_KW if k in s] + \
               [mth.group(0) for p in SHAPE_GAP_RE for mth in [p.search(s)] if mth]
        if not hits:
            viol.append((i + 1, ccls, c[0].replace("`", "")[:60]))
    print("### ⑦ 形状差异不得记映射（2026-11-25 税则：映射行须写明行为差距）")
    for ln, cls, api in viol[:40]:
        print("   行 %-6d %-22s %s" % (ln, cls, api))
    if len(viol) > 40:
        print("   …… 其余 %d 行略" % (len(viol) - 40))
    print("   小计：%d 行无任何行为差距措辞（应为 0；命中即应改记「一致」）；"
          "按〔…形状差异…〕标记跳过 %d 行；本项扫描映射行 %d 行"
          % (len(viol), n_skip, n_map))
    return len(viol)


# ---------------------------------------------------------------- 检查 6：防误翻（flip-guard）
#
# 2026-11-26 F 批新增。与 5)（shape）**反向**：5) 抓「映射行没写行为差距」，本闸抓
# 「一致行仍写着行为差距」——H 批 7 行误翻（characterAt 只给首字节 / 两个 find 无正则 /
# setDefaultProperty 容量 16 条 / XComboBox itemData 无 role 维度 / selectRow+selectColumn
# 修饰键与 sectionsMoved 分支未建）正是这个形状，而 5) 与复验器 ⑦ 都只扫「映射」行 ⇒
# 机器抓不到。本闸把「一致行 + 强差距措辞」当**提示**报出，人工再判。
#
# 词表取舍（2026-11-26 在当前矩阵 2743 条一致行上实测）：
#   · **强签名**（收）：无正则重载/版 · 无 role 维度 · 容量 N 条 · 表满丢弃/忽略 ·
#     只给首字节 · 分支/通道/路径/重载/实现/入口/载体未建 · 未派发 · 仅状态承载 ·
#     未接线 · 未回读 —— 命中只可能来自两类：真误翻，或**陈旧叙述**（下文"不算"）。
#   · **2026-11-29 AD-fix 扩表（收）**：有界差异 / 有界子集 / 超集 / 映射维持 / 保持映射 /
#     仍记映射 —— 终审在「一致」行里抓出 13 行备注自述这些词却实为行为差距（按 §2.2 应记
#     映射）⇒ 纳入提示级词表。它们会命中少量「形状差异计一致」的合法叙述（如「保持映射
#     （旧口径）」），故本闸仍是**提示级**、默认不影响退出码，靠人工复核判真伪。
#   · **宽口径（2026-11-29 AE-fix 起收，提示级）**：未接 / 子集 / 缺口 / 不可达 /
#     无消费端 / 仅回读 / 未落地 / 近似 / 简化 —— 早期实测这些词在「一致」行多为合法登记
#     （框架分层/已裁定范围/形状差异说明），误报率高；但 AD-fix 的 13 行误翻证明「未接/子集/
#     缺口」正是最常被漏掉的自述差距措辞，故 AE-fix 按用户口径全部纳入**提示级**词表：
#     命中只打印待复核，不影响退出码（`--strict` 才计入），由人工判「现行差距 vs 陈旧句」。
#   · 先剔除撤销/否定语境再判：`旧「…」`、`「…」`+作废/推翻/不成立/已过时/陈旧/不再是/
#     关闭/消解/落地/已由、`不是/并非/非 仅状态承载`、`移出…仅状态承载…清单`、`假阳…`、
#     `…注记/口径过时`、`仅状态承载〔…落地…〕`（旧判定已被消费端接线推翻但仍留在句子里）。
FLIP_GAP_PATTERNS = [
    r"无正则(?:重载|版|入口)",
    r"无\s*role\s*维度",
    r"容量\s*\d+\s*条",
    r"表满[^。；]{0,10}(?:静默|丢弃|忽略)",
    r"只给首字节|仅首字节",
    r"(?:分支|通道|路径|重载|实现|入口|载体)未建",
    r"未派发",
    r"仅状态承载",
    r"未接线",
    r"未回读",
    # 2026-11-29 AD-fix 终审扩表：这些宽口径词在「一致」行出现即提示复核
    # （13 行误翻正是「备注已自述有界差异/有界子集/超集/映射维持」却记一致）。
    r"有界差异",
    r"有界子集",
    r"超集",
    r"映射维持",
    r"保持映射",
    r"仍记映射",
    # 2026-11-29 AE-fix 再扩表：同类「备注自述行为差距」的常见措辞。
    # 仍为提示级（人工复核判真伪），不改变退出码语义。
    r"未接",
    r"子集",
    r"缺口",
    r"不可达",
    r"无消费端",
    r"仅回读",
    r"未落地",
    r"近似",
    r"简化",
    # 2026-11-29 AF-fix 三扩表：终审在约 60 行「一致」里抓出的另一批自述差距措辞
    # （残余/登记残余/登记差异/已登记的有意差异/与 Qt 差异）。同样提示级：
    # 命中只说明该「一致」行仍在讲差距，由人工判「现行差距（改映射）vs 旧叙述（删旧句）」。
    r"残余",
    r"登记残余",
    r"登记差异",
    r"已登记的有意差异",
    r"与\s*Qt\s*差异",
]
FLIP_GAP_RE = [re.compile(p) for p in FLIP_GAP_PATTERNS]


def _strip_flip_noise(note):
    """剔除撤销/否定/已解决语境（只给 flip 闸用；shape 闸的 `_strip_revoked` 语义更窄）。"""
    s = re.sub(r"旧(?:注|记|口径|表述)?「[^」]*」", "", note)

    def drop(m):
        tail = s[m.end():m.end() + 40]
        return "" if re.search(
            r"作废|推翻|不成立|已过时|陈旧|不再是|关闭|消解|落地|已由", tail) else m.group(0)
    s = re.sub(r"「[^」]*」", drop, s)
    s = re.sub(r"(?:不是|并非|非)\s*仅状态承载", "", s)
    s = re.sub(r"移出[^。；]{0,20}清单", "", s)
    s = re.sub(r"假阳[^。；]{0,40}", "", s)
    s = re.sub(r"(?:注记|口径|依据|注)过时", "", s)
    s = re.sub(r"仅状态承载〔[^〕]*落地[^〕]*〕", "", s)
    return s


def check_flip(matrix):
    """分类=「一致」的行里仍写着强行为差距措辞 ⇒ 提示人工复核（提示级，EXIT 仍 0）。"""
    lines = open(matrix, encoding="utf-8").read().split("\n")
    try:
        a0 = next(i for i, l in enumerate(lines) if l.startswith("## 附录·object"))
    except StopIteration:
        a0 = 0
    cfam = ccls = None
    n_ok = 0
    hits = []
    for i in range(a0, len(lines)):
        l = lines[i]
        m = re.match(r"^## 附录·(\S+)", l)
        if m:
            cfam, ccls = m.group(1), None
            continue
        if l.startswith("## ") and cfam:
            m2 = re.match(r"^## (X[A-Za-z0-9_]+)", l)
            ccls = m2.group(1) if m2 else None
            continue
        if not l.startswith("|") or ccls is None:
            continue
        c = _row_cells(l)
        if len(c) < 4 or c[2] != "一致":
            continue
        n_ok += 1
        s = _strip_flip_noise(c[3])
        for p in FLIP_GAP_RE:
            mth = p.search(s)
            if mth:
                hits.append((i + 1, ccls, c[0].replace("`", "")[:52],
                             mth.group(0),
                             s[max(0, mth.start() - 28):mth.end() + 34]))
                break
    print("### ⑧ 防误翻（flip-guard：分类=「一致」但备注仍写强行为差距）")
    for ln, cls, api, kw, ctx in hits:
        print("   行 %-6d %-20s %-46s 命中「%s」" % (ln, cls, api, kw))
        print("      …%s…" % ctx.replace("\n", " "))
    print("   小计：%d 行待人工复核（提示级，不影响退出码；--strict 才计入）；"
          "扫描一致行 %d 行" % (len(hits), n_ok))
    return len(hits)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    matrix = args[0] if args else os.path.join(REPO, "docs", "XQt68_API对齐矩阵_20261111.md")
    check = "all"
    check_seen = False
    for a in sys.argv[1:]:
        if a == "--check":
            print("错误：--check 需要一个值（--check=ref|virtual|state|claim|"
                  "shape|flip|flip-guard|all）", file=sys.stderr)
            return 2
        if a.startswith("--check="):
            check = a.split("=", 1)[1]
            check_seen = True
    # 2026-12-09 返修（复核 B11-medium）：未知 --check 值早先不跑任何检查、
    # 直接打印「合计 0」并 return 0 ⇒ 空跑假绿（`--check=refsync` 实测 rc=0、
    # 无任何检查小节）。现 fail-closed：未知值明确报错 + 退出码 2，不再把
    # 「没跑」冒充成「全绿」。
    valid_checks = ("ref", "virtual", "state", "claim", "shape", "flip",
                    "flip-guard", "all")
    if check_seen and check not in valid_checks:
        print("错误：未知 --check 值 %r（有效值：%s）"
              % (check, "|".join(valid_checks)), file=sys.stderr)
        return 2
    print("矩阵：%s" % matrix)
    total = 0
    if check in ("ref", "all"):
        n_groups, n_manual = check_refs(matrix)
        # 待人工与漂移**都**计入（2026-11-29：早先只回漂移组数 ⇒ 5 处范围锚
        # 待人工打印了但「合计」仍 0、退出码 0，属假绿）。
        total += n_groups + n_manual
    if check in ("virtual", "all"):
        total += check_virtual(matrix)
    if check in ("state", "all"):
        total += check_state(matrix)
    if check in ("claim", "all"):
        total += check_claims(matrix)
    if check in ("shape", "all"):
        total += check_shape(matrix)
    if check in ("flip", "flip-guard", "all"):
        flip_hits = check_flip(matrix)
        # 提示级：默认不影响退出码；`--strict` 才计入（见文件头 6)。
        if "--strict" in sys.argv:
            total += flip_hits
    if check in ("state", "claim", "all"):
        total += report_registry()
    print()
    print("合计待人工复核项：%d" % total)
    return 0 if total == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
