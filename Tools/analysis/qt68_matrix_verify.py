#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Qt68 对齐矩阵「四源一致性」复验器（**只读**，不改任何文件）。

矩阵 `docs/XQt68_API对齐矩阵_20261111.md` 的数字分布在**四个地方**，任何一批翻正
都必须四处同改，漏一处就会自相矛盾：

  ① **附录·分族明细行**（活账，唯一事实源）：每条 Qt 公开条目一行，末列是
     `一致 / 映射 / 未实现 / 偏差 / 范围外`；
  ② **§分族明细的类行 + 族小计行**（派生账）；
  ③ **§分族小计表的族行 + 合计行**（派生账）；
  ④ **头部一句话结论 / §全局汇总表 / 分母校验 / 偏差分布与全部条目 / 历史尾**
     （派生账）。

本脚本按 ① 复算并与 ②③④ 逐项对账，另与一组**硬编码期望值**对账（第五锚点：
四源若被「一起改错」仍能被抓住）。

**指标语义（2026-11-25 用户裁定后）**：
  · **行为等价覆盖率 = (一致) / 基线**。用户 2026-11-25 裁定「**形状差异一律不扣分、记「一致」**」
    ——两段式构造（`init`/`create_ex`）、`_2` UTF-8 变体、`*_base` 虚槽入口、出参组↔返回值、
    借用指针↔副本、`*_signal` 令牌↔`Q_SIGNALS`、类型窄化（`QString`→`XString`/`QVariant`→`XVariant`/
    枚举→`int`）、同名重载合并、模板→函数/宏、protected→公开、默认参数→`_2` 全都记「一致」；
    因此本比率不再区分「形状等价」与「逐位等价」，读作「**与 Qt 对齐（含形状差异）的比例**」。
  · 仍记「**映射**」的每一行必须是**行为差距**（仅状态承载/消费端未接线/有界子集/近似/时机或
    载荷不同），由 ⑦ 号闸机器强制（备注必须写明差距，否则应记一致）。
  · **功能覆盖率 = (一致 + 映射 + 偏差) / 基线**（不变，映射仍算覆盖）。

用法：
    python3 -I Tools/analysis/qt68_matrix_verify.py [矩阵路径]
    python3 -I Tools/analysis/qt68_matrix_verify.py --expect=2812,2723,85,0,4,438
        # 某批合法改动后，先用新值跑一遍自检，再把新值回写本文件的 EXPECT 常量。

退出码 0 = 全绿，1 = 有红。

⚠ 解析坑（写这个脚本时踩过，改脚本前先读）：
  1. 文档里**类行**、**族小计行**、**合计行**三种表都存在，且列数不同（object 族
     多一列「在范围内」）⇒ 不能按「第一个表头」切，必须逐段按小节标题定位；
  2. 顶表（§分族小计表）有 17 个族行 **+ 1 个合计行**，合计行的数值恰等于期望值
     ⇒ 必须先剔除合计行再求和，否则重复计入；
  3. 附录各族的合计行，列序与主矩阵**不同**（范围外在末位 vs 在首位）⇒ 按
     「数字个数」分派重排，别按固定下标取；
  4. 偏差分布表的第二列是**条数**、第三列是长文本 ⇒ 求和只能取第二列，
     且要避开「共 N 条」这类散文行。
"""
import re
import sys

# ---- 期望值（与矩阵当前口径同步；一批合法改动后需手工回写此处）----
# 2026-11-24 GAP 收官批：未实现 6→0（平台菜单 3 + 平台窗口代理 2 + appendUndoItem 1）、
# 偏差 15→7（GAP-02/05/06/08/09/10 →一致、GAP-03/04 →映射；12 条结构性缺口全关）。
# 2026-11-24 M1 收口：selectRow/selectColumn 一致→映射 2 条（vtable selectionCommand + 锚点 +
# selectedRows/selectedColumns 切换分支落地；残余为平面索引 + 无事件上下文 + sectionsMoved 未建）。
# 2026-11-26 H 批复核：7 行「行为差距被当形状差异」误翻已回退（映射 85→92、一致 2723→2716）。
# 2026-11-26 F 批落地：27 行「映射」→「一致」（H 批退回的 6 组真修 + 21 行新接线）
# ⇒ 当日终审又回退 7 行（render/currentCharFormatChanged/addResource/appendUndoItem/
# setBatchSize/showText/getOpenFileName Options）⇒ 一致 2716→2736、映射 92→72。
# 2026-11-26 R 批落地：10 行「映射」→「一致」（tooltip 落位、render 的 DrawWindowBackground、
# XTextDocument 正则+游标重载与 addResource URL 单键、currentCharFormatChanged 光标派生、
# XCalendarWidget 月名本地化、setBatchSize 跑完重绘、XFileDialog 详情树委托绘制与 Options
# 四项消费、XComboBox itemData 的 DecorationRole）⇒ 一致 2736→2746、映射 72→62；
# XShortcut::setContext 仅部分落地（父级控件闸）但无父级/未实现顶层宿主仍有界差异 ⇒ 保持映射。
# 基线/未实现/偏差/范围外 不变。
# 2026-11-26 S 批落地：13 行「映射」→「一致」（XObject killTimer、XLineEdit setCursorMoveStyle、
# XTextDocument characterAt/addResource、XComboBox itemData/setItemData/setItemDelegate、
# XMenuBar setCornerWidget、XFileDialog 构造参数、XToolButton setDefaultAction 字体镜像、
# XIODevice readChannelFinished（套接字 EOF 发射）、XTabBar enum Shape 10 点多边形、
# XWidget grab 的 DrawWindowBackground）⇒ 一致 2738→2751、映射 70→57；
# 3 行仍保持映射（XComboBox setRootModelIndex 本地条目模型无根层级、XFileDialog Options 的
# DontResolveSymlinks 未接线、XMainWindow setDockOptions 的 VerticalTabs 之外位未接线）。
# 行为等价覆盖率 = (一致)/基线 = 2751/2812 = 97.83%（形状差异不扣分）。
# 2026-11-27 V 批落地：appendUndoItem 四点收口（可用性/步数计入自定义命令、saveSnapshot
# 重做失效同步释放 Custom 条目、clearUndoRedoStacks 按位释放；回归锁
# XTextDocumentApi.appendUndoItemAvailability）；**当日终审复核回退为映射**——
# 「交错顺序」行为差距仍在（Qt 单一命令栈 B→文本→A，X 命令队列先排空再动快照栈
# B→A→文本），§2.1 形状清单不含双通道/交错顺序，形状与行为并存 ⇒ 记映射。
# 现状锁 XTextDocumentApi.appendUndoItemInterleaveQueueFirst 钉住差距。
# ⇒ 一致 2775→2774、映射 33→34、行为等价 98.68%→98.65%；基线/未实现/偏差/范围外 不变。
# 2026-11-28 AA 批落地：XToolBar movableChanged(bool) 信号行 映射→一致（波次 W1，文档单文件，零代码改动）。
# 发射时机/载荷与 Qt 逐点同（XToolBar_setMovable 同值早退 XToolBar.c:882 + 真发新值 :884，对标
# qtoolbar.cpp:557-565）；旧「映射维持仅因落点三分区/平台拖拽未实现」撤——那是 setMovable/isMovable
# 能力行的差距（两行仍映射），不是本信号「何时发/发什么」的差距。QtAlign 锁
# XToolBar.actionWidgetManagement（XToolBarAlignTest.c:292-304）+ XToolBarDrag.movableFalseNoDrag
# （XToolBarDragAlignTest.c:104-138）。数字按附录明细行逐行复算（--expect 自检全过）。
# ⇒ 一致 2774→2775、映射 34→33、行为等价 98.65%→98.68%；基线/未实现/偏差/范围外 不变。
# 2026-11-28 AB 批按 Qt6.8 裁定落地（2026-11-29 终审 4 条 medium 口径复核）：16 行「映射」→「一致」
# ——裸 XListView setFlow/setWrapping/setViewMode（XListWidget 宿主纵向槽位有界差异，不计作一致证据）、
# QItemDelegate::paint 缺省委托闸 + QFileDialog::setItemDelegate、QTableView 角按钮子控件化、
# QTableWidget setVerticalHeaderItem 条目对象化、XToolBar setMovable/isMovable/setAllowedAreas、
# XMainWindow isAnimated/isDockNestingEnabled/setDockNestingEnabled、XShortcut setContext、
# XFontComboBox setCurrentFont、XTabBar accessibleTabName。**保持映射 2 行**：基类 setRootIndex
# （根消费已接、数据通道仍平面 (row,col)）、setDockOptions（GroupedDragging 缺组浮窗容器与拖出起点）。
# ⇒ 一致 2775→2791、映射 33→17、行为等价 98.68%→99.25%；基线/未实现/偏差/范围外 不变。
# 2026-11-29 AC-fix 口径纠偏（终审抓出「备注自带行为差距却记一致」）：14 行回「映射」——
# toolbar 3（setMovable/isMovable/setAllowedAreas：父宿主 vtable 全等 ⇒ 派生主窗宿主把手空间不生效）、
# font 1（setCurrentFont：请求族原文额外参与比对）、accessible 2（accessibleTabName +
# setAccessibleTabName：win32/Android per-tab 后端子对象面未接）、table-header 1
# （setVerticalHeaderItem：行头仍是内建最小行号列）、delegate 3（paint：XTreeView 未接委托绘制；
# setEditorData/setModelData：xide_isLineEditFamily 早退，非行编辑编辑器不装初值/不回写）、
# setRootIndex 3（XListView/XTreeView/XTableView override：数据通道仍平面 (row,col)，与基类 4589 同口径）、
# dialogs-a 1（XInputDialog::setDoubleStep：仍无步进消费端）。list-layout 3（setFlow/setWrapping/
# setViewMode）保持一致（仅裸 XListView；XListWidget 宿主有界差异不计入本行）。
# ⇒ 一致 2791→2777、映射 17→31、行为等价 99.25%→98.76%；基线/未实现/偏差/范围外 不变。
# 2026-11-29 AD-fix 终审复核（本批，2026-11-29 终审抓出 13 行「一致」备注自述行为差距）：
# 13 行「一致」→「映射」——textinput 4（XTextEdit insertHtml、XPlainTextEdit appendHtml、
# XTextDocument indentWidth/setIndentWidth）、views-a 4（XAbstractItemView setSelectionModel、
# XListView setMovement、XTreeView setWordWrap/resizeColumnToContents）、views-b 3（XTableView
# isCornerButtonEnabled/resizeColumnToContents、XItemDelegate setItemEditorFactory）、
# containers 1（XTabWidget heightForWidth）、combo 1（XComboBox setRootModelIndex）——
# 备注均已自述有界差异/有界子集/超集/消费端未接，按 §2.2 回「映射」。
# ⇒ 一致 2777→2764、映射 31→44、行为等价 98.76%→98.29%；基线/未实现/偏差/范围外 不变。
# 2026-11-29 AE-fix 残差清理（终审抓出 12 行「一致」备注自述现行行为差距）：
# 12 行「一致」→「映射」——setSelectionModel 4（XListWidget/XTreeView/XTreeWidget/XTableView
# override：X 补绑未绑定模型 + 自建旧模型接管，Qt 拒收/不删旧）、XTableView setWordWrap 1
# （关 wrap 立即回落行高 + XTableWidget 自绘未接换行）、旧账 4（XTextEdit autoFormatting 有界子集、
# XTreeWidget setColumnCount 0 列仍绘、XHeaderView setVisible 任意父超集、XMessageBox addButton
# 空文本未补标准文案）、list-layout 3（XListWidget 宿主早退不消费 setFlow/setWrapping/setViewMode，
# 宿主差异按 §2.2 计入本行）。
# ⇒ 一致 2764→2752、映射 44→56、行为等价 98.29%→97.87%；基线/未实现/偏差/范围外 不变。
# 数字按附录明细行逐行复算（`--expect=2812,2752,56,0,4,438` 自检全过）。
# 2026-11-29 AF-fix 全量分诊（本批，flip-guard 60 行逐行复核 + 用户点名的六行按残余改判）：
# 24 行「一致」→「映射」（备注均已写明现行行为差距，`--check=shape` 0 行）：
# effects 2（setBlurRadius/setOpacity 的 float↔double 模糊比较窄带）、
# textinput 7（XLineEdit addAction 图标不绘制、XTextEdit setText 的 mightBeRichText 元素名表子集、
# XPlainTextEdit mergeCurrentCharFormat 不落选区、XTextDocument toMarkdown features 未消费 /
# setMarkdown 仅两档 / setDefaultFont 的 QFont 属性面收窄、XCompleter setModel 同模型重复设置仍 rebuild）、
# views-a 9（XAbstractItemModel moveRows 选区跟随未落地、XAbstractItemView resetVerticalScrollMode
# 缺省不取样式 hint、XListView setUniformItemSizes/setWordWrap/doItemsLayout 的自述残余、
# XTreeView autoExpandDelay 取缓存拖点 / setAnimated 只插值指示器 / expandRecursively 丢 depth 与子行）、
# views-b 2（XHeaderView reset 无模型时保持段数、XItemDelegate sizeHint 四项分层残余）、
# mainwindow 4（toolBarBreak 族：简化布局每工具栏一行、断行不改几何）、
# combo 1（XFontComboBox setFontFilters 用 'i'/'W' 度量探测代替 isFixedPitch）。
# ⇒ 一致 2752→2728、映射 56→80、行为等价 97.87%→97.01%；基线/未实现/偏差/范围外 不变。
# 数字按附录明细行逐行复算（`--expect=2812,2728,80,0,4,438` 自检全过）。
# 2026-11-29 AC2 批（矩阵自洽收口）：13 行改判 + XFileDialog history 派生账同步——
# `items(QMimeData*)` 2 行映射→一致（X 已收敛恒空，与 Qt 私有 MIME 子类从不实例化的真语义同）、
# XFileDialog `getSaveFileName_3`/`getOpenFileNames_3` 2 行一致→映射（DontResolveSymlinks 未接线，
# 与 `getOpenFileName_3` 同口径；后者另登记「无 Options 形参」形状差异）、
# setDefaultAlignment（仅状态承载）+ XMenu sizeHint（缺勾选/快捷键列）+ XTextDocument 六基线
# （XTDCharFormat 无三基线字段）+ XAbstractScrollArea setViewport（deleteLater vs 同步 delete）
# 共 9 行一致→映射；XFileDialog history 明细行早已翻一致，类行/汇总同步（+1/−1）。
# ⇒ 一致 2728→2720、映射 80→88、行为等价 97.01%→96.73%；基线/未实现/偏差/范围外 不变。
# 2026-11-29 文件对话框五入口收口（本批）：5 行「一致」→「映射」——XFileDialog
# `getOpenFileUrl`/`getSaveFileUrl`/`getExistingDirectory`/`getExistingDirectoryUrl`/`getOpenFileUrls`
# 与 `getOpenFileName_3`/`getSaveFileName_3`/`getOpenFileNames_3` 同口径：都转发到同一条恒
# `XPathStyle_Absolute` 的解析链（不解析符号链接），且 X 入口无 `Options` 形参（Qt 默认解析符号链接
# + 有 `Options`；URL 版另无 supportedSchemes）⇒ §2.2-2 行为差距。
# 同批订正：setDefaultStyleSheet 能力面（后代/子组合器、[href]/:link、@media 过滤、逐分句特异性已做；
# 仍余兄弟 +/~ 等）与 XFileDialog::history 残差改「一致」；items 两行实现行号。
# ⇒ 一致 2720→2715、映射 88→93、行为等价 96.73%→96.55%；基线/未实现/偏差/范围外 不变。
# 2026-12-01 AC21 批（17 条坐实清单施工后矩阵同步）：14 行「映射」→「一致」
# （w1 XToolBar setMovable/isMovable isA_class 2；w2 XCompleter ... 保持映射残差③；
# w3 XAbstractItemView resetVerticalScrollMode 1；w4 XListView setWordWrap/doItemsLayout(保持残差②) 1；
# w5 XTreeView autoExpandDelay/resizeColumnToContents/setColumnCount 3 + XItemDelegate paint 1；
# w6 XTableView isCornerButtonEnabled/resizeColumnToContents 2；w7 XLineEdit addAction 1；
# w8 XTextEdit setAlignment + XTextDocument toMarkdown 2（w8 已施工、本批补派生账）；
# w9 XMessageBox addButton 1（XMenu sizeHint 保持映射·快捷键列架构级））
# ⇒ 一致 2735→2749、映射 73→59、行为等价 97.26%→97.76%；基线/未实现/偏差/范围外 不变。
# 2026-11-30 §4515 moveRows 双收口（本批）：1 行「映射」→「一致」——XAbstractItemModel `moveRows`
# （views-a）：① 虚槽 EXAbstractItemModel_MoveRows/_MoveColumns 提齐（派生可覆写；锁
# virtualSlotsRegistered 加两槽断言 + derivedOverridesVirtualSlots 加 XQVirtualModel 覆写/拒绝行/父类回落，
# A/B 摘 class_init 挂表即红）；② XItemSelectionModel 接 rows/columnsAboutToBeMoved/Moved 四信号做块映射
# 选区跟随 + XAbstractItemView rows/columnsMoved 跟随槽（视图级 current）；Qt 6.8.3 实证订正：
# 选区跟随走 triggerLayoutToBeChanged/triggerLayoutChanged 持久索引通道（qitemselectionmodel.cpp:578-585，
# 6.8.3 无 _q_rowsAboutToBeMoved 槽），X 无持久索引子系统 ⇒ 信号载荷块映射 + rebuildSelection 几何重建，
# 行为面等价；裸 XListView widget 级补偿跟随退役（防双重迁移）、XTableView InternalMove 洞补上。
# 锁四条全绿：selectionFollowsRowMove(25)/selectionFollowsColumnMove(22)/
# XListView.internalMoveDropReordersRowsAndSelectionFollows/XViewMimeDrag.internalMoveReorderUsesModelMoveRows。
# ⇒ 一致 2715→2716、映射 93→92、行为等价 96.55%→96.59%；基线/未实现/偏差/范围外 不变；
# views-a 族顶表 336/22→337/21（批前 336/22 系 AC2 批 XListWidget items 翻正后的值）。
# 2026-12-08 B3-CLOSE 收口批（文档-收口 lane）：1 行「映射」→「一致」——menus XMenu sizeHint
# （B3-CLOSE 批四项复核阻塞全部清零：XAction.m_shortcutVisibleInContextMenu 缺省改齐 Qt true
# XAction.c:981-992；快捷键登记锚点/生命周期摘链修复；多菜单共享/撕离镜像/无父菜单挂 bar
# 形状 fail-closed（XMenu.c:414）；补激活用例三条 XMenuAlignTest.c:1812/1964/2084；门禁为
# FULLBUILD 批统一全量重编 2850 目标 rc=0 后八族复跑全绿，转记）。
# ⇒ 一致 2765→2766、映射 43→42、行为等价 98.33%→98.36%；基线/未实现/偏差/范围外 不变；
# menus 族顶表 189/2→190/1（族内行为等价 99.0%→99.5%）。数字按附录明细行逐行复算
# （`--expect=2812,2766,42,0,4,438` 自检全过）。
# 2026-12-10 夜批 ROOTFLIP（本批，文档单写者）：8 行「映射」→「一致」——
# views-a 3（XAbstractItemView/XListView/XTreeView setRootIndex：SP-03 根感知数据通道复核收口，
# 锁 setRootIndexChildDataFollowsRoot 三条 Test/QtAlign/X{AbstractItemView,ListView,TreeView}AlignTest.c
# :6343/:4724/:2468）、views-b 2（XTableView setRootIndex 同款锁 :3141 + setRootIndexFiltersToSubtree :1990；
# XHeaderView reset 无模型分支并入 modelCount==0 清空路径，对齐 Qt staticEmptyModel 口径，锁
# resetClearsSectionsWithoutModel）、effects 2（XGraphicsBlurEffect/XGraphicsOpacityEffect
# setBlurRadius/setOpacity 早退判据由 float 1e5 收敛为 Qt double 1e12 公式，形参保持 float 属形状差异，
# 锁 propsAndSignals/opacityClamp 近等值段）、combo 1（XFontComboBox setCurrentFont 删除「请求族原文
# 参与比对」额外分支，与 Qt updateModel 只比 QFontInfo 解析族同口径，锁
# setCurrentFontResolvesFamilyAndFoundry ②b 段 :497-517）；另 1 行映射备注订正（XComboBox
# setRootModelIndex，分类不动）。族顶表：effects 43/2→45/0、views-a 351/7→354/4、
# views-b 231/8→233/6、combo 153/5→154/4。
# ⇒ 一致 2766→2774、映射 42→34、行为等价 98.36%→98.65%；基线/未实现/偏差/范围外 不变。
# 数字按附录明细行逐行复算（`--expect=2812,2774,34,0,4,438` 自检全过，仅 BEQ 常量两处红随回写消除）。
# 2026-12-10 审计修复批·C（第二波，本批）：22 行「一致」备注追加〔2026-12-10 审计修复·第二波〕（分类不动）
# + 3 行「一致」→「映射」（审计 forcedDowngrade 降级：QScrollArea::setWidget 的 0 轴护栏 /
# QSplitter::minimumSizeHint 折叠页跳过 / QTabWidget::setCornerWidget 同件重设+越界守卫——Qt 行为 vs X
# 有意护栏，护栏不拆；分别落 base/containers 族）。行号重钉与映射行备注见台账「审计修复批·C」节。
# ⇒ 一致 2774→2771、映射 34→37、行为等价 98.65%→98.54%；基线/未实现/偏差/范围外 不变。
# 数字按附录明细行逐行复算（`--expect=2812,2771,37,0,4,438` 自检全过，仅 BEQ 常量两处红随回写消除）。
# 2026-12-10 审计修复批·五（本批，文档单写者）：16 行「一致」备注追加〔2026-12-10 审计修复〕（分类不动：VIEWBASE 2 /
# SCROLLAREA 2 / HEADER 3 / TABLEWIDGET 1 / TREEWIDGET 1 / SPLITTER 1 / TABBAR 1 / TABWIDGET 3 / WIDGET 1）+
# 1 行「映射」→「一致」（views-b XTableView::sortByColumn：排序后选区/当前项随 pos/inv 置换迁移落地，
# 锁 selectionFollowsStandardItemSort/sortByColumnSelectionFollowsSort）+ 2 行「一致」→「映射」
# （views-b XTableView::rowHeight / resizeRowToContents：主体被 scope 外 Test/QtAlign/XTableViewWrapAlignTest.c
# 的任务书验收口径钉死，fail-closed 不硬修，登记有界差异）⇒ 一致 2770→2769、映射 38→39、
# 行为等价覆盖率 98.51%→98.47%；基线/未实现/偏差/范围外 不变；views-b 族顶表 232/7→231/8（97.1%→96.7%）。
# 数字按附录明细行逐行复算（`--expect=2812,2769,39,0,4,438` 自检全过，仅 BEQ 常量两处红随回写消除）。
# 2026-12-10 审计修复批·六（本批，文档单写者）：19 行第 4 列备注追加〔2026-12-10 审计修复〕
# （BTNGROUP2 2 / DIALOG2 1 / TEXTLINK 1 挂 XLabel 邻行 / ACTIONREFS 2 / MSGBOX2 3 / IODEVICE2 1 /
# CALENDAR2 1 / HEADERVIEW2 1 / TABLEWIDGET2 1 / DIALOGBUTTONBOX2 1 / ITEMVIEW2 2 +
# SRCDOCS2/XCHARSPACE 两 lane 无矩阵行仅台账登记）+ 2 行「映射」→「一致」（views-b XTableView
# rowHeight / resizeRowToContents：scope 外 XTableViewWrapAlignTest §①~⑥/⑤ 已按 Qt 重锚，上一批
# fail-closed 阻塞消解）+ 2 行 skipped 经 Qt 6.8.3 实读证伪「横向 scroll mode 有 scrollTo」前提
# （qabstractitemview.cpp:1336-1361 无 indexAt/scrollTo）⇒ 保持「一致」并补过修锁，不按 recommendClass
# 改成映射（那会写入不存在的有界差异）。⇒ 一致 2769→2771、映射 39→37、行为等价 98.47%→98.54%；
# 基线/未实现/偏差/范围外 不变；views-b 族顶表 231/8→233/6（96.7%→97.5%）。
# 数字按附录明细行逐行复算（`--expect=2812,2771,37,0,4,438` 自检全过，仅 BEQ 常量两处红随回写消除）。
# 2026-12-11 第五波复核修复（本批，文档单写者）：70 行「一致」第 4 列备注追加〔2026-12-11 第五波复核修复〕
# （MODEL/VIEW/BTN/COMBO/WIDGET 五 lane，逐行带改动落点/锁名/Qt 依据，分类不动）+ 8 行「一致」→「映射」
# （views-a XAbstractItemModel 6 行 setData/setHeaderData/itemData/setItemData/clearItemData/insertRows、
# XAbstractItemView 2 行 itemDelegate/itemDelegateForIndex：Qt 抽象基类缺省 vs X 具体模型/构造期默认委托 scope 外锁）
# + 4 行「一致」→「偏差」（buttons XAbstractButton pressed/released 安全契约 fail-closed、
# textinput XCompleter currentIndex/splitPath scope 外锁停手）。
# ⇒ 一致 2770→2758、映射 38→46、偏差 4→8、行为等价 98.51%→98.08%；基线/未实现/范围外 不变。
# 数字按附录明细行逐行复算（`--expect=2812,2758,46,0,8,438` 自检：①②③④⑤⑥⑦ 全过；
# ⑧ 仍两红——本脚本硬编码 `nk!=4` / `已关闭缺口类不得在偏差分布非零行` 未随本批更新，按「不改检查器逻辑」如实保留，见台账本批段）。
EXPECT = [2812, 2757, 47, 0, 8, 438]      # 基线, 一致, 映射, 未实现, 偏差, 范围外（2026-12-11 第五波复核修复：70 行备注追加分类不动 + 8 行一致→映射 + 4 行一致→偏差；上一批口径：2026-12-11 第六波复核修复 2770/38/98.51、映射行复核批 2772/36/98.58、审计修复批·六 2771/37/98.54）
HEAD_EXPECT = (2757, 47, 0, 8)            # 头部一句话结论的四个数
BEQ_EXPECT = 98.04                        # 行为等价覆盖率（%）＝ (一致)/基线 ＝ 2758/2812（形状差异不扣分）
COV_EXPECT = 100.00                       # 功能覆盖率（%）＝ 全基线覆盖

FAM_ORDER = ["object", "iodevice", "base", "label", "effects", "buttons", "sliders", "spin",
             "textinput", "views-a", "views-b", "containers", "menus", "dialogs-a", "dialogs-b",
             "mainwindow", "combo"]


def main(argv):
    global EXPECT, HEAD_EXPECT
    path = "docs/XQt68_API对齐矩阵_20261111.md"
    for a in argv[1:]:
        if a.startswith("--expect="):
            EXPECT = [int(x) for x in a.split("=", 1)[1].split(",")]
            HEAD_EXPECT = tuple(EXPECT[1:5])
        else:
            path = a
    lines = open(path, encoding="utf-8").read().split("\n")
    ok = True

    def bad(m):
        nonlocal ok
        ok = False
        print("  ✗", m)

    # ---------- ① 附录明细行是活账：先按 §分族明细 的类行/小计复算 ----------
    d0 = next(i for i, l in enumerate(lines) if l.startswith("## 分族明细"))
    d1 = next(i for i, l in enumerate(lines) if l.startswith("## 主要缺口聚类"))
    det, rows, sub, famname = [], [], None, None
    classrows = {}                     # (族键, 类名) → (基线, 一致, 映射, 未实现, 偏差, 范围外)
    famkey = None
    for l in lines[d0:d1]:
        if l.startswith("### "):
            if rows:
                t = [sum(r[i] for r in rows) for i in range(6)]
                if tuple(t) != sub:
                    bad("%s 类行求和%s≠小计%s" % (famname, t, sub))
                det.append(sub)
            famname = l[4:].split("—")[0].strip()
            mk = re.search(r"api-matrix/([a-z0-9\-]+)\.md", l)
            famkey = mk.group(1) if mk else famname
            rows, sub = [], None
            continue
        if not l.startswith("|"):
            continue
        c = [x.strip().strip("*") for x in l.strip().strip("|").split("|")]
        if len(c) < 7 or c[0] == "类" or not all(x.isdigit() for x in c[1:7]):
            continue
        if c[0] == "小计":
            sub = tuple(int(x) for x in c[1:7])
        else:
            row = tuple(int(x) for x in c[1:7])
            rows.append(row)
            cname = re.sub(r"（.*?）", "", c[0]).strip()
            classrows[(famkey, cname)] = row
    if rows:
        t = [sum(r[i] for r in rows) for i in range(6)]
        if tuple(t) != sub:
            bad("%s 类行求和%s≠小计%s" % (famname, t, sub))
        det.append(sub)
    tot = [sum(s[i] for s in det) for i in range(6)]
    print("① 分族明细 %d 族：类行求和==族小计 ✓；合计 = %s" % (len(det), tot))
    if tot != EXPECT:
        bad("分族明细合计 %s ≠ 期望 %s" % (tot, EXPECT))

    # ---------- ①b 附录明细行（活账）逐类复算 ⇒ 必须与 §分族明细 类行一致 ----------
    # 这一段是「四处同改」的强制点：早期复验器只对账派生账之间的自洽，
    # **不重算活账** ⇒ 活账（附录明细行）改了而派生账没改时全绿
    # （2026-11-21 实测：3 条「一致→映射」订正后复验器仍全绿）。
    a0 = next(i for i, l in enumerate(lines) if l.startswith("## 附录·object"))
    live = {}
    cfam = ccls = None
    CLSMAP = {"一致": 1, "映射": 2, "未实现": 3, "偏差": 4, "范围外": 5}
    for l in lines[a0:]:
        m = re.match(r"^## 附录·(\S+)", l)
        if m:
            cfam, ccls = m.group(1), None
            continue
        m = re.match(r"^## (X[A-Za-z0-9_]+)", l)
        if l.startswith("## ") and cfam:
            # 任何二级标题都要重置类上下文：像「## 附：`XSignalBlocker` …」
            # 这种非类标题若不重置，后续小节的行会被算到上一个类头上
            # （实测 XClass 被多算 5 行）。
            ccls = m.group(1) if m else None
            continue
        if not l.startswith("|"):
            continue
        c = [x.strip().strip("*") for x in l.strip().strip("|").split("|")]
        # ⚠ 先把**已转义**的 `\|` 保护起来再切列：矩阵里有一批合法转义
        # （`Select\|Current`、`MatchExactly\|MatchCaseSensitive`、
        # `Yes\|No`）⇒ 朴素 split("|") 会把它们当列分隔符 ⇒ 该行被整条
        # 跳过 ⇒ **误报「活账比类行少一行」**（实测 XItemSelectionModel
        # 27→26、XComboBox 76→75 两处假差，害得我一度改了本来正确的类行）。
        c = [x.strip().strip("*") for x in
             l.strip().strip("|").replace("\\|", "\x00").split("|")]
        c = [x.replace("\x00", "|") for x in c]
        # 行首**不要求**是反引号：明细表里有一批 `signal ...` / `slot ...`
        # 前缀的行（首列形如 "signal `void linkActivated(...)`（qlabel.h:111）"）
        # ⇒ 早先按「首列必须是反引号」判定会漏计这些行（实测 XLabel 少 2 条
        # 映射 ⇒ 一度误判成「类行陈旧」）。判据改为「第三列是分类词」。
        if len(c) < 4 or c[2] not in CLSMAP:
            continue
        if ccls is None:
            continue
        v = live.setdefault((cfam, ccls), [0] * 6)
        v[CLSMAP[c[2]]] += 1
        v[0] += 1 if c[2] != "范围外" else 0
    mism = 0
    for key, row in sorted(classrows.items()):
        lv = live.get(key)
        if lv is None:
            continue                       # 该类无明细行（X 独有等）⇒ 不参与
        if tuple(lv) != row:
            mism += 1
            bad("附录明细行 %s/%s 复算 %s ≠ 类行 %s" % (key[0], key[1], tuple(lv), row))
    print("①b 附录明细行逐类复算：%d 个类有明细行，%s" % (len(live), "全部一致 ✓" if not mism else "%d 处与类行不符" % mism))

    # ---------- ①c 附录各族的「## 汇总」类行（第五处）也要与明细行一致 ----------
    # 战役的「四处同改」实际有五处：附录明细行（活账）、附录各族的「## 汇总」
    # 类行、§分族明细类行、§分族小计表、全局汇总。早先只对账后四处 ⇒
    # 附录汇总表长期无人同步（实测 XTextDocument：附录汇总 36 一致 vs
    # §分族明细 39 一致）。这里把附录汇总表也纳入对账。
    sumrows = {}
    cfam = in_sum = None
    for l in lines[a0:]:
        m = re.match(r"^## 附录·(\S+)", l)
        if m:
            cfam, in_sum = m.group(1), False
            continue
        if l.startswith("## ") and cfam:
            in_sum = l.strip() == "## 汇总"
            continue
        if not in_sum or not l.startswith("|"):
            continue
        c = [x.strip().strip("*") for x in l.strip().strip("|").split("|")]
        if len(c) < 7 or c[0] in ("类", "合计"):
            continue
        nums = [x for x in c[1:] if x.isdigit()]
        if len(nums) == 6:
            # 标准列序：基线 | 一致 | 映射 | 未实现 | 偏差 | 范围外
            row = tuple(int(x) for x in nums)
        elif len(nums) == 7:
            # object 族 9 列：Qt 基线(含范围外) | 其中范围外 | 在范围内 |
            #             一致 | 映射 | 未实现 | 偏差
            row = (int(nums[2]), int(nums[3]), int(nums[4]), int(nums[5]),
                   int(nums[6]), int(nums[1]))
        else:
            continue
        # 类名归一：附录汇总表有的族写 `XComboBox（QComboBox）`、有的写裸名，
        # 而 live 的键一律来自 `## X<类名>` 标题（裸名）⇒ 不归一会**整族漏对账**
        # （2026-11-26 实测 combo 族三行陈旧 37/39、6/11、32/33 据此漏检）。
        kcls = re.sub(r"（[^）]*）", "", c[0]).strip()
        sumrows[(cfam, kcls)] = row
    mism2 = 0
    for key, row in sorted(sumrows.items()):
        lv = live.get(key)
        if lv is None:
            continue
        if tuple(lv) != row:
            mism2 += 1
            bad("附录汇总表 %s/%s 记 %s ≠ 明细行复算 %s" % (key[0], key[1], row, tuple(lv)))
    print("①c 附录各族汇总表：%d 个类，%s" % (len(sumrows), "全部一致 ✓" if not mism2 else "%d 处与明细行不符" % mism2))

    # ---------- ② 顶表（§分族小计表） ----------
    f0 = next(i for i, l in enumerate(lines) if l.startswith("### 分族小计表"))
    f1 = next(i for i, l in enumerate(lines) if l.startswith("## 分族明细"))
    famtab = []
    for l in lines[f0:f1]:
        if not l.startswith("|"):
            continue
        c = [x.strip().strip("*") for x in l.strip().strip("|").split("|")]
        if len(c) < 12:
            continue
        if all(x.isdigit() for x in c[4:10]):
            famtab.append(tuple(int(x) for x in c[4:10]))
    ft = famtab[:-1] if famtab and famtab[-1] == tuple(EXPECT) else famtab
    print("② 顶表族行数 =", len(ft))
    if [sum(r[i] for r in ft) for i in range(6)] != EXPECT:
        bad("顶表族行求和 ≠ 期望")
    for i, (a, b) in enumerate(zip(ft, det)):
        if a != b:
            bad("顶表第%d族 %s ≠ 分族明细 %s" % (i + 1, a, b))

    # ---------- ③ 附录各族的合计行 ----------
    a0 = next(i for i, l in enumerate(lines) if l.startswith("## 附录·object"))
    apps, cur = [], None
    for l in lines[a0:]:
        m = re.match(r"^## 附录·(\S+)", l)
        if m:
            cur = m.group(1)
        if re.match(r"^\|\s*\*{0,2}合计\*{0,2}\s*\|", l):
            c = [x.strip().strip("*") for x in l.strip().strip("|").split("|")]
            nums = [x for x in c if x.isdigit()]
            if len(nums) == 6:
                apps.append((cur, tuple(int(x) for x in nums)))
            elif len(nums) == 7:
                n = [int(x) for x in nums]
                apps.append((cur, (n[2], n[3], n[4], n[5], n[6], n[1])))
    print("③ 附录族合计行数 =", len(apps))
    for fam, v in apps:
        if fam in FAM_ORDER:
            e = det[FAM_ORDER.index(fam)]
            if v != e:
                bad("附录 %s 合计 %s ≠ 分族明细 %s" % (fam, v, e))
    missing = [f for f in FAM_ORDER if f not in [a[0] for a in apps]]
    if missing:
        bad("附录缺族合计行：%s" % missing)

    # ---------- ④ 头部口径 + 覆盖率 + 分母校验 ----------
    head = "\n".join(lines[:100])
    m = re.search(r"\*\*(\d+) 条一致、(\d+) 条映射、\s*\n> (\d+) 条未实现、(\d+) 条有意偏差", head)
    hv = tuple(int(x) for x in m.groups()) if m else None
    print("④ 头部口径 =", hv)
    if hv != HEAD_EXPECT:
        bad("头部口径 ≠ 期望 %s" % (HEAD_EXPECT,))
    beq = re.search(r"行为等价覆盖率 \*\*([\d.]+)%\*\*", head)
    if not beq or abs(float(beq.group(1)) - BEQ_EXPECT) > 0.005:
        bad("头部行为等价 ≠ %s%%" % BEQ_EXPECT)
    cov = re.search(r"功能覆盖率 \*\*([\d.]+)%\*\*", head)
    if not cov or abs(float(cov.group(1)) - COV_EXPECT) > 0.005:
        bad("头部功能覆盖 ≠ %s%%" % COV_EXPECT)
    den = re.search(r"分母校验：(\d+) \+ (\d+) \+ (\d+) \+ (\d+) = (\d+)", "\n".join(lines))
    if not den or tuple(int(x) for x in den.groups()) != (
            EXPECT[1], EXPECT[2], EXPECT[3], EXPECT[4], EXPECT[0]):
        bad("分母校验行 ≠ 期望")

    # ---------- ⑤ 偏差清单求和 ----------
    dv0 = next(i for i, l in enumerate(lines) if l.startswith("### 偏差分布与全部条目"))
    dv1 = next(i for i, l in enumerate(lines) if l.startswith("### 高影响偏差"))
    td = 0
    dist = {}                          # 类 → 偏差条数（供 ⑧ 逐类对账）
    for l in lines[dv0:dv1]:
        if not l.startswith("|"):
            continue
        c = [x.strip() for x in l.strip().strip("|").split("|")]
        if len(c) >= 2 and re.match(r"^\d+$", c[1]):
            td += int(c[1])
            dist[c[0].strip("*").strip()] = int(c[1])
    print("⑤ 偏差清单求和 =", td)
    if td != EXPECT[4]:
        bad("偏差清单求和 %d ≠ %d" % (td, EXPECT[4]))

    # ---------- ⑤b §全局汇总表（2026-11-21 补：此前不查 ⇒ 静默漂移）----------
    # 起因：该表的一致/映射两栏一度停在 1667/1100（早两批口径），
    # 而复验器只查附录明细行/类行/族小计/顶表/头部/偏差清单 ⇒ 无人发现。
    # 「复验器覆盖不到的表＝必然漂移的表」⇒ 本轮把它纳入对账。
    g0 = next(i for i, l in enumerate(lines) if l.startswith("## 全局汇总"))
    g1 = next(i for i, l in enumerate(lines) if l.startswith("### 分族小计表"))
    gsec = "\n".join(lines[g0:g1])
    gm = {}
    gpct = {}
    for l in gsec.split("\n"):
        if not l.startswith("|"):
            continue
        c = [x.strip() for x in l.strip().strip("|").split("|")]
        if len(c) < 2:
            continue
        label = c[0].replace("*", "")
        mm = re.search(r"(\d+(?:\.\d+)?)", c[1])
        if not mm:
            continue
        raw = mm.group(1)
        if "基线条目" in label:
            gm["基线"] = int(float(raw))
        elif label.startswith("一致"):
            gm["一致"] = int(float(raw))
        elif label.startswith("映射"):
            gm["映射"] = int(float(raw))
        elif label.startswith("未实现"):
            gm["未实现"] = int(float(raw))
        elif label.startswith("偏差"):
            gm["偏差"] = int(float(raw))
        elif label.startswith("范围外"):
            gm["范围外"] = int(float(raw))
        elif "功能覆盖率" in label:
            gpct["cov"] = float(raw)
        elif "行为等价覆盖率" in label:
            gpct["beq"] = float(raw)
    gv = tuple(gm.get(k, -1) for k in
              ("基线", "一致", "映射", "未实现", "偏差", "范围外"))
    print("⑤b 全局汇总表 =", gv)
    if gv != tuple(EXPECT):
        bad("全局汇总表 %s ≠ 期望 %s" % (gv, tuple(EXPECT)))
    if abs(gpct.get("beq", -1) - BEQ_EXPECT) > 0.005:
        bad("全局汇总表行为等价 ≠ %s%%" % BEQ_EXPECT)
    if abs(gpct.get("cov", -1) - COV_EXPECT) > 0.005:
        bad("全局汇总表功能覆盖 ≠ %s%%" % COV_EXPECT)

    # ---------- ⑥ 每族功能覆盖算术 ----------
    for l in lines:
        if re.match(r"^\|\s*(\*\*)?小计", l) or re.match(r"^\|\s*(\*\*)?合计", l):
            c = [x.strip().strip("*") for x in l.strip().strip("|").split("|")]
            nums = [x for x in c if x.isdigit()]
            pcts = [x for x in c if x.endswith("%")]
            if len(nums) >= 6 and pcts:
                if len(nums) == 7:   # object 族 9 列（含范围外/在范围内两列）
                    b, a, m2, w, p = (int(x) for x in nums[2:7])
                else:
                    b, a, m2, w, p = (int(x) for x in nums[:5])
                if a + m2 + w + p != b:
                    bad("行算术不成立：%s" % nums[:6])
                calc = 100.0 * (a + m2 + p) / b
                if abs(calc - float(pcts[0].rstrip("%"))) > 0.06:
                    bad("功能覆盖算术不符：算 %.2f%% 印 %s（%s）"
                        % (calc, pcts[0], nums[:6]))

    # ---------- ⑦ 分类税则（2026-11-25 用户裁定：形状差异计一致 / 行为差距计映射） ----------
    # 旧闸（2026-11-23）锁的是反方向：「init/create_ex 两段式构造、信号令牌、借用返回不得记一致」。
    # 2026-11-25 用户裁定**形状差异一律不扣分、记「一致」** ⇒ 旧闸作废，改为**对偶闸**：
    #   每一行「映射」的备注必须写明**行为差距**（命中下列措辞之一）；否则它只可能是形状差异，
    #   按新税则应记「一致」。
    # 撤销语境（`旧「…」`、`「…」` 后紧跟 作废/推翻/不成立/已过时/陈旧）先剔除再判——
    # 明细备注里大量「旧「仅状态承载」作废」型句子不代表现状（2026-11-25 实测 40 行）。
    # 范围声明（2026-11-29 AD-fix / AE-fix）：本 ⑦ 只扫**映射行**（查「映射是否写得有差距」），
    # **不扫一致行**；反向（一致行仍写行为差距）由 `qt68_matrix_audit.py --check=flip`
    # （⑧ flip-guard，提示级）覆盖——其词表含 有界差异/有界子集/超集/映射维持/
    # 保持映射/仍记映射，AE-fix 再扩 未接/子集/缺口/不可达/无消费端/仅回读/未落地/
    # 近似/简化；误翻可被提示复核，且**不改变本复验器退出码语义**。
    GAP_KW = ["仅状态", "未接线", "有界差异", "不可达", "不消费", "未镜像", "有界", "子集", "未接", "未派发"]
    GAP_EXTRA = [
        r"未消费|无消费|消费端缺失|无消费方|无消费端|没有消费|未被消费",
        r"未落地|未生效|不生效", r"缺口", r"尚未", r"未支持|不支持|未覆盖",
        r"简化", r"近似", r"超集", r"不冒充一致", r"行为差|语义差|时机差|不同|相反",
        r"未实现", r"不发射", r"不读|未读|不绘制|无绘制", r"无载荷", r"未建树|不建树",
        r"不接管", r"未登记", r"空操作桩|空壳|仅存|只存|仅回读|仅记录",
        r"不校验|未校验", r"不参与|未参与|不镜像",
    ]
    GAP_RE = [re.compile(p) for p in GAP_EXTRA]

    def strip_revoked(note):
        out = re.sub(r"旧(?:注|记|口径|表述)?「[^」]*」", "", note)

        def drop(m):
            tail = out[m.end():m.end() + 30]
            return "" if re.search(r"作废|推翻|不成立|已过时|陈旧|不再是", tail) else m.group(0)
        return re.sub(r"「[^」]*」", drop, out)

    bare = []
    n_map = 0
    a0v = next(i for i, l in enumerate(lines) if l.startswith("## 附录·object"))
    vfam = vcls = None
    for i in range(a0v, len(lines)):
        l = lines[i]
        m = re.match(r"^## 附录·(\S+)", l)
        if m:
            vfam, vcls = m.group(1), None
            continue
        if l.startswith("## ") and vfam:
            m2 = re.match(r"^## (X[A-Za-z0-9_]+)", l)
            vcls = m2.group(1) if m2 else None
            continue
        if not l.startswith("|"):
            continue
        c = [x.strip().strip("*") for x in
             l.strip().strip("|").replace("\\|", "\x00").split("|")]
        c = [x.replace("\x00", "|") for x in c]
        if len(c) < 4 or c[2] != "映射" or vcls is None:
            continue
        n_map += 1
        s = strip_revoked(c[3])
        hit = [k for k in GAP_KW if k in s] + [m.group(0) for p in GAP_RE
                                               for m in [p.search(s)] if m]
        if not hit:
            bare.append((i + 1, c[0].replace("`", "")[:60]))
    print("⑦ 分类税则（2026-11-25）：映射 %d 行，其中未写明行为差距 = %d 行"
          % (n_map, len(bare)))
    for v in bare[:10]:
        print("   行 %d  %s" % v)
    if bare:
        bad("映射行未写明行为差距 %d 行（新税则：形状差异应记一致）" % len(bare))

    # ---------- ⑧ 偏差最终处置二分（2026-11-23 定案；2026-11-24 缺口全关） ----------
    # 起因：偏差按性质二分——**7 条定案/安全刻意保留**（不改，只锁口径）+
    # **结构性缺口**（原 11 条 GAP-01…GAP-11：GAP-01 元对象簇永久放弃，
    # GAP-02…GAP-11 共 10 条已于 2026-11-24 前后全部落地关闭）。
    # 若二分只写在散文里，下一批会做错事：把定案当缺陷去「修」，或把缺口当
    # 分类错误去「翻正」。这里让二分表与偏差分布表**逐类对账**：
    #   · 表 A（定案）= 偏差分布表的**全部非零类**，逐类条数相等；
    #   · 表 B 保留**已关闭立项行**供追溯：编号列形如 `~~GAP-nn~~ 已关闭…`，
    #     逐行解析出 GAP 编号（完整集校验），且**已关闭条目的类不得再出现在
    #     偏差分布表的非零行**（翻了表 B 忘翻分布 = 本闸红）；
    #   · 在册（未关闭）缺口必须为 0。
    fd0 = next((i for i, l in enumerate(lines)
                if l.startswith("### 18 条偏差的最终处置")), None)
    if fd0 is None:
        bad("缺「18 条偏差的最终处置」小节（定案二分表）")
    else:
        fd1 = next(i for i in range(fd0 + 1, len(lines))
                   if lines[i].startswith("### "))
        keepc, closedc, gaps_closed, gaps_open, mode = {}, {}, [], [], None
        keep_apis, closed_apis = [], []
        for l in lines[fd0:fd1]:
            if not l.startswith("|"):
                # 表标题行决定后续行归到哪一类（表 A=定案 / 表 B=缺口）
                if "表 A" in l and "定案" in l:
                    mode = "keep"
                elif "表 B" in l and "缺口" in l:
                    mode = "gap"
                continue
            if mode is None:
                continue
            c = [x.strip().strip("*") for x in l.strip().strip("|").split("|")]
            if len(c) < 3 or not c[0].startswith("X"):
                continue
            api = c[1].strip("`").strip()
            if mode == "keep":
                keepc[c[0]] = keepc.get(c[0], 0) + 1
                keep_apis.append((c[0], api))
            else:
                num = re.search(r"GAP-(\d+)", c[2])
                closed = "已关闭" in c[2] or c[2].startswith("~~GAP-")
                if closed:
                    closedc[c[0]] = closedc.get(c[0], 0) + 1
                    closed_apis.append((c[0], api))
                    if num:
                        gaps_closed.append("GAP-%s" % num.group(1))
                    else:
                        bad("已关闭缺口行 %s/%s 解析不出 GAP 编号：%r"
                            % (c[0], c[1], c[2]))
                else:
                    if num:
                        gaps_open.append("GAP-%s" % num.group(1))
                    bad("缺口行 %s/%s 未标记已关闭（在册缺口须记 0）：%r"
                        % (c[0], c[1], c[2]))
        nk, nc, ng = sum(keepc.values()), sum(closedc.values()), len(gaps_open)
        print("⑧ 偏差二分：定案 %d / 已关闭缺口 %d / 在册缺口 %d（定案合计 %d）"
              % (nk, nc, ng, nk + ng))
        # 定案数：2026-11-24 定案收口批·二为 4；2026-12-11 第五波复核修复按
        # lane recommendClass 新增 4 条（XAbstractButton pressed/released 安全契约、
        # XCompleter currentIndex/splitPath scope 外锁停手）⇒ 8。
        if nk != 8:
            bad("定案/刻意保留 %d 条 ≠ 8（2026-11-24 定案 4 + 2026-12-11 第五波 4）" % nk)
        if ng != 0:
            bad("在册结构性缺口 %d 条 ≠ 0（GAP-01 放弃、GAP-02…GAP-11 已全关）" % ng)
        if nc != 8:
            bad("已关闭缺口立项行 %d 条 ≠ 8（GAP-02…06、08…10 追溯保留）" % nc)
        # 定案表内部不许重复；已关闭追溯行内部也不许重复。
        if len(set(keep_apis)) != nk:
            bad("定案表有重复条目：%s" % sorted(
                a for a in set(keep_apis) if keep_apis.count(a) > 1))
        if len(set(closed_apis)) != nc:
            bad("已关闭缺口表有重复条目：%s" % sorted(
                a for a in set(closed_apis) if closed_apis.count(a) > 1))
        # 已关闭缺口的 **API** 不得仍记入定案表（翻表 B 忘翻表 A=假账）。
        # 注意按 (类, API) 对账而非按类：同一类可同时有「已关闭的旧缺口」与
        # 「新登记的定案偏差」（如 XCompleter：GAP-05 setCompletionRole 已关闭，
        # 2026-12-11 新增 currentIndex/splitPath 两条 scope 外定案），按类判会把
        # 合法的同类别新偏差误报成 ghost。
        ghost = sorted(set(closed_apis) & set(keep_apis))
        if ghost:
            bad("已关闭缺口 API 仍记入定案表：%s" % ["%s/%s" % x for x in ghost])
        dpos = {k: v for k, v in dist.items() if v > 0}
        # 表 A（定案）= 偏差分布表全部非零类，逐类条数相等。
        if set(keepc) != set(dpos):
            bad("定案表类集合 %s ≠ 偏差分布表（非零）%s"
                % (sorted(keepc), sorted(dpos)))
        for k in sorted(set(keepc) & set(dpos)):
            if keepc[k] != dpos[k]:
                bad("类 %s 定案 %d 条 ≠ 偏差分布 %d 条" % (k, keepc[k], dpos[k]))
        # GAP 编号全集：02…06 + 08…10（GAP-01 永久放弃不立项、07/11 先期关闭）。
        want = ["GAP-%02d" % i for i in list(range(2, 7)) + list(range(8, 11))]
        seq = sorted(set(gaps_closed) | set(gaps_open))
        if seq != want:
            bad("GAP 编号全集 %s ≠ %s" % (seq, want))

    print()
    print("终验：", "全绿 ✅" if ok else "有红 ❌")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
