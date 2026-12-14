/**
 * @file       XTreeView.h
 * @brief      XTreeView 树视图（对标 Qt 6.8 QTreeView）。
 * @details    以 m_base 组合继承 XAbstractItemView；当前模型为扁平表格，
 *             行内文本按第一列绘制；分支带（展开指示器）画在**树列**
 *             （setTreePosition，缺省第 0 列）单元格左缘起 indentation 处，
 *             树列文本左缘预留缩进。支持表头隐藏、缩进宽度、树展开族
 *             （expand/collapse 状态以平行数组按行承载；expandToDepth 按
 *             行层级判定 depth）、列隐藏/列宽状态。wordWrap 真换行 + 逐行
 *             行高自适应；allColumnsShowFocus 真画跨全列焦点框（两项的
 *             Qt 口径与登记差异见 XTreeView_setWordWrap/setAllColumnsShowFocus
 *             的 @note）。可见行 = 模型根级行，层级恒 0（模型 §B2 树节点表
 *             尚未接入视图扁平化）。树条目由 XTreeWidget 提供扩展。
 * @note       模块总开关 XTABLEWIDGET_ON；XTreeView→XAbstractItemView。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XTREEVIEW_H
#define XTREEVIEW_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XGeometry.h"
#include "XAbstractItemView.h"
#include "XHeaderView.h"

#if XWIDGET_ON && XTABLEWIDGET_ON

/* ==================== 类定义 ==================== */
XCLASS_DEFINE_BEGING(XTreeView)
XCLASS_DEFINE_EXTEND_END(XTreeView, XAbstractItemView)

/** @brief viewItems 扁平化条目（大型子系统专项·波1；见 XTreeView 尾部
 *         m_viewItems 注）。对齐 Qt QTreeViewPrivate::ViewItem 的骨架字段
 *         （qtreeview_p.h:73-88 的 parent/children/level/expanded 子集）。 */
typedef struct XTreeViewViewItem {
    XModelIndex idx;        /**< 行模型索引（列 0；indexForRow 口径）。 */
    int rootRow;            /**< 根级祖先的根行号（level==0 时 = 自身行）。 */
    int level;              /**< 0=根级。 */
    int parentItem;         /**< 父 viewItems 下标（-1=根级）。 */
    int position;           /**< 父内位置（level>0 用）。 */
    bool expanded;          /**< 展开态。 */
    bool hasChildren;       /**< 模型侧有子节点。 */
} XTreeViewViewItem;

/** @brief 树视图对象；m_base 必须是第一个成员（嵌 XAbstractItemView）。 */
typedef struct XTreeView
{
    XAbstractItemView m_base;   /**< 基类成员；必须是第一个。 */
    /* 指针组（8B 对齐）。 */
    bool* m_expanded;           /**< 行展开状态表（平行数组；对象拥有）。 */
    bool* m_columnHidden;       /**< 列隐藏状态表（平行数组；对象拥有）。 */
    int* m_columnWidths;        /**< 列宽表（平行数组；0=自动铺满）。 */
    bool* m_rowHidden;          /**< 行隐藏状态表（平行数组；对象拥有）。 */
    XHeaderView* m_header;      /**< 当前表头对象借用指针（不拥有；默认指向
                                     m_defaultHeader）。 */
    XHeaderView* m_defaultHeader; /**< 内建缺省表头（对象拥有：以本视图为
                                       父，随视图析构；隐藏状态承载——本库
                                       表头带由视图自绘，不上屏）。 */
    /* [内存治理 2026-10-11] 标志位字（对标 XObject uint32_t 位域风格）：
       10 个 bool 原分散占 10B（含对齐洞），合并后 1 字。 */
    uint32_t m_headerHidden : 1;        /**< 表头隐藏（默认 false）。 */
    uint32_t m_expandsOnDoubleClick : 1; /**< 双击切换展开（默认 true）。 */
    uint32_t m_itemsExpandable : 1;     /**< 条目可展开（默认 true）。 */
    uint32_t m_rootIsDecorated : 1;     /**< 绘制展开控件列（默认 true）。 */
    uint32_t m_sortingEnabled : 1;      /**< 排序使能（默认 false）。 */
    uint32_t m_uniformRowHeights : 1;   /**< 等高行（默认 false）。 */
    uint32_t m_selectionRectVisible : 1; /**< 拖拽橡皮筋选区可见（默认 false）。
                                              2026-11-13 P2-37/38：读写 API 已删
                                              （状态仅存无消费、Qt 属 QListView），
                                              位保留避免中段布局平移；现无读写方。 */
    uint32_t m_allColumnsShowFocus : 1; /**< 焦点框横贯全部列（默认 false）。
                                            [B18 2026-11-20] 真消费：paintEvent 在
                                            持焦且当前行可见时画跨视口宽整行焦点框
                                            （XStylePE_FrameFocusRect，对标
                                            qtreeview.cpp:1855-1876 drawRow 尾段）。 */
    uint32_t m_animated : 1;            /**< 展开/收起动画开关（默认 false）。
                                            [B25 2026-11-27] 真消费：expand/
                                            collapse/setExpanded 启动动画窗口，
                                            paintEvent 按缓动进度插值分支带指示器
                                            竖笔画（见 setAnimated @note；尾部队
                                            段 m_anim* 承载窗口状态）。 */
    uint32_t m_wordWrap : 1;            /**< 条目文本自动换行（默认 false）。
                                            [B18 2026-11-20] 真消费：paintEvent 按列宽
                                            经 XItemDelegate_drawText 的 WrapText 分支
                                            换行；行高由 xtv_rowHeightAt 按内容自适应
                                            （见结构体尾部的逐行测高缓存）。 */
    uint32_t m_treeViewFlagsUnused : 22; /**< 保留位。 */
    /* [内存治理 2026-10-11] 短整型值：状态表长度/排序索引/树位置列收
       int16_t（-1/-2 哨兵依赖有符号语义：sortColumn=-1、treePosition=-1、
       autoExpandDelay=-1）；缩进/行高 px 收 uint16_t。 */
    int16_t m_rowStateCount;    /**< 行展开状态表长度（随模型行数同步）。 */
    int16_t m_columnStateCount; /**< 列状态表长度。 */
    int16_t m_sortColumn;       /**< 排序列（-1=未设置；默认 -1）。 */
    int16_t m_sortOrder;        /**< 排序方向（0=升序，1=降序；默认 0）。 */
    int16_t m_treePosition;     /**< 树位置列（-1=跟随视觉第 0 列；默认 0）。 */
    int16_t m_rowHiddenCount;   /**< 行隐藏状态表长度（随模型行数同步）。 */
    int16_t m_autoExpandDelay;  /**< 拖放悬停自动展开延时（毫秒；-1=禁用；默认
                                     -1）。Qt 语义是**拖放**悬停展开（见
                                     setAutoExpandDelay @note），非指针悬停。 */
    uint16_t m_indentation;     /**< 缩进宽度（像素，默认 20）。 */
    uint16_t m_rowHeight;       /**< 行高（像素，默认 24）。 */
    /* [B18 2026-11-20] wordWrap 逐行测高缓存（**尾部追加**；init 整清）。
     * 规则：结构体新增字段一律尾部追加（AGENTS.md 结构体初值铁律），
     * 本批通过文件级负数组布局断言锁死「追加在 m_rowHeight 之后」。
     * 语义：wordWrap=true 且本视图为**裸 XTreeView**（非 XTreeWidget 等
     * 派生宿主）时，xtv_rowHeightAt 对每一行按列宽换行内容测高并缓存；
     * XTreeWidget 自 B19 起有自己的一套逐行测高（xtw_itemHeightAt，
     * 算法同口径、服务条目树几何），不读本缓存；
     * 生成号 = epoch（列宽/列隐藏/字体/委托/数据/模型变化时 +1）+ 视图
     * 宽度/缩进/树列/字体签名/委托签名 + 本行 role 签名，命中即返回，
     * 绘制每帧只测新行。0 生成号是「永不命中」哨兵。 */
    int16_t* m_autoHeights;     /**< 逐行测高缓存（像素；对象拥有）。 */
    uint32_t* m_autoStamps;     /**< 逐行缓存生成号（对象拥有；0=无效）。 */
    int16_t m_autoHeightCount;  /**< 测高缓存逻辑长度。 */
    int16_t m_autoHeightCapacity; /**< 测高缓存容量。 */
    uint32_t m_autoHeightEpoch; /**< 置脏代数（测高相关输入变化即 +1）。 */
    /* [B23 2026-11-20] 拖放悬停自动展开定时器（**尾部追加**；init 显式
     * 置 XTIMER_INVALID_ID）。对齐 Qt QTreeViewPrivate::openTimer
     * （qtreeview_p.h:247 QBasicTimer；Qt 是单发，本框架定时器为重复型
     * ⇒ 到期即 kill，见 XTreeView.c xtvw_openTimerStop）。 */
    XTimerId m_autoExpandTimerId; /**< 展开定时器 id（XTIMER_INVALID_ID=未挂）。 */
    /* [B25 2026-11-27] 展开/收起动画（**尾部追加**；init 显式初始化，见
     * XTreeView.c 布局断言 xtv_assert_animTail）。对齐 Qt
     * QTreeViewPrivate::AnimatedOperation（qtreeview_p.h:78-89）的时序：
     * 生命周期 = prepare(3271-3291) → layout 同步(3176) → emit(3182) →
     * begin(3293-3315) → 逐帧 updateCurrentValue(3317-3327 绘制) →
     * end(3369-3375 endAnimatedOperation)。
     * **登记差异**：Qt 合成子项带的离屏快照 pixmap
     * （renderTreeToPixmapForAnimation :3329 起）；本框架没有绘制中途的
     * **区域级**离屏快照合成（paintEvent 直绘目标图像），
     * 且可见行集是**扁平**的（xtv_rowLevel 恒 0 / 未做 viewItems 扁平化）
     * ⇒ Qt 那条子项带恒为空矩形、Qt 本尊在空矩形下**不启动动画**
     * （beginAnimatedOperation 的 `if (!rect.isEmpty())`，:3309）⇒
     * 本库把「展开/折叠的唯一可见差异」——分支带指示器的竖笔画——按同一
     * 250ms/InOutQuad 时序插值（见 XTreeView_setAnimated @note）。 */
    int64_t m_animStartMs;      /**< 动画起始时刻（毫秒纪元；m_animActive=0 时无意义）。 */
    int16_t m_animRow;          /**< 动画所属行号（-1=无）。 */
    uint16_t m_animDurationMs;  /**< 动画时长（毫秒；缺省 250，
                                     qvariantanimation.cpp:152 QVariantAnimation
                                     缺省 duration=250）。 */
    uint16_t m_animIndicator;   /**< 竖笔画占空 0..1000（1000=收起全笔画、
                                     0=展开无笔画；缓动后值，逐帧更新）。 */
    uint32_t m_animActive : 1;  /**< 动画窗口进行中（paint 按 m_animIndicator 插值）。 */
    uint32_t m_animForward : 1; /**< true=展开（Forward）／false=收起（Backward）。 */
    uint32_t m_animUnused : 30; /**< 保留位（后续动画字段续用，避免再动布局）。 */
    XTimerId m_animTimerId;     /**< 动画帧定时器 id（XTIMER_INVALID_ID=未挂）。 */
    /* [第八波 TREE 2026-12-11] 首列跨全行状态（**尾部追加**；对齐 Qt
     * QTreeViewPrivate::spanningIndexes，qtreeview.cpp:599-637 查询/设置、
     * :2194-2202 reset 清空）。按行标记，随行状态数（m_rowStateCount）
     * 同步扩容；init/reset/copy/move/deinit 全生命周期维护。 */
    bool* m_firstColumnSpanned; /**< 行首列跨全行标记表（平行数组；对象拥有）。 */
    /* [VIEWITEMS 2026-12-14 大型子系统专项·波1] viewItems 扁平化骨架
     * （**尾部追加**；对齐 Qt QTreeViewPrivate::viewItems——全局可见行
     * 展开列表）。**波1 只建表不改行为**：全部节点缺省折叠 ⇒ viewItems
     * ≡ 根级行（与既有扁平口径逐项等价），既有门禁零扰动；子行插入/
     * 缩进/depth 语义在后续波次解锁（expandRecursively depth、setAnimated
     * 区域级动画均以本表为地基）。 */
    XTreeViewViewItem* m_viewItems; /**< 可见行展开列表（对象拥有）。 */
    int m_viewItemCount;            /**< viewItems 逻辑长度。 */
    int m_viewItemCapacity;         /**< viewItems 容量。 */
    /* [VIEWITEMS 波2 2026-12-14] 子节点展开态表（internalId 键；对象拥有）。
     * 根级展开态仍走 m_expanded[rootRow]（既有 API/存档口径不变）；
     * 子行（level>0）的展开态按模型节点 internalId 记账（Qt expandedIndexes
     * 按持久索引同语义），随 rebuild 查询、析构释放。 */
    struct XTreeViewChildExpanded { int internalId; bool expanded; };
    struct XTreeViewChildExpanded* m_childExpanded; /**< 子节点展开态表。 */
    int m_childExpandedCount;      /**< 子展开态逻辑长度。 */
    int m_childExpandedCapacity;   /**< 子展开态容量。 */
    /* [VIEWITEMS 波2] 惰性重建脏标记（模型/展开态变化即置位；消费前
     * xtv_ensureViewItems 检查重建——旧 xtv_modelRows 无状态现算，镜像
     * 表必须有等价的"消费时新鲜"保证）。 */
    uint32_t m_viewItemsDirty : 1; /**< viewItems 待重建。 */
    uint32_t m_renderChildren : 1; /**< [波2] 子行渲染开关（**缺省 false**=
                                        既有扁平渲染全量保持；树形用例
                                        迁移 + depth/animated 等锁改口径
                                        后由专项翻缺省——见台账 §大型
                                        子系统专项）。 */
    uint32_t m_viUnused : 31;      /**< 保留位。 */
} XTreeView;

/* ==================== 生命周期 ==================== */

/** @brief 初始化 XTreeView 类虚函数表并返回共享表指针。
 * @return XTreeView 类的共享 XVtable 指针。
 */
XVtable* XTreeView_class_init(void);
/** @brief 初始化树视图。
 * @param self 目标视图；不可为 NULL。
 * @param parent 父控件借用指针；可为 NULL。
 * @param flags 窗口标志。
 * @return 无返回值。
 */
void XTreeView_init(XTreeView* self, XWidget* parent, XWidgetFlags flags);
/** @brief 使用指定内存类型创建树视图。
 * @param memory 内存类型。
 * @param parent 父控件借用指针。
 * @param flags 窗口标志。
 * @return 新建对象；失败 NULL。
 */
XTreeView* XTreeView_create_ex(XMemoryType memory, XWidget* parent,
                               XWidgetFlags flags);
#define XTreeView_create(parent, flags) \
    XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))

/* ==================== 属性（对标 QTreeView） ==================== */

/** @brief 设置缩进宽度。
 * @param self 目标视图。
 * @param indentation 缩进（像素；>=0）。
 * @return 无返回值。
 */
void XTreeView_setIndentation(XTreeView* self, int indentation);
/** @brief 查询缩进宽度。 @param self 目标视图。 @return 缩进。 */
int XTreeView_indentation(const XTreeView* self);
/** @brief 恢复缩进宽度缺省值（对标 resetIndentation）。
 * @param self 目标视图。
 * @return 无返回值（状态变化时请求一次重绘）。
 * @note Qt 恢复为样式/字体测算的缺省值；本库缺省值为固定常量 20 像素
 *       （与 init 缺省一致），本函数将缩进复位为该值。
 */
void XTreeView_resetIndentation(XTreeView* self);
/** @brief 设置表头隐藏。
 * @param self 目标视图。
 * @param hidden true 隐藏。
 * @return 无返回值。
 * @note 已挂接表头对象（setHeader）时同步镜像其可见性（对标 Qt 中
 *       headerHidden 即表头的 setHidden 状态承载）。
 */
void XTreeView_setHeaderHidden(XTreeView* self, bool hidden);
/** @brief 查询表头隐藏。 @param self 目标视图。 @return 隐藏返回 true。 */
bool XTreeView_isHeaderHidden(const XTreeView* self);
/** @brief 设置行高（项目库扩展：统一行高像素）。
 * @param self 目标视图。
 * @param height 行高（像素；>0）。
 * @return 无返回值。
 * @note [B18 2026-11-20] 该值是**缺省/下限行高**：wordWrap=true 的裸
 *       XTreeView 中，内容换行更高的行按内容高显示（见 XTreeView_setWordWrap
 *       的 @note）；逐行有效行高经 XTreeView_visualRect(row,0).height 查询。
 */
void XTreeView_setRowHeight(XTreeView* self, int height);
/** @brief 查询统一行高（缺省/下限；对标 QTreeView 的 defaultItemHeight）。
 * @param self 目标视图。 @return 行高。
 * @note 本接口返回的是 `m_rowHeight` 统一值，不是 wordWrap 自适应后的
 *       逐行有效高（Qt 的 rowHeight(index) 是逐索引值，本库对应查询为
 *       `XTreeView_visualRect(self, row, 0).height`）。
 */
int XTreeView_rowHeight(const XTreeView* self);

/* ==================== 树展开族（对标 QTreeView） ==================== */

/** @brief 展开指定行（对标 expand；状态由折叠变展开时发射 expanded(row)）。
 * @param self 目标视图。
 * @param row 行号（越界忽略）。
 * @return 无返回值。
 */
void XTreeView_expand(XTreeView* self, int row);
/** @brief 收起指定行（对标 collapse；状态由展开变折叠时发射 collapsed(row)）。
 * @param self 目标视图。
 * @param row 行号（越界忽略）。
 * @return 无返回值。
 */
void XTreeView_collapse(XTreeView* self, int row);
/** @brief 查询行展开状态（对标 isExpanded）。
 * @param self 目标视图。
 * @param row 行号。
 * @return 已展开返回 true；越界或未同步返回 false（默认折叠）。
 */
bool XTreeView_isExpanded(const XTreeView* self, int row);
/** @brief 设置行展开状态（对标 setExpanded；变化时发射 expanded/collapsed）。
 * @param self 目标视图。
 * @param row 行号（越界忽略）。
 * @param expand true 展开，false 收起。
 * @return 无返回值。
 */
void XTreeView_setExpanded(XTreeView* self, int row, bool expand);
/** @brief 展开全部行（对标 expandAll；不对单行发射 expanded，对标 Qt）。
 * @param self 目标视图。
 * @return 无返回值。
 */
void XTreeView_expandAll(XTreeView* self);
/** @brief 收起全部行（对标 collapseAll；不对单行发射 collapsed，对标 Qt）。
 * @param self 目标视图。
 * @return 无返回值。
 */
void XTreeView_collapseAll(XTreeView* self);
/** @brief 展开到指定深度（对标 expandToDepth，qtreeview.h:128）。
 * @param self 目标视图。
 * @param depth 目标深度；**<0 展开全部**，>=0 只展开层级 <= depth 的行
 *        （顶层行层级 0 ⇒ depth=0 展开顶层）。先前展开且层级更深的行会被
 *        收起（对标 Qt 清空 expandedIndexes 后重展开），状态真正变化时
 *        发射 expanded/collapsed（expandAll/collapseAll 则批量置位不发射）。
 * @return 无返回值。
 * @note **模型边界**：本视图可见行集 = 模型根级行，行层级恒 0
 *       （XAbstractItemModel 的 §B2 树节点表只服务索引类 API、无逐节点
 *       数据，视图未做 Qt viewItems 式扁平化）⇒ 扁平模型下 depth>=0 的
 *       可观察结果是展开全部行——与 Qt 6.8.0 offscreen 探针在扁平模型上
 *       的逐行结果一致（depth 0/1/2/-1/-2 全为 expanded）。实现仍逐行按
 *       `层级 <= depth` 判定，不忽略 depth；接入层级扁平化后语义自动生效。
 */
void XTreeView_expandToDepth(XTreeView* self, int depth);
/** @brief 递归展开指定行及其全部子层级（对标 expandRecursively，
 *        qtreeview.h:126；本库入口缺 Qt 的 depth 形参 ⇒ 按 Qt 缺省
 *        depth=-1 = 展开该行及全部后代）。
 * @param self 目标视图。
 * @param row 目标行号（越界忽略）。
 * @return 无返回值。
 * @note 可见行无后代（见 expandToDepth 的模型边界）⇒ 等效只展开该行；
 *       Qt 6.8.0 探针：扁平模型 expandRecursively(row) 只置该行 expanded。
 *       状态由折叠变展开时发射一次 expanded(row)，与 expand 同口径。
 */
void XTreeView_expandRecursively(XTreeView* self, int row);
/** @brief 设置双击切换展开（对标 setExpandsOnDoubleClick；默认 true）。
 * @param self 目标视图。
 * @param enable true 允许双击切换。
 * @return 无返回值。
 */
void XTreeView_setExpandsOnDoubleClick(XTreeView* self, bool enable);
/** @brief 查询双击切换展开（对标 expandsOnDoubleClick）。
 * @param self 目标视图。
 * @return 允许返回 true。
 */
bool XTreeView_expandsOnDoubleClick(const XTreeView* self);
/** @brief 设置条目可展开（对标 setItemsExpandable；默认 true）。
 * @param self 目标视图。
 * @param enable true 可展开。
 * @return 无返回值。
 * @note 当前扁平行模型无交互展开入口，本接口为状态存取（渲染分支
 *       判定使用），交互接线由派生 XTreeWidget 决定。
 */
void XTreeView_setItemsExpandable(XTreeView* self, bool enable);
/** @brief 查询条目可展开（对标 itemsExpandable）。
 * @param self 目标视图。
 * @return 可展开返回 true。
 */
bool XTreeView_itemsExpandable(const XTreeView* self);
/** @brief 设置绘制根级展开控件列（对标 setRootIsDecorated；默认 true）。
 * @param self 目标视图。
 * @param show true 绘制 +/- 展开控件。
 * @return 无返回值。
 */
void XTreeView_setRootIsDecorated(XTreeView* self, bool show);
/** @brief 查询根级展开控件列（对标 rootIsDecorated）。
 * @param self 目标视图。
 * @return 绘制返回 true。
 */
bool XTreeView_rootIsDecorated(const XTreeView* self);
/** @brief 设置排序使能（对标 setSortingEnabled；默认 false）。
 * @param self 目标视图。
 * @param enable true 使能。
 * @return 无返回值。
 * @note Qt 对齐（B13）：点亮表头排序指示器+段可点击，启用时按当前指示段
 *       先排模型再接 sortIndicatorChanged，关闭时断开；点表头改指示器经
 *       信号触发模型排序。
 */
void XTreeView_setSortingEnabled(XTreeView* self, bool enable);
/** @brief 查询排序使能（对标 isSortingEnabled）。
 * @param self 目标视图。
 * @return 使能返回 true。
 */
bool XTreeView_isSortingEnabled(const XTreeView* self);
/** @brief 设置等高行优化（对标 setUniformRowHeights；默认 false）。
 * @param self 目标视图。
 * @param uniform true 声明全部行等高。
 * @return 无返回值。
 * @note 〔2026-11-26 真消费〕true 时**全部行取首项测高**（Qt
 *       QTreeViewPrivate::itemHeight → defaultItemHeight，qtreeview.cpp:
 *       3583-3589；defaultItemHeight 取首项 indexRowSizeHint，:3462-3466）
 *       ——首项测高 = 单行/勾选/装饰/生效委托 SizeHint 的最大（非换行
 *       口径）；非 wrap 且委托未覆写 SizeHint 时即槽位高（默认配置像素
 *       不变）。首行 dataChanged 经测高缓存置脏 ⇒ 全行随之变化。
 *       改前本接口只是状态存取（行高恒为 m_rowHeight）。
 */
void XTreeView_setUniformRowHeights(XTreeView* self, bool uniform);
/** @brief 查询等高行优化（对标 uniformRowHeights）。
 * @param self 目标视图。
 * @return 等高返回 true。
 */
bool XTreeView_uniformRowHeights(const XTreeView* self);

/* ==================== 索引导航族（对标 QTreeView indexAbove/indexBelow） ==================== */

/** @brief 查询视觉上方的相邻行（对标 indexAbove）。
 * @param self 目标视图。
 * @param row 行号。
 * @return 上一行行号；self 为 NULL、行越界或无上行（row==0）返回 -1。
 * @note 当前为扁平行模型、无父子层次，"上方"即平铺行序的 row-1（同
 *       visualRect 坐标系，不考虑列序与展开状态）。
 */
int XTreeView_indexAbove(const XTreeView* self, int row);
/** @brief 查询视觉下方的相邻行（对标 indexBelow）。
 * @param self 目标视图。
 * @param row 行号。
 * @return 下一行行号；self 为 NULL、行越界或无下行（末行）返回 -1。
 * @note 当前为扁平行模型、无父子层次，"下方"即平铺行序的 row+1。
 */
int XTreeView_indexBelow(const XTreeView* self, int row);

/* ==================== 列状态族（对标 QTreeView/QTreeWidget） ==================== */

/** @brief 设置列隐藏（对标 setColumnHidden）。
 * @param self 目标视图。
 * @param column 列号（<0 忽略）。
 * @param hide true 隐藏。
 * @return 无返回值。
 */
void XTreeView_setColumnHidden(XTreeView* self, int column, bool hide);
/** @brief 查询列隐藏（对标 isColumnHidden）。
 * @param self 目标视图。
 * @param column 列号。
 * @return 隐藏返回 true；越界返回 false。
 */
bool XTreeView_isColumnHidden(const XTreeView* self, int column);
/** @brief 设置列宽（对标 setColumnWidth；0 表示自动铺满）。
 * @param self 目标视图。
 * @param column 列号（<0 忽略）。
 * @param width 宽度（像素；<0 忽略，0 恢复自动）。
 * @return 无返回值。
 */
void XTreeView_setColumnWidth(XTreeView* self, int column, int width);
/** @brief 查询列宽（对标 columnWidth）。
 * @param self 目标视图。
 * @param column 列号。
 * @return 宽度（像素）；未设置或越界返回 0（自动铺满）。
 */
int XTreeView_columnWidth(const XTreeView* self, int column);
/** @brief 隐藏指定列（对标 hideColumn；转发 setColumnHidden(column,true)）。
 * @param self 目标视图。
 * @param column 列号（<0 忽略）。
 * @return 无返回值。
 */
void XTreeView_hideColumn(XTreeView* self, int column);
/** @brief 显示指定列（对标 showColumn；转发 setColumnHidden(column,false)）。
 * @param self 目标视图。
 * @param column 列号（<0 忽略）。
 * @return 无返回值。
 */
void XTreeView_showColumn(XTreeView* self, int column);
/** @brief 按内容调整指定列宽（对标 resizeColumnToContents）。
 * @param self 目标视图。
 * @param column 列号（无模型或越界忽略）。
 * @return 无返回值。
 * @note 测算口径（P0-72 2026-11-12；移植 XTableView 同族先例）：取该列
 *       全部**可见行**（隐藏行占高 0 不参与）文本的 XPainter_textWidth
 *       最大值；列 0 左缘计入 indentation+12（展开控件列+文本起点，与
 *       绘制同源）、其余列左缘 4，右内边距 4，算得新宽走
 *       XTreeView_setColumnWidth 同一入口。测算源与绘制源同走桥模型
 *       （XAbstractItemModel_data_2）。
 *       [Qt 对齐 2026-11-22] 与 Qt QTreeView::resizeColumnToContents
 *       （qtreeview.cpp:2652-2660）对齐后追加三项：
 *       ① 委托 SizeHint 参与取最大（QAbstractItemView::sizeHintForColumn，
 *          qabstractitemview.cpp:3208-3229；逐行咨询上限 1000 同
 *          XTableView 的 resizeContentsPrecision 口径）；
 *       ② 表头文本宽参与取最大：`headerHidden == false` 时取
 *          XHeaderView_sectionSizeHint(column)（对标 Qt 的
 *          `qMax(sizeHintForColumn, header->sectionSizeHint)`；
 *          表头对象无模型时该值 -1，自然不参与）；
 *       ③ 最终宽度按 XHeaderView_minimumSectionSize 钳下限（对标
 *          QHeaderView::resizeSection 的 qBound，qheaderview.cpp:829-830）。
 *       **有界差异**：① XTreeWidget 的表头标签存于 m_headerLabels（不在
 *       桥模型 headerData）⇒ 其表头文本不进入本测算（Qt QTreeWidget 经
 *       QTreeModel::headerData 会计入）；② 自动换行（wordWrap）不做列宽
 *       反算，与改前一致。
 */
void XTreeView_resizeColumnToContents(XTreeView* self, int column);

/* ==================== 排序族（对标 QTreeView） ==================== */

/** @brief 按列排序（对标 sortByColumn；状态承载 + 表头指示器联动）。
 * @param self 目标视图。
 * @param column 排序列（-1 表示恢复自然顺序并清除排序列；<-1 忽略）。
 * @param order 排序方向（0=升序，1=降序，对标 Qt::SortOrder）。
 * @return 无返回值。
 * @note 记录排序列与方向并触发重绘；2026-11-13（P2-34/35 迁移前置）起
 *       同步写表头排序指示器（header->setSortIndicator，同 Qt
 *       QTreeView::sortByColumn 的承载），排序状态经
 *       XHeaderView_sortIndicatorSection/Order(XTreeView_header(tv))
 *       可观察。B13 补齐排序本体消费（原「模型排序本体仍未接」口径作废）：
 *       按 Qt 条件调 XAbstractItemModel_sort（未使能或同段同序时立即排，
 *       否则由 setSortingEnabled 接的 sortIndicatorChanged 信号链排）。
 */
void XTreeView_sortByColumn(XTreeView* self, int column, int order);
/* 注：排序状态读取口 XTreeView_sortColumn / XTreeView_sortIndicatorOrder
 * 已删（2026-11-13 P2-34/35）：Qt 无此公开接口，等价物是表头排序指示器
 * XHeaderView_sortIndicatorSection/Order(XTreeView_header(tv))。 */

/* ==================== 几何查询族（行高/列宽反推，同 indexAt 口径） ==================== */

/** @brief 查询行 row 与列 column 的视口几何矩形（对标 visualRect）。
 * @param self 目标视图。
 * @param row 行号（<0 返回空矩形；不按模型行数裁剪，与 indexAt 同口径）。
 * @param column 列号（越界或隐藏列返回空矩形）。
 * @return 视口坐标下的单元格矩形；无效入参返回 {0,0,0,0}。
 * @note 与 indexAt 同口径：y 向扣除表头高度、行高取统一行高；x 向按可见
 *       列累计列宽，未显式设宽的列按“自动铺满”均摊剩余视口宽度。
 */
XRect XTreeView_visualRect(const XTreeView* self, int row, int column);
/** @brief 查询列在视口中的水平起始位置（对标 columnViewportPosition）。
 * @param self 目标视图。
 * @param column 列号。
 * @return 起始坐标（像素）；self 为 NULL 或列号越界返回 -1。
 * @note 口径同 visualRect 的 x 向累计：从第 0 列起按可见列累计生效列宽
 *       （显式列宽优先，未设宽列取自动均摊份额），隐藏列跳过（宽度按 0
 *       计）；目标列自身隐藏时返回其 0 宽度位置（同 Qt 隐藏段语义）。
 */
int XTreeView_columnViewportPosition(const XTreeView* self, int column);
/* 注：rowAt 已删（2026-11-13 P2-36）：行命中统一走
 * XAbstractItemView_indexAt_base(&tv->m_base, x, y, &row, &col) 取 outRow
 * （模型索引口径：含模型行界校验与隐藏行剔除）。 */
/** @brief 位置反查列号（对标 QTableView::columnAt，按可见列累计宽度）。
 * @param self 目标视图。
 * @param x 视口坐标 x（像素）。
 * @return 列号；self 为 NULL、负坐标、无模型或超出全部可见列范围返回 -1。
 * @note 列宽分摊口径同 visualRect：显式列宽优先，其余可见列均摊剩余
 *       视口宽度。
 */
int XTreeView_columnAt(const XTreeView* self, int x);

/* ==================== 视图状态族（对标 QTreeView/QAbstractItemView） ====================
 * 注：setSelectionRectVisible/isSelectionRectVisible 已删
 * （2026-11-13 P2-37/38）：状态仅存无消费，且该 API 在 Qt 属 QListView
 * 不属 QTreeView（橡皮筋承载在 XListView::m_selectionRectVisible）。 */

/** @brief 设置焦点框横贯全部列（对标 setAllColumnsShowFocus；默认 false）。
 * @param self 目标视图。
 * @param enable true 焦点框横贯全部列，否则仅单列。
 * @return 无返回值。
 * @note [B18 2026-11-20] 已真消费（两条路径都画）：
 *       ① true：paintEvent 在视图持焦（`XWidget_hasFocus`）且当前索引属于
 *          **绘制列集合**（非隐藏且在 [left,right] 内），或落在绘制区间
 *          [left,right) **之外**（含隐藏首/末列——Qt drawRow :1713-1726 的
 *          预扫描同义）时，于当前行矩形画跨越**视口宽**的 1px 焦点框
 *          （`XStylePE_FrameFocusRect`，与 QPushButton/XLineEdit 同原语）；
 *       ② false：同一 PRIMITIVE 画 current **单格**焦点框（Qt 委托
 *          CE_ItemViewItem 的 SE_ItemViewItemFocusRect = 条目显示矩形；
 *          current 列不在绘制集合时不画）。
 *       探针（3 列×100、视口 298）：false current=(0,1) → x=100..199；
 *       true current=(0,1) → x=0..297；true 隐藏 col0/col2 的 current 仍
 *       整行、隐藏中间 col1 的 current 无框。
 */
void XTreeView_setAllColumnsShowFocus(XTreeView* self, bool enable);
/** @brief 查询焦点框横贯全部列（对标 allColumnsShowFocus）。
 * @param self 目标视图。
 * @return 横贯全部列返回 true。
 */
bool XTreeView_allColumnsShowFocus(const XTreeView* self);
/** @brief 设置树位置列（对标 setTreePosition，qtreeview.h:96；默认 0，
 *        -1=跟随视觉第 0 列）。
 * @param self 目标视图。
 * @param column 树位置逻辑列号（负数一律解析为视觉第 0 列；列号越界时
 *        不绘制分支，Qt 同义）。
 * @return 无返回值。
 * @note 已接消费（不再只是状态）：
 *       ① paintEvent —— 分支带（展开指示器）画在树列单元格左缘 +
 *          indentation；**树列**文本左缘 = 列 x + indentation + 12，
 *          非树列文本左缘 = 列 x + 4；
 *       ② 指示器命中 —— 必须落在树列单元格带内（对标 Qt
 *          itemDecorationAt 的 logicalIndexAt(pos.x)==树列 前置）；
 *       ③ resizeColumnToContents —— 树列按 indentation+12 预留左缘。
 *       **扁平模型边界**：可见行层级恒 0 ⇒ 缩进量不随行变化，树列非 0
 *       时可见差异是整条分支带的**列偏移**，不是逐行缩进；行内文本仍只
 *       渲染第 0 列（本视图既有单列渲染口径）。
 */
void XTreeView_setTreePosition(XTreeView* self, int column);
/** @brief 查询树位置列（对标 treePosition；返回 -1 表示跟随视觉第 0 列）。
 * @param self 目标视图。
 * @return 树位置列号。
 */
int XTreeView_treePosition(const XTreeView* self);
/** @brief 设置展开/收起动画开关（对标 setAnimated；默认 false）。
 * @param self 目标视图。
 * @param enable true 启用动画。
 * @return 无返回值。
 * @note [B25 2026-11-27] 已真消费（此前「当前渲染无动画管线，本接口为
 *       状态存取」= 只存不消费）：
 *       ① **展开/折叠路径**：`XTreeView_expand` / `XTreeView_collapse` /
 *          `XTreeView_setExpanded` 三个 emitSignal 路径读到本标志后启动/
 *          重启动画窗口（Qt 的 `if (emitSignal && animationsEnabled)
 *          prepareAnimatedOperation(...)`，qtreeview.cpp:3168 / :3244）；
 *          `XTreeView_expandRecursively` 经 `XTreeView_expand` 同享动画
 *          （Qt `expandRecursively` 调 `expand(index)`，:2778）；
 *          `expandAll` / `collapseAll` / `expandToDepth` **不启动**
 *          （Qt 三者直接置 `viewItems[i].expanded` / `clearExpanded`，
 *          不经 beginAnimatedOperation：expandAll :2744-2754、
 *          collapseAll :2809-2833、expandToDepth :2835-2878）。
 *       ② **绘制**：paintEvent 在动画窗口内按缓动进度插值该行分支带指示器
 *          的**竖笔画**占空（0..3px），终态回到 `+`/`-` 的静止笔画。
 *       ③ **关闭即收口**：`setAnimated(false)` 与 `reset()` 取消在途动画
 *          （X 扩展：Qt 只存位，在途 QVariantAnimation 会跑完）。
 *       **Qt 依据与时序**：`QTreeView::setAnimated`（qtreeview.cpp:873-878）
 *       只置 `animationsEnabled`；动画对象缺省 250ms
 *       （qvariantanimation.cpp:152）、`QEasingCurve::InOutQuad`
 *       （qtreeview_p.h:84）；layout 在动画前**同步**完成
 *       （expand 的 `d->layout(item)` 在 :3176；collapse 走 `removeViewItems`
 *       :3260，同样同步完成）⇒ 本库同样不阻塞布局。
 *       **登记差异（非同口径）**：Qt 把子项带的渲染结果抓成前后两张 pixmap
 *       并做纵向滑动合成（`renderTreeToPixmapForAnimation` :3329 起、
 *       `drawAnimatedOperation` :3317-3327）。本框架**没有绘制中途的区域级
 *       离屏快照合成管线**（paintEvent 直接绘到目标图像；`XWidget_grab` /
 *       `XWidget_grab_2` 是独立的整控件/区域**重绘**入口，不能在 paintEvent
 *       内当滚动带快照用），且可见行集扁平（`xtv_rowLevel` 恒 0，未做 Qt
 *       viewItems 扁平化）⇒
 *       Qt 的动画带（`sum(itemHeight(child))`）在本视图恒为空矩形，
 *       `beginAnimatedOperation` 的 `if (!rect.isEmpty())`（:3309）
 *       会让 Qt **自己也不播动画**。故本库按「最小语义」把展开/折叠在
 *       本视图的**唯一可见差异**（分支带指示器的收起竖笔画）按同一
 *       250ms/InOutQuad 插值——叶子行（无子条目）不启动动画，与 Qt 的空
 *       带短路一致。
 */
void XTreeView_setAnimated(XTreeView* self, bool enable);
/** @brief 查询展开/收起动画开关（对标 isAnimated）。
 * @param self 目标视图。
 * @return 启用返回 true。
 */
bool XTreeView_isAnimated(const XTreeView* self);
/** @brief 设置条目文本自动换行（对标 setWordWrap；默认 false）。
 * @param self 目标视图。
 * @param on true 换行。
 * @return 无返回值。
 * @note [B18 2026-11-20] 已真消费（两项）：
 *       ① **绘制**：paintEvent 对第 0 列文本走 `XItemDelegate_drawText`
 *          的 `WrapText` 分支（XTextLayout 按列宽逐行排布；行数超出行高
 *          时按行矩形裁剪，不画到下一行）；
 *       ② **行高自适应**：`XTreeView_visualRect`/indexAt/绘制/滚动范围
 *          统一经 `xtv_rowHeightAt` 取行高——wrap 时按各可见列宽经
 *          `XItemDelegate_textHeight` 测内容高（逐行缓存 + 生成号失效）。
 *       **与 Qt 6.8 的登记差异**：Qt `QTreeView::wordWrap` 只换行、**不增高
 *       行**（qtreeview.cpp:912-923 文档明写 "the cell will not be expanded
 *       to fit all text"；indexRowSizeHint :3022 起（换行 TODO 注释
 *       :3057-3060）把 option.rect 宽置 -1
 *       并留 TODO「若要做换行需逐列设置列宽」；本机 Qt 6.8.0 探针：列宽 80
 *       时长文本行 wrap on/off 的 rowHeight/visualRect 高均 18）。本框架按
 *       任务书口径补齐该 TODO（与 XTableView 的 heightHintForIndex 口径同源，
 *       见 XTableView.h 的 setWordWrap @note），属**超集**：wrap=false 或
 *       uniformRowHeights=true 时回落统一行高（Qt 的 uniformRowHeights
 *       分支 itemHeight :3586-3587 同义）。
 */
void XTreeView_setWordWrap(XTreeView* self, bool on);
/** @brief 查询条目文本自动换行（对标 wordWrap）。
 * @param self 目标视图。
 * @return 换行返回 true。
 */
bool XTreeView_wordWrap(const XTreeView* self);
/** @brief 设置拖放悬停自动展开延时（对标 setAutoExpandDelay；默认 -1=禁用）。
 * @param self 目标视图。
 * @param delay 延时（毫秒；<0 禁用，0=尽快）。
 * @return 无返回值。
 * @note [B23 2026-11-20] **真消费**（此前仅状态存取）。Qt 6.8 的
 *       autoExpandDelay 是**拖放**悬停展开，不是指针悬停：
 *       - 属性文档（qtreeview.cpp:306-315）："The delay time before items
 *         in a tree are opened **during a drag and drop operation**"；<0
 *         不激活，缺省 -1。
 *       - 启表：QTreeView::dragMoveEvent（qtreeview.cpp:1292-1299），
 *         `autoExpandDelay >= 0` 即 `openTimer.start(autoExpandDelay, this)`
 *         （每条 DragMove 重启；单发 QBasicTimer，qtreeview_p.h:247）。
 *       - 到期：QTreeView::timerEvent（:1276-1284）——`state()==DraggingState`
 *         且光标仍在视口内才 `expand(indexAt(pos))`，随后停表。
 *       - HoverEnter/Leave/Move（:1305-1326 viewportEvent）**只更新
 *         hoverBranch 供绘制**，不启任何展开定时器（本机 Qt 6.8.0 offscreen
 *         探针：delay=200 合成 HoverEnter/HoverMove 到折叠行，400ms 后不展开；
 *         DragMove+DraggingState 同参数 450ms 内展开）。
 *       本实现同口径：dragMove 槽启表、timerEvent 到期按 DraggingState+
 *       视口内判定展开（复用 XTreeView_expand，行号取 indexAt）。
 * @note **登记差异**：Qt 到期读 `QCursor::pos()`（qtreeview.cpp:1277 实时
 *       光标），本框架无全局光标查询 API，改读**最近一条 DragMove 位置**
 *       （基类 dragMoveEvent 已缓存 m_dragPosX/Y，XAbstractItemView.h:243）；
 *       DragLeave 即复位 NoState（XAbstractItemView.c:3495），到期守卫的
 *       「拖放已离开视口」分支由状态位覆盖，与 Qt 的 contains 判定同效。
 */
void XTreeView_setAutoExpandDelay(XTreeView* self, int delay);
/** @brief 查询拖放悬停自动展开延时（对标 autoExpandDelay）。
 * @param self 目标视图。
 * @return 延时（毫秒；<0=禁用）；self 为 NULL 返回 -1。
 */
int XTreeView_autoExpandDelay(const XTreeView* self);

/* ==================== 行隐藏族（对标 QTreeView setRowHidden/isRowHidden） ==================== */

/** @brief 设置行隐藏（对标 setRowHidden；平行数组随模型行数同步）。
 * @param self 目标视图。
 * @param row 行号（<0 或越界忽略）。
 * @param hide true 隐藏（新增行默认可见）。
 * @return 无返回值（状态变化时请求一次重绘）。
 */
void XTreeView_setRowHidden(XTreeView* self, int row, bool hide);
/** @brief 查询行隐藏（对标 isRowHidden）。
 * @param self 目标视图。
 * @param row 行号。
 * @return 隐藏返回 true；越界或未建表返回 false。
 */
bool XTreeView_isRowHidden(const XTreeView* self, int row);

/* ==================== 跨列合并族（对标 QTreeView firstColumnSpanned） ==================== */

/** @brief 设置行首列跨全行宽（对标 setFirstColumnSpanned）。
 * @param self 目标视图。
 * @param row 行号（越界忽略；Qt `if (!index.isValid()) return;`）。
 * @param span 合并开关。
 * @return 无返回值（状态真变化时请求一次重绘）。
 * @note [第八波 TREE 2026-12-11] 真存储 + 消费：状态落在 m_firstColumnSpanned
 *       平行数组（随行状态数扩容，对标 Qt spanningIndexes 集合，
 *       qtreeview.cpp:617-637），同值早退（对齐 setRowHidden 同款口径）；
 *       测高缓存置脏（xtv_autoHeightsInvalidate）+ XWidget_update。
 *       消费：paintEvent/xtv_measureTreeRowContentHeight 中跨行首列按
 *       **视口全宽**测高与绘制（对齐 Qt drawRow 中 spanning 行只画首格、
 *       该格跨全列，qtreeview.cpp:1476/:3895）；其余列本库本就不绘（既有
 *       单列渲染口径）。**登记有界**：XTreeWidget 自有绘制/测高路径
 *       （xtw_itemHeightAt）不读本缓存，故派生宿主的跨行像素不消费；
 *       查询口仍逐行回显标记（两端共用同一数组）。
 */
void XTreeView_setFirstColumnSpanned(XTreeView* self, int row, bool span);
/** @brief 查询行首列是否跨全行宽（对标 isFirstColumnSpanned）。
 * @param self 目标视图。
 * @param row 行号。
 * @return 已跨行返回 true；越界/未建表返回 false（Qt 同义：空集合或空模型
 *         即 false，qtreeview.cpp:602-605）。
 */
bool XTreeView_isFirstColumnSpanned(const XTreeView* self, int row);

/* ==================== 表头对象挂接（对标 QTreeView setHeader/header） ==================== */

/** @brief 挂接水平表头对象（对标 setHeader；**接管**语义——见 @note）。
 * @param self 目标视图。
 * @param header 表头对象；NULL 为空操作（Qt `if (header == d->header ||
 *               !header) return;`）；方向非水平（0）忽略（对标 Qt 断言语义）。
 * @return 无返回值（挂接后请求一次重绘）。
 *
 * @note 对齐 Qt 6.8.0（qtreeview.cpp:272-304）：
 *       ① 构造即持有 header()——Qt 的 QTreeViewPrivate::initialize 建
 *       `new QHeaderView(Qt::Horizontal, q)`；本库同样在 init 内建
 *       m_defaultHeader（以视图为父、隐藏），XTreeView_header 恒非空；
 *       ② `setHeader(nullptr)` 是**空操作**（同 Qt）；
 *       ③ **所有权同 Qt**：新表头 setParent(this) 由视图接管（随视图析构
 *       释放）；旧表头若父为本视图则 delete，父不是本视图时只解除挂接；
 *       ④ 新表头尚无模型时挂视图模型 + 视图选择模型；随后按当前
 *       sortingEnabled 重建排序指示器接线。
 *       与 headerHidden 机制对接：挂接外部表头时以视图侧隐藏状态镜像
 *       其可见性；内建缺省表头恒隐藏（视图自绘表头带）。
 *       〔2026-11-23 C3 起由「借用」改为 Qt 接管语义，原借用扩展撤销〕
 */
void XTreeView_setHeader(XTreeView* self, XHeaderView* header);
/** @brief 查询挂接的表头对象（对标 header；**恒非空**）。
 * @param self 目标视图。
 * @return 表头对象借用指针；未挂接外部表头时返回内建缺省表头（对象
 *         归视图所有，不得释放；接管后的外部表头同样归视图所有）；
 *         self 为 NULL 返回 NULL。
 */
XHeaderView* XTreeView_header(const XTreeView* self);

/* ==================== 模型变化槽（对标 QAbstractItemView::dataChanged） ==================== */

/** @brief 数据变化槽（对标 dataChanged；区间重绘请求）。
 * @param self 目标视图。
 * @param topRow 起始行。 @param leftCol 起始列。
 * @param bottomRow 结束行（含）。 @param rightCol 结束列（含）。
 * @return 无返回值。
 * @note [第八波 TREE 2026-12-11] 改为**薄封装**：直接转调
 *       `XAbstractItemView_dataChanged_base(..., roles=0)` ⇒ 经虚表槽
 *       `EXAbstractItemView_DataChanged` 分派。本类已注册覆写槽
 *       `VXTreeView_dataChanged`：先置脏逐行测高缓存（对标 Qt
 *       QTreeView::dataChanged :642-685 的高度缓存刷新），再
 *       `XClass_Parent` 回落基类（保留 roles 差异门 / 区间编辑器刷新 /
 *       滚动条条件更新，对标 QAbstractItemView::dataChanged）。
 *       模型 dataChanged 信号路径也走同一覆写槽（基类 xaiv_dataChangedSlot
 *       按虚表分派），本类原「dataChanged → xtv_modelHeightSourceSlot」
 *       直连已去重（否则高度置脏做两遍）。Qt 中 dataChanged 由模型数据
 *       变化自动驱动；本库平铺模型下亦可在外部改模型数据后手动调用。
 */
void XTreeView_dataChanged(XTreeView* self, int topRow, int leftCol,
                           int bottomRow, int rightCol);

/* ==================== 信号（对标 QTreeView） ==================== */

/** @brief expanded(int) 信号（行由折叠变展开时发射；载荷：行号）。 */
void* XTreeView_expanded_signal(XTreeView* self, int row);
/** @brief collapsed(int) 信号（行由展开变折叠时发射；载荷：行号）。 */
void* XTreeView_collapsed_signal(XTreeView* self, int row);
/**
 * @brief columnResized(int,int,int) 信号句柄（对标 QTreeView::
 *        columnResized 受保护槽；载荷：列号、原宽、新宽）。
 * @note Qt 中为受保护槽（由内部表头 sectionResized 驱动；Qt 6.8.3
 *       qtreeview.h 无同名信号）；本实现列宽由视图自持，以
 *       setColumnWidth 实际变化为发射点，C 无访问分区故公开承载。
 */
void* XTreeView_columnResized_signal(XTreeView* self, int column,
                                     int oldSize, int newSize);
/**
 * @brief columnCountChanged(int,int) 信号句柄（对标 QTreeView::
 *        columnCountChanged 受保护槽；载荷：原列数、新列数）。
 * @note Qt 中为受保护槽（由表头 sectionCountChanged 驱动）；本实现以
 *       列状态表与模型列数（或按列访问需求）同步的长度变化为发射点。
 */
void* XTreeView_columnCountChanged_signal(XTreeView* self, int oldCount,
                                          int newCount);

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */

#endif /* XTREEVIEW_H */
