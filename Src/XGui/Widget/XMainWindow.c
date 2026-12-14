#if XGUI_ON

#include "XMainWindow.h"
#include "XDockAreaLayout.h" /* 停靠布局内核（GAP-08：fit 单实现/分隔条）。 */
#include "XMemory.h"
#include "XEvent.h"
#include "XGuiConfig.h"
#include "XWindowDecoration.h" /* 框架条让位：布局按 frameMargins 整体下移 */
#include "XDockWidget_Protected.h"
#include "XStringUtils.h"
#include "XDateTime.h" /* [dock-options 2026-11-28] 落位动画墙钟（原仅
                        * XGUI_DOCK_TRACE 路径包含；动画推进无条件消费）。 */
#if XSTYLE_ON
#include "XStyle.h"
#endif
#if XRUBBERBAND_ON
#include "XRubberBand.h"
#endif
#if XTABBAR_ON
#include "XTabBar.h"
#endif

/* ==================== 调试跟踪（XGUI_DOCK_TRACE，问题关闭后移除） ==================== */

#if XGUI_DOCK_TRACE
/* 与 XDockWidget.c 的 XDW_TRACE 同口径（毫秒时间戳 + 函数名 + 即刷）。
 * 【stderr + 运行时门控 2026-11-07】原实现 printf 到 stdout：demo.log 是
 * `>>` 重定向，stdout 全缓冲 ⇒ 探针行滞留 4KB 块、崩溃时全丢（本战役已
 * 踩过）。改 stderr 即刷；另外加 XGUI_DOCK_TRACE=1 环境变量运行时开启，
 * 免去为排查重编译（静态缓存，进程内一次 getenv）。 */
#define XMW_TRACE(...)                                                    \
    do {                                                                  \
        static signed char xmwTraceOn = -1;                               \
        if (xmwTraceOn < 0)                                               \
            xmwTraceOn = (getenv("XGUI_DOCK_TRACE") != NULL) ? 1 : 0;     \
        if (xmwTraceOn) {                                                 \
            int64_t xmwTraceMs = XDateTime_currentMSecsSinceEpoch();      \
            fprintf(stderr, "[DOCK %lld.%03lld %s] ",                     \
                    (long long)(xmwTraceMs / 1000),                       \
                    (long long)(xmwTraceMs % 1000), __func__);            \
            fprintf(stderr, __VA_ARGS__);                                 \
            fprintf(stderr, "\n");                                        \
        }                                                                 \
    } while (0)
#else
#define XMW_TRACE(...) do {} while (0)
#endif

#include "XAlgorithm.h"
#include "XWidget_Protected.h"
#include "XPrintf.h" /* addToolBar 非法区域/不允许区告警（对标 qWarning）。 */
#if XMENUBAR_ON
#include "XMenuBar.h"
#endif
#if XSTATUSBAR_ON
#include "XStatusBar.h"
#endif
#if XTOOLBAR_ON
#include "XToolBar.h"
#endif

#if XWIDGET_ON && XMAINWINDOW_ON

/* ==================== 内部布局 ==================== */

/* [死码清理] xmw_statusHeight 已删除：全仓无调用点（见审计清单） */
static int xmw_menuHeight(void) { return 22; }

/**
 * @brief      主窗口工具栏图标的缺省边长（对标 qmainwindow.cpp:123-125）。
 * @details    `QMainWindowPrivate::init`：
 *               `const int metric = q->style()->pixelMetric(
 *                    QStyle::PM_ToolBarIconSize, nullptr, q);
 *                iconSize = QSize(metric, metric);`
 *             样式无该度量（<= 0）时回落 24——与 XToolBar 缺省链同口径
 *             （qcommonstyle.cpp:4797-4802 `ret = dpiScaled(24)`）。
 * @param      self 主窗口（取样式用）；可为 NULL。
 * @return     缺省图标边长（像素，恒 > 0）。
 */
static int xmw_defaultIconSize(const XMainWindow* self)
{
#if XSTYLE_ON
    int metric = XStyle_pixelMetric_base(
        XWidget_style((XWidget*)self), XStylePM_ToolBarIconSize, NULL);
    if (metric > 0) return metric;
#else
    (void)self;
#endif
    return 24;
}

/**
 * @brief      在工具栏登记表中查找工具栏下标。
 * @param      self 目标主窗口；可为 NULL。
 * @param      toolbar 工具栏借用指针；可为 NULL。
 * @return     找到返回下标；未登记或参数无效返回 -1。
 */
static int64_t xmw_toolBarIndex(const XMainWindow* self,
                                const XWidget* toolbar)
{
    int64_t i;
    int64_t n;
    if (!self || !toolbar || !self->m_toolBars) return -1;
    n = XVector_size_base((const XContainer*)self->m_toolBars);
    for (i = 0; i < n; ++i) {
        XWidget* tb = XVector_At_Base(self->m_toolBars, i, XWidget*);
        if (tb == toolbar) return i;
    }
    return -1;
}

/**
 * @brief      判断工具栏登记表中的某项是否为断行哨兵条目。
 * @details    断行沿用 XMainWindow_addToolBarBreak 的既有表示：m_toolBars
 *             中一个 NULL 工具栏条目 + m_toolBarAreas 中对应的区域 0。
 * @param      self 目标主窗口；可为 NULL。
 * @param      index 登记表下标。
 * @return     该下标处是断行哨兵返回 true；越界或参数无效返回 false。
 */
static bool xmw_isBreakEntry(const XMainWindow* self, int64_t index)
{
    XWidget* tb;
    int* area;
    if (!self || !self->m_toolBars || !self->m_toolBarAreas) return false;
    if (index < 0 || index >= (int64_t)XVector_size_base(
                                 (const XContainer*)self->m_toolBars))
        return false;
    tb = XVector_At_Base(self->m_toolBars, index, XWidget*);
    area = (int*)XVector_at_base(self->m_toolBarAreas, index);
    (void)area;
    /* 断行哨兵=工具栏条目为空（区域位现承载断点所属区域，不再以 0 判）。 */
    return tb == NULL;
}

/**
 * @brief      判断工具栏登记项之前是否存在断行。
 * @details    对齐 Qt 的 QToolBarAreaLayout::toolBarBreak：工具栏位于首个
 *             断行段（登记表最前面的哨兵段）时不算有断行，因此要求哨兵
 *             条目之前还存在其它登记项。
 * @param      self 目标主窗口；可为 NULL。
 * @param      index 工具栏登记表下标。
 * @return     前一项为断行哨兵且该哨兵之前还有登记项时返回 true。
 */
static bool xmw_hasBreakBefore(const XMainWindow* self, int64_t index)
{
    return index > 1 && xmw_isBreakEntry(self, index - 1);
}

/**
 * @brief      计算顶部工具栏行的行高（像素）。
 * @details    取工具栏自身的 sizeHint 高度——XToolBar 的 sizeHint 高度
 *             随图标尺寸增长（xtb_refreshSizeHint：行高 = max(30,
 *             图标高+6)），故大图标不会被写死的行高裁掉；无 sizeHint
 *             时回落历史值 30。对标 Qt：QMainWindowLayout 按工具栏的
 *             sizeHint 排布工具栏行（QToolBar 的 sizeHint 随 iconSize
 *             变化，本机 Qt 6.8 探针：24px 图标 ⇒ 工具栏 sizeHint 高 39）。
 * @param      toolbar 目标工具栏借用指针；可为 NULL。
 * @return      行高像素（不小于 30）。
 */
static int xmw_toolBarHeight(const XWidget* toolbar)
{
    XSize hint;
    int h = 30;
    if (!toolbar) return h;
    hint = XWidget_sizeHint_base(toolbar);
    if (hint.height > h) h = hint.height;
    return h;
}

/**
 * @brief      判断工具栏登记项是否参与顶部布局。
 * @param      self 目标主窗口；可为 NULL。
 * @param      index 登记表下标。
 * @return     该项是 Top 区域的有效工具栏（断行哨兵除外）返回 true。
 */
static bool xmw_isTopToolBar(const XMainWindow* self, int64_t index)
{
    XWidget* tb;
    int* area;
    if (!self || !self->m_toolBars || !self->m_toolBarAreas) return false;
    if (index < 0 || index >= (int64_t)XVector_size_base(
                                 (const XContainer*)self->m_toolBars))
        return false;
    tb = XVector_At_Base(self->m_toolBars, index, XWidget*);
    area = (int*)XVector_at_base(self->m_toolBarAreas, index);
    /* [B8 浮动工具栏] 拖出后工具栏顶层化（isWindow=true），仍登记在
     * m_toolBars 中但不再占用停靠行——布局不得再给它摆停靠几何，否则
     * 浮动窗被 xmw_layout 每拍拽回主窗。非浮动工具栏 isWindow=false，
     * 既有路径逐值不变（默认零漂移）。归位时换父回子控件即恢复参与。 */
    if (tb != NULL && XWidget_isWindow(tb)) return false;
    return tb != NULL && area != NULL && *area == (int)XDockWidgetArea_Top;
}

/**
 * @brief      顶部工具栏在「一行」内的规划宽度。
 * @details    对标 Qt 6.8 QToolBarAreaLayoutLine::sizeHint
 *             （qtoolbararealayout.cpp:70-100：行内各条目的主轴长度取
 *             sizeHint，交叉轴长度取各行条目 sizeHint 高的最大值）与
 *             QToolBarAreaLayout::apply（qtoolbararealayout.cpp:842-895：
 *             条目左缘 = 行左缘 + 行内累计宽）。sizeHint 宽有效（> 0）
 *             时取之；**基类缺省 sizeHint 为 (-1,-1)**（XWidget.c 的
 *             VXWidget_sizeHint）或显式 0 时退化为可用宽——这是旧
 *             「每个工具栏占满一行」口径在无实质 sizeHint 控件（测试/
 *             裸 XWidget 工具栏）上的保守回落；超出可用宽时钳到可用宽
 *             （Qt 交给 QToolBarLayout 的 extension 压缩/弹出，本库简化
 *             为钳宽，溢出换行见 xmw_toolBarRowAt）。
 * @param      toolbar 工具栏借用指针；可为 NULL（按占满可用宽处理）。
 * @param      availW 行可用宽（像素，已扣 CSD 装饰边距；负数按 0）。
 * @return      规划宽（0..availW）。
 */
static int xmw_toolBarWidth(const XWidget* toolbar, int availW)
{
    XSize hint;
    int bw;
    if (availW < 0) availW = 0;
    if (!toolbar) return availW;
    hint = XWidget_sizeHint_base(toolbar);
    bw = hint.width;
    if (bw <= 0) bw = availW;       /* 无有效 sizeHint：退化为占满可用宽 */
    if (bw > availW) bw = availW;   /* 超宽：钳到可用宽（Qt 由 extension 压缩） */
    return bw;
}

/**
 * @brief      顶部工具栏的一行（行规划结果）。
 * @details    xmw_layout（摆放）、xmw_topRowsHeight（顶部占用）、
 *             xmw_toolBarDropAreaAt / xmw_dockAreaRect（落点与预落位置）
 *             四条路径共用同一份行分组，杜绝「布局分行、占高逐条累加」
 *             的两把尺漂移。
 */
typedef struct XmwToolBarRow
{
    int64_t first;  /**< 行内首个顶部工具栏登记下标（-1=本段没有工具栏）。 */
    int64_t last;   /**< 行内末个顶部工具栏登记下标（first<0 时 -1）。 */
    int64_t next;   /**< 下一行规划起点登记下标（==登记条数表示结束）。 */
    int rowH;       /**< 行高 = 行内最大 xmw_toolBarHeight（>=30）。 */
    int usedW;      /**< 行内规划宽累计（xmw_toolBarWidth 之和）。 */
} XmwToolBarRow;

/**
 * @brief      规划 from 起的第一条顶部工具栏行（Qt line 分组语义）。
 * @details    对齐 Qt 6.8 QToolBarAreaLayoutLine 的分组规则：
 *             - **断行哨兵**（m_toolBars 中的 NULL 条目）让**其后**工具
 *               栏从新行开始（QToolBarAreaLayoutInfo::insertToolBarBreak
 *               把行一分为二，qtoolbararealayout.cpp:309-335；
 *               QToolBarAreaLayout::addToolBarBreak 追加空行
 *               qtoolbararealayout.cpp:812-815）；
 *             - 仅「区域=Top(4) 或未指明(0)」的哨兵切**顶部**行：区域码
 *               是本库哨兵对 Qt「断行挂在各停靠区自己的行表」的等价扩
 *               展——非 Top 区的断行不影响 Top 行；0 由
 *               insertToolBarBreak 写入（Qt 该函数的断行归 before 所在
 *               区；本库扁平登记表无区可依 ⇒ 按未指明处理、切顶层行），
 *               也对应 Qt validateToolBarArea 的非法区回落 Top
 *               （qmainwindowlayout.cpp:1486-1494 先校验 area）；
 *             - 行尚未开启时的哨兵/连续哨兵等效空行：Qt 的空行 skip()
 *               （qtoolbararealayout.cpp:152-160）不占高、不产生几何，
 *               故直接跳过；
 *             - 行内宽累计越过可用宽时**换行**：Qt 的 line 不自动换行
 *               （同一行内按 minimumSize 压缩、末项拉伸到行尾，见
 *               fitLayout qtoolbararealayout.cpp:110-150），本库按任务
 *               口径简化为「溢出即另起一行」——两边都保证不把工具栏
 *               画到行外；
 *             - 非 Top 工具栏、浮动工具栏（xmw_isTopToolBar 为假）不参与
 *               分组也不切行（沿用本库「工具栏停靠行只有 Top」的等价分
 *               支）。
 * @param      self 目标主窗口；可为 NULL。
 * @param      from 规划起点登记下标。
 * @param      availW 行可用宽（像素，已扣 CSD 装饰边距）。
 * @param      out 行规划结果出参（非 NULL）；self 无效时只填空行。
 */
static void xmw_toolBarRowAt(const XMainWindow* self, int64_t from,
                             int availW, XmwToolBarRow* out)
{
    int64_t n;
    int64_t j;
    if (!out) return;
    out->first = -1;
    out->last = -1;
    out->next = 0;
    out->rowH = 0;
    out->usedW = 0;
    if (!self || !self->m_toolBars) return;
    if (from < 0) from = 0;
    out->next = from;
    n = XVector_size_base((const XContainer*)self->m_toolBars);
    for (j = from; j < n; ++j) {
        XWidget* tb;
        int* area;
        int bw;
        int bh;
        if (xmw_isBreakEntry(self, j)) {
            area = (int*)XVector_at_base(self->m_toolBarAreas, j);
            if (area && (*area == 0 || *area == (int)XDockWidgetArea_Top)) {
                if (out->first >= 0) break; /* 行已开：断行 ⇒ 收行 */
            }
            continue; /* 行未开：空行不占位（Qt line skip 同口径） */
        }
        if (!xmw_isTopToolBar(self, j)) continue;
        tb = XVector_At_Base(self->m_toolBars, j, XWidget*);
        bw = xmw_toolBarWidth(tb, availW);
        if (out->first >= 0 && out->usedW + bw > availW)
            break; /* 溢出换行：该工具栏归下一行（见函数头注释） */
        if (out->first < 0) out->first = j;
        out->last = j;
        out->usedW += bw;
        bh = xmw_toolBarHeight(tb);
        if (bh > out->rowH) out->rowH = bh;
    }
    out->next = j;
}

/**
 * @brief      顶部工具栏区总高（按行规划累加）。
 * @details    有断行/并排时，顶部占用是**各行高之和**而不是逐工具栏
 *             累加：xmw_layout 摆放、命中带、拖放落点、预落位置共用
 *             本函数（对标 Qt QToolBarAreaLayoutInfo::fitLayout 的
 *             `b += l.sizeHint().height()`，qtoolbararealayout.cpp:
 *             223-260）。
 * @param      self 目标主窗口；可为 NULL。
 * @return      顶部工具栏区占用的像素高度；无工具栏/参数无效返回 0。
 */
static int xmw_topRowsHeight(const XMainWindow* self)
{
    int total = 0;
    int w;
    int innerW;
    int64_t cursor = 0;
    int64_t n;
    XMargins fm;
    if (!self || !self->m_toolBars) return 0;
    n = XVector_size_base((const XContainer*)self->m_toolBars);
    w = XWidget_width((const XWidget*)self);
    fm = XWindowDecoration_marginsFor((const XWidget*)self);
    innerW = w - fm.left - fm.right;
    if (innerW < 0) innerW = 0;
    while (cursor < n) {
        XmwToolBarRow row;
        xmw_toolBarRowAt(self, cursor, innerW, &row);
        if (row.first >= 0) total += row.rowH;
        if (row.next <= cursor) break; /* 防呆：行规划必须前进 */
        cursor = row.next;
    }
    return total;
}

/**
 * @brief      计算菜单栏与顶部工具栏占用的高度。
 * @param      self 目标主窗口；可为 NULL。
 * @return     顶部占用像素高度；参数无效返回 0。
 */
static int xmw_topUsed(const XMainWindow* self)
{
    int used = 0;
    XMargins fm;
    if (!self) return 0;
    /* [预落位置/命中带同源 2026-10-31] 顶部占用须含 CSD 装饰条让位
     * （xmw_layout 以 fm.top 起算菜单栏与停靠区；此处按原始客户区起算
     * 会让分隔带命中带上移一条装饰条高度、把装饰条行误判为可命中）。
     */
    fm = XWindowDecoration_marginsFor((const XWidget*)self);
    used += fm.top;
    if (self->m_menuBar && XWidget_isVisible(self->m_menuBar))
        used += xmw_menuHeight();
    /* [工具栏断行 2026-12-03] 顶部工具栏占用按**行高之和**计（行内并排
     * 不再逐条累加）：与 xmw_layout 共用 xmw_toolBarRowAt 的行分组，
     * 保证命中带/分隔带与实际落位同源。 */
    used += xmw_topRowsHeight(self);
    return used;
}

/**
 * @brief      计算状态栏占用的高度。
 * @param      self 目标主窗口；可为 NULL。
 * @return     状态栏占用像素高度；不可见或参数无效返回 0。
 */
static int xmw_bottomUsed(const XMainWindow* self)
{
    if (!self || !self->m_statusBar ||
        !XWidget_isVisible(self->m_statusBar))
        return 0;
    return XWidget_height(self->m_statusBar);
}

/**
 * @brief      判断某个停靠区域是否被占用。
 * @param      self 目标主窗口；可为 NULL。
 * @param      area 停靠区域码（XDockWidgetArea）。
 * @return     存在该区域的非浮动且未隐藏的停靠面板返回 true（区域内
 *             面板全部隐藏时区域不保留几何空间，对齐 Qt 行为）。
 */
static bool xmw_dockAreaUsed(const XMainWindow* self, int area)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_docks) return false;
    n = XVector_size_base((const XContainer*)self->m_docks);
    for (i = 0; i < n; ++i) {
        int* a = (int*)XVector_at_base(self->m_dockAreas, i);
        XDockWidget** d = (XDockWidget**)XVector_at_base(self->m_docks, i);
        if (a && d && *d && !(*d)->m_floating && *a == area &&
            !XWidget_isHidden((XWidget*)*d)) {
            /* [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] 成员随组浮
             * 在容器里（父链不在本主窗口）时不占区厚度——成员虽按 Qt 口
             * 径"视为已停靠"（isFloating()==false，qmainwindowlayout.cpp:
             * 176-177），但其几何归组窗布局（QDockWidgetGroupLayout
             * :206-302）而非主窗布局；X 的单面板拖出同样即时塌缩区厚度
             * （m_floating 门），组随行与既有拖动同口径（Qt 拖中经
             * savedState 保留 gap、release 后 restore 关闭——X 无拖中
             * gap 保留，登记有界差异）。 */
            if (XWidget_parentWidget((XWidget*)*d) != (XWidget*)self)
                continue;
            return true;
        }
    }
    return false;
}

/**
 * @brief      读取某角的停靠区域归属。
 * @details    半字节序与 Qt::Corner 一致（0=TopLeft、1=TopRight、
 *             2=BottomLeft、3=BottomRight；每角 4bit，见 m_corner）。
 *             缺省四角 = Top/Top/Bottom/Bottom（qdockarealayout.cpp:
 *             2374-2377）⇒ 左右列夹在上下停靠行之间（Qt 缺省口径）。
 * @param      self 目标主窗口；可为 NULL。
 * @param      corner 角位码。
 * @return     该角归属的停靠区域码；参数无效返回 NoDockWidgetArea(0)。
 */
static int xmw_cornerArea(const XMainWindow* self, int corner)
{
    if (!self || corner < 0 || corner > 3) return 0;
    return (self->m_corner >> (corner * 4)) & 0xF;
}

/* ================================================================
 * [停靠布局内核 2026-11-24 GAP-08] 原「布局探针 XmwDockProbe +
 * xmw_dockMemberAt/xmw_dockCrossSize/xmw_layoutDockColumn/
 * xmw_layoutDockRow」整段迁入 Src/XGui/Widget/XDockAreaLayout.{c,h}
 * （fit 单实现，含探针只读模式两条特例与 keptSize 一次性兑现的逐条
 * 复刻；平铺退化=数学恒等，既有几何锁零改动保绿）。本文件只保留：
 * 区根矩形计算（xmw_layout / xmw_dropSlotRect 各自口径）→ xdl_fit。
 * ================================================================ */

/* ==================== 标签组页签条（tab 化可见化） ==================== */
/** @brief QTabWidget::TabPosition 的 South 值（缺省页签位置；
 *         qmainwindowlayout.cpp:2710-2712 四区初值全 South；
 *         qmainwindow.cpp:999-1003 非法区亦返回 South）。 */
#define XMW_TAB_POSITION_SOUTH 1
#if XTABBAR_ON && XWIDGET_ON

/** @brief 标签组页签条高度（像素；对标 QTabBar 常规高度）。 */
#define XMW_TABBAR_H 24

static void xmw_dockGroupSync(XMainWindow* self);
static void xmw_layout(XMainWindow* self);
/* 停靠面板登记表查找（定义见文件后段「xmw_dockIndex」；页签条按组
 * 归属停靠区时需要，故前置声明）。 */
static int64_t xmw_dockIndex(const XMainWindow* self, const XDockWidget* dock);
/* 页签化/落位重排后的宿主当帧收口（定义见文件后段 xmw_syncRepaintHost）。 */
static void xmw_syncRepaintHost(XMainWindow* self);
/* [dock-options 2026-11-28] 停靠落位动画引擎（AnimatedDocks 真消费；
 * 定义见「停靠落位动画引擎」节；xmw_tabBarsLayout 在其之前写活动成员
 * 几何，需前置声明）。 */
static bool xmwDockAnimateRequest(XMainWindow* self, XDockWidget* dock,
                                  const XRect* target);
static void xmwDockAnimAbortAll(XMainWindow* self);
/* 拖放落点计划辅助（定义见「拖放落点」节；xmw_dropPlanAt 前向需要）。 */
static bool xmw_dropCellIsRoot(const XDockAreaLayout* tree,
                               const XDockAreaItem* cell);
static XDockWidget* xmw_firstAreaDock(const XMainWindow* self, int area,
                                      const XDockWidget* skip);

/**
 * @brief      停靠区码 → Qt QInternal::DockPosition 下标。
 * @details    对标 qnamespace.h:1854-1860 的枚举序
 *             LeftDock=0/RightDock=1/TopDock=2/BottomDock=3 与
 *             qmainwindowlayout.cpp:1455-1467 的 toDockPos；也即
 *             m_tabPositions[] 的下标序。
 * @param      area 停靠区码（XDockWidgetArea_* 单个位）。
 * @return     0..3；非法区返回 -1。
 */
static int xmw_dockAreaIndex(int area)
{
    if (area == (int)XDockWidgetArea_Left) return 0;
    if (area == (int)XDockWidgetArea_Right) return 1;
    if (area == (int)XDockWidgetArea_Top) return 2;
    if (area == (int)XDockWidgetArea_Bottom) return 3;
    return -1;
}

/**
 * @brief      停靠区下标 → 停靠区码（xmw_dockAreaIndex 的逆映射）。
 * @param      index 0..3（Left/Right/Top/Bottom）。
 * @return     区域码（1/2/4/8）；越界返回 0。
 */
static int xmw_dockAreaOfIndex(int index)
{
    switch (index) {
    case 0: return (int)XDockWidgetArea_Left;
    case 1: return (int)XDockWidgetArea_Right;
    case 2: return (int)XDockWidgetArea_Top;
    case 3: return (int)XDockWidgetArea_Bottom;
    default: return 0;
    }
}

/**
 * @brief      查询标签组所属停靠区下标。
 * @details    标签组没有独立的区域字段（与 Qt QDockAreaLayout 把组挂在
 *             某区的 docks[] 下不同），X 以组内**首个成员**的面板登记
 *             区域为组区域；成员均未登记时返回 -1。
 * @param      self 目标主窗口。
 * @param      g 标签组下标（与 m_dockTabGroups/m_dockTabBars 同序）。
 * @return     0..3；无法判定返回 -1。
 */
static int xmw_tabGroupAreaIndex(const XMainWindow* self, int64_t g)
{
    XVector* group;
    XDockWidget* d;
    int64_t di;
    if (!self || !self->m_dockTabGroups || !self->m_dockAreas) return -1;
    if (g < 0 || g >= (int64_t)XVector_size_base(
                          (const XContainer*)self->m_dockTabGroups))
        return -1;
    group = XVector_At_Base(self->m_dockTabGroups, g, XVector*);
    if (!group ||
        XVector_size_base((const XContainer*)group) <= 0)
        return -1;
    d = XVector_At_Base(group, 0, XDockWidget*);
    if (!d) return -1;
    di = xmw_dockIndex(self, d);
    if (di < 0) return -1;
    return xmw_dockAreaIndex(XVector_At_Base(self->m_dockAreas, di, int));
}

/** @brief VerticalTabs 置位时逐停靠区的强制页签位置表。
 *  @details 对标 qmainwindowlayout.cpp:1828-1857 `updateTabBarShapes` 的
 *            `vertical[] = {West, East, North, South}`：该表下标序即
 *            QInternal::DockPosition 枚举序（qnamespace.h:1854-1860
 *            LeftDock=0/RightDock=1/TopDock=2/BottomDock=3），也即本文件
 *            m_tabPositions[] 的下标序 ⇒ 左→West(2)/右→East(3)/
 *            顶→North(0)/底→South(1)。Qt 取值式为
 *            `verticalTabsEnabled ? vertical[i] : tabPositions[i]`。 */
static const uint8_t xmw_verticalTabPositions[4] = {2, 3, 0, 1};

/**
 * @brief      停靠区当前**有效**页签位置（考虑 DockOption_VerticalTabs）。
 * @details    VerticalTabs 置位时四区一律取 xmw_verticalTabPositions
 *             （完全不看 m_tabPositions，与 Qt 同口径）；未置位时取该区
 *             存储值，越界归 North(0)——与 XTabBar_shapeFromTabShapePosition
 *             的非法方位回落 RoundedNorth 同口径（qtabwidget.cpp:1421-1435）。
 * @param      self 目标主窗口（非 NULL）。
 * @param      ai 停靠区下标 0..3（Left/Right/Top/Bottom）。
 * @return     0..3（QTabWidget::TabPosition 码）。
 */
static int xmw_effectiveTabPosition(const XMainWindow* self, int ai)
{
    int pos;
    if (!self || ai < 0 || ai > 3) return (int)XMW_TAB_POSITION_SOUTH;
    if ((self->m_dockOptions &
         (uint8_t)XMainWindowDockOption_VerticalTabs) != 0)
        return (int)xmw_verticalTabPositions[ai];
    pos = (int)self->m_tabPositions[ai];
    return (pos < 0 || pos > 3) ? 0 : pos;
}

/**
 * @brief      归一化标签组的页签位置并返回。
 * @details    组区域可判定时取该区**有效**页签位置（VerticalTabs 置位时
 *             按 Qt vertical[] 表覆盖，其余情况取 m_tabPositions）；
 *             不可判定时回落 South（Qt 缺省）。
 * @param      self 目标主窗口。
 * @param      g 标签组下标。
 * @return     0..3。
 */
static int xmw_tabGroupPosition(const XMainWindow* self, int64_t g)
{
    int ai = xmw_tabGroupAreaIndex(self, g);
    if (ai < 0) return (int)XMW_TAB_POSITION_SOUTH;
    return xmw_effectiveTabPosition(self, ai);
}

/** @brief      页签条 currentChanged 转发槽（connect_2 槽首参=发送者）。
 *  @details    由页签条上溯宿主主窗口，按页签条在 m_dockTabBars 中的
 *              下标定位标签组，把组内当前下标的成员置为活动面板
 *              （m_activeTabifiedDock）并联动可见性与重排。 */
static void xmw_tabBarCurrentChanged(void* sender, XVarList* args)
{
    XTabBar* bar = (XTabBar*)sender;
    XMainWindow* self;
    XWidget* host;
    int64_t g;
    int64_t gn;
    XVector* group = NULL;
    int64_t n;
    int64_t idx;
    XDockWidget* d = NULL;
    (void)args;
    if (!bar) return;
    host = XWidget_parentWidget((XWidget*)bar);
    if (!host || !((XObject*)host)->m_is_widget) return;
    self = (XMainWindow*)host;
    if (!self->m_dockTabBars || !self->m_dockTabGroups) return;
    /* 重入保护：xmw_layout 回填 current 下标引发的信号直接跳过，
       否则槽内 xmw_layout 递归（栈溢出）。 */
    if (self->m_inTabSync) return;
    gn = XVector_size_base((const XContainer*)self->m_dockTabBars);
    for (g = 0; g < gn; ++g) {
        XTabBar** slot =
            (XTabBar**)XVector_at_base(self->m_dockTabBars, g);
        if (slot && *slot == bar) {
            group = XVector_At_Base(self->m_dockTabGroups, g, XVector*);
            break;
        }
    }
    if (!group) return;
    n = XVector_size_base((const XContainer*)group);
    idx = XTabBar_currentIndex(bar);
    if (idx < 0) idx = 0;
    if (idx >= n) idx = n - 1;
    {
        XDockWidget* slot = XVector_At_Base(group, idx, XDockWidget*);
        if (!slot) return;
        d = slot;
        self->m_activeTabifiedDock = (XWidget*)d;
    }
    xmw_dockGroupSync(self);
    xmw_layout(self);
    /* 【P0-49 对标 qmainwindowlayout.cpp:2162-2174 tabChanged()】用户点
     * 页签条切换当前标签即发射 tabifiedDockWidgetActivated——与
     * tabifyDockWidget/restoreDockWidget 的激活发射同源。此前该路径只
     * 改 m_activeTabifiedDock 不发信号。信号函数自身会重设
     * m_activeTabifiedDock（同值无副作用）；重入由 m_inTabSync 守卫。 */
    XMainWindow_tabifiedDockWidgetActivated_signal(self, (XWidget*)d);
}

/** @brief      标签组页签条布局与回填（xmw_layout 末尾调用）。
 *  @details    对每组：活动面板（m_activeTabifiedDock 在组内优先，否则
 *              组内首个可见成员）几何顶部让出 XMW_TABBAR_H 给页签条，
 *              页签条铺在活动面板矩形顶部并回填成员标题；活动下标与
 *              m_activeTabifiedDock 保持一致（回填经 m_inTabSync 抑制
 *              currentChanged 槽递归）。
 * @param      self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @return     无返回值。
 */
static void xmw_tabBarsLayout(XMainWindow* self)
{
    int64_t g;
    int64_t gn;
    if (!self || !self->m_dockTabGroups || !self->m_dockTabBars) return;
    if (self->m_inTabSync) return;
    gn = XVector_size_base((const XContainer*)self->m_dockTabGroups);
    for (g = 0; g < gn; ++g) {
        XVector* group = XVector_At_Base(self->m_dockTabGroups, g, XVector*);
        XTabBar** barSlot =
            (XTabBar**)XVector_at_base(self->m_dockTabBars, g);
        XTabBar* bar;
        XDockWidget* active = NULL;
        XDockWidget** activeSlot = NULL;
        int64_t m;
        int64_t j;
        int64_t activeIdx = 0;
        XRect r;
        if (!barSlot) continue;
        bar = *barSlot;
        if (!group || XVector_size_base((const XContainer*)group) < 2) {
            if (bar && XWidget_isVisible((XWidget*)bar))
                XWidget_hide((XWidget*)bar);
            continue;
        }
        m = XVector_size_base((const XContainer*)group);
        /* [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] 整组浮在容器里
         * 期间（成员父链=组窗而非本主窗口）跳过本组：页签条是主窗口子控
         * 件、锚定成员的主窗坐标（r 取成员 geometry）；容器内成员的
         * geometry 是**容器坐标**，照常铺条会把页签条错画到主窗左上、
         * 并把成员几何改写成主窗坐标（容器内容错位）。Qt 侧组窗页签由
         * QDockWidgetGroupLayout/QDockAreaLayoutInfo::apply 独立承载
         * （qmainwindowlayout.cpp:184-186/269），主窗 updateTabBarShapes
         * 不触组内条。 */
        {
            XDockWidget* lead =
                XVector_At_Base(group, 0, XDockWidget*);
            if (lead && XWidget_parentWidget((XWidget*)lead) !=
                            (XWidget*)self) {
                if (bar && XWidget_isVisible((XWidget*)bar))
                    XWidget_hide((XWidget*)bar);
                continue;
            }
        }
        /* 活动面板：m_activeTabifiedDock 在组内优先，否则首个可见成员。 */
        for (j = 0; j < m; ++j) {
            XDockWidget* d = XVector_At_Base(group, j, XDockWidget*);
            if (!d) continue;
            if ((XWidget*)d == self->m_activeTabifiedDock) {
                active = d;
                activeIdx = j;
                break;
            }
            if (!active && !XWidget_isHidden((XWidget*)d)) {
                active = d;
                activeIdx = j;
            }
        }
        if (!active) active = XVector_At_Base(group, 0, XDockWidget*);
        if (!active) continue;
        /* 惰性创建页签条（主窗口子控件，对标 Qt 每标签组一个 QTabBar）。
         * 优先从回收池取（组解散时入池的隐藏条）：连接/父子关系仍在，
         * 页签数由下方"成员数量变化时重建"回填；池空才新建。 */
        if (!bar) {
            int64_t pn = self->m_dockTabBarPool
                ? XVector_size_base(
                      (const XContainer*)self->m_dockTabBarPool) : 0;
            if (pn > 0) {
                bar = XVector_At_Base(self->m_dockTabBarPool,
                                      pn - 1, XTabBar*);
                XVector_remove_base(self->m_dockTabBarPool, pn - 1, 1);
            }
            if (!bar) {
                bar = XTabBar_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                        (XWidget*)self, 0);
                if (!bar) continue;
                XObject_connect_2((XObject*)bar,
                                  (size_t)XTabBar_currentChanged_signal(bar, 0),
                                  xmw_tabBarCurrentChanged);
            }
            *barSlot = bar;
        }
        /* 【P3-49/50】新条/池条按主窗当前 documentMode 与「tabShape ×
         * 该区 tabPosition」初始化（对标 Qt QMainWindowLayout::createTabBar
         * 继承 layout 的 documentMode，qmainwindow.cpp:958-966/979-987 经
         * layout 下发）；setDocumentMode/setTabShape 只下发登记中的条目，
         * 池中复用条在此补齐当前值。差异判定在本侧先行（setDocumentMode
         * 无同值早退，xmw_tabBarsLayout 每次布局都会走到这里）。 */
        if (XTabBar_documentMode(bar) != (self->m_documentMode != 0))
            XTabBar_setDocumentMode(bar, self->m_documentMode != 0);
        /* 形状 = TabShape × **该组所在停靠区的 tabPosition**（对标
         * QMainWindowLayout::updateTabBarShapes，qmainwindowlayout.cpp:
         * 1828-1857：逐区 `_q_tb_tabBarShapeFrom(_tabShape, pos)`）。
         * 不能把 TabShape 码直接喂 XTabBar_setShape——Triangular(1) 会被
         * 当作 RoundedSouth(1) 画错（XTabBar.h 的映射原语注有 Qt 出处）。 */
        {
            int pos = xmw_tabGroupPosition(self, g);
            int shape = XTabBar_shapeFromTabShapePosition(
                (int)self->m_tabShape, pos);
            if (XTabBar_shape(bar) != shape)
                XTabBar_setShape(bar, shape);
        }
        /* 回填页签：成员数量变化时重建（对标 Qt 页签随成员增删）。 */
        if (XTabBar_count(bar) != (int)m) {
            self->m_inTabSync = true;
            while (XTabBar_count(bar) > 0)
                XTabBar_removeTab(bar, 0);
            for (j = 0; j < m; ++j) {
                XDockWidget* d = XVector_At_Base(group, j, XDockWidget*);
                XTabBar_addTab_2(bar,
                                 d && d->m_title
                                     ? XString_toUtf8(d->m_title) : "");
            }
            self->m_inTabSync = false;
        }
        /* 几何：页签条落到该区 tabPosition 对应的边，活动面板让出
         * 页签条厚度。位置语义同 Qt QTabWidget::TabPosition：
         * North/South = 上/下横条（厚度 XMW_TABBAR_H），
         * West/East = 左/右竖条（厚度 XMW_TABBAR_H）。 */
        {
            XDockWidget* d = XVector_At_Base(group, activeIdx, XDockWidget*);
            if (!d) continue;
            r = XWidget_geometry((XWidget*)d);
        }
        {
            XRect barRect;
            XRect dockRect;
            int pos = xmw_tabGroupPosition(self, g);
            int innerW = r.width > XMW_TABBAR_H
                             ? r.width - XMW_TABBAR_H : 1;
            int innerH = r.height > XMW_TABBAR_H
                             ? r.height - XMW_TABBAR_H : 1;
            switch (pos) {
            case 0: /* North：条在上，面板下移。 */
                XRect_init(&barRect, r.x, r.y, r.width, XMW_TABBAR_H);
                XRect_init(&dockRect, r.x, r.y + XMW_TABBAR_H,
                           r.width, innerH);
                break;
            case 2: /* West：条在左，面板右移。 */
                XRect_init(&barRect, r.x, r.y, XMW_TABBAR_H, r.height);
                XRect_init(&dockRect, r.x + XMW_TABBAR_H, r.y,
                           innerW, r.height);
                break;
            case 3: /* East：条在右，面板左收。 */
                XRect_init(&barRect, r.x + innerW, r.y,
                           r.width - innerW > 0 ? r.width - innerW : 1,
                           r.height);
                XRect_init(&dockRect, r.x, r.y, innerW, r.height);
                break;
            case 1: /* South：条在下，面板上收。 */
            default:
                XRect_init(&barRect, r.x, r.y + innerH, r.width,
                           r.height - innerH > 0 ? r.height - innerH : 1);
                XRect_init(&dockRect, r.x, r.y, r.width, innerH);
                break;
            }
            XWidget_setGeometryRect((XWidget*)bar, &barRect);
            if (!XWidget_isVisible((XWidget*)bar))
                XWidget_show((XWidget*)bar);
            XWidget_raise((XWidget*)bar);
            /* [dock-options 2026-11-28] 活动成员几何二次收口同样走动画
             * 门（Qt apply() 对页签条与面板都 animate，
             * qdockarealayout.cpp:1554/1579）：内核 apply-slot 已按叶矩
             * 形起播，此处以最终 dockRect 重启（Qt 重启语义=从当前几何
             * 改奔新目标）；豁免面板/非动画路径照旧直贴。 */
            if (!xdlDockAnimateRequest(self, (XDockWidget*)active,
                                       &dockRect))
                XWidget_setGeometryRect(active, &dockRect);
        }
        /* 活动下标与页签条一致（回填经重入保护）。 */
        {
            int cur = XTabBar_currentIndex(bar);
            if (cur != (int)activeIdx) {
                self->m_inTabSync = true;
                XTabBar_setCurrentIndex(bar, (int)activeIdx);
                self->m_inTabSync = false;
            }
        }
    }
}

#endif /* XTABBAR_ON */

/* ==================== 停靠落位动画引擎（[dock-options 2026-11-28]） =====
 * Qt 口径（AnimatedDocks 真消费）：QMainWindowLayout 把 dockOptions 的
 * AnimatedDocks 位传给 QDockAreaLayoutInfo::apply(animate)
 * （qdockarealayout.cpp:1519-1591），per-widget 走 QWidgetAnimator::
 * animate(widget, finalGeometry, animate)（qwidgetanimator.cpp:56-96）：
 *   - animate = 请求位 ∧ 当前几何非空 ∧ 目标几何非空（未落位/负空间的
 *     面板直贴，不播）；
 *   - 在途且 endValue 相同 → no-op；目标不同 → 从**当前几何**重启；
 *   - 时长 = styleHint(SH_Widget_Animation_Duration)（本库 250，
 *     XCommonStyle.c:4833），缓动 InOutQuad（qwidgetanimator.cpp:83）。
 * 消费点：停靠布局**落位提交**路径（XMainWindow_finishDrop 的计划/分区/
 * 页签化落位——Qt 的 plug 2501/2547 与 hover applyState :3167 同动画门）
 * 经 xmwDockAnimArmBegin/End 置 m_dockAnimArm 后重排，布局写几何处
 * （内核 xdlApplySlot 与 xmw_tabBarsLayout 活动成员收口）消费；
 * resize/分隔条拖动等 relayout 不置位（Qt relayout
 * applyState(..., false)，qmainwindowlayout.cpp:2349 同口径），几何照旧
 * 直贴。**豁免面**：本轮刚从浮动态回嫁的拖动面板（m_dockAnimSkip）直
 * 贴——Qt 对它播的是「浮窗几何飞向落点再回嫁」（plug 的
 * widgetAnimator.animate 以浮窗为动画面板、animationFinished :2621-2624
 * 才回嫁），X 直接回嫁，飞入段不可等价（有界差异，已在登记）；让位
 * 邻板/组内可见性几何照常动画。帧推进：16ms 重复定时器 + 惰性推进同
 * XTreeView B25 模式（XTREEVIEW_ANIM_FRAME_MS 同款）。 */

/** @brief 动画帧步进（毫秒；Qt 由 QAnimationDriver 约 16ms 推进）。 */
#define XMW_DOCK_ANIM_FRAME_MS 16

/** @brief 动画时长（Qt 的 styleHint(SH_Widget_Animation_Duration) 口径，
 *         qwidgetanimator.cpp:81-83；样式缺位/非正值回落 0=不动画直贴）。 */
static int xmwDockAnimDurationMs(XMainWindow* self)
{
#if XSTYLE_ON
    int d;
    if (!self) return 0;
    d = XStyle_styleHint_base(XWidget_style((XWidget*)self),
                              XStyleSH_Widget_Animation_Duration, NULL,
                              (const XWidget*)self);
    return d > 0 ? d : 0;
#else
    (void)self;
    return 0;
#endif
}

/** @brief InOutQuad 缓动（千分比整数，端点精确 0/1000；同 XTreeView
 *         xtv_easeInOutQuad 的式子，QEasingCurve::InOutQuad）。 */
static int xmwDockEaseInOutQuad(int t)
{
    if (t <= 0) return 0;
    if (t >= 1000) return 1000;
    if (t < 500) return (2 * t * t) / 1000;
    {
        int r = 1000 - t;
        return 1000 - (2 * r * r) / 1000;
    }
}

/** @brief 停动画帧定时器（幂等）。 */
static void xmwDockAnimTimerStop(XMainWindow* self)
{
    if (!self || self->m_dockAnimTimerId == XTIMER_INVALID_ID) return;
    XObject_killTimer((XObject*)self, self->m_dockAnimTimerId);
    self->m_dockAnimTimerId = XTIMER_INVALID_ID;
}

/** @brief 面板是否还在停靠布局中（父链=宿主、非浮动且未隐藏）。
 *  @details 动画条目的自清判据：面板浮动/移除/隐藏后布局不再写它，
 *           在途条目就地作废（Qt 的 QPropertyAnimation 以 QPointer 守
 *           护目标，效果等价）；免掉向 XDockWidget.c / Protected 头扩
 *           abort 通知面。 */
static bool xmwDockAnimDockLive(XMainWindow* self, const XDockWidget* d)
{
    if (!self || !d) return false;
    if (d->m_floating) return false;
    if (XWidget_parentWidget((XWidget*)d) != (XWidget*)self) return false;
    if (XWidget_isHidden((XWidget*)d)) return false;
    return true;
}

/** @brief 按墙钟把全部在途动画推进到当前时刻（惰性，不依赖定时器节拍）。
 *  @return true=仍有在途；false=全部到点（已贴齐目标并清空向量）。 */
static bool xmwDockAnimAdvance(XMainWindow* self)
{
    int64_t nowMs;
    int64_t i;
    int64_t n;
    bool live = false;
    if (!self || !self->m_dockAnims) return false;
    nowMs = XDateTime_currentMSecsSinceEpoch();
    n = XVector_size_base((const XContainer*)self->m_dockAnims);
    for (i = 0; i < n; ++i) {
        XmwDockAnim* a = (XmwDockAnim*)XVector_at_base(self->m_dockAnims, i);
        int64_t elapsed;
        int t;
        int eased;
        XRect r;
        if (!a || !a->m_active) continue;
        if (!xmwDockAnimDockLive(self, a->m_dock)) {
            a->m_active = 0; /* 面板已离场：条目作废（目标不再可达）。 */
            continue;
        }
        elapsed = nowMs - a->m_startMs;
        if (elapsed < 0) elapsed = 0;
        if (elapsed >= (int64_t)xmwDockAnimDurationMs(self)) {
            /* 到点贴齐目标（与直贴逐像素一致）。 */
            XWidget_setGeometryRect((XWidget*)a->m_dock, &a->m_to);
            a->m_active = 0;
            continue;
        }
        t = (int)((elapsed * 1000) / (int64_t)xmwDockAnimDurationMs(self));
        eased = xmwDockEaseInOutQuad(t);
        XRect_init(&r,
                   a->m_from.x + (((a->m_to.x - a->m_from.x) * eased) / 1000),
                   a->m_from.y + (((a->m_to.y - a->m_from.y) * eased) / 1000),
                   a->m_from.width +
                       (((a->m_to.width - a->m_from.width) * eased) / 1000),
                   a->m_from.height +
                       (((a->m_to.height - a->m_from.height) * eased) / 1000));
        XWidget_setGeometryRect((XWidget*)a->m_dock, &r);
        live = true;
    }
    /* 清理已到点/作废条目（尾向前删除，下标稳定）。 */
    for (i = n - 1; i >= 0; --i) {
        XmwDockAnim* a = (XmwDockAnim*)XVector_at_base(self->m_dockAnims, i);
        if (a && !a->m_active)
            XVector_remove_base(self->m_dockAnims, i, 1);
    }
    return live;
}

/** @brief 落位动画请求（AnimatedDocks 真消费入口，QWidgetAnimator::
 *         animate 的 X 等价）。
 *  @return true=动画接管（调用方**不得**再直贴目标几何）；false=无动
 *          画可播（未落位/零尺寸/同目标/时长 0/AnimatedDocks 关），调
 *          用方直贴。 */
static bool xmwDockAnimateRequest(XMainWindow* self, XDockWidget* dock,
                                  const XRect* target)
{
    XRect from;
    int64_t i;
    int64_t n;
    XmwDockAnim* entry = NULL;
    if (!self || !dock || !target) return false;
    /* [dock-options 2026-11-28] AnimatedDocks 位真消费：Qt 把
     * `dockOptions & AnimatedDocks` 作为 animate 入参下传
     * （qmainwindowlayout.cpp:3219 `newState.apply(dockOptions &
     * AnimatedDocks && animate)`、:2501/:2547 的 plug 动画同理）⇒
     * 位清时几何直贴、绝不建在途条目。此前只判 m_dockAnimArm，
     * setAnimated(false)/setDockOptions 清位仍会播动画——既有锁
     * dropCommitAnimatesOnlyWithAnimatedDocks 会红。 */
    if ((self->m_dockOptions &
         (uint8_t)XMainWindowDockOption_AnimatedDocks) == 0)
        return false;
    if (target->width <= 0 || target->height <= 0) return false;
    from = XWidget_geometry((XWidget*)dock);
    /* Qt：当前几何为空（未落位/负空间）→ 不动画直贴
     * （qwidgetanimator.cpp:60-64）。 */
    if (from.width <= 0 || from.height <= 0) return false;
    if (from.x == target->x && from.y == target->y &&
        from.width == target->width && from.height == target->height)
        return false; /* 已在目标：无差异可播。 */
    if (xmwDockAnimDurationMs(self) <= 0) return false;
    n = self->m_dockAnims
            ? XVector_size_base((const XContainer*)self->m_dockAnims)
            : 0;
    for (i = 0; i < n; ++i) {
        XmwDockAnim* a =
            (XmwDockAnim*)XVector_at_base(self->m_dockAnims, i);
        if (a && a->m_active && a->m_dock == dock) {
            /* 在途同目标 → no-op（qwidgetanimator.cpp:75-78）。 */
            if (a->m_to.x == target->x && a->m_to.y == target->y &&
                a->m_to.width == target->width &&
                a->m_to.height == target->height)
                return true;
            entry = a;
            break;
        }
    }
    if (!self->m_dockAnims) {
        self->m_dockAnims = XVector_Create(XmwDockAnim);
        if (!self->m_dockAnims) return false;
    }
    if (!entry) {
        XmwDockAnim fresh;
        XMemset(&fresh, 0, sizeof(fresh));
        fresh.m_dock = dock;
        XVector_push_back_1_base(self->m_dockAnims, &fresh);
        n = XVector_size_base((const XContainer*)self->m_dockAnims);
        entry = (XmwDockAnim*)XVector_at_base(self->m_dockAnims, n - 1);
        if (!entry) return false;
    }
    /* 重启语义（Qt 的 QPropertyAnimation::start 从当前值起算）：起点=
     * 当前几何（在途面板的当前几何即插值中的位置）。 */
    entry->m_dock = dock;
    entry->m_from = from;
    entry->m_to = *target;
    entry->m_startMs = XDateTime_currentMSecsSinceEpoch();
    entry->m_active = 1;
    if (self->m_dockAnimTimerId == XTIMER_INVALID_ID)
        self->m_dockAnimTimerId = XObject_startTimer(
            (XObject*)self, (uint64_t)XMW_DOCK_ANIM_FRAME_MS,
            XTimerType_CoarseTimer);
    /* 定时器登记失败不影响正确性：到点贴齐由下次推进兜底（与 XTreeView
     * 同款口径——推进是幂等收敛，最坏停在目标前待下一轮）。 */
    return true;
}

/** @brief 内核 apply-slot 动画门（XDockAreaLayout.c 的写几何处消费）：
 *         仅 m_dockAnimArm 布局轮生效（落位提交路径），豁免面板
 *         （m_dockAnimSkip=刚回嫁的拖动面板）与其余不可播情形直贴。 */
bool xdlDockAnimateRequest(XMainWindow* host, XDockWidget* dock,
                           const XRect* target)
{
    if (!host || !host->m_dockAnimArm) return false;
    if (host->m_dockAnimSkip && host->m_dockAnimSkip == dock) return false;
    return xmwDockAnimateRequest(host, dock, target);
}

/** @brief 武装一轮落位动画布局（finishDrop 提交路径专用；skip=本轮豁免
 *         的刚回嫁面板，可为 NULL）。
 *  @details 武装门 = `dockOptions & AnimatedDocks`（Qt
 *           `newState.apply(dockOptions & QMainWindow::AnimatedDocks &&
 *           animate)`，qmainwindowlayout.cpp:3219）——位被
 *           setDockOptions/setAnimated 清掉后，同一落位直贴（零在途
 *           条目、几何当场终态）。 */
static void xmwDockAnimArmBegin(XMainWindow* self, XDockWidget* skip)
{
    if (!self) return;
    self->m_dockAnimSkip = skip;
    self->m_dockAnimArm =
        ((int)self->m_dockOptions &
         (int)XMainWindowDockOption_AnimatedDocks)
            ? 1
            : 0;
}

/** @brief 收口武装轮（arm 与 skip 一并清零；布局几何已定）。 */
static void xmwDockAnimArmEnd(XMainWindow* self)
{
    if (!self) return;
    self->m_dockAnimArm = 0;
    self->m_dockAnimSkip = NULL;
}

/** @brief 收口全部在途动画并停表（deinit/removeDockWidget 消费）。 */
static void xmwDockAnimAbortAll(XMainWindow* self)
{
    if (!self) return;
    xmwDockAnimTimerStop(self);
    if (self->m_dockAnims) {
        XClassDelete(self->m_dockAnims);
        self->m_dockAnims = NULL;
    }
}

/** @brief 摘除单个面板的在途动画条目（removeDockWidget 消费；空表则
 *         顺手清表——面板摘除后一般不再有在途条目）。 */
static void xmwDockAnimAbortDock(XMainWindow* self, const XDockWidget* dock)
{
    int64_t i;
    int64_t n;
    bool live = false;
    if (!self || !self->m_dockAnims || !dock) return;
    n = XVector_size_base((const XContainer*)self->m_dockAnims);
    for (i = n - 1; i >= 0; --i) {
        XmwDockAnim* a = (XmwDockAnim*)XVector_at_base(self->m_dockAnims, i);
        if (a && a->m_dock == dock)
            XVector_remove_base(self->m_dockAnims, i, 1);
    }
    n = XVector_size_base((const XContainer*)self->m_dockAnims);
    for (i = 0; i < n; ++i) {
        XmwDockAnim* a = (XmwDockAnim*)XVector_at_base(self->m_dockAnims, i);
        if (a && a->m_active) {
            live = true;
            break;
        }
    }
    if (!live) xmwDockAnimTimerStop(self);
}

/** @brief 停靠落位动画帧定时器（对标 QVariantAnimation 的
 *         updateCurrentValue → 重排重绘；到终态停表收口）。 */
static void VX_mainWindow_timerEvent(XObject* object, XTimerEvent* event)
{
    XMainWindow* self = (XMainWindow*)object;
    if (!self || !event) return;
    if (self->m_dockAnimTimerId != XTIMER_INVALID_ID &&
        XTimerEvent_timerId(event) == self->m_dockAnimTimerId) {
        XEvent_accept((XEvent*)event);
        if (!xmwDockAnimAdvance(self)) xmwDockAnimTimerStop(self);
        return;
    }
    XClass_Parent(XWidget, EXObject_TimerEvent,
                  void (*)(XObject*, XTimerEvent*))((XObject*)self, event);
}

static void xmw_layout(XMainWindow* self)
{
    int w = XWidget_width((XWidget*)self);
    int h = XWidget_height((XWidget*)self);
    int top = 0;
    int bottom = 0;
    int leftW;
    int rightW;
    int topRowH;
    int bottomRowH;
    XRect r;
    int64_t n;
    XMargins fm;
    if (!self) return;
    /* CSD 框架条让位（桌面实测 2026-09-29 根因修复）：窗口装饰保留边
     * 距是顶层内容区的硬边界——菜单栏/工具栏/停靠区/中央区全部按其整体
     * 下移（左右/底边距同权处理），否则 CSD 模式下第一行内容被自绘标
     * 题条覆盖（dock 区标题条与宿主装饰条同带重叠即此根因；系统条模式
     * 边距恒零，布局零变化）。内容属主自行让位的框架约定对主窗口不一
     * 适用——其子区几何全部由本函数集中分派。 */
    fm = XWindowDecoration_marginsFor((XWidget*)self);
    top += fm.top;
    bottom += fm.bottom;
    if (self->m_menuBar && XWidget_isVisible(self->m_menuBar)) {
        XRect_init(&r, fm.left, top, w - fm.left - fm.right > 0
                                      ? w - fm.left - fm.right
                                      : 0,
                   xmw_menuHeight());
        XWidget_setGeometryRect(self->m_menuBar, &r);
        top += xmw_menuHeight();
    }
    if (self->m_toolBars) {
        /* [工具栏断行 2026-12-03] 顶部工具栏按 Qt 6.8 的
         * QToolBarAreaLayoutLine 语义**分行并排**摆放（旧口径「每个顶部
         * 工具栏各占一行、断行只登记不改变几何」作废）：
         * - 无断行的相邻工具栏并排在同一行：x 沿行累加各自 sizeHint 宽
         *   （QToolBarAreaLayout::apply 条目左缘 = 行左缘 + 行内累计宽，
         *   qtoolbararealayout.cpp:842-895）；
         * - 行高 = 行内工具栏 sizeHint 高的最大值（行内条目统一取行高，
         *   QToolBarAreaLayoutLine::sizeHint / QToolBarAreaLayoutInfo::
         *   fitLayout 的 `b += line.sizeHint().height()`，
         *   qtoolbararealayout.cpp:70-100 / :223-260）；
         * - 断行哨兵让其后的工具栏**另起一行**（insertToolBarBreak 把行
         *   一分为二 qtoolbararealayout.cpp:309-335；addToolBarBreak 追加
         *   空行 :812-815）；断行后 x 归零、top 推进一行高；连续断行/
         *   起始断行等效空行不占高（Qt line skip :152-160）；
         * - 行内 x + 宽越过可用宽同样换行（Qt 不换行而压缩，本库简化，
         *   见 xmw_toolBarRowAt 头注）。
         * 行分组与 xmw_topUsed/xmw_topRowsHeight 同源（xmw_toolBarRowAt）。 */
        int innerW = w - fm.left - fm.right > 0 ? w - fm.left - fm.right : 0;
        int64_t cursor = 0;
        n = XVector_size_base((const XContainer*)self->m_toolBars);
        while (cursor < n) {
            XmwToolBarRow row;
            xmw_toolBarRowAt(self, cursor, innerW, &row);
            if (row.first >= 0) {
                int x = 0;
                int64_t k;
                for (k = row.first; k <= row.last; ++k) {
                    XWidget* tb;
                    int bw;
                    if (!xmw_isTopToolBar(self, k)) continue;
                    tb = XVector_At_Base(self->m_toolBars, k, XWidget*);
                    bw = xmw_toolBarWidth(tb, innerW);
                    XRect_init(&r, fm.left + x, top, bw, row.rowH);
                    XWidget_setGeometryRect(tb, &r);
                    x += bw;
                }
                top += row.rowH;
            }
            if (row.next <= cursor) break; /* 防呆：行规划必须前进 */
            cursor = row.next;
        }
    }
    if (self->m_statusBar && XWidget_isVisible(self->m_statusBar)) {
        int sh = XWidget_height(self->m_statusBar);
        XRect_init(&r, fm.left, h - sh,
                   w - fm.left - fm.right > 0 ? w - fm.left - fm.right : 0,
                   sh);
        XWidget_setGeometryRect(self->m_statusBar, &r);
        bottom = sh;
    }
    /* Top/Bottom 停靠行（对标 QMainWindow 四区布局：Top 行位于工具栏
     * 之下、左右列与中央之上；Bottom 行位于状态栏之上、中央之下）。 */
    topRowH = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Top)
                  ? self->m_topDockHeight : 0;
    bottomRowH = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Bottom)
                     ? self->m_bottomDockHeight : 0;
    if (topRowH > h - bottom - top) topRowH = h - bottom - top > 0
                                                  ? h - bottom - top : 0;
    if (bottomRowH > h - bottom - top - topRowH)
        bottomRowH = h - bottom - top - topRowH > 0
                         ? h - bottom - top - topRowH : 0;
    /* [停靠布局内核 2026-11-24 GAP-08] 区根矩形按既有逐区调用口径算出
     * （Top 行在 top 推进前、Bottom 行在 bottom 推进前、左右列在两者
     * 推进后），区内部分割交给 xdl_fit（fit 单实现；平铺退化=数学恒
     * 等，见 XDockAreaLayout.h）。 */
    leftW = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Left)
                ? self->m_leftDockWidth : 0;
    rightW = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Right)
                 ? self->m_rightDockWidth : 0;
    {
        XRect roots[4];
        int innerW = w - fm.left - fm.right > 0 ? w - fm.left - fm.right : 0;
        int yBottom = h - bottom;
        int colH;
        int rightX = w - fm.right - rightW > 0 ? w - fm.right - rightW : 0;
        int topX;
        int topW;
        int botX;
        int botW;
        int colTopL;
        int colBottomL;
        int colTopR;
        int colBottomR;
        /* [setCorner 2026-11-26] 四区根按角归属裁剪（对标
         * QDockAreaLayout::setGrid，qdockarealayout.cpp:2896-2980）：
         * 角归行 ⇒ 行横跨到该侧边缘（列为它让位）；角归列 ⇒ 列纵跨到
         * 该侧边缘（行为它让位）。角所指的区未占用时角不生效（Qt：
         * `corner==Top || LeftDock.isEmpty()`）——未占用区的厚度恒 0，
         * 故厚度为 0 时下列裁剪式自动退化为「不让位」。缺省角
         * Top/Top/Bottom/Bottom（qdockarealayout.cpp:2374-2377）⇒ 行
         * 满宽、列夹在行之间，与本族既有几何逐像素等价。 */
        bool tlLeft = xmw_cornerArea(self, 0) == (int)XDockWidgetArea_Left;
        bool trRight = xmw_cornerArea(self, 1) == (int)XDockWidgetArea_Right;
        bool blLeft = xmw_cornerArea(self, 2) == (int)XDockWidgetArea_Left;
        bool brRight = xmw_cornerArea(self, 3) == (int)XDockWidgetArea_Right;
        /* 行横跨：角归列时该侧让出列宽（列未占用 ⇒ 列宽 0 ⇒ 恒等）。 */
        topX = tlLeft ? leftW : 0;
        topW = innerW - topX - (trRight ? rightW : 0);
        botX = blLeft ? leftW : 0;
        botW = innerW - botX - (brRight ? rightW : 0);
        if (topW < 0) topW = 0;
        if (botW < 0) botW = 0;
        /* 列纵跨：角归列时列吃到该侧边缘（行为它让位）。 */
        colTopL = tlLeft ? top : top + topRowH;
        colBottomL = blLeft ? yBottom : yBottom - bottomRowH;
        colTopR = trRight ? top : top + topRowH;
        colBottomR = brRight ? yBottom : yBottom - bottomRowH;
        /* 下标序 0=Left/1=Right/2=Top/3=Bottom（xdl_fit 的区根约定）：
         * Top 行在 top 推进前、Bottom 行在 bottom 推进前取边界。 */
        XRect_init(&roots[2], fm.left + topX, top, topW, topRowH);
        XRect_init(&roots[3], fm.left + botX, yBottom - bottomRowH, botW,
                   bottomRowH);
        top += topRowH;
        bottom += bottomRowH;
        /* 左/右停靠列在行边界推进之后取竖向范围（与旧逐区调用同参）。 */
        colH = colBottomL - colTopL;
        if (colH < 0) colH = 0;
        XRect_init(&roots[0], fm.left, colTopL, leftW, colH);
        colH = colBottomR - colTopR;
        if (colH < 0) colH = 0;
        XRect_init(&roots[1], rightX, colTopR, rightW, colH);
        if (self->m_dockTree) xdl_fit(self->m_dockTree, roots, NULL);
    }
    if (self->m_central) {
        XRect_init(&r, fm.left + leftW, top,
                   w - fm.left - leftW - rightW - fm.right > 0
                       ? w - fm.left - leftW - rightW - fm.right
                       : 0,
                   h - top - bottom > 0 ? h - top - bottom : 0);
        XWidget_setGeometryRect(self->m_central, &r);
    }
    /* 标签组页签条布局与回填（tab 化可见化；无组时无操作）。 */
    xmw_tabBarsLayout(self);
}

/* ==================== 事件处理 ==================== */

static void VX_mainWindow_resizeEvent(XWidget* self, XEvent* event)
{
    (void)event;
    xmw_layout((XMainWindow*)self);
}

/* ==================== 可拖分隔条（GAP-09 2026-11-24） ==================== */
/* 主窗口覆写鼠标三虚槽：press 命中（内核 xdl_separatorHit / 区根边界
 * 带 ±2px 带）记拖动会话并抓取鼠标 → move 写兄弟槽位差（组叶写活动成
 * 员槽位）或四区厚度（同 resizeDocks 通道）→ xmw_layout → release 收
 * 口。对标 Qt QMainWindowLayout::separatorMouseMove（分隔条由布局态给
 * 出、拖动即时重排），非拖动态一律回落父类缺省。 */

/** @brief 分隔条拖动的最小块尺寸（像素；两块之和小于该值×2 时拖动不
 *         再细分，防 0 高/宽面板）。 */
#define XMW_SEP_DRAG_MIN 16

/** @brief 区根边界带命中（与 XMainWindow_isSeparator ② 同口径 ±2px 带，
 *         含「区根唯一参与块为组叶 ⇒ 不报」门 + **[setCorner 2026-11-26]
 *         角归属裁剪**（与 xmw_layout 同口径）：列带只在列的竖跨范围内
 *         （角归行时行占住的那段不是列带），行带只在行的横跨范围内（角
 *         归列时列占住的那段不是行带）。Qt 的角语义见
 *         qdockarealayout.cpp:2896-2980。
 * @return 1=Left 2=Right 3=Top 4=Bottom；未命中 0。 */
static int xmw_bandHitAt(const XMainWindow* self, int x, int y)
{
    int w;
    int h;
    int top;
    int bottom;
    int lw;
    int rw;
    int topRowH;
    int bottomRowH;
    int colTop;
    int colBottom;
    int rowLeft;
    int rowRight;
    XDockAreaLayout* tree;
    if (!self) return 0;
    w = XWidget_width((const XWidget*)self);
    h = XWidget_height((const XWidget*)self);
    top = xmw_topUsed(self);
    bottom = xmw_bottomUsed(self);
    if (y < top || y >= h - bottom) return 0;
    tree = self->m_dockTree;
    /* 未占用区的厚度按 0（与 xmw_layout 的 leftW/rightW 同源）：角归属
     * 要拿「该列实际占住哪一段」判带，不能拿保留厚度。 */
    lw = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Left)
             ? self->m_leftDockWidth : 0;
    rw = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Right)
             ? self->m_rightDockWidth : 0;
    topRowH = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Top)
                  ? self->m_topDockHeight : 0;
    bottomRowH = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Bottom)
                     ? self->m_bottomDockHeight : 0;
    /* 列带竖跨：上角归列 ⇒ 列吃到内容顶；下角归列 ⇒ 吃到内容底。 */
    colTop = xmw_cornerArea(self, 0) == (int)XDockWidgetArea_Left
                 ? top : top + topRowH;
    colBottom = xmw_cornerArea(self, 2) == (int)XDockWidgetArea_Left
                    ? h - bottom : h - bottom - bottomRowH;
    if (xmw_dockAreaUsed(self, (int)XDockWidgetArea_Left) &&
        (!tree || xdl_areaHasNormalLeaf(tree, 0)) &&
        x >= lw - 2 && x <= lw + 2 && y >= colTop && y < colBottom)
        return 1;
    colTop = xmw_cornerArea(self, 1) == (int)XDockWidgetArea_Right
                 ? top : top + topRowH;
    colBottom = xmw_cornerArea(self, 3) == (int)XDockWidgetArea_Right
                    ? h - bottom : h - bottom - bottomRowH;
    if (xmw_dockAreaUsed(self, (int)XDockWidgetArea_Right) &&
        (!tree || xdl_areaHasNormalLeaf(tree, 1)) &&
        x >= w - rw - 2 && x <= w - rw + 2 && y >= colTop && y < colBottom)
        return 2;
    /* 行带横跨：角归列 ⇒ 行让出该侧列宽。 */
    rowLeft = xmw_cornerArea(self, 0) == (int)XDockWidgetArea_Left ? lw : 0;
    rowRight = xmw_cornerArea(self, 1) == (int)XDockWidgetArea_Right
                   ? w - rw : w;
    if (topRowH > 0 && (!tree || xdl_areaHasNormalLeaf(tree, 2)) &&
        x >= rowLeft && x < rowRight &&
        y >= top + topRowH - 2 && y <= top + topRowH + 2)
        return 3;
    rowLeft = xmw_cornerArea(self, 2) == (int)XDockWidgetArea_Left ? lw : 0;
    rowRight = xmw_cornerArea(self, 3) == (int)XDockWidgetArea_Right
                   ? w - rw : w;
    if (bottomRowH > 0 && (!tree || xdl_areaHasNormalLeaf(tree, 3)) &&
        x >= rowLeft && x < rowRight &&
        y >= h - bottom - bottomRowH - 2 &&
        y <= h - bottom - bottomRowH + 2)
        return 4;
    return 0;
}

/** @brief 收口拖动会话（release/异常路径共用）。 */
static void xmw_sepDragReset(XMainWindow* mw)
{
    if (!mw) return;
    mw->m_sepDragActive = 0;
    mw->m_sepDragCell = NULL;
    mw->m_sepDragIndexA = -1;
    mw->m_sepDragIndexB = -1;
    mw->m_sepDragBand = 0;
}

static void VX_mainWindow_mousePressEvent(XWidget* self, XEvent* event)
{
    XMainWindow* mw = (XMainWindow*)self;
    XMouseEvent* me;
    XPoint pos;
    if (mw && event &&
        XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_PRESS) {
        me = (XMouseEvent*)event;
        if (XMouseEvent_button(me) == XMouseButton_LeftButton) {
            pos = XMouseEvent_position(me);
            /* ① 嵌套 CELL 兄弟分隔条：记 (cell,indexA,indexB) 会话。 */
            if (mw->m_dockTree && !mw->m_sepDragActive) {
                XRect gap;
                XDockAreaItem* cell = NULL;
                int ia = -1;
                int ib = -1;
                /* [按值返回 2026-11-25] 原出参 &gap + bool 命中 ⇒ 改为返回值
                 * 判零矩形（命中矩形必有一轴 > 0）。 */
                gap = xdl_separatorHit(mw->m_dockTree, pos.x, pos.y,
                                       &cell, &ia, &ib);
                if (!XRect_isNull(&gap) &&
                    cell && cell->m_children && ia >= 0 && ib >= 0) {
                    XDockAreaItem* a =
                        XVector_At_Base(cell->m_children, ia,
                                        XDockAreaItem*);
                    XDockAreaItem* b =
                        XVector_At_Base(cell->m_children, ib,
                                        XDockAreaItem*);
                    if (a && b && a->m_type == XDockAreaItemType_Dock &&
                        b->m_type == XDockAreaItemType_Dock) {
                        int first = (cell->m_orient == XDL_VERTICAL)
                                        ? a->m_rect.height : a->m_rect.width;
                        int second = (cell->m_orient == XDL_VERTICAL)
                                         ? b->m_rect.height
                                         : b->m_rect.width;
                        if (first > 0 && second > 0) {
                            mw->m_sepDragCell = cell;
                            mw->m_sepDragIndexA = ia;
                            mw->m_sepDragIndexB = ib;
                            mw->m_sepDragPos0 = (cell->m_orient == XDL_VERTICAL)
                                                    ? pos.y : pos.x;
                            mw->m_sepDragFirst = first;
                            mw->m_sepDragSecond = second;
                            mw->m_sepDragBand = 0;
                            mw->m_sepDragActive = 1;
                            XWidget_grabMouse(self);
                            XEvent_accept(event);
                            return;
                        }
                    }
                }
            }
            /* ② 区根边界带：记 (band, 按下坐标, 按下厚度) 会话。 */
            if (!mw->m_sepDragActive) {
                int band = xmw_bandHitAt(mw, pos.x, pos.y);
                if (band > 0) {
                    mw->m_sepDragCell = NULL;
                    mw->m_sepDragBand = band;
                    mw->m_sepDragBandPos0 = (band <= 2) ? pos.x : pos.y;
                    mw->m_sepDragBandSize0 =
                        (band == 1)   ? mw->m_leftDockWidth
                        : (band == 2) ? mw->m_rightDockWidth
                        : (band == 3) ? mw->m_topDockHeight
                                      : mw->m_bottomDockHeight;
                    mw->m_sepDragActive = 1;
                    XWidget_grabMouse(self);
                    XEvent_accept(event);
                    return;
                }
            }
        }
    }
    XClass_Parent(XWidget, EXWidget_MousePressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

static void VX_mainWindow_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XMainWindow* mw = (XMainWindow*)self;
    XMouseEvent* me;
    XPoint pos;
    if (mw && event && mw->m_sepDragActive &&
        XEvent_type(event) == XEVENT_TYPE_MOUSE_MOVE) {
        me = (XMouseEvent*)event;
        pos = XMouseEvent_position(me);
        /* ① 嵌套兄弟对：写两块槽位差（和恒等于按下时两块之和）。
         *    会话尺寸保持**按下时刻**值不变——delta 恒相对按下点取绝对
         *    差，逐 move 更新会话尺寸会双计增量（每 move 都从 F0+d1 起
         *    再加 d2）。 */
        if (mw->m_sepDragCell) {
            XDockAreaItem* cell = mw->m_sepDragCell;
            int axisPos = (cell->m_orient == XDL_VERTICAL) ? pos.y : pos.x;
            int delta = axisPos - mw->m_sepDragPos0;
            int total = mw->m_sepDragFirst + mw->m_sepDragSecond;
            int newFirst = mw->m_sepDragFirst + delta;
            if (newFirst < XMW_SEP_DRAG_MIN) newFirst = XMW_SEP_DRAG_MIN;
            if (newFirst > total - XMW_SEP_DRAG_MIN)
                newFirst = total - XMW_SEP_DRAG_MIN > 0
                               ? total - XMW_SEP_DRAG_MIN : 1;
            if (xdl_setPairSizes(mw->m_dockTree, cell, mw->m_sepDragIndexA,
                                 mw->m_sepDragIndexB, newFirst,
                                 total - newFirst)) {
                xmw_layout(mw);
            }
            XEvent_accept(event);
            return;
        }
        /* ② 区根边界带：写四区厚度（左/右带取 x 差、上/下带取 y 差；
         *    右/下带增量取反——带在区外缘）。 */
        if (mw->m_sepDragBand > 0) {
            int band = mw->m_sepDragBand;
            int delta = (band <= 2) ? pos.x - mw->m_sepDragBandPos0
                                    : pos.y - mw->m_sepDragBandPos0;
            int size = mw->m_sepDragBandSize0 +
                       ((band == 1 || band == 3) ? delta : -delta);
            if (size < XMW_SEP_DRAG_MIN) size = XMW_SEP_DRAG_MIN;
            if (size > 32767) size = 32767; /* 厚度字段为 int16_t。 */
            if ((band == 1 && (int)mw->m_leftDockWidth != size) ||
                (band == 2 && (int)mw->m_rightDockWidth != size) ||
                (band == 3 && (int)mw->m_topDockHeight != size) ||
                (band == 4 && (int)mw->m_bottomDockHeight != size)) {
                if (band == 1) mw->m_leftDockWidth = (int16_t)size;
                else if (band == 2) mw->m_rightDockWidth = (int16_t)size;
                else if (band == 3) mw->m_topDockHeight = (int16_t)size;
                else mw->m_bottomDockHeight = (int16_t)size;
                xmw_layout(mw);
            }
            XEvent_accept(event);
            return;
        }
    }
    XClass_Parent(XWidget, EXWidget_MouseMoveEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

static void VX_mainWindow_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XMainWindow* mw = (XMainWindow*)self;
    if (mw && event &&
        XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_RELEASE &&
        mw->m_sepDragActive) {
        xmw_sepDragReset(mw);
        XWidget_releaseMouse(self);
        XEvent_accept(event);
        return;
    }
    XClass_Parent(XWidget, EXWidget_MouseReleaseEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/* ==================== 生命周期与虚表 ==================== */

static void VX_mainWindow_deinit(XMainWindow* self)
{
    if (!self) return;
    /* 落点指示器是主窗口子控件（随 XObject 级联销毁，XObject.c:556-574
     * 与 m_menuBarOwned 显式删除路径不同）：析构只需隐藏并清复用位，
     * 不删除（对标 Qt 析构时 gapIndicator 作为 parentWidget 子控件一并
     * 销毁，qmainwindowlayout.cpp:2963-2964 的父子关系）。 */
    if (self->m_dropIndicator) {
        XWidget_hide(self->m_dropIndicator);
        self->m_dropIndicator = NULL;
    }
    self->m_dropAreaShown = 0;
    if (self->m_menuBarOwned && self->m_menuBar) {
        XClassDelete((XClass*)self->m_menuBar);
    }
    if (self->m_statusBarOwned && self->m_statusBar) {
        XClassDelete((XClass*)self->m_statusBar);
    }
    if (self->m_toolBars) {
        XClassDelete(self->m_toolBars);
        self->m_toolBars = NULL;
    }
    if (self->m_toolBarAreas) {
        XClassDelete(self->m_toolBarAreas);
        self->m_toolBarAreas = NULL;
    }
    if (self->m_docks) {
        XClassDelete(self->m_docks);
        self->m_docks = NULL;
    }
    if (self->m_dockAreas) {
        XClassDelete(self->m_dockAreas);
        self->m_dockAreas = NULL;
    }
    if (self->m_dockHeights) {
        XClassDelete(self->m_dockHeights);
        self->m_dockHeights = NULL;
    }
    if (self->m_dockTabGroups) {
        int64_t i;
        int64_t n = XVector_size_base((const XContainer*)self->m_dockTabGroups);
        for (i = 0; i < n; ++i) {
            XVector** group =
                (XVector**)XVector_at_base(self->m_dockTabGroups, i);
            XTabBar** bar = self->m_dockTabBars
                ? (XTabBar**)XVector_at_base(self->m_dockTabBars, i) : NULL;
            if (group && *group) XClassDelete(*group);
            /* 页签条为主窗口子控件，随控件树级联销毁，此处仅清登记。 */
            if (bar) *bar = NULL;
        }
        XClassDelete(self->m_dockTabGroups);
        self->m_dockTabGroups = NULL;
    }
    if (self->m_dockTabBars) {
        XClassDelete(self->m_dockTabBars);
        self->m_dockTabBars = NULL;
    }
    if (self->m_dockTabBarPool) {
        /* 池中页签条同为主窗口子控件，随控件树级联销毁，此处仅清登记。 */
        XClassDelete(self->m_dockTabBarPool);
        self->m_dockTabBarPool = NULL;
    }
    /* [第六波 MAINWIN 2026-12-11] tabifiedDockWidgets 借用结果缓冲（只
     * 持借用面板指针，不拥有面板；与其余平行向量同套路析构）。 */
    if (self->m_tabifiedOthers) {
        XClassDelete(self->m_tabifiedOthers);
        self->m_tabifiedOthers = NULL;
    }
    /* [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] 容器是**无父顶层窗**
     * （不在主窗口子链上），析构必须显式摘净：成员面板所有权归调用方
     * （m_docks 借用指针登记契约，removeDockWidget 头注同口径）⇒ 先把
     * 成员摘出容器（父链置空，避免 XClassDelete(容器) 经子链级联销毁
     * 调用方的面板），再逐个销毁容器、最后释放登记向量。 */
    if (self->m_dockFloatGroups) {
        int64_t gi;
        int64_t gn = XVector_size_base(
            (const XContainer*)self->m_dockFloatGroups);
        for (gi = 0; gi < gn; ++gi) {
            XWidget** winSlot = (XWidget**)XVector_at_base(
                self->m_dockFloatGroups, gi);
            if (winSlot && *winSlot) {
                /* 成员面板摘出容器（父链置空归还调用方——m_docks 借用
                 * 登记契约，面板对象归调用方销毁）；随后容器无子面板，
                 * 即时销毁无析构级联。 */
                const XVector* kids = XObject_children(
                    (const XObject*)*winSlot);
                int64_t k;
                int64_t kn = kids ? XVector_size_base(
                    (const XContainer*)kids) : 0;
                for (k = 0; k < kn; ++k) {
                    XWidget* kid = XVector_At_Base(kids, k, XWidget*);
                    if (kid) XWidget_setParent(kid, NULL, 0);
                }
                XClassDelete((XClass*)*winSlot);
                *winSlot = NULL;
            }
        }
        XClassDelete(self->m_dockFloatGroups);
        self->m_dockFloatGroups = NULL;
    }
    /* [停靠布局内核 2026-11-24 GAP-08] 树条目逐项递归回收（与逐容器
     * XClassDelete 配平套路同款；内核对象本身随宿主存储/析构收尾）。
     * 析构先行收口分隔条拖动会话（m_sepDragCell 是树条目借用指针）。 */
    xmw_sepDragReset(self);
    if (self->m_dockTree) {
        xdl_deinit(self->m_dockTree);
        XFree(self->m_dockTree, XCLASS_DEFAULT_MEMORY_TYPE);
        self->m_dockTree = NULL;
    }
    if (self->m_savedEntries) {
        XClassDelete(self->m_savedEntries);
        self->m_savedEntries = NULL;
    }
    /* [dock-options 2026-11-28] 在途落位动画收口（停表 + 条目向量释放；
     * 条目持有面板借用指针，析构期必须先于父类 deinit 清干净）。 */
    xmwDockAnimAbortAll(self);
    XClass_Deinit_Parent(XWidget, (XWidget*)self);
}

#if XMENU_ON
/* 右键弹出菜单虚槽的**基类缺省实现**（对标 QMainWindow::createPopupMenu
 * 缺省行为，qmainwindow.cpp:1453-1496）；挂表见 class_init，定义见本文件
 * 后段「XMainWindow_createPopupMenu」处的 VXMainWindow_createPopupMenu。 */
static XMenu* VXMainWindow_createPopupMenu(XMainWindow* self);
#endif /* XMENU_ON */

XVtable* XMainWindow_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XMainWindow)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent,
                             VX_mainWindow_resizeEvent);
    /* [GAP-09 可拖分隔条 2026-11-24] 鼠标三虚槽：press 命中分隔条/边界
     * 带记会话、move 写槽位差/四区厚度、release 收口；非拖动态回落父类
     * 缺省（见各 VX_mainWindow_mouse*Event 注）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VX_mainWindow_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent,
                             VX_mainWindow_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VX_mainWindow_mouseReleaseEvent);
    /* [dock-options 2026-11-28] 停靠落位动画帧定时器（AnimatedDocks 真
     * 消费；非动画定时器回落 XWidget 链——XWidget 本身不重载该槽，链即
     * XObject 缺省）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VX_mainWindow_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VX_mainWindow_deinit);
#if XMENU_ON
    /* 〔2026-11-21 开放〕createPopupMenu 由普通函数提为**虚槽**（Qt 侧即
     * virtual，qmainwindow.h:153）⇒ 派生主窗口可自定义右键弹出菜单
     * （Qt 同款：重实现并返回新建菜单，所有权转交调用方，
     * qmainwindow.cpp:1445-1449）。此前普通函数 ⇒ 派生类无法覆写
     * ⇒ 矩阵 §2 登记的「能力面缺口」。缺省行为逐条不变（见
     * VXMainWindow_createPopupMenu）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXMainWindow_CreatePopupMenu,
                             VXMainWindow_createPopupMenu);
#endif /* XMENU_ON */
    return XVTABLE_DEFAULT;
}

void XMainWindow_init(XMainWindow* self, XWidget* parent,
                      XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    /* [第六波 MAINWIN 构造语义 2026-12-11] Qt 原文
     * qmainwindow.cpp:327-331：
     *   `QMainWindow::QMainWindow(QWidget *parent, Qt::WindowFlags flags)
     *    : QWidget(..., parent, flags | Qt::Window)`
     * 且文档原句 "QMainWindow sets the Qt::Window flag itself, and will
     * hence always be created as a top-level widget."（:323-326）。
     * 故 parent 非 NULL 且 flags=0 时也必须补 Window 位——XWidget_init
     * 只在无父或 flags 带 Window 时置 m_isWindow（XWidget.c:5656-5658），
     * 不补位则主窗口被当作子控件（m_isWindow=0），「恒顶层」契约破。
     * create_ex 共用本 init（:1800-1809），无需另改。 */
    flags |= (XWidgetFlags)XWindowType_Window;
    XWidget_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XMainWindow);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    /* 对标 Qt qwidget.cpp:2288 QWidgetPrivate::paintBackground：根窗口
     * （DrawAsRoot 分支）无论 autoFillBackground 与否都先用 palette
     * Window 刷填充整片背景；XGui 默认绘制槽（XWidget.c
     * XWidget_paintEvent_default）只在 autoFillBackground 置位时回填，
     * 且平台原生窗口 background_pixel=0（黑），主窗口作为顶层不置位
     * 时菜单栏/停靠标题条之外全部露出黑底，中央标签与停靠内容文字
     * 黑字画黑底不可见（问题 #33；XDialog_init 同款置位先例）。 */
    XWidget_setAutoFillBackground((XWidget*)self, true);
    self->m_toolBars = XVector_Create(XToolBar*);
    self->m_toolBarAreas = XVector_Create(int);
    self->m_docks = XVector_Create(XDockWidget*);
    self->m_dockAreas = XVector_Create(int);
    self->m_dockHeights = XVector_Create(int);
    self->m_dockTabGroups = XVector_Create(XVector*);
    self->m_dockTabBars = XVector_Create(XTabBar*);
    self->m_dockTabBarPool = XVector_Create(XTabBar*);
    /* [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] 组浮窗容器窗口表
     * （对标 QDockWidgetGroupWindow 登记面，qmainwindowlayout.cpp:172-201
     * ——saveState 也按 findChildren<FindDirectChildrenOnly> 遍历浮窗组
     * :1224-1232；X 以平行向量承载）。 */
    self->m_dockFloatGroups = XVector_Create(XWidget*);
    /* [第六波 MAINWIN 2026-12-11] tabifiedDockWidgets 借用结果缓冲（空表
     * 起步；每次查询先清后填，见函数实现）。 */
    self->m_tabifiedOthers = XVector_Create(XDockWidget*);
    /* [停靠布局内核 2026-11-24 GAP-08] 与上方 XVector 平行登记套路同款：
     * 布局树内核对象 + saveState 侧落表向量（GAP-10 消费，本轮占位）。 */
    self->m_dockTree =
        (XDockAreaLayout*)XMalloc(sizeof(XDockAreaLayout),
                                  XCLASS_DEFAULT_MEMORY_TYPE);
    if (self->m_dockTree) xdl_init(self->m_dockTree, self);
    self->m_savedEntries = XVector_Create(XmwSavedDockEntry);
    /* [dock-options 2026-11-28] 落位动画初始态（XMemset 已清零，显式
     * 置位自文档：向量惰性创建、无表、未挂帧定时器、布局轮未武装）。 */
    self->m_dockAnims = NULL;
    self->m_dockAnimTimerId = XTIMER_INVALID_ID;
    self->m_dockAnimArm = 0;
    self->m_dockAnimSkip = NULL;
    self->m_inTabSync = false;
    self->m_leftDockWidth = 160;
    self->m_rightDockWidth = 160;
    self->m_topDockHeight = 100;
    self->m_bottomDockHeight = 100;
    /* Qt 缺省 dockOptions = AnimatedDocks | AllowTabbedDocks（0x05，
     * qmainwindowlayout.cpp:2687 `QMainWindowLayout` 构造初值；
     * 旧实现只有 0x01 ⇒ AllowTabbedDocks 缺省位缺失）。 */
    self->m_dockOptions =
        (int)(XMainWindowDockOption_AnimatedDocks |
              XMainWindowDockOption_AllowTabbedDocks);
    /* [Qt6.8 对齐 2026-11-22] 缺省图标尺寸取样式度量 PM_ToolBarIconSize
     * （对标 qmainwindow.cpp:123-125）；无度量回落 24。 */
    {
        int iconDefault = xmw_defaultIconSize(self);
        self->m_iconSizeW = (uint16_t)iconDefault;
        self->m_iconSizeH = (uint16_t)iconDefault;
    }
    /* explicitIconSize 构造为 false（对标 QMainWindowPrivate 构造，
     * qmainwindow.cpp:47；构造取值不算显式设置）。 */
    self->m_explicitIconSize = 0;
    self->m_toolButtonStyle = (int)XToolButtonStyle_IconOnly;
    self->m_activeTabifiedDock = NULL;
    self->m_dropIndicator = NULL; /* 拖放落点指示器：hoverDrop 惰性创建 */
    self->m_dropAreaShown = 0;    /* 指示器未展示（hoverDrop 幂等门） */
    /* [GAP-09 可拖分隔条 2026-11-24] 拖动会话初始态（XMemset 已清零，
     * 显式置位自文档；XDockAreaItem* 为内核树条目借用指针，会话外恒 NULL）。 */
    self->m_sepDragCell = NULL;
    self->m_sepDragIndexA = -1;
    self->m_sepDragIndexB = -1;
    self->m_sepDragBand = 0;
    self->m_sepDragActive = 0;
    XWidget_resize(self, 600, 450);

    self->m_documentMode = false;
    /* animated/dockNestingEnabled 不再是独立位：animated 缺省 true 由
       上方 m_dockOptions=AnimatedDocks 表达；dockNestingEnabled 缺省
       false 即无 AllowNestedDocks 位（对标 Qt，P0-87/P0-88）。 */
    self->m_unifiedTitleAndToolBarOnMac = false;
    /* 逐区页签位置：对标 Qt QMainWindowLayout::tabPositions[]——四区缺省
       全 **South(1)**（qmainwindowlayout.cpp:2710-2712
       `tabPositions[i] = QTabWidget::South`）。旧实现全 0(North) 与 Qt
       缺省不符。 */
    self->m_tabPositions[0] = 1;
    self->m_tabPositions[1] = 1;
    self->m_tabPositions[2] = 1;
    self->m_tabPositions[3] = 1;
    self->m_tabShape = 0;
    self->m_stateVersion = 0;
    /* 四角缺省归属（对标 QDockAreaLayout 构造，qdockarealayout.cpp:
     * 2374-2377）：TopLeft/TopRight=Top、BottomLeft/BottomRight=Bottom
     * ⇒ 半字节序 4/4/8/8（Top=0x4、Bottom=0x8，同 Qt::DockWidgetArea）
     * ⇒ 0x8844。缺省下上下行满宽、左右列夹在行之间，与本族既有几何
     * 逐像素等价（旧值 0＝四角 NoDockWidgetArea，与 Qt 缺省不符）。 */
    self->m_corner = 0x8844;
}

XMainWindow* XMainWindow_create_ex(XMemoryType memory, XWidget* parent,
                                   XWidgetFlags flags)
{
    XMainWindow* self =
        (XMainWindow*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XMainWindow_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 菜单栏与状态栏 ==================== */

/** @brief Qt QWidgetPrivate::isExplicitlyHidden 的框架对位（与
 *  XStatusBar.c 的 xsb_isExplicitlyHidden 同式）。
 *  对标 Qt 6.8 qwidget.cpp:8426-8429：
 *    `return q->isHidden() && q->testAttribute(Qt::WA_WState_ExplicitShowHide);`
 *  ——仅「显式 hide() 过」的控件算数；构造初值（XWidget_init 顶层
 *  Hidden 位 / Qt qwidget.cpp:989）不算，顶层新建条照常 show。 */
static bool xmw_isExplicitlyHidden(const XWidget* widget)
{
    return widget && XWidget_isHidden(widget) &&
           XWidget_testAttribute(widget, XWidgetAttribute_ExplicitShowHide);
}

/** @brief set* 替换旧条的延迟销毁（hide + deleteLater 的框架对位）。
 *  对标 Qt 6.8 qmainwindow.cpp:570-573（setStatusBar）/ :598-601
 *  （setCentralWidget）/ :527-532（setMenuBar）：旧条 hide 后
 *  deleteLater——同帧内调用方与旧条上的挂接（信号槽/定时器）仍可安全
 *  走到帧尾；同步销毁会让帧内再触碰旧条直接 UAF。堆对象走
 *  XObject_deleteLater（兑现时释放内存，Qt deleteLater 同款）；栈/成员
 *  对象走 XObject_deinitLater（只反初始化，与 XClass_delete_base 的
 *  栈分支同口径，XClass.h:242「栈对象仅反初始化，不释放结构体」）。 */
static void xmw_deleteOldBarLater(XWidget* old)
{
    if (!old) return;
    XWidget_hide(old);
    if (Class_IsHeap(old))
        XObject_deleteLater((XObject*)old);
    else
        XObject_deinitLater((XObject*)old);
}

XWidget* XMainWindow_menuBar(XMainWindow* self)
{
    if (!self) return NULL;
    if (!self->m_menuBar) {
#if XMENUBAR_ON
        self->m_menuBar = (XWidget*)XMenuBar_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE, (XWidget*)self, 0);
        self->m_menuBarOwned = true;
        if (self->m_menuBar) XWidget_show(self->m_menuBar);
#endif
    }
    return self->m_menuBar;
}

void XMainWindow_setMenuBar(XMainWindow* self, XWidget* menuBar)
{
    XWidget* old;
    if (!self) return;
    old = self->m_menuBar;
    if (old && old != menuBar) {
        /* 对标 Qt（qmainwindow.cpp:527-532 setMenuBar）：替换时**旧控件
         * 隐藏并延迟销毁**（hide + deleteLater，xmw_deleteOldBarLater）。
         * 旧实现「仅内部创建的才删、外部控件保留」与 Qt 不一致：外部
         * 控件经 setParent 已挂到本窗（所有权已转移），替换后留着即成
         * 无主控件（泄漏 + 调用方持陈旧指针）。
         * Qt 额外的 setParent(nullptr)（qmainwindow.cpp:529）不做：
         * 延迟销毁下旧条挂父到兑现无观测差异，而 X 顶层化路径会立即
         * 建窗（见 XWidget_setParent 的 [顶层化建窗] 注释）。 */
        xmw_deleteOldBarLater(old);
    }
    self->m_menuBar = menuBar;
    self->m_menuBarOwned = false;
    if (menuBar) {
        XWidget_setParent(menuBar, (XWidget*)self, 0);
        /* 对标 qlayout.cpp:862-867 needShow（QLayout::setMenuBar →
         * reparentChildWidgets 排队 _q_showIfNotHidden，qwidget.cpp:
         * 8431-8435 `if (!isExplicitlyHidden()) q->setVisible(true);`）：
         * 仅「未被显式隐藏」才 show。Qt 的 mw->isVisible() 前半条件在
         * X 显隐模型下由 setVisible 自身的父链语义覆盖（挂到不可见父
         * 只生效于父 show 之后），不重复判定——避免顶层新建新条的
         * Hidden 位滞留（X setParent 不清构造初值 Hidden，滞留会让
         * 主窗后续 show 带不出状态栏）。 */
        if (!xmw_isExplicitlyHidden(menuBar))
            XWidget_show(menuBar);
    }
    xmw_layout(self);
}

XWidget* XMainWindow_menuWidget(const XMainWindow* self)
{
    return self ? self->m_menuBar : NULL;
}

void XMainWindow_setMenuWidget(XMainWindow* self, XWidget* menuWidget)
{
    /* 与 setMenuBar 等价（Qt 中 setMenuBar 即转发 setMenuWidget）：
     * 内部创建的旧菜单栏随替换删除，外部控件始终为借用指针。 */
    XMainWindow_setMenuBar(self, menuWidget);
}

#if XMENU_ON
/** @brief 右键弹出菜单虚槽的**基类缺省实现**（对标
 *         QMainWindow::createPopupMenu，qmainwindow.cpp:1453-1496）。
 *  @details 缺省口径与 Qt 逐条一致：菜单从 NULL 起步，先挂各**停靠中**
 *           面板的 toggleViewAction（借用挂接，动作本体仍归停靠面板/
 *           工具栏）、再加分隔条，最后挂各工具栏的 toggleViewAction；
 *           浮动面板（XDockWidget_isFloating）两项都跳过（Qt 以
 *           dockAreaLayout.indexOf 过滤，qmainwindow.cpp:1465-1471）；
 *           既无停靠面板也无工具栏时返回 NULL（对齐 Qt 返回 nullptr，
 *           不建空菜单）。
 *           〔有界差异〕Qt 的菜单存在性按 findChildren 的**子控件数**
 *           判定，连未登记进布局的 QDockWidget 子控件也算（qmainwindow.cpp:
 *           1455-1477）；X 的主窗以 m_docks 登记表为布局事实源，未登记
 *           子控件不可见 ⇒ 维持「无可填充项 ⇒ NULL」不变（差异已在矩阵
 *           台账登记）。
 *           新建菜单的父对象设为本主窗口（未释放时随主窗口析构级联
 *           销毁），**所有权归调用方**（Qt 同款：ownership of the popup
 *           menu is transferred to the caller，qmainwindow.cpp:1446-1448）。
 *  @note    〔2026-11-21 开放〕本函数此前是公开入口 `XMainWindow_createPopupMenu`
 *           的唯一实现；现拆成「static 缺省实现（挂表）+ 公开分派入口」，
 *           **行为逐条不变**，只是派生主窗口得以覆写本槽。 */
static XMenu* VXMainWindow_createPopupMenu(XMainWindow* self)
{
    XMenu* menu;
    int64_t i;
    int64_t n;
    int64_t dockCount;
    int64_t toolBarCount;
    if (!self) return NULL;
    /* 先统计可填充项（跳过 NULL 哨兵条目：NULL 工具栏 = 断行占位）。
     * 对标 Qt 6.8 QMainWindow::createPopupMenu（qmainwindow.cpp:
     * 1453-1496）：menu 从 nullptr 起步，若既无可挂的停靠面板也无
     * 工具栏则直接返回 nullptr，不建空菜单。 */
    dockCount = 0;
    toolBarCount = 0;
#if XDOCKWIDGET_ON
    if (self->m_docks) {
        n = XVector_size_base((const XContainer*)self->m_docks);
        for (i = 0; i < n; ++i) {
            XDockWidget* dock =
                *(XDockWidget**)XVector_at_base(self->m_docks, i);
            /* 浮动面板不参与弹出菜单：Qt 的填充循环按
             * `dockAreaLayout.indexOf(dockWidget).isEmpty()` 过滤——浮出后
             * 面板已不在停靠布局（qmainwindow.cpp:1465-1471）；本框架浮出
             * 即脱离主窗父链（XDockWidget_isFloating == isWindow），登记表
             * 计数与填充两处都要排除，否则浮动面板会多出/toggleViewAction
             * 让「无可填充项 ⇒ NULL」判据失真。 */
            if (!dock || XDockWidget_isFloating(dock)) continue;
            ++dockCount;
        }
    }
#endif
#if XTOOLBAR_ON
    if (self->m_toolBars) {
        n = XVector_size_base((const XContainer*)self->m_toolBars);
        for (i = 0; i < n; ++i) {
            XToolBar* tb = *(XToolBar**)XVector_at_base(self->m_toolBars, i);
            if (tb) ++toolBarCount;
        }
    }
#endif
    if (dockCount == 0 && toolBarCount == 0) return NULL;
    /* 父对象设为主窗口：调用方未释放时随主窗口析构级联销毁；
     * 所有权按 Qt 约定转移给调用方。 */
    menu = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (XWidget*)self, "");
    if (!menu) return NULL;
    /* 对标 QMainWindow::createPopupMenu 的填充顺序：先停靠面板的
       toggleViewAction，再分隔条（qmainwindow.cpp:1478），最后工具栏。
       XMenu_insertAction 为借用挂接，动作本体仍归工具栏/停靠面板，
       Qt 同语义。 */
#if XDOCKWIDGET_ON
    if (self->m_docks) {
        n = XVector_size_base((const XContainer*)self->m_docks);
        for (i = 0; i < n; ++i) {
            XDockWidget* dock =
                *(XDockWidget**)XVector_at_base(self->m_docks, i);
            /* 浮动面板跳过（与上方计数同判据；Qt qmainwindow.cpp:
             * 1465-1471 的 dockAreaLayout.indexOf 过滤）。 */
            if (!dock || XDockWidget_isFloating(dock)) continue;
            XMenu_insertAction(menu, NULL,
                               XDockWidget_toggleViewAction(dock));
        }
        if (dockCount > 0) XMenu_addSeparator(menu);
    }
#endif
#if XTOOLBAR_ON
    if (self->m_toolBars) {
        n = XVector_size_base((const XContainer*)self->m_toolBars);
        for (i = 0; i < n; ++i) {
            XToolBar* tb = *(XToolBar**)XVector_at_base(self->m_toolBars, i);
            if (tb)
                XMenu_insertAction(menu, NULL, XToolBar_toggleViewAction(tb));
        }
    }
#endif
    return menu;
}

/** @brief 右键弹出菜单的**对外入口**：按虚表槽分派（对标 virtual
 *         createPopupMenu，qmainwindow.h:153）。
 *  @details 派生主窗口在 `XVTABLE_OVERLOAD_DEFAULT(EXMainWindow_CreatePopupMenu,
 *           …)` 挂自己的实现即可接管本入口；未挂表时走基类缺省
 *           （VXMainWindow_createPopupMenu，行为与改造前逐条一致）。
 *           派生槽内要回落基类口径用
 *           `XClass_Parent(XMainWindow, EXMainWindow_CreatePopupMenu,
 *           XMenu*(*)(XMainWindow*))`。
 *  @param self 目标主窗口；可为 NULL。
 *  @return 新建的 XMenu 指针，所有权归调用方；NULL 表示无可填充项
 *         （对齐 Qt 返回 nullptr）。 */
XMenu* XMainWindow_createPopupMenu(XMainWindow* self)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return NULL;
    if (!XClassGetVirtualFunc(self, EXMainWindow_CreatePopupMenu, XMenu*))
        return VXMainWindow_createPopupMenu(self);
    return XClassGetVirtualFunc(self, EXMainWindow_CreatePopupMenu,
                                XMenu* (*)(XMainWindow*))(self);
}
#endif /* XMENU_ON */

XWidget* XMainWindow_statusBar(XMainWindow* self)
{
    if (!self) return NULL;
    if (!self->m_statusBar) {
#if XSTATUSBAR_ON
        self->m_statusBar = (XWidget*)XStatusBar_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE, (XWidget*)self, 0);
        self->m_statusBarOwned = true;
        if (self->m_statusBar) XWidget_show(self->m_statusBar);
#endif
    }
    return self->m_statusBar;
}

void XMainWindow_setStatusBar(XMainWindow* self, XWidget* statusBar)
{
    XWidget* old;
    if (!self) return;
    old = self->m_statusBar;
    if (old && old != statusBar) {
        /* 对标 Qt（qmainwindow.cpp:566-575）：替换时旧状态栏隐藏并
         * **延迟销毁**（hide + deleteLater，xmw_deleteOldBarLater）——
         * 同帧内调用方再触碰旧条安全；旧实现同步 XClassDelete，同帧
         * 触碰即 UAF。 */
        xmw_deleteOldBarLater(old);
    }
    self->m_statusBar = statusBar;
    self->m_statusBarOwned = false;
    if (statusBar) {
        XWidget_setParent(statusBar, (XWidget*)self, 0);
        /* 对标 qlayout.cpp:862-867 needShow（QMainWindowLayout::
         * setStatusBar → addChildWidget 排队 _q_showIfNotHidden，
         * qmainwindowlayout.cpp:2745-2746 + qwidget.cpp:8431-8435）：
         * 仅「未被显式隐藏」才 show——显式 hide 过的新条保持隐藏；
         * 主窗不可见的时机条件由 setVisible 的父链语义覆盖（注释同
         * setMenuBar），顶层新建新条照常 show。 */
        if (!xmw_isExplicitlyHidden(statusBar))
            XWidget_show(statusBar);
    }
    xmw_layout(self);
}

/* ==================== 中央控件与工具栏 ==================== */

void XMainWindow_setCentralWidget(XMainWindow* self, XWidget* widget)
{
    XWidget* old;
    if (!self) return;
    old = self->m_central;
    if (old && old != widget) {
        /* 对标 Qt（qmainwindow.cpp:594-602 setCentralWidget）：替换时旧
         * 中央控件隐藏并**延迟销毁**（hide + deleteLater，
         * xmw_deleteOldBarLater）；「QMainWindow takes ownership of the
         * widget pointer and deletes it at the appropriate time」——
         * 所有权随 setParent 转移，替换即销毁（延迟到帧尾兑现），不留
         * 无主控件。 */
        xmw_deleteOldBarLater(old);
    }
    self->m_central = widget;
    if (widget) {
        XWidget_setParent(widget, (XWidget*)self, 0);
        /* 对标 qlayout.cpp:862-867 needShow（QMainWindowLayout::
         * setCentralWidget → addChildWidget 排队 _q_showIfNotHidden）：
         * 仅「未被显式隐藏」才 show（时机条件由 setVisible 的父链语义
         * 覆盖，注释同 setMenuBar）。 */
        if (!xmw_isExplicitlyHidden(widget))
            XWidget_show(widget);
    }
    xmw_layout(self);
}

XWidget* XMainWindow_centralWidget(const XMainWindow* self)
{
    return self ? self->m_central : NULL;
}

XWidget* XMainWindow_takeCentralWidget(XMainWindow* self)
{
    XWidget* widget = self ? self->m_central : NULL;
    if (widget) {
        XWidget_setParent(widget, NULL, 0);
        self->m_central = NULL;
    }
    return widget;
}

/**
 * @brief      校验工具栏停靠区参数（对标 Qt QMainWindow::checkToolBarArea，
 *             qmainwindow.cpp:664-677）。
 * @details    Qt 只接受 Left/Right/Top/Bottom 四个 ToolBarArea，非法值
 *             告警 "QMainWindow::addToolBar: invalid 'area' argument" 并
 *             **拒绝挂载**（本机 Qt 6.8.0 探针：addToolBar((ToolBarArea)0)
 *             与 (ToolBarArea)3 均告警且 toolBarArea 恒 0）。
 * @param      area 停靠区码（XDockWidgetArea，数值与 Qt::ToolBarArea 一致：
 *             Left=1/Right=2/Top=4/Bottom=8）。
 * @return     合法返回 true；非法返回 false。
 */
static bool xmw_checkToolBarArea(int area)
{
    return area == (int)XDockWidgetArea_Left ||
           area == (int)XDockWidgetArea_Right ||
           area == (int)XDockWidgetArea_Top ||
           area == (int)XDockWidgetArea_Bottom;
}

/**
 * @brief      查询工具栏是否允许停在指定停靠区（对标 QToolBar::
 *             isAreaAllowed，qtoolbar.h:48-49 内联实现
 *             `(allowedAreas() & area) == area`）。
 * @details    非 XToolBar 控件（如普通 QWidget 占位）无该属性 ⇒ 视为
 *             不受限（返回 true）。
 * @param      toolbar 目标控件借用指针；可为 NULL。
 * @param      area 停靠区码（单个位）。
 * @return     允许返回 true。
 */
static bool xmw_toolBarAreaAllowed(const XWidget* toolbar, int area)
{
#if XTOOLBAR_ON
    if (toolbar &&
        XClassGetVtable((XObject*)toolbar) == XToolBar_class_init())
        return XToolBar_isAreaAllowed((const XToolBar*)toolbar, area);
#else
    (void)toolbar;
    (void)area;
#endif /* XTOOLBAR_ON */
    return true;
}

/**
 * @brief      工具栏图标尺寸变化槽：主窗口重排。
 * @details    工具栏的 sizeHint 高度随图标尺寸变化（xtb_refreshSizeHint），
 *             而主窗口的工具栏行高取工具栏 sizeHint（xmw_toolBarHeight）
 *             ⇒ 图标尺寸一变，行高须同步重排，否则大图标被旧行高裁掉。
 *             对标 Qt：图标尺寸变化经布局失效传播（QToolBar::setIconSize
 *             末尾 `d->layout->invalidate()`，qtoolbar.cpp:706）。
 * @param      receiver 接收方（主窗口）。
 * @param      args 信号载荷（宽、高两个 int）；可为 NULL。
 */
static void xmw_toolBarIconSizeSlot(XObject* receiver, XVarList* args)
{
    XMainWindow* self = (XMainWindow*)receiver;
    if (args) {
        int w = 0;
        int h = 0;
        XVarList_args_2(args, int, wArg, int, hArg);
        w = wArg;
        h = hArg;
        (void)w;
        (void)h;
    }
    xmw_layout(self);
}

/**
 * @brief      把主窗口的图标尺寸/按钮风格回填给一条工具栏。
 * @details    对标 QMainWindow::addToolBar（qmainwindow.cpp:740-744）：
 *             挂载后调 `_q_updateIconSize(d->iconSize)` 与
 *             `_q_updateToolButtonStyle(d->toolButtonStyle)`。两条工具栏
 *             应用入口只在工具栏自身**未显式设置**时覆盖（qtoolbar.cpp:
 *             88-105），因此用户显式设置过的尺寸/风格不会被主窗抹掉。
 *             非 XToolBar 控件无该属性 ⇒ 无动作。
 * @param      self 目标主窗口。
 * @param      toolbar 工具栏/控件借用指针；可为 NULL。
 * @return     无返回值。
 */
static void xmw_applyParentToolBarProperties(XMainWindow* self,
                                             XWidget* toolbar)
{
    if (!self || !toolbar) return;
#if XTOOLBAR_ON
    if (XClassGetVtable((XObject*)toolbar) == XToolBar_class_init()) {
        XSize size;
        XSize_init(&size, self->m_iconSizeW, self->m_iconSizeH);
        XToolBar_applyParentIconSize((XToolBar*)toolbar, size);
        XToolBar_applyParentToolButtonStyle((XToolBar*)toolbar,
                                            (int)self->m_toolButtonStyle);
    }
#else
    (void)self;
    (void)toolbar;
#endif /* XTOOLBAR_ON */
}

/**
 * @brief      工具栏拖拽落点的分区判定（对标 QToolBarAreaLayout::gapIndex
 *             + QMainWindowLayout::hover 的 toToolBarArea(path.at(1))）。
 * @details    两段判定：
 *             ① **停靠工具栏行包含 ⇒ Top**（Qt 的 line.rect.contains 完美
 *                命中分支，qtoolbararealayout.cpp:449-459——落点已在顶部
 *                工具栏行内时，不论横向位置一律归 Top 区，行矩形包含优先
 *                于边缘距离）；
 *             ② 其余按**三分分区**（任务裁定口径，与停靠面板的
 *                xmw_dropAreaAt 同源：横向外 1/3 = Left、横内 1/3 =
 *                Right；横向中带内再判纵向外 1/3 = Top、纵内 1/3 =
 *                Bottom、双中带 = 中央带）。中央带无落点——Qt 的
 *                gapIndex 在全部 dock 矩形之外（空区感知距离 80 也够不
 *                到）时返回空路径 ⇒ hover 清路径 ⇒ plug 失败
 *                （qmainwindowlayout.cpp:3114-3137），工具栏保持浮动。
 * @param      self 目标主窗口；可为 NULL。
 * @param      globalPos 落点全局坐标；可为 NULL。
 * @return     落点区域码（Left/Right/Top/Bottom）；无落点返回
 *             XDockWidgetArea_NoDockWidgetArea。
 */
static int xmw_toolBarDropAreaAt(const XMainWindow* self,
                                 const XPoint* globalPos)
{
    XPoint local;
    XMargins fm;
    int w;
    int h;
    int top;
    int rowsH;
    int lx;
    int ly;
    if (!self || !globalPos)
        return (int)XDockWidgetArea_NoDockWidgetArea;
    w = XWidget_width((const XWidget*)self);
    h = XWidget_height((const XWidget*)self);
    if (w <= 0 || h <= 0)
        return (int)XDockWidgetArea_NoDockWidgetArea;
    local = XWidget_mapFromGlobal((const XWidget*)self, globalPos);
    if (local.x < 0 || local.x >= w || local.y < 0 || local.y >= h)
        return (int)XDockWidgetArea_NoDockWidgetArea;
    /* ① 停靠工具栏行包含（行带 = CSD 装饰让位 + 菜单栏 + 顶部工具栏
     * **行高之和**；[工具栏断行 2026-12-03] 行内并排后不再是「逐工具栏
     * 各一行」，占用与 xmw_layout 共用 xmw_topRowsHeight 的行分组）。 */
    fm = XWindowDecoration_marginsFor((const XWidget*)self);
    top = fm.top;
    if (self->m_menuBar && XWidget_isVisible(self->m_menuBar))
        top += xmw_menuHeight();
    rowsH = xmw_topRowsHeight(self);
    if (rowsH > 0 && local.x >= fm.left && local.x < w - fm.right &&
        local.y >= top && local.y < top + rowsH)
        return (int)XDockWidgetArea_Top;
    /* ② 三分分区（×3 后比较避免整除截断划错带，同 xmw_dropAreaAt）。 */
    lx = local.x;
    ly = local.y;
    if (lx * 3 < w) return (int)XDockWidgetArea_Left;
    if (lx * 3 >= w * 2) return (int)XDockWidgetArea_Right;
    if (ly * 3 < h) return (int)XDockWidgetArea_Top;
    if (ly * 3 >= h * 2) return (int)XDockWidgetArea_Bottom;
    /* 中央带：Qt 无 gap 路径 ⇒ plug 失败（保持浮动）。 */
    return (int)XDockWidgetArea_NoDockWidgetArea;
}

bool XMainWindow_plugToolBarAt(XMainWindow* self, XWidget* toolbar,
                               const XPoint* globalPos)
{
    int64_t idx;
    int area;
    if (!self || !toolbar || !globalPos) return false;
    if (!self->m_toolBars || !self->m_toolBarAreas) return false;
#if XTOOLBAR_ON
    /* 只服务 XToolBar 的拖拽收口（非工具栏控件走各自体系）。 */
    if (XClassGetVtable((XObject*)toolbar) != XToolBar_class_init())
        return false;
#endif /* XTOOLBAR_ON */
    idx = xmw_toolBarIndex(self, toolbar);
    if (idx < 0) {
        /* 未登记工具栏（直接 setParent 进主窗的）：没有登记区可谈落点
         * 语义，按旧「释放点在宿主内即归位」收口。 */
        XWidget_setParent(toolbar, (XWidget*)self, 0);
        XWidget_show(toolbar);
        xmw_layout(self);
        return true;
    }
    area = xmw_toolBarDropAreaAt(self, globalPos);
    if (area == (int)XDockWidgetArea_NoDockWidgetArea) return false;
    /* allowedAreas 拖拽落点真实校验（对标 qmainwindowlayout.cpp:
     * 3121-3127 `allowed = tb->isAreaAllowed(toToolBarArea(path.at(1)))`；
     * 为假 ⇒ hover 清落点路径 ⇒ plug 失败 ⇒ endDrag 弹回，非法落点不
     * 吞——浮出态保持，交用户再拖）。 */
    if (!xmw_toolBarAreaAllowed(toolbar, area)) return false;
    /* plug：落点为 Top 区才重登记区域（X 的工具栏停靠行只有 Top，
     * xmw_isTopToolBar/xmw_layout 仅摆 Top 行）；Left/Right/Bottom 落点
     * 无法落位（等价分支残差，见头文件 @details），保留原登记区归位。 */
    if (area == (int)XDockWidgetArea_Top) {
        int* slot = (int*)XVector_at_base(self->m_toolBarAreas, idx);
        if (slot && *slot != area) *slot = area;
    }
    /* 归位：换父回宿主（isWindow→false，换父事件发 topLevelChanged
     * (false)），登记区/行几何随之重排。 */
    XWidget_setParent(toolbar, (XWidget*)self, 0);
    XWidget_show(toolbar);
    xmw_layout(self);
    return true;
}

void XMainWindow_addToolBar(XMainWindow* self, int area, XWidget* toolbar)
{
    int64_t i;
    int64_t n;
    int areaVal = area;
    if (!self || !toolbar || !self->m_toolBars) return;
    /* ① 区域参数合法性（对标 Qt checkToolBarArea，qmainwindow.cpp:664-677：
     *    非法区域告警并拒绝挂载；本机 Qt 6.8.0 探针同口径）。 */
    if (!xmw_checkToolBarArea(areaVal)) {
        XPrintf("QMainWindow::addToolBar: invalid 'area' argument\n");
        return;
    }
    /* ② allowedAreas 校验（**allowedAreas 的挂载点消费**）。
     *    Qt 的原生消费点在**拖拽落点**（qmainwindowlayout.cpp:3121-3127
     *    `allowed = tb->isAreaAllowed(toToolBarArea(path.at(1)))`，为假
     *    即清空落点路径 ⇒ 工具栏弹回），`QMainWindow::addToolBar` 本身
     *    **不**校验——本机 Qt 6.8.0 探针：allowedAreas=Top 时
     *    addToolBar(Bottom) 仍成功，toolBarArea 返回 Bottom(8)。X 的
     *    落点消费已落地（XMainWindow_plugToolBarAt：拖拽释放经落点分区
     *    + isAreaAllowed 校验，非法 ⇒ plug 失败 ⇒ 保持浮动）；本挂载点
     *    拒收是 X 的移植口径（比 Qt 严一档，约束程序化挂载），保留。
     *    [第六波 2026-12-11] 该拒收与 Qt 不符，但订正需同步改
     *    Test/QtAlign/XToolBarAlignTest.c:777 的旧行为锁（该文件不在本
     *    lane 允许清单），按纪律④停下、登记为 skipped。 */
    if (!xmw_toolBarAreaAllowed(toolbar, areaVal)) {
        XPrintf("QMainWindow::addToolBar: toolbar does not allow this "
                "area\n");
        return;
    }
    /* 对标 QMainWindowLayout::addToolBar（qmainwindowlayout.cpp:1539-1558）：
     * 工具栏**已在布局中**时是「移动」而非「再加一条」——Qt 的
     * QToolBarAreaLayout 以工具栏指针为键存条目，再次 addToolBar 只改区域，
     * 不产生第二条登记（本机 Qt 6.8.0 实测：addToolBar(Left,&tb) →
     * addToolBar(Bottom,&tb) → addToolBar(&tb) 后 toolBarArea(&tb) 依次
     * 为 1 / 8 / 4，恒单条）。旧实现无条件 push，重复登记会让
     * toolBarArea/toolBarBreak 读到**最旧**那条（实测 Qt 返回最新区域，
     * 旧实现不），且布局把同一工具栏摆两次。 */
    n = XVector_size_base((const XContainer*)self->m_toolBars);
    for (i = 0; i < n; ++i) {
        XWidget** slot = (XWidget**)XVector_at_base(self->m_toolBars, i);
        int* areaSlot = self->m_toolBarAreas
                            ? (int*)XVector_at_base(self->m_toolBarAreas, i)
                            : NULL;
        if (!slot || *slot != toolbar) continue;
        if (areaSlot && *areaSlot != areaVal) {
            *areaSlot = areaVal;
            xmw_layout(self);
        }
        /* Qt 对「已托管工具栏再次 addToolBar（移动）」同样重放
         * _q_updateIconSize/_q_updateToolButtonStyle（qmainwindow.cpp:
         * 740-744 在 removeToolBar 之后无条件调用）。 */
#if XTOOLBAR_ON
        /* 登记/换宿主回链（QPointer 纪律）：浮动工具栏再拖回归要靠它
         * 找回宿主（XDockWidget::m_host 同款，见 XToolBar_setDockHost）。 */
        if (XClassGetVtable((XObject*)toolbar) == XToolBar_class_init())
            XToolBar_setDockHost((XToolBar*)toolbar, (XWidget*)self);
#endif /* XTOOLBAR_ON */
        xmw_applyParentToolBarProperties(self, toolbar);
        return;
    }
    XWidget_setParent(toolbar, (XWidget*)self, 0);
    XVector_push_back_1_base(self->m_toolBars, &toolbar);
    XVector_push_back_1_base(self->m_toolBarAreas, &areaVal);
    /* 对标 qmainwindow.cpp:740-741：挂载后先回填主窗 iconSize 与
     * toolButtonStyle（工具栏显式设置过者不覆盖），再建立监听。 */
    xmw_applyParentToolBarProperties(self, toolbar);
#if XTOOLBAR_ON
    if (XClassGetVtable((XObject*)toolbar) == XToolBar_class_init()) {
        /* 登记宿主回链（QPointer 纪律）：浮动工具栏再拖回归要靠它找回
         * 宿主（XDockWidget::m_host 同款，见 XToolBar_setDockHost）。 */
        XToolBar_setDockHost((XToolBar*)toolbar, (XWidget*)self);
        /* 订阅工具栏的图标尺寸变化：行高随图标尺寸变化（xmw_toolBarHeight）
         * ⇒ 主窗口须同步重排（对标 Qt QToolBar::setIconSize 末尾
         * `d->layout->invalidate()`，qtoolbar.cpp:706）。 */
        XObject_connect((XObject*)toolbar,
                        XSignal(XToolBar_iconSizeChanged_signal),
                        (XObject*)self, xmw_toolBarIconSizeSlot,
                        XConnectionType_Direct);
    }
#endif /* XTOOLBAR_ON */
    XWidget_show(toolbar);
    xmw_layout(self);
}

void XMainWindow_addToolBar_2(XMainWindow* self, XWidget* toolbar)
{
    /* 对标 Qt QMainWindow::addToolBar(QToolBar*)：缺省加到顶部区域。 */
    XMainWindow_addToolBar(self, (int)XDockWidgetArea_Top, toolbar);
}

XWidget* XMainWindow_addToolBar_3(XMainWindow* self,
                                  const char* utf8Title)
{
    XWidget* toolbar = NULL;
    if (!self) return NULL;
#if XTOOLBAR_ON
    toolbar = (XWidget*)XToolBar_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, (XWidget*)self, 0);
    if (toolbar) {
        XWidget_setWindowTitle_2((XWidget*)toolbar,
                                 utf8Title ? utf8Title : "");
        XMainWindow_addToolBar(self, (int)XDockWidgetArea_Top, toolbar);
    }
#endif
    return toolbar;
}

int XMainWindow_iconSize(const XMainWindow* self)
{
    /* NULL 缺省口径：样式公共缺省 24（PM_ToolBarIconSize，
     * qcommonstyle.cpp:4797-4802）。 */
    return self ? (int)self->m_iconSizeW : 24;
}

XSize XMainWindow_iconSize_2(const XMainWindow* self)
{
    XSize size;
    if (!self) {
        XSize_init(&size, 24, 24);
        return size;
    }
    XSize_init(&size, self->m_iconSizeW, self->m_iconSizeH);
    return size;
}

void XMainWindow_setIconSize(XMainWindow* self, int size)
{
    XSize s;
    if (!self) return;
    XSize_init(&s, size, size);
    XMainWindow_setIconSize_2(self, s);
}

void XMainWindow_setIconSize_2(XMainWindow* self, XSize size)
{
    bool valid;
    int outWidth;
    int outHeight;
    if (!self) return;
    /* 对标 qmainwindow.cpp:410-422：
     *   QSize sz = iconSize;
     *   if (!sz.isValid()) { metric = style()->pixelMetric(
     *       PM_ToolBarIconSize, nullptr, this); sz = QSize(metric, metric); }
     *   if (d->iconSize != sz) { d->iconSize = sz; emit iconSizeChanged(sz); }
     *   d->explicitIconSize = iconSize.isValid();
     * 有效性判据与 QSize::isValid 同边界（qsize.h:127-128
     * `wd >= 0 && ht >= 0`）：**0×0 合法并被原样采纳**（iconSize()=
     * {0,0}、explicit=true、图标缩为 0），只有**负轴**才回退样式缺省
     * 〔2026-12-10 订正：旧实现把「任一轴 <= 0」都当无效，0×0 被误
     * 回退成样式缺省 24，与 Qt 不符〕。 */
    valid = (size.width >= 0 && size.height >= 0);
    outWidth = size.width;
    outHeight = size.height;
    if (!valid) {
        outWidth = xmw_defaultIconSize(self);
        outHeight = outWidth;
    }
    if (outWidth != (int)self->m_iconSizeW ||
        outHeight != (int)self->m_iconSizeH) {
        self->m_iconSizeW = (uint16_t)outWidth;
        self->m_iconSizeH = (uint16_t)outHeight;
        /* 对齐 Qt：主窗口 iconSizeChanged 连接到各工具栏的
         * _q_updateIconSize。XToolBar_applyParentIconSize 按宽高两维下发，
         * 且**仅**覆盖未显式设置图标尺寸的工具栏（Qt 同款）。
         * 〔等价实现〕不建持续信号连接，直接遍历应用——可观察行为与
         * Qt 的 iconSizeChanged→_q_updateIconSize 一致（连接可省略）。 */
        if (self->m_toolBars) {
            XSize applied;
            int64_t i;
            int64_t n;
            XSize_init(&applied, outWidth, outHeight);
            n = XVector_size_base((const XContainer*)self->m_toolBars);
            for (i = 0; i < n; ++i) {
                XToolBar* tb =
                    XVector_At_Base(self->m_toolBars, i, XToolBar*);
                /* 非 XToolBar 的占位控件没有该属性（addToolBar 接受任意
                 * XWidget* 是本框架扩展）⇒ 跳过，避免误调。 */
                if (tb &&
                    XClassGetVtable((XObject*)tb) == XToolBar_class_init())
                    XToolBar_applyParentIconSize(tb, applied);
            }
        }
        /* 工具栏 sizeHint 高度随图标尺寸变化 ⇒ 顶部工具栏行高随之变化，
         * 重排主窗口（与 xmw_layout 的行高口径同源）。 */
        xmw_layout(self);
        XMainWindow_iconSizeChanged_signal(self, outWidth, outHeight);
    }
    /* 对标 qmainwindow.cpp:422：按**入参**有效性置显式位（与回退结果、
     * 是否发生变化均无关）。 */
    self->m_explicitIconSize = valid ? 1u : 0u;
}

/* ==================== 停靠面板 ==================== */

/**
 * @brief      在停靠面板登记表中查找面板下标。
 * @param      self 目标主窗口；可为 NULL。
 * @param      dock 停靠面板借用指针；可为 NULL。
 * @return     找到返回下标；未登记或参数无效返回 -1。
 */
static int64_t xmw_dockIndex(const XMainWindow* self, const XDockWidget* dock)
{
    int64_t i;
    int64_t n;
    if (!self || !dock || !self->m_docks) return -1;
    n = XVector_size_base((const XContainer*)self->m_docks);
    for (i = 0; i < n; ++i) {
        XDockWidget* d = XVector_At_Base(self->m_docks, i, XDockWidget*);
        if (d == dock) return i;
    }
    return -1;
}

/**
 * @brief      查询停靠面板所在的标签组。
 * @param      self 目标主窗口；可为 NULL。
 * @param      dock 停靠面板借用指针；可为 NULL。
 * @return     内部标签组数组借用指针（元素为 XDockWidget*）；未成组或
 *             参数无效返回 NULL。
 */
static XVector* xmw_dockGroupOf(const XMainWindow* self,
                                const XDockWidget* dock)
{
    int64_t g;
    int64_t gn;
    if (!self || !dock || !self->m_dockTabGroups) return NULL;
    gn = XVector_size_base((const XContainer*)self->m_dockTabGroups);
    for (g = 0; g < gn; ++g) {
        XVector* group =
            XVector_At_Base(self->m_dockTabGroups, g, XVector*);
        int64_t i;
        int64_t n;
        if (!group) continue;
        n = XVector_size_base((const XContainer*)group);
        for (i = 0; i < n; ++i) {
            XDockWidget* d = XVector_At_Base(group, i, XDockWidget*);
            if (d == dock) return group;
        }
    }
    return NULL;
}

/**
 * @brief      把停靠面板从所在标签组移除。
 * @details    组内成员不足两个时解散该组并释放组数组（对齐 Qt“独占
 *             标签条不算成组”的判定）。
 * @param      self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param      dock 停靠面板借用指针；可为 NULL。
 * @return     无返回值。
 */
static void xmw_dockGroupDetach(XMainWindow* self, const XDockWidget* dock)
{
    int64_t g;
    int64_t gn;
    if (!self || !dock || !self->m_dockTabGroups) return;
    gn = XVector_size_base((const XContainer*)self->m_dockTabGroups);
    for (g = 0; g < gn; ++g) {
        XVector* group =
            XVector_At_Base(self->m_dockTabGroups, g, XVector*);
        int64_t idx;
        if (!group) continue;
        idx = XVector_indexOf(group, &dock, 0);
        if (idx < 0) continue;
        XVector_remove_base(group, idx, 1);
        if (XVector_size_base((const XContainer*)group) < 2) {
            /* 组解散：页签条只隐藏不销毁（它是主窗口子控件，随主窗析
             * 构级联释放）。此前在拖出/落位回调链内 delete_base 页签
             * 条会触发析构级联 → 事件分发 → 访问已释放对象 → 崩溃。
             * 回收入池待复用——否则反复拖出/停靠每次都遗弃一个隐藏
             * 页签条子控件，主窗口子控件列表线性累积（卡顿根因）。 */
            XTabBar** bar = self->m_dockTabBars
                ? (XTabBar**)XVector_at_base(self->m_dockTabBars, g) : NULL;
            if (bar && *bar) {
                XTabBar* pooled = *bar;
                XWidget_hide((XWidget*)pooled);
                if (self->m_dockTabBarPool)
                    XVector_push_back_1_base(self->m_dockTabBarPool,
                                             &pooled);
                *bar = NULL;
            }
            XClassDelete(group);
            XVector_remove_base(self->m_dockTabBars, g, 1);
            XVector_remove_base(self->m_dockTabGroups, g, 1);
        }
        return;
    }
}

/**
 * @brief      把停靠面板加入标签组（必要时以 first 新建组）。
 * @param      self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param      first 基准停靠面板借用指针；未成组时作为新组首成员。
 * @param      second 待加入的停靠面板借用指针。
 * @return     加入后的标签组借用指针（内部数组）；参数无效或分配失败
 *             返回 NULL。
 */
static XVector* xmw_dockGroupAttach(XMainWindow* self, XDockWidget* first,
                                    XDockWidget* second)
{
    XVector* group;
    if (!self || !first || !second || first == second ||
        !self->m_dockTabGroups)
        return NULL;
    /* 先摘 second 再定位/建组：detach 在组内余员 <2 时解散并释放该
       组——second 与 first 同组时旧序（先取 group 后 detach）会拿着
       已释放的组指针继续 indexOf（use-after-free 段错误）。detach 后
       按 first 重新定位，同组情形自然落入新建组分支，终态
       [first, second] 不变。 */
    xmw_dockGroupDetach(self, second);
    group = xmw_dockGroupOf(self, first);
    if (!group) {
        group = XVector_Create(XDockWidget*);
        if (!group) return NULL;
        XVector_push_back_1_base(group, &first);
        XVector_push_back_1_base(self->m_dockTabGroups, &group);
        /* 页签条平行登记（与组同下标；惰性创建于布局期）。 */
        {
            XTabBar* bar = NULL;
            XVector_push_back_1_base(self->m_dockTabBars, &bar);
        }
    }
    if (XVector_indexOf(group, &second, 0) < 0)
        XVector_push_back_1_base(group, &second);
    return group;
}

/**
 * @brief      同步标签组可见性：每组只显示活动面板。
 * @details    活动面板取 m_activeTabifiedDock（在其组内时），否则取组内
 *             第一个成员；其余成员隐藏（对齐 Qt 只有当前标签可见）。
 * @param      self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @return     无返回值。
 */
static void xmw_dockGroupDetach(XMainWindow* self, const XDockWidget* dock);

static void xmw_dockGroupSync(XMainWindow* self)
{
    int64_t g;
    int64_t gn;
    if (!self || !self->m_dockTabGroups) return;
    /* 浮动成员脱离编组（对标 Qt unplug：成员拖出浮动即离开标签组）。
     * 摘除会改变组下标并可能解散组（组向量被删），必须先快照成员、
     * 再统一摘除；组余员不足 2 解散时，剩余停靠成员恢复显示（对标
     * Qt 拖出单个标签后其余标签仍在组内显示）——否则余员停留在
     * "非活动隐藏"态，面板凭空消失（实测：中央 tab 化后再拖出其一，
     * 另一块不显示）。 */
    for (g = 0; g < (int64_t)XVector_size_base(
                        (const XContainer*)self->m_dockTabGroups);) {
        XVector* group =
            XVector_At_Base(self->m_dockTabGroups, g, XVector*);
        int64_t n = group ? XVector_size_base((const XContainer*)group) : 0;
        int64_t floated = 0;
        int64_t i;
        XDockWidget* floaters[16];
        int64_t floatersN = 0;
        XDockWidget* survivors[16];
        int64_t survivorsN = 0;
        if (!group) {
            ++g;
            continue;
        }
        for (i = 0; i < n; ++i) {
            XDockWidget* d = XVector_At_Base(group, i, XDockWidget*);
            if (!d) continue;
            if (d->m_floating) {
                if (floatersN < 16) floaters[floatersN++] = d;
                ++floated;
            } else if (survivorsN < 16) {
                survivors[survivorsN++] = d;
            }
        }
        if (floatersN == 0) {
            ++g;
            continue;
        }
        /* 先摘浮动成员（可能解散本组：组向量与平行页签条登记随之销
           毁），因此本组其余引用此后一律不再使用。 */
        for (i = 0; i < floatersN; ++i)
            xmw_dockGroupDetach(self, floaters[i]);
        if ((n - floated) < 2) {
            /* 组解散：余员恢复显示；活动面板指针若还指着已浮出的成
             * 员（不在任何组里），改指余员——否则下一轮 dockGroupSync
             * 的"仅活动成员可见"会把它重新藏掉（实测：合并后拖出一
             * 个，另一个消失）。 */
            for (i = 0; i < survivorsN; ++i) {
                XWidget_show((XWidget*)survivors[i]);
                self->m_activeTabifiedDock = (XWidget*)survivors[i];
            }
        }
        g = 0; /* 组下标已变：从头重扫。 */
    }
    gn = XVector_size_base((const XContainer*)self->m_dockTabGroups);
    for (g = 0; g < gn; ++g) {
        XVector* group =
            XVector_At_Base(self->m_dockTabGroups, g, XVector*);
        XDockWidget* active = NULL;
        int64_t i;
        int64_t n;
        if (!group) continue;
        n = XVector_size_base((const XContainer*)group);
        if (self->m_activeTabifiedDock) {
            for (i = 0; i < n; ++i) {
                XDockWidget* d = XVector_At_Base(group, i, XDockWidget*);
                if (d == (XDockWidget*)self->m_activeTabifiedDock) {
                    active = d;
                    break;
                }
            }
        }
        if (!active && n > 0)
            active = XVector_At_Base(group, 0, XDockWidget*);
        for (i = 0; i < n; ++i) {
            XDockWidget* d = XVector_At_Base(group, i, XDockWidget*);
            if (!d) continue;
            XWidget_setVisible((XWidget*)d, d == active);
        }
    }
    /* 【状态转储探针 2026-11-07】XGUI_DOCK_DUMP=1 时打印停靠面板/标签组
     * 全量状态（真机「浮窗消失」类问题定位用；静态缓存，零常驻开销）。 */
    {
        static signed char dumpOn = -1;
        if (dumpOn < 0) dumpOn = (getenv("XGUI_DOCK_DUMP") != NULL) ? 1 : 0;
        if (dumpOn) {
            int64_t dn = self->m_docks
                ? XVector_size_base((const XContainer*)self->m_docks) : 0;
            int64_t gi;
            fprintf(stderr, "[DOCKDUMP] docks=%lld groups=%lld active=%p\n",
                    (long long)dn,
                    (long long)XVector_size_base(
                        (const XContainer*)self->m_dockTabGroups),
                    (void*)self->m_activeTabifiedDock);
            for (gi = 0; gi < dn; ++gi) {
                XDockWidget* d =
                    XVector_At_Base(self->m_docks, gi, XDockWidget*);
                XRect g;
                int inGroup = -1;
                int64_t gg;
                int64_t gn2 = XVector_size_base(
                    (const XContainer*)self->m_dockTabGroups);
                if (!d) continue;
                g = XWidget_geometry((XWidget*)d);
                for (gg = 0; gg < gn2; ++gg) {
                    XVector* grp = XVector_At_Base(self->m_dockTabGroups,
                                                   gg, XVector*);
                    if (grp && XVector_indexOf(grp, &d, 0) >= 0) {
                        inGroup = (int)gg;
                        break;
                    }
                }
                fprintf(stderr,
                        "[DOCKDUMP]  dock[%lld] %s area=%d float=%d "
                        "hidden=%d vis=%d geo=(%d,%d %dx%d) group=%d\n",
                        (long long)gi,
                        d->m_title ? XString_toUtf8(d->m_title) : "?",
                        XMainWindow_dockWidgetArea(self, (XWidget*)d),
                        d->m_floating ? 1 : 0,
                        XWidget_isHidden((XWidget*)d) ? 1 : 0,
                        XWidget_isVisible((XWidget*)d) ? 1 : 0,
                        g.x, g.y, g.width, g.height, inGroup);
            }
        }
    }
}

/* ==================== [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] ====
 * 组浮窗容器窗口（对标 QDockWidgetGroupWindow，qmainwindowlayout.cpp:
 * 172-201）：承载同一标签组的多个面板浮在一起——组内成员浮动态归组
 * （isFloating()==false，:176-177）、容器=顶层窗、最后成员移出自毁
 * （destroyIfSingleItemLeft :701-737 + destroyOrHideIfEmpty :439-475）。
 * X 最小等价：容器=无父 XWidget（本框架顶层窗形态），成员面板登记不
 * 动、父链暂挂容器；整组拖出/放回经 floatGroupUnplug/finishGroupDrop
 * （unplugGroup :2784-2802 / 组窗项 plug :1183-1198）。 */

/** @brief 查询面板父链所在的组浮窗容器（本文件内消费）。 */
static XWidget* xmwFloatGroupOf(const XMainWindow* self, const XWidget* dock)
{
    int64_t g;
    int64_t gn;
    if (!self || !dock || !self->m_dockFloatGroups) return NULL;
    gn = XVector_size_base((const XContainer*)self->m_dockFloatGroups);
    for (g = 0; g < gn; ++g) {
        XWidget** winSlot =
            (XWidget**)XVector_at_base(self->m_dockFloatGroups, g);
        if (winSlot && *winSlot &&
            XWidget_parentWidget((XWidget*)dock) == *winSlot)
            return *winSlot;
    }
    return NULL;
}

/** @brief 容器内现存成员收集（父链=容器的登记面板；存量计数全量、
 *         指针快照上限 16 与 xmw_dockGroupSync 的 floaters[16] 同套路
 *         ——快照只服务"恰 1 成员"分支，溢出不影响该判定）。 */
static int64_t xmwFloatGroupMembers(XMainWindow* self, XWidget* container,
                                    XDockWidget* members[16])
{
    int64_t i;
    int64_t n;
    int64_t count = 0;
    int64_t snap = 0;
    if (!self || !container || !self->m_docks) return 0;
    n = XVector_size_base((const XContainer*)self->m_docks);
    for (i = 0; i < n; ++i) {
        XDockWidget* d = XVector_At_Base(self->m_docks, i, XDockWidget*);
        if (!d) continue;
        if (XWidget_parentWidget((XWidget*)d) != container) continue;
        if (snap < 16) members[snap++] = d;
        ++count;
    }
    return count;
}

/** @brief 从登记表摘除容器并销毁（容器此时已无子面板，无析构级联）。 */
static void xmwFloatGroupDestroy(XMainWindow* self, XWidget* container)
{
    int64_t g;
    int64_t gn;
    if (!self || !container || !self->m_dockFloatGroups) return;
    gn = XVector_size_base((const XContainer*)self->m_dockFloatGroups);
    for (g = 0; g < gn; ++g) {
        XWidget** winSlot =
            (XWidget**)XVector_at_base(self->m_dockFloatGroups, g);
        if (winSlot && *winSlot == container) {
            XVector_remove_base(self->m_dockFloatGroups, g, 1);
            break;
        }
    }
    XClassDelete((XClass*)container);
}

/** @brief 容器自毁检查（floatGroupSync 的实现体；见保护头 @details）。 */
static void xmwFloatGroupSyncOne(XMainWindow* self, XWidget* container)
{
    XDockWidget* members[16];
    int64_t count;
    if (!self || !container) return;
    count = xmwFloatGroupMembers(self, container, members);
    if (count == 0) {
        /* Qt destroyOrHideIfEmpty 空容器分支 → deleteLater（:474）；X
         * 即时销毁（容器已无子面板，无级联）。 */
        xmwFloatGroupDestroy(self, container);
        return;
    }
    if (count == 1) {
        /* Qt destroyIfSingleItemLeft（:701-737）：单成员容器必须临时化
         * ——末员自立为单浮窗（setGeometry(组窗几何) :722 + 浮出）后组
         * 窗自毁（:735-736）。 */
        XDockWidget* last = members[0];
        XRect gr = XWidget_geometry(container);
        xmw_dockGroupDetach(self, last); /* 末员离开标签组（Qt :721 unplug
                                          * (Widget) 的组归属收尾） */
        /* [复核修复 嵌套同步] 先摘父链再浮出：setFloating 的实现体内部
         * 会按容器成员快照再做一次组窗余量同步（xdw_setFloatingImpl 的
         * wasFloatGroup 收口）——末员还挂在容器上时那次嵌套同步会以
         * 0 员口径把容器销毁，本层收尾再销毁一次 = double free（实测
         * closeEvent/双击两路径必崩）。摘父后快照为 NULL，嵌套自然消除，
         * 销毁仍只发生在本层一次。 */
        XWidget_setParent((XWidget*)last, NULL, 0);
        XDockWidget_setFloating(last, true);
        /* 公共 setFloating 可能按 m_undockedGeometry 回几何（qdockwidget
         * .cpp:1464-1468）；自立口径=容器几何原位（Qt :722），显式贴回。 */
        if (gr.width > 0 && gr.height > 0)
            XWidget_setGeometryRect((XWidget*)last, &gr);
        xmwFloatGroupDestroy(self, container);
        return;
    }
    /* >=2 成员：destroyOrHideIfEmpty 的 show/hide 两支（:442-449）——
     * 有可见成员显示容器、全隐藏则收起（面板本体登记不动）。 */
    {
        int64_t i;
        bool anyVisible = false;
        for (i = 0; i < count && i < 16; ++i) {
            if (XWidget_isVisible((XWidget*)members[i])) {
                anyVisible = true;
                break;
            }
        }
        if (anyVisible == XWidget_isVisible(container)) return;
        if (anyVisible) XWidget_show(container);
        else XWidget_hide(container);
    }
}

XWidget* XMainWindow_floatGroupWindowOf(XMainWindow* self,
                                        const XWidget* dock)
{
    if (!self || !dock) return NULL;
    return xmwFloatGroupOf(self, dock);
}

XWidget* XMainWindow_floatGroupUnplug(XMainWindow* self, XDockWidget* dock)
{
    XVector* group;
    XWidget* win;
    XRect gr;
    XRect wgr;
    XPoint org;
    XPoint zero;
    int64_t i;
    int64_t n;
    if (!self || !dock || !self->m_dockFloatGroups) return NULL;
    /* 门① GroupedDragging：Qt 只在 GroupedDragging 拖动路径调 unplugGroup
     * （qdockwidget.cpp startDrag 的 group 判据 + qmainwindowlayout.cpp:
     * 2887 dockOptions & GroupedDragging）；关 ⇒ NULL，调用方回落单面板
     * 浮出（既有行为）。 */
    if (!(self->m_dockOptions &
          (int)XMainWindowDockOption_GroupedDragging))
        return NULL;
    /* 门② 非浮动态（Qt :2843 !widget->isWindow()）。 */
    if (dock->m_floating) return NULL;
    /* 已在容器内：整组随行（Qt :2844-2852 "dragging a floating window
     * as it"——面板不动，容器就是拖动窗）。 */
    win = xmwFloatGroupOf(self, (XWidget*)dock);
    if (win) {
        if (!XWidget_isVisible(win)) XWidget_show(win);
        return win;
    }
    /* 门③ 页签组成员 >= 2（Qt :2787 parentItem.subinfo->tabbed——整组
     * 拔出只发生在页签化组）。 */
    group = xmw_dockGroupOf(self, dock);
    if (!group) return NULL;
    n = XVector_size_base((const XContainer*)group);
    if (n < 2) return NULL;
    /* 容器几何 = 被抓成员的全局矩形（Qt :2796 组块矩形平移到全局；
     * X 组块矩形 = 活动成员矩形）。 */
    XPoint_init(&zero, 0, 0);
    org = XWidget_mapToGlobal((XWidget*)dock, &zero);
    gr = XWidget_geometry((XWidget*)dock);
    win = XWidget_create(NULL, 0); /* 无父即顶层窗（容器=浮窗形态） */
    if (!win) return NULL;
    XWidget_setAutoFillBackground(win, true);
    XRect_init(&wgr, org.x, org.y, gr.width > 0 ? gr.width : 200,
               gr.height > 0 ? gr.height : 150);
    XWidget_setGeometryRect(win, &wgr);
    XVector_push_back_1_base(self->m_dockFloatGroups, &win);
    /* 组内全部成员换父进容器（Qt :2793 *info = std::move(*subinfo) 的 C
     * 等价：组员归属随组整体迁移；成员有父 ⇒ isFloating()==false，
     * :176-177），成员铺满容器矩形、活动成员=dock 可见其余隐藏（页签化
     * 组只显当前标签，xmw_dockGroupSync 同口径）。 */
    for (i = 0; i < n; ++i) {
        XDockWidget* m = XVector_At_Base(group, i, XDockWidget*);
        XRect mr;
        if (!m) continue;
        XWidget_setParent((XWidget*)m, win, 0);
        XRect_init(&mr, 0, 0, wgr.width, wgr.height);
        XWidget_setGeometryRect((XWidget*)m, &mr);
        XWidget_setVisible((XWidget*)m, m == dock);
    }
    self->m_activeTabifiedDock = (XWidget*)dock;
    XWidget_show(win);
    XWidget_raise(win);
    xmw_layout(self); /* 区厚度塌缩（与单面板拖出同拍；X 无拖中 gap） */
    xmw_syncRepaintHost(self);
    return win;
}

void XMainWindow_floatGroupSync(XMainWindow* self, XWidget* container)
{
    xmwFloatGroupSyncOne(self, container);
}

void XMainWindow_addDockWidget(XMainWindow* self, int area,
                               XWidget* dock)
{
    XDockWidget* d = (XDockWidget*)dock;
    int areaVal = area;
    int heightVal = 0;
    int64_t existing;
    XWidget* wasFloatGroup;
    if (!self || !dock || !self->m_docks) return;
    /* [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] 面板随组浮在容器里
     * 时逐成员 addDockWidget = 单员落回：下方 setParent 会把它摘出容器，
     * 收尾按容器余量自毁检查（Qt：addDockWidget 的 plug 摘组窗布局项 ⇒
     * ChildRemoved → destroyIfSingleItemLeft，qmainwindowlayout.cpp:
     * 657-664）。 */
    wasFloatGroup = xmwFloatGroupOf(self, dock);
    /* 登记宿主回链（浮动/显隐变化经此通知主窗口重排）。 */
    XDockWidget_setHost(d, (XWidget*)self);
    existing = xmw_dockIndex(self, d);
    /* 【登记先于脱浮 2026-11-04】已登记面板换区落位：**先**把区域登记
     * 改成新区域，再脱浮（setFloating 内部会重排+当帧重绘）。旧序
     * （先脱浮后改登记）会让脱浮那轮重排按**旧区域**摆放面板（浮动态
     * 尺寸落在旧区列里），且其当帧重绘把这份错位画上屏（真机：面板
     * 标题条停在原停靠位不动、内容按浮动态窄宽画在宿主左上）；
     * 随后的正式重排虽改对几何，其脏区却落在已派发 PAINT 的快照之外
     * ⇒ 终态像素永不落屏（用户现场「拖动有残留、没有重绘」）。 */
    if (existing >= 0) {
        int* oldArea = (int*)XVector_at_base(self->m_dockAreas, existing);
        /* 对标 Qt：重复登记视为移动，仅更新区域（避免重复条目破坏
         * saveState/restoreState 的按下标映射）。 */
        if (oldArea && *oldArea != areaVal) {
            /* 换区落位清跨向覆盖（2026-11-02 根修）：m_dockHeights 槽位
             * 的语义随区域种类翻转——列区（Left/Right）=行高、行区
             * （Top/Bottom）=行内宽。旧值跨区保留会被新区域按另一轴向
             * 解释（Top 行的行内宽覆盖被左列当行高用），面板按旧域尺
             * 寸错排（实测：预停靠位置≠实际落位的伴生根因之一）。同区
             * 重复登记不清零，保留 resizeDocks 的用户覆盖。 */
            if (self->m_dockHeights)
                *(int*)XVector_at_base(self->m_dockHeights, existing) = 0;
        }
        if (oldArea) *oldArea = areaVal;
        /* 对标 Qt：addDockWidget 会把浮动面板重新停靠（区域已就位 ⇒
         * 脱浮那轮重排直接按新区域摆放）。 */
        if (d->m_floating) XDockWidget_setFloating(d, false);
        XWidget_setParent(dock, (XWidget*)self, 0);
        XWidget_show(dock);
        xmw_layout(self);
        /* 最终落位的当帧收口（几何脏区落在已派发 PAINT 快照之外 ⇒ 须
         * 当帧整宿主重绘，见 xmw_syncRepaintHost 注）。 */
        xmw_syncRepaintHost(self);
        if (wasFloatGroup) xmwFloatGroupSyncOne(self, wasFloatGroup);
        return;
    }
    /* 对标 Qt：addDockWidget 会把浮动面板重新停靠。 */
    if (d->m_floating) XDockWidget_setFloating(d, false);
    XWidget_setParent(dock, (XWidget*)self, 0);
    XVector_push_back_1_base(self->m_docks, &dock);
    XVector_push_back_1_base(self->m_dockAreas, &areaVal);
    if (self->m_dockHeights)
        XVector_push_back_1_base(self->m_dockHeights, &heightVal);
    XWidget_show(dock);
    xmw_layout(self);
    xmw_syncRepaintHost(self);
    if (wasFloatGroup) xmwFloatGroupSyncOne(self, wasFloatGroup);
}

void XMainWindow_removeDockWidget(XMainWindow* self, XWidget* dock)
{
    int64_t i;
    int64_t n;
    XWidget* wasFloatGroup;
    if (!self || !dock || !self->m_docks) return;
    /* [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] 移除随组浮着的成员
     * = 成员离容器（下方 setParent(NULL)）⇒ 收尾容器自毁检查（Qt：
     * removeDockWidget 摘布局项 ⇒ ChildRemoved → destroyIfSingleItemLeft，
     * qmainwindowlayout.cpp:657-664）。 */
    wasFloatGroup = xmwFloatGroupOf(self, dock);
    n = XVector_size_base((const XContainer*)self->m_docks);
    for (i = 0; i < n; ++i) {
        XDockWidget** item =
            (XDockWidget**)XVector_at_base(self->m_docks, i);
        if (item && (XWidget*)*item == dock) {
            /* 对标 Qt：移除后面板隐藏并脱离主窗口布局。
             * [GAP-10 评审点①修订版] 本接口**不销毁面板**（对象归调用
             * 方：只 hide/清 keptSize/摘登记/组分离/setParent(NULL)) ⇒
             * m_savedEntries 落表项的面板指针在摘登记后仍有效——表项
             * **原样保留**，供 placeholder 恢复（saveState→
             * removeDockWidget→restoreDockWidget）。悬挂风险仅在「未
             * remove 直接 XClassDelete」（XDockWidget 析构无宿主回链）
             * ——按任务定案登记为有界差异：该路径的陈旧表项只能经
             * restoreState 的位置回放触及，restoreDockWidget 按面板指
             * 针查表不受影响。 */
            XWidget_hide(dock);
            if (*item) (*item)->m_keptSize = 0; /* 脱离布局后无保留尺寸可兑现 */
            /* [dock-options 2026-11-28] 摘除面板的在途落位动画条目
             * （面板离场后动画目标不再可达；Timer 推进侧的 xmwDockAnim
             * DockLive 自清为兜底）。 */
            xmwDockAnimAbortDock(self, (const XDockWidget*)dock);
            XDockWidget_setHost((XDockWidget*)dock, NULL);
            XVector_remove_base(self->m_docks, i, 1);
            XVector_remove_base(self->m_dockAreas, i, 1);
            if (self->m_dockHeights)
                XVector_remove_base(self->m_dockHeights, i, 1);
            xmw_dockGroupDetach(self, (XDockWidget*)dock);
            if (self->m_activeTabifiedDock == dock)
                self->m_activeTabifiedDock = NULL;
            xmw_dockGroupSync(self);
            XWidget_setParent(dock, NULL, 0);
            xmw_layout(self);
            if (wasFloatGroup) xmwFloatGroupSyncOne(self, wasFloatGroup);
            return;
        }
    }
}

void XMainWindow_addDockWidget_2(XMainWindow* self, int area, XWidget* dock,
                                 int orientation)
{
    /* 对标 Qt QMainWindow::addDockWidget(area, dockwidget, orientation)：
     * 面板先按区域接入，再与同区中位于它之前的那个面板按指定跨向拆分
     * （qmainwindow.cpp：拆分基准=同区前序面板）。同区无前序面板时
     * 退化为普通 addDockWidget（无基准可拆）。 */
    XDockWidget* prev = NULL;
    int64_t i;
    int64_t n;
    if (!self || !dock || !self->m_docks) return;
    /* 先按区域接入（面板不在布局中时才接入，已在则仅更新区域）。 */
    if (xmw_dockIndex(self, (XDockWidget*)dock) < 0)
        XMainWindow_addDockWidget(self, area, dock);
    /* 找同区前序面板（登记顺序里位于本面板之前的最后一个同区面板）。 */
    n = XVector_size_base((const XContainer*)self->m_docks);
    for (i = 0; i < n; ++i) {
        XDockWidget* d = XVector_At_Base(self->m_docks, i, XDockWidget*);
        int a = XVector_At_Base(self->m_dockAreas, i, int);
        if (d == (XDockWidget*)dock) break;
        if (d && a == area) prev = d;
    }
    if (!prev) return;
    XMainWindow_splitDockWidget(self, prev, (XDockWidget*)dock, orientation);
}

void XMainWindow_splitDockWidget(XMainWindow* self, XDockWidget* after,
                                 XDockWidget* dock, int orientation)
{
    int64_t ai;
    int64_t di;
    int afterArea;
    int heightVal = 0;
    XDockAreaItem* baseLeaf = NULL;
    int baseSize = 0;
    if (!self || !after || !dock || after == dock || !self->m_docks)
        return;
    if (orientation != 1 && orientation != 2)
        return; /* 非法方向明确拒（fail-closed，与内核 xdl_split 同口径） */
    ai = xmw_dockIndex(self, after);
    if (ai < 0) return; /* 对齐 Qt：基准不在布局中即不动作 */
    /* 【tabified 基准 2026-12 对齐 Qt】after 在标签组 ⇒ second **进组当
     * 新页签**，不做整组二分。对标 qmainwindow.cpp:1072-1090 文档 Note
     * 原句（"if \a first is currently in a tabbed docked area, \a second
     * will be added as a new tab, not as a neighbor of \a first"）与
     * qdockarealayout.cpp:3245-3257 QDockAreaLayout::splitDockWidget
     * （info=path 容器即页签组本身，split 发生在组内）+ :1720-1735
     * QDockAreaLayoutInfo::split（组内同层插入）。X 组叶是宿主级组表
     * （树上单叶 + m_dockTabGroups 成员表，无组内分栏表达力）⇒ 异向
     * 的「组内嵌套对」（qdockarealayout.cpp:1729-1735）以「进组新页签」
     * 近似（文档口径），台账挂账；复用 tabify 成员路径（attach + 激活
     * 信号 + sync 收口），未登记 second 由 tabify 自行接入。 */
    if (self->m_dockTree) {
        XDockAreaItem* leaf = xdl_findDockPath(self->m_dockTree, after,
                                               NULL, NULL);
        if (leaf && leaf->m_tabbed) {
            XMainWindow_tabifyDockWidget(self, after, dock);
            return;
        }
    }
    /* 【GAP-09 真二分】原块 fit 尺寸 S 预捕获：after 所在块当前树矩形
     * 沿切分轴的尺寸（组叶基准已在上方拦截，此处 base 恒为普通叶）。
     * 必须在任何扰动布局之前取——未登记面板先 addDockWidget 会触发
     * 中间重排，把树矩形重写成插入后的均分值，事后读不再等于原块尺寸
     * （实测：Bottom 组块被重写为 300，二分变 150/150 且行尾空 300）。 */
    if (self->m_dockTree) {
        baseLeaf = xdl_findDockPath(self->m_dockTree, after, NULL, NULL);
        if (baseLeaf) {
            int orient = (orientation == 1) ? XDL_HORIZONTAL : XDL_VERTICAL;
            if (orient == XDL_HORIZONTAL)
                baseSize = baseLeaf->m_rect.width;
            else
                baseSize = baseLeaf->m_rect.height;
        }
    }
    di = xmw_dockIndex(self, dock);
    if (di < 0) {
        /* 未登记：先按 after 的区域接入主窗口（对齐 Qt 会加入该面板）。 */
        afterArea = XVector_At_Base(self->m_dockAreas, ai, int);
        XMainWindow_addDockWidget(self, afterArea, (XWidget*)dock);
        di = xmw_dockIndex(self, dock);
        if (di < 0) return;
    }
    /* 【GAP-09 真二分】不再退化 tabify（after 在标签组 ⇒ 整组作块，
     * xdl_findDockPath 已定位组叶）；不再跨区跳列（切分固定发生在
     * after 所在区内部，旧「Horizontal 落到相邻左/右列」口径废除）。 */
    afterArea = XVector_At_Base(self->m_dockAreas, ai, int);
    xmw_dockGroupDetach(self, dock);
    if (self->m_dockHeights)
        heightVal = XVector_At_Base(self->m_dockHeights, di, int);
    *(int*)XVector_at_base(self->m_dockAreas, di) = afterArea;
    if (di != ai + 1) {
        /* 把 dock 的登记项移到 after 之后（顺序数组与行高数组同步）。 */
        int64_t insertAt = di < ai ? ai : ai + 1;
        XDockWidget* moved = dock;
        XVector_remove_base(self->m_docks, di, 1);
        XVector_remove_base(self->m_dockAreas, di, 1);
        if (self->m_dockHeights)
            XVector_remove_base(self->m_dockHeights, di, 1);
        XVector_insert_1_base(self->m_docks, insertAt, &moved, 1);
        XVector_insert_1_base(self->m_dockAreas, insertAt, &afterArea, 1);
        if (self->m_dockHeights)
            XVector_insert_1_base(self->m_dockHeights, insertAt, &heightVal,
                                  1);
    }
    /* 树编辑 + 真二分槽位（kernel：同向插兄弟叶/异向包 CELL + 扣 sep
     * 写两块槽位；与登记调整同点、xmw_layout 之前——设计时序钉死）。 */
    if (self->m_dockTree)
        (void)xdl_split(self->m_dockTree, after, dock, orientation,
                        baseSize);
    xmw_dockGroupSync(self);
    XWidget_show((XWidget*)dock);
    xmw_layout(self);
}

/** @brief 页签化/重排后的宿主当帧收口（合成器语义，对齐
 *  XDockWidget.c xdw_syncRepaintHostArea）。
 *  @details finishDrop 中央分支的时序陷阱：setFloating(false) 内部已做
 *           过一轮「重排+同步重绘」（当时树仍是预页签布局），随后
 *           tabifyDockWidget 的 dockGroupSync 藏 inactive 成员 +
 *           xmw_layout 重排（藏停靠区被中央吸收、页签条出现、面板移到
 *           页签之下）产生的几何脏区落在已派发 PAINT 的快照之外
 *           （XDockWidget.c setFloatingImpl 注释记载的同款快照陷阱）
 *           ⇒ 无任何落屏消费，屏上停留预页签像素（真机：另一侧面板
 *           标题条被穿透、宿主下方条带刷白、旧标题条残影）。本收口在
 *           重排后当帧整宿主重绘，旋转态与不可见时短路。 */
static void xmw_syncRepaintHost(XMainWindow* self)
{
    if (!self) return;
    if (!XWidget_isVisible((XWidget*)self)) return;
    if (XWidget_contentRotationDegrees((XWidget*)self) != 0) return;
    XWidget_repaint((XWidget*)self);
}

void XMainWindow_tabifyDockWidget(XMainWindow* self, XDockWidget* first,
                                  XDockWidget* second)
{
    int64_t ai;
    int firstArea;
    if (!self || !first || !second || first == second || !self->m_docks)
        return;
    ai = xmw_dockIndex(self, first);
    if (ai < 0) return; /* 对齐 Qt：基准不在布局中即不动作 */
    /* 【浮动态基准先停靠 2026-11-07】编组基准必须是停靠态：浮动态面板是
     * 独立顶层窗，编组后 dockGroupSync 的"仅活动成员可见"会对非活动的
     * 浮动成员 setVisible(false) —— 独立窗被隐藏且无法从页签切回
     * （真机：拖右面板导致左浮窗凭空消失）。对标 Qt tabifyDockWidget
     * 只接受已 plug 回布局的面板。此处把基准停靠回其登记区域，
     * 走 addDockWidget 的完整重排链。 */
    if (first->m_floating) {
        firstArea = XVector_At_Base(self->m_dockAreas, ai, int);
        if (firstArea == (int)XDockWidgetArea_NoDockWidgetArea ||
            firstArea == (int)XDockWidgetArea_All)
            firstArea = (int)XDockWidgetArea_Left;
        XMainWindow_addDockWidget(self, firstArea, (XWidget*)first);
        ai = xmw_dockIndex(self, first);
        if (ai < 0) return;
    }
    if (xmw_dockIndex(self, second) < 0) {
        /* 未登记：先按 first 的区域接入主窗口。 */
        firstArea = XVector_At_Base(self->m_dockAreas, ai, int);
        XMainWindow_addDockWidget(self, firstArea, (XWidget*)second);
        if (xmw_dockIndex(self, second) < 0) return;
    }
    if (!xmw_dockGroupAttach(self, first, second)) return;
    /* 激活 second：记入 m_activeTabifiedDock 并真发射信号。 */
    XMainWindow_tabifiedDockWidgetActivated_signal(self, (XWidget*)second);
    xmw_dockGroupSync(self);
    xmw_layout(self);
    /* 页签化改布局后的当帧收口（快照陷阱见 xmw_syncRepaintHost 注）。 */
    xmw_syncRepaintHost(self);
}

const XVector* XMainWindow_tabifiedDockWidgets(const XMainWindow* self,
                                               const XDockWidget* dock)
{
    XVector* group;
    int64_t i;
    int64_t n;
    if (!self || !dock || !self->m_tabifiedOthers) return NULL;
    group = xmw_dockGroupOf(self, dock);
    if (!group) return NULL; /* 未成组/组已解散：沿用既有 NULL 契约。 */
    /* [第六波 MAINWIN 2026-12-11] Qt 原文 qmainwindowlayout.cpp:2077-2087：
     *   `QList<QDockWidget*> buddies = bar->dockWidgets();
     *    // Return only other dock widgets associated with dockWidget in a
     *    // tab bar. If dockWidget is alone in a tab bar, return an empty
     *    // list.
     *    buddies.removeOne(dockWidget);
     *    return buddies;`
     * 结果集必须剔除 dock 自身；独占（或组内仅 dock）返回**空表**而非
     * NULL。X 无 QList，用结构尾部新增的借用缓冲承载：先清后填，返回的
     * 表只含其它成员；调用方拿到的指针在下次调用/布局变更后失效。 */
    XVector_clear_base(self->m_tabifiedOthers);
    n = XVector_size_base((const XContainer*)group);
    for (i = 0; i < n; ++i) {
        XDockWidget* d = XVector_At_Base(group, i, XDockWidget*);
        if (d && d != dock)
            XVector_push_back_1_base(self->m_tabifiedOthers, &d);
    }
    return self->m_tabifiedOthers;
}

/** @brief 查面板的 saveState 侧落表项（GAP-10；借用指针，随表失效）。 */
static XmwSavedDockEntry* xmwSavedEntryOf(XMainWindow* self,
                                          const XDockWidget* dock)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_savedEntries || !dock) return NULL;
    n = XVector_size_base((const XContainer*)self->m_savedEntries);
    for (i = 0; i < n; ++i) {
        XmwSavedDockEntry* e =
            (XmwSavedDockEntry*)XVector_at_base(self->m_savedEntries, i);
        if (e && e->m_dock == dock) return e;
    }
    return NULL;
}

/** @brief 把侧表项的跨向覆盖槽位写回面板（快照槽位为真值源；清保留尺
 *         寸防 keptSize 盖过）。 */
static void xmwRestoreCross(XMainWindow* self, XDockWidget* dock,
                            const XmwSavedDockEntry* entry)
{
    int64_t di;
    if (!self || !dock || !entry || entry->m_cross <= 0) return;
    di = xmw_dockIndex(self, dock);
    if (di < 0 || !self->m_dockHeights ||
        di >= (int64_t)XVector_size_base(
                  (const XContainer*)self->m_dockHeights))
        return;
    *(int*)XVector_at_base(self->m_dockHeights, di) = entry->m_cross;
    dock->m_keptSize = 0;
}

bool XMainWindow_restoreDockWidget(XMainWindow* self, XDockWidget* dock)
{
    XmwSavedDockEntry* entry;
    if (!self || !dock) return false;
    /* [GAP-10] saveState 侧落表项（评审点①修订版：saveState 落表 +
     * removeDockWidget 保留表项 ⇒ placeholder 恢复可达）。 */
    entry = xmwSavedEntryOf(self, dock);
    if (xmw_dockIndex(self, dock) >= 0) {
        /* 已登记：脱浮（现样）→ 组内激活（现样）→ 查表恢复槽位尺寸 →
         * 最后一次性 setVisible(表项.visible)（含 hidden——Qt 恢复保存
         * 显隐口径；浮动/几何/组激活先行、显隐同帧一次落防闪）。 */
        if (XDockWidget_isFloating(dock))
            XDockWidget_setFloating(dock, false);
        if (xmw_dockGroupOf(self, dock)) {
            if (!(entry && !entry->m_visible)) {
                /* 标签组成员：恢复为该组活动面板（对齐 Qt 恢复为当前标
                 * 签）。【评审点③定案】表项 hidden+在组 ⇒ 跳过激活分支
                 * （激活会 show 本面板并藏同组其余 ⇒ 组内零可见成员与页
                 * 签条活动回退拉锯），只走末尾一次性显隐。 */
                XMainWindow_tabifiedDockWidgetActivated_signal(self,
                                                               (XWidget*)dock);
                xmw_dockGroupSync(self);
            }
        } else if (!entry || entry->m_visible) {
            XWidget_show((XWidget*)dock); /* 无表项维持现显示行为（现样） */
        }
        xmwRestoreCross(self, dock, entry);
        xmw_layout(self);
        if (entry) XWidget_setVisible((XWidget*)dock, entry->m_visible);
        return true;
    }
    /* 未登记：表有项 ⇒ 按表项 addDockWidget + 恢复尺寸/浮动
     * (topLevelRect)/显隐，返回 true；无表项 ⇒ false（现样 :2160）。 */
    if (entry) {
        int area = entry->m_area;
        if (area != (int)XDockWidgetArea_Left &&
            area != (int)XDockWidgetArea_Right &&
            area != (int)XDockWidgetArea_Top &&
            area != (int)XDockWidgetArea_Bottom)
            return false; /* 表项区域非法：fail-closed。 */
        XMainWindow_addDockWidget(self, area, (XWidget*)dock);
        if (xmw_dockIndex(self, dock) < 0) return false;
        xmwRestoreCross(self, dock, entry);
        if (entry->m_floating) {
            XDockWidget_setFloating(dock, true); /* 先按面板自带
                                                    undocked 系落窗 */
            if (entry->m_topLevelValid)
                XWidget_setGeometry((XWidget*)dock,
                                    entry->m_topLevelRect.x,
                                    entry->m_topLevelRect.y,
                                    entry->m_topLevelRect.width,
                                    entry->m_topLevelRect.height);
        }
        xmw_layout(self);
        XWidget_setVisible((XWidget*)dock, entry->m_visible);
        return true;
    }
    return false;
}

void XMainWindow_resizeDocks(XMainWindow* self, XDockWidget** docks,
                             const int* sizes, int count, int orientation)
{
    int i;
    if (!self || !docks || !sizes || count <= 0 || !self->m_docks) return;
    for (i = 0; i < count; ++i) {
        XDockWidget* d = docks[i];
        int size = sizes[i];
        int64_t idx;
        int area;
        if (!d || size <= 0) continue;    /* 对齐 Qt：非正尺寸跳过 */
        idx = xmw_dockIndex(self, d);
        if (idx < 0) continue;            /* 未登记面板跳过 */
        if (XDockWidget_isFloating(d)) continue; /* 浮动面板不参与布局 */
        /* [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] 随组浮在容器的
         * 成员不参与主窗布局（几何归组窗，qmainwindowlayout.cpp:184-186
         * QDockWidgetGroupLayout 承载），跳过（resizeDocks 的浮动跳过
         * 同语义）。 */
        if (XWidget_parentWidget((XWidget*)d) != (XWidget*)self) continue;
        area = XVector_At_Base(self->m_dockAreas, idx, int);
        if (orientation == 1 /* Qt::Horizontal：调宽度 */) {
            if (area == (int)XDockWidgetArea_Left)
                self->m_leftDockWidth = size;
            else if (area == (int)XDockWidgetArea_Right)
                self->m_rightDockWidth = size;
            else if (area == (int)XDockWidgetArea_Top ||
                     area == (int)XDockWidgetArea_Bottom) {
                /* Top/Bottom 行面板的行内宽度覆盖（共用跨向覆盖槽位）。 */
                if (self->m_dockHeights)
                    *(int*)XVector_at_base(self->m_dockHeights, idx) = size;
            }
        } else if (orientation == 2 /* Qt::Vertical：调高度 */) {
            if (area == (int)XDockWidgetArea_Top)
                self->m_topDockHeight = size;
            else if (area == (int)XDockWidgetArea_Bottom)
                self->m_bottomDockHeight = size;
            else if (self->m_dockHeights) {
                /* 左/右列面板的行高覆盖。 */
                *(int*)XVector_at_base(self->m_dockHeights, idx) = size;
            }
        }
    }
    xmw_layout(self);
}

bool XMainWindow_isSeparator(const XMainWindow* self, const XPoint* pos)
{
    int h;
    int top;
    int bottom;
    XDockAreaLayout* tree;
    if (!self || !pos) return false;
    h = XWidget_height((const XWidget*)self);
    top = xmw_topUsed(self);
    bottom = xmw_bottomUsed(self);
    if (pos->y < top || pos->y >= h - bottom) return false;
    /* [GAP-08 2026-11-24] 布局内核：嵌套 CELL 兄弟间分隔矩形精确命中
     * （组叶两侧跳过——页签化区返回空；区根 sep=0 不产生分隔矩形）。 */
    tree = self->m_dockTree;
    if (tree) {
        /* [按值返回 2026-11-25] 原出参 NULL 仅作命中测试 ⇒ 丢弃返回值即可，
         * 这里判零矩形（命中矩形必有一轴 > 0）。 */
        XRect sep = xdl_separatorRectAt(tree, pos->x, pos->y);
        if (!XRect_isNull(&sep)) return true;
    }
    /* 区根边界带（±2px 带 + 页签化门 + [setCorner 2026-11-26] 角归属
     * 裁剪）：与拖动合成路径（VX_mainWindow_mousePressEvent 的
     * xmw_bandHitAt）共用同一实现，杜绝两条判据漂移。 */
    return xmw_bandHitAt(self, pos->x, pos->y) != 0;
}

void XMainWindow_setDockOptions(XMainWindow* self, int options)
{
    bool verticalChanged;
    if (!self) return;
    /* 对标 QMainWindowLayout::setDockOptions（qmainwindowlayout.cpp:
     * 2727-2739）：同值早退（`if (opts == dockOptions) return;`）；
     * VerticalTabs 位变化经 setVerticalTabsEnabled
     * （qmainwindowlayout.cpp:1768-1775）立即重解析全部页签条形状并
     * 重排；其余位仅存储+失效（invalidate ⇒ 下轮布局按新选项消费）。
     * [dock-options 2026-11-28] 行为项消费面：AnimatedDocks=落位提交
     * 路径的 per-widget 插值动画（xmwDockAnimateRequest/apply-slot 门，
     * Qt QDockAreaLayoutInfo::apply(animate) + QWidgetAnimator 同款）；
     * AllowNestedDocks/ForceTabbedDocks=拖放落点计划的嵌套插入点/强制
     * 页签化（xmw_dropPlanAt → xdl_gapIndex/dockPosHelper 移植）；
     * GroupedDragging=整组浮窗拖拽（[SP-08b 最小闭环] 协作者
     * XMainWindow_floatGroupUnplug/finishGroupDrop + XDockWidget 拖动链
     * 的 m_groupWindow 随行；容器为 XWidget 顶层窗，等价
     * QDockWidgetGroupWindow 的多成员归属/末员自毁生命周期。Qt 原文
     * qdockwidget.cpp:1000 的 DragScope::Group 判据与
     * qmainwindowlayout.cpp:2784-2802 unplugGroup、:2839-2905 整组
     * unplug、:647-655 组窗项 plug 均已按最小口径消费）。残余有界
     * 差异（容器内页签条/组内布局、拖中 gap、组窗持久化）见保护头
     * 组窗接口注与对齐锁 groupedDragging*。 */
    if ((int)self->m_dockOptions == options) return;
    verticalChanged =
        ((int)self->m_dockOptions &
         (int)XMainWindowDockOption_VerticalTabs) !=
        (options & (int)XMainWindowDockOption_VerticalTabs);
    self->m_dockOptions = (uint8_t)options;
#if XTABBAR_ON
    if (verticalChanged) {
        int64_t g;
        int64_t gn =
            self->m_dockTabBars
                ? XVector_size_base((const XContainer*)self->m_dockTabBars)
                : 0;
        for (g = 0; g < gn; ++g) {
            XTabBar* bar = XVector_At_Base(self->m_dockTabBars, g, XTabBar*);
            int pos;
            int shape;
            if (!bar) continue;
            pos = xmw_tabGroupPosition(self, g);
            shape = XTabBar_shapeFromTabShapePosition(
                (int)self->m_tabShape, pos);
            if (XTabBar_shape(bar) != shape)
                XTabBar_setShape(bar, shape);
        }
        xmw_layout(self);
    }
#else
    (void)verticalChanged;
#endif
}

int XMainWindow_dockOptions(const XMainWindow* self)
{
    return self ? self->m_dockOptions : 0;
}

void XMainWindow_updateDockLayout(XMainWindow* self)
{
    /* 保护接口（见 XMainWindow_Protected.h）：停靠面板浮动/显隐变化时
     * 经宿主回链回触重排（对标 QDockWidget 触发
     * QMainWindowLayout::update 的私有路径）。重排幂等，重复调用安全。 */
    if (!self) return;
    /* 先同步标签组（浮动成员脱离编组、组余员恢复显示），再重排——
     * 否则拖出成员仍挂在旧组里被"仅活动面板可见"隐藏（实测：中央
     * tab 化后拖出其一，另一块面板凭空消失）。 */
    xmw_dockGroupSync(self);
    xmw_layout(self);
}

/* ==================== 拖放落点（对标 QMainWindowLayout hover/plug） ==================== */

/**
 * @brief      计算停靠区可用矩形（客户区扣除菜单栏/顶部工具栏与状态栏）。
 * @details    与 xmw_layout 的预留口径一致：顶部 = 可见菜单栏
 *             （xmw_menuHeight）+ 顶部工具栏**行高之和**
 *             （xmw_topRowsHeight，[工具栏断行 2026-12-03] 行内并排
 *             后不再是「每条 30」）；底部 = 可见状态栏高度。拖放落点
 *             判定与落点指示器矩形都以该矩形为界——菜单栏/工具栏/状态
 *             栏不属于停靠区（对标 Qt：QMainWindow 的 dock 区布局位于
 *             菜单栏/工具栏之下、状态栏之上，拖到菜单栏上无落点，
 *             qmainwindowlayout.cpp 布局树）。
 * @param      self 目标主窗口；可为 NULL。
 * @param      out 区域矩形输出（主窗口客户区坐标）；可为 NULL。
 * @return     无返回值。
 */
static void xmw_dockAreaRect(const XMainWindow* self, XRect* out)
{
    int w;
    int h;
    int top;
    int bottom;
    int left;
    int right;
    XMargins fm;
    if (!out) return;
    w = self ? XWidget_width((const XWidget*)self) : 0;
    h = self ? XWidget_height((const XWidget*)self) : 0;
    XRect_init(out, 0, 0, w, h);
    if (!self || w <= 0 || h <= 0) return;
    /* [预落位置渲染范围 2026-10-31] 停靠区矩形须与 xmw_layout 同源：
     * CSD 装饰条（保留边距 fm.top/fm.left/fm.right/fm.bottom）是内容区
     * 的硬边界——xmw_layout 以 fm.top 起算菜单栏/停靠区，本函数此前按
     * 原始客户区(0,0,w,h)起算，**漏掉装饰条让位**，落点指示器（预落位置
     * 渲染框）整体上移一条装饰条高度、正好框住菜单栏行（桌面目验：预落
     * 位框含菜单栏，而实际停靠区在菜单栏之下），落点判定带也随之错位。
     */
    fm = XWindowDecoration_marginsFor((const XWidget*)self);
    left = fm.left;
    right = fm.right;
    top = fm.top;
    bottom = fm.bottom;
    if (self->m_menuBar && XWidget_isVisible(self->m_menuBar))
        top += xmw_menuHeight();
    top += xmw_topRowsHeight(self);
    if (self->m_statusBar && XWidget_isVisible(self->m_statusBar))
        bottom += XWidget_height(self->m_statusBar);
    if (top + bottom > h) return; /* 预留超出客户区：保持全空（0 高） */
    XRect_init(out, left, top,
               w - left - right > 0 ? w - left - right : 0,
               h - top - bottom);
}

/**
 * @brief      计算面板落入 area 后将占据的矩形（布局模拟，唯一尺子）。
 * @details    「预停靠位置=实际落位」的唯一真值来源：把拖动中的面板按
 *             假想区域参与一次只读布局（XmwDockProbe），行高/列宽/行内
 *             均分/覆盖压缩全部走布局内核 xdl_fit 本体（GAP-08 起 fit
 *             单实现）——预览与落位共用同一份分配算术，杜绝两把尺漂移。
 *             行高与行内跨向均按「落位后」口径：目标行/列落位后必然被
 *             占用（xmw_dockAreaUsed 对浮动态不计，落位后 non-floating），
 *             故直接取 m_topDockHeight/m_bottomDockHeight/
 *             m_leftDockWidth/m_rightDockWidth，可用范围钳制与
 *             xmw_layout 同口径。区根矩形只填目标区（其余区根为零矩形，
 *             fit 跳过——与旧「只模拟目标区」逐位同口径）。
 * @param      self 目标主窗口；可为 NULL。
 * @param      dock 拖动中的停靠面板；可为 NULL。
 * @param      area 假想落位区域码（Left/Right/Top/Bottom）。
 * @param      ar 停靠区矩形（xmw_dockAreaRect 口径，客户区坐标）。
 * @param      out 落位矩形输出（客户区坐标）。
 * @return     模拟成功返回 true；退化态（探针未命中/尺寸非法）返回
 *             false，调用方回退旧 1/3 带矩形。
 */
static bool xmw_dropSlotRect(XMainWindow* self, const XDockWidget* dock,
                             int area, const XRect* ar, XRect* out)
{
    XmwDockProbe probe;
    XRect roots[4];
    int topRowH = 0;
    int bottomRowH = 0;
    int spanH;
    int areaIdx = self ? (area == (int)XDockWidgetArea_Left      ? 0
                          : area == (int)XDockWidgetArea_Right   ? 1
                          : area == (int)XDockWidgetArea_Top     ? 2
                          : area == (int)XDockWidgetArea_Bottom  ? 3
                                                                 : -1)
                       : -1;
    if (!self || !dock || !ar || !out) return false;
    if (ar->width <= 0 || ar->height <= 0) return false;
    if (areaIdx < 0 || !self->m_dockTree) return false;
    probe.m_dock = dock;
    probe.m_area = area;
    probe.m_found = false;
    XRect_init(&probe.m_rect, 0, 0, 0, 0);
    probe.m_planCell = NULL; /* 区根登记序探针（非计划探针）。 */
    probe.m_planIndex = 0;
    probe.m_planSize = 0;
    /* 行高按落位后口径（与 xmw_layout 的 topRowH/bottomRowH 同源：
     * 目标区被本面板占用 ⇒ 该行必然参与）。 */
    if (xmw_dockAreaUsed(self, (int)XDockWidgetArea_Top) ||
        area == (int)XDockWidgetArea_Top)
        topRowH = self->m_topDockHeight;
    if (xmw_dockAreaUsed(self, (int)XDockWidgetArea_Bottom) ||
        area == (int)XDockWidgetArea_Bottom)
        bottomRowH = self->m_bottomDockHeight;
    /* 可用高度钳制与 xmw_layout 同口径（行高不超出停靠区高度）。 */
    spanH = ar->height;
    if (topRowH > spanH) topRowH = spanH;
    if (bottomRowH > spanH - topRowH) bottomRowH = spanH - topRowH;
    XMemset(roots, 0, sizeof(roots)); /* 非目标区根零矩形 ⇒ fit 跳过。 */
    /* [setCorner 2026-11-26] 区根按角归属裁剪（与 xmw_layout 同一口径，
     * 见其注释）：预览与落位必须同尺，否则 setCorner 后拖动预览框与真实
     * 落位错位。目标区自身必然占用（落位后 non-floating），其余侧按现
     * 登记占用判（浮动态不计，同 xmw_layout 的厚度口径）。 */
    if (area == (int)XDockWidgetArea_Left ||
        area == (int)XDockWidgetArea_Right) {
        int colW = (area == (int)XDockWidgetArea_Left)
                       ? self->m_leftDockWidth : self->m_rightDockWidth;
        int cornerTop = (area == (int)XDockWidgetArea_Left) ? 0 : 1;
        int cornerBottom = (area == (int)XDockWidgetArea_Left) ? 2 : 3;
        /* 列起点与 xmw_layout 同式（右列贴右缘，越界钳 0）。 */
        int x = (area == (int)XDockWidgetArea_Right)
                    ? ar->x + ar->width - colW : ar->x;
        int colTop = ar->y + topRowH;
        int colBottom = ar->y + spanH - bottomRowH;
        if (area == (int)XDockWidgetArea_Right && x < 0) x = 0;
        if (colW <= 0) return false;
        /* 角归本列 ⇒ 该端吃到停靠区边缘（xmw_layout：列为行让位）。 */
        if (xmw_cornerArea(self, cornerTop) == area) colTop = ar->y;
        if (xmw_cornerArea(self, cornerBottom) == area)
            colBottom = ar->y + spanH;
        if (colBottom < colTop) colBottom = colTop;
        XRect_init(&roots[areaIdx], x, colTop, colW, colBottom - colTop);
    } else {
        int rowH = (area == (int)XDockWidgetArea_Top) ? topRowH : bottomRowH;
        int y = (area == (int)XDockWidgetArea_Bottom)
                    ? ar->y + spanH - rowH : ar->y;
        int leftW = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Left)
                        ? self->m_leftDockWidth : 0;
        int rightW = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Right)
                         ? self->m_rightDockWidth : 0;
        int rowLeft = 0;
        int rowRight = ar->width;
        if (rowH <= 0) return false;
        /* 角归列 ⇒ 行让出该侧列宽（xmw_layout：行为列让位）。 */
        if (xmw_cornerArea(self,
                           area == (int)XDockWidgetArea_Top ? 0 : 2) ==
            (int)XDockWidgetArea_Left)
            rowLeft = leftW;
        if (xmw_cornerArea(self,
                           area == (int)XDockWidgetArea_Top ? 1 : 3) ==
            (int)XDockWidgetArea_Right)
            rowRight = ar->width - rightW;
        if (rowRight < rowLeft) rowRight = rowLeft;
        XRect_init(&roots[areaIdx], ar->x + rowLeft, y, rowRight - rowLeft,
                   rowH);
    }
    xdl_fit(self->m_dockTree, roots, &probe);
    if (!probe.m_found) return false;
    *out = probe.m_rect;
    return true;
}

/* ==================== 拖放落点（Qt gapIndex 口径 [dock-options 2026-11-28]） ===
 * 对标链：QDockAreaLayout::gapIndex（qdockarealayout.cpp:2473-2521 的
 * 区选择 + tabMode/nesting 推导）→ QDockAreaLayoutInfo::gapIndex
 * （:753-846 的逐层递归）→ dockPosHelper（:651-751 的分区注释图）→
 * insertGap（:1153-1290 的 gap_size 口径）。旧「整停靠区三分分区」口径
 * 废除：落点语义改为 **per-item**——点在占领区根内按 Qt 嵌套/页签化
 * 选项解析插入计划（同向兄弟/跨向包格/页签化），点在空区条带内按
 * EmptyDropAreaSize 条带落区，点在中央区（中央控件上）无落点（Qt 同：
 * gapIndex 返回空路径 ⇒ hover 清路径保持浮动）。 */

/** @brief 空停靠区的条带尺寸上限（Qt EmptyDropAreaSize，
 *         qdockarealayout_p.h:199；实际条带 = min(该值, 停靠区跨向/2)，
 *         qdockarealayout.cpp:2528 `boundedTo`）。 */
#define XMW_EMPTY_DROP_AREA 80

/** @brief 拖放插入计划（hoverDrop 与 finishDrop 同一计算，杜绝两把尺）。
 * @details Qt 的 hover→gapIndex 与 plug→plug(currentGapPos) 共享同一条
 *          路径；X 以本结构在 xmw_dropPlanAt 一次算全（区域码 + 内核
 *          插入计划 + 页签化基准 + gap 尺寸），finishDrop 直接消费。 */
typedef struct XmwDropPlan
{
    XdlGapPlan gap;  /**< 内核嵌套插入计划（kind=None=非计划落点）。 */
    int area;        /**< 契约区域码：Left/Right/Top/Bottom；All=页签化
                      *   落点（gap.kind==Tab，或 ForceTabbedDocks 强制）。 */
    int gapValue;    /**< gap 尺寸（Qt insertGap 的 gap_size=docked
                      *   geometry 沿轴尺寸；0=自动均分）。提交侧写
                      *   keptSize、预览探针取同值——预览=落位同源。 */
    bool fromStrip;  /**< 空区条带落点（flat addDockWidget 路径）。 */
} XmwDropPlan;

/* [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] 计划落位提交（定义在
 * finishDrop 一节；xmwFinishGroupDrop 的计划分支在提交节之前，前向
 * 声明补链）。 */
static int xmw_commitPlanDrop(XMainWindow* self, XDockWidget* d,
                              const XmwDropPlan* plan);

/** @brief 由 dockOptions 推导落点页签化/嵌套口径（Qt
 *         QDockAreaLayout::gapIndex :2475-2487 逐条等价）。
 * @details AllowTabbedDocks ∨ VerticalTabs ⇒ AllowTabs；
 *          ForceTabbedDocks ⇒ ForceTabs；ForceTabs ⇒ 嵌套强制关
 *          （:2485-2486）。 */
static void xmw_dropTabMode(const XMainWindow* self, bool* nesting,
                            int* tabMode)
{
    int opts = self ? (int)self->m_dockOptions : 0;
    *tabMode = XdlTabMode_NoTabs;
    if (opts & ((int)XMainWindowDockOption_AllowTabbedDocks |
                (int)XMainWindowDockOption_VerticalTabs))
        *tabMode = XdlTabMode_AllowTabs;
    if (opts & (int)XMainWindowDockOption_ForceTabbedDocks)
        *tabMode = XDL_TABMODE_FORCE_TABS;
    *nesting = (opts & (int)XMainWindowDockOption_AllowNestedDocks) != 0 &&
               *tabMode != XDL_TABMODE_FORCE_TABS;
}

/** @brief 计算四区根矩形（拖放落点判定用；公式与 xmw_layout 的区根块
 *         逐式同源——角归属裁剪/行高列宽钳制同参，仅把窗口边界换成本
 *         函数的停靠区矩形 ar 边界）。
 * @details 占领区（xmw_dockAreaUsed）才有厚度；空区根零矩形（fit/计划
 *          的 contains 判定天然跳过）。 */
static void xmw_dropRootRects(const XMainWindow* self, const XRect* ar,
                              XRect roots[4])
{
    int topRowH;
    int bottomRowH;
    int leftW;
    int rightW;
    int spanH;
    bool tlLeft;
    bool trRight;
    bool blLeft;
    bool brRight;
    int topX;
    int topW;
    int botX;
    int botW;
    int colTopL;
    int colBottomL;
    int colTopR;
    int colBottomR;
    int colH;
    int yBottom;
    XMemset(roots, 0, sizeof(XRect) * 4);
    if (!self || !ar || ar->width <= 0 || ar->height <= 0) return;
    spanH = ar->height;
    topRowH = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Top)
                  ? self->m_topDockHeight : 0;
    bottomRowH = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Bottom)
                     ? self->m_bottomDockHeight : 0;
    if (topRowH > spanH) topRowH = spanH;
    if (bottomRowH > spanH - topRowH)
        bottomRowH = spanH - topRowH > 0 ? spanH - topRowH : 0;
    leftW = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Left)
                ? self->m_leftDockWidth : 0;
    rightW = xmw_dockAreaUsed(self, (int)XDockWidgetArea_Right)
                 ? self->m_rightDockWidth : 0;
    /* 角归属裁剪（与 xmw_layout 同式：角归行 ⇒ 行横跨到该侧、列让位；
     * 角归列 ⇒ 列纵跨到该侧、行让位）。 */
    tlLeft = xmw_cornerArea(self, 0) == (int)XDockWidgetArea_Left;
    trRight = xmw_cornerArea(self, 1) == (int)XDockWidgetArea_Right;
    blLeft = xmw_cornerArea(self, 2) == (int)XDockWidgetArea_Left;
    brRight = xmw_cornerArea(self, 3) == (int)XDockWidgetArea_Right;
    topX = tlLeft ? leftW : 0;
    topW = ar->width - topX - (trRight ? rightW : 0);
    botX = blLeft ? leftW : 0;
    botW = ar->width - botX - (brRight ? rightW : 0);
    if (topW < 0) topW = 0;
    if (botW < 0) botW = 0;
    colTopL = tlLeft ? ar->y : ar->y + topRowH;
    colBottomL = blLeft ? ar->y + spanH : ar->y + spanH - bottomRowH;
    colTopR = trRight ? ar->y : ar->y + topRowH;
    colBottomR = brRight ? ar->y + spanH : ar->y + spanH - bottomRowH;
    yBottom = ar->y + spanH;
    XRect_init(&roots[2], ar->x + topX, ar->y, topW, topRowH);
    XRect_init(&roots[3], ar->x + botX, yBottom - bottomRowH, botW,
               bottomRowH);
    colH = colBottomL - colTopL;
    if (colH < 0) colH = 0;
    XRect_init(&roots[0], ar->x, colTopL, leftW, colH);
    colH = colBottomR - colTopR;
    if (colH < 0) colH = 0;
    XRect_init(&roots[1], ar->x + ar->width - rightW, colTopR, rightW, colH);
}

/** @brief 条目是否为四区根之一（树形状公开字段直读；内核 xdlIsRoot 的
 *         宿主侧等价，避免为只读判定扩内核面）。 */
static bool xmw_dropCellIsRoot(const XDockAreaLayout* tree,
                               const XDockAreaItem* cell)
{
    int a;
    if (!tree || !cell) return false;
    for (a = 0; a < 4; ++a)
        if (tree->m_areas[a] == cell) return true;
    return false;
}

/** @brief 某区域的首个登记面板（任意显隐/浮动态；skip 排除拖动面板）。
 *  @details ForceTabbedDocks 的空区条带强制页签化基准（Qt :2509-2512
 *           的 item_list 首项——占位项也是可页签对象；X 的占位=登记表
 *           条目）。 */
static XDockWidget* xmw_firstAreaDock(const XMainWindow* self, int area,
                                      const XDockWidget* skip)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_docks || !self->m_dockAreas) return NULL;
    n = XVector_size_base((const XContainer*)self->m_docks);
    for (i = 0; i < n; ++i) {
        XDockWidget* d = XVector_At_Base(self->m_docks, i, XDockWidget*);
        int a = XVector_At_Base(self->m_dockAreas, i, int);
        if (d && d != (XDockWidget*)skip && a == area) return d;
    }
    return NULL;
}

/** @brief 计划落点的 gap 尺寸（Qt insertGap :1260-1273 的 X 折算）。
 * @details gap_size = 面板当前（浮动）几何沿落位容器轴向的尺寸；gap 与
 *          相邻分隔超出容器可用空间时回落 0（=自动均分——Qt 回落
 *          minimumSizeHint，X 面板无逐项最小尺寸账，取 auto 为下限口
 *          径，有界差异）。 */
static int xmw_dropGapValue(const XDockWidget* dock, int alongAxis,
                            int cellExtent, int sepForNew)
{
    int space;
    int gap;
    if (cellExtent <= 0) return 0;
    space = cellExtent - (sepForNew > 0 ? sepForNew : 0);
    if (space <= 0) return 0;
    gap = alongAxis > 0 ? alongAxis : 0;
    if (gap <= 0) return 0;
    if (gap + sepForNew > space) return 0;
    return gap;
}

/** @brief 计划落点的预览矩形：peek 落树 → 计划槽位探针 → undo 回退。
 *  @details 预览=落位同一把尺：peek 的树编辑与提交侧 xdl_insertByPlan
 *           同构、探针槽位值与提交侧 keptSize 同源（plan->gapValue）；
 *           peek/undo 之间只做只读 fit，树逐位复原。 */
static bool xmw_dropPlanRect(XMainWindow* self, XDockWidget* dock,
                             const XmwDropPlan* plan, const XRect roots[4],
                             XRect* out)
{
    XmwDockProbe probe;
    XdlPlanPeek peek;
    XRect probeRoots[4];
    int areaIdx;
    bool ok;
    if (!self || !self->m_dockTree || !dock || !plan || !out) return false;
    areaIdx = xmw_dockAreaIndex(plan->area);
    if (areaIdx < 0 || roots[areaIdx].width <= 0 || roots[areaIdx].height <= 0)
        return false;
    if (!xdl_planPeek(self->m_dockTree, &plan->gap, dock, &peek))
        return false;
    XMemset(&probe, 0, sizeof(probe));
    probe.m_dock = dock;
    probe.m_area = plan->area;
    probe.m_found = false;
    XRect_init(&probe.m_rect, 0, 0, 0, 0);
    probe.m_planCell = peek.m_cell;
    probe.m_planIndex = peek.m_index;
    probe.m_planSize = plan->gapValue;
    XMemset(probeRoots, 0, sizeof(probeRoots));
    probeRoots[areaIdx] = roots[areaIdx]; /* 非目标区根零矩形 ⇒ fit 跳过。 */
    xdl_fit(self->m_dockTree, probeRoots, &probe);
    ok = probe.m_found;
    if (ok) *out = probe.m_rect;
    xdl_planPeekUndo(self->m_dockTree, &peek);
    return ok;
}

/** @brief 页签化落点的预览矩形：命中条目矩形按该区页签位置收掉页签条
 *         厚度（落位后活动成员矩形 = 组矩形 − 页签条条带，
 *         xmw_tabBarsLayout 同口径）。
 *  @details 页签化必有组（命中项 + 拖动面板 ≥ 2 成员）⇒ 页签条必出现；
 *           XTABBAR_OFF 构建无页签条，整矩形即落位矩形。 */
static void xmw_dropTabRect(const XMainWindow* self, int areaIdx,
                            const XRect* hitRect, XRect* out)
{
    int pos;
    int innerW;
    int innerH;
    if (!hitRect || !out) return;
    *out = *hitRect;
    if (!self || areaIdx < 0 || areaIdx > 3) return;
#if XTABBAR_ON
    pos = self->m_tabPositions[areaIdx];
    innerW = hitRect->width > XMW_TABBAR_H ? hitRect->width - XMW_TABBAR_H
                                           : 1;
    innerH = hitRect->height > XMW_TABBAR_H ? hitRect->height - XMW_TABBAR_H
                                            : 1;
    switch (pos) {
    case 0: /* North：条在上。 */
        XRect_init(out, hitRect->x, hitRect->y + XMW_TABBAR_H, hitRect->width,
                   innerH);
        break;
    case 2: /* West：条在左。 */
        XRect_init(out, hitRect->x + XMW_TABBAR_H, hitRect->y, innerW,
                   hitRect->height);
        break;
    case 3: /* East：条在右。 */
        XRect_init(out, hitRect->x, hitRect->y, innerW, hitRect->height);
        break;
    case 1: /* South：条在下。 */
    default:
        XRect_init(out, hitRect->x, hitRect->y, hitRect->width, innerH);
        break;
    }
#else
    (void)pos;
    (void)innerW;
    (void)innerH;
#endif
}

/** @brief 拖放落点全量计划（区域码 + 插入计划 + 指示器矩形）。
 *  @details 判定序（Qt QDockAreaLayout::gapIndex :2491-2521 同构）：
 *            ① 占领区根（有参与后代且矩形含点）→ 内核 gapIndex 计划：
 *              同向兄弟（Before/After）/跨向包格（Cross*，嵌套开启才有）
 *              /页签化（Tab：命中项中带或 ForceTabs）；
 *            ② 空区条带（EmptyDropAreaSize 夹半跨向）→ 分区落位；
 *              ForceTabbedDocks 且该区有登记面板 ⇒ 强制页签化到首个登记
 *              面板（Qt :2509-2512 的 `<< i << -1 << 0`）；
 *            ③ CSD 标题条带例外（2026-11-02 根修保留）→ Top 区；
 *            ④ 其余（中央控件上方等）无落点（Qt：路径为空 ⇒ 保持浮动）。
 *            allowedAreas 过滤沿既有口径：计划区不允许 ⇒ 回退登记区域
 *            的分区落位；回退也无效 ⇒ 无落点。anyAreaAllowed=true 时
 *            上述 allowed 门全放开——组浮窗多成员口径（Qt
 *            isAreaAllowed 的 QDockWidgetGroupWindow 分支，多成员组
 *            任意区，qmainwindowlayout.cpp:1659-1666）。
 *  @return   契约区域码（Left/Right/Top/Bottom/All）；无落点返回
 *            NoDockWidgetArea（不写 outIndicator）。 */
static int xmw_dropPlanAt(XMainWindow* self, const XDockWidget* dock,
                          const XPoint* globalPos, XmwDropPlan* outPlan,
                          XRect* outIndicator, bool anyAreaAllowed)
{
    XRect r;
    XRect ar;
    XRect roots[4];
    XPoint local;
    XMargins fm;
    int aw;
    int ah;
    bool nesting;
    int tabMode;
    int area;
    int allowedArea;
    int fallback;
    int strip;
    int stripW;
    int stripH;
    if (outPlan) {
        outPlan->gap.m_areaIndex = -1;
        outPlan->gap.m_cell = NULL;
        outPlan->gap.m_index = -1;
        outPlan->gap.m_dock = NULL;
        XRect_init(&outPlan->gap.m_rect, 0, 0, 0, 0);
        outPlan->gap.m_kind = XdlGap_None;
        outPlan->gap.m_orient = 0;
        outPlan->area = (int)XDockWidgetArea_NoDockWidgetArea;
        outPlan->gapValue = 0;
        outPlan->fromStrip = false;
    }
    if (!outIndicator) outIndicator = &r;
    if (!self || !dock || !globalPos || !self->m_dockTree)
        return (int)XDockWidgetArea_NoDockWidgetArea;
    local = XWidget_mapFromGlobal((const XWidget*)self, globalPos);
    xmw_dockAreaRect(self, &ar);
    aw = ar.width;
    ah = ar.height;
    if (aw <= 0 || ah <= 0)
        return (int)XDockWidgetArea_NoDockWidgetArea;
    xmw_dropTabMode(self, &nesting, &tabMode);
    xmw_dropRootRects(self, &ar, roots);

    /* ① 占领区：Qt per-item 计划。 */
    xdl_gapIndex(self->m_dockTree, roots, local.x, local.y, nesting, tabMode,
                 &outPlan->gap);
    if (outPlan->gap.m_kind != XdlGap_None &&
        outPlan->gap.m_areaIndex >= 0) {
        area = xmw_dockAreaOfIndex(outPlan->gap.m_areaIndex);
        allowedArea = area;
        if (outPlan->gap.m_kind == XdlGap_Tab) {
            outPlan->area = (int)XDockWidgetArea_All;
            outPlan->fromStrip = false;
            outPlan->gapValue = 0;
            /* anyAreaAllowed：组浮窗多成员口径（Qt isAreaAllowed 的
             * QDockWidgetGroupWindow 分支——多于一个子面板 ⇒ 任意区，
             * qmainwindowlayout.cpp:1659-1666）。 */
            if (anyAreaAllowed || XDockWidget_isAreaAllowed(dock, allowedArea)) {
                /* 页签化预览 = 命中组叶矩形收掉页签条厚度。 */
                xmw_dropTabRect(self, outPlan->gap.m_areaIndex,
                                &outPlan->gap.m_rect, outIndicator);
                return outPlan->area;
            }
        } else {
            int orientAxis; /* 落位容器轴向（gap 尺寸沿此轴取）。 */
            int cellExtent;
            int sepForNew;
            const XRect* containerRect;
            outPlan->area = area;
            outPlan->fromStrip = false;
            orientAxis =
                (outPlan->gap.m_kind == XdlGap_CrossBefore ||
                 outPlan->gap.m_kind == XdlGap_CrossAfter)
                    ? outPlan->gap.m_orient
                    : ((outPlan->gap.m_cell->m_orient == XDL_VERTICAL)
                           ? 2
                           : 1);
            /* 容器范围：兄弟插入=命中 CELL 沿其排列向的尺寸（Qt 的
             * space=info 全体可用量；区根矩形取本轮 roots，嵌套格取树
             * 矩形——真实 fit 写定）；包格=命中条目矩形沿跨向的尺寸。 */
            if (outPlan->gap.m_kind == XdlGap_CrossBefore ||
                outPlan->gap.m_kind == XdlGap_CrossAfter) {
                containerRect = &outPlan->gap.m_rect;
            } else if (xmw_dropCellIsRoot(self->m_dockTree,
                                          outPlan->gap.m_cell)) {
                containerRect = &roots[outPlan->gap.m_areaIndex];
            } else {
                containerRect = &outPlan->gap.m_cell->m_rect;
            }
            cellExtent = (orientAxis == 2) ? containerRect->height
                                           : containerRect->width;
            /* 相邻分隔（区根 sep=0；嵌套格=内核 sep；兄弟插入/包格均以
             * 一条相邻分隔计——Qt insertGap 的 sep_size 口径取 1..2*sep，
             * 此处取单条为夹取下限，有界差异）。 */
            sepForNew = xmw_dropCellIsRoot(self->m_dockTree,
                                           outPlan->gap.m_cell)
                            ? 0
                            : (self->m_dockTree->m_sep > 0
                                   ? self->m_dockTree->m_sep
                                   : 0);
            outPlan->gapValue = xmw_dropGapValue(
                dock, (orientAxis == 2)
                          ? XWidget_height((const XWidget*)dock)
                          : XWidget_width((const XWidget*)dock),
                cellExtent, sepForNew);
            /* anyAreaAllowed：组浮窗多成员口径（Qt :1659-1666 任意区）。 */
            if (anyAreaAllowed ||
                XDockWidget_isAreaAllowed(dock, allowedArea)) {
                if (xmw_dropPlanRect(self, (XDockWidget*)dock, outPlan,
                                     roots, outIndicator))
                    return outPlan->area;
                /* 探针退化（树态异常）：回退命中条目矩形（保底承诺）。 */
                *outIndicator = outPlan->gap.m_rect;
                return outPlan->area;
            }
        }
        /* 计划区不允许：回退登记区域的分区落位（既有口径）。 */
        fallback = XMainWindow_dockWidgetArea(self, (const XWidget*)dock);
        if ((fallback == (int)XDockWidgetArea_Left ||
             fallback == (int)XDockWidgetArea_Right ||
             fallback == (int)XDockWidgetArea_Top ||
             fallback == (int)XDockWidgetArea_Bottom) &&
            XDockWidget_isAreaAllowed(dock, fallback)) {
            outPlan->gap.m_kind = XdlGap_None; /* 降级分区落位。 */
            outPlan->area = fallback;
            outPlan->fromStrip = true;
            outPlan->gapValue = 0;
            if (xmw_dropSlotRect(self, dock, fallback, &ar, &r)) {
                *outIndicator = r;
                return fallback;
            }
            return (int)XDockWidgetArea_NoDockWidgetArea;
        }
        return (int)XDockWidgetArea_NoDockWidgetArea;
    }

    /* ② 空区条带（EmptyDropAreaSize 夹半跨向，qdockarealayout.cpp:
     *    2523-2555 gapRect 的条带几何）。 */
    stripW = aw / 2 < XMW_EMPTY_DROP_AREA ? aw / 2 : XMW_EMPTY_DROP_AREA;
    stripH = ah / 2 < XMW_EMPTY_DROP_AREA ? ah / 2 : XMW_EMPTY_DROP_AREA;
    for (strip = 0; strip < 4; ++strip) {
        bool inStrip = false;
        area = xmw_dockAreaOfIndex(strip);
        switch (strip) {
        case 0: /* Left：左条带（全高）。 */
            inStrip = stripW > 0 && local.x >= ar.x &&
                      local.x < ar.x + stripW && local.y >= ar.y &&
                      local.y < ar.y + ah;
            break;
        case 1: /* Right：右条带。 */
            inStrip = stripW > 0 && local.x >= ar.x + aw - stripW &&
                      local.x < ar.x + aw && local.y >= ar.y &&
                      local.y < ar.y + ah;
            break;
        case 2: /* Top：顶条带（全宽）。 */
            inStrip = stripH > 0 && local.y >= ar.y &&
                      local.y < ar.y + stripH && local.x >= ar.x &&
                      local.x < ar.x + aw;
            break;
        default: /* Bottom：底条带。 */
            inStrip = stripH > 0 && local.y >= ar.y + ah - stripH &&
                      local.y < ar.y + ah && local.x >= ar.x &&
                      local.x < ar.x + aw;
            break;
        }
        if (!inStrip) continue;
        /* ForceTabbedDocks：非真空区（有登记面板，即便全浮动/隐藏）的
         * 条带落点强制页签化（Qt :2509-2512；真空区=无可页签对象，照常
         * 分区落位）。 */
        if ((int)self->m_dockOptions &
                (int)XMainWindowDockOption_ForceTabbedDocks &&
            !xmw_dockAreaUsed(self, area)) {
            XDockWidget* base =
                xmw_firstAreaDock(self, area, (const XDockWidget*)dock);
            if (base && base != (XDockWidget*)dock &&
                (anyAreaAllowed || XDockWidget_isAreaAllowed(dock, area))) {
                outPlan->gap.m_kind = XdlGap_Tab;
                outPlan->gap.m_areaIndex = strip;
                outPlan->gap.m_dock = base;
                XRect_init(&outPlan->gap.m_rect,
                           XWidget_x((const XWidget*)base),
                           XWidget_y((const XWidget*)base),
                           XWidget_width((const XWidget*)base),
                           XWidget_height((const XWidget*)base));
                outPlan->area = (int)XDockWidgetArea_All;
                outPlan->fromStrip = true;
                xmw_dropTabRect(self, strip, &outPlan->gap.m_rect,
                                outIndicator);
                return outPlan->area;
            }
        }
        /* anyAreaAllowed：组浮窗多成员口径（Qt :1659-1666 任意区）。 */
        if (!anyAreaAllowed && !XDockWidget_isAreaAllowed(dock, area))
            continue;
        outPlan->area = area;
        outPlan->fromStrip = true;
        outPlan->gapValue = 0;
        if (xmw_dropSlotRect(self, dock, area, &ar, &r)) {
            *outIndicator = r;
            return area;
        }
        /* 模拟退化：条带矩形保底（空区落位=整区根，条带即可视承诺）。 */
        switch (strip) {
        case 0:
            XRect_init(outIndicator, ar.x, ar.y, stripW, ah);
            break;
        case 1:
            XRect_init(outIndicator, ar.x + aw - stripW, ar.y, stripW, ah);
            break;
        case 2:
            XRect_init(outIndicator, ar.x, ar.y, aw, stripH);
            break;
        default:
            XRect_init(outIndicator, ar.x, ar.y + ah - stripH, aw, stripH);
            break;
        }
        return area;
    }

    /* ③ CSD 标题条带例外（2026-11-02 根修保留）：客户区顶部 fm.top 带
     *    按 Top 区处理——预览/落位矩形仍锚定停靠区矩形。 */
    fm = XWindowDecoration_marginsFor((const XWidget*)self);
    if (fm.top > 0 && local.y >= 0 && local.y < fm.top &&
        local.x >= ar.x && local.x < ar.x + aw &&
        (anyAreaAllowed ||
         XDockWidget_isAreaAllowed(dock, (int)XDockWidgetArea_Top))) {
        outPlan->area = (int)XDockWidgetArea_Top;
        outPlan->fromStrip = true;
        outPlan->gapValue = 0;
        if (xmw_dropSlotRect(self, dock, (int)XDockWidgetArea_Top, &ar, &r)) {
            *outIndicator = r;
            return (int)XDockWidgetArea_Top;
        }
        XRect_init(outIndicator, ar.x, ar.y, aw, ah / 3);
        return (int)XDockWidgetArea_Top;
    }
    return (int)XDockWidgetArea_NoDockWidgetArea;
}

/** @brief 按区域码返回拖动落点的目标区域与指示器矩形（xmw_dropPlanAt
 *         的区域码薄壳；hoverDrop 消费）。
 *  @details [GroupedDragging 预览同源 2026-12-12] 拖动中的面板若随组浮
 *           在容器内且容器成员 >= 2，allowedAreas 门按 Qt 组窗口径放开
 *           （qmainwindowlayout.cpp:1644-1668 isAreaAllowed 的
 *           QDockWidgetGroupWindow 分支：多成员组任意区）。此前预览恒按
 *           单面板 allowed 判，而 finishGroupDrop 按组窗口径放行 ⇒
 *           同一落点「预览无落点、松手却落位」；现两处同源（hoverDrop
 *           与 xmwFinishGroupDrop 的 anyAreaAllowed 都由同一成员计数
 *           推出）。 */
static int xmw_dropAreaAt(XMainWindow* self, const XDockWidget* dock,
                          const XPoint* globalPos, XRect* outIndicator)
{
    XmwDropPlan plan;
    bool anyAreaAllowed = false;
    if (self && dock) {
        XWidget* group = xmwFloatGroupOf(self, (const XWidget*)dock);
        if (group) {
            XDockWidget* members[16];
            anyAreaAllowed = xmwFloatGroupMembers(self, group, members) >= 2;
        }
    }
    return xmw_dropPlanAt(self, dock, globalPos, &plan, outIndicator,
                          anyAreaAllowed);
}

/* 指示器旧位当帧重合成（定义在 hoverDrop 一节；xmwFinishGroupDrop 的
 * 指示器隐藏分支前向需要）。 */
static void xmw_syncRepaintIndicatorArea(XMainWindow* self,
                                         const XRect* rect);

/**
 * @brief      整组落回主窗口（finishGroupDrop 的实现体；见保护头
 *             @details）。XmwDropPlan 类型在此可见，故置于落点计划节
 *             之后。
 * @details    区域判定复用 xmw_dropPlanAt（三分区 + EmptyDropArea 条带
 *             + per-item 计划）；allowedAreas 按 Qt 组窗口径
 *             （qmainwindowlayout.cpp:1644-1668）：单成员组=读该成员
 *             allowedAreas（用成员作代表面板，anyArea 关）；多成员组=
 *             任意区（anyArea 开）。页签化落点（All）= 逐成员并入命中
 *             组（Qt 组窗项 plug 进页签化区=页签布局整体并入，
 *             QDockWidgetGroupWindow::apply :647-655）。
 */
static int xmwFinishGroupDrop(XMainWindow* self, XDockWidget* dock,
                              XWidget* container, const XPoint* globalPos)
{
    XDockWidget* members[16];
    XmwDropPlan plan;
    int64_t count;
    int64_t i;
    int area;
    XDockWidget* rep;
    if (!self || !dock || !container) {
        return (int)XDockWidgetArea_NoDockWidgetArea;
    }
    count = xmwFloatGroupMembers(self, container, members);
    if (count == 0) {
        xmwFloatGroupSyncOne(self, container); /* 空容器：自毁收口。 */
        return (int)XDockWidgetArea_NoDockWidgetArea;
    }
    /* Qt :1650-1667：单成员组读该成员权限（代表=该成员）；多成员组
     * 任意区（代表=被抓面板，仅供几何/计划）。 */
    rep = (count == 1) ? members[0] : dock;
    area = xmw_dropPlanAt(self, rep, globalPos, &plan, NULL, count >= 2);
    XMW_TRACE("finishGroupDrop members=%lld area=%d kind=%d",
              (long long)count, area, plan.gap.m_kind);
    /* 对标 Qt plug 收尾：落位/无落点都收掉落点指示器（finishDrop 同款
     * ——qmainwindowlayout.cpp:2494 清 gapRect 后经 updateGapIndicator
     * 的 hide 分支隐藏）。 */
    if (self->m_dropIndicator) {
        XRect old = XWidget_geometry(self->m_dropIndicator);
        bool wasVisible =
            XWidget_isVisible(self->m_dropIndicator) ? true : false;
        XWidget_suspendDirtyOcclusion();
        XWidget_hide(self->m_dropIndicator);
        if (wasVisible) xmw_syncRepaintIndicatorArea(self, &old);
        XWidget_resumeDirtyOcclusion();
    }
    self->m_dropAreaShown = 0;
    if (area == (int)XDockWidgetArea_NoDockWidgetArea)
        return area; /* 无落点：整组保持浮动（Qt plug 失败分支）。 */
    if (area == (int)XDockWidgetArea_All) {
        /* 页签化落点：命中组基准 = 计划面板（组叶=整组作块）。 */
        XDockWidget* base = plan.gap.m_dock;
        int baseArea;
        if (!base || base == (XDockWidget*)dock ||
            XWidget_parentWidget((XWidget*)base) == container) {
            /* 命中面板不在主窗（空场退化等）：回退分区落位（保底落位，
             * finishDrop 同款）。 */
            area = XMainWindow_dockWidgetArea(self, (const XWidget*)dock);
            if (area != (int)XDockWidgetArea_Left &&
                area != (int)XDockWidgetArea_Right &&
                area != (int)XDockWidgetArea_Top &&
                area != (int)XDockWidgetArea_Bottom)
                area = (int)XDockWidgetArea_Left;
            plan.gap.m_kind = XdlGap_None;
            plan.fromStrip = true;
        } else {
            baseArea = XMainWindow_dockWidgetArea(self,
                                                  (const XWidget*)base);
            if (baseArea == (int)XDockWidgetArea_NoDockWidgetArea)
                baseArea = (int)XDockWidgetArea_Left;
            /* 先逐成员回嫁主窗（换父+登记区改写），再并入基准组——
             * tabifyDockWidget 的成员前置条件=已登记、非浮动（其内部
             * 组可见性同步按主窗坐标工作）。 */
            for (i = 0; i < count && i < 16; ++i) {
                XDockWidget* m = members[i];
                int64_t di;
                if (!m) continue;
                XWidget_setParent((XWidget*)m, (XWidget*)self, 0);
                XWidget_show((XWidget*)m);
                di = xmw_dockIndex(self, m);
                if (di >= 0)
                    *(int*)XVector_at_base(self->m_dockAreas, di) =
                        baseArea;
            }
            for (i = 0; i < count && i < 16; ++i) {
                XDockWidget* m = members[i];
                if (!m || m == base) continue;
                XMainWindow_tabifyDockWidget(self, base, m);
            }
            XMainWindow_updateDockLayout(self);
            xmw_syncRepaintHost(self);
            xmwFloatGroupSyncOne(self, container); /* 容器空 ⇒ 自毁。 */
            return (int)XMainWindow_dockWidgetArea(self,
                                                   (const XWidget*)base);
        }
    }
    if (!plan.fromStrip &&
        (plan.gap.m_kind == XdlGap_Before || plan.gap.m_kind == XdlGap_After ||
         plan.gap.m_kind == XdlGap_CrossBefore ||
         plan.gap.m_kind == XdlGap_CrossAfter)) {
        /* 计划落点（同向兄弟/跨向包格）：整组按代表面板的计划区落位——
         * 多成员组整体落同区（Qt 组窗项 plug=组布局整体回主窗布局；
         * X 页签组登记原样保留，区内仍作整组块）。计划树编辑只对代表
         * 面板生效，组内其余成员走分区对账插回（xmw_commitPlanDrop 的
         * 内核拒绝路径同款兜底）。 */
        int committed;
        /* 其余成员先整组回嫁主窗（Qt :2793 的逆操作；见下方分区分支
         * 同款"先回嫁后归一"注——防逐员 addDockWidget 的单员容器余量
         * 自毁检查把组窗提前拆毁）。 */
        for (i = 0; i < count && i < 16; ++i) {
            XDockWidget* m = members[i];
            int64_t di;
            if (!m || m == rep) continue;
            XWidget_setParent((XWidget*)m, (XWidget*)self, 0);
            XWidget_show((XWidget*)m);
            di = xmw_dockIndex(self, m);
            if (di >= 0)
                *(int*)XVector_at_base(self->m_dockAreas, di) = plan.area;
        }
        committed = xmw_commitPlanDrop(self, rep, &plan);
        if (committed != (int)XDockWidgetArea_NoDockWidgetArea) {
            for (i = 0; i < count && i < 16; ++i) {
                XDockWidget* m = members[i];
                if (!m || m == rep) continue;
                XMainWindow_addDockWidget(self, committed, (XWidget*)m);
            }
            XMainWindow_updateDockLayout(self);
            xmw_syncRepaintHost(self);
            xmwFloatGroupSyncOne(self, container);
            return committed;
        }
        /* 计划提交被拒：退化为分区落位（保底落位，finishDrop 同款）。 */
        plan.gap.m_kind = XdlGap_None;
        plan.fromStrip = true;
    }
    /* 分区落点：**先整组回嫁主窗**（换父 + 登记区改写），再逐成员
     * addDockWidget 归一（登记/显隐收口在其内部）。回嫁必须在逐员归一
     * 之前：addDockWidget 内部的容器余量自毁检查是**单员落回**口径
     * （Qt ChildRemoved → destroyIfSingleItemLeft，:657-664）——整组
     * 放回若逐员触发，第一员离容器就会把"余 1 员"提前自立浮窗并销毁
     * 容器，后续成员的登记归一与末尾自毁双双踩空（实测 double free）。
     * 标签组登记全程不动 → 放回后组归属原样保留。 */
    for (i = 0; i < count && i < 16; ++i) {
        XDockWidget* m = members[i];
        int64_t di;
        if (!m) continue;
        XWidget_setParent((XWidget*)m, (XWidget*)self, 0);
        XWidget_show((XWidget*)m);
        di = xmw_dockIndex(self, m);
        if (di >= 0)
            *(int*)XVector_at_base(self->m_dockAreas, di) = area;
    }
    for (i = 0; i < count && i < 16; ++i) {
        XDockWidget* m = members[i];
        if (!m) continue;
        XMainWindow_addDockWidget(self, area, (XWidget*)m);
    }
    XMainWindow_updateDockLayout(self);
    xmw_syncRepaintHost(self);
    xmwFloatGroupSyncOne(self, container); /* 容器空 ⇒ 自毁（唯一一次）。 */
    return area;
}

int XMainWindow_finishGroupDrop(XMainWindow* self, XDockWidget* dock,
                                XWidget* container, const XPoint* globalPos)
{
    return xmwFinishGroupDrop(self, dock, container, globalPos);
}

/**
 * @brief      落点指示器所在区当帧重合成（fbdev 单屏无服务器侧 Expose）。
 * @details    落点指示器是宿主子控件，其像素被**烘进宿主后备缓冲**；
 *             隐藏/移位只走「作废父级区域」的异步失效路径（XWidget 的
 *             hide 分支），而 fbdev 无合成器替它擦除 ⇒ 宿主下一次
 *             present 会把指示器的陈旧像素重新吐上屏（真机症状：让位区
 *             残留上一帧画面）。对标 Qt 6.8 QWidgetPrivate::hide_sys
 *             （qwidget.cpp:8254-8261）：隐藏即 invalidateBackingStore
 *             (BufferInvalid) → 该区按控件树整块重绘。本函数在隐藏/
 *             移位后**同步**重合成该区（XWidget_repaintRect = 标脏 +
 *             立即 flushBackingStore），使陈旧像素当帧被宿主当前内容覆
 *             盖，不再被 present 反复吐上屏。
 * @param      self 目标主窗口；可为 NULL。
 * @param      rect 指示器此前占据的矩形（宿主客户区坐标）；可为 NULL。
 */
static void xmw_syncRepaintIndicatorArea(XMainWindow* self, const XRect* rect)
{
    XRect r;
    if (!self || !rect) return;
    r = *rect;
    if (r.width <= 0 || r.height <= 0) return;
    XWidget_repaintRect((XWidget*)self, &r);
}

/**
 * @brief      矩形差分：求 a 中不被 b 覆盖的部分，拆成至多 4 条带。
 *  @details   指示器移位的**当帧重合成面积优化**（2026-11-03 真机卡顿
 *             归因）：旧∪新并集矩形在垂直跨区时≈整个停靠区（如左区条
 *             →顶区条并集=560x392），fbdev 上一次同步重绘就是一次整宿
 *             主区重绘（A33 实测单步峰值 102ms 的主项）。差带语义等价
 *             ——每个发生变化的像素都在某条带内，交集部分两帧内容相同
 *             无需重画——面积小一个量级。
 *  @param     a 被减矩形（旧位或新位）。
 *  @param     b 减数矩形（新位或旧位）。
 *  @param     out 输出条带（至多 4 条，裁剪到 a 内）。
 *  @return    写入 out 的条带数（0=a⊆b 或空）。
 */
static int xmw_rectDiffStrips(const XRect* a, const XRect* b, XRect out[4])
{
    int n = 0;
    int aX1;
    int aY1;
    int bX1;
    int bY1;
    int top;
    int bottom;
    int left;
    int right;
    if (!a || !b || a->width <= 0 || a->height <= 0) return 0;
    aX1 = a->x + a->width;
    aY1 = a->y + a->height;
    bX1 = b->x + b->width;
    bY1 = b->y + b->height;
    top = (b->y > a->y ? b->y : a->y);
    bottom = (bY1 < aY1 ? bY1 : aY1);
    left = (b->x > a->x ? b->x : a->x);
    right = (bX1 < aX1 ? bX1 : aX1);
    /* 上带：a 顶边到 b 顶边（若 b 在 a 内则从 b.y 起，否则整高）。 */
    if (b->y > a->y)
        XRect_init(&out[n++], a->x, a->y, a->width,
                   (b->y < aY1 ? b->y : aY1) - a->y);
    /* 下带：b 底边到 a 底边。 */
    if (bY1 < aY1)
        XRect_init(&out[n++], a->x, (bY1 > a->y ? bY1 : a->y), a->width,
                   aY1 - (bY1 > a->y ? bY1 : a->y));
    /* 左带：竖向重叠区间内、b 左边界之左。 */
    if (b->x > a->x && bottom > top)
        XRect_init(&out[n++], a->x, top,
                   (b->x < aX1 ? b->x : aX1) - a->x, bottom - top);
    /* 右带：竖向重叠区间内、b 右边界之右。 */
    if (bX1 < aX1 && bottom > top)
        XRect_init(&out[n++], (bX1 > a->x ? bX1 : a->x), top,
                   aX1 - (bX1 > a->x ? bX1 : a->x), bottom - top);
    /* 退化条带（宽/高≤0）剔除。 */
    {
        int i;
        int m = 0;
        for (i = 0; i < n; ++i) {
            if (out[i].width > 0 && out[i].height > 0) {
                if (m != i) out[m] = out[i];
                ++m;
            }
        }
        n = m;
    }
    return n;
}

/**
 * @brief      拖动落点预览：按全局落点更新落点指示器并返回目标区域
 *             （XMainWindow_Protected.h 冻结契约的实现）。
 * @details    分区与 allowedAreas 过滤见 xmw_dropPlanAt（Qt gapIndex 口
 *             径）。命中时惰性创
 *             建一次 XRubberBand(XRubberBandShape_Rectangle) 主窗口子控
 *             件并跨拖拽复用，setGeometry/show/raise 到目标落位矩形
 *             （矩形=布局模拟的真实落位：计划落点走 xmw_dropPlanRect
 *             的 peek 探针、条带落点走 xmw_dropSlotRect；对标 Qt
 *             QMainWindowLayout::updateGapIndicator：橡皮筋
 *             为 QRubberBand(QRubberBand::Rectangle, parentWidget()) 惰
 *             性创建 qmainwindowlayout.cpp:2963-2964，setGeometry/show/
 *             raise qmainwindowlayout.cpp:2978-2983；hover 主路径
 *             qmainwindowlayout.cpp:2995，落点→gapRect→刷新指示器
 *             qmainwindowlayout.cpp:3161、3169）。无落点（客户区外/区
 *             域不允许且回退无效/中央控件上方）时隐藏指示器（对标同函
 *             数 hide 分支 qmainwindowlayout.cpp:2985-2987）。重复调用
 *             安全（幂等）：
 *             幂等门同时比对区域码与指示器矩形，同区同形拖动零窗口操
 *             作；setGeometry 只在矩形变化、show/raise 只在显形跳变时
 *             执行；移位后旧∪新矩形当帧同步重合成（fbdev 无合成器）。
 * @param      self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param      dock 拖动中的停靠面板（借用；用于 allowedAreas 过滤）。
 * @param      globalPos 拖动点全局坐标（应用全局坐标，非局部）。
 * @return     目标区域码：Left/Right/Top/Bottom、All=页签化落点（命中
 *             项中带或 ForceTabbedDocks 强制；调用方转 tab 化）、
 *             NoDockWidgetArea=无落点（保持浮动）。
 */
int XMainWindow_hoverDrop(XMainWindow* self, XWidget* dock,
                          const XPoint* globalPos)
{
    XRect r;
    int area;
    if (!self) return (int)XDockWidgetArea_NoDockWidgetArea;
    area = xmw_dropAreaAt(self, (const XDockWidget*)dock, globalPos, &r);
    XMW_TRACE("hoverDrop g=(%d,%d) area=%d",
              globalPos ? globalPos->x : -1, globalPos ? globalPos->y : -1,
              area);
    if (area == (int)XDockWidgetArea_NoDockWidgetArea) {
        /* 无落点：隐藏指示器（指示器未创建则无事可做）。 */
        if (self->m_dropAreaShown != 0) {
            if (self->m_dropIndicator)
            {
                XRect old = XWidget_geometry(self->m_dropIndicator);
                bool wasVisible =
                    XWidget_isVisible(self->m_dropIndicator) ? true : false;
                /* 【挂起遮挡 2026-11-04】指示器叠在不透明兄弟（面板/中央
                 * 区）上，hide 的旧位擦除走 parent 失效——会被
                 * collectOpaqueChildren(host) 整块扣空 ⇒ 无人重画 ⇒ 旧位
                 * 浅蓝永留（真机 T2 帧实证）。挂起期内失效畅通。 */
                XWidget_suspendDirtyOcclusion();
                XWidget_hide(self->m_dropIndicator);
                /* fbdev 单屏无合成器：隐藏只作废父级区域（异步失效），
                 * 指示器像素会留在宿主后备缓冲里被 present 反复吐上屏
                 * ⇒ 隐藏后当帧同步重合成该区。 */
                if (wasVisible)
                    xmw_syncRepaintIndicatorArea(self, &old);
                XWidget_resumeDirtyOcclusion();
            }
            self->m_dropAreaShown = 0;
        }
        return area;
    }
    /* 幂等门（拖动中每条移动都调用本接口）：区域码与**指示器矩形**都
     * 未变且指示器可见 ⇒ 零窗口操作直接返回（2026-11-02 根修：旧门只
     * 比对 m_dropAreaShown==area，矩形随落点/布局态变化时仍走
     * setGeometry+show+raise——raise 是同步 SetWindowPos 往返，逐移动
     * 冗余调用会在 OrayIdd+AMD 栈上放大呈现侧秒级停顿，实测拖动中帧
     * 不上屏的放大器之一；指示器矩形改由布局模拟给出后同区恒定，本门
     * 把同区拖动的窗口操作压到零）。 */
    if (self->m_dropAreaShown == area && self->m_dropIndicator &&
        XWidget_isVisible(self->m_dropIndicator)) {
        XRect cur = XWidget_geometry(self->m_dropIndicator);
        if (cur.x == r.x && cur.y == r.y &&
            cur.width == r.width && cur.height == r.height)
            return area;
    }
    /* 惰性创建落点指示器（创建一次后存 m_dropIndicator 复用；失败时
     * 降级为无预览，不影响区域码返回）。 */
    if (!self->m_dropIndicator) {
#if XRUBBERBAND_ON
        self->m_dropIndicator = (XWidget*)XRubberBand_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE, XRubberBandShape_Rectangle,
            (XWidget*)self);
#endif
        if (!self->m_dropIndicator) return area;
    }
    {
        XRect old = XWidget_geometry(self->m_dropIndicator);
        bool wasVisible =
            XWidget_isVisible(self->m_dropIndicator) ? true : false;
        /* 【挂起遮挡 2026-11-04】换位段全程挂起（setGeometry 的旧位
         * parent 失效 + 下方差带重绘都走 host update，均被
         * collectOpaqueChildren 扣掉 ⇒ 旧位指示器像素永留）。 */
        XWidget_suspendDirtyOcclusion();
        bool sameRect = old.x == r.x && old.y == r.y &&
                        old.width == r.width && old.height == r.height;
        /* setGeometry 只在矩形变化时做；show/raise 只在显形跳变时做
         * （可见态下 setGeometry 不改子控件 Z 序，raise 逐移动冗余调用
         * 是真机卡顿源；2026-11-02 收敛）。 */
        if (!sameRect)
            XWidget_setGeometryRect(self->m_dropIndicator, &r);
        if (!wasVisible) {
            XWidget_show(self->m_dropIndicator);
            XWidget_raise(self->m_dropIndicator);
        }
        /* 旧\新 + 新\旧 **差带**当帧同步重合成（fbdev 单屏无合成器）：
         * 旧位像素残留会被 present 反复吐上屏，新位在异步 PAINT 前的
         * present 会短暂缺框——两向一并收口（Qt setGeometry_sys 的旧∪
         * 新双失效口径 qwidget.cpp:7326-7336 的差带化实现）。并集矩形
         * 在垂直跨区时≈整个停靠区（A33 实测单步峰值 102ms 的主项），
         * 差带语义等价（每个变化像素都在带内）且面积小一个量级
         * （xmw_rectDiffStrips，2026-11-03）。 */
        if (wasVisible && !sameRect) {
            XRect diff[8];
            int dn = xmw_rectDiffStrips(&old, &r, diff);
            dn += xmw_rectDiffStrips(&r, &old, diff + dn);
            if (dn > 0) {
                XRegion region;
                region.rects = diff;
                region.count = dn;
                region.capacity = dn;
                XWidget_repaintRegion((XWidget*)self, &region);
            }
        } else if (!wasVisible) {
            xmw_syncRepaintIndicatorArea(self, &r); /* 首显/复显合入新位 */
        }
        XWidget_resumeDirtyOcclusion();
    }
    self->m_dropAreaShown = area;
    return area;
}

/**
 * @brief      嵌套/同区插入计划的落位提交（finishDrop 的计划分支）。
 * @details    对标 Qt QMainWindowLayoutState::plug(currentGapPos)：gap
 *             项已在布局里（hover 阶段插入），plug 把挂在其上的面板转
 *             正。X 序：①登记先于脱浮（addDockWidget 同款，登记区=计划
 *             区）→ ②摘遗留标签组 → ③登记区改写+顺序重排到命中项邻位
 *             （splitDockWidget 的登记套路，树序=登记序不变式）→
 *             ④内核 xdl_insertByPlan 树编辑（同向兄弟/跨向包格）+
 *             keptSize=gapValue（Qt insertGap 的 gap_size）→ ⑤武装动画
 *             重排+当帧收口。内核拒绝（对账修剪等）时登记已就位 ⇒ 下
 *             一轮 fit 的对账按登记序插回区根（分区落位退化，不假成功）。
 * @return     落位区域码；计划/基准无效返回 NoDockWidgetArea（调用方
 *             回退分区落位）。
 */
static int xmw_commitPlanDrop(XMainWindow* self, XDockWidget* d,
                              const XmwDropPlan* plan)
{
    int area = plan->area;
    int heightVal = 0;
    int64_t ai;
    int64_t di;
    XDockWidget* base = plan->gap.m_dock;
    bool before = plan->gap.m_kind == XdlGap_Before ||
                  plan->gap.m_kind == XdlGap_CrossBefore;
    if (!self || !d || !plan || !base || base == d) return (int)XDockWidgetArea_NoDockWidgetArea;
    ai = xmw_dockIndex(self, base);
    if (ai < 0) return (int)XDockWidgetArea_NoDockWidgetArea;
    /* [dock-options 2026-11-28 双修] 动画武装提前到所有会触发重排的操作
     * **之前**：Qt 的 plug（qmainwindowlayout.cpp:2475/2501）把新布局当
     * 纯数据摆好、最后 applyState(newState, animate) 一次落位。此前武装
     * 放在末尾（原 ⑤），而 XWidget_setFloating/show 经宿主回链已各触发
     * 一次 m_dockAnimArm=0 的重排，把让位邻板几何**直贴**成终态 ⇒ 后续
     * 动画门比对「当前==目标」无差异可播、邻板几何已变（qt-align
     * dropCommitAnimatesOnlyWithAnimatedDocks :2054 红）。提前武装后所有
     * 提交期重排都走动画门：邻板起播条目起点=旧几何、几何不提前直贴；
     * 拖动面板 d 本就豁免（m_dockAnimSkip）。末尾单一收口不变。 */
    xmwDockAnimArmBegin(self, d);
    /* ① 登记回链 + 未登记先按计划区登记（登记先于脱浮，addDockWidget
     *    同款：脱浮那轮重排直接按新区域摆放）。 */
    XDockWidget_setHost(d, (XWidget*)self);
    di = xmw_dockIndex(self, d);
    if (di < 0) {
        XVector_push_back_1_base(self->m_docks, &d);
        XVector_push_back_1_base(self->m_dockAreas, &area);
        if (self->m_dockHeights)
            XVector_push_back_1_base(self->m_dockHeights, &heightVal);
    }
    if (d->m_floating) XDockWidget_setFloating(d, false);
    XWidget_setParent((XWidget*)d, (XWidget*)self, 0);
    XWidget_show((XWidget*)d);
    /* ② 遗留标签组摘除（finishDrop 旧契约：重复落位不按旧组隐藏）。 */
    xmw_dockGroupDetach(self, d);
    di = xmw_dockIndex(self, d);
    if (di < 0) {
        xmwDockAnimArmEnd(self); /* 提前武装的对称收口（失败路径不残留）。 */
        return (int)XDockWidgetArea_NoDockWidgetArea;
    }
    /* ③ 登记区改写 + 邻位重排（换区清跨向覆盖——槽位语义随区域翻转，
     *    addDockWidget 同款；计划尺寸走 keptSize）。 */
    *(int*)XVector_at_base(self->m_dockAreas, di) = area;
    if (self->m_dockHeights)
        *(int*)XVector_at_base(self->m_dockHeights, di) = 0;
    if (di != ai) {
        int64_t insertAt = before ? (di < ai ? ai - 1 : ai)
                                  : (di < ai ? ai : ai + 1);
        XVector_remove_base(self->m_docks, di, 1);
        XVector_remove_base(self->m_dockAreas, di, 1);
        if (self->m_dockHeights)
            XVector_remove_base(self->m_dockHeights, di, 1);
        XVector_insert_1_base(self->m_docks, insertAt, &d, 1);
        XVector_insert_1_base(self->m_dockAreas, insertAt, &area, 1);
        if (self->m_dockHeights)
            XVector_insert_1_base(self->m_dockHeights, insertAt, &heightVal,
                                  1);
    }
    /* ④ 树编辑 + gap 尺寸（Qt insertGap：gap_size=docked geometry，
     *    fit 首拍兑现 keptSize；预览探针同值 ⇒ 预览=落位）。 */
    if (!xdl_insertByPlan(self->m_dockTree, &plan->gap, d)) {
        /* 内核拒绝：登记已就位 ⇒ 下轮对账按登记序插回区根（分区退化）。 */
        XMW_TRACE("commitPlan: kernel rejected kind=%d", plan->gap.m_kind);
    }
    if (plan->gapValue > 0) d->m_keptSize = plan->gapValue;
    /* ⑤ 当帧收口动画重排（武装已在函数首提前——见上方 2026-11-28 双修
     *    注；本面板刚回嫁=豁免，让位邻板动画从旧几何起播）。 */
    xmw_layout(self);
    xmwDockAnimArmEnd(self);
    xmw_syncRepaintHost(self);
    return area;
}

/**
 * @brief      结束拖放：按当前落点把面板落位并隐藏指示器
 *             （XMainWindow_Protected.h 冻结契约的实现）。
 * @details    落点重算与 hoverDrop 同口径（xmw_dropPlanAt 全量计划）。
 *             落位分支（[dock-options 2026-11-28] Qt 口径）：
 *             - 计划落点（同向兄弟/跨向包格，AllowNestedDocks 消费）：
 *               xmw_commitPlanDrop 落位；
 *             - 页签化落点（All：命中项中带或 ForceTabbedDocks 强制）：
 *               基准=计划命中面板（Qt 负下标路径=该条目的 tabbed 子布
 *               局；命中项为组叶即入该组），无基准回退旧「首个可见已
 *               停靠面板」，仍无可编组面板回退分区落位（契约保留）；
 *             - 分区/条带落点：摘组 + XMainWindow_addDockWidget（其内
 *               部完成浮动面板重新停靠与重排；对标 Qt plug 的 gap 落位
 *               qmainwindowlayout.cpp:2475 与
 *               QMainWindowLayoutState::plug :1183）。
 *             落位提交路径统一武装 AnimatedDocks 落位动画（Qt plug 的
 *             widgetAnimator.animate :2501/2547 同门）；无落点时不改面
 *             板状态（重复调用安全，落位幂等）。
 * @param      self 目标主窗口；可为 NULL，NULL 时不执行操作。
 * @param      dock 拖动中的停靠面板（借用）。
 * @param      globalPos 释放点全局坐标。
 * @return     实际落位区域码（页签化返回基准面板当前区域）；未落位返
 *             回 XDockWidgetArea_NoDockWidgetArea。
 */
int XMainWindow_finishDrop(XMainWindow* self, XWidget* dock,
                           const XPoint* globalPos)
{
    XmwDropPlan plan;
    XDockWidget* d = (XDockWidget*)dock;
    XDockWidget* first = NULL;
    int area;
    int64_t i;
    int64_t n;
    if (!self || !dock) return (int)XDockWidgetArea_NoDockWidgetArea;
    area = xmw_dropPlanAt(self, d, globalPos, &plan, NULL, false);
    XMW_TRACE("finishDrop g=(%d,%d) area=%d kind=%d",
              globalPos ? globalPos->x : -1, globalPos ? globalPos->y : -1,
              area, plan.gap.m_kind);
    /* 对标 Qt plug 收尾：落位/无落点都收掉落点指示器（指示器保留复
     * 用，仅隐藏；qmainwindowlayout.cpp:2494 清 gapRect 后经
     * updateGapIndicator 的 hide 分支隐藏）。 */
        if (self->m_dropIndicator)
    {
        XRect old = XWidget_geometry(self->m_dropIndicator);
        bool wasVisible =
            XWidget_isVisible(self->m_dropIndicator) ? true : false;
        /* 【挂起遮挡 2026-11-04】同 hoverDrop hide 分支：旧位擦除被
         * collectOpaqueChildren 扣空 ⇒ 残留。 */
        XWidget_suspendDirtyOcclusion();
        XWidget_hide(self->m_dropIndicator);
        /* 同 hoverDrop：隐藏后当帧同步重合成指示器旧位（fbdev 无
         * 合成器，异步失效会让指示器像素残留到下一次 present）。 */
        if (wasVisible)
            xmw_syncRepaintIndicatorArea(self, &old);
        XWidget_resumeDirtyOcclusion();
    }
    self->m_dropAreaShown = 0;
    if (area == (int)XDockWidgetArea_NoDockWidgetArea)
        return area; /* 无落点：面板保持浮动态，不改状态 */
    if (area == (int)XDockWidgetArea_All) {
        /* 页签化落点：基准=计划命中面板（组叶=整组作块）。 */
        first = plan.gap.m_dock;
        if (first == d) first = NULL;
        if (!first) {
            /* 无计划基准（降级路径）：回退首个可见且非本 dock 的已停靠
             * 面板（旧口径；【浮动态排除 2026-11-07】浮动面板是独立顶
             * 层窗，编组会被 dockGroupSync 的"仅活动成员可见"隐藏——
             * Qt 同：tabifyDockWidget 只接受已 plug 回布局的面板）。 */
            if (self->m_docks) {
                n = XVector_size_base((const XContainer*)self->m_docks);
                for (i = 0; i < n; ++i) {
                    XDockWidget* cand =
                        XVector_At_Base(self->m_docks, i, XDockWidget*);
                    if (!cand || cand == d) continue;
                    if (XWidget_isHidden((XWidget*)cand)) continue;
                    if (cand->m_floating) continue;
                    first = cand;
                    break;
                }
            }
        }
        if (first) {
            /* 先脱浮挂回宿主（setFloating(false) 内部 setParent+回链
             * 重排），再按 tabifyDockWidget 语义编组（未登记面板在其
             * 内部按 first 区域补登记）。落位提交路径武装动画（本面板
             * 刚回嫁=豁免；组内可见性/几何切换动画推进）。 */
            XDockWidget_setFloating(d, false);
            xmwDockAnimArmBegin(self, d);
            XMainWindow_tabifyDockWidget(self, first, d);
            xmwDockAnimArmEnd(self);
            return XMainWindow_dockWidgetArea(self, (const XWidget*)first);
        }
        /* 无可编组面板：回退分区落位（登记区域无效时回退左区），保证
         * 释放点在宿主内必定落位、不悬空。 */
        area = XMainWindow_dockWidgetArea(self, dock);
        if (area != (int)XDockWidgetArea_Left &&
            area != (int)XDockWidgetArea_Right &&
            area != (int)XDockWidgetArea_Top &&
            area != (int)XDockWidgetArea_Bottom)
            area = (int)XDockWidgetArea_Left;
        plan.gap.m_kind = XdlGap_None;
        plan.fromStrip = true;
    }
    if (!plan.fromStrip &&
        (plan.gap.m_kind == XdlGap_Before || plan.gap.m_kind == XdlGap_After ||
         plan.gap.m_kind == XdlGap_CrossBefore ||
         plan.gap.m_kind == XdlGap_CrossAfter)) {
        int committed = xmw_commitPlanDrop(self, d, &plan);
        if (committed != (int)XDockWidgetArea_NoDockWidgetArea)
            return committed;
        /* 计划提交被拒（基准失效等）：退化为分区落位（保底落位）。 */
        plan.gap.m_kind = XdlGap_None;
        plan.fromStrip = true;
    }
    /* 先摘除遗留标签组：重复落位/换区落位时，面板若仍挂在旧组里，
     * dockGroupSync 的"仅活动面板可见"会按旧组关系隐藏面板（实测
     * 多次落位后面板凭空消失的根因）。 */
    xmw_dockGroupDetach(self, d);
    /* 分区落点：addDockWidget 内部完成浮动面板重新停靠 + 重排（落位
     * 提交路径武装动画；本面板刚回嫁=豁免）。 */
    xmwDockAnimArmBegin(self, d);
    XMainWindow_addDockWidget(self, area, dock);
    xmwDockAnimArmEnd(self);
    return area;
}

























/**
 * @brief      向主窗口发射带 int 载荷的信号（无连接时释放参数）。
 * @param      self 目标主窗口；NULL 时不发射。
 * @param      signal 信号标识。
 * @param      value int 载荷。
 * @return     无返回值。
 */
static void xmw_emitInt(XMainWindow* self, size_t signal, int value)
{
    XVarList* args;

    if (!self) return;
    args = XVarList_Create(XVar(int, value));
    if (!args) return;
    if (((XObject*)self)->m_signalSlot)
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    else
        XVarList_delete(args);
}

/**
 * @brief      向主窗口发射 XWidget* 载荷的信号（无连接时释放参数）。
 * @param      self 目标主窗口；NULL 时不发射。
 * @param      signal 信号标识。
 * @param      widget 控件载荷；可为 NULL。
 * @return     无返回值。
 */
static void xmw_emitWidget(XMainWindow* self, size_t signal,
                           XWidget* widget)
{
    XVarList* args;

    if (!self) return;
    args = XVarList_Create(XVar(XWidget*, widget));
    if (!args) return;
    if (((XObject*)self)->m_signalSlot)
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    else
        XVarList_delete(args);
}

void* XMainWindow_toolButtonStyleChanged_signal(XMainWindow* self,
                                                int toolButtonStyle)
{
    if (!self)
        return (void*)(size_t)XMainWindow_toolButtonStyleChanged_signal;
    xmw_emitInt(self, (size_t)XMainWindow_toolButtonStyleChanged_signal,
                toolButtonStyle);
    return (void*)(size_t)XMainWindow_toolButtonStyleChanged_signal;
}

void* XMainWindow_tabifiedDockWidgetActivated_signal(XMainWindow* self,
                                                     XWidget* dockWidget)
{
    if (self)
        self->m_activeTabifiedDock = dockWidget;
    if (!self)
        return (void*)(size_t)XMainWindow_tabifiedDockWidgetActivated_signal;
    xmw_emitWidget(self,
                   (size_t)XMainWindow_tabifiedDockWidgetActivated_signal,
                   dockWidget);
    return (void*)(size_t)XMainWindow_tabifiedDockWidgetActivated_signal;
}

void XMainWindow_setToolButtonStyle(XMainWindow* self, int toolButtonStyle)
{
    if (!self || self->m_toolButtonStyle == toolButtonStyle)
        return;
    self->m_toolButtonStyle = toolButtonStyle;
    /* 对标 qmainwindow.cpp:742/788：toolButtonStyleChanged 连接各工具栏
     * _q_updateToolButtonStyle——变化后对已登记工具栏下发（显式设置过
     * 按钮风格的工具栏不被覆盖，qtoolbar.cpp:98-105）。 */
#if XTOOLBAR_ON
    if (self->m_toolBars) {
        int64_t i;
        int64_t n =
            XVector_size_base((const XContainer*)self->m_toolBars);
        for (i = 0; i < n; ++i) {
            XToolBar* tb =
                XVector_At_Base(self->m_toolBars, i, XToolBar*);
            if (tb &&
                XClassGetVtable((XObject*)tb) == XToolBar_class_init())
                XToolBar_applyParentToolButtonStyle(tb, toolButtonStyle);
        }
    }
#endif /* XTOOLBAR_ON */
    xmw_emitInt(self, (size_t)XMainWindow_toolButtonStyleChanged_signal,
                toolButtonStyle);
}

int XMainWindow_toolButtonStyle(const XMainWindow* self)
{
    return self ? self->m_toolButtonStyle : (int)XToolButtonStyle_IconOnly;
}


















void* XMainWindow_iconSizeChanged_signal(XMainWindow* self, int width,
                                         int height)
{
    XVarList* args;

    if (!self) return (void*)(size_t)XMainWindow_iconSizeChanged_signal;
    args = XVarList_Create(XVar(int, width), XVar(int, height));
    if (args) {
        if (((XObject*)self)->m_signalSlot)
            XObject_emitSignal((XObject*)self,
                               (size_t)XMainWindow_iconSizeChanged_signal,
                               args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        else
            XVarList_delete(args);
    }
    return (void*)(size_t)XMainWindow_iconSizeChanged_signal;
}

/* ==================== Task 2.4：布局 API ==================== */

int XMainWindow_toolBarArea(const XMainWindow* self, const XWidget* toolbar)
{
    size_t i;
    size_t n;
    if (!self || !toolbar || !self->m_toolBars) return 0;
    n = XVector_size_base((const XContainer*)self->m_toolBars);
    for (i = 0; i < n; ++i) {
        XWidget* tb = XVector_At_Base(self->m_toolBars, (int64_t)i, XWidget*);
        if (tb == toolbar) {
            return XVector_At_Base(self->m_toolBarAreas, (int64_t)i, int);
        }
    }
    return 0;
}

int XMainWindow_dockWidgetArea(const XMainWindow* self, const XWidget* dock)
{
    size_t i;
    size_t n;
    if (!self || !dock || !self->m_docks) return 0;
    n = XVector_size_base((const XContainer*)self->m_docks);
    for (i = 0; i < n; ++i) {
        XWidget* d = XVector_At_Base(self->m_docks, (int64_t)i, XWidget*);
        if (d == dock) {
            return XVector_At_Base(self->m_dockAreas, (int64_t)i, int);
        }
    }
    return 0;
}

void XMainWindow_setDocumentMode(XMainWindow* self, bool enable)
{
    if (!self) return;
    self->m_documentMode = enable;
#if XTABBAR_ON
    /* 【P3-49 对标 qmainwindow.cpp:958-966】documentMode 经布局下发给
     * 每组真实页签条；新页签条在 xmw_tabBarsLayout 创建/复用时按当前
     * 值初始化（页签条的扁平/无基底绘制消费由 XTabBar 承载）。 */
    if (self->m_dockTabBars) {
        int64_t g;
        int64_t gn =
            XVector_size_base((const XContainer*)self->m_dockTabBars);
        for (g = 0; g < gn; ++g) {
            XTabBar* bar = XVector_At_Base(self->m_dockTabBars, g, XTabBar*);
            if (bar) XTabBar_setDocumentMode(bar, enable);
        }
    }
#endif
}
bool XMainWindow_documentMode(const XMainWindow* self)
{ return self ? self->m_documentMode : false; }

void XMainWindow_setAnimated(XMainWindow* self, bool enable)
{
    /* 【P0-87 对标 qmainwindow.cpp:854-866】animated 不是独立属性位：
     * isAnimated() = dockOptions & AnimatedDocks，setter 改写该位——
     * setDockOptions 与 setAnimated 读写同一位，不再互相背离。 */
    if (!self) return;
    if (enable)
        self->m_dockOptions |=
            (uint8_t)XMainWindowDockOption_AnimatedDocks;
    else
        self->m_dockOptions &=
            (uint8_t)~(uint8_t)XMainWindowDockOption_AnimatedDocks;
}
bool XMainWindow_isAnimated(const XMainWindow* self)
{
    return self
               ? (self->m_dockOptions &
                  (uint8_t)XMainWindowDockOption_AnimatedDocks) != 0
               : true;
}

void XMainWindow_setDockNestingEnabled(XMainWindow* self, bool enable)
{
    /* 【P0-88 对标 qmainwindow.cpp:890-902】dockNestingEnabled 同理：
     * isDockNestingEnabled() = dockOptions & AllowNestedDocks。 */
    if (!self) return;
    if (enable)
        self->m_dockOptions |=
            (uint8_t)XMainWindowDockOption_AllowNestedDocks;
    else
        self->m_dockOptions &=
            (uint8_t)~(uint8_t)XMainWindowDockOption_AllowNestedDocks;
}
bool XMainWindow_isDockNestingEnabled(const XMainWindow* self)
{
    return self
               ? (self->m_dockOptions &
                  (uint8_t)XMainWindowDockOption_AllowNestedDocks) != 0
               : false;
}

void XMainWindow_setUnifiedTitleAndToolBarOnMac(XMainWindow* self,
                                                bool enable)
{
#if defined(__APPLE__)
    if (self) self->m_unifiedTitleAndToolBarOnMac = enable;
#else
    /* 对齐 Qt 6.8：setter 整段在 `#ifdef Q_OS_MACOS` 内
     * （qmainwindow.cpp:1329-1354），非 macOS 编译期裁剪 ⇒ 不存值。
     * 〔2026-11-23 C2 撤销原「Linux 也维护存储位」的折中〕 */
    (void)self;
    (void)enable;
#endif
}

bool XMainWindow_isUnifiedTitleAndToolBarOnMac(const XMainWindow* self)
{
#if defined(__APPLE__)
    return self ? self->m_unifiedTitleAndToolBarOnMac : false;
#else
    /* 对齐 Qt 6.8：非 macOS 恒 false（qmainwindow.cpp:1356-1362
     * `return false;`）。 */
    (void)self;
    return false;
#endif
}

void XMainWindow_setTabPosition(XMainWindow* self, int areas, int position)
{
    /* 对标 Qt QMainWindow::setTabPosition(areas, position)：按区域掩码
     * 逐区写入（qmainwindowlayout.cpp:1803-1822 遍历四个 DockPosition）。
     * 下标序=左/右/顶/底（与 m_tabPositions[] 一致）。 */
    bool touched = false;
    if (!self) return;
    if (areas & (int)XDockWidgetArea_Left)  self->m_tabPositions[0] = (uint8_t)position;
    if (areas & (int)XDockWidgetArea_Right) self->m_tabPositions[1] = (uint8_t)position;
    if (areas & (int)XDockWidgetArea_Top)   self->m_tabPositions[2] = (uint8_t)position;
    if (areas & (int)XDockWidgetArea_Bottom)self->m_tabPositions[3] = (uint8_t)position;
#if XTABBAR_ON
    /* 对标 QMainWindowLayout::setTabPosition 末尾 updateTabBarShapes()
     * （qmainwindowlayout.cpp:1820/1828-1857）：按「新位置 × 主窗
     * TabShape」重解析每区已存在页签条的形状并下发；几何落位由
     * xmw_layout→xmw_tabBarsLayout 按同一位置完成（North/South 上下、
     * West/East 左右）。VerticalTabs 置位时 updateTabBarShapes 取
     * vertical[] 覆盖，新写入的存储位置**不改变**形状（公共
     * tabPosition() 仍返回存储值，见本函数末尾 getter）。 */
    if (self->m_dockTabBars && self->m_dockTabGroups) {
        int64_t g;
        int64_t gn =
            XVector_size_base((const XContainer*)self->m_dockTabBars);
        for (g = 0; g < gn; ++g) {
            XTabBar* bar;
            int ai = xmw_tabGroupAreaIndex(self, g);
            int pos;
            int shape;
            /* 只重解析掩码覆盖到的区（其余区位置未变）。 */
            if (ai < 0 || !(areas & xmw_dockAreaOfIndex(ai))) continue;
            bar = XVector_At_Base(self->m_dockTabBars, g, XTabBar*);
            if (!bar) continue;
            pos = xmw_effectiveTabPosition(self, ai);
            if (pos < 0 || pos > 3) pos = 0;
            shape = XTabBar_shapeFromTabShapePosition(
                (int)self->m_tabShape, pos);
            if (XTabBar_shape(bar) != shape)
                XTabBar_setShape(bar, shape);
            touched = true;
        }
    }
    if (touched) xmw_layout(self);
#else
    (void)touched;
#endif /* XTABBAR_ON */
}
int XMainWindow_tabPosition(const XMainWindow* self, int area)
{
    /* 对标 Qt QMainWindow::tabPosition(area)（qmainwindow.cpp:999-1003）：
     * 区域非法告警并返回 **South**；QMainWindowLayout 四区缺省亦 South
     * （qmainwindowlayout.cpp:2710-2712）。self 为 NULL 同口径返回 South。 */
    if (!self) return (int)XMW_TAB_POSITION_SOUTH;
    if (area == (int)XDockWidgetArea_Left)   return self->m_tabPositions[0];
    if (area == (int)XDockWidgetArea_Right)  return self->m_tabPositions[1];
    if (area == (int)XDockWidgetArea_Top)    return self->m_tabPositions[2];
    if (area == (int)XDockWidgetArea_Bottom) return self->m_tabPositions[3];
    /* Qt 经 checkDockWidgetArea 先 qWarning 再返回 South（qmainwindow.cpp:
     * 999-1003）；本仓此前静默（2026-11-26 S 批终审发现）。 */
    XPrintf("QMainWindow::tabPosition: invalid 'area' argument\n");
    return (int)XMW_TAB_POSITION_SOUTH;
}

void XMainWindow_setTabShape(XMainWindow* self, int shape)
{
    if (!self) return;
    self->m_tabShape = (uint8_t)shape;
#if XTABBAR_ON
    /* 【P3-50 对标 qmainwindow.cpp:979-987 + qmainwindowlayout.cpp:
     * 1828-1857 updateTabBarShapes】tabShape 不能直接作为 QTabBar::Shape
     * 下发（TabShape 只有 Rounded=0/Triangular=1 两个码）；必须与**每区
     * 当前 tabPosition** 经 XTabBar_shapeFromTabShapePosition 合成
     * QTabBar::Shape（Triangular + South ⇒ 5）后写入该区页签条。
     * 新页签条在 xmw_tabBarsLayout 创建/复用时按同口径初始化。 */
    if (self->m_dockTabBars && self->m_dockTabGroups) {
        int64_t g;
        int64_t gn =
            XVector_size_base((const XContainer*)self->m_dockTabBars);
        for (g = 0; g < gn; ++g) {
            XTabBar* bar = XVector_At_Base(self->m_dockTabBars, g, XTabBar*);
            int pos;
            int resolved;
            if (!bar) continue;
            pos = xmw_tabGroupPosition(self, g);
            resolved = XTabBar_shapeFromTabShapePosition(shape, pos);
            if (XTabBar_shape(bar) != resolved)
                XTabBar_setShape(bar, resolved);
        }
    }
#endif
}
int XMainWindow_tabShape(const XMainWindow* self)
{ return self ? self->m_tabShape : 0; }

void XMainWindow_setCorner(XMainWindow* self, int corner, int area)
{
    int shift;
    if (!self || corner < 0 || corner > 3) return;
    if (area < 0 || area > 0xF) return;
    /* 对标 Qt（qmainwindow.cpp:setCorner）：角位与区域组合非法即**忽略**
     * （Qt 告警后不改布局）：TopLeft 只接 Top/Left、TopRight 只接
     * Top/Right、BottomLeft 只接 Bottom/Left、BottomRight 只接
     * Bottom/Right。本框架角位码序与 Qt::Corner 一致（0=TopLeft、
     * 1=TopRight、2=BottomLeft、3=BottomRight）。 */
    {
        bool valid = false;
        switch (corner) {
        case 0: /* TopLeft */
            valid = (area == (int)XDockWidgetArea_Top ||
                     area == (int)XDockWidgetArea_Left);
            break;
        case 1: /* TopRight */
            valid = (area == (int)XDockWidgetArea_Top ||
                     area == (int)XDockWidgetArea_Right);
            break;
        case 2: /* BottomLeft */
            valid = (area == (int)XDockWidgetArea_Bottom ||
                     area == (int)XDockWidgetArea_Left);
            break;
        case 3: /* BottomRight */
            valid = (area == (int)XDockWidgetArea_Bottom ||
                     area == (int)XDockWidgetArea_Right);
            break;
        default:
            break;
        }
        if (!valid) return;
    }
    /* 每角 4bit 承载停靠区域码（0..0xF，可完整往返 setCorner/corner；
     * 旧实现按 1bit 置位，corner() 恒返回 0/1，偏离头文件“返回区域
     * 码”契约——如 Bottom=8 无法表示）。 */
    shift = corner * 4;
    /* 对标 QMainWindowLayout::setCorner（qmainwindowlayout.cpp:1679-
     * 1682）：同值早退（不触发重排）。 */
    if (((self->m_corner >> shift) & 0xF) == area) return;
    self->m_corner &= ~(0xF << shift);
    self->m_corner |= area << shift;
    /* 对标同函数 1683-1687：写入即 invalidate ⇒ 立即按新角归属重排四区
     * （本库 invalidate 的同步等价即 xmw_layout：区根裁剪 + 区内 fit）。 */
    xmw_layout(self);
}

int XMainWindow_corner(const XMainWindow* self, int corner)
{
    if (!self || corner < 0 || corner > 3) return 0;
    return (self->m_corner >> (corner * 4)) & 0xF;
}

void XMainWindow_addToolBarBreak(XMainWindow* self, int area)
{
    /* 布局中断：工具栏顺序数组中以「工具栏条目为空」记录断点（内部
     * 标记）；断点带所属区域（对标 Qt addToolBarBreak(area)：断点归属
     * 该区域，其后工具栏自该区起排）。
     * [工具栏断行 2026-12-03] 断行现在真改变几何（xmw_layout 按哨兵分
     * 行，见 xmw_toolBarRowAt），故登记后立即重排——对齐 Qt 同函数末尾
     * 的 `invalidate()`（qmainwindowlayout.cpp:1486-1494；本库 invalidate
     * 的同步等价即 xmw_layout，同 setCorner 口径）。断行追加在末尾时
     * 当前几何不变（Qt 追加的是空行，:812-815）。 */
    if (self && self->m_toolBarAreas) {
        int v = area;
        XWidget* dummy = NULL;
        if (self->m_toolBars)
            XVector_push_back_1_base(self->m_toolBars, &dummy);
        XVector_push_back_1_base(self->m_toolBarAreas, &v);
        xmw_layout(self);
    }
}

void XMainWindow_addToolBarBreak_2(XMainWindow* self)
{
    /* 对标 qmainwindow.h:114 的缺省实参 `area = Qt::TopToolBarArea`：
     * C 无默认参数，此重载即缺省值形态。 */
    XMainWindow_addToolBarBreak(self, (int)XDockWidgetArea_Top);
}

void XMainWindow_insertToolBarBreak(XMainWindow* self, XWidget* before)
{
    int64_t i;
    XWidget* dummy = NULL;
    int v = 0;
    if (!self || !before || !self->m_toolBars || !self->m_toolBarAreas)
        return;
    i = xmw_toolBarIndex(self, before);
    if (i < 0) return;                      /* 对齐 Qt：找不到基准即返回 */
    if (xmw_hasBreakBefore(self, i)) return; /* 其前已有断行 */
    if (i == 0) return;                     /* 首个登记项没有可断的行 */
    XVector_insert_1_base(self->m_toolBars, i, &dummy, 1);
    XVector_insert_1_base(self->m_toolBarAreas, i, &v, 1);
    xmw_layout(self);
}

void XMainWindow_removeToolBarBreak(XMainWindow* self, XWidget* before)
{
    int64_t i;
    if (!self || !before || !self->m_toolBars || !self->m_toolBarAreas)
        return;
    i = xmw_toolBarIndex(self, before);
    if (i < 0) return;
    if (!xmw_hasBreakBefore(self, i)) return; /* 其前没有断行 */
    XVector_remove_base(self->m_toolBars, i - 1, 1);
    XVector_remove_base(self->m_toolBarAreas, i - 1, 1);
    xmw_layout(self);
}

bool XMainWindow_toolBarBreak(const XMainWindow* self, const XWidget* toolbar)
{
    int64_t i = xmw_toolBarIndex(self, toolbar);
    if (i < 0) return false;
    return xmw_hasBreakBefore(self, i);
}

void XMainWindow_insertToolBar(XMainWindow* self, XWidget* before,
                               XWidget* toolbar)
{
    size_t i;
    size_t j;
    size_t n;
    int areaVal;
    if (!self || !toolbar || !self->m_toolBars) return;
    /* Qt 语义：insertToolBar 是移动——先移除旧登记避免重复。 */
    n = XVector_size_base((const XContainer*)self->m_toolBars);
    for (j = 0; j < n; ++j) {
        XWidget* tb = XVector_At_Base(self->m_toolBars, (int64_t)j, XWidget*);
        if (tb == toolbar) {
            XVector_remove_base(self->m_toolBars, (int64_t)j, 1);
            XVector_remove_base(self->m_toolBarAreas, (int64_t)j, 1);
            break;
        }
    }
    n = XVector_size_base((const XContainer*)self->m_toolBars);
    for (i = 0; i < n; ++i) {
        XWidget* tb = XVector_At_Base(self->m_toolBars, (int64_t)i, XWidget*);
        if (tb == before) break;
    }
    XWidget_setParent(toolbar, (XWidget*)self, 0);
    if (i < n) {
        areaVal = XVector_At_Base(self->m_toolBarAreas, (int64_t)i, int);
        XVector_insert_1_base(self->m_toolBars, (int64_t)i, &toolbar, 1);
        XVector_insert_1_base(self->m_toolBarAreas, (int64_t)i, &areaVal, 1);
    } else {
        areaVal = 4; /* RightToolBarArea */
        XVector_push_back_1_base(self->m_toolBars, &toolbar);
        XVector_push_back_1_base(self->m_toolBarAreas, &areaVal);
    }
    XWidget_show(toolbar);
    xmw_layout(self);
}

void XMainWindow_removeToolBar(XMainWindow* self, XWidget* toolbar)
{
    size_t i;
    size_t n;
    if (!self || !toolbar || !self->m_toolBars) return;
    n = XVector_size_base((const XContainer*)self->m_toolBars);
    for (i = 0; i < n; ++i) {
        XWidget* tb = XVector_At_Base(self->m_toolBars, (int64_t)i, XWidget*);
        if (tb == toolbar) {
            XVector_remove_base(self->m_toolBars, (int64_t)i, 1);
            XVector_remove_base(self->m_toolBarAreas, (int64_t)i, 1);
            XWidget_hide(toolbar);
            xmw_layout(self);
            return;
        }
    }
}

/* ==================== 布局状态序列化（对标 saveState/restoreState） ==================== */

/** @brief 快照魔数前缀（对标 Qt QMainWindowLayout 的 magic 码）。 */
#define XMW_STATE_MAGIC "XMWSTATE:"
/** @brief 停靠面板条目分隔符内的字段个数：区域:可见:浮动:跨向覆盖。
 *  @note v3（P0-50）：头部追加应用侧状态版本段 "XMWSTATE:3;<version>;"，
 *        restoreState 与入参比对（对标 Qt `stream >> v; if (v != version)
 *        return false;`）；v1/v2 老快照无该段，保持「不校验」向后兼容。
 *  @note v4（GAP-10 2026-11-24）：d 条目追加浮动几何四元组 + 有效位
 *        （源=XDockWidget m_undockedGeometry/m_undockedValid，对标 Qt
 *        saveState 持久化 QDockWidgetPrivate::undockedGeometry）；新增
 *        树形状段 n<区下标>:<表达式>;（GAP-10 restoreState 按段重建
 *        布局内核树——嵌套 CELL 与兄弟叶序）；saveState 侧落表
 *        m_savedEntries（placeholder 恢复，评审点①修订版）。 */
#define XMW_STATE_VERSION 4
/** @brief v4 树形状段单区表达式节点上限（嵌套深度×兄弟数的实际场景
 *         远低于此；超限解析失败返回 false，fail-closed）。 */
#define XMW_SHAPE_MAX 64
/** @brief saveState 侧落表重建条目上限（登记数超出为有界差异：超出
 *         部分照常回放、只是不落表；实际面板数远低于此）。 */
#define XMW_TABLE_MAX 128

/**
 * @brief      从快照游标扫描一个十进制整数。
 * @param      cursor 游标指针（扫描后前移）；不可为 NULL。
 * @param      out 解析结果输出；不可为 NULL。
 * @return     至少消费一位数字返回 true；否则返回 false。
 */
static bool xmw_scanInt(const char** cursor, int* out)
{
    const char* p = *cursor;
    int value = 0;
    bool negative = false;
    bool any = false;
    if (*p == '-') {
        negative = true;
        ++p;
    }
    while (*p >= '0' && *p <= '9') {
        value = value * 10 + (*p - '0');
        ++p;
        any = true;
    }
    *cursor = p;
    *out = negative ? -value : value;
    return any;
}

/**
 * @brief      匹配游标处的指定字符并前移。
 * @param      cursor 游标指针；不可为 NULL。
 * @param      ch 期望字符。
 * @return     匹配返回 true；否则游标不动并返回 false。
 */
static bool xmw_scanChar(const char** cursor, char ch)
{
    if (**cursor == ch) {
        ++*cursor;
        return true;
    }
    return false;
}

/** @brief 序列化一个树形状表达式（GAP-10 v4 n 段；递归）。
 * @details 普通叶 = i<登记下标>（组叶以代表面板下标编码——restore 后
 *          对账 G 步按成员叶原位合并出组叶）；嵌套格 = h<方向>,<子数>,
 *          <子表达式>…（数量前缀使逗号嵌套无歧义，递归下降解析）。
 * @param first 顶层首项标志（首项前不加逗号；格内子项恒带逗号）。 */
static void xmwSerializeShapeItem(XString* out, XMainWindow* self,
                                  const XDockAreaItem* item, bool* first)
{
    char buf[48];
    if (!out || !item) return;
    if (item->m_type == XDockAreaItemType_Cell) {
        int64_t i;
        int64_t n = item->m_children
                        ? XVector_size_base((const XContainer*)item->m_children)
                        : 0;
        XSnprintf(buf, sizeof(buf), "%sh%d,%lld", *first ? "" : ",",
                  item->m_orient, (long long)n);
        XString_append_utf8(out, buf);
        *first = false;
        for (i = 0; i < n; ++i)
            xmwSerializeShapeItem(
                out, self,
                XVector_At_Base(item->m_children, i, XDockAreaItem*), first);
        return;
    }
    {
        int64_t idx = item->m_dock ? xmw_dockIndex(self, item->m_dock) : -1;
        XSnprintf(buf, sizeof(buf), "%si%d", *first ? "" : ",", (int)idx);
        XString_append_utf8(out, buf);
        *first = false;
    }
}

/** @brief 解析一个树形状表达式到 preorder 平铺数组（GAP-10 v4 n 段）。
 * @details 普通叶 i<登记下标>：越界下标消费但不落节点（与 p/d 条目宽松
 *          口径一致）；嵌套格 h<方向>,<子数>,<子表达式>… 递归下降。 */
static bool xmwParseShapeExpr(const char** cursor, XdlShapeNode* nodes,
                              int* count, XMainWindow* self)
{
    if (**cursor == 'h') {
        int orient = 0;
        int childCount = 0;
        int k;
        ++*cursor;
        if (!xmw_scanInt(cursor, &orient) || !xmw_scanChar(cursor, ',') ||
            !xmw_scanInt(cursor, &childCount) || orient < 0 || orient > 1 ||
            childCount < 0 || *count + 1 + childCount > XMW_SHAPE_MAX)
            return false;
        nodes[*count].m_isCell = 1;
        nodes[*count].m_orient = orient;
        nodes[*count].m_dock = NULL;
        nodes[*count].m_childCount = childCount;
        ++*count;
        for (k = 0; k < childCount; ++k) {
            if (!xmw_scanChar(cursor, ',') ||
                !xmwParseShapeExpr(cursor, nodes, count, self))
                return false;
        }
        return true;
    }
    if (**cursor == 'i') {
        int idx = -1;
        XDockWidget* d = NULL;
        ++*cursor;
        if (!xmw_scanInt(cursor, &idx)) return false;
        if (self->m_docks && idx >= 0 &&
            idx < (int)XVector_size_base((const XContainer*)self->m_docks))
            d = XVector_At_Base(self->m_docks, (int64_t)idx, XDockWidget*);
        if (*count >= XMW_SHAPE_MAX) return false;
        if (d) {
            nodes[*count].m_isCell = 0;
            nodes[*count].m_orient = 0;
            nodes[*count].m_dock = d;
            nodes[*count].m_childCount = 0;
            ++*count;
        }
        return true;
    }
    return false;
}

XString* XMainWindow_saveState(XMainWindow* self, int version)
{
    XString* out;
    size_t i;
    size_t n;
    char buf[64];
    if (!self) return NULL;
    /* 应用侧状态版本（对标 Qt saveState(version)）：记入本窗，供后续
     * restoreState 比对陈旧存档；并随 v3 头部落盘（见 restoreState）。 */
    self->m_stateVersion = (uint16_t)version;
    out = XString_create();
    if (!out) return NULL;
    /* v3 头部：格式版本 + 应用侧版本两段（对标 Qt stream << magic
     * << version：restoreState 先读格式版本再读应用版本比对）。 */
    XSnprintf(buf, sizeof(buf), "XMWSTATE:%d;%d;", XMW_STATE_VERSION,
              version);
    XString_append_utf8(out, buf);
    /* 工具栏登记项：t<区域>;（断行哨兵区域为 0，按下标一一对应）。 */
    if (self->m_toolBars) {
        n = XVector_size_base((const XContainer*)self->m_toolBars);
        for (i = 0; i < n; ++i) {
            int area = XVector_At_Base(self->m_toolBarAreas, (int64_t)i, int);
            XSnprintf(buf, sizeof(buf), "t%d;", area);
            XString_append_utf8(out, buf);
        }
    }
    /* 四区几何：g<左列宽>,<右列宽>,<顶行高>,<底行高>; */
    XSnprintf(buf, sizeof(buf), "g%d,%d,%d,%d;",
              self->m_leftDockWidth, self->m_rightDockWidth,
              self->m_topDockHeight, self->m_bottomDockHeight);
    XString_append_utf8(out, buf);
    /* 停靠面板项（按登记顺序）：v2/v3 = d<区域>:<可见>:<浮动>:<跨向覆盖>;
     * v4 追加浮动几何四元组 + 有效位（GAP-10；源=XDockWidget
     * m_undockedGeometry/m_undockedValid，对标 Qt saveState 持久化
     * QDockWidgetPrivate::undockedGeometry，qdockwidget_p.h:88）。 */
    if (self->m_docks) {
        n = XVector_size_base((const XContainer*)self->m_docks);
        for (i = 0; i < n; ++i) {
            XDockWidget* d = XVector_At_Base(self->m_docks, (int64_t)i,
                                             XDockWidget*);
            int area = XVector_At_Base(self->m_dockAreas, (int64_t)i, int);
            int size = self->m_dockHeights
                           ? XVector_At_Base(self->m_dockHeights,
                                             (int64_t)i, int) : 0;
            if (XMW_STATE_VERSION >= 4) {
                XRect ug;
                int ugValid = 0;
                XRect_init(&ug, 0, 0, 0, 0);
                if (d) {
                    ug = d->m_undockedGeometry;
                    ugValid = d->m_undockedValid ? 1 : 0;
                }
                XSnprintf(buf, sizeof(buf),
                          "d%d:%d:%d:%d:%d,%d,%d,%d,%d;",
                          area,
                          (d && !XWidget_isHidden((XWidget*)d)) ? 1 : 0,
                          (d && d->m_floating) ? 1 : 0,
                          size,
                          ug.x, ug.y, ug.width, ug.height, ugValid);
            } else {
                XSnprintf(buf, sizeof(buf), "d%d:%d:%d:%d;",
                          area,
                          (d && !XWidget_isHidden((XWidget*)d)) ? 1 : 0,
                          (d && d->m_floating) ? 1 : 0,
                          size);
            }
            XString_append_utf8(out, buf);
        }
    }
    /* 标签组条目（v2 追加段；对标 QMainWindow::saveState 持久化
     * tabified groups）：p<成员数>:<下标0>,<下标1>,...; 下标为停靠面板
     * 登记顺序（与 d 条目同口径，restoreState 按下标回映射）。旧快照
     * 缺本段时 restoreState 解析为无组，格式向后兼容。 */
    if (self->m_dockTabGroups) {
        n = XVector_size_base((const XContainer*)self->m_dockTabGroups);
        for (i = 0; i < n; ++i) {
            XVector* group =
                XVector_At_Base(self->m_dockTabGroups, (int64_t)i, XVector*);
            int64_t j;
            int64_t m;
            bool valid = true;
            if (!group) continue;
            m = XVector_size_base((const XContainer*)group);
            /* 预校验：成员必须全部已登记（独占成员不成组，与既有判定
             * 同口径），避免写出口径混乱的残缺条目。 */
            if (m < 2) continue;
            for (j = 0; j < m; ++j) {
                XDockWidget* d =
                    XVector_At_Base(group, j, XDockWidget*);
                if (!d || xmw_dockIndex(self, d) < 0) {
                    valid = false;
                    break;
                }
            }
            if (!valid) continue;
            XSnprintf(buf, sizeof(buf), "p%d:", (int)m);
            XString_append_utf8(out, buf);
            for (j = 0; j < m; ++j) {
                XDockWidget* d = XVector_At_Base(group, j, XDockWidget*);
                XSnprintf(buf, sizeof(buf), "%s%d",
                          j > 0 ? "," : "",
                          (int)xmw_dockIndex(self, d));
                XString_append_utf8(out, buf);
            }
            XString_append_utf8(out, ";");
        }
    }
    /* 树形状段（v4 追加；GAP-10）：n<区下标>:<表达式>; 表达式=普通叶
     * i<登记下标>（组叶以代表面板下标编码——restore 后对账 G 步把组叶
     * 原位合并出）| 嵌套格 h<方向>,<子数>,<子表达式>…（区根 CELL 本身
     * 不编码，方向随区固定，只编码子序列；子序列为空的区不写段）。 */
    if (self->m_dockTree) {
        int a;
        for (a = 0; a < 4; ++a) {
            XDockAreaItem* root = self->m_dockTree->m_areas[a];
            int64_t cn =
                root && root->m_children
                    ? XVector_size_base((const XContainer*)root->m_children)
                    : 0;
            bool first = true;
            int64_t k;
            if (cn <= 0) continue;
            XSnprintf(buf, sizeof(buf), "n%d:", a);
            XString_append_utf8(out, buf);
            for (k = 0; k < cn; ++k)
                xmwSerializeShapeItem(
                    out, self,
                    XVector_At_Base(root->m_children, k, XDockAreaItem*),
                    &first);
            XString_append_utf8(out, ";");
        }
    }
    /* [GAP-10 评审点①修订版] saveState 侧落表：按当前登记+快照口径写
     * m_savedEntries（visible/floating/cross=槽位/topLevelRect=undocked
     * 系）。removeDockWidget 不销毁面板 ⇒ 摘登记后面板指针仍有效，
     * placeholder 恢复（saveState→removeDockWidget→restoreDockWidget）
     * 依赖本表；restoreState 成功后按快照口径重建（v1..v3 老快照
     * topLevel 置 invalid）。 */
    if (self->m_savedEntries) {
        XVector_clear_base(self->m_savedEntries);
        if (self->m_docks) {
            n = XVector_size_base((const XContainer*)self->m_docks);
            for (i = 0; i < n; ++i) {
                XDockWidget* d = XVector_At_Base(self->m_docks, (int64_t)i,
                                                 XDockWidget*);
                XmwSavedDockEntry e;
                XMemset(&e, 0, sizeof(e));
                e.m_dock = d;
                e.m_area = XVector_At_Base(self->m_dockAreas, (int64_t)i,
                                           int);
                e.m_visible = (d && !XWidget_isHidden((XWidget*)d));
                e.m_floating = (d && d->m_floating);
                e.m_cross = self->m_dockHeights
                                ? XVector_At_Base(self->m_dockHeights,
                                                  (int64_t)i, int)
                                : 0;
                if (d) {
                    e.m_topLevelRect = d->m_undockedGeometry;
                    e.m_topLevelValid = d->m_undockedValid ? true : false;
                }
                XVector_push_back_1_base(self->m_savedEntries, &e);
            }
        }
    }
    return out;
}

bool XMainWindow_restoreState(XMainWindow* self, const XString* state,
                              int version)
{
    const char* p;
    int fmtVersion = 0;
    int toolBarIdx = 0;
    int dockIdx = 0;
    /* [GAP-10] v4 缓冲：树形状（按区）与侧表条目——全部解析成功后才
     * 应用/落表（解析失败半途 return false 不动形状与表）。 */
    XdlShapeNode shapeBuf[4][XMW_SHAPE_MAX];
    int shapeCount[4] = {0, 0, 0, 0};
    XmwSavedDockEntry tableBuf[XMW_TABLE_MAX];
    int tableCount = 0;
    if (!state) {
        /* 对齐 Qt qmainwindow.cpp:1232-1233：`if (state.isEmpty())
         * return false;`——空快照（本库以 NULL 表达）不写应用侧版本、
         * 不动布局，直接失败。（旧口径「NULL=重置、返回 true」与 Qt
         * 不符，且与本仓 XSplitter_restoreState / XFileDialog_restoreState
         * 的空入参口径不一致。） */
        return false;
    }
    if (!self) return false;
    p = XString_toUtf8(state);
    if (!p) return false;
    if (XStrncmp(p, XMW_STATE_MAGIC, sizeof(XMW_STATE_MAGIC) - 1) != 0)
        return false; /* 对齐 Qt：快照不识别返回 false */
    p += sizeof(XMW_STATE_MAGIC) - 1;
    if (!xmw_scanInt(&p, &fmtVersion) || !xmw_scanChar(&p, ';'))
        return false;
    if (fmtVersion < 1 || fmtVersion > XMW_STATE_VERSION) return false;
    /* 【P0-50 对标 qmainwindow.cpp:1230-1244】v3 起快照头部携带应用侧
     * 状态版本，与入参比对：不符即布局不变、返回 false（Qt 文档明写
     * 版本不符时布局保持不变）。v1/v2 老快照无该段 ⇒ 保持现行「不校验」
     * 向后兼容（老存档不校验为任务裁定口径）。 */
    if (fmtVersion >= 3) {
        int stateVersion = 0;
        if (!xmw_scanInt(&p, &stateVersion) || !xmw_scanChar(&p, ';'))
            return false;
        if (stateVersion != version) return false;
    }
    /* 校验通过才记录应用侧版本（失败路径布局不变，Qt 同）。 */
    self->m_stateVersion = (uint16_t)version;
    /* [GroupedDragging 组浮窗容器 2026-12-06 SP-08b] 快照不含浮窗组段
     * （X 最小等价不持久化组窗，Qt 的 FloatingDockWidgetTabMarker
     * :1224-1232 未实作——登记有界差异）：回放前把容器成员全部归还主
     * 窗父链、容器自毁，防回放按容器坐标改写几何（restoreState 重建
     * 整个布局，Qt :2985-3005 同口径整树复位）。 */
    if (self->m_dockFloatGroups) {
        int64_t gi;
        int64_t gn = XVector_size_base(
            (const XContainer*)self->m_dockFloatGroups);
        for (gi = 0; gi < gn; ++gi) {
            XWidget** winSlot = (XWidget**)XVector_at_base(
                self->m_dockFloatGroups, gi);
            if (winSlot && *winSlot) {
                const XVector* kids =
                    XObject_children((const XObject*)*winSlot);
                int64_t k;
                int64_t kn = kids ? XVector_size_base(
                    (const XContainer*)kids) : 0;
                for (k = 0; k < kn; ++k) {
                    XWidget* kid = XVector_At_Base(kids, k, XWidget*);
                    if (kid) XWidget_setParent(kid, (XWidget*)self, 0);
                }
                XClassDelete((XClass*)*winSlot);
                *winSlot = NULL;
            }
        }
        XVector_clear_base((XContainer*)self->m_dockFloatGroups);
    }
    /* 对标 Qt restoreState 重建整个布局：编组先全部解散后按快照重建。
     * 旧快照（v1 或缺 p 段的 v2）没有组条目时即恢复为无组（任务裁定：
     * 旧快照缺段 = 无组），组结构只记录成组关系，不影响面板显隐。 */
    if (self->m_dockTabGroups) {
        int64_t g;
        int64_t gn =
            XVector_size_base((const XContainer*)self->m_dockTabGroups);
        for (g = 0; g < gn; ++g) {
            XVector* group =
                XVector_At_Base(self->m_dockTabGroups, g, XVector*);
            if (group) XClassDelete(group);
        }
        XVector_clear_base(self->m_dockTabGroups);
    }
    self->m_activeTabifiedDock = NULL;
    for (;;) {
        char tag = *p;
        if (tag == '\0') break;
        if (tag == 't') {
            /* 工具栏区域：按下标回放到登记表（含断行哨兵）。 */
            int area;
            ++p;
            if (!xmw_scanInt(&p, &area) || !xmw_scanChar(&p, ';'))
                return false;
            if (self->m_toolBars && self->m_toolBarAreas &&
                toolBarIdx < (int)XVector_size_base(
                                 (const XContainer*)self->m_toolBars)) {
                *(int*)XVector_at_base(self->m_toolBarAreas,
                                       (int64_t)toolBarIdx) = area;
            }
            ++toolBarIdx;
        } else if (tag == 'g' && fmtVersion >= 2) {
            /* 四区几何尺寸。 */
            int l, r, t, b;
            ++p;
            if (!xmw_scanInt(&p, &l) || !xmw_scanChar(&p, ',') ||
                !xmw_scanInt(&p, &r) || !xmw_scanChar(&p, ',') ||
                !xmw_scanInt(&p, &t) || !xmw_scanChar(&p, ',') ||
                !xmw_scanInt(&p, &b) || !xmw_scanChar(&p, ';'))
                return false;
            if (l > 0) self->m_leftDockWidth = l;
            if (r > 0) self->m_rightDockWidth = r;
            if (t > 0) self->m_topDockHeight = t;
            if (b > 0) self->m_bottomDockHeight = b;
        } else if (tag == 'd' && fmtVersion >= 2) {
            /* 停靠面板：区域/显隐/浮动/跨向覆盖，按登记顺序回放；v4 追
             * 加浮动几何四元组+有效位（GAP-10）。 */
            int area, visible, floating, size;
            int tx = 0, ty = 0, tw = 0, th = 0, tv = 0;
            ++p;
            if (!xmw_scanInt(&p, &area) || !xmw_scanChar(&p, ':') ||
                !xmw_scanInt(&p, &visible) || !xmw_scanChar(&p, ':') ||
                !xmw_scanInt(&p, &floating) || !xmw_scanChar(&p, ':') ||
                !xmw_scanInt(&p, &size))
                return false;
            if (fmtVersion >= 4) {
                if (!xmw_scanChar(&p, ':') || !xmw_scanInt(&p, &tx) ||
                    !xmw_scanChar(&p, ',') || !xmw_scanInt(&p, &ty) ||
                    !xmw_scanChar(&p, ',') || !xmw_scanInt(&p, &tw) ||
                    !xmw_scanChar(&p, ',') || !xmw_scanInt(&p, &th) ||
                    !xmw_scanChar(&p, ',') || !xmw_scanInt(&p, &tv))
                    return false;
            }
            if (!xmw_scanChar(&p, ';'))
                return false;
            if (self->m_docks &&
                dockIdx < (int)XVector_size_base(
                              (const XContainer*)self->m_docks)) {
                XDockWidget* d = XVector_At_Base(self->m_docks,
                                                 (int64_t)dockIdx,
                                                 XDockWidget*);
                if (d) {
                    *(int*)XVector_at_base(self->m_dockAreas,
                                           (int64_t)dockIdx) = area;
                    if (self->m_dockHeights)
                        *(int*)XVector_at_base(self->m_dockHeights,
                                               (int64_t)dockIdx) = size;
                    /* 快照槽位为真值源：清保留尺寸（否则 restore 前的
                     * 隐藏-复现 keptSize 会盖过回放的跨向覆盖）。 */
                    d->m_keptSize = 0;
                    if (d->m_floating != (floating != 0))
                        XDockWidget_setFloating(d, floating != 0);
                    XWidget_setVisible((XWidget*)d, visible != 0);
                }
                /* [GAP-10 评审点①] 侧表缓冲（成功后统一落表）；登记数
                 * 超出 XMW_TABLE_MAX 为有界差异（回放照常、不落表）。 */
                if (d && tableCount < XMW_TABLE_MAX) {
                    XmwSavedDockEntry* e = &tableBuf[tableCount];
                    XMemset(e, 0, sizeof(*e));
                    e->m_dock = d;
                    e->m_area = area;
                    e->m_visible = (visible != 0);
                    e->m_floating = (floating != 0);
                    e->m_cross = size;
                    e->m_topLevelRect.x = tx;
                    e->m_topLevelRect.y = ty;
                    e->m_topLevelRect.width = tw;
                    e->m_topLevelRect.height = th;
                    e->m_topLevelValid = (fmtVersion >= 4 && tv != 0);
                    ++tableCount;
                }
            }
            ++dockIdx;
        } else if (tag == 'n' && fmtVersion >= 4) {
            /* 树形状段（GAP-10 v4）：n<区下标>:<表达式>[,<表达式>]*;
             * 解析成功缓冲、循环结束后整树应用（组叶由其后 fit 的对账
             * G 步按成员叶原位合并）。 */
            int areaIdx = -1;
            ++p;
            if (!xmw_scanInt(&p, &areaIdx) || !xmw_scanChar(&p, ':') ||
                areaIdx < 0 || areaIdx > 3)
                return false;
            for (;;) {
                if (!xmwParseShapeExpr(&p, shapeBuf[areaIdx],
                                       &shapeCount[areaIdx], self))
                    return false;
                if (xmw_scanChar(&p, ';')) break;
                if (!xmw_scanChar(&p, ',')) return false;
            }
        } else if (tag == 'p' && fmtVersion >= 2) {
            /* 标签组：p<成员数>:<下标0>,<下标1>,...;（v2 追加段；对标
             * restoreState 还原 tabified groups）。按下标取回面板后依次
             * 编组——首成员建组，其余成员逐个挂入（复用 tabify 的内部
             * 编组助手，不发射激活信号、不改显隐，显隐由 d 条目回放）。 */
            int count = 0;
            int k = 0;
            XDockWidget* first = NULL;
            ++p;
            if (!xmw_scanInt(&p, &count) || !xmw_scanChar(&p, ':') ||
                count < 0)
                return false;
            for (k = 0; k < count; ++k) {
                int idx = 0;
                XDockWidget* d = NULL;
                if (!xmw_scanInt(&p, &idx))
                    return false;
                if (k + 1 < count && !xmw_scanChar(&p, ','))
                    return false;
                if (self->m_docks && idx >= 0 &&
                    idx < (int)XVector_size_base(
                              (const XContainer*)self->m_docks)) {
                    d = XVector_At_Base(self->m_docks, (int64_t)idx,
                                        XDockWidget*);
                }
                if (!d) continue; /* 越界下标跳过（与 d 条目宽松口径一致） */
                if (!first)
                    first = d;
                else
                    xmw_dockGroupAttach(self, first, d);
            }
            if (!xmw_scanChar(&p, ';'))
                return false;
        } else {
            return false; /* 未知条目：快照损坏（对齐 Qt 返回 false） */
        }
    }
    /* 标签组活动面板回放：每组取快照显隐下首个未隐藏成员为活动标签
     * （d 条目已按"活动标签可见、其余隐藏"回放，此处据此还原各组的
     * 当前标签语义），并记入 m_activeTabifiedDock（最后一组胜出，与
     * tabifyDockWidget 的"最近激活"语义一致）。 */
    if (self->m_dockTabGroups) {
        int64_t g;
        int64_t gn =
            XVector_size_base((const XContainer*)self->m_dockTabGroups);
        for (g = 0; g < gn; ++g) {
            XVector* group =
                XVector_At_Base(self->m_dockTabGroups, g, XVector*);
            int64_t j;
            int64_t m;
            XDockWidget* active = NULL;
            if (!group) continue;
            m = XVector_size_base((const XContainer*)group);
            for (j = 0; j < m; ++j) {
                XDockWidget* d = XVector_At_Base(group, j, XDockWidget*);
                if (d && !XWidget_isHidden((XWidget*)d)) {
                    active = d;
                    break;
                }
            }
            if (!active && m > 0)
                active = XVector_At_Base(group, 0, XDockWidget*);
            self->m_activeTabifiedDock = (XWidget*)active;
        }
    }
    /* [GAP-10 v4] 按 n 段重建树形状（先于重排；组叶不在形状里——n 段
     * 以组首成员普通叶编码，随后 fit 的对账 G 步把组叶**原位**合并进
     * 嵌套位置并把成员叶深度吸收）。v1..v3 无 n 段：树由对账按登记
     * 重建（既有行为不变）。 */
    if (self->m_dockTree) {
        int a;
        for (a = 0; a < 4; ++a)
            if (shapeCount[a] > 0)
                xdl_applyShape(self->m_dockTree, a, shapeBuf[a],
                               shapeCount[a]);
    }
    /* [GAP-10 评审点①] 按快照口径重建 saveState 侧落表（成功才落；
     * v1..v3 老快照无 topLevel 系 ⇒ 置 invalid、矩形零）。⇒「先
     * restoreState 后 addDockWidget/restoreDockWidget」的 Qt 场景同样
     * 有表可用。 */
    if (self->m_savedEntries) {
        int k;
        XVector_clear_base(self->m_savedEntries);
        for (k = 0; k < tableCount; ++k)
            XVector_push_back_1_base(self->m_savedEntries, &tableBuf[k]);
    }
    xmw_layout(self);
    return true;
}

#endif /* XWIDGET_ON && XMAINWINDOW_ON */

#endif /* XGUI_ON */
