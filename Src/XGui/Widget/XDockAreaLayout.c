/******************************************************************************
 * @file       XDockAreaLayout.c
 * @brief      停靠区布局内核实现（Qt QDockAreaLayout 的 C 等价物）。
 * @details    fit 单实现（对标 QDockAreaLayoutInfo::fitItems，
 *             qdockarealayout.cpp:576-611），平铺退化 = 数学恒等：
 *             无嵌套 CELL 时树=区根直挂 N 普通叶、sep=0，分配公式与原
 *             XMainWindow.c xmw_layoutDockColumn/Row 逐条相同——固定值
 *             优先（槽位覆盖/保留尺寸）、总量超限按比例压缩、自动项均
 *             分、末位吃整数余量、保留尺寸真实布局消费后清零；探针两条
 *             特例逐条保留（假想区域豁免浮动/隐藏、探针面板跨向取槽位
 *             不取保留尺寸、探针只读）。见 XDockAreaLayout.h 总述。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "XDockAreaLayout.h"
#if XGUI_ON
#if XWIDGET_ON && XMAINWINDOW_ON && XDOCKWIDGET_ON

#include "XMemory.h"
#include "XClass.h" /* XCLASS_DEFAULT_MEMORY_TYPE（条目与子项向量同源分配）。 */

/* 单层 CELL 参与条目收集上限：停靠区直接子项超过该数在真实场景不存在
 * （测试矩阵最多个位数面板）；防劣化输入写穿栈，超限部分不参与布局。 */
#define XDL_MAX_SLOTS 128

/* ==================== 区码映射（与 XMainWindow.c xmw_dockAreaIndex
 *    同序同值：本模块不反向包含宿主实现，独立落一份并注释互指） ==== */

/** @brief 停靠区码 → 区根下标（0=Left/1=Right/2=Top/3=Bottom）。 */
static int xdlAreaIndexOf(int area)
{
    if (area == (int)XDockWidgetArea_Left) return 0;
    if (area == (int)XDockWidgetArea_Right) return 1;
    if (area == (int)XDockWidgetArea_Top) return 2;
    if (area == (int)XDockWidgetArea_Bottom) return 3;
    return -1;
}

/** @brief 区根下标 → 区根 CELL 方向（Left/Right=纵排列、Top/Bottom=横
 *         排行；与 xmw_layout 的列/行口径一致）。 */
static int xdlAreaRootOrient(int areaIndex)
{
    return (areaIndex == 0 || areaIndex == 1) ? XDL_VERTICAL : XDL_HORIZONTAL;
}

/** @brief Qt::Orientation 实参序（1/2）→ 内核方向枚举；非法返回 -1。 */
static int xdlOrientOf(int orientCode)
{
    if (orientCode == 1 /* Qt::Horizontal */) return XDL_HORIZONTAL;
    if (orientCode == 2 /* Qt::Vertical */) return XDL_VERTICAL;
    return -1;
}

/* ==================== 条目与宿主登记读取 ==================== */

/** @brief 新建条目（CELL 自带子项向量；缺省矩形全零=未参与布局）。 */
static XDockAreaItem* xdlItemNew(int type, int orient)
{
    XDockAreaItem* item =
        (XDockAreaItem*)XMalloc(sizeof(*item), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!item) return NULL;
    XMemset(item, 0, sizeof(*item));
    item->m_type = type;
    item->m_orient = orient;
    if (type == XDockAreaItemType_Cell) {
        item->m_children = XVector_Create(XDockAreaItem*);
        if (!item->m_children) {
            XFree(item, XCLASS_DEFAULT_MEMORY_TYPE);
            return NULL;
        }
    }
    return item;
}

/** @brief 递归释放条目（子项为本条目拥有；区根/嵌套格统一走此函数）。 */
static void xdlItemFree(XDockAreaItem* item)
{
    int64_t i;
    int64_t n;
    if (!item) return;
    if (item->m_children) {
        n = XVector_size_base((const XContainer*)item->m_children);
        for (i = 0; i < n; ++i)
            xdlItemFree(XVector_At_Base(item->m_children, i, XDockAreaItem*));
        XClassDelete(item->m_children);
        item->m_children = NULL;
    }
    XFree(item, XCLASS_DEFAULT_MEMORY_TYPE);
}

/** @brief 宿主登记表查找面板下标（XMainWindow.c xmw_dockIndex 同口径）。 */
static int64_t xdlHostDockIndex(const XMainWindow* host,
                                const XDockWidget* dock)
{
    int64_t i;
    int64_t n;
    if (!host || !dock || !host->m_docks) return -1;
    n = XVector_size_base((const XContainer*)host->m_docks);
    for (i = 0; i < n; ++i) {
        if (XVector_At_Base(host->m_docks, i, XDockWidget*) == dock) return i;
    }
    return -1;
}

/** @brief 读面板登记区域码（未登记返回 0）。 */
static int xdlDockAreaAt(const XMainWindow* host, int64_t idx)
{
    if (!host || !host->m_dockAreas || idx < 0 ||
        idx >= (int64_t)XVector_size_base((const XContainer*)host->m_dockAreas))
        return 0;
    return XVector_At_Base(host->m_dockAreas, idx, int);
}

/** @brief 读跨向覆盖槽位（0=均分；XMainWindow.c xmw_dockMemberAt 的
 *         outOverride 同口径：仅 >0 值生效）。 */
static int xdlDockOverrideAt(const XMainWindow* host, int64_t idx)
{
    int* oh;
    if (!host || !host->m_dockHeights || idx < 0 ||
        idx >= (int64_t)XVector_size_base((const XContainer*)host->m_dockHeights))
        return 0;
    oh = (int*)XVector_at_base(host->m_dockHeights, idx);
    return (oh && *oh > 0) ? *oh : 0;
}

/** @brief 面板所在标签组（XMainWindow.c xmw_dockGroupOf 同口径）。 */
static XVector* xdlGroupOf(const XMainWindow* host, const XDockWidget* dock)
{
    int64_t g;
    int64_t gn;
    if (!host || !dock || !host->m_dockTabGroups) return NULL;
    gn = XVector_size_base((const XContainer*)host->m_dockTabGroups);
    for (g = 0; g < gn; ++g) {
        XVector* group = XVector_At_Base(host->m_dockTabGroups, g, XVector*);
        if (group && XVector_indexOf(group, &dock, 0) >= 0) return group;
    }
    return NULL;
}

/** @brief 面板是否参与布局（真实口径：非浮动且显式显示）。
 * @details 探针面板豁免浮动/隐藏位（原 XMainWindow.c xmw_dockMemberAt
 *          探针分支同款：落位链只改区域码并 show，登记下标不变）。 */
static bool xdlDockLive(const XMainWindow* host, const XDockWidget* d,
                        const XmwDockProbe* probe)
{
    if (!d) return false;
    if (probe && d == (const XDockWidget*)probe->m_dock) return true;
    if (d->m_floating) return false;
    /* [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] 随组浮在容器里的
     * 成员不参与主窗树 fit：其几何归组窗布局（Qt QDockWidgetGroupLayout
     * 承载组内排布，qmainwindowlayout.cpp:184-186/206-302；成员"视为已
     * 停靠" :176-177 指浮动态归属，不是回主窗布局）。父链 != 宿主 ⇒
     * 与浮动态同待遇。探针面板豁免在前（组放回的计划探针按既有口径
     * 参与预演）。 */
    if (host && XWidget_parentWidget((XWidget*)d) != (XWidget*)host)
        return false;
    if (XWidget_isHidden((XWidget*)d)) return false;
    return true;
}

/** @brief 面板有效跨向尺寸（保留尺寸优先于覆盖槽位；探针面板取槽位不
 *         取保留尺寸——原 xmw_dockCrossSize + 探针特例同口径）。 */
static int xdlLeafEff(const XDockWidget* d, int override,
                      const XmwDockProbe* probe)
{
    if (probe && d == (const XDockWidget*)probe->m_dock) return override;
    if (d && d->m_keptSize > 0) return d->m_keptSize;
    return override;
}

/** @brief 面板所代表的组向量（代表面板必须是组首成员；否则视为无组=待
 *         降级——设计不变式：组叶成员=组向量首成员）。 */
static XVector* xdlGroupRep(const XMainWindow* host, const XDockWidget* rep)
{
    XVector* group = xdlGroupOf(host, rep);
    if (!group) return NULL;
    if (XVector_size_base((const XContainer*)group) < 2) return NULL;
    if (XVector_At_Base(group, 0, XDockWidget*) != rep) return NULL;
    return group;
}

/** @brief 组叶有效成员解析：活动面板（m_activeTabifiedDock 在组内且参与）
 *         优先，否则首个参与成员；探针面板不作为候选（模拟中视为独立
 *         普通叶）。无参与成员返回 NULL。 */
static XDockWidget* xdlGroupEffMember(const XMainWindow* host, XVector* group,
                                      const XmwDockProbe* probe)
{
    int64_t i;
    int64_t n;
    XDockWidget* first = NULL;
    if (!group) return NULL;
    n = XVector_size_base((const XContainer*)group);
    /* 活动面板优先（xmw_tabBarsLayout 的活动解析同源）。 */
    if (host->m_activeTabifiedDock &&
        (!probe ||
         (XDockWidget*)host->m_activeTabifiedDock != probe->m_dock)) {
        for (i = 0; i < n; ++i) {
            XDockWidget* d = XVector_At_Base(group, i, XDockWidget*);
            if (d == (XDockWidget*)host->m_activeTabifiedDock &&
                xdlDockLive(host, d, probe))
                return d;
        }
    }
    for (i = 0; i < n; ++i) {
        XDockWidget* d = XVector_At_Base(group, i, XDockWidget*);
        if (xdlDockLive(host, d, probe) && !first) first = d;
    }
    return first;
}

/** @brief 组叶的挂靠区根下标 = 参与成员的登记区（活动成员语义）；无参
 *         与成员回落代表面板登记区。 */
static int xdlGroupLeafAreaIndex(const XMainWindow* host, XVector* group,
                                 int fallback)
{
    XDockWidget* eff = xdlGroupEffMember(host, group, NULL);
    int64_t idx;
    int ai;
    if (eff) {
        idx = xdlHostDockIndex(host, eff);
        if (idx >= 0) {
            ai = xdlAreaIndexOf(xdlDockAreaAt(host, idx));
            if (ai >= 0) return ai;
        }
    }
    return fallback;
}

/** @brief 条目的代表面板登记序（叶=自身面板；CELL=首个叶后代）。 */
static int64_t xdlRepIndex(const XDockAreaLayout* l, const XDockAreaItem* item)
{
    int64_t i;
    int64_t n;
    if (!item) return -1;
    if (item->m_type == XDockAreaItemType_Dock)
        return xdlHostDockIndex(l->m_host, item->m_dock);
    if (!item->m_children) return -1;
    n = XVector_size_base((const XContainer*)item->m_children);
    for (i = 0; i < n; ++i) {
        int64_t idx = xdlRepIndex(
            l, XVector_At_Base(item->m_children, i, XDockAreaItem*));
        if (idx >= 0) return idx;
    }
    return -1;
}

/* ==================== 参与 slot 收集（单层 CELL） ==================== */

/** @brief 单层布局 slot：参与条目的求值结果（fit 两遍共用同一收集）。 */
typedef struct XdlSlot
{
    XDockAreaItem* m_item; /**< 承接矩形条目；合成探针 slot 为 NULL。 */
    XDockWidget* m_eff;    /**< 有效成员（真实布局写几何/兑现保留尺寸）。 */
    int m_value;           /**< 参与尺寸（0=自动均分）。 */
    bool m_isProbe;        /**< 合成探针 slot（探针面板假想落位）。 */
} XdlSlot;

/** @brief 解析一个树条目的参与 slot；未参与返回 false。 */
static bool xdlResolveSlot(const XDockAreaLayout* l, XDockAreaItem* item,
                           const XmwDockProbe* probe, XdlSlot* slot)
{
    const XMainWindow* host = l->m_host;
    if (!item) return false;
    XMemset(slot, 0, sizeof(*slot));
    if (item->m_type == XDockAreaItemType_Dock) {
        XDockWidget* d = item->m_dock;
        int64_t idx;
        if (!d) return false;
        /* 探针面板的真实叶处处不参与（按合成探针 slot 参与目标区）。 */
        if (probe && d == (XDockWidget*)probe->m_dock) return false;
        idx = xdlHostDockIndex(host, d);
        if (idx < 0) return false;
        slot->m_item = item;
        if (item->m_tabbed) {
            /* 组叶：参与=组内存在（排除探针面板的）非浮动且未隐藏成员；
             * 跨向取**活动成员自己的**槽位/保留尺寸——平铺时参与面板正
             * 是活动成员本人，取其槽位才与平铺逐位一致。
             * 【GAP-09 实锅】隐藏/浮动态检查只属于普通叶——组叶的代表
             * 面板（组首成员）本身常是**非活动隐藏**态（tabify 后组首
             * 被藏、活动成员可见），在组叶分支之前先查代表面板的浮动/
             * 隐藏位会让整条组叶永不参与（实测：fit n=0、组叶矩形恒零、
             * 真二分的槽位写入被 s<=0 门拦掉、切分几何全错）。 */
            XVector* group = xdlGroupRep(host, d);
            XDockWidget* eff = xdlGroupEffMember(host, group, probe);
            int64_t effIdx;
            if (!eff) return false;
            effIdx = xdlHostDockIndex(host, eff);
            slot->m_eff = eff;
            slot->m_value =
                xdlLeafEff(eff, xdlDockOverrideAt(host, effIdx), NULL);
        } else {
            if (d->m_floating) return false;
            if (XWidget_isHidden((XWidget*)d)) return false;
            slot->m_eff = d;
            slot->m_value = xdlLeafEff(d, xdlDockOverrideAt(host, idx),
                                       probe);
        }
        return true;
    }
    /* CELL：任一后代参与 ⇒ 整格参与（eff=0 自动分配，几何由递归 fit
     * 沿格内 orient 再分割）。参与时必须带上 slot->m_item——否则上层
     * 分配给整格的矩形无人承接（xdlApplySlot 对 NULL 条目直接丢弃，
     * 实测症状：格内两叶停在切分前的旧几何）。 */
    {
        bool any = false;
        int64_t i;
        int64_t n =
            item->m_children
                ? XVector_size_base((const XContainer*)item->m_children)
                : 0;
        for (i = 0; i < n; ++i) {
            XdlSlot tmp;
            if (xdlResolveSlot(l, XVector_At_Base(item->m_children, i,
                                                  XDockAreaItem*),
                               probe, &tmp)) {
                any = true;
                break;
            }
        }
        if (!any) return false;
    }
    slot->m_item = item;
    slot->m_eff = NULL;
    slot->m_value = 0;
    return true;
}

/** @brief 收集单层 CELL 的参与 slot。
 * @details 合成探针 slot 只出现在探针目标区的**区根层**（depth==0），
 *          且按其登记序位插入目标区根叶序（评审点②：不是末尾追加）——
 *          与平铺实现「登记表迭代、探针面板按假想区域在自身登记序位参
 *          与」逐位一致。探针面板未登记则不模拟（旧实现按登记表迭代，
 *          未登记面板根本不进槽位）。探针排除/豁免判定（xdlResolveSlot
 *          /xdlDockLive）在**所有层**生效。
 *          [dock-options 2026-11-28] 嵌套插入计划探针（probe->m_planCell
 *          非 NULL）：合成 slot 改为按**计划位置**参与——只在
 *          cell==m_planCell 的 m_planIndex 处插一个（值=m_planSize，与
 *          提交侧 keptSize 同源，预览=落位），其余层不再做区根登记序
 *          合成（否则同一面板参与两次）。 */
static int xdlCollectSlots(const XDockAreaLayout* l, XDockAreaItem* cell,
                           int areaIdx, const XmwDockProbe* probe, int depth,
                           XdlSlot* out, int max)
{
    const XmwDockProbe* synth = probe;
    const XmwDockProbe* plan = NULL;
    int64_t probeIdx = -1;
    int64_t i;
    int64_t n;
    int count = 0;
    bool probeDone = false;
    if (!cell || !cell->m_children) return 0;
    if (probe && probe->m_planCell) {
        /* 计划探针：只认计划 CELL；区根登记序合成停用。 */
        plan = (cell == probe->m_planCell) ? probe : NULL;
        synth = NULL;
    }
    if (synth) {
        if (depth != 0 || xdlAreaIndexOf((int)synth->m_area) != areaIdx)
            synth = NULL;
    }
    if (synth) {
        probeIdx = xdlHostDockIndex(l->m_host, synth->m_dock);
        if (probeIdx < 0) synth = NULL;
    }
    n = XVector_size_base((const XContainer*)cell->m_children);
    for (i = 0; i < n; ++i) {
        XDockAreaItem* child =
            XVector_At_Base(cell->m_children, i, XDockAreaItem*);
        if (plan && (int)i == plan->m_planIndex && count < max) {
            /* 计划位置合成槽位（Before 折算后的下标；After 由调用方折
             * 算 +1 后传入）。值=m_planSize（提交侧 keptSize 同源）。 */
            out[count].m_item = NULL;
            out[count].m_eff = (XDockWidget*)plan->m_dock;
            out[count].m_value = plan->m_planSize > 0 ? plan->m_planSize : 0;
            out[count].m_isProbe = true;
            ++count;
            probeDone = true;
        }
        if (synth && !probeDone) {
            int64_t repIdx = xdlRepIndex(l, child);
            /* 子项代表登记序大于探针面板 ⇒ 探针 slot 插其前。 */
            if (repIdx > probeIdx) {
                if (count < max) {
                    out[count].m_item = NULL;
                    out[count].m_eff = (XDockWidget*)synth->m_dock;
                    /* 探针跨向取槽位不取保留尺寸；换区落位覆盖清零口径：
                     * 登记区==假想区才带槽位（原 xmw_dockMemberAt 探针
                     * 分支同款）。 */
                    out[count].m_value =
                        (xdlDockAreaAt(l->m_host, probeIdx) ==
                         (int)synth->m_area)
                            ? xdlDockOverrideAt(l->m_host, probeIdx)
                            : 0;
                    out[count].m_isProbe = true;
                    ++count;
                }
                probeDone = true;
            }
        }
        if (count < max && xdlResolveSlot(l, child, probe, &out[count]))
            ++count;
    }
    if (plan && !probeDone && count < max) {
        /* 计划下标越过末位（After-of-last）：追加在末尾。 */
        out[count].m_item = NULL;
        out[count].m_eff = (XDockWidget*)plan->m_dock;
        out[count].m_value = plan->m_planSize > 0 ? plan->m_planSize : 0;
        out[count].m_isProbe = true;
        ++count;
    }
    if (synth && !probeDone && count < max) {
        out[count].m_item = NULL;
        out[count].m_eff = (XDockWidget*)synth->m_dock;
        out[count].m_value =
            (xdlDockAreaAt(l->m_host, probeIdx) == (int)synth->m_area)
                ? xdlDockOverrideAt(l->m_host, probeIdx)
                : 0;
        out[count].m_isProbe = true;
        ++count;
    }
    return count;
}

/* ==================== fit（单实现，两遍收集） ==================== */

static void xdlFitCell(XDockAreaLayout* l, XDockAreaItem* cell,
                       const XRect* rect, int areaIdx,
                       XmwDockProbe* probe, int depth);

/** @brief 在真实/探针模式下写一个 slot 的矩形（嵌套格递归展开）。
 * @note   probe 形参非 const：探针**输出矩形**是本函数的唯一写点（对
 *         布局态——树/控件几何/keptSize/dirty——探针模式严格只读）。 */
static void xdlApplySlot(XDockAreaLayout* l, XdlSlot* slot, const XRect* r,
                         int areaIdx, XmwDockProbe* probe, int depth)
{
    if (!slot) return;
    if (slot->m_isProbe) {
        if (probe) {
            probe->m_rect = *r;
            probe->m_found = true;
        }
        return;
    }
    if (!slot->m_item) return;
    if (slot->m_item->m_type == XDockAreaItemType_Cell) {
        /* 探针模式不递归展开、不写条目矩形（只读；探针面板真实叶也不在
         * 树中参与）。[dock-options 2026-11-28] 计划探针例外：
         * probe->m_planCell 非 NULL ⇒ 计划落点可在嵌套格/包格内，必须
         * 递归展开才能在计划 CELL 合成槽位——依旧严格只读（条目矩形
         * 写入带 !probe 门，本函数其余写点全在 probe 判定之后）。 */
        if (probe && !probe->m_planCell) return;
        if (!probe) slot->m_item->m_rect = *r;
        xdlFitCell(l, slot->m_item, r, areaIdx, probe, depth + 1);
        return;
    }
    if (probe) return; /* 探针只读：不写几何、不消费保留尺寸、不清 dirty。 */
    slot->m_item->m_rect = *r;
    if (slot->m_eff) {
        /* [dock-options 2026-11-28] AnimatedDocks 真消费挂点（Qt
         * QDockAreaLayoutInfo::apply(animate) → QWidgetAnimator::animate
         * 的落位写点，qdockarealayout.cpp:1579）：落位提交路径
         * （m_dockAnimArm）经宿主动画门接管目标几何；返回 false 时照旧
         * 直贴（relayout 的 animate=false 路径，qmainwindowlayout.cpp:
         * 2349 同口径）。 */
        if (!xdlDockAnimateRequest(l->m_host, slot->m_eff, r))
            XWidget_setGeometryRect((XWidget*)slot->m_eff, r);
        /* 保留尺寸一次性兑现（对应 fitItems 末尾 `item.flags &=
         * ~KeepSize`，qdockarealayout.cpp:611；原 xmw_layoutDockColumn
         * :433-434 同款；动画路径同样兑现——目标矩形已按保留尺寸分配）。 */
        if (slot->m_value > 0 && slot->m_eff->m_keptSize > 0)
            slot->m_eff->m_keptSize = 0;
    }
}

/** @brief 沿 cell 的 orient 分配矩形给参与子项（fit 本体）。 */
static void xdlFitCell(XDockAreaLayout* l, XDockAreaItem* cell,
                       const XRect* rect, int areaIdx,
                       XmwDockProbe* probe, int depth)
{
    XdlSlot slots[XDL_MAX_SLOTS];
    XRect r;
    int n;
    int orient = cell ? cell->m_orient : XDL_VERTICAL;
    int mainSize;
    int crossSize;
    int sepStep;
    int sepTotal;
    int avail;
    int fixed = 0;
    int fixedSum = 0;
    int autoSize = 0;
    bool compressed;
    int cursor;
    int k;
    if (!l || !cell || !rect) return;
    mainSize = (orient == XDL_VERTICAL) ? rect->height : rect->width;
    crossSize = (orient == XDL_VERTICAL) ? rect->width : rect->height;
    if (mainSize < 0) mainSize = 0;
    /* 跳过口径与旧函数逐条同源：区根列区 colW<=0（layoutDockColumn
     * :374）/行区 rowH<=0（layoutDockRow :474）即横跨向为零 ⇒ 跳过。 */
    if (crossSize <= 0) return;
    n = xdlCollectSlots(l, cell, areaIdx, probe, depth, slots, XDL_MAX_SLOTS);
    if (n <= 0) return;
    /* 兄弟间分隔总额先扣再分配（GAP-09「fit 分配先扣 CELL 总 sep 再分
     * 配，同 fitItems 扣 sep 语义」；区根 sepStep=0 ⇒ 平铺恒等）。 */
    sepStep = (depth > 0 && l->m_sep > 0) ? l->m_sep : 0;
    sepTotal = (n > 1) ? sepStep * (n - 1) : 0;
    avail = mainSize - sepTotal;
    if (avail < 0) avail = 0;
    for (k = 0; k < n; ++k) {
        if (slots[k].m_value > 0) {
            ++fixed;
            fixedSum += slots[k].m_value;
        }
    }
    /* 指定值优先：无压缩时覆盖值直接生效；总量超限按比例压缩；未覆盖
     * 的项均分剩余（末位吃掉整数均分的余量）——原 :399-437/:497-534
     * 逐条复刻。 */
    compressed = fixedSum > avail;
    if (!compressed && n > fixed) autoSize = (avail - fixedSum) / (n - fixed);
    cursor = 0;
    for (k = 0; k < n; ++k) {
        XdlSlot* slot = &slots[k];
        int eff = slot->m_value;
        int size;
        if (eff > 0 && !compressed)
            size = eff;
        else if (eff > 0)
            size = (int)((int64_t)eff * avail / fixedSum);
        else if (k == n - 1)
            size = mainSize - cursor; /* 末位吃余量（sep 已随游标扣讫） */
        else
            size = autoSize;
        if (size < 0) size = 0;
        if (size > mainSize - cursor) size = mainSize - cursor;
        if (orient == XDL_VERTICAL)
            XRect_init(&r, rect->x, rect->y + cursor, crossSize, size);
        else
            XRect_init(&r, rect->x + cursor, rect->y, size, crossSize);
        xdlApplySlot(l, slot, &r, areaIdx, probe, depth);
        cursor += size;
        if (sepStep > 0 && k + 1 < n) cursor += sepStep;
    }
}

/* ==================== 对账（树 = 登记表的投影） ==================== */

/* 深度摘叶折叠父格链（定义见文件后段「树编辑」；组叶合并吸收先用）。 */
static void xdlDetachAndCollapse(XDockAreaLayout* l, XDockAreaItem* parent,
                                 int64_t index);

/** @brief 递归覆盖判定（普通叶 ∨ 组叶所代表组的成员）。
 * @details 必须深入嵌套 CELL：叶在格内（如 xdl_split 切分后的两块）也
 *          算已覆盖——只扫顶层会让 D 步给格内面板再插一条重复叶（实测：
 *          切分后对账把 d1/d4 在区根各复制一份，fit 退回平铺几何）。 */
static bool xdlDockCoveredRec(const XDockAreaLayout* l, XDockAreaItem* cell,
                              const XDockWidget* dock, XVector* dockGroup)
{
    int64_t i;
    int64_t n;
    if (!cell || !cell->m_children) return false;
    n = XVector_size_base((const XContainer*)cell->m_children);
    for (i = 0; i < n; ++i) {
        XDockAreaItem* child =
            XVector_At_Base(cell->m_children, i, XDockAreaItem*);
        if (!child) continue;
        if (child->m_type == XDockAreaItemType_Cell) {
            if (xdlDockCoveredRec(l, child, dock, dockGroup)) return true;
            continue;
        }
        if (!child->m_tabbed) {
            if (child->m_dock == dock) return true;
        } else if (dockGroup) {
            /* 组叶覆盖其代表组的全体成员（组向量指针即组身份）。 */
            if (xdlGroupRep(l->m_host, child->m_dock) == dockGroup)
                return true;
        }
    }
    return false;
}

/** @brief 面板是否已被树覆盖（普通叶 ∨ 组叶所代表组的成员）。 */
static bool xdlDockCovered(const XDockAreaLayout* l, const XDockWidget* dock)
{
    int a;
    XVector* dockGroup = xdlGroupOf(l->m_host, dock);
    for (a = 0; a < 4; ++a)
        if (xdlDockCoveredRec(l, l->m_areas[a], dock, dockGroup)) return true;
    return false;
}

/** @brief 按代表登记序把叶插入区根（首个代表登记序更大的叶之前；否则
 *         末尾）。
 * @details 违反者按登记序插回（设计不变式 2）；树序与登记序在平铺态逐
 *          位一致 ⇒ 与旧实现的登记表迭代序逐位相同。 */
static bool xdlInsertOrdered(XDockAreaLayout* l, int areaIndex,
                             XDockAreaItem* leaf, int64_t repIdx)
{
    XDockAreaItem* root;
    int64_t i;
    int64_t n;
    if (!l || areaIndex < 0 || areaIndex > 3 || !leaf) return false;
    root = l->m_areas[areaIndex];
    if (!root || !root->m_children) return false;
    n = XVector_size_base((const XContainer*)root->m_children);
    for (i = 0; i < n; ++i) {
        int64_t childRep =
            xdlRepIndex(l, XVector_At_Base(root->m_children, i,
                                           XDockAreaItem*));
        if (childRep > repIdx) break;
    }
    XVector_insert_1_base(root->m_children, i, &leaf, 1);
    return true;
}

/** @brief 递归修剪非根条目：摘登记叶/换区叶摘除待插回、组解散降级、
 *          空格与单子格折叠。返回替代条目（本条目/子条目/NULL=摘除）。
 * @note   区根本体不进本函数（区根恒存，见 xdlFixupRoot）。 */
static XDockAreaItem* xdlFixupRec(XDockAreaLayout* l, XDockAreaItem* item,
                                  int rootArea, bool* changed)
{
    const XMainWindow* host = l->m_host;
    int64_t i;
    int64_t n;
    if (!item) return NULL;
    if (item->m_type == XDockAreaItemType_Dock) {
        XDockWidget* d = item->m_dock;
        int64_t idx;
        if (!d || (idx = xdlHostDockIndex(host, d)) < 0) {
            /* 树中叶的面板已不在登记（removeDockWidget 摘登记后）⇒ 摘叶。 */
            xdlItemFree(item);
            *changed = true;
            return NULL;
        }
        if (item->m_tabbed) {
            XVector* group = xdlGroupRep(host, d);
            if (!group) {
                /* 组叶的组已解散（或代表面板不再是组首成员）⇒ 降级为
                 * 普通叶原位（设计不变式 2）。 */
                item->m_tabbed = false;
                *changed = true;
            } else {
                /* 组叶挂靠区=参与成员登记区：区根不符 ⇒ 摘除待插回。 */
                int target = xdlGroupLeafAreaIndex(
                    host, group, xdlAreaIndexOf(xdlDockAreaAt(host, idx)));
                if (target != rootArea) {
                    xdlItemFree(item);
                    *changed = true;
                    return NULL;
                }
                return item;
            }
        }
        if (xdlAreaIndexOf(xdlDockAreaAt(host, idx)) != rootArea) {
            /* 面板换区（addDockWidget 只改登记）⇒ 摘旧叶，填充步骤按
             * 登记序插回新区根。 */
            xdlItemFree(item);
            *changed = true;
            return NULL;
        }
        return item;
    }
    /* CELL：先递归子项，再折叠空格/单子格（子项指针移交父层）。 */
    if (item->m_children) {
        for (i = 0;
             i < (int64_t)XVector_size_base(
                     (const XContainer*)item->m_children);) {
            XDockAreaItem* child =
                XVector_At_Base(item->m_children, i, XDockAreaItem*);
            XDockAreaItem* repl = xdlFixupRec(l, child, rootArea, changed);
            if (repl != child) {
                if (repl)
                    XVector_At_Base(item->m_children, i, XDockAreaItem*) =
                        repl;
                else
                    XVector_remove_base(item->m_children, i, 1);
            }
            if (repl) ++i;
        }
    }
    n = item->m_children
            ? XVector_size_base((const XContainer*)item->m_children)
            : 0;
    if (n == 0) {
        xdlItemFree(item);
        *changed = true;
        return NULL;
    }
    if (n == 1) {
        XDockAreaItem* only =
            XVector_At_Base(item->m_children, 0, XDockAreaItem*);
        XVector_At_Base(item->m_children, 0, XDockAreaItem*) = NULL;
        xdlItemFree(item);
        *changed = true;
        return only;
    }
    return item;
}

/** @brief 修剪一个区根的子层（区根本体恒存，不参与折叠）。 */
static void xdlFixupRoot(XDockAreaLayout* l, int areaIndex, bool* changed)
{
    XDockAreaItem* root = l->m_areas[areaIndex];
    int64_t i;
    if (!root || !root->m_children) return;
    for (i = 0;
         i < (int64_t)XVector_size_base(
                 (const XContainer*)root->m_children);) {
        XDockAreaItem* child =
            XVector_At_Base(root->m_children, i, XDockAreaItem*);
        XDockAreaItem* repl = xdlFixupRec(l, child, areaIndex, changed);
        if (repl != child) {
            if (repl)
                XVector_At_Base(root->m_children, i, XDockAreaItem*) = repl;
            else
                XVector_remove_base(root->m_children, i, 1);
        }
        if (repl) ++i;
    }
}

/** @brief 递归找面板普通叶（含嵌套格；组叶不匹配——组叶代表整组）。 */
static bool xdlFindNormalLeafRec(XDockAreaItem* cell, const XDockWidget* dock,
                                 XDockAreaItem** outParent, int* outIndex)
{
    int64_t i;
    int64_t n;
    if (!cell || !cell->m_children) return false;
    n = XVector_size_base((const XContainer*)cell->m_children);
    for (i = 0; i < n; ++i) {
        XDockAreaItem* child =
            XVector_At_Base(cell->m_children, i, XDockAreaItem*);
        if (!child) continue;
        if (child->m_type == XDockAreaItemType_Dock && !child->m_tabbed &&
            child->m_dock == dock) {
            if (outParent) *outParent = cell;
            if (outIndex) *outIndex = (int)i;
            return true;
        }
        if (child->m_type == XDockAreaItemType_Cell &&
            xdlFindNormalLeafRec(child, dock, outParent, outIndex))
            return true;
    }
    return false;
}

/** @brief 递归找面板普通叶位置（全区根；GAP-10 组叶原位合并用）。 */
static bool xdlFindNormalLeaf(XDockAreaLayout* l, const XDockWidget* dock,
                              XDockAreaItem** outParent, int* outIndex)
{
    int a;
    if (outParent) *outParent = NULL;
    if (outIndex) *outIndex = -1;
    if (!l || !dock) return false;
    for (a = 0; a < 4; ++a)
        if (xdlFindNormalLeafRec(l->m_areas[a], dock, outParent, outIndex))
            return true;
    return false;
}

/** @brief 深度摘除面板普通叶（含嵌套格；摘后折叠父格链——树形状重建/
 *         组叶合并的成员吸收路径）。
 *  @note  与 xdl_split 的「摘出复用」不同，本函数的条目**摘出即释放**
 *         （调用方不持有指针）——只摘不释会按次泄漏一个树条目（实测
 *         tabify 每轮 +96 字节、复核遍同步增长）。 */
static void xdlDetachLeafDeep(XDockAreaLayout* l, const XDockWidget* dock)
{
    XDockAreaItem* parent = NULL;
    int idx = -1;
    if (xdlFindNormalLeaf(l, dock, &parent, &idx) && parent &&
        parent->m_children && idx >= 0) {
        XDockAreaItem* leaf =
            XVector_At_Base(parent->m_children, idx, XDockAreaItem*);
        xdlDetachAndCollapse(l, parent, idx);
        xdlItemFree(leaf);
    }
}

/** @brief 组是否已被某个组叶代表（组向量指针 = 组身份）。 */
static bool xdlGroupRepresented(const XDockAreaLayout* l, XVector* group)
{
    int a;
    if (!group) return false;
    for (a = 0; a < 4; ++a) {
        XDockAreaItem* root = l->m_areas[a];
        int64_t i;
        int64_t n;
        if (!root || !root->m_children) continue;
        n = XVector_size_base((const XContainer*)root->m_children);
        for (i = 0; i < n; ++i) {
            XDockAreaItem* child =
                XVector_At_Base(root->m_children, i, XDockAreaItem*);
            if (child && child->m_type == XDockAreaItemType_Dock &&
                child->m_tabbed &&
                xdlGroupRep(l->m_host, child->m_dock) == group)
                return true;
        }
    }
    return false;
}

/** @brief 填充缺失叶：组叶合并（G 步）+ 未覆盖登记面板按登记序补普通叶
 *         （D 步）。返回是否有改动。 */
static bool xdlFillMissing(XDockAreaLayout* l)
{
    const XMainWindow* host = l->m_host;
    bool changed = false;
    int64_t g;
    int64_t gn;
    int64_t i;
    int64_t dn;
    if (!host) return false;
    /* G 步：**存在但尚未被组叶代表**的组 ⇒ 合并为一个组叶（成员=组向量
     * 首成员）。合并条件不能是「成员未覆盖」——tabify 后成员仍持各自
     * 旧普通叶（正是待吸收的残余），若按覆盖判定会漏合并、树里永远出
     * 不来组叶（页签化区返回空就锁不住）。
     * 已被组叶代表的组也要走一趟成员残余叶吸收（见分支内注释）：成员
     * 普通叶只在「组叶尚未建出」期间是合法过渡态，组叶在位后仍存在的
     * 成员普通叶一律是垃圾（tabify 内部 addDockWidget 中间重排所建）。 */
    if (host->m_dockTabGroups) {
        gn = XVector_size_base((const XContainer*)host->m_dockTabGroups);
        for (g = 0; g < gn; ++g) {
            XVector* group = XVector_At_Base(host->m_dockTabGroups, g,
                                             XVector*);
            XDockWidget* rep = NULL;
            int64_t repIdx = -1;
            int64_t m;
            int64_t j;
            bool anyRegistered = false;
            XDockAreaItem* leaf;
            int areaIndex;
            XDockAreaItem* root;
            if (!group) continue;
            m = XVector_size_base((const XContainer*)group);
            if (m < 2) continue;
            if (xdlGroupRepresented(l, group)) {
                /* 【残余成员叶吸收 2026-12】组已有组叶 ⇒ 组身份已表达；
                 * 成员手里的**残余普通叶**必须吸收。来路：tabify/split
                 * 进组路径对未登记面板先 addDockWidget 接入（此刻面板
                 * **尚未成组**，D 步正当给它建普通叶），随后 attach 成
                 * 组——下一轮对账 fixup 只查「已登记+同区」留着它，G 步
                 * 又因组已 represented 直接 continue ⇒ 残余叶与组叶并排
                 * 参与 fit：整组块被再二分一次，且组叶（写活动成员）与
                 * 残余叶（写同一面板）同帧两次写同一几何，末次覆盖 ⇒
                 * 活动页签矩形停在残余叶的半块上（实测
                 * splitDockWidgetTrueBisection：组块 600 被切成 300/300，
                 * 活动页签 g4=(300,y,300,h) ≠ 组块 g3=(0,y,600,h)）。
                 * 吸收操作与下方新建组叶后的成员回收完全同款
                 * （xdlDetachLeafDeep 只摘普通叶，组叶不匹配不可能自摘）。
                 * 吸收仅动树不动登记/组表 ⇒ 本循环的组下标不受影响。 */
                bool absorbed = false;
                for (j = 0; j < m; ++j) {
                    XDockWidget* d =
                        XVector_At_Base(group, j, XDockWidget*);
                    if (d && xdlFindNormalLeaf(l, d, NULL, NULL)) {
                        xdlDetachLeafDeep(l, d);
                        absorbed = true;
                    }
                }
                if (absorbed) changed = true;
                continue;
            }
            for (j = 0; j < m; ++j) {
                XDockWidget* d = XVector_At_Base(group, j, XDockWidget*);
                int64_t idx;
                if (!d) continue;
                idx = xdlHostDockIndex(host, d);
                if (idx < 0) continue;
                anyRegistered = true;
                if (repIdx < 0) {
                    /* 代表=组首已登记成员（xmw_dockGroupAttach 建组顺序
                     * 的组首恒在位；此为防御回落）。 */
                    rep = d;
                    repIdx = idx;
                }
            }
            if (!anyRegistered) continue;
            areaIndex = xdlGroupLeafAreaIndex(
                host, group, xdlAreaIndexOf(xdlDockAreaAt(host, repIdx)));
            if (areaIndex < 0) continue;
            root = l->m_areas[areaIndex];
            if (!root || !root->m_children) continue;
            leaf = xdlItemNew(XDockAreaItemType_Dock, 0);
            if (!leaf) continue;
            leaf->m_dock = rep;
            leaf->m_tabbed = true;
            /* 首个成员普通叶**原位**插入——含嵌套格（GAP-10 树形状重建
             * 后成员叶可在格内，组叶必须替换到成员叶的位置才能保住
             * restoreState 的嵌套几何；顶层找不到才按代表登记序插入）。
             * 其后成员叶深度回收（摘后折叠父格链 ⇒ 叶序与嵌套保持）。 */

            {
                XDockAreaItem* leafParent = NULL;
                int leafIdx = -1;
                int64_t k2;
                for (k2 = 0; k2 < m && leafIdx < 0; ++k2) {
                    XDockWidget* d =
                        XVector_At_Base(group, k2, XDockWidget*);
                    if (d) xdlFindNormalLeaf(l, d, &leafParent, &leafIdx);
                }
                if (leafParent && leafParent->m_children && leafIdx >= 0)
                    XVector_insert_1_base(leafParent->m_children, leafIdx,
                                          &leaf, 1);
                else if (!xdlInsertOrdered(l, areaIndex, leaf, repIdx)) {
                    xdlItemFree(leaf);
                    continue;
                }
            }
            /* 回收组内成员的普通叶（全区根深度扫——隐藏成员叶/嵌格成员
             * 叶一并吸收，平铺态摘除零几何漂移）。 */
            for (j = 0; j < m; ++j) {
                XDockWidget* d = XVector_At_Base(group, j, XDockWidget*);
                if (d) xdlDetachLeafDeep(l, d);
            }
            changed = true;
        }
    }
    /* D 步：未被树覆盖的登记面板按登记序补普通叶（区域非法不落树——与
     * 旧实现「非法区不参与布局」口径一致）。 */
    if (host->m_docks) {
        dn = XVector_size_base((const XContainer*)host->m_docks);
        for (i = 0; i < dn; ++i) {
            XDockWidget* d = XVector_At_Base(host->m_docks, i, XDockWidget*);
            XDockAreaItem* leaf;
            int areaIndex;
            if (!d || xdlDockCovered(l, d)) continue;
            if (xdlGroupOf(host, d)) continue; /* 组成员由 G 步负责。 */
            areaIndex = xdlAreaIndexOf(xdlDockAreaAt(host, i));
            if (areaIndex < 0) continue;
            leaf = xdlItemNew(XDockAreaItemType_Dock, 0);
            if (!leaf) continue;
            leaf->m_dock = d;
            if (!xdlInsertOrdered(l, areaIndex, leaf, i)) {
                xdlItemFree(leaf);
                continue;
            }
            changed = true;
        }
    }
    return changed;
}

void xdl_reconcile(XDockAreaLayout* l)
{
    bool changed = false;
    int a;
    if (!l || !l->m_host) return;
    for (a = 0; a < 4; ++a) xdlFixupRoot(l, a, &changed);
    if (xdlFillMissing(l)) changed = true;
    if (changed) l->m_dirty = true;
}

/* ==================== 生命周期 ==================== */

void xdl_init(XDockAreaLayout* l, XMainWindow* host)
{
    int a;
    if (!l) return;
    XMemset(l, 0, sizeof(*l));
    l->m_host = host;
    l->m_sep = XDL_SEP_DEFAULT;
    for (a = 0; a < 4; ++a)
        l->m_areas[a] = xdlItemNew(XDockAreaItemType_Cell,
                                   xdlAreaRootOrient(a));
}

void xdl_deinit(XDockAreaLayout* l)
{
    int a;
    if (!l) return;
    for (a = 0; a < 4; ++a) {
        xdlItemFree(l->m_areas[a]);
        l->m_areas[a] = NULL;
    }
    l->m_host = NULL;
}

/* ==================== 全量布局 ==================== */

void xdl_fit(XDockAreaLayout* l, const XRect rootRects[4],
             XmwDockProbe* probe)
{
    /* 处理序与原 xmw_layout 逐区调用序一致（Top→Bottom→Left→Right）。 */
    static const int kOrder[4] = {2, 3, 0, 1};
    int k;
    if (!l || !l->m_host || !rootRects) return;
    if (probe) {
        probe->m_found = false;
        XRect_init(&probe->m_rect, 0, 0, 0, 0);
    }
    /* [dock-options 2026-11-28 双修] 计划探针（probe->m_planCell 非 NULL）
     * 的树里插着 xdl_planPeek 新建的**合成叶**（面板未登记 ⇒ 指针不在
     * 登记表）。此前无条件 xdl_reconcile 会在 xdlFixupRec 里按「登记叶
     * 已摘」把它当死叶 xdlItemFree（:617-621），随后 xdl_planPeekUndo
     * 在同一指针上再 free ⇒ tcache double free（qt-align 过滤回归
     * dropCommitAnimatesOnlyWithAnimatedDocks 必崩，gdb 栈 :619→:1778）。
     * xdl_planPeek 已在插叶**之前**对账过（:1700），插叶到 undo 之间树
     * 形状由 peek 独占、不得再对账（头文件契约「peek/undo 之间不得
     * fit/对账」同款）——故计划探针模式跳过 reconcile，直接 fit。
     * 普通拖放探针（m_planCell==NULL，只合成 slot 不改树）与真实布局
     * （probe==NULL）照旧对账。 */
    if (!probe || !probe->m_planCell)
        xdl_reconcile(l);
    for (k = 0; k < 4; ++k) {
        int a = kOrder[k];
        xdlFitCell(l, l->m_areas[a], &rootRects[a], a, probe, 0);
    }
    if (!probe) l->m_dirty = false; /* 探针只读不清 dirty（探针特例③）。 */
}

/* ==================== 分隔条查询（GAP-08） ==================== */

/** @brief 区根是否存在非组叶参与块（含嵌套格——格内必含普通叶块）。 */
static bool xdlCellHasNormal(const XDockAreaLayout* l, XDockAreaItem* cell)
{
    int64_t i;
    int64_t n;
    XdlSlot tmp;
    if (!cell || !cell->m_children) return false;
    n = XVector_size_base((const XContainer*)cell->m_children);
    for (i = 0; i < n; ++i) {
        XDockAreaItem* child =
            XVector_At_Base(cell->m_children, i, XDockAreaItem*);
        if (!child) continue;
        if (child->m_type == XDockAreaItemType_Cell) {
            if (xdlCellHasNormal(l, child)) return true;
            continue;
        }
        if (child->m_tabbed) continue; /* 组叶不算普通块。 */
        if (xdlResolveSlot(l, child, NULL, &tmp)) return true;
    }
    return false;
}

bool xdl_areaHasNormalLeaf(const XDockAreaLayout* l, int areaIndex)
{
    if (!l || areaIndex < 0 || areaIndex > 3) return false;
    return xdlCellHasNormal(l, l->m_areas[areaIndex]);
}

/** @brief 递归查找嵌套分隔矩形（depth>=1 才有；组叶两侧跳过）。
 *  [按值返回 2026-11-25] 原 `bool(..., XRect* out, ...)`：命中返回该间隙
 *  矩形，未命中返回零矩形（命中判定要求 x/y 严格在矩形内 ⇒ 命中矩形必有
 *  一轴 > 0，零矩形不会与命中混淆）。outCell/outIndexA/outIndexB 保留。 */
static XRect xdlSepRec(const XDockAreaLayout* l, XDockAreaItem* cell,
                       int depth, int x, int y,
                       XDockAreaItem** outCell, int* outIndexA,
                       int* outIndexB)
{
    int64_t i;
    int64_t n;
    XDockAreaItem* prev = NULL;
    int64_t prevIdx = -1;
    XRect miss;
    XRect_init(&miss, 0, 0, 0, 0);
    if (!cell || !cell->m_children) return miss;
    n = XVector_size_base((const XContainer*)cell->m_children);
    for (i = 0; i < n; ++i) {
        XDockAreaItem* child =
            XVector_At_Base(cell->m_children, i, XDockAreaItem*);
        XdlSlot tmp;
        bool live;
        if (!child) continue;
        live = xdlResolveSlot(l, child, NULL, &tmp);
        if (live && prev) {
            /* 页签化区返回空：任一侧为组叶 ⇒ 该对不报分隔矩形。 */
            if (!(prev->m_type == XDockAreaItemType_Dock && prev->m_tabbed) &&
                !(child->m_type == XDockAreaItemType_Dock &&
                  child->m_tabbed)) {
                XRect gap;
                if (cell->m_orient == XDL_VERTICAL) {
                    int top = prev->m_rect.y + prev->m_rect.height;
                    int hgt = child->m_rect.y - top;
                    XRect_init(&gap, cell->m_rect.x, top, cell->m_rect.width,
                               hgt);
                } else {
                    int left = prev->m_rect.x + prev->m_rect.width;
                    int wid = child->m_rect.x - left;
                    XRect_init(&gap, left, cell->m_rect.y, wid,
                               cell->m_rect.height);
                }
                if (x >= gap.x && x < gap.x + gap.width && y >= gap.y &&
                    y < gap.y + gap.height) {
                    if (outCell) *outCell = cell;
                    /* 两块的真实子下标（中间可能隔非参与的隐藏叶）。 */
                    if (outIndexA) *outIndexA = (int)prevIdx;
                    if (outIndexB) *outIndexB = (int)i;
                    return gap;
                }
            }
        }
        if (live) {
            prev = child;
            prevIdx = i;
        }
        if (child->m_type == XDockAreaItemType_Cell) {
            XRect nested = xdlSepRec(l, child, depth + 1, x, y, outCell,
                                     outIndexA, outIndexB);
            if (!XRect_isNull(&nested))
                return nested;
        }
    }
    return miss;
}

XRect xdl_separatorHit(const XDockAreaLayout* l, int x, int y,
                       XDockAreaItem** outCell, int* outIndexA, int* outIndexB)
{
    int a;
    XRect miss;
    XRect_init(&miss, 0, 0, 0, 0);
    if (outCell) *outCell = NULL;
    if (outIndexA) *outIndexA = -1;
    if (outIndexB) *outIndexB = -1;
    if (!l || !l->m_host) return miss;
    /* 区根 sep=0 不产生分隔矩形：只递归区根的嵌套格（depth 从 1 起算）。 */
    for (a = 0; a < 4; ++a) {
        XDockAreaItem* root = l->m_areas[a];
        int64_t i;
        int64_t n;
        if (!root || !root->m_children) continue;
        n = XVector_size_base((const XContainer*)root->m_children);
        for (i = 0; i < n; ++i) {
            XDockAreaItem* child =
                XVector_At_Base(root->m_children, i, XDockAreaItem*);
            if (child && child->m_type == XDockAreaItemType_Cell) {
                XRect gap = xdlSepRec(l, child, 1, x, y, outCell,
                                      outIndexA, outIndexB);
                if (!XRect_isNull(&gap))
                    return gap;
            }
        }
    }
    return miss;
}

XRect xdl_separatorRectAt(const XDockAreaLayout* l, int x, int y)
{
    return xdl_separatorHit(l, x, y, NULL, NULL, NULL);
}

/* ==================== 树编辑（GAP-09/10 公共内核） ==================== */

/** @brief 递归定位条目的父格与子下标（任意嵌套深度）。 */
static bool xdlFindItemParentRec(XDockAreaItem* cell,
                                 const XDockAreaItem* item,
                                 XDockAreaItem** outParent, int64_t* outIndex)
{
    int64_t i;
    int64_t n;
    if (!cell || !cell->m_children) return false;
    n = XVector_size_base((const XContainer*)cell->m_children);
    for (i = 0; i < n; ++i) {
        XDockAreaItem* child =
            XVector_At_Base(cell->m_children, i, XDockAreaItem*);
        if (child == item) {
            if (outParent) *outParent = cell;
            if (outIndex) *outIndex = i;
            return true;
        }
        if (child && child->m_type == XDockAreaItemType_Cell &&
            xdlFindItemParentRec(child, item, outParent, outIndex))
            return true;
    }
    return false;
}

/** @brief 区根层派发：在四区树中定位条目的父格与子下标。 */
static bool xdlFindItemParent(const XDockAreaLayout* l,
                              const XDockAreaItem* item,
                              XDockAreaItem** outParent, int64_t* outIndex)
{
    int a;
    if (outParent) *outParent = NULL;
    if (outIndex) *outIndex = -1;
    if (!l || !item) return false;
    for (a = 0; a < 4; ++a)
        if (xdlFindItemParentRec(l->m_areas[a], item, outParent, outIndex))
            return true;
    return false;
}

/** @brief 条目是否为区根本体。 */
static bool xdlIsRoot(const XDockAreaLayout* l, const XDockAreaItem* item)
{
    int a;
    if (!l) return false;
    for (a = 0; a < 4; ++a)
        if (l->m_areas[a] == item) return true;
    return false;
}

/** @brief 从父 CELL 摘除下标条目并向上折叠空格/单子格（区根不折叠）。 */
static void xdlDetachAndCollapse(XDockAreaLayout* l, XDockAreaItem* parent,
                                 int64_t index)
{
    XDockAreaItem* cur = parent;
    if (!l || !cur || !cur->m_children) return;
    XVector_remove_base(cur->m_children, index, 1);
    while (!xdlIsRoot(l, cur)) {
        int64_t n = XVector_size_base((const XContainer*)cur->m_children);
        XDockAreaItem* gp = NULL;
        int64_t gi = -1;
        if (n >= 2) return; /* 无需折叠。 */
        if (!xdlFindItemParent(l, cur, &gp, &gi) || !gp) return;
        if (n == 1) {
            /* 单子格折叠：唯一子项升位（祖格计数不变 ⇒ 收敛）。 */
            XDockAreaItem* only =
                XVector_At_Base(cur->m_children, 0, XDockAreaItem*);
            XVector_At_Base(cur->m_children, 0, XDockAreaItem*) = NULL;
            XVector_At_Base(gp->m_children, gi, XDockAreaItem*) = only;
            xdlItemFree(cur);
            return;
        }
        /* 空格整格摘除（祖格计数减一 ⇒ 继续向上检查折叠）。 */
        xdlItemFree(cur);
        XVector_remove_base(gp->m_children, gi, 1);
        cur = gp;
    }
}

/** @brief 递归搜叶（普通叶==dock；组叶代表组含 dock ⇒ 命中整组块）。 */
static XDockAreaItem* xdlFindDockRec(const XMainWindow* host,
                                     XDockAreaItem* cell,
                                     const XDockWidget* dock,
                                     XDockAreaItem** outParent, int* outIndex)
{
    int64_t i;
    int64_t n;
    if (!cell || !cell->m_children) return NULL;
    n = XVector_size_base((const XContainer*)cell->m_children);
    for (i = 0; i < n; ++i) {
        XDockAreaItem* child =
            XVector_At_Base(cell->m_children, i, XDockAreaItem*);
        if (!child) continue;
        if (child->m_type == XDockAreaItemType_Dock) {
            bool hit;
            if (!child->m_tabbed) {
                hit = (child->m_dock == dock);
            } else {
                XVector* group = xdlGroupRep(host, child->m_dock);
                hit = group && XVector_indexOf(group, &dock, 0) >= 0;
            }
            if (hit) {
                if (outParent) *outParent = cell;
                if (outIndex) *outIndex = (int)i;
                return child;
            }
        } else {
            XDockAreaItem* deep = xdlFindDockRec(host, child, dock,
                                                 outParent, outIndex);
            if (deep) return deep;
        }
    }
    return NULL;
}

XDockAreaItem* xdl_findDockPath(XDockAreaLayout* l, const XDockWidget* dock,
                                XDockAreaItem** outParent, int* outIndex)
{
    int a;
    if (outParent) *outParent = NULL;
    if (outIndex) *outIndex = -1;
    if (!l || !dock) return NULL;
    for (a = 0; a < 4; ++a) {
        XDockAreaItem* hit = xdlFindDockRec(l->m_host, l->m_areas[a], dock,
                                            outParent, outIndex);
        if (hit) return hit;
    }
    return NULL;
}

bool xdl_removeDock(XDockAreaLayout* l, const XDockWidget* dock)
{
    int a;
    if (!l || !dock) return false;
    for (a = 0; a < 4; ++a) {
        XDockAreaItem* root = l->m_areas[a];
        int64_t i;
        int64_t n;
        if (!root || !root->m_children) continue;
        n = XVector_size_base((const XContainer*)root->m_children);
        for (i = 0; i < n; ++i) {
            XDockAreaItem* child =
                XVector_At_Base(root->m_children, i, XDockAreaItem*);
            if (child && child->m_type == XDockAreaItemType_Dock &&
                !child->m_tabbed && child->m_dock == dock) {
                xdlItemFree(child);
                XVector_remove_base(root->m_children, i, 1);
                l->m_dirty = true;
                return true;
            }
        }
    }
    return false;
}

bool xdl_appendDock(XDockAreaLayout* l, int areaIndex, XDockWidget* dock)
{
    XDockAreaItem* leaf;
    if (!l || !l->m_host || areaIndex < 0 || areaIndex > 3 || !dock)
        return false;
    if (xdlGroupOf(l->m_host, dock)) return false; /* 组成员先摘组。 */
    if (xdlHostDockIndex(l->m_host, dock) < 0) return false;
    xdl_removeDock(l, dock);
    leaf = xdlItemNew(XDockAreaItemType_Dock, 0);
    if (!leaf) return false;
    leaf->m_dock = dock;
    if (!l->m_areas[areaIndex] || !l->m_areas[areaIndex]->m_children) {
        xdlItemFree(leaf);
        return false;
    }
    XVector_push_back_1_base(l->m_areas[areaIndex]->m_children, &leaf);
    l->m_dirty = true;
    return true;
}

/** @brief 条目的有效成员（组叶=活动成员；同 fit 的 eff 解析口径）。 */
static XDockWidget* xdlItemEffMember(const XMainWindow* host,
                                     const XDockAreaItem* item)
{
    if (!item || item->m_type != XDockAreaItemType_Dock || !item->m_dock)
        return NULL;
    if (item->m_tabbed)
        return xdlGroupEffMember(host, xdlGroupRep(host, item->m_dock), NULL);
    return item->m_dock;
}

/** @brief 写一个面板的跨向覆盖槽位并清其保留尺寸（keptSize 优先于槽
 *         位，不清则首拍布局被旧保留尺寸吃掉）。 */
static void xdlWriteSlot(const XMainWindow* host, XDockWidget* eff, int value)
{
    int64_t idx;
    int* oh;
    if (!host || !host->m_dockHeights || !eff) return;
    idx = xdlHostDockIndex(host, eff);
    if (idx < 0 ||
        idx >= (int64_t)XVector_size_base(
                   (const XContainer*)host->m_dockHeights))
        return;
    oh = (int*)XVector_at_base(host->m_dockHeights, idx);
    if (oh) *oh = value > 0 ? value : 0;
    if (eff->m_keptSize > 0) eff->m_keptSize = 0;
}

bool xdl_setPairSizes(XDockAreaLayout* l, XDockAreaItem* cell, int indexA,
                      int indexB, int first, int second)
{
    XDockAreaItem* itemA;
    XDockAreaItem* itemB;
    XDockWidget* effA;
    XDockWidget* effB;
    if (!l || !l->m_host || !cell || !cell->m_children || indexA < 0 ||
        indexB < 0)
        return false;
    if (indexA >= (int)XVector_size_base((const XContainer*)cell->m_children) ||
        indexB >= (int)XVector_size_base((const XContainer*)cell->m_children))
        return false;
    itemA = XVector_At_Base(cell->m_children, indexA, XDockAreaItem*);
    itemB = XVector_At_Base(cell->m_children, indexB, XDockAreaItem*);
    effA = xdlItemEffMember(l->m_host, itemA);
    effB = xdlItemEffMember(l->m_host, itemB);
    if (!effA || !effB || effA == effB) return false;
    xdlWriteSlot(l->m_host, effA, first);
    xdlWriteSlot(l->m_host, effB, second);
    return true;
}

bool xdl_splitAt(XDockAreaLayout* l, XDockWidget* base, XDockWidget* dock,
                 int orientCode, bool before, int baseSize)
{
    int orient;
    XDockAreaItem* baseLeaf;
    XDockAreaItem* dockLeaf;
    XDockAreaItem* dockParent;
    int dockIndex;
    XDockAreaItem* baseParent;
    int baseIndex;
    XDockAreaItem* pairCell = NULL;
    int sep;
    int s;
    int baseSz;
    int dockSz;
    /* 【tabified 基准 2026-12】base 为组叶（页签组基准）的退化路径由
     * 宿主层拦截（XMainWindow_splitDockWidget 直接走 tabify 进组，对
     * 标 qmainwindow.cpp:1072-1090 文档 Note + qdockarealayout.cpp:
     * 3245-3257 info=path 容器语义）——本函数的 base 恒为普通叶，
     * 切分发生在 base 所在格内。 */
    if (!l || !l->m_host || !base || !dock || base == dock) return false;
    orient = xdlOrientOf(orientCode);
    if (orient < 0) return false; /* 非法方向明确拒（fail-closed）。 */
    xdl_reconcile(l);
    baseLeaf = xdl_findDockPath(l, base, &baseParent, &baseIndex);
    if (!baseLeaf) return false;
    dockLeaf = xdl_findDockPath(l, dock, &dockParent, &dockIndex);
    if (!dockLeaf || dockLeaf == baseLeaf) return false;
    /* 先摘 dock 叶（可能触发上级折叠 ⇒ base 块路径变化，摘完重新定位）。
       摘出后所有权移交本函数：后续任一失败路径必须 xdlItemFree 收口，
       否则叶节点无人拥有（终审 2026-11-24 低危发现③）。 */
    xdlDetachAndCollapse(l, dockParent, dockIndex);
    baseLeaf = xdl_findDockPath(l, base, &baseParent, &baseIndex);
    if (!baseLeaf || !baseParent || !baseParent->m_children) {
        xdlItemFree(dockLeaf);
        return false;
    }
    if (baseParent->m_orient == orient) {
        /* 同向：dock 叶插为 base 叶的兄弟（容纳格=原父格；普通叶基准，
         * 组叶基准已由宿主层拦截——见函数头注释）。
         * [dock-options 2026-11-28] before=前插（Qt gapIndex 的
         * `<< item_index << 0` 同向分支）/after=后插（旧 xdl_split 口
         * 径，before=false 逐位一致）。 */
        XVector_insert_1_base(baseParent->m_children,
                              before ? baseIndex : baseIndex + 1,
                              &dockLeaf, 1);
        pairCell = baseParent;
    } else {
        /* 异向：包成新 CELL（after=[base,dock]；before=[dock,base]——
         * Qt insertGap 的「not yet a nested layout — make it」分支，
         * qdockarealayout.cpp:1206-1245）。 */
        XDockAreaItem* wrap = xdlItemNew(XDockAreaItemType_Cell, orient);
        if (!wrap) {
            /* 分配失败 fail-closed：已摘的 dock 叶由本函数释放（面板
               本就不在树上，只补所有权不补挂载——与上方早退同口径）。 */
            xdlItemFree(dockLeaf);
            return false;
        }
        if (before) {
            XVector_push_back_1_base(wrap->m_children, &dockLeaf);
            XVector_push_back_1_base(wrap->m_children, &baseLeaf);
        } else {
            XVector_push_back_1_base(wrap->m_children, &baseLeaf);
            XVector_push_back_1_base(wrap->m_children, &dockLeaf);
        }
        XVector_At_Base(baseParent->m_children, baseIndex, XDockAreaItem*) =
            wrap;
        pairCell = wrap;
    }
    /* 真二分扣 sep：S=原块 fit 尺寸（调用方预捕获，防未登记面板先
     * addDockWidget 的中间重排把树矩形重写）；槽位 base=(S−sep)−
     * ((S−sep)/2)、dock=(S−sep)/2（fit 先扣 CELL 总 sep 再分配，精确
     * 二分且其余兄弟自动项不受影响；区根兄弟 sep=0 平铺口径不变）。
     * [dock-options 2026-11-28] 前插时下标对调：dock 在 A 位取二分值、
     * base 在 B 位取主值（两槽位和不变，其余兄弟自动项不受影响）。 */
    sep = xdlIsRoot(l, pairCell) ? 0 : (l->m_sep > 0 ? l->m_sep : 0);
    s = baseSize;
    if (s <= 0) {
        /* 兜底：读 base 块当前树矩形沿切分轴的尺寸（无扰动场景等价）。 */
        s = (orient == XDL_HORIZONTAL) ? baseLeaf->m_rect.width
                                       : baseLeaf->m_rect.height;
    }
    if (s > sep && pairCell->m_children) {
        baseSz = (s - sep) - ((s - sep) / 2);
        dockSz = (s - sep) / 2;
        (void)xdl_setPairSizes(l, pairCell,
                               (pairCell == baseParent) ? baseIndex : 0,
                               (pairCell == baseParent) ? baseIndex + 1 : 1,
                               before ? dockSz : baseSz,
                               before ? baseSz : dockSz);
    }
    l->m_dirty = true;
    return true;
}

bool xdl_split(XDockAreaLayout* l, XDockWidget* base, XDockWidget* dock,
               int orientCode, int baseSize)
{
    return xdl_splitAt(l, base, dock, orientCode, false, baseSize);
}

/* ==================== 嵌套插入点（Qt dockPosHelper/gapIndex 移植，
 *    [dock-options 2026-11-28]） ==================== */

int xdl_dockPosHelper(const XRect* rect, int x, int y, int orient,
                      bool nestingEnabled, int tabMode)
{
    int rx;
    int ry;
    int w;
    int h;
    int lx;
    int ly;
    if (!rect) return -1;
    /* ForceTabs：任意点皆页签化（qdockarealayout.cpp:656-657；矩形判定
     * 之前——Qt 原文即先于坐标折算返回 DockCount）。 */
    if (tabMode == XDL_TABMODE_FORCE_TABS) return 4; /* DockCount */
    if (rect->width <= 0 || rect->height <= 0) return -1;
    rx = rect->x;
    ry = rect->y;
    w = rect->width;
    h = rect->height;
    lx = x - rx;
    ly = y - ry;
    /* 中带（允许页签化时）：嵌套=中央 2/3×2/3 矩形；非嵌套=沿排列向的
     * 1/6..5/6 条带（qdockarealayout.cpp:666-703 注释图逐分支等价）。
     * [dock-options 2026-11-29] 嵌套中央矩形严格按 Qt 6.8
     * `QRect(w/6, h/6, 2*w/3, 2*h/3).contains(pos)`：右下点含端点
     * （x2 = 左上 + 宽 - 1）⇒ 上界（开区间）= `w/6 + 2*w/3`。旧式
     * `w - w/6` 是 ceil 域，尺寸非 6 倍数时比 Qt 宽 1~2px（如 w=100
     * Qt 上界 82、旧式 84）⇒ 边界落点被误判为页签化。 */
    if (tabMode != XdlTabMode_NoTabs) {
        if (nestingEnabled) {
            if (lx >= w / 6 && lx < w / 6 + (2 * w) / 3 &&
                ly >= h / 6 && ly < h / 6 + (2 * h) / 3)
                return 4;
        } else if (orient == XDL_HORIZONTAL) {
            if (lx > w / 6 && lx < (w * 5) / 6) return 4;
        } else {
            if (ly > h / 6 && ly < (h * 5) / 6) return 4;
        }
    }
    /* 边带：嵌套=两向 1/3 分区（十字形）；非嵌套=仅排列向中点二分
     * （qdockarealayout.cpp:707-750）。[dock-options 2026-11-29]
     * 一律用 Qt 的**整除**比较（`x < w/3` / `x > 2*w/3` / `x < w/2`）——
     * Qt 里 w/3 是整数除法（向下取整）；旧乘法式 `x*3 < w` 等价
     * `x < ceil(w/3)`，尺寸非 3 倍数时多算一列（如 w=100：Qt 左界
     * x<33、旧式 x<=33）⇒ 边界插入点偏一格。 */
    if (nestingEnabled) {
        if (orient == XDL_HORIZONTAL) {
            if (lx < w / 3) return 0; /* LeftDock */
            if (lx > (w * 2) / 3) return 1; /* RightDock */
            return (ly < h / 2) ? 2 : 3; /* TopDock/BottomDock */
        }
        if (ly < h / 3) return 2; /* TopDock */
        if (ly > (h * 2) / 3) return 3; /* BottomDock */
        return (lx < w / 2) ? 0 : 1; /* LeftDock/RightDock */
    }
    if (orient == XDL_HORIZONTAL)
        return (lx < w / 2) ? 0 : 1;
    return (ly < h / 2) ? 2 : 3;
}

/** @brief 条目是否有参与后代（Qt skip() 之外仍有活项；探针面板的自身
 *         叶不参与——拖动中的面板不是落点目标）。 */
static bool xdlItemLive(const XDockAreaLayout* l, XDockAreaItem* item)
{
    XdlSlot tmp;
    if (!l || !item) return false;
    return xdlResolveSlot(l, item, NULL, &tmp);
}

/** @brief Qt QDockAreaLayoutInfo::gapIndex 递归体（qdockarealayout.cpp:
 *         753-846）。命中 CELL 内条目 → dockPosHelper → 折叠计划。
 * @return true=命中（outPlan 已写）；false=越过全部参与子项（调用方按
 *         末位后插收口）/ CELL 无子项。 */
static bool xdlGapIndexRec(const XDockAreaLayout* l, XDockAreaItem* cell,
                           const XRect* cellRect, int x, int y,
                           bool nestingEnabled, int tabMode,
                           XdlGapPlan* outPlan)
{
    int orient = cell->m_orient;
    int pos = (orient == XDL_VERTICAL) ? y : x;
    XDockAreaItem* hit = NULL;
    int hitIndex = -1;
    int64_t i;
    int64_t n;
    int dockPos;
    if (!cell || !cell->m_children || !cellRect) return false;
    n = XVector_size_base((const XContainer*)cell->m_children);
    /* 命中扫描：首个「参与且尾沿 >= pick(o,pos)」的子项（Qt :769-793，
     * skip=不参与）；命中项为嵌套 CELL ⇒ 深入（Qt :779-788 subinfo
     * 递归——CELL 的矩形即深入层的 cellRect）。 */
    for (i = 0; i < n; ++i) {
        XDockAreaItem* child =
            XVector_At_Base(cell->m_children, i, XDockAreaItem*);
        int end;
        if (!child) continue;
        if (!xdlItemLive(l, child)) continue; /* Qt item.skip() 同口径。 */
        end = (orient == XDL_VERTICAL)
                  ? child->m_rect.y + child->m_rect.height
                  : child->m_rect.x + child->m_rect.width;
        if (end < pos) continue;
        if (child->m_type == XDockAreaItemType_Cell) {
            return xdlGapIndexRec(l, child, &child->m_rect, x, y,
                                  nestingEnabled, tabMode, outPlan);
        }
        hit = child;
        hitIndex = (int)i;
        break;
    }
    if (!hit) {
        /* 越过全部参与子项（或无参与子项）：末位后插（Qt :795-798
         * `append(last+1)`；无活项时 last=-1 ⇒ 0=首位前插）。 */
        outPlan->m_cell = cell;
        outPlan->m_index = hitIndex >= 0 ? hitIndex + 1 : 0;
        outPlan->m_kind = (outPlan->m_index == 0) ? XdlGap_Before
                                                  : XdlGap_After;
        outPlan->m_dock = NULL;
        XRect_init(&outPlan->m_rect, 0, 0, 0, 0);
        outPlan->m_orient = 0;
        return true;
    }
    dockPos = xdl_dockPosHelper(&hit->m_rect, x, y, orient, nestingEnabled,
                                tabMode);
    outPlan->m_cell = cell;
    outPlan->m_index = hitIndex;
    outPlan->m_dock = hit->m_dock;
    outPlan->m_rect = hit->m_rect;
    outPlan->m_orient = 0;
    switch (dockPos) {
    case 0: /* LeftDock */
        if (orient == XDL_HORIZONTAL) {
            outPlan->m_kind = XdlGap_Before;
        } else {
            /* 纵排列格内横向切分：命中项包成 H 新 CELL、新面板在左
             * （Qt :811-812 `<< item_index << 0`）。 */
            outPlan->m_kind = XdlGap_CrossBefore;
            outPlan->m_orient = 1; /* Qt::Horizontal */
        }
        break;
    case 1: /* RightDock */
        if (orient == XDL_HORIZONTAL) {
            outPlan->m_kind = XdlGap_After;
        } else {
            outPlan->m_kind = XdlGap_CrossAfter;
            outPlan->m_orient = 1;
        }
        break;
    case 2: /* TopDock */
        if (orient == XDL_HORIZONTAL) {
            outPlan->m_kind = XdlGap_CrossBefore;
            outPlan->m_orient = 2; /* Qt::Vertical */
        } else {
            outPlan->m_kind = XdlGap_Before;
        }
        break;
    case 3: /* BottomDock */
        if (orient == XDL_HORIZONTAL) {
            outPlan->m_kind = XdlGap_CrossAfter;
            outPlan->m_orient = 2;
        } else {
            outPlan->m_kind = XdlGap_After;
        }
        break;
    default: /* DockCount：页签化到命中项（Qt :832-834 负下标路径）。 */
        outPlan->m_kind = XdlGap_Tab;
        break;
    case -1: /* 非法矩形等：无落点。 */
        outPlan->m_kind = XdlGap_None;
        break;
    }
    return true;
}

void xdl_gapIndex(const XDockAreaLayout* l, const XRect rootRects[4],
                  int x, int y, bool nestingEnabled, int tabMode,
                  XdlGapPlan* outPlan)
{
    int a;
    if (outPlan) {
        outPlan->m_areaIndex = -1;
        outPlan->m_cell = NULL;
        outPlan->m_index = -1;
        outPlan->m_dock = NULL;
        XRect_init(&outPlan->m_rect, 0, 0, 0, 0);
        outPlan->m_kind = XdlGap_None;
        outPlan->m_orient = 0;
    }
    if (!outPlan) return;
    if (!l || !rootRects) return;
    /* 区选择（Qt QDockAreaLayout::gapIndex :2491-2501）：矩形含点且
     * 非空（有参与后代——Qt isEmpty()==next(-1)==-1 口径，占位-only
     * 区按空区走调用方的条带分支）。 */
    for (a = 0; a < 4; ++a) {
        XDockAreaItem* root = l->m_areas[a];
        const XRect* r = &rootRects[a];
        if (!root || !root->m_children) continue;
        if (r->width <= 0 || r->height <= 0) continue;
        if (x < r->x || x >= r->x + r->width) continue;
        if (y < r->y || y >= r->y + r->height) continue;
        if (!xdlItemLive(l, root)) continue;
        outPlan->m_areaIndex = a;
        if (xdlGapIndexRec(l, root, r, x, y, nestingEnabled, tabMode,
                           outPlan))
            return;
        /* 递归未命中（理论不可达：含点必命中尾沿扫描）→ 计划保持区号
         * + None。 */
        outPlan->m_kind = XdlGap_None;
        return;
    }
}

bool xdl_insertByPlan(XDockAreaLayout* l, const XdlGapPlan* plan,
                      XDockWidget* dock)
{
    XDockAreaItem* baseLeaf;
    XDockAreaItem* baseParent;
    int baseIndex;
    XDockAreaItem* dockLeaf;
    XDockAreaItem* dockParent;
    int dockIndex;
    if (!l || !l->m_host || !plan || !dock) return false;
    if (plan->m_kind != XdlGap_Before && plan->m_kind != XdlGap_After &&
        plan->m_kind != XdlGap_CrossBefore && plan->m_kind != XdlGap_CrossAfter)
        return false;
    if (!plan->m_cell || !plan->m_dock) return false;
    if (xdlGroupOf(l->m_host, dock)) return false; /* 组成员先摘组。 */
    xdl_reconcile(l);
    baseLeaf = xdl_findDockPath(l, plan->m_dock, &baseParent, &baseIndex);
    if (!baseLeaf || !baseParent || !baseParent->m_children) return false;
    /* 计划落点在嵌套格内时校验基准仍在该格（对账后计划可能被修剪）。 */
    if (baseParent != plan->m_cell) return false;
    dockLeaf = xdl_findDockPath(l, dock, &dockParent, &dockIndex);
    if (dockLeaf && dockLeaf == baseLeaf) return false;
    if (dockLeaf) {
        /* dock 已有叶：先摘（对齐 xdl_split 的摘-再插序）。
         * [dock-options 2026-11-28 双修] xdlDetachAndCollapse 摘出的条目
         * **所有权移交本函数**（见 :1345-1350 xdl_split 同款注），必须
         * 复用该叶而非置 NULL 另分配——否则旧叶脱离向量却无人释放，
         * 每次提交泄漏一个节点（qt-align finishDrop 用例 +584/+632 字节
         * 复核遍同增）。arm 提前（XMainWindow.c 双修）后 XWidget_show
         * 触发的对账已把 dock 叶插回树，正是走这条分支。 */
        xdlDetachAndCollapse(l, dockParent, dockIndex);
        /* dockLeaf 保留（已摘、待重插）；后续失败路径须 xdlItemFree 收口。 */
        baseLeaf = xdl_findDockPath(l, plan->m_dock, &baseParent,
                                    &baseIndex);
        if (!baseLeaf || !baseParent || baseParent != plan->m_cell) {
            xdlItemFree(dockLeaf);
            return false;
        }
    }
    if (!dockLeaf) {
        dockLeaf = xdlItemNew(XDockAreaItemType_Dock, 0);
        if (!dockLeaf) return false;
    }
    dockLeaf->m_dock = dock;
    if (plan->m_kind == XdlGap_Before) {
        XVector_insert_1_base(baseParent->m_children, baseIndex, &dockLeaf,
                              1);
    } else if (plan->m_kind == XdlGap_After) {
        XVector_insert_1_base(baseParent->m_children, baseIndex + 1,
                              &dockLeaf, 1);
    } else {
        /* 跨向包格：命中项与 dock 叶包成新 CELL 原位替换（Qt insertGap
         * 的 make-it 分支；槽位不写——fit 自动分配与探针 auto 口径一
         * 致，预览=落位）。 */
        XDockAreaItem* wrap =
            xdlItemNew(XDockAreaItemType_Cell,
                       plan->m_orient == 2 ? XDL_VERTICAL : XDL_HORIZONTAL);
        if (!wrap) {
            xdlItemFree(dockLeaf);
            return false;
        }
        if (plan->m_kind == XdlGap_CrossBefore) {
            XVector_push_back_1_base(wrap->m_children, &dockLeaf);
            XVector_push_back_1_base(wrap->m_children, &baseLeaf);
        } else {
            XVector_push_back_1_base(wrap->m_children, &baseLeaf);
            XVector_push_back_1_base(wrap->m_children, &dockLeaf);
        }
        XVector_At_Base(baseParent->m_children, baseIndex, XDockAreaItem*) =
            wrap;
    }
    l->m_dirty = true;
    return true;
}

/* ==================== 计划预览 peek/undo（[dock-options 2026-11-28]） === */

bool xdl_planPeek(XDockAreaLayout* l, const XdlGapPlan* plan,
                  XDockWidget* dock, XdlPlanPeek* out)
{
    XDockAreaItem* baseLeaf;
    XDockAreaItem* baseParent;
    int baseIndex;
    XDockAreaItem* leaf;
    if (!out) return false;
    XMemset(out, 0, sizeof(*out));
    if (!l || !l->m_host || !plan || !dock) return false;
    if (plan->m_kind != XdlGap_Before && plan->m_kind != XdlGap_After &&
        plan->m_kind != XdlGap_CrossBefore &&
        plan->m_kind != XdlGap_CrossAfter)
        return false;
    if (!plan->m_cell || !plan->m_dock) return false;
    xdl_reconcile(l);
    baseLeaf = xdl_findDockPath(l, plan->m_dock, &baseParent, &baseIndex);
    if (!baseLeaf || !baseParent || !baseParent->m_children) return false;
    if (baseParent != plan->m_cell) return false; /* 对账修剪后计划失效。 */
    leaf = xdlItemNew(XDockAreaItemType_Dock, 0);
    if (!leaf) return false;
    leaf->m_dock = dock;
    /* 不摘 dock 旧叶（死叶不参与 fit；undo 逐位回退的前提）。 */
    if (plan->m_kind == XdlGap_Before || plan->m_kind == XdlGap_After) {
        XVector_insert_1_base(baseParent->m_children,
                              plan->m_kind == XdlGap_Before ? baseIndex
                                                            : baseIndex + 1,
                              &leaf, 1);
        out->m_leaf = leaf;
        out->m_cell = baseParent;
        out->m_index =
            plan->m_kind == XdlGap_Before ? baseIndex : baseIndex + 1;
        out->m_isCross = false;
    } else {
        XDockAreaItem* wrap =
            xdlItemNew(XDockAreaItemType_Cell,
                       plan->m_orient == 2 ? XDL_VERTICAL : XDL_HORIZONTAL);
        if (!wrap) {
            xdlItemFree(leaf);
            return false;
        }
        if (plan->m_kind == XdlGap_CrossBefore) {
            XVector_push_back_1_base(wrap->m_children, &leaf);
            XVector_push_back_1_base(wrap->m_children, &baseLeaf);
        } else {
            XVector_push_back_1_base(wrap->m_children, &baseLeaf);
            XVector_push_back_1_base(wrap->m_children, &leaf);
        }
        XVector_At_Base(baseParent->m_children, baseIndex, XDockAreaItem*) =
            wrap;
        out->m_leaf = leaf;
        out->m_cell = wrap;
        out->m_index = plan->m_kind == XdlGap_CrossBefore ? 0 : 1;
        out->m_isCross = true;
        out->m_baseLeaf = baseLeaf;
        out->m_parent = baseParent;
        out->m_baseIndex = baseIndex;
    }
    return true;
}

void xdl_planPeekUndo(XDockAreaLayout* l, XdlPlanPeek* peek)
{
    int64_t i;
    int64_t n;
    (void)l;
    if (!peek || !peek->m_leaf || !peek->m_cell) return;
    if (peek->m_isCross) {
        /* 包格原位换回原叶；包格子项先摘出再回收（xdlItemFree 会递归
         * 释放 children，摘空后回收只释放空向量与节点本身）。 */
        if (peek->m_parent && peek->m_parent->m_children &&
            peek->m_baseIndex >= 0 &&
            peek->m_baseIndex <
                (int)XVector_size_base(
                    (const XContainer*)peek->m_parent->m_children)) {
            XVector_At_Base(peek->m_parent->m_children, peek->m_baseIndex,
                            XDockAreaItem*) = peek->m_baseLeaf;
        }
        /* [dock-options 2026-11-28 双修] 合成叶（拖动面板，未登记）此前
         * 靠 peek→fit 的 xdl_reconcile 当死叶隐式释放；计划探针跳过对账后
         * 这条隐式回收没了 ⇒ 必须与非 Cross 分支对称、在此显式释放。
         * clear 只摘指针不释放子项：baseLeaf 已复位到父格（不能释放），
         * 合成 leaf 摘出后无人拥有 ⇒ 这里收口（+584 字节复核遍同增的根）。 */
        xdlItemFree(peek->m_leaf);
        if (peek->m_cell->m_children)
            XContainer_clear_base((XContainer*)peek->m_cell->m_children);
        xdlItemFree(peek->m_cell);
    } else {
        n = peek->m_cell->m_children
                ? XVector_size_base(
                      (const XContainer*)peek->m_cell->m_children)
                : 0;
        for (i = 0; i < n; ++i) {
            if (XVector_At_Base(peek->m_cell->m_children, i,
                                XDockAreaItem*) == peek->m_leaf) {
                XVector_remove_base(peek->m_cell->m_children, i, 1);
                break;
            }
        }
        xdlItemFree(peek->m_leaf);
    }
    XMemset(peek, 0, sizeof(*peek));
}

/* ==================== 树形状重建（GAP-10 restoreState v4） ==================== */

/** @brief 由 preorder 平铺节点递归构建条目（越界叶跳过；空格/构建失败
 *         返回 NULL，调用方跳过或整树拒绝）。 */
static XDockAreaItem* xdlShapeBuild(const XdlShapeNode* nodes, int count,
                                    int* offset)
{
    int idx = *offset;
    XDockAreaItem* item;
    if (!nodes || idx < 0 || idx >= count) return NULL;
    if (nodes[idx].m_isCell) {
        int k;
        int childCount = nodes[idx].m_childCount;
        if (childCount < 0 || idx + childCount >= count) return NULL;
        item = xdlItemNew(XDockAreaItemType_Cell,
                          nodes[idx].m_orient == 1 ? XDL_VERTICAL
                                                   : XDL_HORIZONTAL);
        if (!item) return NULL;
        ++*offset;
        for (k = 0; k < childCount; ++k) {
            XDockAreaItem* child = xdlShapeBuild(nodes, count, offset);
            if (child)
                XVector_push_back_1_base(item->m_children, &child);
        }
        /* 子项全被跳过（越界叶）⇒ 退化空格：丢弃（调用方整树拒绝由
         * applyShape 的 NULL 判定接管）。 */
        if (!item->m_children ||
            XVector_size_base((const XContainer*)item->m_children) == 0) {
            xdlItemFree(item);
            return NULL;
        }
        return item;
    }
    ++*offset;
    if (!nodes[idx].m_dock) return NULL; /* 越界叶：消费但跳过。 */
    item = xdlItemNew(XDockAreaItemType_Dock, 0);
    if (!item) return NULL;
    item->m_dock = nodes[idx].m_dock;
    return item;
}

bool xdl_applyShape(XDockAreaLayout* l, int areaIndex,
                    const XdlShapeNode* nodes, int count)
{
    XDockAreaItem* root;
    XDockAreaItem* child;
    int offset = 0;
    int64_t i;
    int64_t nOld;
    if (!l || areaIndex < 0 || areaIndex > 3 || !nodes || count <= 0 ||
        count > 1024)
        return false;
    root = l->m_areas[areaIndex];
    if (!root || !root->m_children) return false;
    child = xdlShapeBuild(nodes, count, &offset);
    if (!child) return false; /* fail-closed：树不动。 */
    nOld = XVector_size_base((const XContainer*)root->m_children);
    for (i = 0; i < nOld; ++i)
        xdlItemFree(XVector_At_Base(root->m_children, i, XDockAreaItem*));
    /* 显式转 XContainer*：XContainer_clear_base 形参为基类指针，隐式
     * 传入触发 -Wincompatible-pointer-types（新写行告警须清零纪律）。 */
    XContainer_clear_base((XContainer*)root->m_children);
    XVector_push_back_1_base(root->m_children, &child);
    l->m_dirty = true;
    return true;
}

#endif /* XWIDGET_ON && XMAINWINDOW_ON && XDOCKWIDGET_ON */
#endif /* XGUI_ON */
