/******************************************************************************
 * @file       XDockAreaLayout.h
 * @brief      停靠区布局内核（Qt QDockAreaLayout 的 C 等价物，GAP 系列共
 *             同内核；2026-11-24 GAP-08 起步）。
 * @details    职责边界（与 XMainWindow 的分工）：
 *             - 区根矩形（四区的外框：列宽/行高/CSD 让位）仍由
 *               XMainWindow.c xmw_layout 按既有口径计算——内核只接管
 *               区**内部**的分割（fit 单实现，对标
 *               QDockAreaLayoutInfo::fitItems，qdockarealayout.cpp:
 *               576-611）；
 *             - 树模型：树叶只有两种——普通叶（单面板）与**组叶**
 *               （tabbed=true，代表 m_dockTabGroups 的一个整组，组叶
 *               成员=组向量首成员）；嵌套 CELL 沿 orient 再分割，
 *               兄弟间引入 sep 分隔条（区根恒 sep=0，平铺几何零漂移）；
 *             - 对账（reconcile）：树只是登记表（m_docks/m_dockAreas/
 *               m_dockTabGroups）的投影——每次 fit 前按登记对账重建/
 *               修剪，违反者按登记序插回区根，树中叶的面板已摘登记则
 *               摘叶并折叠单子 CELL，组叶的组解散则降级普通叶；
 *             - 探针（probe）只读模式：落点预览与真实落位同一把尺
 *               （XmwDockProbe 从 XMainWindow.c 迁入，语义逐条保留：
 *               探针面板按假想区域参与并豁免浮动/隐藏位、跨向取槽位
 *               不取保留尺寸、不写几何不消费 keptSize 不清 dirty）。
 *             平铺退化 = 数学恒等：无嵌套 CELL 时树=区根直挂 N 普通叶、
 *             sep=0，fit 分配公式与原 xmw_layoutDockColumn/Row 逐条相同
 *             （固定值优先/总量超限按比例压缩/自动项均分/末位吃整数余
 *             量/保留尺寸一次性兑现）⇒ 既有几何锁零改动保绿。
 * @note       内部模块：仅 XMainWindow.c 与框架回归测试（白盒驱动内核
 *             树编辑，GAP-09 公共接线落地前）包含本头。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XDOCKAREALAYOUT_H
#define XDOCKAREALAYOUT_H

#if XGUI_ON

#include "XGuiConfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#if XWIDGET_ON && XMAINWINDOW_ON && XDOCKWIDGET_ON

#include <stdbool.h>

#include "XMainWindow.h"
#include "XDockWidget.h"

/** @brief 嵌套 CELL 兄弟间分隔厚度缺省值（像素；对标 Qt
 *         QDockAreaLayout::separatorSize 的 4，qdockarealayout.cpp）。
 * @note   仅嵌套 CELL 内引入：区根兄弟间恒 0（平铺几何与既有逐位一致）。 */
#define XDL_SEP_DEFAULT 4

/** @brief 布局树条目类型。 */
typedef enum XDockAreaItemType
{
    XDockAreaItemType_Dock = 0, /**< 普通叶：单面板（m_dock 有效）。 */
    XDockAreaItemType_Cell = 1  /**< 嵌套格：children 沿 m_orient 再分割。 */
} XDockAreaItemType;

/** @brief 布局方向（0=Horizontal 横排 / 1=Vertical 纵排；Qt::Orientation
 *         1/2 经 xdlOrientOf 归一化为本枚举序）。 */
#define XDL_HORIZONTAL 0
#define XDL_VERTICAL 1

/** @brief 布局树条目（区根与嵌套格/叶统一建模）。 */
typedef struct XDockAreaItem
{
    int m_type;          /**< XDockAreaItemType。 */
    int m_orient;        /**< CELL：XDL_HORIZONTAL/XDL_VERTICAL；区根固定
                          *   Left/Right=Vertical、Top/Bottom=Horizontal
                          *   （同 xmw_layout 的列/行口径）。 */
    XDockWidget* m_dock; /**< 叶：面板借用指针；组叶时=所代表组的组向量
                          *   首成员（xmw_dockGroupAttach 建组顺序）。 */
    bool m_tabbed;       /**< 叶：true=组叶（代表 m_dockTabGroups 的一个
                          *   整组，组内其余成员不进树）。 */
    XVector* m_children; /**< CELL：子项数组（元素 XDockAreaItem*，本条目
                          *   拥有，折叠/析构时逐项 XFree 回收；区根 CELL
                          *   由 XDockAreaLayout 拥有）。 */
    XRect m_rect;        /**< fit 输出矩形（参与条目才有效；宿主客户区
                          *   坐标）。 */
} XDockAreaItem;

/** @brief 停靠区布局内核（XMainWindow.m_dockTree 持有，init 创建）。 */
struct XDockAreaLayout
{
    XMainWindow* m_host;       /**< 宿主主窗口（借用；参与判定读宿主的
                                *   登记表/标签组/覆盖槽位）。 */
    XDockAreaItem* m_areas[4]; /**< 区根 CELL（下标序 Left/Right/Top/
                                *   Bottom，同 xmw_dockAreaIndex）。 */
    int m_sep;                 /**< 嵌套 CELL 兄弟间分隔厚度（像素，缺省
                                *   XDL_SEP_DEFAULT；区根恒 0）。 */
    bool m_dirty;              /**< 树被 mutate 后置位；真实 fit 收口清零
                                *   （探针只读不清）。 */
};

/** @brief saveState 侧落表条目（GAP-10 消费；值结构体，平行登记进
 *         XMainWindow.m_savedEntries，与本轮 GAP-08 无行为交互）。 */
typedef struct XmwSavedDockEntry
{
    XDockWidget* m_dock;       /**< 面板借用指针。 */
    int m_area;                /**< 登记区域码。 */
    bool m_visible;            /**< 保存时显式显示（Qt restoreState 恢复
                                *   显隐口径的显隐位）。 */
    bool m_floating;           /**< 保存时浮动态。 */
    int m_cross;               /**< 跨向覆盖槽位值（0=均分）。 */
    XRect m_topLevelRect;      /**< 浮动态几何（m_undockedGeometry 口径）。 */
    bool m_topLevelValid;      /**< m_undockedValid 口径。 */
} XmwSavedDockEntry;

/** @brief 布局探针（落点预览专用，自 XMainWindow.c 迁入；语义不变）。
 * @details 落点预览与真实落位必须同一把尺（「预停靠位置≠实际落位」的
 *          根修，2026-11-02）：把「拖动中的面板」按假想区域参与一次
 *          **只读**布局计算，得到它落位后将占据的矩形。
 *          [dock-options 2026-11-28] 增补嵌套插入计划槽位（Qt gapIndex
 *          口径，qdockarealayout.cpp:753-846）：m_planCell 非 NULL 时，
 *          合成探针 slot 按**计划位置**（该 CELL 的 m_planIndex 处）参
 *          与（而非区根按登记序）；页签化计划（XdlGap_Tab）不模拟——
 *          预览矩形直接取命中条目矩形（落位后组叶矩形即面板矩形）。 */
typedef struct XmwDockProbe
{
    const XDockWidget* m_dock; /**< 拖动中的面板（假想落位于 m_area）。 */
    int m_area;                /**< 假想落位区域码（XDockWidgetArea）。 */
    XRect m_rect;              /**< 输出：假想落位矩形（宿主客户区坐标）。 */
    bool m_found;              /**< 输出：模拟中是否命中该面板。 */
    XDockAreaItem* m_planCell; /**< 非 NULL：按计划插入位置参与（该 CELL
                                *   的 m_planIndex 处插合成探针 slot）。 */
    int m_planIndex;           /**< 计划插入子下标（Before 折算后的位置）。 */
    int m_planSize;            /**< 计划槽位尺寸（Qt insertGap 的 gap_size：
                                *   面板浮动跨向尺寸夹取后的值；<=0=自动均
                                *   分。提交侧以 keptSize 写同值——预览=落
                                *   位同源）。 */
} XmwDockProbe;

/* ==================== 生命周期 ==================== */

/** @brief 初始化布局内核：建四区根 CELL（区根 orient 固定
 *         Left/Right=Vertical、Top/Bottom=Horizontal）。
 * @param l 内核对象（调用方拥有存储，通常为 XMainWindow.m_dockTree）。
 * @param host 宿主主窗口（借用）。
 */
void xdl_init(XDockAreaLayout* l, XMainWindow* host);

/** @brief 递归释放全部条目（XMainWindow_deinit 析构期调用；不释放内核
 *         对象本身的存储——其为宿主结构体字段/宿主同寿命分配）。 */
void xdl_deinit(XDockAreaLayout* l);

/* ==================== 对账与布局 ==================== */

/** @brief 按宿主登记表对账树（fit 前自动调用；亦可显式调用）。
 * @details 不变式：登记面板对账通过 = 是某普通叶 ∨ 是某组叶所代表组的
 *          成员。违反者按登记序插回区根（保持既有叶序）；树中叶的面板
 *          已摘登记 ⇒ 摘叶并折叠单子 CELL；组叶的组已解散（或代表面板
 *          不再是组首成员）⇒ 降级为普通叶原位；面板换区 ⇒ 摘旧叶、按
 *          登记序插入新区根。改动置 m_dirty。 */
void xdl_reconcile(XDockAreaLayout* l);

/** @brief 全量布局（对标 QDockAreaLayoutInfo::fitItems 的 X 等价）。
 * @details rootRects 按区根下标（0=Left/1=Right/2=Top/3=Bottom）给定四
 *          区外框（xmw_layout 现口径算得）；内核只接管区内部分割。处理
 *          序与原 xmw_layout 逐区调用序一致（Top→Bottom→Left→Right）。
 *          真实模式（probe==NULL）写面板几何并一次性兑现保留尺寸、收口
 *          清 m_dirty；探针模式只读（不写几何、不消费保留尺寸、不清
 *          dirty），仅回填探针面板假想落位矩形。
 *          [dock-options 2026-11-28 双修] 计划探针（probe->m_planCell 非
 *          NULL）跳过对账：树里插着 xdl_planPeek 的合成叶（面板未登记），
 *          再对账会把它当死叶释放、与 xdl_planPeekUndo 构成 double free；
 *          xdl_planPeek 已在插叶前对账，peek/undo 之间树形状不得再动。
 * @param l 内核对象。
 * @param rootRects 四区根矩形数组（宿主客户区坐标）。
 * @param probe 布局探针；NULL=真实布局。
 */
void xdl_fit(XDockAreaLayout* l, const XRect rootRects[4],
             XmwDockProbe* probe);

/* ==================== 分隔条查询（GAP-08） ==================== */

/** @brief 查询 (x,y) 是否落在嵌套 CELL 兄弟间分隔矩形内（GAP-08，按值返回）。
 * @details 递归区内 CELL：参与兄弟成对扫描，相邻矩形间 sep 间隙即分隔
 *          矩形（横跨 CELL 跨向全长）；任一侧为组叶（tabbed）⇒ 跳过该
 *          对——页签化区返回空（Qt 页签化面板间无可拖分隔条口径）。区
 *          根恒 sep=0，不产生分隔矩形（区根邻边的边界带由
 *          XMainWindow_isSeparator 按既有 ±2px 口径自管）。
 * @param l 内核对象；可为 NULL（返回零矩形）。
 * @param x 宿主客户区坐标 x。
 * @param y 宿主客户区坐标 y。
 * @return 命中时返回分隔矩形；未命中/参数无效返回**零矩形** ⇒ 调用方以
 *         `!XRect_isNull(&r)` 判命中（命中矩形必有一轴 > 0：命中判定要求
 *         x/y 严格落在矩形内，零尺寸矩形不可能命中）。
 * @note [按值返回 2026-11-25] 原 `bool(l,x,y,XRect* out)` 出参入口已删除
 *       （原 out 可为 NULL 仅作命中测试，现丢弃返回值即可）。
 */
XRect xdl_separatorRectAt(const XDockAreaLayout* l, int x, int y);

/** @brief 分隔条命中并定位拖动路径（GAP-09 鼠标拖动挂点，按值返回矩形）。
 * @details 与 xdl_separatorRectAt 同一命中判定，另回传**包含该分隔条
 *          的 CELL** 与**分隔条两侧条目在其 children 中的真实子下标**
 *          （中间可能隔非参与的隐藏叶，故左右/上下各一个下标）——拖
 *          动过程按 (cell,indexA,indexB) 定位兄弟对写槽位差。
 * @param outCell 命中时输出所在 CELL（借用；可为 NULL）。
 * @param outIndexA 命中时输出左/上条目子下标（可为 NULL）。
 * @param outIndexB 命中时输出右/下条目子下标（可为 NULL）。
 * @return 命中时返回分隔矩形；未命中返回零矩形（判据同
 *         xdl_separatorRectAt）。`outCell/outIndexA/outIndexB` 的初值口径
 *         与原实现一致：进入即置 NULL/-1/-1，未命中保持初值。
 * @note [按值返回 2026-11-25] 原 `bool(l,x,y,XRect* outRect,…)` 的 XRect
 *       出参改为返回值（其余三个出参保留）。
 */
XRect xdl_separatorHit(const XDockAreaLayout* l, int x, int y,
                       XDockAreaItem** outCell, int* outIndexA, int* outIndexB);

/** @brief 写一对兄弟块的槽位尺寸（GAP-09 拖动分隔条的落笔点）。
 * @details cell->m_children[indexA] 与 [indexB] 两块的**有效成员**槽位
 *          分别写 first/second（组叶写活动成员槽位，同 fit 的 eff 解析
 *          口径），并清两成员保留尺寸（keptSize 优先于槽位，不清则拖
 *          动首拍被旧保留尺寸吃掉）。first/second 之和与两块旧 fit 尺
 *          寸和一致时，其余兄弟自动项不受影响（fit 扣 sep 后分配）。
 * @return cell/两下标有效且两块均有有效成员返回 true；否则 false
 *         （fail-closed，不部分写入）。 */
bool xdl_setPairSizes(XDockAreaLayout* l, XDockAreaItem* cell, int indexA,
                      int indexB, int first, int second);

/** @brief 查询区根是否存在「非组叶」的参与块（GAP-08 边界带门）。
 * @details XMainWindow_isSeparator 的区根边界带只在区内存在普通叶/嵌套
 *          CELL 参与时上报——区根唯一参与叶为组叶（页签化区）⇒ 该区边
 *          界不报（可拖尺寸语义不属于页签）。
 * @param l 内核对象；可为 NULL（返回 false）。
 * @param areaIndex 区根下标（0..3）。
 * @return 存在非组叶参与块返回 true。
 */
bool xdl_areaHasNormalLeaf(const XDockAreaLayout* l, int areaIndex);

/** @brief 内核 apply-slot 的动画门（AnimatedDocks 真消费挂点；
 *         [dock-options 2026-11-28]）。
 * @details 宿主侧实现（XMainWindow.c）：宿主 m_dockAnimArm 置位（落位
 *          提交路径）且面板可播动画时接管目标几何（per-widget 插值，
 *          Qt QWidgetAnimator::animate 口径）并返回 true；否则返回
 *          false（调用方照旧 XWidget_setGeometryRect 直贴）。 */
bool xdlDockAnimateRequest(XMainWindow* host, XDockWidget* dock,
                           const XRect* target);

/* ==================== 树编辑（GAP-09/10 公共内核） ==================== */

/** @brief 定位面板所在叶（组内成员 ⇒ 定位其组叶，组叶代表整组）。
 * @details 组叶命中同时是**页签组基准的判据**：XMainWindow_splitDockWidget
 *          见 after 命中组叶即改走 tabifyDockWidget（second 进组当新页签、
 *          不再整组二分），对齐 Qt 文档原句「if first is currently in a
 *          tabbed docked area, second will be added as a new tab, not as a
 *          neighbor of first」（qmainwindow.cpp:1072-1090）与
 *          qdockarealayout.cpp:3245-3257（split 的 info=path 容器语义）。
 * @param l 内核对象。
 * @param dock 目标面板。
 * @param outParent 输出父 CELL（可为 NULL）。
 * @param outIndex 输出叶在父 children 中的下标（可为 NULL）。
 * @return 叶指针；未进树返回 NULL。 */
XDockAreaItem* xdl_findDockPath(XDockAreaLayout* l, const XDockWidget* dock,
                                XDockAreaItem** outParent, int* outIndex);

/** @brief 把 dock 摘出树（GAP-10 removeDockWidget 挂点用）。
 * @details 只摘普通叶并折叠单子 CELL；面板是组叶成员时不动组叶（摘组
 *          归 xmw_dockGroupDetach，随后 reconcile 自然收敛）。 */
bool xdl_removeDock(XDockAreaLayout* l, const XDockWidget* dock);

/** @brief 把 dock 追加到区根末尾（普通叶；已进树则先摘再落位）。
 * @note   面板在标签组内时拒操作（组叶唯一代表整组，先摘组再追加）。
 * @param areaIndex 区根下标（0..3）。 */
bool xdl_appendDock(XDockAreaLayout* l, int areaIndex, XDockWidget* dock);

/** @brief 真二分切分（GAP-09 splitDockWidget 的树编辑+槽位内核）。
 * @details base 所在块与 dock 所在叶：**base 期望普通叶**——页签组基准
 *          （组叶）由宿主层拦截：XMainWindow_splitDockWidget 先经
 *          xdl_findDockPath 命中组叶并改走 tabifyDockWidget（second 进组当
 *          新页签），对齐 qmainwindow.cpp:1072-1090 文档原句与
 *          qdockarealayout.cpp:3245-3257（直接以组叶调用本函数不属支持
 *          路径）；本函数只做 base 所在格内的切分：orient==父 CELL 方向 ⇒
 *          dock 叶插为 base 块的兄弟叶；否则包成
 *          新 CELL（children=[base 块叶, dock 叶]）。树编辑后按「真二分
 *          扣 sep」写两块槽位：S=原块当前 fit 尺寸，base=(S−sep)−((S−
 *          sep)/2)、dock=(S−sep)/2（sep=切分后容纳 CELL 的兄弟分隔厚
 *          度：区根 0、嵌套格 m_sep；fit 分配先扣 CELL 总 sep 再分配，
 *          同 fitItems 扣 sep 语义）⇒ 无压缩路径下精确二分、其余兄弟
 *          自动项不受影响。槽位写入同时清两块有效成员的保留尺寸
 *          （keptSize 优先于槽位，不清则首拍被旧保留尺寸吃掉）。
 * @param orientCode Qt::Orientation 实参序（1=Horizontal/2=Vertical）；
 *        其余值明确拒（fail-closed，不静默回落）。
 * @param baseSize 原块 fit 尺寸 S（沿切分轴；调用方在**任何扰动布局**
 *        （如未登记面板先 addDockWidget 的中间重排）之前捕获——树条目
 *        矩形会被中间 fit 重写，事后读不再等于原块尺寸）。<=0 时兜底
 *        读 base 块当前树矩形（无扰动场景等价）；仍无效则跳过槽位写入
 *        （fit 自动均分，不假成功）。 */
bool xdl_split(XDockAreaLayout* l, XDockWidget* base, XDockWidget* dock,
               int orientCode, int baseSize);

/** @brief 树形状重建节点（GAP-10 restoreState v4 的 n 段解析产物；
 *         preorder 平铺数组，CELL 节点后紧随其 m_childCount 个子节点）。 */
typedef struct XdlShapeNode
{
    int m_isCell;        /**< 0=普通叶 1=嵌套格。 */
    int m_orient;        /**< CELL：0=Horizontal/1=Vertical。 */
    XDockWidget* m_dock; /**< 叶：面板借用指针（restoreState 按登记下标
                          *   解析后传入；NULL=越界叶，重建时跳过）。 */
    int m_childCount;    /**< CELL：子节点数。 */
} XdlShapeNode;

/** @brief 按形状节点整树替换一个区根的子序列（GAP-10 restoreState v4）。
 * @details 旧子树递归释放、新子树按 preorder 平铺数组递归构建；组叶不
 *          入形状（n 段以组首成员普通叶编码，随后 fit 的对账 G 步把组叶
 *          **原位合并**进嵌套位置——成员叶深度吸收 + 父格链折叠）。
 *          全部节点越界/构建失败返回 false（fail-closed，树不动）。 */
bool xdl_applyShape(XDockAreaLayout* l, int areaIndex,
                    const XdlShapeNode* nodes, int count);

/* ==================== 嵌套插入点（Qt gapIndex/dockPosHelper 移植，
 *    [dock-options 2026-11-28]；qdockarealayout.cpp:651-846 与
 *    qmainwindowlayout.cpp:2473-2521 的 X 等价） ==================== */

/** @brief 页签化模式（Qt QDockAreaLayoutInfo::TabMode 三值同序）。 */
typedef enum XdlTabMode
{
    XdlTabMode_NoTabs = 0,   /**< 不允许页签化落点。 */
    XdlTabMode_AllowTabs = 1 /**< 允许（中央带=页签化）。 */
} XdlTabMode;
#define XDL_TABMODE_FORCE_TABS 2 /**< 强制页签化（ForceTabbedDocks）。 */

/** @brief 插入计划种类（Qt gapIndex 路径的折叠形态）。 */
typedef enum XdlGapKind
{
    XdlGap_None = 0,        /**< 无落点（区内）。 */
    XdlGap_Before = 1,      /**< 同向兄弟前插（children[index] 之前）。 */
    XdlGap_After = 2,       /**< 同向兄弟后插。 */
    XdlGap_CrossBefore = 3, /**< 跨向包格：命中项包成新 CELL，新面板在前。 */
    XdlGap_CrossAfter = 4,  /**< 跨向包格：新面板在后。 */
    XdlGap_Tab = 5          /**< 页签化到命中项（组叶=入该组）。 */
} XdlGapKind;

/** @brief 嵌套插入计划（xdl_gapIndex 输出）。
 * @details Qt 的 QList<int> 路径（区下标+逐层子下标，负下标=页签化）
 *          在 X 折叠为「命中 CELL + 子下标 + 种类」三元组：路径的**最后
 *          一段**决定动作，前缀段已按递归解析成具体 CELL。 */
typedef struct XdlGapPlan
{
    int m_areaIndex;       /**< 命中区根下标 0..3；-1=无计划。 */
    XDockAreaItem* m_cell; /**< 命中条目所在 CELL（区根或嵌套格；借用，
                            *   树 mutate 后仍有效——CELL 由树拥有）。 */
    int m_index;           /**< 命中条目在 m_cell->m_children 的下标。 */
    XDockWidget* m_dock;   /**< 命中条目的代表面板（组叶=组首成员；
                            *   页签化/切分的基准）。 */
    XRect m_rect;          /**< 命中条目矩形（页签化预览=落位矩形）。 */
    int m_kind;            /**< XdlGapKind。 */
    int m_orient;          /**< 跨向包格方向（Cross* 时 1=H/2=V，同
                            *   xdl_split 的 orientCode 序；其余 0）。 */
} XdlGapPlan;

/** @brief Qt dockPosHelper 移植：矩形内点位 → 停靠位（qdockarealayout.cpp:
 *         651-751 逐分支等价，含三分分区注释图的两向形态）。
 * @param rect 命中条目矩形（宿主客户区坐标）。
 * @param x/y 点位（同一坐标系）。
 * @param orient CELL 排列方向（XDL_HORIZONTAL/XDL_VERTICAL）。
 * @param nestingEnabled 嵌套开启（Qt：AllowNestedDocks ∧ !ForceTabs）。
 * @param tabMode XdlTabMode_*（含 XDL_TABMODE_FORCE_TABS）。
 * @return Qt QInternal::DockPosition 序（0=Left 1=Right 2=Top 3=Bottom
 *         4=DockCount 页签化）；非法矩形返回 -1。 */
int xdl_dockPosHelper(const XRect* rect, int x, int y, int orient,
                      bool nestingEnabled, int tabMode);

/** @brief Qt QDockAreaLayout::gapIndex 移植：按四区根矩形定位嵌套插入
 *         计划（qdockarealayout.cpp:2473-2521 的区选择 + :753-846 的
 *         逐层递归；跳过不参与叶=Qt skip() 口径）。
 * @details 区选择：矩形非空且**参与**（存在活叶后代）的区根含点位才算
 *          占领区（Qt `!info.isEmpty() && info.rect.contains(pos)`）；
 *          全不命中输出 None（调用方自管空区条带）。递归：命中条目为
 *          嵌套 CELL ⇒ 深入（Qt subinfo 递归）；越过全部参与子项 ⇒
 *          末位后插（Qt `append(last+1)`）。页签化：命中项中带
 *          （DockCount）⇒ XdlGap_Tab；ForceTabs ⇒ 任意点皆 Tab。
 *          只读函数：不改树、不写几何。
 * @param l 内核对象；可为 NULL（输出 None 计划）。
 * @param rootRects 四区根矩形（下标序 0=Left/1=Right/2=Top/3=Bottom，
 *        与 xdl_fit 同约定）。
 * @param x/y 点位（宿主客户区坐标）。
 * @param nestingEnabled 嵌套开启。
 * @param tabMode XdlTabMode_*。
 * @param outPlan 输出计划（必填；命中时 kind!=None）。
 */
void xdl_gapIndex(const XDockAreaLayout* l, const XRect rootRects[4],
                  int x, int y, bool nestingEnabled, int tabMode,
                  XdlGapPlan* outPlan);

/** @brief 把 dock 按插入计划落进树（插入路径的树编辑侧）。
 * @details Before/After：dock 叶插为命中项的同向兄弟叶（XdlGap_Before/
 *          After）；Cross*：命中项包成跨向新 CELL、dock 在前/后（Qt
 *          insertGap 的「not yet a nested layout — make it」分支，
 *          qdockarealayout.cpp:1206-1245）；槽位尺寸不写（fit 自动分配
 *          ——与探针预览的 auto 口径一致，预览=落位）。dock 已在树中则
 *          先摘再插；dock 在标签组内拒操作（组叶唯一代表整组，先摘组）。
 * @return 计划/参数无效或树编辑失败返回 false（fail-closed，树不动）。 */
bool xdl_insertByPlan(XDockAreaLayout* l, const XdlGapPlan* plan,
                      XDockWidget* dock);

/** @brief 真二分切分的带侧版本（xdl_split 的 Before/After 泛化）。
 * @details 语义同 xdl_split（同向插兄弟叶/异向包 CELL + 扣 sep 真二分
 *          写槽位），另以 before 指定 dock 在 base 块之前/之后（Qt
 *          gapIndex 的 Left-on-V/Top-on-H 的 `<< item_index << 0` 前插
 *          与 Right/Bottom 的后插同构）。before=false 时与 xdl_split
 *          逐位一致。 */
bool xdl_splitAt(XDockAreaLayout* l, XDockWidget* base, XDockWidget* dock,
                 int orientCode, bool before, int baseSize);

/** @brief 计划预览的临时落树（peek/undo 对；[dock-options 2026-11-28]）。
 * @details 与 xdl_insertByPlan 的编辑同构（Before/After 插叶/Cross 包
 *          格），但**不摘 dock 的旧叶**（拖动中的面板旧叶为死叶，不参
 *          与 fit，留着才能逐位回退）；随后 fit 的探针以 peek 的
 *          (m_cell, m_index) 插合成槽位，量得计划落位矩形后必须
 *          xdl_planPeekUndo 原样回退（peek/undo 之间不得 fit/对账）。
 * @param out peek 会话（必填；Begin 失败时保持零值）。 */
typedef struct XdlPlanPeek
{
    XDockAreaItem* m_leaf;     /**< 新建叶（Begin 拥有，Undo 回收）。 */
    XDockAreaItem* m_cell;     /**< 合成探针槽位所在 CELL（借用）。 */
    int m_index;               /**< 合成探针槽位下标。 */
    bool m_isCross;            /**< Cross 包格（m_cell=新包格）。 */
    XDockAreaItem* m_baseLeaf; /**< Cross：被包的原叶（Undo 复位用）。 */
    XDockAreaItem* m_parent;   /**< Cross：包格所在父格。 */
    int m_baseIndex;           /**< Cross：包格在父格的下标。 */
} XdlPlanPeek;
bool xdl_planPeek(XDockAreaLayout* l, const XdlGapPlan* plan,
                  XDockWidget* dock, XdlPlanPeek* out);
void xdl_planPeekUndo(XDockAreaLayout* l, XdlPlanPeek* peek);

#endif /* XWIDGET_ON && XMAINWINDOW_ON && XDOCKWIDGET_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */
#endif /* XDOCKAREALAYOUT_H */
