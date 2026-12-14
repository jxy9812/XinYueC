/**
 * @file       XTreeWidget.h
 * @brief      XTreeWidget 树控件（对标 Qt 6.8 QTreeWidget）。
 * @details    以 m_base 组合继承 XTreeView；持有树条目
 *             （XTreeWidgetItem：文本 + 子节点数组），自绘递归渲染
 *             （缩进 = 深度 × indentation）；提供 addTopLevelItem/
 *             insertTopLevelItem/topLevelItem/takeTopLevelItem/clear；
 *             便捷族覆盖平铺行模型子集（当前项/部件挂载/批量行/
 *             可视矩形/滚动/选中行数组/查找/排序/位置反查/表头
 *             文本批量），信号族提供行号载荷的
 *             点击/双击/按下/激活/进入/变更/展开/折叠/当前项/
 *             选择变化十项；便捷族剩余覆盖 expandItem/collapseItem
 *             （对接展开状态承载）、indexOfTopLevelItem/itemAbove/
 *             itemBelow（平铺行反查）、setColumnCount（列数状态
 *             承载）与 setHeaderLabel（单标签转发批量族）。
 *             setSelectionModel 虚槽覆写（对标 qtreewidget.cpp:3129-3136）：
 *             换挂**带选区**的选择模型按 Qt 补发一次 itemSelectionChanged
 *             （拒收/空选区不发；X 条目无独立 selected 标志，选区单一
 *             承载于选择模型）。
 * @note       模块总开关 XTABLEWIDGET_ON；XTreeWidget→XTreeView。
 * @note       [B19 2026-11-20] 派生宿主真消费 wordWrap / allColumnsShowFocus：
 *             自绘路径逐**可见行**（含子条目）按内容测高（与裸 XTreeView
 *             的 xtv_rowHeightAt 同口径：wrap 关回落统一行高；
 *             uniformRowHeights=true 时全部行走**首项**测高，对齐 Qt
 *             defaultItemHeight，qtreeview.cpp:3583-3589/:3462-3466），
 *             行 y 累计/visualItemRect/itemAt/滚动范围与
 *             绘制同源；allColumnsShowFocus=true 时在当前顶层行画跨视口宽
 *             焦点框，false 路径画当前单格框（门禁与裸视图一致）。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XTREEWIDGET_H
#define XTREEWIDGET_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XTreeView.h"
#include "XString.h"

#if XWIDGET_ON && XTABLEWIDGET_ON

/* ==================== 树条目 ==================== */

/** @brief 树条目（对标 QTreeWidgetItem；文本 + 子节点，对象拥有）。 */
typedef struct XAbstractItemModel XAbstractItemModel;

typedef struct XTreeWidgetItem
{
    XString* text;                /**< 列 0 文本（对象拥有）——单文本
                                       API 兼容层直达槽。 */
    XString** extraTexts;         /**< 列 1+ 逐列文本表（extraTexts[col-1]
                                       对应列 col；对象拥有；懒分配，
                                       未写入列保持 NULL）。 */
    struct XTreeWidgetItem** children; /**< 子节点数组（对象拥有）。 */
    struct XTreeWidgetItem* parent; /**< 父节点（借用；顶层为 NULL）。 */
    struct XTreeWidget* owner;    /**< 所属树控件（借用；未被树持有为
                                       NULL）。顶层挂载时写入、takeTopLevelItem
                                       时清空；仅用于 itemChanged(row) 的
                                       发射定位（子条目不挂 owner，平铺行
                                       模型无子行号）。 */
    /* [内存治理 2026-10-11] 短整型值：子节点数/容量、逐列文本表容量
       （计数/索引量级 ≤32767）收 int16_t；勾选态 0..2 收 uint8_t——
       全组无 -1 哨兵（已核对 XTreeWidget.c 全部赋值）。 */
    int16_t childCount;           /**< 子节点数。 */
    int16_t childCapacity;        /**< 子节点容量。 */
    int16_t extraTextCapacity;    /**< 逐列文本表容量（覆盖列 1..容量）；
                                       未分配为 0。 */
    uint8_t checkState;           /**< 勾选态（XItemCheckState：0 未选/
                                       1 部分/2 选中；列 0 指示器承载，
                                       对标 QTreeWidgetItem checkState）。 */
} XTreeWidgetItem;

/* ==================== 类定义 ==================== */
XCLASS_DEFINE_BEGING(XTreeWidget)
XCLASS_DEFINE_EXTEND_END(XTreeWidget, XTreeView)

/** @brief 树控件对象；m_base 必须是第一个成员（嵌 XTreeView）。 */
typedef struct XTreeWidget
{
    XTreeView m_base;             /**< 基类成员；必须是第一个。 */
    /* 指针组（8B 对齐）。 */
    XTreeWidgetItem** m_topItems; /**< 顶层条目数组（对象拥有）。 */
    XWidget*** m_cellWidgets;     /**< 单元格部件表：行指针数组 → 每行
                                       列指针表（下标 [row][column]）；
                                       表本身对象拥有，部件为借用
                                       （生命周期由调用方管理）。 */
    XAbstractItemModel* m_bridgeModel; /**< 内建模型桥（四期②；行=顶层行、
                                       列=列号，与条目文本同步；对象拥有）。 */
    bool* m_topExpanded;          /**< 顶层行展开状态表（平行数组，下标与
                                       m_topItems 对齐；对象拥有）。默认
                                       展开（与历史"子树恒绘制"行为一致）；
                                       指示器点击/双击切换时发射
                                       itemExpanded/itemCollapsed。 */
    XString** m_headerLabels;     /**< 表头文本表（对象拥有；便捷族
                                       setHeaderLabels 承载，下标=
                                       列号；倍增扩容、新增区清零）。 */
    XTreeWidgetItem* m_invisibleRoot; /**< 不可见根条目（对标
                                       invisibleRootItem；对象拥有；
                                       init 创建）。其 children 借用
                                       m_topItems 顶层存储（唯一例外于
                                       "children 对象拥有"约定），经
                                       xtw_syncRoot/addChild 钩子双向
                                       同步；对它的增删即顶层增删。 */
    XTreeWidgetItem* m_headerItem;    /**< 表头条目（对标 headerItem；
                                       对象拥有；init 创建失败为 NULL）。
                                       逐列文本即各列表头（Qt 语义）；
                                       m_headerLabels 是绘制缓存，随
                                       setHeaderLabels/setHeaderItem/
                                       setColumnCount 同步。 */
    /* [内存治理 2026-10-11] 短整型值：条目/容量/表头/列数计数索引
       收 int16_t；-1/-2 哨兵（sortColumn=-1 未排序、enteredRow=-2
       未进入）依赖有符号语义，int16_t 保留。 */
    int16_t m_topCount;           /**< 顶层条目数。 */
    int16_t m_topCapacity;        /**< 顶层条目容量。 */
    int16_t m_cellRowCapacity;    /**< 部件表行容量（与 m_topCapacity
                                       经 xtw_ensureTop 同步扩容）。 */
    int16_t m_cellColCapacity;    /**< 部件表每行列容量（列越界时按
                                       xtw_ensureCols 模式倍增扩容）。 */
    int16_t m_sortColumn;         /**< 最近排序列（便捷族 sortItems 承载；
                                       **缺省 0**，对齐 Qt sortColumn
                                       qtreewidget.h:266）。 */
    int16_t m_sortOrder;          /**< 最近排序序：0=升序，1=降序。 */
    int16_t m_enteredRow;         /**< 上次发射 itemEntered 的顶层行号；
                                       -2=尚未进入任何行（同 XListWidget
                                       差分口径）。 */
    int16_t m_topExpCapacity;     /**< 展开状态表容量（与 m_topCapacity
                                       经 xtw_ensureTop 同步扩容）。 */
    int16_t m_headerCount;        /**< 已设置表头文本数（历史最大写入
                                       个数；查询承载用）。 */
    int16_t m_headerCapacity;     /**< 表头文本表容量。 */
    int16_t m_columnCount;        /**< 列数承载（setColumnCount 承载；
                                       默认 1；>1 时单元格部件列容量经
                                       xtw_ensureCellCols 同步扩容；
                                       自绘仍为单文本列渲染）。 */
    /* [B19 2026-11-20] wordWrap 逐可见行测高缓存（**尾部追加**；init 整清）。
     * 规则：结构体新增字段一律尾部追加（AGENTS.md 结构体初值铁律），
     * 本批通过文件级负数组布局断言锁死「追加在 m_columnCount 之后」。
     * 语义：wordWrap=true 且 uniformRowHeights=false 时，每一可见行
     * （顶层条目及其展开子条目，前序序号即下标）按内容测高并缓存；
     * 生成号覆盖视图宽/列宽/列隐藏/**解析后字体**（家族/样式名/点大/
     * 像素大/字重/样式/拉伸/字母与词间距）/缩进/行高/条目指针/深度/
     * 勾选态/逐列文本，命中即返回。0 生成号是「永不命中」哨兵；容量
     * 上限 32767 行（超出退化为逐次测量，不溢出/不误截断）。 */
    int16_t* m_wrapHeights;       /**< 逐可见行测高缓存（像素；对象拥有）。 */
    uint32_t* m_wrapStamps;       /**< 逐可见行缓存生成号（对象拥有）。 */
    int16_t m_wrapHeightCount;    /**< 缓存逻辑长度。 */
    int16_t m_wrapHeightCapacity; /**< 缓存容量。 */
} XTreeWidget;

/* ==================== 生命周期 ==================== */

XVtable* XTreeWidget_class_init(void);
/** @brief 初始化树控件。
 * @param self 目标控件；不可为 NULL。
 * @param parent 父控件借用指针；可为 NULL。
 * @param flags 窗口标志。
 * @return 无返回值。
 */
void XTreeWidget_init(XTreeWidget* self, XWidget* parent,
                      XWidgetFlags flags);
/** @brief 使用指定内存类型创建树控件。
 * @param memory 内存类型。
 * @param parent 父控件借用指针。
 * @param flags 窗口标志。
 * @return 新建对象；失败 NULL。
 */
XTreeWidget* XTreeWidget_create_ex(XMemoryType memory, XWidget* parent,
                                   XWidgetFlags flags);
#define XTreeWidget_create(parent, flags) \
    XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))

/* ==================== 条目（对标 QTreeWidget） ==================== */

/** @brief 创建树条目（文本 + 父节点；对标 new QTreeWidgetItem）。
 * @param text 借用 XString*；可为 NULL（空文本）。
 * @param parent 父条目借用指针；NULL=顶层（由 addTopLevelItem 挂接）。
 * @return 新建条目（堆；由树或调用方 delete）。
 */
XTreeWidgetItem* XTreeWidgetItem_create(const XString* text,
                                        XTreeWidgetItem* parent);
/** @brief 创建树条目（UTF-8 兼容重载）。 */
XTreeWidgetItem* XTreeWidgetItem_create_2(const char* text,
                                          XTreeWidgetItem* parent);
/** @brief 释放树条目及其子树。
 * @param item 目标条目；可为 NULL。
 * @return 无返回值。
 */
void XTreeWidgetItem_delete(XTreeWidgetItem* item);
/** @brief 读取条目文本（内部借用 XString*；不得释放）。 */
const XString* XTreeWidgetItem_text(const XTreeWidgetItem* item);
/** @brief 读取条目文本（UTF-8 借用）。 */
const char* XTreeWidgetItem_text_2(const XTreeWidgetItem* item);
/** @brief 设置条目文本（XString 主版本）。
 * @param item 目标条目。
 * @param text 借用 XString*；可为 NULL（清空）。
 * @return 无返回值。
 */
void XTreeWidgetItem_setText(XTreeWidgetItem* item, const XString* text);
/** @brief 设置条目文本（UTF-8 兼容重载，转发主版本）。 */
void XTreeWidgetItem_setText_2(XTreeWidgetItem* item, const char* text);
/** @brief 读取指定列文本（内部借用 XString*；不得释放）。
 * @param item   目标条目；可为 NULL。
 * @param column 列号（0=主文本兼容槽；>=1 走逐列表）。
 * @return 借用文本指针；未写入或参数非法返回 NULL。
 */
const XString* XTreeWidgetItem_textAt(const XTreeWidgetItem* item,
                                      int column);
/** @brief 读取指定列文本（UTF-8 借用）。
 *
 *        语义对齐 Qt `QTreeWidgetItem::text(column)`（qtreewidget.h:68）：
 *        **未写入/越界列返回空串**（Qt 返回空 QString；C 侧 UTF-8 访问
 *        以 "" 承载，调用方可直接 strcmp/strlen）。需要区分「无值」时用
 *        XTreeWidgetItem_textAt 的 NULL 返回（等价 Qt 的 null QString）。
 *
 * @param item 目标条目；可为 NULL（返回 ""）。
 * @param column 列号（<0 或未写入返回 ""）。
 * @return 文本的 UTF-8 借用指针（不得释放）。
 */
const char* XTreeWidgetItem_textAt_2(const XTreeWidgetItem* item,
                                     int column);
/** @brief 设置指定列文本（XString 主版本）。
 * @param item   目标条目；可为 NULL（NULL 不执行操作）。
 * @param column 列号；<0 忽略。列 0 转发 XTreeWidgetItem_setText。
 * @param text   借用 XString*；可为 NULL（清空该列）。
 * @return 无返回值；顶层挂载条目内容变化发射 itemChanged(row)。
 */
void XTreeWidgetItem_setTextAt(XTreeWidgetItem* item, int column,
                               const XString* text);
/** @brief 设置指定列文本（UTF-8 兼容重载，转发主版本）。 */
void XTreeWidgetItem_setTextAt_2(XTreeWidgetItem* item, int column,
                                 const char* text);
/** @brief 读取条目勾选态（列 0 指示器；对标 QTreeWidgetItem::
 *          checkState(0)）。
 * @param item 目标条目；可为 NULL。
 * @return XItemCheckState 值；item 为 NULL 返回 Unchecked。
 */
int XTreeWidgetItem_checkState(const XTreeWidgetItem* item);
/** @brief 设置条目勾选态（列 0 指示器）。
 * @param item  目标条目；可为 NULL（NULL 不执行操作）。
 * @param state XItemCheckState 值（0/1/2；越界钳为 Unchecked）。
 * @return 无返回值；顶层挂载条目变化发射 itemChanged(row)。
 */
void XTreeWidgetItem_setCheckState(XTreeWidgetItem* item, int state);
/** @brief 追加子条目。
 * @param item 目标条目。
 * @param child 子条目（所有权转移给 item）。
 * @return 成功返回 true。
 */
bool XTreeWidgetItem_addChild(XTreeWidgetItem* item,
                              XTreeWidgetItem* child);
/** @brief 查询子条目数。 @param item 目标条目。 @return 子条目数。 */
int XTreeWidgetItem_childCount(const XTreeWidgetItem* item);
/** @brief 读取子条目。 @param item 目标条目。 @param index 序号。 @return 借用指针。 */
XTreeWidgetItem* XTreeWidgetItem_child(const XTreeWidgetItem* item,
                                       int index);
/** @brief 子条目序号（对标 QTreeWidgetItem::indexOfChild）。
 * @param item 父条目；可为 NULL。
 * @param child 目标子条目；可为 NULL。
 * @return 子序号；非子条目、父为空或 child 为空返回 -1（Qt 同）。
 */
int XTreeWidgetItem_indexOfChild(const XTreeWidgetItem* item,
                                 const XTreeWidgetItem* child);
/** @brief 条目列数（对标 QTreeWidgetItem::columnCount）。
 * @param item 目标条目；可为 NULL（返回 0）。
 * @return 列数（含列 0 主文本；列 1+ 懒分配，取最右非空列号 + 1；
 *         一列未写时按 1 列）。
 */
int XTreeWidgetItem_columnCount(const XTreeWidgetItem* item);

/** @brief 追加顶层条目。
 * @param self 目标控件。
 * @param item 条目（所有权转移给树）。
 * @return 成功返回 true。
 */
bool XTreeWidget_addTopLevelItem(XTreeWidget* self, XTreeWidgetItem* item);
/** @brief 插入顶层条目。
 * @param self 目标控件。
 * @param index 插入位置（0 起）。
 * @param item 条目（所有权转移给树）。
 * @return 成功返回 true。
 */
bool XTreeWidget_insertTopLevelItem(XTreeWidget* self, int index,
                                    XTreeWidgetItem* item);
/** @brief 读取顶层条目。 @param self 目标控件。 @param index 序号。 @return 借用指针。 */
XTreeWidgetItem* XTreeWidget_topLevelItem(const XTreeWidget* self, int index);
/** @brief 查询顶层条目数。 @param self 目标控件。 @return 顶层条目数。 */
int XTreeWidget_topLevelItemCount(const XTreeWidget* self);
/** @brief 不可见根条目（对标 invisibleRootItem）。
 * @param self 目标控件。
 * @return 哨兵根条目借用指针；self 为空返回 NULL。
 * @note Qt 语义：根条目承载全部顶层条目，child(i) 即 topLevelItem(i)，
 *       对其 addChild 的条目成为顶层条目（所有权转入控件）。本库实现
 *       为 children 借用顶层存储的哨兵（构造时创建），经双向同步保证
 *       与 topLevelItem 族一致；对哨兵调用 XTreeWidgetItem_delete 由
 *       控件析构负责，调用方不得删除。 */
XTreeWidgetItem* XTreeWidget_invisibleRootItem(const XTreeWidget* self);
/** @brief 索引 → 条目（对标 itemFromIndex；索引=indexFromItem 约定的
 *        顶层行号，恒等简化）。
 * @param self 目标控件。
 * @param row 顶层行号。
 * @return 借用指针；越界或 self 为空返回 NULL。
 */
XTreeWidgetItem* XTreeWidget_itemFromIndex(const XTreeWidget* self, int row);
/** @brief 移除顶层条目（所有权归还调用方）。
 * @param self 目标控件。
 * @param index 序号。
 * @return 被移除条目；越界返回 NULL。
 */
XTreeWidgetItem* XTreeWidget_takeTopLevelItem(XTreeWidget* self, int index);
/** @brief 清空全部条目（同时释放单元格部件表、复位当前索引为 -1）。
 * @param self 目标控件。 */
void XTreeWidget_clear(XTreeWidget* self);

/* ==================== 便捷族第一波（平铺行模型，对标 QTreeWidget） ==================== */

/** @brief 查询当前条目行号（对标 currentItem；行模型下以行号承载）。
 * @param self 目标控件。
 * @return 当前行号（取基类当前索引；越界或无当前项返回 -1）。
 */
int XTreeWidget_currentItem(const XTreeWidget* self);
/** @brief 设置当前条目并滚动至可见（对标 setCurrentItem）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号；越界忽略）。
 * @return 无返回值。
 * @note 行号基于平铺顶层行（与 addTopLevelItems 家族同一行序）；
 *       当前索引固定写第 0 列，经基类 XAbstractItemView 承载，
 *       鼠标命中亦写同一状态。滚动按本控件行高/缩进几何计算
 *       EnsureVisible 语义（不依赖基类固定网格 visualRect）。
 */
void XTreeWidget_setCurrentItem(XTreeWidget* self, int row);
/** @brief 设置当前条目/列并按显式选择命令更新选区（对标
 *        `QTreeWidget::setCurrentItem(item, column, command)` 重载，
 *        qtreewidget.h:260）。
 *
 *        语义：以 command 直接调选择模型 setCurrentIndex（不再按选择
 *        模式分派）：NoUpdate 只移当前项、Clear/ClearAndSelect 先清选区、
 *        Select/Deselect/Toggle 并入/移出/翻转。列号越界收敛为 0；
 *        行号越界=无效条目（清当前项，同 Qt setCurrentItem(nullptr)）。
 *        有效行按本控件行几何滚动 EnsureVisible。
 *
 * @param self 目标控件；NULL 无操作。
 * @param row 行号（平铺顶层行号）。
 * @param column 列号。
 * @param command XItemSelectionModelSelectionFlag 位组合。
 * @return 无返回值。
 */
void XTreeWidget_setCurrentItem_2(XTreeWidget* self, int row, int column,
                                  int command);
/** @brief 读取单元格挂载部件（对标 itemWidget）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号）。
 * @param column 列号。
 * @return 部件借用指针（所有权仍属调用方，树不删除）；
 *         越界或未挂载返回 NULL。
 */
XWidget* XTreeWidget_itemWidget(const XTreeWidget* self, int row,
                                int column);
/** @brief 挂载单元格部件（对标 setItemWidget；三维承载 [行][列]→部件）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号；越界忽略）。
 * @param column 列号（<0 忽略；超出列容量时按倍增模式扩容全部行表）。
 * @param widget 部件借用指针；树不取得所有权、不重设父控件、
 *               不负责删除（同 removeItemWidget 置 NULL 语义配套）。
 * @return 无返回值。
 * @note 部件表行容量与顶层条目数组同步扩容；尚未挂过部件的行懒分配
 *       列指针表。列数变化入口（未来 setColumnCount 族）应调用同一
 *       列扩容辅助以保持各行列容量一致。
 */
void XTreeWidget_setItemWidget(XTreeWidget* self, int row, int column,
                               XWidget* widget);
/** @brief 移除单元格挂载部件（对标 removeItemWidget；置 NULL）。
 * @param self 目标控件。
 * @param row 行号。
 * @param column 列号。
 * @return 无返回值。
 * @note 仅将承载指针置 NULL（部件为借用，不删除、不改父控件）；
 *       越界或该格无挂载为无操作。
 */
void XTreeWidget_removeItemWidget(XTreeWidget* self, int row, int column);

/* ==================== 持久编辑器（对标 QTreeWidget 同名三件套） ==================== */

/** @brief 为单元格打开持久编辑器（对标 openPersistentEditor(item, column)）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号；越界忽略）。
 * @param column 列号（<0 忽略）。
 * @return 无返回值（状态变化时请求一次重绘）。
 * @note 行模型下条目即顶层行号 ⇒ 转发基类
 *       XAbstractItemView_openPersistentEditor(row, column)。
 */
void XTreeWidget_openPersistentEditor(XTreeWidget* self, int row, int column);
/** @brief 关闭单元格持久编辑器（对标 closePersistentEditor(item, column)）。
 * @param self 目标控件。
 * @param row 行号（越界忽略）。
 * @param column 列号（<0 忽略）。
 * @return 无返回值（状态变化时请求一次重绘）。
 */
void XTreeWidget_closePersistentEditor(XTreeWidget* self, int row, int column);
/** @brief 查询单元格持久编辑器是否打开（对标 isPersistentEditorOpen(item, column)）。
 * @param self 目标控件。
 * @param row 行号。
 * @param column 列号。
 * @return 打开返回 true；未打开、越界或 self 为空返回 false。
 */
bool XTreeWidget_isPersistentEditorOpen(const XTreeWidget* self, int row,
                                        int column);
/** @brief 批量追加文本行（对标 addTopLevelItems 便捷形态）。
 * @param self 目标控件。
 * @param texts UTF-8 文本数组（借用；元素可为 NULL=空文本行）。
 * @param count 文本个数（<=0 忽略）。
 * @return 成功追加的行数；分配中途失败即停止（返回已追加数）。
 */
int XTreeWidget_addTopLevelItems(XTreeWidget* self,
                                 const char* const* texts, int count);
/** @brief 批量插入文本行（对标 insertTopLevelItems 便捷形态）。
 * @param self 目标控件。
 * @param index 插入位置（0 起；>行数或 <0 返回 0）。
 * @param texts UTF-8 文本数组（借用；元素可为 NULL=空文本行）。
 * @param count 文本个数（<=0 返回 0）。
 * @return 成功插入的行数；分配中途失败即停止（返回已插入数）。
 */
int XTreeWidget_insertTopLevelItems(XTreeWidget* self, int index,
                                    const char* const* texts, int count);
/** @brief 查询条目可视矩形（对标 visualItemRect；基于行高/缩进几何）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号）。
 * @return 视图坐标矩形；越界返回全零矩形。
 * @note 几何与自绘一致：y 按之前各可见行（展开态子树行，含子条目）
 *       逐行累计其**有效行高**、高 = 本行有效行高；顶层行深度 0 故
 *       x=0、宽=控件宽，缩进（indentation）预留给子行几何。表头
 *       不占行带。行折叠时折叠行的子树不参与累计。[B19 2026-11-20]
 *       wordWrap=true 时有效行高按内容自适应；uniformRowHeights=true
 *       时全部行走首项测高（Qt defaultItemHeight 口径），与绘制/itemAt/
 *       滚动范围同一行走累加函数。
 */
XRect XTreeWidget_visualItemRect(const XTreeWidget* self, int row);
/** @brief 查询当前排序列（对标 sortColumn）。
 * @param self 目标控件。
 * @return 当前排序列（Qt 缺省 **0**，qtreewidget.h:266；Qt 6.8.0 实测
 *         新建 QTreeWidget sortColumn()==0 且表头 sort indicator 在第 0 段）。
 * @note 承载为本控件 m_sortColumn/m_sortOrder（便捷族 sortItems 落地时
 *       写入；XTreeView 基类无排序列字段，不对接表视图字段）。
 */
int XTreeWidget_sortColumn(const XTreeWidget* self);
/** @brief 查询当前列号（对标 QTreeWidget::currentColumn）。
 * @param self 目标控件。
 * @return 当前条目列号；无当前条目或 self 为空返回 -1（Qt 6.8.0 实测：
 *         空树 -1，setCurrentItem(item) 后为 0）。
 */
int XTreeWidget_currentColumn(const XTreeWidget* self);

/* ==================== 信号族（对标 QTreeWidget，行号载荷平铺子集） ==================== */

/** @brief itemClicked(row) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号）。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：鼠标左键按下命中条目行路径（先 itemPressed 后
 *       itemClicked，同 XTableWidget 约定）；点在展开指示器上时切换
 *       展开而不发射本信号。
 */
void* XTreeWidget_itemClicked_signal(XTreeWidget* self, int row);
/** @brief itemDoubleClicked(row) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号）。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：鼠标左键双击命中条目行路径（随后按
 *       expandsOnDoubleClick 切换展开、发射 itemActivated）。
 */
void* XTreeWidget_itemDoubleClicked_signal(XTreeWidget* self, int row);
/** @brief itemPressed(row) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号）。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：鼠标左键按下命中条目行路径（先于 itemClicked）。
 */
void* XTreeWidget_itemPressed_signal(XTreeWidget* self, int row);
/** @brief itemActivated(row) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号）。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：① 双击激活路径（对标 Qt 平台双击激活语义，
 *       XTreeWidget.c 的 VXTreeWidget_mouseDoubleClickEvent）；
 *       ② [B22 2026-11-20] 键盘激活路径：当前项上按 Enter/Return
 *       （非编辑态）发射，载荷=当前顶层行（Qt 6.8
 *       qabstractitemview.cpp:2544-2554 发 activated → qtreewidget.cpp:
 *       2589-2590 转 itemActivated → qtreewidget.cpp:2327-2331 载荷
 *       item+column；本控件载荷只带行号）。两条路径互不重复发
 *       （键盘与双击是两种激活，Qt 亦然）。
 */
void* XTreeWidget_itemActivated_signal(XTreeWidget* self, int row);
/** @brief itemEntered(row) 信号（鼠标进入新顶层行时发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号）。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：mouseMoveEvent 悬停进入新顶层行（m_enteredRow
 *       差分判重；命中几何与点击同走 xtw_rowAtY 展开态行带）。
 */
void* XTreeWidget_itemEntered_signal(XTreeWidget* self, int row);
/** @brief itemChanged(row) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号）。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：条目文本变化路径——顶层条目经
 *       XTreeWidgetItem_setText/_2 改文本后按其 owner 定位行号发射；
 *       子条目（平铺行模型无子行号）与未挂树的条目不发射。
 *       编辑器路径（editItem）建立后为第二发射点。
 */
void* XTreeWidget_itemChanged_signal(XTreeWidget* self, int row);
/** @brief itemExpanded(row) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号）。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：顶层行展开指示器点击/双击切换由折叠变展开路径
 *       （独立于基类 XTreeView 的 expanded(row)：基类展开族按模型行
 *       承载，本控件条目树未接模型，故在本控件内独立承载与发射）。
 *       无子条目的行不切换、不发射。
 */
void* XTreeWidget_itemExpanded_signal(XTreeWidget* self, int row);
/** @brief itemCollapsed(row) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号）。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：顶层行展开指示器点击/双击切换由展开变折叠路径
 *       （独立承载说明同 itemExpanded）；折叠后子树停止绘制。
 */
void* XTreeWidget_itemCollapsed_signal(XTreeWidget* self, int row);
/** @brief currentItemChanged(current, previous) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param current 当前行号（无当前项为 -1）。
 * @param previous 前当前行号（无前当前项为 -1）。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：setCurrentItem 当前项变化路径、鼠标按下换当前项
 *       路径、clear 使当前项失效路径。
 */
void* XTreeWidget_currentItemChanged_signal(XTreeWidget* self, int current,
                                            int previous);
/** @brief itemSelectionChanged() 信号（调用即发射并返回地址；无载荷）。
 * @param self 目标控件。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：选择集合变化路径——setCurrentItem/鼠标按下的
 *       选择联动（行首次进入选择集合时发射）与 clear 的选择清空；
 *       NoSelection 模式不发射。
 */
void* XTreeWidget_itemSelectionChanged_signal(XTreeWidget* self);

/* ==================== 数据便捷族第二波（平铺行模型） ==================== */

/** @brief 查询列数（对标 columnCount）。
 * @param self 目标控件。
 * @return 列数（m_columnCount 承载；默认 1）。
 * @note 对接 setColumnCount 状态承载：默认 1（同 Qt 新建 QTreeWidget
 *       的默认列数，行为不变）；setColumnCount 可改写，自绘当前仍为
 *       平铺单文本列渲染（每行一次 drawText），多列渲染待列绘制路径
 *       建立后接入；单元格挂载部件（setItemWidget）的列容量是承载
 *       容量、非显示列数。
 */
int XTreeWidget_columnCount(const XTreeWidget* self);
/** @brief 触发条目编辑（对标 editItem → edit(index)）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号；越界忽略）。
 * @param column 列号（<0 或 >=columnCount 忽略）。
 * @return 无返回值。
 * @note 转发 XAbstractItemView_edit（编辑闭环；P0-30 2026-11-12 接通，
 *       此前头注「尚无编辑器/委托机制」已过期）。是否真开编辑器由
 *       itemsEditable/editTriggers 与模型 flags 门禁决定，与
 *       XListWidget_editItem / XTableWidget_editItem 同一口径；编辑器
 *       几何走继承的 VXTreeView_visualRect。条目文本变化后的
 *       itemChanged(row) 由条目文本 setter 发射（对齐 Qt）。
 */
void XTreeWidget_editItem(XTreeWidget* self, int row, int column);
/** @brief 条目 → 行号（对标 indexFromItem；行号即索引，恒等简化）。
 * @param self 目标控件。
 * @param item 目标条目（借用）。
 * @return 平铺顶层行号；未挂树、为子条目或 self 为 NULL 返回 -1。
 * @note 平铺行模型下索引即行号（恒等映射，无独立 QModelIndex）；
 *       仅顶层条目参与映射。
 */
int XTreeWidget_indexFromItem(const XTreeWidget* self,
                              const XTreeWidgetItem* item);
/** @brief 滚动使指定条目可见（对标 scrollToItem）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号；越界忽略）。
 * @return 无返回值。
 * @note 与 setCurrentItem 同一滚动机制（EnsureVisible 语义）；行 y
 *       按展开态子树累计行数计算（同 visualItemRect 口径）。
 */
void XTreeWidget_scrollToItem(XTreeWidget* self, int row);
/** @brief 读取选中行号数组（对标 selectedItems）。
 * @param self 目标控件。
 * @param outRows 选中行号输出数组（调用方分配）；可为 NULL。
 * @param maxCount 输出数组容量；<=0 表示只统计不写出。
 * @return 选中行数（写出个数）；返回值可能大于 maxCount 表示截断。
 *         self 为 NULL 返回 0。
 * @note 选择集合由基类选择模型承载（行,0）；鼠标按下/setCurrentItem
 *       的 SelectCurrent 联动写入。
 */
int XTreeWidget_selectedItems(const XTreeWidget* self, int* outRows,
                              int maxCount);

/* ==================== 便捷族二（查找/排序/命中/表头，对标 QTreeWidget） ==================== */

/** @brief 按文本查找条目（对标 findItems）。
 * @param self 目标控件。
 * @param text 匹配文本（UTF-8 借用；NULL 返回 0）。
 * @param flags 位标志：bit0(值1)=精确相等（MatchExactly），0=包含子串
 *              （MatchContains）；bit1(值2)=递归子树（对应 Qt
 *              MatchRecursive）。均区分大小写，其余位按 0 处理。
 * @param outRows 命中行号输出数组（调用方分配）；可为 NULL（只统计）。
 * @param maxCount 输出数组容量；<=0 表示只统计不写出。
 * @return 命中总数（可能大于 maxCount 表示输出被截断）；self 为 NULL
 *         或 text 为 NULL 返回 0。
 * @note [第八波 TREE 2026-12-11] **缺省只搜顶层**：Qt 6.8 QTreeWidget::
 *       findItems（qtreewidget.cpp:3082-3093）把 flags 原样交给
 *       QAbstractItemModel::match，`MatchRecursive` 未置位时只遍历
 *       起始父节点（顶层）的子行（qabstractitemmodel.cpp:2513-2534 的
 *       `bool recurse = flags.testAnyFlag(Qt::MatchRecursive)`）⇒
 *       缺省非递归，置 bit1=2 才递归子条目。改前 X 恒递归整树（超集），
 *       依赖旧递归口径的调用点必须显式传 2。行号为全树前序序号：
 *       非递归遍历下顶层条目按 0..m_topCount-1 命中；递归时子条目按其
 *       前序序号承载（平铺行模型无子行号）。
 */
int XTreeWidget_findItems(const XTreeWidget* self, const char* text,
                          int flags, int* outRows, int maxCount);
/** @brief 按列文本排序条目（对标 sortItems；冒泡实现）。
 * @param self 目标控件。
 * @param column 排序列（列 0 = 条目自身文本；列 1+ = extraTexts 槽文本；
 *               越界列视为 ""）。
 * @param order 排序序：0=升序（AscendingOrder），1=降序
 *              （DescendingOrder）；其余值忽略。
 * @return 无返回值。
 * @note 整行数据随动重排：条目指针（连同其子树）、单元格挂载部件
 *       行表、展开状态表三者整体换位（平行数组行下标对齐不破坏）。
 *       排序键为该列 UTF-8 文本 XStrcmp（空文本视为 ""），稳定冒泡、
 *       相等不换位。结果写入 m_sortColumn/m_sortOrder（sortColumn
 *       读取）。
 * @note 〔2026-11-21 修正〕① 排序键**按给定列**取（此前文档写"恒单
 *       文本列仅 0 有效"与实现不符——控件支持多列，extraTexts 槽可写
 *       列 1+）；② **子条目递归排序**（对标 Qt
 *       `rootItem->sortChildren(column, order, true)`，qtreewidget.cpp:559）
 *       ——此前只排顶层行；③ **选区与当前项随条目重排**（对标 Qt
 *       `changePersistentIndexList`，qtreewidget.cpp:322）——此前选择
 *       留在旧行号、变成别的条目；迁移**静默**（Qt 选择模型在
 *       `_q_layoutChanged` 竖排提示分支只重排不发信号，
 *       qitemselectionmodel.cpp:1005-1057）。
 */
void XTreeWidget_sortItems(XTreeWidget* self, int column, int order);

/* 注：顶层行列文本写入 = XTreeWidgetItem_setTextAt_2(
 *   XTreeWidget_topLevelItem(self,row), column, text)
 * （2026-11-13 P2-39 删除行级便捷转发 setTextAt_2，附带消掉孤立
 * _2 后缀；条目级入口为本族唯一形态）。 */
/** @brief 位置反查行号（对标 itemAt）。
 * @param self 目标控件。
 * @param x 控件内容坐标 x（同 mousePressEvent 命中坐标口径）。
 * @param y 控件内容坐标 y。
 * @return 平铺顶层行号；越界（x/y 为负、x 超控件宽、y 超出行带
 *         总高）返回 -1。
 * @note 几何与自绘/鼠标命中同一口径：行带 y 按之前各可见行（展开态
 *       子树行，含子条目）逐行有效高累计（折叠行的子树不占位；[B19]
 *       wordWrap=true 时有效高按内容自适应），表头不占行带。
 *       基类 XTreeView 的 indexAt 按内部 m_model 固定网格反推，与
 *       本控件条目树几何不一致，故不走基类虚槽分派。
 */
int XTreeWidget_itemAt(const XTreeWidget* self, int x, int y);
/** @brief 批量设置表头文本（对标 setHeaderLabels）。
 * @param self 目标控件。
 * @param labels UTF-8 表头文本数组（借用；元素可为 NULL=空文本）。
 * @param count 文本个数（<=0 忽略）。
 * @return 无返回值。
 * @note 写入表头条目自身的列文本（Qt headerItem()->setText(i,label)，
 *       qtreewidget.cpp:2818-2826）并同步绘制缓存 m_headerLabels。
 *       **列数不足时按 Qt 口径增长**（`if (columnCount() < labels.size())
 *       setColumnCount(labels.size())`），不缩减。clear 不清除表头文本
 *       （Qt 同语义：clear 只移除条目与选择）。
 */
void XTreeWidget_setHeaderLabels(XTreeWidget* self,
                                 const char* const* labels, int count);
/** @brief 设置单条表头文本（对标 setHeaderLabel；转发 setHeaderLabels）。
 * @param self 目标控件。
 * @param label 表头文本（UTF-8 借用；NULL=空文本）。
 * @return 无返回值。
 * @note 便捷转发：以单元素数组走 setHeaderLabels 同一承载（首次写入
 *       创建存储、重复写入就地覆写）；渲染待表头绘制路径建立后接入。
 */
void XTreeWidget_setHeaderLabel(XTreeWidget* self, const char* label);
/** @brief 读取指定列表头文本（对标 headerItem()->text(column) 便捷化）。
 * @param self 目标控件。
 * @param column 列号。
 * @return UTF-8 文本借用指针；未设置或越界返回空串。
 * @note 事实源是**表头条目自身的列文本**（Qt headerItem()->text(column)，
 *       qtreewidget.h:252）；m_headerLabels 只是绘制路径缓存，两处由
 *       setHeaderLabels/setHeaderItem/setColumnCount 同步。
 */
const char* XTreeWidget_headerLabel(const XTreeWidget* self, int column);
/** @brief 表头条目（对标 headerItem）。
 * @param self 目标控件。
 * @return 表头条目借用指针；init 创建（构造失败为 NULL）。
 * @note 对齐 Qt：表头条目**构造即存在**（QTreeModel 的 headerItem），
 *       各列标签取 `headerItem()->text(column)`（列 0 = 条目自身文本，
 *       不是子条目）。setHeaderLabels/setColumnCount 写入该条目的列文本；
 *       setHeaderItem 接管所有权并按条目列数同步 columnCount。
 */
XTreeWidgetItem* XTreeWidget_headerItem(const XTreeWidget* self);
/** @brief 设置表头条目（对标 setHeaderItem；控件接管所有权）。
 * @param self 目标控件。
 * @param item 新表头条目（移交所有权；**条目自身的逐列文本成为各列表头**
 *             ——对齐 Qt `setHeaderItem` 的 "The label for each column in
 *             the header is supplied by the corresponding label in the item"，
 *             qtreewidget.cpp:2779-2807；item 为 NULL 时忽略）。
 * @return 无返回值（成功时请求一次重绘）。
 * @note 旧表头条目由控件删除；item 后续随控件析构，调用方不得重复
 *       删除。列数按 item->columnCount() 同步（Qt 同：先 beginInsert/
 *       RemoveColumns 再换条目）。
 */
void XTreeWidget_setHeaderItem(XTreeWidget* self, XTreeWidgetItem* item);

/* ==================== 展开/折叠与结构便捷族（对标 QTreeWidget） ==================== */

/** @brief 展开顶层行（对标 expandItem；对接展开状态承载）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号；越界或已展开为无操作）。
 * @return 无返回值。
 * @note 对接基类语义说明：XTreeView_expand/collapse 按基类模型行
 *       承载，本控件条目树未接模型，故对接本控件 m_topExpanded 展开
 *       状态（与 itemExpanded/itemCollapsed 信号同一承载）；由折叠
 *       变展开时发射 itemExpanded(row)，折叠行的子树恢复绘制。
 *       语义对齐 Qt 6.8.0 实测：**无子条目的叶子行同样置位**
 *       （QTreeWidget::expandItem 后 QTreeWidgetItem::isExpanded()==true）；
 *       与之区别，分支指示器/双击切换等**交互路径**仍只对有子条目的行
 *       生效（Qt 叶子行不画指示器）。
 */
void XTreeWidget_expandItem(XTreeWidget* self, int row);
/** @brief 收起顶层行（对标 collapseItem；对接展开状态承载）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号；越界或已折叠为无操作）。
 * @return 无返回值。
 * @note 对接说明同 expandItem（m_topExpanded 独立承载，叶子行同样可
 *       置位）；由展开变折叠时发射 itemCollapsed(row)，折叠后子树
 *       停止绘制。
 */
void XTreeWidget_collapseItem(XTreeWidget* self, int row);
/** @brief 按文本反查顶层行号（对标 indexOfTopLevelItem 的文本匹配形态）。
 * @param self 目标控件。
 * @param text 查找文本（UTF-8 借用；NULL 返回 -1）。
 * @return 首个精确匹配（区分大小写）的顶层行号；未命中 -1。
 * @note 仅顶层条目参与匹配（对标 Qt indexOfTopLevelItem 只查顶层）；
 *       与 findItems 精确模式同一比较口径。
 */
int XTreeWidget_indexOfTopLevelItem(const XTreeWidget* self,
                                    const char* text);
/** @brief 平铺上一行（对标 itemAbove；平铺模型 above = row - 1）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号）。
 * @return 上一行行号；row <= 0、越界或 self 为 NULL 返回 -1。
 * @note 平铺顶层行模型：可视次序即行号次序（above = row - 1，无独立
 *       条目树遍历）；行号以 int 承载条目（-1=无）。
 */
int XTreeWidget_itemAbove(const XTreeWidget* self, int row);
/** @brief 平铺下一行（对标 itemBelow；平铺模型 below = row + 1）。
 * @param self 目标控件。
 * @param row 行号（平铺顶层行号）。
 * @return 下一行行号；row + 1 越界（>=顶层行数）、row < 0 或
 *         self 为 NULL 返回 -1。
 * @note 平铺顶层行模型：可视次序即行号次序（below = row + 1）；
 *       行号以 int 承载条目（-1=无）。
 */
int XTreeWidget_itemBelow(const XTreeWidget* self, int row);
/** @brief 设置列数（对标 setColumnCount；对接既有列机制）。
 * @param self 目标控件。
 * @param count 新列数（**>=0**；负值忽略——Qt 6.8.0 实测
 *              setColumnCount(0) 后 columnCount()==0，负数被拒，
 *              qtreewidget.cpp:2637-2643 `if (columns < 0) return;`）。
 * @return 无返回值。
 * @note columnCount 由状态承载（默认 1）；count 增大时同步扩容单元格
 *       部件各行列容量（xtw_ensureCellCols），新列的 setItemWidget 挂载
 *       即时可用，并按 Qt 口径把表头条目补到同列数（新增列头文本取
 *       列号 "N"，对齐 QTreeModel::setColumnCount 的 `QString::number(i+1)`，
 *       qtreewidget.cpp:163-165）；缩列时表头条目同步裁剪。
 *       自绘为多列条目渲染（列 0 = 树列文本 + 缩进/分支，列 1+ 各画在
 *       xtw_columnSpan 列带内）。
 *       **[Qt 对齐 2026-11-22] columnCount==0 不绘条目文本/勾选框**：
 *       Qt `QTreeView::drawTree`（qtreeview.cpp:1523）在
 *       `d->header->count()==0` 时提前返回，0 列没有可绘的条目格；本批
 *       删除了历史「0 列按整视口宽画文本」回退（行底色/分隔线仍照常）。
 */
void XTreeWidget_setColumnCount(XTreeWidget* self, int count);

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */

#endif /* XTREEWIDGET_H */
