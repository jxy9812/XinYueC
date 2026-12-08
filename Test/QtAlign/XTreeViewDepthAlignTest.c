/**
 * @file       XTreeViewDepthAlignTest.c
 * @brief      XTreeView 层次语义 × Qt 6.8 QTreeView 对齐契约测试。
 * @details    对齐依据：
 *             - Qt 6.8.3 原文
 *               /home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/itemviews/qtreeview.cpp
 *               ：`expandToDepth` :2835-2874（清空 expandedIndexes →
 *               `viewItems[i].level <= (uint)depth` 逐行展开 → 差集发射
 *               expanded/collapsed）、`expandRecursively` :2768-2800
 *               （depth< -1 直接返回；depth=0 只展开该索引；缺省 -1 展开
 *               全部后代）、`logicalIndexForTree` :1350-1356
 *               （treePosition<0 ⇒ header->logicalIndex(0)）、`drawRow`
 *               :1797-1826（分支带矩形 = 树列 section 位置 + 缩进）、
 *               `itemDecorationAt` :3887-3907（命中要求
 *               `header->logicalIndexAt(pos.x)` == 树列）；
 *               qtreeview.h:96 setTreePosition / :126 expandRecursively /
 *               :128 expandToDepth。
 *             - 本机 Qt 6.8.0 offscreen 探针（QStandardItemModel，
 *               QT_QPA_PLATFORM=offscreen）实测：
 *               ① 扁平模型（3 顶层行、无子级）collapseAll 后分别
 *                  expandToDepth(0/1/2/-1/-2)：**每一行全部 isExpanded()==true**
 *                  （Qt 的 (uint)depth 让负数等价全展开；顶层 level=0 使
 *                  depth=0 即展开顶层）——任务书括号「depth=0 不展开」与
 *                  Qt 实现相反，按 Qt 实现取证；
 *               ② 三层嵌套模型：depth=0 只展开 T*（level 0），depth=1 展开
 *                  T*+C*，depth=2 展开到 G*；expandAll 后再
 *                  expandToDepth(1) 会把 G* 重新折叠（先清空展开集）；
 *               ③ 扁平模型 expandRecursively(row, 0/-1) 只把该行置展开，
 *                  其余行保持折叠；depth=-2 无任何变化；
 *               ④ 嵌套模型 treePosition=0 时子行第 0 列 visualRect
 *                  x=40/w=60，treePosition=1 时 x=0/w=100（缩进随树列
 *                  搬走）；indexAt 返回 x 所在列。
 *
 *             覆盖：
 *             ① expandToDepth 四种 depth 的逐行 expanded 状态（与扁平
 *                模型探针对拍：均全展开）＋depth 参与判定的结构证明
 *                （expandRecursively 只展开目标行的对照）；
 *             ② expandToDepth 的信号口径（状态变化差集发射；expandAll/
 *                collapseAll 批量置位不发射）；
 *             ③ expand/collapse/isExpanded/setExpanded 既有行为不变，
 *                expandAll/collapseAll 与 depth 语义互不污染；
 *             ④ setTreePosition 往返（含 -1 / 越界）、树列参与指示器
 *                命中（列带 + 树列偏移）、resizeColumnToContents 左缘
 *                偏移、离屏渲染的指示器像素列位置；
 *             ⑤ 扁平模型下缩进量恒 0（行层级 0）这一模型边界的显式登记。
 * @note       C99；模型/视图/图像全部释放；运行器 --leak-tolerance=0。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XTreeView.h"
#include "XAbstractItemView.h"
#include "XAbstractItemModel.h"
#include "XWidget.h"
#include "XObject.h"
#include "XObject_Protected.h"
#include "XEvent.h"
#include "XImage.h"

/* ==================== 通用助手 ==================== */

static int g_tvdExpandedHits;  /**< expanded 命中次数。 */
static int g_tvdCollapsedHits; /**< collapsed 命中次数。 */
static int g_tvdLastRow;       /**< 最近一次载荷行号。 */

/** @brief expanded(row) 槽。 */
static void tvd_expandedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_tvdExpandedHits;
    if (args) {
        XVarList_args_1(args, int, row);
        g_tvdLastRow = row;
    }
}

/** @brief collapsed(row) 槽。 */
static void tvd_collapsedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_tvdCollapsedHits;
    if (args) {
        XVarList_args_1(args, int, row);
        g_tvdLastRow = row;
    }
}

/** @brief 建视图 + 模型（rows×cols 空单元格），接好信号探针。
 * @return 视图；失败 NULL（调用方 XQ_REQUIRE 前置）。
 */
static XTreeView* tvd_create(XAbstractItemModel** outModel, int rows, int cols,
                             int width, int height)
{
    XTreeView* tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    if (!tv || !m) {
        if (tv) XClassDelete((XClass*)tv);
        if (m) XClassDelete((XClass*)m);
        return NULL;
    }
    XWidget_resize((XWidget*)tv, width, height);
    XAbstractItemModel_setDimension(m, rows, cols);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XObject_connect((XObject*)tv, XSignal(XTreeView_expanded_signal),
                    (XObject*)tv, tvd_expandedSlot,
                    XConnectionType_Direct);
    XObject_connect((XObject*)tv, XSignal(XTreeView_collapsed_signal),
                    (XObject*)tv, tvd_collapsedSlot,
                    XConnectionType_Direct);
    g_tvdExpandedHits = 0;
    g_tvdCollapsedHits = 0;
    g_tvdLastRow = -1;
    *outModel = m;
    return tv;
}

/** @brief 给 rows×cols 网格的每个 (row,col) 挂「根节点 + 一个子节点」。
 *
 *  @details 本库模型是「平铺单元格 + 节点树」双承载：
 *           `XAbstractItemModel_hasChildrenAt(row,col)` 对**平铺**索引恒
 *           false（Qt 基类缺省 `rowCount(index) > 0` 在扁平模型上也是
 *           false），而 `hasChildrenAtIndex` 走节点子表。要让展开指示器
 *           可观察（绘制与命中的 V3 门：无子条目 ⇒ 无指示器，对标 Qt
 *           qtreeview.cpp:1480-1495 / :3909-3934），测试模型必须让该
 *           (row,col) 在节点树里有子节点。
 *
 *  @param m    目标模型（可空）。
 *  @param rows 行数。 @param cols 列数。
 */
static void tvd_attachChildren(XAbstractItemModel* m, int rows, int cols)
{
    int r;
    int c;
    if (!m) return;
    for (r = 0; r < rows; ++r) {
        for (c = 0; c < cols; ++c) {
            XModelIndex idx;
            int id = XAbstractItemModel_appendTreeNode(m, NULL, r, c);
            if (id < 0) continue;
            idx = XAbstractItemModel_indexTree(m, r, c, NULL);
            if (!XModelIndex_isValid(&idx)) continue;
            (void)XAbstractItemModel_appendTreeNode(m, &idx, 0, 0);
        }
    }
}

/** @brief 逐行断言全部展开状态（Qt 探针的逐行结果）。
 * @return 全部符合返回 true（失败已由 XQ_CHECK 记录）。
 */
static bool tvd_allRowsExpanded(const XTreeView* tv, int rows, bool want)
{
    int r;
    bool ok = true;
    for (r = 0; r < rows; ++r) {
        if (XTreeView_isExpanded(tv, r) != want) ok = false;
    }
    return ok;
}

/** @brief 注入一次左键按下（同 XScrollBarAlignTest 的 sb_press 范式）。
 * @return 事件是否被接受。
 */
static bool tvd_click(XTreeView* tv, int x, int y)
{
    XMouseEvent me;
    XPoint p = { x, y };
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                     XMouseButton_LeftButton, 0, p);
    XObject_event_base((XObject*)tv, (XEvent*)&me);
    return XEvent_isAccepted((XEvent*)&me);
}

/** @brief 统计图像指定区域内等于给定 ARGB 的像素数。 */
static int tvd_countColor(const XImage* image, int x0, int y0, int x1, int y1,
                          uint32_t argb)
{
    int x;
    int y;
    int count = 0;
    for (y = y0; y < y1; ++y) {
        for (x = x0; x < x1; ++x) {
            if (XImage_pixel(image, x, y) == argb) ++count;
        }
    }
    return count;
}

#define TVD_INDICATOR_COLOR 0xFF888888u /**< paintEvent 指示器笔色。 */
#define TVD_ROW0_Y0 20                  /**< 表头带下缘：行 0 起点。 */
#define TVD_ROW0_Y1 44                  /**< 行 0 终点（行高 24）。 */
#define TVD_ROW0_Y 32                   /**< 行 0 指示器中心 y。 */

/* ==================== ① expandToDepth：四种 depth × 逐行状态 ============ */

XQ_TEST(XTreeViewDepth, expandToDepthFlat)
{
    XAbstractItemModel* m = NULL;
    XTreeView* tv = tvd_create(&m, 5, 2, 400, 200);
    XQ_REQUIRE(tv != NULL && m != NULL);

    /* 初始缺省折叠（行状态表初值 false）。 */
    XQ_CHECK(!XTreeView_isExpanded(tv, 0));
    XTreeView_collapseAll(tv);
    XQ_CHECK_MSG(tvd_allRowsExpanded(tv, 5, false), "collapseAll 后全折叠");

    /* Qt 6.8.0 探针（扁平模型）：expandToDepth(0/1/2/-1/-2) 均令每一行
     * isExpanded()==true。任务书括号「depth=0 不展开、depth=1 展开顶层」
     * 与 Qt 原文 `level <= (uint)depth`（顶层 level=0）相反，按 Qt 实现。 */
    XTreeView_expandToDepth(tv, 0);
    XQ_CHECK_MSG(tvd_allRowsExpanded(tv, 5, true),
                 "expandToDepth(0)：扁平模型每行 expanded（Qt 探针同）");

    XTreeView_collapseAll(tv);
    XQ_CHECK(tvd_allRowsExpanded(tv, 5, false));
    XTreeView_expandToDepth(tv, 1);
    XQ_CHECK_MSG(tvd_allRowsExpanded(tv, 5, true),
                 "expandToDepth(1)：扁平模型每行 expanded（Qt 探针同）");

    XTreeView_collapseAll(tv);
    XTreeView_expandToDepth(tv, 2);
    XQ_CHECK_MSG(tvd_allRowsExpanded(tv, 5, true),
                 "expandToDepth(2)：扁平模型每行 expanded（Qt 探针同）");

    XTreeView_collapseAll(tv);
    XTreeView_expandToDepth(tv, -1);
    XQ_CHECK_MSG(tvd_allRowsExpanded(tv, 5, true),
                 "expandToDepth(-1)：展开全部（Qt (uint) 强转，探针同）");

    XTreeView_collapseAll(tv);
    XTreeView_expandToDepth(tv, -2);
    XQ_CHECK_MSG(tvd_allRowsExpanded(tv, 5, true),
                 "expandToDepth(-2)：Qt 对一切负 depth 全展开（探针同）");

    /* 边界安全：空模型/无模型不崩。 */
    XTreeView_expandToDepth(NULL, 1);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== ② expandToDepth 信号口径 ========================= */

XQ_TEST(XTreeViewDepth, expandToDepthSignals)
{
    XAbstractItemModel* m = NULL;
    XTreeView* tv = tvd_create(&m, 4, 1, 300, 160);
    XQ_REQUIRE(tv != NULL && m != NULL);

    XTreeView_collapseAll(tv);
    g_tvdExpandedHits = 0;
    g_tvdCollapsedHits = 0;
    g_tvdLastRow = -1;

    /* 折叠态 expandToDepth(0)：4 行全部由折叠转展开 ⇒ 4 次 expanded
     * （Qt 6.8.3 :2852-2871 按新旧集合差集逐项发射）。 */
    XTreeView_expandToDepth(tv, 0);
    XQ_EQ_I64(g_tvdExpandedHits, 4);
    XQ_EQ_I64(g_tvdCollapsedHits, 0);

    /* 已全展开再调用：无状态变化 ⇒ 不重复发射。 */
    XTreeView_expandToDepth(tv, 0);
    XQ_EQ_I64(g_tvdExpandedHits, 4);
    XQ_EQ_I64(g_tvdCollapsedHits, 0);

    /* expandAll 是批量置位：不发单行信号（既有口径，未污染）。 */
    XTreeView_collapseAll(tv);
    g_tvdExpandedHits = 0;
    g_tvdCollapsedHits = 0;
    XTreeView_expandAll(tv);
    XQ_EQ_I64(g_tvdExpandedHits, 0);
    XQ_EQ_I64(g_tvdCollapsedHits, 0);

    /* expandAll 后 expandToDepth(0)：目标状态 == 现状 ⇒ 不发射。 */
    XTreeView_expandToDepth(tv, 0);
    XQ_EQ_I64(g_tvdExpandedHits, 0);
    XQ_EQ_I64(g_tvdCollapsedHits, 0);

    /* collapseAll 后再 expandToDepth(-1)：同 expandToDepth(0) 的差集发射。 */
    XTreeView_collapseAll(tv);
    g_tvdExpandedHits = 0;
    g_tvdCollapsedHits = 0;
    XTreeView_expandToDepth(tv, -1);
    XQ_EQ_I64(g_tvdExpandedHits, 4);
    XQ_EQ_I64(g_tvdCollapsedHits, 0);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== ③ expand/collapse 既有行为 + 与 depth 互不污染 ==== */

XQ_TEST(XTreeViewDepth, expandFamilyIsolation)
{
    XAbstractItemModel* m = NULL;
    XTreeView* tv = tvd_create(&m, 3, 2, 300, 160);
    XQ_REQUIRE(tv != NULL && m != NULL);

    /* expand/collapse/isExpanded/setExpanded 行为不变：单行、幂等、
     * 状态变化才发信号。 */
    XQ_CHECK(!XTreeView_isExpanded(tv, 1));
    XTreeView_expand(tv, 1);
    XQ_CHECK(XTreeView_isExpanded(tv, 1));
    XQ_EQ_I64(g_tvdExpandedHits, 1);
    XQ_EQ_I64(g_tvdLastRow, 1);
    XTreeView_expand(tv, 1);
    XQ_EQ_I64(g_tvdExpandedHits, 1);
    XTreeView_collapse(tv, 1);
    XQ_CHECK(!XTreeView_isExpanded(tv, 1));
    XQ_EQ_I64(g_tvdCollapsedHits, 1);
    XTreeView_collapse(tv, 1);
    XQ_EQ_I64(g_tvdCollapsedHits, 1);
    XTreeView_setExpanded(tv, 2, true);
    XQ_CHECK(XTreeView_isExpanded(tv, 2));
    XTreeView_setExpanded(tv, 2, false);
    XQ_CHECK(!XTreeView_isExpanded(tv, 2));

    /* expandAll 与 depth 互不污染：expandAll 后 depth 调用不折叠任何行；
     * collapseAll 后 depth 调用照常展开。 */
    XTreeView_expandAll(tv);
    XQ_CHECK(tvd_allRowsExpanded(tv, 3, true));
    XTreeView_expandToDepth(tv, 0);
    XQ_CHECK_MSG(tvd_allRowsExpanded(tv, 3, true),
                 "expandAll 后 expandToDepth(0) 不得折叠（Qt 扁平探针同）");
    XTreeView_collapseAll(tv);
    XQ_CHECK(tvd_allRowsExpanded(tv, 3, false));
    XTreeView_expandToDepth(tv, 0);
    XQ_CHECK(tvd_allRowsExpanded(tv, 3, true));

    /* 越界行安全（expand/collapse 既有守卫不变）。 */
    XTreeView_expand(tv, 99);
    XQ_CHECK(!XTreeView_isExpanded(tv, 99));
    XTreeView_expandToDepth(tv, 0);
    XQ_CHECK(tvd_allRowsExpanded(tv, 3, true));

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== ④ expandRecursively（depth 语义的对照证据） ====== */

XQ_TEST(XTreeViewDepth, expandRecursivelyFlat)
{
    XAbstractItemModel* m = NULL;
    XTreeView* tv = tvd_create(&m, 3, 1, 300, 160);
    XQ_REQUIRE(tv != NULL && m != NULL);

    /* Qt 6.8.0 探针：扁平模型 expandRecursively(row) 只把该行置展开，
     * 其余行保持折叠（旧实现收敛为 expandAll 是可观察偏差，已纠正）。 */
    XTreeView_collapseAll(tv);
    g_tvdExpandedHits = 0;
    XTreeView_expandRecursively(tv, 1);
    XQ_CHECK_MSG(XTreeView_isExpanded(tv, 1) &&
                     !XTreeView_isExpanded(tv, 0) &&
                     !XTreeView_isExpanded(tv, 2),
                 "expandRecursively(1) 只展开第 1 行（Qt 探针同）");
    XQ_EQ_I64(g_tvdExpandedHits, 1);
    XQ_EQ_I64(g_tvdLastRow, 1);

    /* 幂等：已展开再调用不重复发射。 */
    XTreeView_expandRecursively(tv, 1);
    XQ_EQ_I64(g_tvdExpandedHits, 1);

    /* 越界/负行：无变化无信号。 */
    XTreeView_expandRecursively(tv, 99);
    XTreeView_expandRecursively(tv, -1);
    XQ_EQ_I64(g_tvdExpandedHits, 1);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== ⑤ setTreePosition 往返 ============================ */

XQ_TEST(XTreeViewDepth, treePositionRoundTrip)
{
    XAbstractItemModel* m = NULL;
    XTreeView* tv = tvd_create(&m, 2, 3, 300, 120);
    XQ_REQUIRE(tv != NULL && m != NULL);

    XQ_EQ_I64(XTreeView_treePosition(tv), 0); /* Qt 探针：缺省 0。 */
    XTreeView_setTreePosition(tv, 2);
    XQ_EQ_I64(XTreeView_treePosition(tv), 2);
    XTreeView_setTreePosition(tv, 1);
    XQ_EQ_I64(XTreeView_treePosition(tv), 1);
    XTreeView_setTreePosition(tv, -1);
    XQ_EQ_I64(XTreeView_treePosition(tv), -1); /* 负数原样保存（Qt 同）。 */
    XTreeView_setTreePosition(tv, 0);
    XQ_EQ_I64(XTreeView_treePosition(tv), 0);
    /* 越界列原样保存（Qt 只存 int）；绘制侧解析为「无树列」。 */
    XTreeView_setTreePosition(tv, 9);
    XQ_EQ_I64(XTreeView_treePosition(tv), 9);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== ⑥ 树列参与列偏移 / 指示器命中 ==================== */

XQ_TEST(XTreeViewDepth, treeColumnHitAndOffset)
{
    XAbstractItemModel* m = NULL;
    XTreeView* tv = tvd_create(&m, 2, 3, 300, 120);
    int w0Tree0;
    int w0Tree1;
    int w1Tree0;
    int w1Tree1;
    int indent;
    XQ_REQUIRE(tv != NULL && m != NULL);

    /* [2026-11-24 V3] 指示器**只对 hasChildren(index) 为真的行存在**
     * （Qt qtreeview.cpp:1480-1495 drawRow / :3909-3934 itemDecorationRect）。
     * 平铺模型 hasChildren(index)==false ⇒ 没有指示器可命中；本用例要测
     * 「指示器随树列搬移」，先给全网格挂子节点让指示器存在。 */
    tvd_attachChildren(m, 2, 3);

    /* 3 列等宽自动铺满 300 ⇒ 列 x = 0/100/200（与 columnViewportPosition
     * 同口径，现有套件已锁）。 */
    XQ_EQ_I64(XTreeView_columnViewportPosition(tv, 0), 0);
    XQ_EQ_I64(XTreeView_columnViewportPosition(tv, 1), 100);
    XQ_EQ_I64(XTreeView_columnViewportPosition(tv, 2), 200);
    indent = XTreeView_indentation(tv);
    XQ_EQ_I64(indent, 20);

    /* 指示器命中随树列搬移：treePosition=0 时箭头中心 x = 0+20+4 = 24。 */
    XTreeView_collapseAll(tv);
    XTreeView_setTreePosition(tv, 0);
    (void)tvd_click(tv, indent + 4, TVD_ROW0_Y);
    XQ_CHECK_MSG(XTreeView_isExpanded(tv, 0),
                 "treePosition=0：x=24（列 0 缩进带）命中指示器");

    XTreeView_collapseAll(tv);
    (void)tvd_click(tv, 100 + indent + 4, TVD_ROW0_Y);
    XQ_CHECK_MSG(!XTreeView_isExpanded(tv, 0),
                 "treePosition=0：x=124（列 1 左缘）不命中（树列带外）");

    /* treePosition=1：箭头搬到列 1（x = 100+20+4 = 124），列 0 左缘失效。 */
    XTreeView_setTreePosition(tv, 1);
    XTreeView_collapseAll(tv);
    (void)tvd_click(tv, indent + 4, TVD_ROW0_Y);
    XQ_CHECK_MSG(!XTreeView_isExpanded(tv, 0),
                 "treePosition=1：x=24 不命中（树列已移到列 1）");
    (void)tvd_click(tv, 100 + indent + 4, TVD_ROW0_Y);
    XQ_CHECK_MSG(XTreeView_isExpanded(tv, 0),
                 "treePosition=1：x=124 命中（树列参与命中计算）");

    /* 行 1 同口径（y = 表头 20 + 行高 24 + 12 = 56）。 */
    XTreeView_collapseAll(tv);
    (void)tvd_click(tv, 100 + indent + 4, TVD_ROW0_Y + 24);
    XQ_CHECK_MSG(XTreeView_isExpanded(tv, 1),
                 "treePosition=1：行 1 的指示器按树列列偏移命中");

    /* 树列隐藏 ⇒ 分支不绘制也不可命中（Qt itemDecorationAt 的
     * logicalIndexAt(pos.x)==树列 前置在隐藏 section 上不成立）。 */
    XTreeView_setColumnHidden(tv, 1, true);
    XTreeView_collapseAll(tv);
    (void)tvd_click(tv, 100 + indent + 4, TVD_ROW0_Y);
    XQ_CHECK_MSG(!XTreeView_isExpanded(tv, 0),
                 "树列隐藏：原命中点不再展开（对齐 Qt 命中前置）");
    XTreeView_setColumnHidden(tv, 1, false);

    /* treePosition=2：箭头在 x = 200+20+4 = 224。 */
    XTreeView_setTreePosition(tv, 2);
    XTreeView_collapseAll(tv);
    (void)tvd_click(tv, 200 + indent + 4, TVD_ROW0_Y);
    XQ_CHECK_MSG(XTreeView_isExpanded(tv, 0),
                 "treePosition=2：x=224 命中（列偏移 = 列 2 起点）");

    /* 树列越界（3 列视图设 9）⇒ 无分支可命中（Qt 逻辑列不存在）。 */
    XTreeView_setTreePosition(tv, 9);
    XTreeView_collapseAll(tv);
    (void)tvd_click(tv, indent + 4, TVD_ROW0_Y);
    (void)tvd_click(tv, 100 + indent + 4, TVD_ROW0_Y);
    (void)tvd_click(tv, 200 + indent + 4, TVD_ROW0_Y);
    XQ_CHECK_MSG(!XTreeView_isExpanded(tv, 0),
                 "treePosition 越界：任何列左缘都不命中（无树列）");

    /* resizeColumnToContents 的文本左缘与树列同源：
     * 树列 = indent+12、非树列 = 4 ⇒ 同一列在树列/非树列下宽度差
     * 恒为 indent+8（20+8=28），与字体重测结果无关。 */
    XAbstractItemModel_setData_2(m, 0, 0, "abcdef");
    XAbstractItemModel_setData_2(m, 0, 1, "abcdef");
    XTreeView_setColumnWidth(tv, 0, 0);
    XTreeView_setTreePosition(tv, 0);
    XTreeView_resizeColumnToContents(tv, 0);
    w0Tree0 = XTreeView_columnWidth(tv, 0);
    XTreeView_setColumnWidth(tv, 0, 0);
    XTreeView_setTreePosition(tv, 1);
    XTreeView_resizeColumnToContents(tv, 0);
    w0Tree1 = XTreeView_columnWidth(tv, 0);
    XQ_CHECK_MSG(w0Tree0 - w0Tree1 == indent + 8,
                 "列 0 在树列下多预留缩进：%d - %d == %d",
                 w0Tree0, w0Tree1, indent + 8);

    XTreeView_setColumnWidth(tv, 1, 0);
    XTreeView_resizeColumnToContents(tv, 1);
    w1Tree1 = XTreeView_columnWidth(tv, 1);
    XTreeView_setColumnWidth(tv, 1, 0);
    XTreeView_setTreePosition(tv, 0);
    XTreeView_resizeColumnToContents(tv, 1);
    w1Tree0 = XTreeView_columnWidth(tv, 1);
    XQ_CHECK_MSG(w1Tree1 - w1Tree0 == indent + 8,
                 "列 1 作为树列时多预留缩进：%d - %d == %d",
                 w1Tree1, w1Tree0, indent + 8);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== ⑦ 离屏渲染：指示器像素列随树列搬移 ============== */

XQ_TEST(XTreeViewDepth, treeColumnPaintOffset)
{
    XAbstractItemModel* m = NULL;
    XTreeView* tv;
    XImage* shot;
    int bandA; /* 列 0 缩进带 [20,29) 内的指示器像素。 */
    int bandB; /* 列 1 缩进带 [120,129) 内的指示器像素。 */
    int bandC; /* 列 2 缩进带 [220,229) 内的指示器像素。 */
    tv = tvd_create(&m, 3, 3, 300, 120);
    XQ_REQUIRE(tv != NULL && m != NULL);
    /* [2026-11-24 V3] 同 treeColumnHitAndOffset：指示器以
     * hasChildren(index) 为存在前提（Qt drawRow 的 State_Children 门），
     * 平铺模型没有指示器 ⇒ 先挂节点子表。 */
    tvd_attachChildren(m, 3, 3);
    /* 空文本模型：行内除指示器与行分隔线外无其他笔迹，像素判据干净。
     * 平铺显示下缩进量恒为 1×indentation（行层级 0，rootIsDecorated），
     * 但**分支带所在列**随 treePosition 搬移——这正是本用例的可观察面。 */
    XTreeView_setTreePosition(tv, 0);
    shot = XWidget_grab((const XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    bandA = tvd_countColor(shot, 20, TVD_ROW0_Y0, 29, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    bandB = tvd_countColor(shot, 120, TVD_ROW0_Y0, 129, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    bandC = tvd_countColor(shot, 220, TVD_ROW0_Y0, 229, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    XClassDelete((XClass*)shot);
    XQ_CHECK_MSG(bandA > 0, "treePosition=0：指示器画在列 0 缩进带（%d px）",
                 bandA);
    XQ_CHECK_MSG(bandB == 0 && bandC == 0,
                 "treePosition=0：列 1/2 缩进带无指示器（%d/%d px）",
                 bandB, bandC);

    XTreeView_setTreePosition(tv, 1);
    shot = XWidget_grab((const XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    bandA = tvd_countColor(shot, 20, TVD_ROW0_Y0, 29, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    bandB = tvd_countColor(shot, 120, TVD_ROW0_Y0, 129, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    bandC = tvd_countColor(shot, 220, TVD_ROW0_Y0, 229, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    XClassDelete((XClass*)shot);
    XQ_CHECK_MSG(bandB > 0 && bandA == 0 && bandC == 0,
                 "treePosition=1：指示器搬到列 1 缩进带（A=%d B=%d C=%d）",
                 bandA, bandB, bandC);

    /* 扁平模型边界的显式登记：可见行层级恒 0 ⇒ 三行的指示器都落在
     * **同一列偏移**，树列左侧不得出现逐行缩进笔迹（Qt 对照：嵌套模型
     * 中 level=1 行的第 0 列 item rect 会右移 40px）。 */
    {
        int rowIdx;
        int perRowMarks = 0;
        int leftMarks = 0;
        shot = XWidget_grab((const XWidget*)tv);
        XQ_REQUIRE(shot != NULL);
        for (rowIdx = 0; rowIdx < 3; ++rowIdx) {
            int ry0 = TVD_ROW0_Y0 + rowIdx * 24;
            int ry1 = ry0 + 24;
            if (tvd_countColor(shot, 120, ry0, 129, ry1,
                               TVD_INDICATOR_COLOR) > 0)
                ++perRowMarks;
            leftMarks += tvd_countColor(shot, 0, ry0, 120, ry1,
                                        TVD_INDICATOR_COLOR);
        }
        XClassDelete((XClass*)shot);
        XQ_CHECK_MSG(perRowMarks == 3,
                     "扁平模型：3 行指示器同列（逐行缩进恒 0，命中 %d/3 行）",
                     perRowMarks);
        XQ_CHECK_MSG(leftMarks == 0,
                     "扁平模型：树列左侧无逐行缩进笔迹（%d px）", leftMarks);
    }

    XTreeView_setTreePosition(tv, 2);
    shot = XWidget_grab((const XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    bandA = tvd_countColor(shot, 20, TVD_ROW0_Y0, 29, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    bandB = tvd_countColor(shot, 120, TVD_ROW0_Y0, 129, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    bandC = tvd_countColor(shot, 220, TVD_ROW0_Y0, 229, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    XClassDelete((XClass*)shot);
    XQ_CHECK_MSG(bandC > 0 && bandA == 0 && bandB == 0,
                 "treePosition=2：指示器搬到列 2 缩进带（A=%d B=%d C=%d）",
                 bandA, bandB, bandC);

    /* 树列隐藏 ⇒ 指示器不绘制（对齐 Qt：隐藏 section 上分支不可见）。 */
    XTreeView_setColumnHidden(tv, 2, true);
    shot = XWidget_grab((const XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    bandC = tvd_countColor(shot, 150, TVD_ROW0_Y0, 159, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    bandB = tvd_countColor(shot, 20, TVD_ROW0_Y0, 29, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    XClassDelete((XClass*)shot);
    /* 列 2 隐藏后可见列为 0/1，各 150 宽；列 1 左缘 150 ⇒ 指示器应在
     * 150+24=174，而不是旧列 2 的 224。此处只判「旧位置与列 0 带无笔迹」，
     * 且树列隐藏时整条分支带消失 ⇒ 两个带都必须为 0。 */
    XQ_CHECK_MSG(bandC == 0 && bandB == 0,
                 "树列隐藏：分支不绘制（A=%d 旧列2带=%d）", bandB, bandC);
    XTreeView_setColumnHidden(tv, 2, false);

    /* 越界树列 ⇒ 无分支（列号不存在，Qt 同）。 */
    XTreeView_setTreePosition(tv, 9);
    shot = XWidget_grab((const XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    bandA = tvd_countColor(shot, 20, TVD_ROW0_Y0, 29, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    bandB = tvd_countColor(shot, 120, TVD_ROW0_Y0, 129, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    bandC = tvd_countColor(shot, 220, TVD_ROW0_Y0, 229, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    XClassDelete((XClass*)shot);
    XQ_CHECK_MSG(bandA == 0 && bandB == 0 && bandC == 0,
                 "treePosition 越界：任何列都不画分支（%d/%d/%d px）",
                 bandA, bandB, bandC);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== ⑧ V3：展开指示器以 hasChildren 为存在前提 ============ */

/**
 * @brief 展开指示器**只在 hasChildren(index) 为真时绘制/可命中**。
 *
 * 依据（Qt 6.8.3 原文）：
 *  - `QTreeViewPrivate::drawRow` 的
 *    `if (model->hasChildren(index) && (rootIsDecorated || itemsExpandable))`
 *    （qtreeview.cpp:1480-1495，`State_Children` 同时决定样式画 +/- ）；
 *  - `QTreeViewPrivate::itemDecorationRect` 的
 *    `if (viewItemIndex < 0 || !hasVisibleChildren(...)) return QRect();`
 *    （qtreeview.cpp:3909-3934）⇒ 命中区同样不存在。
 *  本库模型 `hasChildrenAt(row,col)` 平铺恒 false（Qt 基类缺省
 *  `rowCount(index) > 0` 在扁平模型上亦 false），节点树模型走
 *  `hasChildrenAtIndex`（节点子表）。
 *
 * 本用例锁三件事（**改前这三条都是反的**——旧实现给每个可见行都画
 * +/- 并把缩进带当命中区）：
 *  ① 平铺模型（不挂节点）：整幅离屏图在指示器笔色上**零像素**；
 *  ② 平铺模型：点缩进带不展开、不发 expanded 信号；
 *  ③ 同模型挂上节点子表后：指示器出现（同位置有笔色）且点击可展开
 *     （证明门是 hasChildren，不是把整条分支带关死）。
 */
XQ_TEST(XTreeViewDepth, indicatorRequiresModelChildren)
{
    XAbstractItemModel* m = NULL;
    XTreeView* tv = tvd_create(&m, 2, 2, 200, 96);
    XImage* shot;
    int marks;
    int indent;
    XQ_REQUIRE(tv != NULL && m != NULL);
    indent = XTreeView_indentation(tv);
    XQ_EQ_I64(indent, 20);

    /* ① 平铺模型（无节点子表）⇒ 指示器零像素（整行带扫一遍比只扫
     *    缩进带更狠：任何位置都不许出现指示器笔色）。 */
    XTreeView_setTreePosition(tv, 0);
    shot = XWidget_grab((const XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    marks = tvd_countColor(shot, 0, TVD_ROW0_Y0, 200, TVD_ROW0_Y0 + 2 * 24,
                           TVD_INDICATOR_COLOR);
    XClassDelete((XClass*)shot);
    XQ_CHECK_MSG(marks == 0,
                 "平铺模型（hasChildren==false）：不得绘制展开指示器（%d px）",
                 marks);

    /* ② 平铺模型：缩进带命中点不展开、不发信号。 */
    g_tvdExpandedHits = 0;
    (void)tvd_click(tv, indent + 4, TVD_ROW0_Y);
    XQ_CHECK_MSG(!XTreeView_isExpanded(tv, 0),
                 "平铺模型：缩进带点击不得展开（指示器不存在）");
    XQ_EQ_I64(g_tvdExpandedHits, 0);

    /* ③ 挂节点子表（hasChildren(index)==true）⇒ 指示器出现且可命中。 */
    tvd_attachChildren(m, 2, 2);
    shot = XWidget_grab((const XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    marks = tvd_countColor(shot, 20, TVD_ROW0_Y0, 29, TVD_ROW0_Y1,
                           TVD_INDICATOR_COLOR);
    XClassDelete((XClass*)shot);
    XQ_CHECK_MSG(marks > 0,
                 "hasChildren==true：指示器必须绘制（缩进带 %d px）", marks);
    g_tvdExpandedHits = 0;
    (void)tvd_click(tv, indent + 4, TVD_ROW0_Y);
    XQ_CHECK_MSG(XTreeView_isExpanded(tv, 0),
                 "hasChildren==true：缩进带点击必须展开");
    XQ_EQ_I64(g_tvdExpandedHits, 1);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
