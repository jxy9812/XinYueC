/**
 * @file       XListWidget.h
 * @brief      XListWidget 列表控件（对标 Qt 6.8 QListWidget）。
 * @details    以 m_base 组合继承 XListView；持有内建数据模型桥
 *             （XAbstractItemModel 单列）并通过 XListView 的 model 渲染
 *             呈现条目；提供 addItem/addItems/insertItem/item/takeItem/
 *             clear/findItems/sortItems/itemAt/visualItemRect 等条目便捷
 *             族与行级部件挂载（借用语义）；选择基于基类选择模型
 *             （selectedItems/scrollToItem），并承载 currentItemChanged/
 *             itemSelectionChanged 信号（setCurrentItem/setCurrentRow
 *             与行移除/清空路径真实发射）；便捷族剩余覆盖
 *             currentRowChanged/currentTextChanged/itemActivated/
 *             itemChanged/itemClicked/itemDoubleClicked/itemEntered/
 *             itemPressed 信号族（覆写基类鼠标/键盘事件叠加行号发射，
 *             itemChanged 经内建模型 dataChanged 桥接）、insertItems/
 *             indexFromItem/itemFromIndex/row/editItem 与排序使能
 *             （isSortingEnabled/setSortingEnabled，开启时插入自动
 *             排序）。
 * @note       模块总开关 XTABLEWIDGET_ON；XListWidget→XListView。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XLISTWIDGET_H
#define XLISTWIDGET_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XListView.h"
#include "XAbstractItemModel.h"
#include "XString.h"

#if XWIDGET_ON && XTABLEWIDGET_ON

/* ==================== 类定义 ==================== */
XCLASS_DEFINE_BEGING(XListWidget)
XCLASS_DEFINE_EXTEND_END(XListWidget, XListView)

/** @brief 列表控件对象；m_base 必须是第一个成员（嵌 XListView）。 */
typedef struct XListWidget
{
    XListView m_base;             /**< 基类成员；必须是第一个。 */
    /* ---- 指针组（8 字节对齐，置顶） ---- */
    XAbstractItemModel* m_model;  /**< 内建条目模型（对象拥有；单列）。 */
    XWidget** m_rowWidgets;       /**< 行级挂载部件表（平行数组，下标=行号）；
                                       表本身对象拥有，部件为借用
                                       （生命周期由调用方管理，列表不删除）；
                                       行数变化入口（插入/移除/排序/清空）
                                       同步平移，deinit 释放承载表。 */
    /* ---- 4 字节组 ---- */
    int m_rowWidgetCapacity;      /**< 行级部件表容量（倍增扩容；与模型
                                       行数独立，行数收缩时平移清尾）。 */
    int m_sortOrder;              /**< 最近排序序：0=升序，1=降序（默认
                                       0；sortItems 原样存取外部传入值——
                                       setter/getter 往返契约，保持 int）。 */
    /* ---- 2 字节组 ---- */
    int16_t m_enteredRow;         /**< 上次发射 itemEntered 的行号；
                                       -2=尚未进入任何行（差分判重哨兵）；
                                       鼠标 Leave 视口亦复位为 -2（对标 Qt
                                       viewportEvent Leave 分支清 enteredIndex，
                                       再进入同一行须重新发射）。 */
    /* ---- 位域组（2 个布尔打包 1 字节） ---- */
    uint8_t m_sortingEnabled : 1; /**< 排序使能（setSortingEnabled 承载；
                                       开启时插入条目按 m_sortOrder
                                       自动排序，对标 sortingEnabled）。 */
    uint8_t m_dataGuard : 1;      /**< 内部数据改写保护：插入平移/取出
                                       前移/排序写回等批量 setData 期间
                                       置位，抑制 itemChanged 桥接转发
                                       （对标 Qt 内部路径不发 itemChanged）。 */
    /* ---- 尾部追加（2026-11-21；init 显式清零） ---- */
    XConnection* m_selChangedConn; /**< 选择模型 selectionChanged → 本控件
                                        itemSelectionChanged 的桥（借用连接对象，
                                        由连接管理器拥有）；NULL=未接。 */
    XConnection* m_curChangedConn; /**< 选择模型 currentChanged → 本控件
                                        currentItemChanged/currentRowChanged 的桥；
                                        NULL=未接。 */
    XItemSelectionModel* m_selArmed; /**< 已挂桥的选择模型（借用；析构/
                                        换模型时据此注销桥。**必须在模型释放前
                                        使用**：对已释放模型 XObject_disconnect
                                        即 UAF）。NULL=无桥。 */
    uint8_t m_selGuard : 1;        /**< 内部选择改写闸：setCurrentRow/takeItem/
                                        clear 三处**手工发射**期间置位，抑制
                                        选择模型桥的重复转发（否则同一次改选
                                        会发两遍）——与 m_dataGuard 同款语义。 */
} XListWidget;

/* ==================== 生命周期 ==================== */

/**
 * @brief      获取 XListWidget 虚函数表（首次调用时构建单例虚表）。
 * @details    继承 XListView 虚表，重载 deinit 与鼠标按下/释放/双击/
 *             移动、按键事件槽（行级部件命中与编辑交互）。
 * @return     虚函数表单例指针（库内部管理，借用；不得释放）。
 */
XVtable* XListWidget_class_init(void);
/** @brief 初始化列表控件。
 * @param self 目标控件；不可为 NULL。
 * @param parent 父控件借用指针；可为 NULL。
 * @param flags 窗口标志。
 * @return 无返回值。
 */
void XListWidget_init(XListWidget* self, XWidget* parent,
                      XWidgetFlags flags);
/** @brief 使用指定内存类型创建列表控件。
 * @param memory 内存类型。
 * @param parent 父控件借用指针。
 * @param flags 窗口标志。
 * @return 新建对象；失败 NULL。
 */
XListWidget* XListWidget_create_ex(XMemoryType memory, XWidget* parent,
                                   XWidgetFlags flags);
#define XListWidget_create(parent, flags) \
    XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))

/* ==================== 条目（对标 QListWidget） ==================== */

/** @brief 追加条目（XString 主版本；对标 addItem）。
 * @param self 目标控件。
 * @param text 借用 XString*；不能为 NULL。
 * @return 新条目行号；失败 -1。
 */
int XListWidget_addItem(XListWidget* self, const XString* text);
/** @brief 追加条目（UTF-8 兼容重载，转发主版本）。 */
int XListWidget_addItem_2(XListWidget* self, const char* text);
/** @brief 批量追加文本条目（对标 addItems 便捷形态）。
 * @param self 目标控件。
 * @param texts UTF-8 文本数组（借用；元素可为 NULL=空文本行）。
 * @param count 文本个数（<=0 返回 0）。
 * @return 成功追加的条目数；写入中途失败即停止（返回已追加数）。
 */
int XListWidget_addItems(XListWidget* self, const char* const* texts,
                         int count);
/** @brief 插入条目（XString 主版本；对标 insertItem）。
 * @param self 目标控件。
 * @param row 插入行（0 起，负数最前、超出追加；真实行内插入，
 *            原行及其后条目整体后移）。
 * @param text 借用 XString*；不能为 NULL。
 * @return 插入行号；失败 -1。
 */
int XListWidget_insertItem(XListWidget* self, int row, const XString* text);
/** @brief 插入条目（UTF-8 兼容重载，转发主版本）。 */
int XListWidget_insertItem_2(XListWidget* self, int row, const char* text);
/** @brief 批量插入文本条目（对标 insertItems 便捷形态）。
 * @param self 目标控件。
 * @param index 插入行（0 起；负数最前、超出当前行数追加，同
 *              insertItem 收敛口径）。
 * @param texts UTF-8 文本数组（借用；元素可为 NULL=空文本行）。
 * @param count 文本个数（<=0 返回 0）。
 * @return 成功插入的条目数；写入中途失败即停止（返回已插入数）。
 * @note 逐行经 insertItem 真实行内插入（原行及其后条目整体后移）；
 *       排序使能开启时插入完成后按当前排序序自动排序（对标
 *       sortingEnabled 语义），返回值为插入时行号、自动排序后的
 *       实际行号可能变化。
 */
int XListWidget_insertItems(XListWidget* self, int index,
                            const char* const* texts, int count);
/** @brief 查询条目数（对标 count）。 @param self 目标控件。 @return 条目数。 */
int XListWidget_count(const XListWidget* self);
/** @brief 读取条目文本（内部借用 XString*；不得释放）。
 * @param self 目标控件。
 * @param row 行号（越界返回 NULL）。
 * @return 借用 XString*。
 */
const XString* XListWidget_item(const XListWidget* self, int row);
/** @brief 读取条目文本（UTF-8 借用）。 */
const char* XListWidget_item_2(const XListWidget* self, int row);
/* 注：独立持有副本形态 = `XString_create_copy(XListWidget_item(...))`
 * （2026-11-13 P2-32 删除 item_new 纯包装后无独立入口）。 */
/** @brief 取出条目（对标 takeItem：移除该行并归还文本所有权）。
 * @param self 目标控件。
 * @param row 行号（越界返回 NULL）。
 * @return 被取出条目的文本副本（堆上 XString*，由调用方用
 *         XClassDelete 释放；空文本行返回空串对象）；
 *         该行自列表移除，其后条目整体前移。
 * @note 当前项联动（2026-12-10 按 Qt 6.8 返修，对齐
 *       qabstractitemview.cpp:3480-3560 + qitemselectionmodel.cpp:
 *       646-668）：取的正是当前行 ⇒ 当前项落到**相邻合法行**（下方
 *       行优先，无下方回退上方，删空才 -1），载荷用删前坐标；
 *       取当前行上方 ⇒ 当前项静默上移一行（不发当前项族信号）；
 *       取当前行下方 ⇒ 当前项不动。
 */
XString* XListWidget_takeItem(XListWidget* self, int row);
/** @brief 清空全部条目（同时释放行级部件承载表）。 @param self 目标控件。 */
void XListWidget_clear(XListWidget* self);

/* ==================== 当前条目（对标 currentItem/setCurrentItem） ==================== */

/** @brief 查询当前条目（对标 currentItem；行模型下以行号承载）。
 * @param self 目标控件。
 * @return 当前行号（取基类 XAbstractItemView 当前索引；越界或无当前项
 *         返回 -1）。
 */
int XListWidget_currentItem(const XListWidget* self);
/** @brief 设置当前条目并滚动至可见（对标 setCurrentItem）。
 * @param self 目标控件。
 * @param row 行号；负值或越界=无效条目（对标 Qt setCurrentItem(nullptr)
 *            ⇒ row(item)==-1，清当前项与选中）。
 * @return 无返回值。
 * @note 经 XListWidget_setCurrentRow 承载（含选择模型联动与
 *       currentItemChanged/currentRowChanged 发射），并只对有效行按本控件
 *       行几何（visualItemRect）滚动 EnsureVisible（无效行无几何）。
 */
void XListWidget_setCurrentItem(XListWidget* self, int row);
/** @brief 查询当前行。 @param self 目标控件。 @return 行号；无返回 -1。 */
int XListWidget_currentRow(const XListWidget* self);
/** @brief 设置当前行（对标 QListWidget::setCurrentRow(int)，单参重载）。
 * @param self 目标控件。
 * @param row 行号（**越界或负值⇒无效索引**：清当前项，同 Qt 6.8.0 实测
 *            setCurrentRow(99) 后 currentRow()==-1 并发 currentRowChanged(-1)）。
 * @return 无返回值。
 * @note 真实发射点：当前行变化发射 currentItemChanged(current, previous)；
 *       选择集合随之变化（含无效行清除选中）发射 itemSelectionChanged。
 *       选择命令按选择模式分派（SingleSelection→ClearAndSelect、
 *       NoSelection→NoUpdate、其余→SelectCurrent），对标
 *       qlistwidget.cpp:1546-1556。需要显式命令时用 setCurrentRow_2。
 */
void XListWidget_setCurrentRow(XListWidget* self, int row);
/** @brief 按显式选择命令设置当前行（对标
 *        `QListWidget::setCurrentRow(int, QItemSelectionModel::SelectionFlags)`
 *        重载，qlistwidget.cpp:1563-1567）。
 *
 *        语义：直接以 command 调选择模型 setCurrentIndex（不再按选择模式
 *        分派）：NoUpdate 只移当前项、Clear/ClearAndSelect 先清选区、
 *        Select/Deselect/Toggle 并入/移出/翻转、Rows/Columns 展开整行/列。
 *        越界/负行按无效索引处理（同 Qt 的 index(row) 无效语义）。
 *
 * @param self 目标控件；NULL 无操作。
 * @param row 行号。
 * @param command XItemSelectionModelSelectionFlag 位组合。
 * @return 无返回值。
 */
void XListWidget_setCurrentRow_2(XListWidget* self, int row, int command);
/** @brief 滚动使指定条目可见（对标 scrollToItem；EnsureVisible 语义）。
 * @param self 目标控件。
 * @param row 行号（越界忽略）。
 * @return 无返回值。
 * @note 与 setCurrentItem 同一滚动机制：按本控件行几何
 *       （visualItemRect）计算目标值写入垂直滚动条，滚动范围由
 *       滚动条自身收敛。
 */
void XListWidget_scrollToItem(XListWidget* self, int row);

/* ==================== 选中（对标 selectedItems） ==================== */

/** @brief 查询选中行数组（对标 selectedItems；基于选择模型）。
 * @param self 目标控件。
 * @param outRows 选中行号输出数组（借用；调用方分配）。
 * @param maxCount 输出数组容量（<=0 返回 0；命中数超出时截断）。
 * @return 实际写入 outRows 的选中行数（按行序升序）。
 * @note 行模型下单选路径由 setCurrentRow/setCurrentItem 写入选择模型；
 *       无选择模型或无选中返回 0。
 */
int XListWidget_selectedItems(const XListWidget* self, int* outRows,
                              int maxCount);

#if XMIMEDATA_ON
/**
 * @brief 从 MIME 载荷取回条目候选（对标 QListWidget::items(QMimeData*)，
 *        qlistwidget.h:219）。**恒返回空**（= Qt 6.8 真语义）。
 *
 *        Qt 6.8 的实现（qlistwidget.cpp:1871-1877）把条目指针存在内部私有
 *        子类 `QListWidgetMimeData` 里，而该子类（qlistwidget.cpp:14-20）在
 *        qtbase 6.8.3 **从不被实例化**（grep 仅命中声明与那一处
 *        qobject_cast）⇒ `qobject_cast` 恒失败 ⇒ Qt 的 `items(任何载荷)`
 *        **恒返回空列表**。本框架按此真语义对齐：**无条件返回 0**，不解码
 *        任何载荷（含模型侧 `application/x-qabstractitemmodeldatalist`）。
 *        注意：可放置内容请走模型侧 `XAbstractItemModel_mimeData` 的编码与
 *        拖放路径，不要用本入口反查条目。
 *
 * @param self 目标列表（借用）；可为 NULL（返回 0）。
 * @param data MIME 载荷（借用）；不参与判定；可为 NULL。
 * @param out 条目候选输出数组（借用；调用方分配）；可为 NULL（只计数）。
 * @param maxCount 输出数组容量（<=0 不写 out）。
 * @return 恒 0。
 * @warning 本入口**先把 out[0..maxCount-1] 全部清零**（m_row/m_column=0、
 *          m_text=NULL）再返回 ⇒ 调用方**无需**自行清零数组即可按统一契约
 *          逐槽释放；调用方不得在调用前往该数组放置需保留的 XString*
 *          （会被覆盖 ⇒ 泄漏）。
 */
int XListWidget_items(const XListWidget* self, const XMimeData* data,
                       XMimeItemEntry* out, int maxCount);
#endif /* XMIMEDATA_ON */

/* ==================== 查找/排序/几何（对标 QListWidget） ==================== */

/** @brief 按文本查找条目（对标 findItems；命中行号写入 outRows）。
 * @param self 目标控件。
 * @param text 查找文本（UTF-8 借用；NULL 返回 0）。
 * @param flags 匹配方式：1=精确相等（MatchExactly），0=包含子串
 *              （MatchContains）；均区分大小写。
 * @param outRows 命中行号输出数组（借用；调用方分配）。
 * @param maxCount 输出数组容量（<=0 返回 0；命中数超出时截断）。
 * @return 实际写入 outRows 的命中行数（按行序升序）。
 */
int XListWidget_findItems(const XListWidget* self, const char* text,
                          int flags, int* outRows, int maxCount);
/** @brief 排序全部条目（对标 sortItems(Qt::SortOrder)；整行重排）。
 * @param self 目标控件。
 * @param order 排序序：0=升序（AscendingOrder），1=降序
 *              （DescendingOrder）；其他值忽略。
 * @return 无返回值。
 * @note 按条目文本字典序排序（NULL 视为空串、参与排序且最小）；稳定
 *       排序（相等条目保持原相对次序）；行级挂载部件随行同步重排。
 *       语义对齐 Qt 6.8（qlistwidget.cpp 转发 QListModel::sort）：**只排
 *       一次，不改 sortingEnabled**——Qt 6.8.0 实测 sortItems 后
 *       isSortingEnabled() 仍为 false；本次排序方向被记住，作为后续
 *       「排序使能下插入落位」的方向（缺省升序）。
 */
void XListWidget_sortItems(XListWidget* self, int order);
/** @brief 查询排序使能（对标 isSortingEnabled）。
 * @param self 目标控件。
 * @return 排序使能开启返回 true；默认关闭。
 */
bool XListWidget_isSortingEnabled(const XListWidget* self);
/** @brief 设置排序使能（对标 setSortingEnabled）。
 * @param self 目标控件。
 * @param enable true=此后 addItem/insertItem/addItems/insertItems 写入的
 *               条目按最近一次排序方向自动落位；false=关闭（存量次序
 *               保持，后续插入追加到末尾）。
 * @return 无返回值。
 * @note 语义对齐 Qt 6.8（QListModel::setSortingEnabled）：**只改开关，
 *       不重排既有条目**——Qt 6.8.0 实测 b,a,c 上 setSortingEnabled(true)
 *       后次序不变，此后 addItem 才落位到排序位置。排序方向由最近一次
 *       sortItems 记录（未排序过默认升序）；重复设置同值无操作。
 */
void XListWidget_setSortingEnabled(XListWidget* self, bool enable);
/** @brief 位置反查条目（对标 itemAt；经基类 indexAt 虚槽分派）。
 * @param self 目标控件。
 * @param x 视图坐标 X。
 * @param y 视图坐标 Y。
 * @return 命中行号；未命中或参数无效返回 -1。
 * @note 与绘制/鼠标命中同一几何（行高/间距/网格/行隐藏一致）。
 */
int XListWidget_itemAt(const XListWidget* self, int x, int y);
/** @brief 查询条目可视矩形（对标 visualItemRect；基于行几何）。
 * @param self 目标控件。
 * @param row 行号（越界返回全零矩形）。
 * @return 视图坐标矩形。
 * @note 几何与 XListView 自绘一致：槽高=max(行高,网格高)、槽宽=网格宽
 *       启用且小于视口时收缩；y 为该行之前可见行的槽高+间距累加
 *       （隐藏行不占位）；表头不占行带。
 */
XRect XListWidget_visualItemRect(const XListWidget* self, int row);

/* ==================== 索引反查/编辑（对标 QListWidget） ==================== */

/** @brief 行号 → 索引（对标 indexFromItem；行号即索引，恒等简化）。
 * @param self 目标控件。
 * @param row 行号。
 * @return 有效行返回 row 本身；越界或 self 为 NULL 返回 -1。
 * @note 单列行模型下索引即行号（无独立 QModelIndex），恒等映射
 *       （与 itemFromIndex 互为对称）。
 */
int XListWidget_indexFromItem(const XListWidget* self, int row);
/** @brief 索引 → 条目文本（对标 itemFromIndex 的行文本承载形态）。
 * @param self 目标控件。
 * @param row 行号（越界返回 NULL）。
 * @return 该行文本内部借用指针（不得释放）；与 item(row) 同一承载
 *         （恒等映射的对称 API）。
 */
const XString* XListWidget_itemFromIndex(const XListWidget* self, int row);
/** @brief 按文本反查行号（对标 row 的文本匹配形态）。
 * @param self 目标控件。
 * @param text 查找文本（UTF-8 借用；NULL 返回 -1）。
 * @return 首个精确匹配（区分大小写）的行号；未命中 -1。
 */
int XListWidget_row(const XListWidget* self, const char* text);
/** @brief 触发条目编辑（对标 editItem → edit(index)）。
 * @param self 目标控件。
 * @param row 行号（越界忽略）。
 * @return 无返回值。
 * @note 转发基类 XAbstractItemView_edit（P0-30 接通，行号有效才转发；
 *       是否真开编辑器由 itemsEditable/editTriggers 与模型 flags 门禁
 *       决定，与 XTreeWidget_editItem/XTableWidget_editItem 同一口径）。
 */
void XListWidget_editItem(XListWidget* self, int row);

/* ==================== 行级部件挂载（对标 setItemWidget/itemWidget） ==================== */

/** @brief 挂载行级部件（对标 setItemWidget；单列，下标=行号）。
 * @param self 目标控件。
 * @param row 行号（越界忽略）。
 * @param widget 部件借用指针；列表不取得所有权、不重设父控件、
 *               不负责删除（与 removeItemWidget 置 NULL 语义配套）。
 * @return 无返回值。
 * @note 部件表随行数变化入口（插入/移除/排序/清空）同步平移或释放；
 *       重复挂载覆盖旧指针（旧部件仅解除关联，不被删除）。
 */
void XListWidget_setItemWidget(XListWidget* self, int row, XWidget* widget);
/** @brief 读取行级挂载部件（对标 itemWidget）。
 * @param self 目标控件。
 * @param row 行号。
 * @return 部件借用指针（所有权仍属调用方，列表不删除）；
 *         越界或未挂载返回 NULL。
 */
XWidget* XListWidget_itemWidget(const XListWidget* self, int row);
/** @brief 移除行级挂载部件（对标 removeItemWidget；置 NULL）。
 * @param self 目标控件。
 * @param row 行号。
 * @return 无返回值。
 * @note 仅将承载指针置 NULL（部件为借用，不删除、不改父控件）；
 *       越界或该行无挂载为无操作。
 */
void XListWidget_removeItemWidget(XListWidget* self, int row);

/* ==================== 持久编辑器（对标 QListWidget 同名三件套） ==================== */

/** @brief 为条目打开持久编辑器（对标 openPersistentEditor(item)）。
 *
 *        行模型下条目即行号、单列视图恒列 0 ⇒ 转发基类
 *        XAbstractItemView_openPersistentEditor(row, 0)。
 *
 * @param self 目标控件。
 * @param row 行号（越界忽略）。
 * @return 无返回值（状态变化时请求一次重绘）。
 */
void XListWidget_openPersistentEditor(XListWidget* self, int row);
/** @brief 关闭条目持久编辑器（对标 closePersistentEditor(item)）。
 * @param self 目标控件。
 * @param row 行号（越界忽略）。
 * @return 无返回值（状态变化时请求一次重绘）。
 */
void XListWidget_closePersistentEditor(XListWidget* self, int row);
/** @brief 查询条目持久编辑器是否打开（对标 isPersistentEditorOpen(item)）。
 * @param self 目标控件。
 * @param row 行号。
 * @return 打开返回 true；未打开、越界或 self 为空返回 false。
 */
bool XListWidget_isPersistentEditorOpen(const XListWidget* self, int row);

/* ==================== 信号（对标 QListWidget） ==================== */

/** @brief currentItemChanged(current, previous) 信号（发射并返回地址）。
 * @param self 目标控件。
 * @param current 当前行号（无当前项为 -1）。
 * @param previous 前当前行号（无前当前项为 -1）。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：setCurrentRow/setCurrentItem 当前行变化路径、
 *       takeItem/clear 使当前项失效路径。
 */
void* XListWidget_currentItemChanged_signal(XListWidget* self, int current,
                                            int previous);
/** @brief itemSelectionChanged() 信号（发射并返回地址；无载荷）。
 * @param self 目标控件。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：选择集合变化路径——setCurrentRow/setCurrentItem
 *       的选择联动与 row<0 清除、takeItem 行移除选择前移、clear 清空。
 */
void* XListWidget_itemSelectionChanged_signal(XListWidget* self);

/** @brief currentRowChanged(current) 信号（发射并返回地址）。
 * @param self 目标控件。
 * @param current 当前行号（无效索引为 -1）。
 * @return 信号槽地址（连接用句柄）。
 * @note 载荷**单 int**（对齐 Qt 6.8 qlistwidget.h:242
 *       `currentRowChanged(int currentRow)`；此前本库带 (current,previous)
 *       两载荷，2026-11-11 按 Qt 收敛——前一值改从 currentItemChanged
 *       的 second 参数取）。
 *       真实发射点：setCurrentRow/setCurrentRow_2/setCurrentItem 当前行
 *       变化路径（含无效索引清除为 -1）、takeItem/clear 使当前项失效路径、
 *       鼠标按下命中行换当前项路径（与 currentItemChanged 同点成对发射）。
 */
void* XListWidget_currentRowChanged_signal(XListWidget* self, int current);
/** @brief currentTextChanged(text) 信号（发射并返回地址）。
 * @param self 目标控件。
 * @param text 新当前行 UTF-8 文本（借用；无当前项为 ""）。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：与 currentRowChanged 同点成对发射（当前行变化
 *       即随行文本更新；对标 QListView currentTextChanged）。
 */
void* XListWidget_currentTextChanged_signal(XListWidget* self,
                                            const char* text);
/** @brief itemActivated(row) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：双击命中行路径、键盘 Enter/Return 激活当前行
 *       路径（经覆写基类键盘处理叠加发射，对标 QListView 激活语义）。
 */
void* XListWidget_itemActivated_signal(XListWidget* self, int row);
/** @brief itemChanged(row) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：数据变化路径——内建模型 dataChanged(row,0) 桥接
 *       （init 时连接；外部经 XAbstractItemView_model(&lw->m_base.m_base)
 *       取模型 setData 改文本即触发）。内部批量改写（插入平移/取出前移/
 *       排序写回）受 m_dataGuard 保护不逐行发射；编辑器路径（editItem）
 *       建立后为第二发射点。
 */
void* XListWidget_itemChanged_signal(XListWidget* self, int row);
/** @brief itemClicked(row) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：鼠标左键按下命中行路径（先 itemPressed 后
 *       itemClicked，同 XTreeWidget/XTableWidget 约定）。
 */
void* XListWidget_itemClicked_signal(XListWidget* self, int row);
/** @brief itemDoubleClicked(row) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：鼠标左键双击命中行路径（随后发射 itemActivated）。
 */
void* XListWidget_itemDoubleClicked_signal(XListWidget* self, int row);
/** @brief itemEntered(row) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：鼠标移动进入新行路径（经覆写基类移动处理叠加
 *       发射；m_enteredRow 差分判重，同 XTableWidget cellEntered
 *       口径；事件投递依赖窗口层移动事件派发）。
 */
void* XListWidget_itemEntered_signal(XListWidget* self, int row);
/** @brief itemPressed(row) 信号（调用即发射并返回地址）。
 * @param self 目标控件。
 * @param row 行号。
 * @return 信号槽地址（连接用句柄）。
 * @note 真实发射点：鼠标左键按下命中行路径（先于 itemClicked）。
 */
void* XListWidget_itemPressed_signal(XListWidget* self, int row);

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */

#endif /* XLISTWIDGET_H */
