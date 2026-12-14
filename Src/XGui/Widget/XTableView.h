#ifndef XTABLEVIEW_H
#define XTABLEVIEW_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XAbstractItemView.h"
#include "XHeaderView.h"

#if XWIDGET_ON && XTABLEWIDGET_ON

XCLASS_DEFINE_BEGING(XTableView)
/* [P0-33 2026-11-12] 排序本体虚槽（对标 QTableView::sortByColumn 内的
 * model->sort 步骤）：缺省实现排模型（VXTableView_sortByColumn），
 * XTableWidget 覆写为条目矩阵排序（XTableWidget_sortItems——条目矩阵
 * 与内建模型是两份存储，只排模型会让 m_cells 与模型错位）。
 * @note 本类**新增**了槽位 ⇒ 收尾必须用 XCLASS_DEFINE_END（END_SIZE 取
 *       末枚举 +1）；XCLASS_DEFINE_EXTEND_END 只适用于「不新增槽位」的
 *       派生类（它把 END_SIZE 直接等于父类槽数，会让新槽落在表容量之外）。 */
XCLASS_DEFINE_ENUM(XTableView, SortByColumn) =
    XCLASS_VTABLE_GET_SIZE(XAbstractItemView),
/** [table-header 2026-11-28] 表头带高度保护槽（对标 Qt updateGeometries
 *  取 `horizontalHeader()->height()` 作 cornerWidget 高，qtableview.cpp:
 *  2314-2320）：裸视图表头带高是实现文件常量；派生宿主 XTableWidget 的
 *  水平表头高是自身布局事实（m_headerHeight=24）⇒ 槽位虚化，角按钮
 *  子控件的几何同步经该槽取高（两派生类同源一处事实）。
 *  XTableWidget 以 XCLASS_DEFINE_EXTEND_END 挂表（槽数 = XTableView 表
 *  容量，覆写新槽合法），见 XTableWidget_class_init 的
 *  EXTableView_CornerHeaderHeight 覆写。 */
XCLASS_DEFINE_ENUM(XTableView, CornerHeaderHeight),
XCLASS_DEFINE_END(XTableView)

/* 〔2026-11-25 G4〕基类槽覆写（不新增槽位，vtable 挂表在
 * XTableView.c 的 XTableView_class_init）：`initViewItemOption`
 * （对标 QTableView::initViewItemOption，qtableview.h:112 /
 * qtableview.cpp:1489-1493）——链基类 `QAbstractItemView::initViewItemOption`
 * 后把 `option->showDecorationSelected = true`。语义：委托按
 * `CE_ItemViewItem`/`PE_PanelItemViewItem` 绘制时，选中行的选中底铺满整格
 * （含勾选框/装饰图标区），而非只铺文本子矩形（qcommonstyle.cpp:723-733；
 * X 侧消费点 = XCommonStyle.c 的 `xcs_drawPanelItemViewItem`）。
 * 回归锁：`XTableView.initViewItemOptionForcesDecorationSelected` +
 * `XTableView.selectedRowDecorationAreaUsesHighlight`
 * （Test/QtAlign/XTableViewAlignTest.c）。
 * @note 本视图缺省自绘的选中底色本就铺满整格（VXTableView_paintEvent 的
 *       `if (sel) fill(cell)`）⇒ 缺省绘制像素不因该覆写变化；它是把
 *       交给**委托**的选项值对齐 Qt（此前恒 false，样式面板路径的装饰区
 *       不高亮）。 */

/**
 * @brief 网格线风格（对标 Qt::PenStyle **全部 7 值**；数值逐一对齐
 *        Qt::PenStyle 与 XPainterPenStyle——NoPen=0/Solid=1/Dash=2/Dot=3/
 *        DashDot=4/DashDotDot=5/CustomDash=6，绘制端按笔型画线）。
 */
typedef enum XTableViewGridStyle
{
    XTABLEVIEW_GRID_NO = 0,        /**< 无网格（对标 Qt::NoPen；等价 showGrid(false)）。 */
    XTABLEVIEW_GRID_SOLID = 1,     /**< 实线网格（默认，对标 Qt::SolidLine）。 */
    XTABLEVIEW_GRID_DASH = 2,      /**< 虚线网格（对标 Qt::DashLine，节距 {4,2}）。 */
    XTABLEVIEW_GRID_DOT = 3,       /**< 点线网格（对标 Qt::DotLine，节距 {1,2}）。 */
    XTABLEVIEW_GRID_DASHDOT = 4,   /**< 点划线网格（对标 Qt::DashDotLine，节距 {4,2,1,2}）。 */
    XTABLEVIEW_GRID_DASHDOTDOT = 5, /**< 双点划线网格（对标 Qt::DashDotDotLine，节距 {4,2,1,2,1,2}）。 */
    XTABLEVIEW_GRID_CUSTOMDASH = 6 /**< 自定义虚线网格（对标 Qt::CustomDashLine；
                                    *   本库无逐视图节距入口，空节距按实线处理——与
                                    *   XPainterPenStyle_CustomDashLine 同口径）。 */
} XTableViewGridStyle;

/**
 * @brief 单元格合并区间（对标 QTableView::setSpan 的 Span 存储）。
 */
typedef struct XTableViewSpan
{
    int row;        /**< 原点行号。 */
    int column;     /**< 原点列号。 */
    int16_t rowSpan;    /**< 跨行数（>=1；单元格量级 ≤32767）。 */
    int16_t columnSpan; /**< 跨列数（>=1；列量级 ≤32767）。 */
} XTableViewSpan;

/**
 * @brief 表格视图（对标 Qt 6.8 QTableView）。
 *
 *        承载列宽/行高、网格显示、排序开关与整行/整列选择等表格层
 *        属性；条目（单元格）模型由派生类（XTableWidget）提供。
 *        平铺模型下隐藏行/列采用平行状态表（参照 XTreeView 列状态
 *        数组模式），在访问入口、copy/move、deinit 全路径同步。
 */
typedef struct XTableView
{
    XAbstractItemView m_base;      /**< 基类成员；必须是第一个。 */
    /* 指针组（8B 对齐）。 */
    int* m_colWidths;              /**< 各列宽（像素，下标=列号）；对象拥有。 */
    int16_t* m_rowHeights;         /**< 逐行行高覆写表（像素；**-1=未覆写**回落缺省，
                                    *   0=真 0 高行——[Qt 对齐 2026-11-18] 哨兵自 0
                                    *   改 -1：Qt setRowHeight 只拒负值
                                    *   （qtableview.cpp:2600-2604 → resizeSection），
                                    *   0 高行合法）；对象拥有。 */
    bool* m_rowHidden;             /**< 行隐藏状态表（平行数组；下标=行号）。 */
    bool* m_colHidden;             /**< 列隐藏状态表（平行数组；下标=列号）。 */
    XHeaderView* m_horizontalHeader; /**< 水平表头对象（视图内建拥有；setHorizontalHeader
                                      *   接管新表头并回收旧内建表头，对齐 Qt）。 */
    XHeaderView* m_verticalHeader;   /**< 垂直表头对象（所有权口径同上）。 */
    XTableViewSpan* m_spans;       /**< 合并区间表（平行数组；下标=序号）。 */
    /* [内存治理 2026-10-11] 窄整型：容量/计数与排序索引收 int16_t
       （sortColumn 有 -1 哨兵，保留符号）；行高 px 收 uint16_t；
       网格风格 0..2 收 uint8_t；gridVisible 是 0/1 镜像位并入位域。 */
    /* [2026-11-25 H1/H2/H4] 容量/长度计数一律 **int**：旧 int16 在行数
     * >32767 时回绕成负 ⇒ xtv_ensureBoolTable 以负偏移 XMemset（堆破坏）、
     * xtv_ensureRowHeights 钳到 0x7FFF 但 setRowHeight 仍按未钳制下标写
     * （越界写堆）。模型行/列本来就是 int，这里窄化是容量批暴露的真缺陷。 */
    int m_colCapacity;             /**< 列宽表容量。 */
    int m_rowHeightCount;          /**< 逐行行高表长度。 */
    int m_rowHeightCapacity;       /**< 逐行行高表容量。 */
    int m_rowHiddenCount;          /**< 行隐藏状态表长度。 */
    int m_colHiddenCount;          /**< 列隐藏状态表长度。 */
    int16_t m_sortColumn;          /**< 最近一次排序列（-1=未排序）。 */
    int16_t m_sortOrder;           /**< 最近一次排序序：0 升/1 降。 */
    int16_t m_spanCount;           /**< 合并区间数。 */
    int16_t m_spanCapacity;        /**< 合并区间容量。 */
    uint16_t m_rowHeight;          /**< 统一行高（像素，默认 24）。 */
    /* [内存治理 2026-10-11] 标志位字：3 个开关 + 网格镜像位合并 1 字。 */
    uint32_t m_wordWrap : 1;       /**< 单元格文本自动换行（对标 wordWrap；缺省 **true**，
                                    *   Qt 6.8 QTableViewPrivate::wrapItemText 初值 true）。
                                    *   [Qt 对齐 2026-11-18 / TABLEVIEW2 2026-12-10]
                                    *   真实现：条目文本按列宽经 XTextLayout 换行
                                    *   （XItemDelegate 的 WrapText 特征位）；内容测高
                                    *   仅由显式 resizeRowToContents 驱动（见
                                    *   m_autoHeights），rowHeight 查询恒缺省/覆写。 */
    uint32_t m_cornerButton : 1;   /**< 左上角按钮（对标 cornerButtonEnabled；默认 true）。 */
    uint32_t m_sortingEnabled : 1; /**< 允许排序（对标 sortingEnabled）。 */
    uint32_t m_gridVisible : 1;    /**< 网格镜像位；恒等于 m_gridStyle != NoGrid。 */
    /** [Qt 对齐 2026-11-18] resize*ToContents 进行中：滚动范围暂用
     *  「已存储行高」（逐行覆写/缺省）而不触发 wordWrap 自动测高——否则
     *  列宽测算内部的一次 setColumnWidth→sectionResized→更新滚动范围会
     *  顺带把整表逐行测一遍（多问一轮委托 SizeHint，既有调用计数契约
     *  实测 3→7 次），resizeRowsToContents 更会退化成 O(行²)。 */
    uint32_t m_autoHeightSuspend : 1;
    /* [B7 行头区/角按钮 2026-11-18] 三个新标志占用既有保留位（不改变
     * 结构体布局）；行头宽是尾部追加字段（见结构体末尾）。 */
    uint32_t m_vHeaderVisible : 1; /**< 行头区（行号列）可见：对标 Qt
                                    *   `verticalHeader()->setVisible`。缺省
                                    *   **false**（裸 XTableView 零漂移：
                                    *   行头宽 0、列视口起点仍为 0、绘制/命中
                                    *   /滚动与改前逐像素一致）；XTableWidget
                                    *   构造时置真（它自 2026-10 起就有行号
                                    *   列，保持既有外观）。 */
    uint32_t m_vHeaderAutoW : 1;   /**< 行头宽自动测算：`setVerticalHeaderWidth(<=0)`
                                    *   置位（宽 = 最大行号文本宽 + 左右内边距，
                                    *   行数变化时重算）；显式宽度置显式值并清位。 */
    /* [table-header 2026-11-28] 原角按钮按压位 m_cornerDown 已废弃：按压
     * 态由角按钮**子控件**（m_cornerBtn，XAbstractButton::m_down）承载，
     * 与 Qt QTableCornerButton::isDown 同源。保留位降级保留，不入判定。 */
    uint32_t m_cornerDownUnused : 1; /**< 保留位（原角按钮按压镜像）。 */
    uint32_t m_tableViewFlagsUnused : 24; /**< 保留位。 */
    uint8_t m_gridStyle;           /**< 网格风格（XTableViewGridStyle 0..6，全
                                    *   Qt::PenStyle 值域；默认实线）。 */
    /* [Qt 对齐 2026-11-18 / TABLEVIEW2 2026-12-10] 自动行高缓存（尾部追加；
       init 整清）：仅显式 resizeRowToContents 对「未逐行覆写」的行按列宽
       换行内容测高并写覆写表；XTableView_rowHeight 查询路径恒回落缺省段高
       （Qt qtableview.cpp:2611-2615），不再读本缓存。缓存条目带生成号，
       几何/文本/字体/委托/行内 role 任一来源变化即置脏（epoch 自增，或
       字体/委托/role 签名变化），重复 resize 命中不重测。
       m_autoStamps 的 0 是「永不命中」哨兵（xtv_autoHeightGen 保证非 0）。 */
    int16_t* m_autoHeights;        /**< 逐行自动测高缓存（像素；对象拥有）。 */
    uint32_t* m_autoStamps;        /**< 逐行缓存生成号（对象拥有；0=无效）。 */
    int16_t m_autoHeightCount;     /**< 自动测高缓存逻辑长度。 */
    int16_t m_autoHeightCapacity;  /**< 自动测高缓存容量。 */
    uint32_t m_autoHeightEpoch;    /**< 置脏代数（任何测高相关输入变化即 +1）。 */
    /** [B7 行头区 2026-11-18] 行头区宽（像素；尾部追加，init 显式清零）。
     *  仅 m_vHeaderVisible 为真时占宽；0 表示调用方未给显式宽度
     *  （setVerticalHeaderVisible(true) 时按最大行号文本宽 + 内边距测算）。
     *  事实源只有这一个：列视口起点（columnViewportPosition/columnAt）、
     *  滚动范围、绘制与编辑器矩形全部经 xtv_vHeaderW 读取，宽度一变四条
     *  口径同拍。 */
    uint16_t m_vHeaderWidth;
    /** [2026-11-24 M1 收口] 选择锚点（对标 QAbstractItemViewPrivate::
     *  currentSelectionStartIndex）：selectRow/selectColumn 以公有入口
     *  anchor=true 进入时，首击或命令不含 Current 时重设锚，随后选区取
     *  「锚..目标」区间（Qt qtableview.cpp:3496-3522）。尾部追加，init 显式
     *  清零（m_selAnchorValid=false 表示尚无锚）。 */
    /* [2026-11-25 F6] 锚点用 **int**（模型 m_rows/m_cols 与视图当前行/列都是
     * int；旧 int16 在行号 >32767 时截断为负 ⇒ 首击即空选区，终审 medium
     * 发现）。对照 Qt：currentSelectionStartIndex 是完整索引，行号无 16 位
     * 上限。 */
    int m_selAnchorRow;   /**< 行向锚行号（完整 int）。 */
    int m_selAnchorCol;   /**< 列向锚列号（完整 int）。 */
    bool m_selAnchorValid;/**< 锚是否已建立（行列同锚，一次调用同时写两者）。 */
    /** [2026-11-25 C2] 拖选延续标志（对标 QAbstractItemViewPrivate::
     *  ctrlDragSelectionFlag，qabstractitemview_p.h:334；Qt 构造初值
     *  NoUpdate，qabstractitemview.cpp:48）。首击（anchor=true）时按
     *  selectedRows/selectedColumns 判命中写 Select/Deselect；拖选延续
     *  （anchor=false）复用该值（Qt qtableview.cpp:3509-3513/:3556-3560
     *  只在 anchor 分支重算）。尾部追加，init 显式置 NoUpdate。 */
    int m_ctrlDragSelectionFlag; /* [2026-11-25 F7] 与选择命令同为 int 位掩码。 */
    /** [table-header 2026-11-28] 左上角按钮**子控件**（尾部追加，init 显式
     *  置 NULL）。对标 Qt QTableViewPrivate::cornerWidget——构造时创建的
     *  QTableCornerButton 子控件（qtableview.cpp:594），可命中、可绘制、
     *  可被样式表作用；类定义与实现同在 XTableView.c（Qt 同构：私有类
     *  定义在 qtableview.cpp 内）。所有权：视图拥有（XObject 父子树随
     *  析构回收）；行头区隐藏时子控件 hidden（几何同步见
     *  XTableView_syncCornerButton）。 */
    XWidget* m_cornerBtn;
} XTableView;

XVtable* XTableView_class_init(void);

/**
 * @brief 初始化嵌入式表格视图。
 *
 *        [B23 2026-11-20] 缺省 tabKeyNavigation=**true**（构造即置，对标
 *        Qt 6.8 QTableViewPrivate::init 的 `tabKeyNavigation = true;`，
 *        qtableview.cpp:591；本机 Qt 6.8.0 offscreen 探针：QTableView/
 *        QTableWidget 缺省 1，QTreeView/QTreeWidget/QListView 缺省 0）。
 *        表格内 Tab/Backtab 缺省做逐格当前格导航；要恢复「Tab 走焦点链」
 *        显式 `XAbstractItemView_setTabKeyNavigation(view, false)`。
 *        派生 XTableWidget 经 init 链同缺省（Qt 同构：QTableWidget
 *        继承 QTableView）。
 *
 * @param self 目标视图指针，不能为空。
 * @param parent 父控件（可空）。
 * @param flags 控件标志位。
 * @return 无返回值。
 */
void XTableView_init(XTableView* self, XWidget* parent, XWidgetFlags flags);

/**
 * @brief 堆上创建表格视图。
 *
 * @param memory 内存类型。
 * @param parent 父控件（可空）。
 * @param flags 控件标志位。
 * @return 视图指针；分配失败返回 NULL。
 */
XTableView* XTableView_create_ex(XMemoryType memory, XWidget* parent,
                                 XWidgetFlags flags);
#define XTableView_create(parent, flags) \
    XTableView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))

/** @brief 析构入口（查表分派父类析构）。 */

/** @brief 删除堆上视图（查表分派析构并释放内存）。 */

/* ==================== 尺寸（对标 QTableView） ==================== */

/** @brief 设置列宽。 @param self 目标视图指针。 @param column 列号。 @param width 宽度（像素）。 @return 无返回值。 */
void XTableView_setColumnWidth(XTableView* self, int column, int width);
/** @brief 查询列宽。 @param self 目标视图指针。 @param column 列号。 @return 宽度（像素）；越界返回默认宽。 */
int XTableView_columnWidth(const XTableView* self, int column);
/** @brief 设置指定行的行高（对齐 QTableView::setRowHeight）。
 * @param self 目标视图指针；为 NULL 无操作。
 * @param row 行号；< 0 无操作。
 * @param height 行高（像素）；**< 0 无操作（Qt 只拒负值，
 *        qtableview.cpp:2600-2604 → verticalHeader->resizeSection）**。
 *        >0 时按表头最小区间尺寸钳制（Qt 6.8.0 实测 setRowHeight(0,10)⇒21）；
 *        **0 是合法的 0 高行**（[Qt 对齐 2026-11-18] 此前按"未覆写"哨兵
 *        吞掉，与本库允许 0 高行后的哨兵语义冲突；哨兵已改 -1，
 *        见 m_rowHeights 注释）。
 * @return 无返回值。
 * @warning 只影响 row 这一行；其余行继续使用缺省行高。 */
void XTableView_setRowHeight(XTableView* self, int row, int height);
/** @brief 查询指定行的行高（对齐 QTableView::rowHeight）。
 * @param self 目标视图指针；可为 NULL。
 * @param row 行号。
 * @return 行高（像素）；**隐藏行返回 0**（Qt QTableView::rowHeight =
 *         verticalHeader->sectionSize，隐藏段为 0；本机 Qt 6.8.0 实测），
 *         **负行号返回 0**（[TABLESPAN 2026-12-10] QHeaderView::sectionSize
 *         对越界段恒返 0，qheaderview.cpp:604-606；旧行为回落缺省高），
 *         未覆写（哨兵 -1）时回落缺省行高，覆写 0 返回 0（真 0 高行）。
 * @note [TABLEVIEW2 2026-12-10] 恒返回段尺寸（Qt qtableview.cpp:2611-2615），
 *       **查询路径不按内容测高**：无论单元格是短文本还是长文本，未覆写行
 *       都返回同一个缺省行高（换行文本被裁剪/省略而行高不变）。内容测高
 *       只由显式 resizeRowToContents 驱动并写逐行覆写，覆写优先于缺省。
 */
int XTableView_rowHeight(const XTableView* self, int row);

/* ==================== 按内容调整（对标 QTableView::resizeColumn(s/Row(s))ToContents） ==================== */

/**
 * @brief 按内容调整指定列宽（对标 resizeColumnToContents）。
 *
 * @param self 目标视图指针。
 * @param column 列号（无模型或越界忽略）。
 * @return 无返回值。
 *
 * @note [Qt 对齐 2026-11-22 / K-61 收口] 取该列全部可见行单元格的文本宽
 *       最大值（XPainter_textWidth）+ 委托 SizeHint 宽 + 左右边距（各 4px），
 *       **再与表头文本宽 XHeaderView_sectionSizeHint(column) 取最大**
 *       （对齐 Qt qtableview.cpp:3344-3350 的 qMax(content, header)；表头
 *       文本经 XHeaderView_sectionSizeHint → 样式 CT_HeaderSection 测算，
 *       含排序指示器/边距/[min,max] 钳制）。隐藏行不参与测算（对标 Qt
 *       跳过隐藏行）。仍无「按 SizeHintRole Provided 时逐格贡献」这一 Qt
 *       细节（本库模型无 SizeHintRole）；最小区间尺寸钳制由表头
 *       resizeSection 承接（setColumnWidth 回读段尺寸）。
 */
void XTableView_resizeColumnToContents(XTableView* self, int column);
/** @brief 按内容调整全部列宽（对标 resizeColumnsToContents；逐列调用
 *         resizeColumnToContents）。 @param self 目标视图指针。 @return 无返回值。 */
void XTableView_resizeColumnsToContents(XTableView* self);
/**
 * @brief 按内容调整行高（对标 resizeRowToContents）。
 *
 * @param self 目标视图指针。
 * @param row 行号（无模型或越界忽略）。
 * @return 无返回值。
 *
 * @note [Qt 对齐 2026-11-18 / TABLEVIEW2 2026-12-10] 与内容测高**同一入口**
 *       （xtv_autoRowHeightEx bypass=true）：逐可见列对「单行文本高 / 换行
 *       文本高 / 勾选框 / 装饰 / 委托 SizeHint」**取最大**（互不叠加；委托
 *       SizeHint 已经是完整条目高时不会被再加一份换行高）。wordWrap=true
 *       时换行文本按列宽经 XTextLayout 测算（等价 Qt sizeHintForRow 的
 *       delegate sizeHint 带列宽约束）；**wordWrap=false 时仍询问委托
 *       SizeHint**（Qt resizeRowToContents 无条件走 sizeHintForRow，
 *       qtableview.cpp:2408/3315-3320，与 wordWrap 无关），只是换行贡献
 *       按单行计。
 * @note [TABLEVIEW2 2026-12-10] 结果与垂直表头 sectionSizeHint 取最大
 *       （`qMax(content, verticalHeader->sectionSizeHint(row))`，
 *       qtableview.cpp:3316-3320；对标 XHeaderView_sectionSizeHint），并
 *       **恒写逐行覆写**（短内容不再早退保留「未覆写」态）——无模型/越界
 *       才早退（Qt 的 sectionSizeHint(-1) 不改写语义）。只影响 row 这一行，
 *       其余行不变；覆写优先于 rowHeight 的缺省段高。
 */
void XTableView_resizeRowToContents(XTableView* self, int row);
/** @brief 按内容调整全部行高（对齐 QTableView::resizeRowsToContents）。
 * @param self 目标视图指针；为 NULL 无操作。 @return 无返回值。
 * @note 逐行调用 XTableView_resizeRowToContents；每行结果与各自垂直表头
 *       sectionSizeHint 取最大并恒写覆写。wrap=false 时本入口仍按 Qt
 *       sizeHintForRow 询问委托 SizeHint（可大于 24，如委托总高 91），
 *       与 rowHeight 的「恒缺省段高、不测内容」是两条独立路径
 *       （resizeRowToContents 与 wordWrap 无关，qtableview.cpp:2408/
 *       3315-3320），不是两套测高公式。 */
void XTableView_resizeRowsToContents(XTableView* self);

/* ==================== 网格（对标 QTableView::showGrid/gridStyle） ==================== */

/** @brief 设置网格显示（等价 gridStyle != NoGrid 的开关形式，两者联动：
 *         开时若无风格则回落实线，关时风格置 NoGrid）。
 * @param self 目标视图指针。 @param show true 显示。 @return 无返回值。 */
void XTableView_setShowGrid(XTableView* self, bool show);
/** @brief 查询网格显示（等价 gridStyle() != NoGrid）。 @param self 目标视图指针。 @return 显示返回 true。 */
bool XTableView_showGrid(const XTableView* self);
/** @brief 设置网格线风格（对标 setGridStyle；接受 XTableViewGridStyle
 *         全部 7 值 = Qt::PenStyle 值域，越界值忽略）。
 * @param self 目标视图指针。 @param style 网格风格。 @return 无返回值。
 * @note 本库 showGrid 与 gridStyle 仍联动（开时风格回落实线、关时置
 *       NoPen）——Qt 两者独立（showGrid=false + gridStyle=Dash 保持
 *       关闭）；联动口径为既有登记差异，按笔型画线后仍成立。 */
void XTableView_setGridStyle(XTableView* self, int style);
/** @brief 查询网格线风格（对标 gridStyle）。 @param self 目标视图指针。 @return 网格风格（XTableViewGridStyle）。 */
int XTableView_gridStyle(const XTableView* self);

/* ==================== 文本与角按钮（对标 QTableView） ==================== */

/** @brief 设置单元格文本自动换行开关（对标 setWordWrap）。
 * @param self 目标视图指针。 @param wrap true 自动换行。 @return 无返回值。
 *
 * @note [Qt 对齐 2026-11-18 / TABLEVIEW2 2026-12-10] 真兑现（此前只存标志位、
 *       绘制恒单行）：条目文本按列宽经 XTextLayout 换行绘制（XItemDelegate
 *       的 WrapText 特征位；XItemDelegate_drawText，等价
 *       QAbstractItemView::initViewItemOption 的 wrapItemText 分支 +
 *       QItemDelegate::drawDisplay 的 wrap 路径）。置位还令自动行高缓存
 *       失效，供后续显式 resizeRowToContents 按新 wrap 口径重测。
 * @note [TABLEVIEW2 2026-12-10] 按 Qt qtableview.cpp:2824-2832，`setWordWrap`
 *       只置 wrapItemText 并请求 verticalHeader->resizeSections()，**不**
 *       直接改行高（本机 Qt 6.8.0 探针：缺省模式下行高不变，需
 *       resizeRowsToContents 才按换行内容长高/回落）。本入口同口径：不按
 *       内容改行高；行高恒由 rowHeight 的段尺寸（缺省/逐行覆写）决定，
 *       覆写只能由 resizeRowToContents 显式写入。此前「未覆写行按内容自动
 *       测高并入 rowHeight / 关 wrap 回落 24」是登记差异，本批已翻回 Qt。 */
void XTableView_setWordWrap(XTableView* self, bool wrap);
/** @brief 查询自动换行开关（对标 wordWrap）。 @param self 目标视图指针。 @return 启用返回 true。 */
bool XTableView_wordWrap(const XTableView* self);
/** @brief 设置左上角按钮启用开关（对标 setCornerButtonEnabled）。
 * @param self 目标视图指针。 @param enable true 启用。 @return 无返回值。
 *
 * @note [table-header 子控件化 2026-11-28] 角按钮是**真实子控件**
 *       XTableCornerButton : XAbstractButton（Qt 同构：QTableCornerButton
 *       : QAbstractButton，qtableview.cpp:551-598；构造即建、父为本视图，
 *       qtableview.cpp:594）。本入口 = 子件 `setEnabled(enable)`
 *       （Qt qtableview.cpp:2852-2855）：仍绘制（Qt 不禁用可见性），但
 *       点击不响应。子件自身 paintEvent 画 CE_Header（state =
 *       Enabled/Active/Sunken、position = OnlyOneSection、无文本）；
 *       clicked 直连视图 selectAll（qtableview.cpp:594-597，构造时经
 *       XObject_connect 接线）；几何由 XTableView_syncCornerButton 维护
 *       （行头区隐藏 ⇒ 子件 hidden，Qt updateGeometries 同款）。
 *       观感/命中/样式表三面都以子件为事实源：QSS 规则按子件类名
 *       `XTableCornerButton` 匹配（状态伪类含 `:disabled`/`:pressed`）。 */
void XTableView_setCornerButtonEnabled(XTableView* self, bool enable);
/** @brief 查询左上角按钮启用开关（对标 isCornerButtonEnabled）。
 * @param self 目标视图指针。 @return 启用返回 true。 */
bool XTableView_isCornerButtonEnabled(const XTableView* self);

/* ==================== 行头区（对标 QTableView::verticalHeader 的可见性/宽度） ====================
 * [B7 2026-11-18] Qt 的垂直表头是可选 QHeaderView 子控件：可见时占据
 * 视口左缘一条（宽度由段内容 sizeHint 决定），隐藏时**整条不占宽**，
 * 列视口起点回到 0（QTableView::updateGeometries 用
 * `verticalHeader->isHidden()` 决定 setViewportMargins 的左边距，
 * qtableview.cpp:2279-2293）。本框架表头由视图内自绘（无可见子控件），
 * 因此把「可见性 + 宽度」收敛为视图属性：行头宽是列几何的唯一偏移量。
 * 缺省隐藏（宽 0）⇒ 既有裸视图的绘制/命中/滚动**零漂移**。
 * @note 内建 XHeaderView 对象（XTableView_verticalHeader）只承载段尺寸/
 *       隐藏/排序状态（视图绘制仍自绘，见 setHorizontalHeader 的 @note）；
 *       行头区**是否占宽**由本视图的 m_vHeaderVisible / m_vHeaderWidth
 *       决定，不从表头对象的 QWidget 可见位推导。 */

/**
 * @brief 显示/隐藏行头区（行号列；对标 `verticalHeader()->setVisible`）。
 * @param self 目标视图指针；为 NULL 无操作。
 * @param visible true=显示；false=隐藏（缺省）。
 * @return 无返回值。
 * @note 显示且行头宽处于自动口径时，按当前模型最大行号文本宽 + 内边距
 *       测算宽度；隐藏/显示切换会重算滚动范围与水平表头可用长。
 * @note 派生宿主（XTableWidget）请走 `XTableWidget_setVerticalHeaderVisible`
 *       ——它还要维护条目矩阵布局（Stretch 分配、内容尺寸）；本入口在
 *       该宿主上只改标志并请求重绘（不写宿主的滚动范围/可用长，避免两套
 *       内容尺寸引擎互相覆盖）。
 */
void XTableView_setVerticalHeaderVisible(XTableView* self, bool visible);
/** @brief 查询行头区是否可见（对标 `verticalHeader()->isVisible`）。
 * @param self 目标视图指针；为 NULL 返回 false。
 * @return 可见返回 true（缺省 false）。 */
bool XTableView_isVerticalHeaderVisible(const XTableView* self);

/**
 * @brief 设置行头区宽度（像素）。
 * @param self 目标视图指针；为 NULL 无操作。
 * @param width > 0 显式宽度；<= 0 恢复自动测算（最大行号文本宽 +
 *        左右内边距，最小 24px）。
 * @return 无返回值。
 * @note 行头隐藏时只记录配置、不占宽；可见时（裸视图）立即重算滚动范围与
 *       水平表头可用长——列视口位置/命中/视觉矩形/编辑器矩形同拍。
 *       派生宿主（XTableWidget）用 `XTableWidget_setVerticalHeaderWidth`
 *       维护宿主布局；本入口在宿主上只改字段并请求重绘。
 */
void XTableView_setVerticalHeaderWidth(XTableView* self, int width);
/** @brief 查询行头区当前占宽（像素；对标 `verticalHeader()->width()`
 *         的可见性语义：隐藏返回 0）。
 * @param self 目标视图指针；为 NULL 返回 0。
 * @return 行头区宽度；隐藏返回 0。 */
int XTableView_verticalHeaderWidth(const XTableView* self);

/* ==================== 内部共享：角按钮子控件（XTableWidget 复用；非 Qt 公共面） ====================
 * [table-header 2026-11-28] 角按钮从「视图内自绘区」升级为**真实子控件**
 * （对标 Qt QTableCornerButton : QAbstractButton，qtableview.cpp:551-598）：
 * 可命中（childAt 目标即子件）、可绘制（子件自己的 paintEvent 走 CE_Header）、
 * 可被样式表作用（规则按子件类名 XTableCornerButton 匹配）。类定义在
 * XTableView.c 内（Qt 同构：私有类定义在 qtableview.cpp）——本节只暴露
 * 以 XWidget 指针/几何承载的内部面；原「视图自绘区」入口
 * cornerRectEx/drawCornerButton/drawCornerButtonEx 已删除（不保留包装）。
 * [按值返回 2026-11-25] 的零矩形约定继续成立。 */

/**
 * @brief 角按钮命中矩形（控件坐标；`{0,0,行头宽,表头带高}`，按值返回）。
 * @internal 供 XTableWidget 的鼠标处理复用；不属于 Qt 公共 API。
 * @param self 目标视图指针。
 * @return 角按钮子控件当前几何；**行头区不可见（子控件 hidden）或 self
 *         为 NULL 时返回零矩形 `{0,0,0,0}`** ⇒ 调用方以 `!XRect_isNull(&r)`
 *         判「角按钮存在」。矩形事实源是子控件自身几何（裸视图高 =
 *         XTV_HEADER_H、宿主高 = m_headerHeight，经 EXTableView_
 *         CornerHeaderHeight 虚槽在几何同步时写入）。
 */
XRect XTableView_cornerRect(const XTableView* self);
/** @brief 角按钮当前是否可响应点击（角按钮子控件存在且 enabled；
 *         `setCornerButtonEnabled` = 子件 setEnabled，Qt 同）。
 * @internal 子件 enabled 已含视图启用链（XWidget_isEnabled 沿父链），
 *           故「开关关/视图禁用/行头隐藏」三态都落到 false。 */
bool XTableView_cornerActive(const XTableView* self);
/**
 * @brief 角按钮子控件借用指针（X 扩展入口；Qt 的 QTableCornerButton 是
 *        qtableview.cpp 私有类、公共面不可达，本库以基类指针暴露同一
 *        事实源供宿主/回归取证）。
 * @internal 对标 QTableViewPrivate::cornerWidget（qtableview.cpp:594）。
 * @param self 目标视图指针；可为 NULL。
 * @return 角按钮子控件借用指针（归视图所有，禁止释放）；未创建（构造
 *         前析构后）、self 为 NULL 返回 NULL。行头隐藏时子控件 hidden
 *         但**指针仍非 NULL**（Qt 同：隐藏不销毁）。
 */
XWidget* XTableView_cornerButtonWidget(const XTableView* self);
/**
 * @brief 角按钮子控件几何/可见性同步（对标 QTableView::updateGeometries
 *        的 cornerWidget 摆放分支，qtableview.cpp:2314-2320）。
 * @internal 单一收口：矩形 = {0, 0, 行头区宽, EXTableView_CornerHeaderHeight
 *           虚槽高}；行头区宽 <= 0 ⇒ 子件 hidden（Qt 同款）。宿主的
 *           setVerticalHeaderVisible/Width 与基类几何收口
 *           （xtv_vHeaderGeometryChanged）都经本入口；宽不变时只归一
 *           hidden 位，不重复 setGeometry。
 * @param self 目标视图指针；为 NULL 无操作。
 */
void XTableView_syncCornerButton(XTableView* self);

/* ==================== 位置反查（对标 QTableView::rowAt/columnAt） ==================== */

/** @brief 位置反查行号（对标 rowAt；y 为控件坐标，自动扣除表头区，
 *         隐藏行高度按 0 跳过；无命中返回 -1）。
 * @param self 目标视图指针。 @param y 纵向坐标（像素）。 @return 行号；越界/无模型返回 -1。 */
int XTableView_rowAt(const XTableView* self, int y);
/** @brief 位置反查列号（对标 columnAt；x 为控件坐标，隐藏列宽度按 0
 *         跳过；无命中返回 -1）。
 * @param self 目标视图指针。 @param x 横向坐标（像素）。 @return 列号；越界/无模型返回 -1。 */
int XTableView_columnAt(const XTableView* self, int x);

/**
 * @brief 视图坐标 → 单元格（对齐 `QTableView::indexAt`）。
 *
 * @param self   目标视图；为 NULL 时两个输出均置 -1。
 * @param x      横向坐标（像素，视口坐标）。
 * @param y      纵向坐标（像素，视口坐标）。
 * @param outRow 行号输出；可为 NULL。未命中写 -1。
 * @param outCol 列号输出；可为 NULL。未命中写 -1。
 * @return 命中返回 true；未命中返回 false。
 * @note   对齐 Qt：命中落在合并区间的被覆盖格时输出吸附到区间原点。
 *         rowAt/columnAt **任一为 -1**（负坐标、行头带、表头带、超右/
 *         下缘或空表）即未命中并返回 false（QTableView::indexAt，
 *         qtableview.cpp:1695-1707：两个命中都 >=0 才返回有效索引；
 *         本库旧实现把横向越界吸附首/末列的行为已删除）。
 */
bool XTableView_indexAt(const XTableView* self, int x, int y,
                        int* outRow, int* outCol);

/* ==================== 行/列视口位置（对标 rowViewportPosition/columnViewportPosition） ==================== */

/**
 * @brief 查询行的视口起点纵坐标（对标 rowViewportPosition）。
 *
 * @param self 目标视图指针。
 * @param row 行号。
 * @return 纵坐标（像素）= 顶部表头区高（内嵌自绘表头）+ 该行之前各
 *         可见行高累计；隐藏行占高 0 跳过。无模型、越界或 self 为空
 *         返回 -1。
 *
 * @note 与 rowAt 同一坐标系（视口坐标，**含垂直滚动偏移**——对标 Qt
 *       rowViewportPosition = verticalHeader->sectionViewportPosition，
 *       qtableview.cpp:2615-2619 + qheaderview.cpp:645-656），二者互逆：
 *       rowAt(rowViewportPosition(row)) == row。目标行为隐藏行时返回
 *       其前序可见行的累计终点（同下一可见行起点）。
 */
int XTableView_rowViewportPosition(const XTableView* self, int row);
/**
 * @brief 查询列的视口起点横坐标（对标 columnViewportPosition）。
 *
 * @param self 目标视图指针。
 * @param column 列号。
 * @return 横坐标（像素）= 左侧行头区宽（隐藏为 0；[B7 2026-11-18] 见
 *         XTableView_setVerticalHeaderVisible）+ 该列之前各可见列宽累计
 *         − 横向滚动偏移；隐藏列占宽 0 跳过。无模型、越界或 self 为空
 *         返回 -1。
 *
 * @note 与 columnAt 同一坐标系（视口坐标，**含横向滚动偏移**——对标 Qt
 *       columnViewportPosition = horizontalHeader->sectionViewportPosition，
 *       qtableview.cpp:2621-2625 + qheaderview.cpp:645-656），二者互逆：
 *       columnAt(columnViewportPosition(column)) == column（可见列）。
 *       目标列为隐藏列时返回其前序可见列的累计终点（同下一可见列起点）。
 */
int XTableView_columnViewportPosition(const XTableView* self, int column);

/* ==================== 滚动与偏移（对标 QTableView::scrollTo/horizontalOffset/verticalOffset） ==================== */

/**
 * @brief 滚动使指定单元格可见（对标 QAbstractItemView::scrollTo 的
 *        QTableView 公共面；EnsureVisible 语义）。
 *
 * @param self 目标视图指针。
 * @param row 行号。
 * @param column 列号。
 * @return 无返回值。self 为空或坐标非法为无操作。
 * @note 转发基类 XAbstractItemView_scrollTo（Qt QTableView::scrollTo
 *       → 基类同签名的公共面形态；Hint 重载经 scrollToHint 提供）。
 */
void XTableView_scrollTo(XTableView* self, int row, int column, int hint);
/**
 * @brief 查询水平滚动偏移（对标 QTableView::horizontalOffset = 水平
 *        滚动条值）。
 *
 * @param self 目标视图指针。
 * @return 水平滚动条当前值；无滚动条或 self 为空返回 0。
 */
int XTableView_horizontalOffset(const XTableView* self);
/**
 * @brief 查询垂直滚动偏移（对标 QTableView::verticalOffset = 垂直
 *        滚动条值）。
 *
 * @param self 目标视图指针。
 * @return 垂直滚动条当前值；无滚动条或 self 为空返回 0。
 */
int XTableView_verticalOffset(const XTableView* self);

/* ==================== 视觉矩形（对标 QTableView::visualRect） ==================== */

/**
 * @brief 查询单元格（行 row、列 column）的视觉矩形（对标 visualRect）。
 *
 * @param self 目标视图指针。
 * @param row 行号。
 * @param column 列号。
 * @return 视口坐标下的单元格矩形：x = columnViewportPosition(column)、
 *         y = rowViewportPosition(row)、宽 = columnWidth(column)、
 *         高 = rowHeight(row)；showGrid 为真时宽高各再减 1（网格线
 *         内缩，对齐 QTableView::visualRect 的 `colw - i × rowh - i`，
 *         i = showGrid() ? 1 : 0；0 尺寸单元下限钳到 0，不返回负宽高）；
 *         self 为空、无模型、行/列越界或行/列隐藏返回空矩形 {0,0,0,0}。
 *
 * @note 与 rowAt/columnAt 同一坐标系（视口坐标，**含横/纵滚动偏移**；
 *       y 向含顶部内嵌表头区高度、x 向自左侧行头区右缘起（行头隐藏时
 *       为 0；[B7]）；隐藏行/列占高/宽 0
 *       跳过，隐藏单元格不可见故返回空矩形（对标 Qt 不可见条目返回
 *       空矩形）。
 */
XRect XTableView_visualRect(const XTableView* self, int row, int column);

/* ==================== 行/列隐藏（对标 QTableView） ==================== */

/** @brief 设置行隐藏（对标 setRowHidden；状态表按需扩容，默认不隐藏）。
 * @param self 目标视图指针。 @param row 行号。 @param hide true 隐藏。 @return 无返回值。
 * @note 与 Qt 一致同步转发 verticalHeader->setSectionHidden（垂直表头段
 *       存在时；qtableview.cpp:2680-2686），隐藏行段尺寸按 0 计。
 * @note [TABLESPAN 2026-12-10] 边界钳制对齐 Qt（qtableview.cpp:2680-2686
 *       `row >= d->verticalHeader->count()` 早退）：垂直表头段数 >0 且
 *       row 越段时拒绝，不写状态表。段数为 0（裸配置/未挂模型）时保留
 *       本库扩展：先收自管表，模型扩行后由维度同步补推表头
 *       （xtv_syncHiddenTables 的单一事实源收口）。 */
void XTableView_setRowHidden(XTableView* self, int row, bool hide);
/** @brief 查询行隐藏（对标 isRowHidden；越界或未建表返回 false）。
 * @param self 目标视图指针。 @param row 行号。 @return 隐藏返回 true。 */
bool XTableView_isRowHidden(const XTableView* self, int row);
/** @brief 设置列隐藏（对标 setColumnHidden；状态表按需扩容，默认不隐藏）。
 * @param self 目标视图指针。 @param column 列号。 @param hide true 隐藏。 @return 无返回值。
 * @note 与 Qt 一致同步转发 horizontalHeader->setSectionHidden（水平表头段
 *       存在时；qtableview.cpp:2705-2711）⇒ columnWidth/表头段位置按隐藏列
 *       计 0（Qt QHeaderView::sectionSize 对隐藏段返回 0）。 */
void XTableView_setColumnHidden(XTableView* self, int column, bool hide);
/** @brief 查询列隐藏（对标 isColumnHidden；越界或未建表返回 false）。
 * @param self 目标视图指针。 @param column 列号。 @return 隐藏返回 true。 */
bool XTableView_isColumnHidden(const XTableView* self, int column);
/** @brief 隐藏行便捷接口（对标 hideRow；等价 setRowHidden(row, true)）。
 * @param self 目标视图指针。 @param row 行号。 @return 无返回值。 */
void XTableView_hideRow(XTableView* self, int row);
/** @brief 显示行便捷接口（对标 showRow；等价 setRowHidden(row, false)）。
 * @param self 目标视图指针。 @param row 行号。 @return 无返回值。 */
void XTableView_showRow(XTableView* self, int row);
/** @brief 隐藏列便捷接口（对标 hideColumn；等价 setColumnHidden(column, true)）。
 * @param self 目标视图指针。 @param column 列号。 @return 无返回值。 */
void XTableView_hideColumn(XTableView* self, int column);
/** @brief 显示列便捷接口（对标 showColumn；等价 setColumnHidden(column, false)）。
 * @param self 目标视图指针。 @param column 列号。 @return 无返回值。 */
void XTableView_showColumn(XTableView* self, int column);

/* ==================== 跨行/列合并（对标 QTableView::setSpan/spanAt/clearSpans） ==================== */

/**
 * @brief 设置单元格合并区间（对标 setSpan）。
 * @param self 目标视图指针。 @param row 原点行号。 @param column 原点列号。
 * @param rowSpan 跨行数。 @param columnSpan 跨列数。
 * @return 无返回值（区间变化时请求一次重绘）。
 * @note 对标 Qt 语义：rowSpan/columnSpan 均 <=1 时移除该原点已有区间，
 *       任一 <=0 忽略；同原点重复设置替换旧值；区间可超出当前模型
 *       范围（绘制按可见范围收敛，对标 Qt 区间与模型尺寸解耦）。
 */
void XTableView_setSpan(XTableView* self, int row, int column,
                        int rowSpan, int columnSpan);
/** @brief 查询单元格所属合并区间的跨行数（对齐 `QTableView::rowSpan`）。
 * @param self 目标视图；可为 NULL。
 * @param row 行号。
 * @param column 列号。
 * @return 跨行数；未合并、参数越界或 self 为 NULL 返回 1。 */
int XTableView_rowSpan(const XTableView* self, int row, int column);

/** @brief 查询单元格所属合并区间的跨列数（对齐 `QTableView::columnSpan`）。
 * @param self 目标视图；可为 NULL。
 * @param row 行号。
 * @param column 列号。
 * @return 跨列数；未合并、参数越界或 self 为 NULL 返回 1。 */
int XTableView_columnSpan(const XTableView* self, int row, int column);

/** @brief 清除全部跨行/跨列合并（对标 clearSpans）。
 * @param self 目标视图指针。 @return 无返回值（有区间时请求一次重绘）。
 * @note 仅清空区间表（容量保留），对标 Qt 语义。 */
void XTableView_clearSpans(XTableView* self);

/* ==================== 合并区间随行列增删迁移（P0-32） ====================
 * [为什么要有] Qt 在 QTableView::setModel 里把模型的 rowsInserted/
 * columnsInserted/rowsRemoved/columnsRemoved 接到 span 维护槽
 * （qtableview.cpp:1267-1280 → QTableViewPrivate::updateSpanInsertedRows
 * 等 → QSpanCollection::updateInsertedRows/…，qtableview.cpp:185-437）；
 * 本库此前 span 只在 setSpan/clearSpans 增删 ⇒ 行/列增删后合并区间
 * 不迁移、合并单元格错位（XTableWidget 的 m_cells 平移与合并区间脱节）。
 * 本库便利类按调用点迁移（XTableWidget 的增删入口显式调用），维护
 * 模型信号接线收敛为这两个入口。 */

/**
 * @brief 行/列插入后迁移合并区间（对标 QSpanCollection::updateInsertedRows/
 *        updateInsertedColumns，qtableview.cpp:185-249）。
 *
 * @param self 目标视图指针；为 NULL 或无区间为空操作。
 * @param rows true=行轴迁移（行插入），false=列轴迁移（列插入）。
 * @param start 插入起始行/列号（>=0）。
 * @param end 插入区间末行/列号（>=start；delta = end-start+1）。
 * @return 无返回值。
 * @note 迁移规则（Qt 同款）：区间整体在插入位之前（底边 < start）不动；
 *       跨越/命中插入位的区间底边推进 delta（原点在插入位之前的区间
 *       被「拉长」覆盖新行/列）；原点在插入位及之后的区间整体平移
 *       delta。纯状态迁移，不触发重绘（调用方自行刷新）。
 */
void XTableView_shiftSpansForInsert(XTableView* self, bool rows, int start,
                                    int end);

/**
 * @brief 行/列删除后迁移合并区间（对标 QSpanCollection::updateRemovedRows/
 *        updateRemovedColumns，qtableview.cpp:310-437）。
 *
 * @param self 目标视图指针；为 NULL 或无区间为空操作。
 * @param rows true=行轴迁移（行删除），false=列轴迁移（列删除）。
 * @param start 删除起始行/列号（>=0）。
 * @param end 删除区间末行/列号（>=start；delta = end-start+1）。
 * @return 无返回值。
 * @note 迁移规则（Qt 同款）：区间整体在删除位之前不动；整个落在删除
 *       区间内的区间删除；起点在删除位之前、终点落在区间内的区间截尾
 *       （底边 = start-1）；横跨删除区间的区间跳过删除段（跨度减
 *       delta）；起点在删除位之后的区间按 delta 上移/左移。区间缩到
 *       1×1 时一并删除（Qt 同）。纯状态迁移，不触发重绘。
 */
void XTableView_shiftSpansForDelete(XTableView* self, bool rows, int start,
                                    int end);

/* ==================== 表头对象挂接（对标 QTableView::setHorizontalHeader/verticalHeader） ==================== */

/**
 * @brief 挂接水平表头对象（对标 setHorizontalHeader）。
 *
 * @param self 目标视图指针。
 * @param header 表头对象；方向必须为水平（0），否则忽略（本库的安全扩展；
 *               Qt 不校验方向）。
 * @return 无返回值。
 *
 * @note **Qt 所有权语义（gap 166，2026-11-11 对齐）**：非 NULL 新表头
 *       `setParent(this)` 成为本视图子控件、`setFirstSectionMovable(true)`，
 *       并把 sectionResized/sectionMoved/sectionCountChanged/
 *       sectionHandleDoubleClicked→resizeColumnToContents（[TABLESPAN
 *       2026-12-10] 补齐，qtableview.cpp:1392-1393）/geometriesChanged
 *       重接到视图（qtableview.cpp:1366-1399）；
 *       被替换的旧表头**以本视图为父**时删除（视图拥有的内建表头随替换
 *       回收）。传 NULL 是本库扩展（Qt 头指针不可为空、无对应分支——Qt
 *       对 NULL/同头早退保留原表头）：只解挂不析构，调用方仍可自行释放。
 * @note 表头对象承载段尺寸/排序/隐藏状态，视图绘制仍为内嵌自绘
 *       （顶部 XTV_HEADER_H 常量表头区）；段尺寸以表头为事实源、视图
 *       数组为镜像（sectionResized 回写）。
 */
void XTableView_setHorizontalHeader(XTableView* self, XHeaderView* header);
/** @brief 查询水平表头对象（对标 horizontalHeader）。
 * @param self 目标视图指针。 @return 借用指针；未挂接或 self 为空返回 NULL。 */
XHeaderView* XTableView_horizontalHeader(const XTableView* self);
/**
 * @brief 挂接垂直表头对象（对标 setVerticalHeader）。
 *
 * @param self 目标视图指针。
 * @param header 表头对象；方向必须为垂直（1），否则忽略。
 * @return 无返回值。
 *
 * @note 所有权/接线口径同 setHorizontalHeader（qtableview.cpp:1405-1438）：
 *       新表头 setParent(this)，旧表头（父为本视图时）删除，几何信号
 *       重接（sectionResized 回写逐行行高覆写表）；另接 Qt
 *       verHeaderConnections 的 `sectionPressed → selectRow`、
 *       `sectionEntered → selectRow(row,false)`（qtableview.cpp:1432-1439，
 *       2026-11-26 views-b 补齐）与 `sectionHandleDoubleClicked →
 *       resizeRowToContents`（[TABLESPAN 2026-12-10] 补齐，
 *       qtableview.cpp:1434-1435；解挂时一并断开）。传 NULL 为解挂扩展
 *       （Qt 对 NULL/同头早退保留原表头）。
 * @note [B7 2026-11-18] 行头**区**（行号列占宽/绘制）的可见性与宽度是
 *       视图属性（XTableView_setVerticalHeaderVisible/Width），不随替换
 *       表头对象变化——本库表头对象只承载段状态（视图自绘，见
 *       setHorizontalHeader @note），不当作可见子控件使用。
 */
void XTableView_setVerticalHeader(XTableView* self, XHeaderView* header);
/** @brief 查询垂直表头对象（对标 verticalHeader）。
 * @param self 目标视图指针。 @return 借用指针；未挂接或 self 为空返回 NULL。 */
XHeaderView* XTableView_verticalHeader(const XTableView* self);

/* ==================== 排序（对标 QTableView） ==================== */

/**
 * @brief 设置排序开关（对标 setSortingEnabled，Qt 四步，qtableview.cpp:
 *        2738-2758）。
 *
 * @param self 目标视图指针。 @param enable true 启用。
 * @return 无返回值。
 * @note Qt 四步：① `horizontalHeader()->setSortIndicatorShown(enable)`；
 *       ② 断开既有动态表头接线；③ enable 时**先**按当前指示段调
 *       sortByColumn 立即排序（须在接线/置位之前，否则不会对模型排序，
 *       Qt 源注释原文），再接 `sortIndicatorChanged → 排序虚槽`；
 *       ④ disable 时接 `sectionPressed/sectionEntered → selectColumn`
 *       （点表头选列，qtableview.cpp:2751-2756）；最后写 sortingEnabled。
 */
void XTableView_setSortingEnabled(XTableView* self, bool enable);
/** @brief 查询排序开关。 @param self 目标视图指针。 @return 启用返回 true。 */
bool XTableView_isSortingEnabled(const XTableView* self);
/**
 * @brief 按列排序（对标 sortByColumn，qtableview.cpp:3375-3384）。
 *
 * @param self 目标视图指针。 @param column 列号（-1 恢复自然序；<-1 忽略）。
 * @param order 0 升序/1 降序。
 * @return 无返回值。
 * @note 先 `header->setSortIndicator(column, order)`；排序未使能或指示段
 *       与入参同段同序（setSortIndicator 同值早退不会发
 *       sortIndicatorChanged）时**立即**经 EXTableView_SortByColumn 虚槽
 *       排序——缺省排模型，XTableWidget 覆写为条目矩阵排序
 *       （XTableWidget_sortItems，两份存储必须一起排）。
 */
void XTableView_sortByColumn(XTableView* self, int column, int order);

/* ==================== 行/列选择（对标 QTableView::selectRow/selectColumn） ==================== */

/**
 * @brief 选择整行（Qt 公有入口；qtableview.cpp:3247-3251
 *        `d->selectRow(row, true)`）。
 *
 * @param self 目标视图指针。 @param row 行号（<0 忽略）。
 * @return 无返回值。
 * @note 等价 `XTableView_selectRow_2(self, row, true)`：行为闸
 *       （:3485-3488）→ 选择命令（虚槽 EXAbstractItemView_SelectionCommand，
 *       :3493）→ 锚点（:3502-3504）→ 非单选 Toggle 分支（:3506-3513）→
 *       选区「锚..目标」+ Rows（:3517-3524）。
 *       **Qt 语义提醒**：公有入口 anchor=true 且缺省选择命令不含 Current
 *       ⇒ 每次调用都重设锚，MultiSelection 下连续两次公有调用是「并入
 *       两行」而非选中区间；区间扩展只出现在 anchor=false 的拖选延续
 *       （Qt 表头 sectionEntered → selectRow(row,false)，:1439）。
 */
void XTableView_selectRow(XTableView* self, int row);
/**
 * @brief 选择整行（带 anchor 参数；Qt QTableViewPrivate::selectRow 的
 *        C 形态，qtableview.cpp:3481-3526）。
 *
 * @param self 目标视图指针。 @param row 行号（<0 忽略）。
 * @param anchor true=公有入口/首击口径（Qt :3247-3250）；false=拖选延续
 *               口径（Qt :1439 sectionEntered）——保留首击锚并复用
 *               ctrlDragSelectionFlag，选区取「锚..目标」区间。
 * @return 无返回值。
 * @note 表头接线（Qt verHeaderConnections，qtableview.cpp:1432-1439）：
 *       垂直表头 `sectionPressed` → 公有入口（anchor=true）、
 *       `sectionEntered` → 本入口 anchor=false（拖选整段行）。
 *       垂直表头发生过段移动时，锚..目标区间改走
 *       `setSelection(visualRect(upper)|visualRect(lower), command|Rows)`
 *       由视觉序映射回逻辑行（qtableview.cpp:3520-3523）。
 */
void XTableView_selectRow_2(XTableView* self, int row, bool anchor);
/**
 * @brief 选择整列（Qt 公有入口；qtableview.cpp:3259-3263
 *        `d->selectColumn(column, true)`）。
 *
 * @param self 目标视图指针。 @param column 列号（<0 忽略）。
 * @return 无返回值。
 * @note 等价 `XTableView_selectColumn_2(self, column, true)`；Qt 语义同
 *       selectRow（公有入口 anchor=true 每次重设锚）。
 */
void XTableView_selectColumn(XTableView* self, int column);
/**
 * @brief 选择整列（带 anchor 参数；Qt QTableViewPrivate::selectColumn，
 *        qtableview.cpp:3528-3573）。
 *
 * @param self 目标视图指针。 @param column 列号（<0 忽略）。
 * @param anchor true=公有入口口径；false=拖选延续口径（Qt :2755
 *               sectionEntered → d->selectColumn(column,false)）。
 * @return 无返回值。
 * @note selectedColumns(row) 的 Qt 同款生产消费点之一
 *       （qtableview.cpp:3556，Toggle 分支命中判定）。
 * @note 水平表头发生过段移动时，锚..目标区间改走
 *       `setSelection(visualRect(left)|visualRect(right), command|Columns)`
 *       由视觉序映射回逻辑列（qtableview.cpp:3567-3570）。
 */
void XTableView_selectColumn_2(XTableView* self, int column, bool anchor);

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */
#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XTABLEVIEW_H */
