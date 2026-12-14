/**
 * @file       XAbstractItemView.h
 * @brief      XAbstractItemView 抽象条目视图基类公开 API（对标 Qt 6.8
 *             QAbstractItemView）。
 * @details    承载条目视图通用状态与行为：当前索引、选择模式/行为、编辑
 *             触发与编辑闭环（委托/持久编辑器/条目控件）、role 叠加数据、
 *             键盘搜索、滚动控制与尺寸提示；数据呈现由 XTableView/
 *             XListView/XTreeView 等派生视图实现。QModelIndex 以
 *             (row,column) 平面索引表达。实现只依赖 XinYueC 抽象层，
 *             禁止调用 Win32、POSIX、Qt 或其他平台 API。
 * @note       模块总开关 XTABLEWIDGET_ON 定义于 XGuiConfig.h，依赖
 *             XWIDGET_ON；关闭时裁剪本头文件全部声明。对象字段由 XClass
 *             生命周期管理，不保证线程安全，调用方应在所属 GUI 线程访问。
 * @author     XinYueC 团队
 */
#ifndef XABSTRACTITEMVIEW_H
#define XABSTRACTITEMVIEW_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XAbstractScrollArea.h"
#include "XAbstractItemModel.h"
#include "XItemSelectionModel.h"
#include "XVector.h"
#include "XStyleOption.h" /* 规范枚举 XAbstractItemViewTextElideMode（2026-11-10 自本头
                             * 上移至样式层；类型名/常量名不变，见下方注记）。 */
#if XWINDOWEVENT_ON
#include "XWindowEvent.h" /* XDropEvent 拖放事件负载（dragEnter/Move/Leave/Drop
                          * 四个虚槽接收 XEvent*，本模块内转型为 XDropEvent*）。 */
#endif /* XWINDOWEVENT_ON */
#if XMIMEDATA_ON
#include "XMimeData.h"   /* startDrag 编码模型侧 mimeData 为 XMimeData（§B2 契约）。 */
#endif /* XMIMEDATA_ON */
#if XPLATFORMINTEGRATION_ON
#include "XPlatformDrag.h" /* 出站拖放引擎 XPlatformDrag（对标 QDrag::exec）。 */
#endif /* XPLATFORMINTEGRATION_ON */

#if XWIDGET_ON && XTABLEWIDGET_ON

/**
 * @brief      编辑触发（对标 Qt 6.8 QAbstractItemView::EditTrigger 位组合）。
 */
typedef enum XAbstractItemViewEditTrigger
{
    XAbstractItemViewEditTrigger_NoEditTriggers = 0,      /**< 不进入编辑。 */
    XAbstractItemViewEditTrigger_CurrentChanged = 1 << 0, /**< 当前项变化即编辑。 */
    XAbstractItemViewEditTrigger_DoubleClicked = 1 << 1,  /**< 双击编辑。 */
    XAbstractItemViewEditTrigger_SelectedClicked = 1 << 2,/**< 选中项单击编辑。 */
    XAbstractItemViewEditTrigger_EditKeyPressed = 1 << 3, /**< 编辑键按下编辑。 */
    XAbstractItemViewEditTrigger_AnyKeyPressed = 1 << 4,  /**< 任意键编辑。 */
    XAbstractItemViewEditTrigger_AllEditTriggers = 0x1f   /**< 全部触发。 */
} XAbstractItemViewEditTrigger;

/**
 * @brief      选择模式（对标 Qt 6.8 QAbstractItemView::SelectionMode）。
 */
typedef enum XAbstractItemViewSelectionMode
{
    XAbstractItemViewSelectionMode_NoSelection = 0,   /**< 禁止选择。 */
    XAbstractItemViewSelectionMode_SingleSelection = 1, /**< 单选。 */
    XAbstractItemViewSelectionMode_MultiSelection = 2,  /**< 多选（无快捷键）。 */
    XAbstractItemViewSelectionMode_ExtendedSelection = 3, /**< 扩展选择（默认）。 */
    XAbstractItemViewSelectionMode_ContiguousSelection = 4 /**< 连续选择。 */
} XAbstractItemViewSelectionMode;

/**
 * @brief      选择行为（对标 Qt 6.8 QAbstractItemView::SelectionBehavior）。
 */
typedef enum XAbstractItemViewSelectionBehavior
{
    XAbstractItemViewSelectionBehavior_SelectItems = 0,    /**< 逐项选择。 */
    XAbstractItemViewSelectionBehavior_SelectRows = 1,     /**< 整行选择。 */
    XAbstractItemViewSelectionBehavior_SelectColumns = 2   /**< 整列选择。 */
} XAbstractItemViewSelectionBehavior;

/**
 * @brief      拖放模式（对标 Qt 6.8 QAbstractItemView::DragDropMode，数值一致）。
 */
typedef enum XAbstractItemViewDragDropMode
{
    XAbstractItemViewDragDropMode_NoDragDrop = 0,   /**< 不支持拖放（默认）。 */
    XAbstractItemViewDragDropMode_DragOnly = 1,     /**< 仅可拖出。 */
    XAbstractItemViewDragDropMode_DropOnly = 2,     /**< 仅可接收。 */
    XAbstractItemViewDragDropMode_DragDrop = 3,     /**< 可拖出亦可接收。 */
    XAbstractItemViewDragDropMode_InternalMove = 4  /**< 仅视图内部移动。 */
} XAbstractItemViewDragDropMode;

/**
 * @brief      拖放指示线位置（对标 Qt 6.8 QAbstractItemView::
 *            DropIndicatorPosition，数值一致）。
 */
typedef enum XAbstractItemViewDropIndicatorPosition
{
    XAbstractItemViewDropIndicatorPosition_OnItem = 0,     /**< 落在条目上（覆盖）。 */
    XAbstractItemViewDropIndicatorPosition_AboveItem = 1,  /**< 条目上边缘之上（插入在上方）。 */
    XAbstractItemViewDropIndicatorPosition_BelowItem = 2,  /**< 条目下边缘之下（插入在下方）。 */
    XAbstractItemViewDropIndicatorPosition_OnViewport = 3  /**< 落在视口空白区（追加到根）。 */
} XAbstractItemViewDropIndicatorPosition;

/**
 * @brief      视图状态机（对标 Qt 6.8 QAbstractItemView::State 的部分值；
 *            数值一致）。本端口只承载拖放与选择相关的三个状态。
 */
typedef enum XAbstractItemViewDragState
{
    XAbstractItemViewDragState_NoState = 0,             /**< 空闲。 */
    XAbstractItemViewDragState_DraggingState = 1,       /**< 拖放进行中。 */
    XAbstractItemViewDragState_DragSelectingState = 2   /**< 左键拖选进行中。 */
} XAbstractItemViewDragState;

/**
 * @brief      视图内光标导航动作（对标 Qt 6.8 QAbstractItemView::
 *            CursorAction，qabstractitemview.h:248-250，**数值逐一同 Qt**）。
 *
 * @note       键盘通路的接入面（Qt 6.8.0 原文 + 本机 offscreen 探针取证，
 *             B24 2026-11-20）：
 *             - Tab/Backtab（qabstractitemview.cpp:2439-2446）以
 *               tabKeyNavigation 为闸调 moveCursor(MoveNext/MovePrevious)；
 *             - 方向键/翻页/Home/End 在 Qt 也走 moveCursor（:2415-2437），
 *               本框架方向键族走既有 delta 位移路径、不经本枚举（与
 *               B21 之前的基类导航一致），故基类 keyPressEvent 只以
 *               MoveNext/MovePrevious 两值调用虚槽；
 *             - 落点语义按视图分型：基类缺省=QTableView 口径
 *               （行主序逐格、表末/表首**回绕**，qtableview.cpp
 *               :1862-1943）；XListView 覆写=QListView 口径（TopToBottom
 *               流的 MoveNext/MoveDown 走 findAvailableRowForward，
 *               MovePrevious/MoveUp 走 findAvailableRowBackward，越界
 *               **返回当前索引停住不回绕**，qlistview.cpp:1140-1177）；
 *               XTreeView 覆写=QTreeView 口径（MoveNext/MoveDown=below、
 *               MovePrevious/MoveUp=above，末/首项 below/above 返回**当前
 *               项自身**停住不回绕，qtreeview.cpp:2274-2288 +
 *               qtreeview_p.h:223-226）。
 */
typedef enum XAbstractItemViewCursorAction
{
    XAbstractItemViewCursorAction_MoveUp = 0,       /**< MoveUp。 */
    XAbstractItemViewCursorAction_MoveDown = 1,     /**< MoveDown。 */
    XAbstractItemViewCursorAction_MoveLeft = 2,     /**< MoveLeft。 */
    XAbstractItemViewCursorAction_MoveRight = 3,    /**< MoveRight。 */
    XAbstractItemViewCursorAction_MoveHome = 4,     /**< MoveHome。 */
    XAbstractItemViewCursorAction_MoveEnd = 5,      /**< MoveEnd。 */
    XAbstractItemViewCursorAction_MovePageUp = 6,   /**< MovePageUp。 */
    XAbstractItemViewCursorAction_MovePageDown = 7, /**< MovePageDown。 */
    XAbstractItemViewCursorAction_MoveNext = 8,     /**< MoveNext（Tab 前进）。 */
    XAbstractItemViewCursorAction_MovePrevious = 9  /**< MovePrevious（Backtab 后退）。 */
} XAbstractItemViewCursorAction;

/**
 * @brief      滚动模式（对标 Qt 6.8 QAbstractItemView::ScrollMode，数值一致）。
 */
typedef enum XAbstractItemViewScrollMode
{
    XAbstractItemViewScrollMode_ScrollPerItem = 0,  /**< 按条目步进滚动（默认）。 */
    XAbstractItemViewScrollMode_ScrollPerPixel = 1  /**< 按像素平滑滚动。 */
} XAbstractItemViewScrollMode;

/**
 * @brief      滚动提示（对标 Qt 6.8 QAbstractItemView::ScrollHint，数值一致）。
 */
typedef enum XAbstractItemViewScrollHint
{
    XAbstractItemViewScrollHint_EnsureVisible = 0,   /**< 仅保证可见（默认）。 */
    XAbstractItemViewScrollHint_PositionAtTop = 1,   /**< 定位到视口顶部。 */
    XAbstractItemViewScrollHint_PositionAtBottom = 2,/**< 定位到视口底部。 */
    XAbstractItemViewScrollHint_PositionAtCenter = 3 /**< 定位到视口中央。 */
} XAbstractItemViewScrollHint;

/* [文本省略模式枚举的去处 2026-11-10] 规范枚举
 * `XAbstractItemViewTextElideMode`（对齐 Qt 6.8 `Qt::TextElideMode`，
 * 数值一致）的**定义已移到样式层 `XStyleOption.h`**（类型名与常量名
 * 不变 ⇒ 调用点零改动）：样式层也要用同一套编号（表头标签省略：
 * `XStyleOptionHeader::m_textElideMode` 与 `XCommonStyle_elideText` 的
 * mode 参数），而本头整段声明被 `#if XWIDGET_ON && XTABLEWIDGET_ON` 守卫
 * 裁剪、样式层不能反向依赖视图层（视图层已依赖样式层，见
 * `XTitleBar_Protected.h` 的先例）。全库仍只有这一套编号。 */

/**
 * @brief      条目数据角色（对标 Qt 6.8 Qt::ItemDataRole，数值一致；
 *             另见 XPlatform/XSql/XSqlGlobal.h 的 XSqlItemDataRole 先例）。
 *
 * @note       本库 QModelIndex 以 (row,column) 平面承载且
 *             XAbstractItemModel 的 data/setData 通路无 role 参数，仅承载
 *             文本；role 维度由视图基类扩展提供（见
 *             XAbstractItemView_itemText 族）：DisplayRole/EditRole 转发
 *             模型文本通路，其余 role 由视图侧叠加存储承载。
 */
typedef enum XItemDataRole
{
    XItemDataRole_DisplayRole = 0,       /**< 显示文本（对标 Qt::DisplayRole）。 */
    XItemDataRole_DecorationRole = 1,    /**< 装饰（图标）承载（对标 DecorationRole）。 */
    XItemDataRole_EditRole = 2,          /**< 编辑器初值（对标 EditRole）。 */
    XItemDataRole_ToolTipRole = 3,       /**< 工具提示（对标 ToolTipRole）。 */
    XItemDataRole_StatusTipRole = 4,     /**< 状态栏提示（对标 StatusTipRole）。 */
    XItemDataRole_WhatsThisRole = 5,     /**< "这是什么"帮助文本（对标 WhatsThisRole）。 */
    XItemDataRole_FontRole = 6,          /**< 字体（对标 FontRole）。 */
    XItemDataRole_TextAlignmentRole = 7, /**< 文本对齐（对标 TextAlignmentRole）。 */
    XItemDataRole_BackgroundRole = 8,    /**< 背景画刷（对标 BackgroundRole）。 */
    XItemDataRole_ForegroundRole = 9,    /**< 前景画刷（对标 ForegroundRole）。 */
    XItemDataRole_CheckStateRole = 10,   /**< 复选状态（对标 CheckStateRole）。 */
    XItemDataRole_SizeHintRole = 13,     /**< 尺寸提示（对标 SizeHintRole）。 */
    XItemDataRole_UserRole = 256         /**< 用户自定义角色起点（对标 UserRole）。 */
} XItemDataRole;

/**
 * @brief      条目复选状态（对标 Qt 6.8 Qt::CheckState，数值一致）。
 */
typedef enum XItemCheckState
{
    XItemCheckState_Unchecked = 0,        /**< 未选中（对标 Qt::Unchecked）。 */
    XItemCheckState_PartiallyChecked = 1, /**< 半选中（对标 Qt::PartiallyChecked）。 */
    XItemCheckState_Checked = 2           /**< 选中（对标 Qt::Checked）。 */
} XItemCheckState;

/** @brief 条目委托前向声明（完整定义见 XItemDelegate.h；视图字段借用承载）。 */
typedef struct XItemDelegate XItemDelegate;
/** @brief 字体前向声明（完整定义见 XFont.h；role 承载为借用指针）。 */
typedef struct XFont XFont;

/** @brief 键盘搜索累积前缀容量（字节，含结尾 NUL；对标 Qt
 *         keyboardSearch 前缀缓冲的每视图成员承载）。 */
#define XABSTRACTITEMVIEW_SEARCH_CAPACITY 64

XCLASS_DEFINE_BEGING(XAbstractItemView)
XCLASS_DEFINE_ENUM(XAbstractItemView, IndexAt) = XCLASS_VTABLE_GET_SIZE(XAbstractScrollArea),
XCLASS_DEFINE_ENUM(XAbstractItemView, VisualRect),
XCLASS_DEFINE_ENUM(XAbstractItemView, ShouldEdit),
/** @brief 设置模型虚槽（对标 QAbstractItemView::setModel 虚函数，
 *         qabstractitemview.h:161；派生视图可重载以在换模型时复位
 *         自身状态——QTreeView::setModel 即清展开/隐藏索引）。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, SetModel),
/** @brief 光标导航虚槽（对标 QAbstractItemView::moveCursor 纯虚函数，
 *         qabstractitemview.h:251-252；基类缺省承载 QTableView 口径
 *         ——本基类是平面网格；XListView/XTreeView 按各自 Qt 语义
 *         覆写，B24 2026-11-20 开放。追加在尾部，既有槽位序不变）。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, MoveCursor),
/** @brief 重置虚槽（对标 QAbstractItemView::reset 虚函数，qabstractitemview.h:205）。
 *  @details **派生视图必须能覆写**：Qt 里 QTreeView::reset 清展开/隐藏/跨列三表
 *           （qtreeview.cpp:2194-2202）、QListView::reset 清 hiddenRows
 *           （qlistview.cpp:644-651）；基类只管当前索引/选择/根索引/编辑器。
 *           〔2026-11-21 开放〕此前 reset 是普通函数、不在虚表 ⇒ 派生视图无法
 *           清自己的状态表 ⇒ **模型 reset 后展开/行隐藏态全部残留**（矩阵 §2
 *           「虚函数面」把本条列为能力面缺口）。追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, Reset),
/** @brief 行尺寸提示虚槽（对标 QAbstractItemView::sizeHintForRow 虚函数，
 *         qabstractitemview.h:177；Qt 缺省取该行**委托 sizeHint 的最大高**，
 *         qabstractitemview.cpp:3177-3200）〔2026-11-21 开放〕。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, SizeHintForRow),
/** @brief 列尺寸提示虚槽（对标 QAbstractItemView::sizeHintForColumn 虚函数，
 *         qabstractitemview.h:178；qabstractitemview.cpp:3208-3231）
 *         〔2026-11-21 开放〕。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, SizeHintForColumn),
/** @brief 条目布局虚槽（对标 QAbstractItemView::doItemsLayout 虚函数，
 *         qabstractitemview.h:207；Qt 缺省 = 中断延迟布局 + updateGeometries
 *         + 视口全量 update，qabstractitemview.cpp:1258-1262）。
 *  @details 〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法按
 *           自身几何重排条目（Qt 里 QTableView::doItemsLayout 覆写里还要
 *           恢复表头 updatesEnabled，qtableview.cpp:1307-1313）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, DoItemsLayout),
/** @brief 键盘搜索虚槽（对标 QAbstractItemView::keyboardSearch 虚函数，
 *         qabstractitemview.h:170；Qt 缺省 = 累积前缀超时复位 + 前缀匹配
 *         当前项，qabstractitemview.cpp:3074+）。
 *  @details 〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法按
 *           自身条目文本口径改写搜索（Qt 里 QTreeView::keyboardSearch 覆写
 *           用树节点文本，qtreeview.cpp）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, KeyboardSearch),
/** @brief 滚动到条目虚槽（对标 QAbstractItemView::scrollTo 虚函数，
 *         qabstractitemview.h:173；Qt 为**纯虚**，各视图自定几何口径）。
 *  @details 〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法按
 *           自身几何决定滚动落点（Qt 里 QTableView::scrollTo/QListView::
 *           scrollTo 各按表头/行高算，qtableview.cpp/qlistview.cpp）。
 *           本库把 Qt 的 (index, hint) 拆成 scrollTo(row,col) 与
 *           scrollToHint(row,col,hint) 两个入口，**本槽对应前者**（缺省
 *           EnsureVisible 提示）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, ScrollTo),
/** @brief 设置根索引虚槽（对标 QAbstractItemView::setRootIndex 虚函数，
 *         qabstractitemview.h:206；Qt 缺省 = 校验模型归属 + 存根索引 +
 *         延迟布局 + updateGeometry，qabstractitemview.cpp:1163-1183）。
 *  @details 〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法在
 *           换根时做自己的复位（Qt 里 QTableView::setRootIndex 额外把根
 *           索引转发表头，qtableview.cpp:1292-1302）。
 *           〔2026-11-28 view-root〕基类缺省已按 Qt 语义**根真消费**：
 *           归属校验拒收 + 存根 + 根变化全量重绑定（布局/几何/滚动/
 *           当前索引收敛）；派生覆写见 XListView（列夹紧 + 隐藏行清）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, SetRootIndex),
/** @brief 设置选择模型虚槽（对标 QAbstractItemView::setSelectionModel
 *         虚函数，qabstractitemview.h:100；Qt 缺省 = 校验模型一致性 +
 *         迁移旧选择/旧当前索引 + 换连信号，qabstractitemview.cpp:790-828）。
 *  @details 〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法在
 *           换选择模型时做自己的收口（Qt 里 QTableView::setSelectionModel
 *           覆写额外同步表头选择模式，qtableview.h:34）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, SetSelectionModel),
/** @brief 选择命令虚槽（对标 QAbstractItemView::selectionCommand 虚函数，
 *         qabstractitemview.h:265；缺省实现按 selectionMode 分派，
 *         qabstractitemview.cpp:4140-4181）。
 *  @details 〔2026-11-24 M1 收口〕此前本类无该虚函数 ⇒ 派生视图无法定制
 *           选择命令（Qt 里它是 selectRow/selectColumn 与鼠标选择链的公共
 *           入口）。C 侧签名：`int (*)(const XAbstractItemView*, int row,
 *           int col)`，返回 `XItemSelectionModelSelectionFlag` 位掩码。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, SelectionCommand),
/** @brief 提交编辑器数据虚槽（对标 QAbstractItemView::commitData 公开槽，
 *         qabstractitemview.h:231；Qt 缺省实现 qabstractitemview.cpp:3031）。
 *  @details 〔2026-11-25 A1 提槽〕此前是普通函数、不在虚表 ⇒ 派生视图无法
 *           接管提交通路（Qt 里委托的 commitData 信号经**虚函数**分派到
 *           视图子类，QAbstractItemView 自身也把它登记为 public slot）。
 *           槽签名：`void (*)(XAbstractItemView*, XWidget* editor)`；
 *           缺省实现 = 原函数体（持久编辑器按归属格提交 / 瞬时会话幂等提交），
 *           公开入口 `XAbstractItemView_commitData` 保留原名、改为经本槽
 *           分派（未绑虚表时回落缺省实现）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, CommitData),
/** @brief 关闭编辑器虚槽（对标 QAbstractItemView::closeEditor 公开槽，
 *         qabstractitemview.h:230；Qt 缺省实现 qabstractitemview.cpp:2938）。
 *  @details 〔2026-11-25 A1 提槽〕此前是普通函数、不在虚表 ⇒ 派生视图无法
 *           接管编辑器关闭/EndEditHint 处理（Qt 里委托的 closeEditor 信号经
 *           **虚函数**分派，含 EditNextItem/EditPreviousItem 编辑链）。
 *           槽签名：`void (*)(XAbstractItemView*, XWidget* editor, int hint)`；
 *           hint 取 XItemDelegateEndEditHint。缺省实现 = 原函数体（提交/放弃
 *           两分支 + 持久编辑器不销毁 + Submit/RevertModelCache 模型通知）。
 *           公开入口 `XAbstractItemView_closeEditor` 保留原名、改为经本槽
 *           分派。追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, CloseEditor),
/** @brief 重摆编辑器几何虚槽（对标 QAbstractItemView::updateEditorGeometries
 *         protected 虚槽，qabstractitemview.h:224；Qt 缺省实现
 *         qabstractitemview.cpp:2828）。
 *  @details 〔2026-11-25 A1 提槽〕此前是普通函数、不在虚表 ⇒ 派生视图无法
 *           按自身几何重摆对话框/编辑器（Qt 里 QTableView/QTreeView 覆写它
 *           以适配表头/缩进）。槽签名：`void (*)(XAbstractItemView*)`；
 *           缺省实现 = 原函数体（逐格 visualRect：有效 ⇒ show + 委托
 *           updateEditorGeometry，无效 ⇒ hide）。
 *           公开入口 `XAbstractItemView_updateEditorGeometries` 保留原名、
 *           改为经本槽分派。追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, UpdateEditorGeometries),
#if XSTYLE_ON
/** @brief 条目选项初始化虚槽（对标 QAbstractItemView::initViewItemOption
 *         protected const 虚槽，qabstractitemview.h:272；Qt 缺省实现
 *         qabstractitemview.cpp:3901）。
 *  @details 〔2026-11-25 A1 提槽〕此前是普通函数（`_base` 后缀）、不在虚表
 *           ⇒ 派生视图无法改写委托绘制选项的来源（Qt 里 QTableView/QListView
 *           覆写它补自己的状态/对齐）。槽签名：
 *           `void (*)(const XAbstractItemView*, XStyleOptionViewItem*)`
 *           （与 Qt 的 const 成员函数同构）；缺省实现 = 原函数体。
 *           公开入口 `XAbstractItemView_initViewItemOption_base` 保留原名
 *           （2026-11-14 定案「虚函数入口只留 `_base`」）、改为经本槽分派。
 *           因实现体受 XSTYLE_ON 守卫，本槽同样随开关裁剪（与
 *           XWidget::InputMethodQuery 的条件槽先例同款）；
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, InitViewItemOption),
#endif /* XSTYLE_ON */
/** @brief 垂直滚动条值变化虚槽（对标 QAbstractItemView::
 *         verticalScrollbarValueChanged protected 虚槽，
 *         qabstractitemview.h:228；Qt 缺省实现 qabstractitemview.cpp:2890）。
 *  @details 〔2026-11-25 A1 提槽〕此前只有一个**文件内 static 信号槽**
 *           （`xaiv_vScrollValueChangedSlot`）、不在虚表 ⇒ 派生视图无法接管
 *           「滚到底取增量」与「滚动后重摆编辑器」的收口（Qt 里
 *           QTableView/QListView 都覆写它）。槽签名：
 *           `void (*)(XAbstractItemView*, int value)`（与 Qt 的 int 形参同构）；
 *           缺省实现 = 原 static 槽体（先 updateEditorGeometries，再判
 *           value==maximum 且 canFetchMore ⇒ fetchMore + 布局/几何重摆）。
 *           公开入口 `XAbstractItemView_verticalScrollbarValueChanged` 新增
 *           （原 static 槽无公开名），信号连接仍走 `xaiv_vScrollValueChangedSlot`
 *           解码载荷后转调本入口。追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, VerticalScrollbarValueChanged),
/** @brief 当前项变化虚槽（对标 QAbstractItemView::currentChanged protected
 *         虚槽，qabstractitemview.h:222；Qt 缺省实现 qabstractitemview.cpp:
 *         3808-3859）。
 *  @details 〔2026-11-25 B1① 提槽〕此前本类**连该槽都没有** ⇒ 派生视图
 *           无法感知当前项切换（Qt 里 QTableView::currentChanged 覆写做
 *           无障碍通知，qtableview.cpp:3578-3592；QListView 等亦覆写）。
 *           槽签名：`void (*)(XAbstractItemView*, int curRow, int curCol,
 *           int prevRow, int prevCol)`——Qt 的两个 QModelIndex 参数在本库
 *           以平面索引四 int 承载（(-1,-1) = 无效索引，与
 *           XItemSelectionModel_currentChanged 的四 int 载荷同构）。
 *           缺省实现 = Qt 3808 的可落点部分：上一格/当前格视口失效 +
 *           **上一格瞬时编辑器提交并按行是否变化选 SubmitModelCache/NoHint
 *           关闭**（qabstractitemview.cpp:3822-3828）。
 *           **接线（同值不调由信号语义保证）**：本槽由**选择模型的
 *           currentChanged 信号**驱动（Qt 在 setSelectionModel 里 connect，
 *           qabstractitemview.cpp:822-823；信号只在索引真的变化时发射）
 *           ⇒ setCurrentIndex / setCurrentIndex_2 真正换当前项时必然到达本槽，
 *           同值重设不发。追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, CurrentChanged),
/** @brief 选择变化虚槽（对标 QAbstractItemView::selectionChanged protected
 *         虚槽，qabstractitemview.h:221；Qt 缺省实现 qabstractitemview.cpp:
 *         3791-3800）。
 *  @details 〔2026-11-25 B1② 提槽〕此前本类**连该槽都没有** ⇒ 派生视图
 *           无法在选择集合变化时收口（Qt 里 QTableView/QListView/QTreeView
 *           都覆写它同步表头/条目态）。槽签名：
 *           `void (*)(XAbstractItemView*)`。
 *           **有界差异**：Qt 的形参是 (selected, deselected) 两个
 *           QItemSelection；本库选择模型的历史模型以**范围表**承载
 *           （XItemSelectionModel 的 m_ranges），其 selectionChanged 信号
 *           **无载荷**（XItemSelectionModel.h:519-521）⇒ 槽不带形参，
 *           派生实现需要区间时向选择模型查询。
 *           缺省实现 = Qt 3791-3800 的视口失效（Qt 用
 *           visualRegionForSelection 的并集，本库未实现该区域查询 ⇒
 *           退化为整视图 update：多失效不漏失效）。
 *           接线：选择模型 selectionChanged 信号（qabstractitemview.cpp:
 *           819-821 的 connect）。追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, SelectionChanged),
/** @brief 编辑器已析构虚槽（对标 QAbstractItemView::editorDestroyed
 *         protected 槽，qabstractitemview.h:232；Qt 缺省实现
 *         qabstractitemview.cpp:3054-3062）。
 *  @details 〔2026-11-25 B1③ 提槽〕此前本类**连该槽都没有** ⇒ 编辑器被
 *           外部（委托/宿主/deleteLater）析构后视图仍持悬空会话状态。
 *           槽签名：`void (*)(XAbstractItemView*, void* editor)`（Qt 的
 *           QObject* 以 void* 借用承载，**析构通知里不得解引用**）。
 *           缺省实现 = Qt 原文：瞬时会话命中 ⇒ 清会话（m_editor/坐标/提交位）；
 *           持久编辑器命中 ⇒ 摘除该格编辑器槽与打开标记 + 整视图失效。
 *           接线：编辑器 **destroyed 信号**（Qt 在创建编辑器时 connect，
 *           qabstractitemview.cpp:4488 / 4627；本库在 edit() 与
 *           openPersistentEditor() 的创建点用 Unique 连接接上）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, EditorDestroyed),
/** @brief 已开编辑器数据刷新虚槽（对标 QAbstractItemView::updateEditorData
 *         protected 虚槽，qabstractitemview.h:223；Qt 缺省实现
 *         qabstractitemview.cpp:2818-2822 → QAbstractItemViewPrivate::
 *         updateEditorData（:4502-4530）逐编辑器 setEditorData）。
 *  @details 〔2026-11-25 B2④ 提槽〕此前本类**连该槽都没有**，只有
 *           dataChanged 信号路径里的一段**区间**刷新代码 ⇒ 派生视图无法在
 *           「模型整体换值但没发 dataChanged」等场景主动刷新编辑器，也没有
 *           全量入口。槽签名：`void (*)(XAbstractItemView*)`（Qt 无参）。
 *           缺省实现 = 全量：瞬时编辑器（若在编辑）与全部持久编辑器逐个
 *           `setEditorData`（Qt private updateEditorData 的 indexEditorHash
 *           同时含两类）。
 *           **与 dataChanged 的分工照 Qt**：dataChanged 走**区间**刷新
 *           （Qt qabstractitemview.cpp:3429 调的是 private 区间版），
 *           不进本虚槽 ⇒ 派生覆写不会在每次 dataChanged 时被调到。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, UpdateEditorData),
/** @brief 几何重算虚槽（对标 QAbstractItemView::updateGeometries public slot/
 *         虚槽，qabstractitemview.h:225；Qt 缺省实现 qabstractitemview.cpp:
 *         2879-2884）。
 *  @details 〔2026-11-25 B2⑤ 提槽〕此前本库**没有该阶段**：基类
 *           doItemsLayout 缺省直接调 updateEditorGeometries，滚动范围/
 *           表头几何散在派生视图的 doItemsLayout/resizeEvent 里 ⇒ 派生视图
 *           无法覆写「几何重算」这一个收口点。槽签名：
 *           `void (*)(XAbstractItemView*)`（Qt 无参）。
 *           缺省实现 = Qt 可落点部分：`updateEditorGeometries()`；
 *           Qt 另两件（fetchMore 定时器、d->updateGeometry 的
 *           sizeAdjustPolicy 分支）本库无对应承载（无 delayed fetchMore
 *           定时器、无 sizeAdjustPolicy）⇒ 不落点。
 *           **调用链照 Qt**：基类 doItemsLayout 缺省 → 本槽 → 视口 update
 *           （Qt qabstractitemview.cpp:1258-1264）；派生视图（XTableView/
 *           XListView）把自身的滚动范围收口放进本槽覆写。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, UpdateGeometries),
/** @brief 垂直滚动条动作虚槽（对标 QAbstractItemView::
 *         verticalScrollbarAction protected 虚槽，qabstractitemview.h:226；
 *         Qt 缺省实现 qabstractitemview.cpp:2916-2919 =**空实现**
 *         （源码原文只有 `//do nothing`））。
 *  @details 〔2026-11-25 B3⑥ 提槽〕此前本类**既无该槽、也没接该信号** ⇒
 *           派生视图无法接管滚动条动作（Qt 里 QTableView::verticalScrollbarAction
 *           qtableview.cpp:3391-3394、QTreeView 同族都覆写它；Qt 把
 *           `QScrollBar::actionTriggered` 接到本槽，qabstractitemview.cpp:
 *           104-110）。
 *           槽签名：`void (*)(XAbstractItemView*, int action)`（与 Qt 的 int
 *           形参同构；action 取 XAbstractSliderSliderAction 枚举，数值同
 *           QAbstractSlider::SliderAction）。
 *           缺省 = 空实现（= Qt 原文）。接线：滚动区垂直滚动条的
 *           actionTriggered 信号（本类 init 里接，Unique）。
 *           **键盘 PageUp/PageDown 不接本槽**（已核实）：Qt 的翻页键走
 *           moveCursor(MovePageUp/MovePageDown) + scrollTo
 *           （qabstractitemview.cpp:2415-2437），滚动条动作只由滚动条自身
 *           的 actionTriggered 驱动；本库翻页键同样走行位移路径
 *           （keyPressEvent 的 XKey_PageUp/XKey_PageDown 分支按视口高/行高
 *           求 deltaRow），故不在此接，语义与 Qt 一致。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, VerticalScrollbarAction),
/** @brief 水平滚动条动作虚槽（对标 QAbstractItemView::
 *         horizontalScrollbarAction protected 虚槽，qabstractitemview.h:227；
 *         Qt 缺省实现 qabstractitemview.cpp:2924-2927 =**空实现**）。
 *  @details 〔2026-11-25 B3⑦ 提槽〕与垂直方向同批：此前无槽无接线。
 *           槽签名 `void (*)(XAbstractItemView*, int action)`；缺省空实现
 *           （Qt 原文 `//do nothing`）。接线：水平滚动条的 actionTriggered。
 *           **键盘 PageUp/PageDown 与本槽无关**（理由同垂直槽注记：Qt 侧
 *           翻页键走 moveCursor + scrollTo，不走滚动条动作）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, HorizontalScrollbarAction),
/** @brief 水平偏移虚槽（对标 QAbstractItemView::horizontalOffset
 *         protected **纯虚**，qabstractitemview.h:254；本库公开名
 *         `XTableView_horizontalOffset` 见 XTableView.h:525）。
 *  @details 〔2026-11-25 C1 提槽〕此前本类**无该虚函数**，只有具体类
 *           XTableView 的 `XTableView_horizontalOffset`（.c:2985，返回水平
 *           滚动条 value = 水平表头 offset，等价 Qt
 *           `d->horizontalHeader->offset()`，qtableview.cpp:1720-1724）
 *           ⇒ 基类编辑器/滚动的几何口径无法经多态取偏移（Qt 的
 *           scrollTo/updateEditorGeometries 族都读它）。
 *           槽签名：`int (*)(const XAbstractItemView*)`（Qt const 成员同构）。
 *           缺省返回 0（Qt 为纯虚、基类无实现；0 = 未滚动）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, HorizontalOffset),
/** @brief 垂直偏移虚槽（对标 QAbstractItemView::verticalOffset protected
 *         纯虚，qabstractitemview.h:255；本库公开名
 *         `XTableView_verticalOffset` 见 XTableView.h:533）。
 *  @details 〔2026-11-25 C1 提槽〕同水平方向：此前只有具体类实现
 *           （.c:2994，返回垂直滚动条 value = 垂直表头 offset，等价 Qt
 *           `d->verticalHeader->offset()`，qtableview.cpp:1734-1738）。
 *           槽签名 `int (*)(const XAbstractItemView*)`；缺省 0。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, VerticalOffset),
/** @brief 索引是否隐藏虚槽（对标 QAbstractItemView::isIndexHidden protected
 *         纯虚，qabstractitemview.h:257；QTableView 覆写 qtableview.h:139 /
 *         qtableview.cpp:3407-3419）。
 *  @details 〔2026-11-25 C2① 提槽〕此前本类**无该虚函数**、XTableView 也
 *           无对应实现 ⇒ 「该格在视图里是否不可见」没有统一判据
 *           （Qt 的 selectedIndexes/拖选/键盘导航都经它过隐藏位）。
 *           槽签名：`bool (*)(const XAbstractItemView*, int row, int col)`；
 *           缺省返回 false（= 基类无隐藏概念，安全值）。
 *           QTableView 覆写 = 行隐藏 ∨ 列隐藏 ∨（合并区间内且非原点）
 *           （qtableview.cpp:3410-3418）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, IsIndexHidden),
/** @brief 列举可见选中索引虚槽（对标 QAbstractItemView::selectedIndexes
 *         protected virtual，qabstractitemview.h:261 基类有缺省实现 /
 *         QTableView 覆写 qtableview.h:127 / qtableview.cpp:2226-2240）。
 *  @details 〔2026-11-25 C2② 提槽〕此前本类无该虚函数、XTableView 无实现。
 *           槽签名（C 侧输出数组承载 QModelIndexList）：
 *           `int (*)(const XAbstractItemView*, int* outRows, int* outCols,
 *           int maxCount)`——与 `XItemSelectionModel_selectedIndexes`
 *           同口径（out 可 NULL 只计数；maxCount<=0 只计数；返回总数可大于
 *           maxCount）。
 *           基类缺省照 Qt qabstractitemview.cpp:2727-2739：取选择模型
 *           选中集后**经 IsIndexHidden 虚槽过滤**；QTableView 覆写
 *           （qtableview.cpp:2226-2240）= 同一过滤（其 isIndexHidden 即
 *           行/列隐藏 + span 原点判定）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, SelectedIndexes),
/** @brief 按矩形施加选区虚槽（对标 QAbstractItemView::setSelection protected
 *         纯虚，qabstractitemview.h:259；QTableView 覆写 qtableview.h:125 /
 *         qtableview.cpp:2002-2115）。
 *  @details 〔2026-11-25 C2③ 提槽〕此前本类无该虚函数、XTableView 无实现
 *           ⇒ 橡皮筋/拖选没有「矩形→选区」的统一入口（Qt 由鼠标拖选链
 *           调用它）。
 *           槽签名（QRect 以四 int 承载，坐标 = 视图坐标）：
 *           `void (*)(XAbstractItemView*, int x, int y, int w, int h,
 *           int command)`；command 取 `XItemSelectionModelSelectionFlag`
 *           位组合（调用方按 selectionCommand 派生后传入，同 Qt）。
 *           缺省空实现（Qt 为纯虚、基类无实现）。
 *           QTableView 覆写 = indexAt(左上)/indexAt(右下) → 有效性 + 可用位
 *           门 → `selectionModel->select(矩形选区, command)`
 *           （qtableview.cpp:2004-2115）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, SetSelection),
/** @brief 选区可视区域虚槽（对标 QAbstractItemView::visualRegionForSelection
 *         protected 纯虚，qabstractitemview.h:260；QTableView 覆写
 *         qtableview.h:126 / qtableview.cpp:2132-2220）。
 *  @details 〔2026-11-25 C2④ 提槽〕此前本类无该虚函数、XTableView 无实现
 *           （上一批 selectionChanged 缺省因此只能整视图 update，见
 *           XAbstractItemView.h 的 selectionChanged 槽注）。
 *           槽签名（QRegion 以**可视包络矩形**出参承载）：
 *           `bool (*)(const XAbstractItemView*, XRect* out)`——入参不出
 *           QItemSelection（本库选择集合以范围表承载、由视图自身选择模型
 *           给出，见实现注），返回 false = 无可见区域（out 不写）。
 *           缺省返回 false（空区域）。
 *           QTableView 覆写 = 逐个选区范围取行/列视口几何并集 → 裁到视口
 *           （qtableview.cpp:2132-2220 的 "nothing moved" 分支的包络等价，
 *           跳过隐藏行/列；**有界差异**：Qt 返回矩形**列表**，本库只回
 *           包络矩形）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, VisualRegionForSelection),
/** @brief 条目委托解析虚槽（对标 QAbstractItemView::itemDelegateForIndex
 *         virtual const，qabstractitemview.h:198；Qt 缺省实现
 *         qabstractitemview.cpp:1034-1038，私有解析在
 *         qabstractitemview_p.h:437-449 = 行级 → 列级 → 视图默认委托）。
 *  @details 〔2026-11-25 G1a① 提槽〕此前 `XAbstractItemView_itemDelegateForIndex`
 *           是**普通函数**、不在虚表 ⇒ 派生视图无法按自身口径改写委托解析
 *           （Qt 里它是 virtual，QListView/QTreeView 的编辑器创建与绘制都经它）。
 *           槽签名（与 Qt 的 const 成员同构）：
 *           `void* (*)(const XAbstractItemView*, int row, int col)`；
 *           缺省实现 = 原函数体（行级 → 列级 → m_itemDelegate，逐条等价）。
 *           公开入口 `XAbstractItemView_itemDelegateForIndex` 保留原名、
 *           改为经本槽分派（未绑虚表时回落缺省）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, ItemDelegateForIndex),
/** @brief 全选虚槽（对标 QAbstractItemView::selectAll public slot virtual，
 *         qabstractitemview.h:208；Qt 缺省实现 qabstractitemview.cpp:
 *         1199-1217 按 selectionMode 分支）。
 *  @details 〔2026-11-25 G1a② 提槽〕此前 `XAbstractItemView_selectAll` 是
 *           **普通函数**、不在虚表 ⇒ 派生视图无法改写全选语义（Qt 里它是
 *           public slot + virtual，Ctrl+A 与 scrollToTop/Bottom 族同一路径）。
 *           槽签名：`void (*)(XAbstractItemView*)`；
 *           缺省实现 = 原函数体（No/Single 空操作；其余模式一次
 *           ClearAndSelect|behaviorFlags 全选，逐条等价）。
 *           公开入口 `XAbstractItemView_selectAll` 保留原名、改为经本槽分派。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, SelectAll),
/** @brief 水平滚动条值变化虚槽（对标 QAbstractItemView::
 *         horizontalScrollbarValueChanged protected 虚槽，
 *         qabstractitemview.h:229；Qt 缺省实现 qabstractitemview.cpp:2903-2910）。
 *  @details 〔2026-11-25 G1a③ 提槽〕此前本类**连实现与接线都没有**
 *           （只有垂直侧的前批槽）⇒ 水平滚动到底无法触发
 *           canFetchMore/fetchMore，派生视图也无覆写点（Qt 两侧对称，
 *           且 QTableView/QListView 都有覆写消费）。
 *           槽签名：`void (*)(XAbstractItemView*, int value)`（与 Qt 同构）；
 *           缺省实现 = Qt :2906-2907 的取数分支（value == 水平滚动条 maximum 且
 *           模型对根索引 canFetchMore ⇒ fetchMore 一次）+ 与垂直侧对称的
 *           持久编辑器几何重摆/布局重算（本库把 Qt 结构信号处理器里的
 *           updateEditorGeometries 并到滚动收口的同款适配，见 .c 注）。
 *           接线：水平滚动条 `valueChanged` 信号 → `xaiv_hScrollValueChangedSlot`
 *           解码 int 后转调公开入口 `XAbstractItemView_horizontalScrollbarValueChanged`。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, HorizontalScrollbarValueChanged),
/** @brief 编辑虚槽（对标 QAbstractItemView::edit protected 纯虚三参版，
 *         qabstractitemview.h:263：`virtual bool edit(const QModelIndex&,
 *         EditTrigger, QEvent*)`；Qt 缺省实现 qabstractitemview.cpp:
 *         2754-2811）。
 *  @details 〔2026-11-25 G1c 提槽〕此前本库只有**两参公开入口**
 *           `XAbstractItemView_edit(self,row,col)` + ShouldEdit 槽，三参
 *           虚函数在虚表里不存在 ⇒ 派生视图无法按 trigger/event 定制编辑
 *           决策（Qt 的交互路径把真实 trigger 与 QEvent* 传进三参版，
 *           派生覆写据此区分双击/按键/单击选中）。
 *           槽签名（C 侧 QModelIndex 以 row/col 平面承载、事件借用）：
 *           `bool (*)(XAbstractItemView*, int row, int col, int trigger,
 *           XEvent* event)`；trigger 取 XAbstractItemViewEditTrigger 位值
 *           （交互点传真实位，公开两参入口传 AllEditTriggers——同 Qt
 *           `edit(index)` 公共槽的 `edit(index, AllEditTriggers, nullptr)`，
 *           qabstractitemview.cpp:1231-1238，委托调用在 :1236）。
 *           缺省实现 = 原两参函数体（逐条等价；触发位门在交互点先行，
 *           见 .c 注「有界差异」）。
 *           公开入口 `XAbstractItemView_edit` 保留两参签名、改为经本槽分派。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, Edit),
#if XWINDOWEVENT_ON
/** @brief 起始拖出虚槽（对标 QAbstractItemView::startDrag protected 纯虚，
 *         qabstractitemview.h:269；Qt 缺省实现 qabstractitemview.cpp:
 *         3856-3888）。
 *  @details 〔2026-11-25 G1b 提槽〕此前拖出逻辑内联在 mouseMoveEvent 里
 *           经文件内 static `xaiv_startDrag` 执行 ⇒ 派生视图无法定制拖取
 *           数据/动作（Qt 里 QListWidget/QTableWidget/QTreeWidget 都覆写
 *           本函数以按自身条目产生 QMimeData）。
 *           槽签名：`void (*)(XAbstractItemView*, int supportedActions)`
 *           （与 Qt 的 Qt::DropActions 位掩码同构，取 XDropAction 值）。
 *           缺省实现 = 原 static 函数体（selectedDraggableIndexes →
 *           model mimeData → XPlatformDrag_exec → clearOrRemove → 指示线
 *           复位，逐条等价）。mouseMoveEvent 的拖出分支改为经公开入口
 *           `XAbstractItemView_startDrag` 分派。
 *           因实现只随 XWINDOWEVENT_ON 存在，本槽同该开关裁剪（与
 *           InitViewItemOption 随 XSTYLE_ON 裁剪同款先例）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, StartDrag),
#endif /* XWINDOWEVENT_ON */
/** @brief 数据变更虚槽（对标 QAbstractItemView::dataChanged public slot/
 *         virtual，qabstractitemview.h:217：`void dataChanged(topLeft,
 *         bottomRight, roles)`；Qt 缺省实现 qabstractitemview.cpp:
 *         3409-3456）。
 *  @details 〔2026-12-08 B8② 提槽（台账 §六「仍缺视图 3 条」收口之一）〕
 *           此前 dataChanged 只有文件内 static 信号槽
 *           `xaiv_dataChangedSlot` 直连模型、**roles 载荷被显式丢弃**
 *           （(void)roles）⇒ 派生视图/表头宿主无法按角色分发（Qt 侧
 *           QHeaderView::dataChanged 的段尺寸闸 qheaderview.cpp:3089-3119
 *           正是 roles 的真实消费方）。
 *           槽签名（QModelIndex 以 (row,col) 平面承载、roles 为角色位
 *           掩码——bit i = XItemDataRole i，与 Qt::ItemDataRole 同值；
 *           0 = 未指明 = 全部角色，同模型信号发射侧口径
 *           XQt68_API对齐矩阵 signal dataChanged 行）：
 *           `void (*)(XAbstractItemView*, int topRow, int topCol,
 *           int bottomRow, int bottomCol, int roles)`。
 *           缺省实现 = 原 static 槽体（窄化失效 + 区间编辑器刷新）外加
 *           roles 差异化闸（见 VXAbstractItemView_dataChanged 注）。
 *           模型 dataChanged 信号连接保留 static 解码薄壳，解码后经
 *           `XAbstractItemView_dataChanged_base` 按虚槽分派（A1 提槽
 *           同款：薄壳只解 XVarList 载荷）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, DataChanged),
/** @brief 行删除前置虚槽（对标 QAbstractItemView::rowsAboutToBeRemoved
 *         public slot/virtual，qabstractitemview.h:220；Qt 缺省实现
 *         qabstractitemview.cpp:3480-3565，信号直连本虚槽
 *         qabstractitemview.cpp:738-739）。
 *  @details 〔2026-12-08 B8③ 提槽（台账 §六「仍缺视图 3 条」收口之一）〕
 *           此前本库**未连接** rowsAboutToBeRemoved 信号：行删除期间
 *           当前项不迁移，删后越界只能靠 xaiv_modelRefreshSlot（rowsRemoved
 *           连接）夹到最后一行——多选模式下与 Qt 的「持久索引随删失效」
 *           口径一致，但单选模式下 Qt 会在删前把当前项迁到合法行
 *           （:3488-3537），本库缺失。
 *           槽签名（闭区间 first..last，与模型信号载荷同形）：
 *           `void (*)(XAbstractItemView*, int first, int last)`。
 *           缺省实现 = Qt 语义的单选迁移 + 删除块上的会话编辑器收回
 *           （:3540-3564 对位）。模型信号连接新增 static 解码薄壳
 *           `xaiv_rowsAboutToBeRemovedSlot`（解码后经
 *           `XAbstractItemView_rowsAboutToBeRemoved_base` 分派）。
 *           追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemView, RowsAboutToBeRemoved),
XCLASS_DEFINE_END(XAbstractItemView)

/**
 * @brief 抽象条目视图基类（对标 Qt 6.8 QAbstractItemView）。
 *
 *        承载当前索引、选择模式/行为、编辑触发等通用视图属性；
 *        具体视图（表格/列表/树）由派生类实现数据呈现。
 */
typedef struct XAbstractItemView
{
    XAbstractScrollArea m_base;      /**< 基类成员；必须是第一个。 */
    XAbstractItemModel* m_model;     /**< 数据模型（借用；可为 NULL）。 */
    XItemSelectionModel* m_selectionModel; /**< 选择模型（借用/自建两态，见
                                          m_selModelOwned：自建缺省模型是视图的
                                          QObject 子对象，随视图析构回收；
                                          `setSelectionModel` 传入的外部模型只借用、
                                          视图不释放、换挂时也不删旧模型——对标 Qt 6.8
                                          qabstractitemview.cpp:759-762/790-828）。 */
    void* m_itemDelegate;            /**< 条目委托不透明指针（借用；默认 NULL=
                                          回落内建默认委托）。本类（基类）只在
                                          **编辑路径**解析委托：itemDelegateForIndex
                                          → xaiv_resolveDelegate → createEditor/
                                          setEditorData/setModelData。绘制面不在
                                          本类实现（本类无 paintEvent）——各派生
                                          视图在自己的 paintEvent 里决定是否经
                                          XAbstractItemView_resolveDelegate 取委托，
                                          那是派生视图的既有接线，非本基类契约。 */
    XItemDelegate* m_defaultDelegate; /**< 默认条目委托（对标 Qt 视图缺省 QStyledItemDelegate；对象拥有；懒创建）。 */
    XWidget* m_editor;               /**< 当前打开的临时编辑器（委托 createEditor 产物；对象拥有；NULL=未在编辑）。 */
    XVector m_persistentFlags;       /**< 编辑器打开标记平行表（行主序
                                          m_persistentRows*m_persistentCols；元素 bool；
                                          **只**标记 openPersistentEditor 打开的真编辑器，
                                          setIndexWidget 的条目控件不置位）。 */
    XVector m_columnDelegates;       /**< 列级委托不透明指针表（元素 void*，
                                          按列号索引；借用承载）。 */
    XVector m_rowDelegates;          /**< 行级委托不透明指针表（元素 void*，
                                          按行号索引；借用承载）。 */
    XVector m_roleTable;             /**< role 叠加存储平行表（XItemDataRole
                                          非 text 维度；行主序
                                          m_roleRows*m_roleCols）。 */
    /* 行/列索引保持 int：模型维度沿用库内 int 索引风格（见
     * XAbstractItemModel.h 文件头），-1 哨兵，不作 16 位收窄。 */
    int m_currentRow;                /**< 当前行；-1=无。 */
    int m_currentColumn;             /**< 当前列；-1=无。 */
    int m_selectionAnchorRow;        /**< Shift 扩选锚点行（-1 未设置）。 */
    int m_selectionAnchorCol;        /**< Shift 扩选锚点列。 */
    /* [自动滚动 2026-11-03] 拖选/拖放边缘自动滚动状态（对齐 Qt
     * QAbstractItemViewPrivate::draggedPosition + autoScrollTimer/Count）。 */
    int m_dragPosX;                  /**< 本次拖选/拖放的当前指针位置 X（控件本地像素）。 */
    int m_dragPosY;                  /**< 本次拖选/拖放的当前指针位置 Y（控件本地像素）。 */
    XTimerId m_autoScrollTimerId;    /**< 边缘自动滚动定时器 id（XTIMER_INVALID_ID=未布防）。 */
    uint8_t m_dragSelecting : 1;     /**< 左键按住拖选中（对齐 DragSelectingState）。 */
    uint8_t m_autoScrollCount : 7;   /**< 自动滚动累计拍数（对齐 autoScrollCount，<pageStep 递增）。 */
    int m_rootRow;                   /**< 根索引行（预留树；默认 -1=根）。 */
    int m_rootCol;                   /**< 根索引列（预留树；默认 -1=根）。 */
    int m_persistentRows;            /**< 编辑器表逻辑行数（持久编辑器与条目控件**同表**；0=未使用）。 */
    int m_persistentCols;            /**< 编辑器表逻辑列数（同上；0=未使用）。 */
    int m_roleRows;                  /**< role 表逻辑行数（0=未使用）。 */
    int m_roleCols;                  /**< role 表逻辑列数（0=未使用）。 */
    int m_editRow;                   /**< 编辑中行；-1=无。 */
    int m_editCol;                   /**< 编辑中列；-1=无。 */
    uint16_t m_defaultDropAction;    /**< 默认拖放动作（数值对齐 Qt::DropAction，
                                          含 TargetMoveAction=0x8002；默认 0=IgnoreAction）。 */
    int16_t m_iconW;                 /**< 图标尺寸宽（小像素值；默认 16）。 */
    int16_t m_iconH;                 /**< 图标尺寸高（小像素值；默认 16）。 */
    int16_t m_autoScrollMargin;      /**< 自动滚动判定边距（小像素值；默认 16）。 */
    uint8_t m_selectionMode;         /**< XAbstractItemViewSelectionMode（0..4）。 */
    uint8_t m_selectionBehavior;     /**< XAbstractItemViewSelectionBehavior（0..2）。 */
    uint8_t m_editTriggers;          /**< XAbstractItemViewEditTrigger 位组合（≤0x1f）。 */
    uint8_t m_dragDropMode;          /**< XAbstractItemViewDragDropMode（0..4；默认 NoDragDrop）。 */
    uint8_t m_textElideMode;         /**< XAbstractItemViewTextElideMode（0..3；默认 ElideRight）。 */
    uint8_t m_verticalScrollMode;    /**< XAbstractItemViewScrollMode（0..1；默认 ScrollPerItem）。 */
    uint8_t m_horizontalScrollMode;  /**< XAbstractItemViewScrollMode（0..1；默认 ScrollPerItem）。 */
    uint8_t m_searchPrefixLen;       /**< 前缀长度（不含 NUL；0=无前缀；容量 64，实际 ≤63）。 */
    uint8_t m_alternatingRowColors : 1; /**< 交替行色（默认 false）。 */
    uint8_t m_autoScroll : 1;        /**< 自动滚动（默认 true）。 */
    uint8_t m_tabKeyNavigation : 1;  /**< Tab 键焦点导航（默认 false）。 */
    uint8_t m_showDropIndicator : 1; /**< 是否显示拖放指示器（默认 true）。 */
    uint8_t m_dragEnabled : 1;       /**< 允许拖出条目（默认 false）。 */
    uint8_t m_dragDropOverwriteMode : 1; /**< 拖放覆盖模式（基类默认 false，见 Qt 文档）。 */
    uint8_t m_editCommitted : 1;     /**< 本次编辑会话已提交（commitData 幂等门禁；对标 Qt 提交/回退分支判定）。 */
    uint8_t m_editClosing : 1;       /**< 编辑器关闭流程进行中（抑制编辑器失焦回调重入）。 */
    uint8_t m_itemsEditable : 1;     /**< 条目可编辑总闸（视图侧；缺省 false。细化判定经 ShouldEdit 虚槽——表格派生叠加 per-item ItemIsEditable flags，对标 Qt model flags&view editTriggers 的合取；**总闸不越过「条目可用」——模型 flags 缺 ItemIsEnabled ⇒ 一律不可编辑**，Qt qabstractitemview.cpp:4381-4387）。 */
    /* 键盘搜索累积状态（每视图实例承载；对标 Qt keyboardSearch 的
     * 视图私有 m_keyboardSearchPrefix/时间戳——此前为全库共享静态缓冲，
     * 多视图交替键入时互相污染前缀）。 */
    char m_searchPrefix[XABSTRACTITEMVIEW_SEARCH_CAPACITY]; /**< 累积前缀（含结尾 NUL；init 零值=空）。 */
    int64_t m_searchLastMs;          /**< 上次键入时刻（epoch 毫秒；超 XAIV 间隔重置前缀）。 */
    /* ---- §B6 拖放状态机（2026-11-15 追加）----
     * **新增字段一律追加在结构体末尾**（铁律：位置初始化器与字段顺序硬绑定，
     * 中段插字段会让后续初值整体串位，AGENTS.md 2026-11-11 的 XPainterState
     * 段错误即同族事故）。本类目前无位置初始化器且 init 首行 XMemset 全清，
     * 但字段位置仍按铁律放末尾——不要把它们挪回 m_itemsEditable 之后。
     * 位域收敛为"视图自身可独立推断"的位：Dragging/DragSelecting 由 m_state
     * 归一、指示线位置由 m_dropIndicatorPosition 归一、指示线矩形由
     * m_hasDropRect 守护（避免用空矩形歧义表示"无指示线"）。其余跨域状态
     * （rootIndex、dropOn 的 (row,col,parent)）在事件处理栈内局部承载。 */
    uint8_t m_state : 2;               /**< 视图状态机（XAbstractItemViewDragState，0=NoState）。 */
    uint8_t m_dropIndicatorPosition : 2; /**< 拖放指示线位置（XAbstractItemViewDropIndicatorPosition，缺省 OnItem）。 */
    uint8_t m_hasDropRect : 1;         /**< 当前是否持有有效拖放指示线矩形（守护 m_dropRect，避免空矩形歧义）。 */
    int      m_dropRectX;              /**< 拖放指示线矩形 X（坐标与 visualRect 同域）。 */
    int      m_dropRectY;              /**< 拖放指示线矩形 Y。 */
    int      m_dropRectW;              /**< 拖放指示线矩形宽（Above/Below 时为 0，仅画横线占位）。 */
    int      m_dropRectH;              /**< 拖放指示线矩形高（Above/Below 时为 0）。 */
    int      m_dragPressX;             /**< 拖出起点 X（控件局部像素；mousePress 播种、mouseMove 比对 startDragDistance）。 */
    int      m_dragPressY;             /**< 拖出起点 Y。 */
    /* ---- [2026-11-24 V2/V5 追加] ----
     * 同上铁律：**新增字段一律追加在结构体末尾**（中段插字段会让后续
     * 初值整体串位；见上方 §B6 段注）。两者都由 init 显式初始化。 */
    uint8_t  m_fetchingMore : 1;       /**< canFetchMore→fetchMore 触发中（滚动到底重入门；
                                            **禁止**递归再取，对标 Qt 单次 fetch 语义）。 */
    XVector  m_persistentEditors;      /**< 编辑器控件平行表（行主序，与
                                            m_persistentFlags 同维度；元素 XWidget*
                                            **对象拥有**——关闭/换模型/析构时收回；
                                            NULL=该格无编辑器）。**持久编辑器与
                                            setIndexWidget 的条目控件同表承载**
                                            （对标 Qt 6.8 editorIndexHash 一表装
                                            两种 widget，QEditorInfo::isStatic 区分）。 */
    XVector  m_persistentStatics;      /**< 静态条目控件标记平行表（行主序，与
                                            m_persistentEditors 同维度；元素 bool，
                                            true=该格的控件来自 setIndexWidget
                                            （对标 Qt QEditorInfo::isStatic=true））。
                                            几何重摆/收回与持久编辑器同表同循环处理。 */
    /* ---- [2026-11-27 view-base：setSelectionModel 权属；2026-12-03 对齐
     * Qt 6.8] ---- 同上铁律：**新增字段一律追加在结构体末尾**（中段插字段
     * 会让后续初值整体串位）。由 init 与内部懒创建点显式初始化。 */
    uint8_t  m_selModelOwned : 1;      /**< 当前 m_selectionModel 的**来源**
                                            标注（不驱动释放）：
                                            true=视图自建（init 缺省模型 /
                                            xtw_selModel 兜底懒创建）——缺省模型
                                            以视图为 QObject 父（init setParent，
                                            对齐 qabstractitemview.cpp:759-762），
                                            随视图析构由子对象表回收；
                                            false=外部借用（setSelectionModel
                                            传入）⇒ 视图只换指针，绝不释放；
                                            换挂时旧模型一律不删（Qt
                                            qabstractitemview.cpp:806-812）。 */
    /* ---- [2026-12-11 VIEW 对齐] 信号判据 / 输入法 / 视口待发位 ----
     * 铁律：新增字段一律追加在结构体末尾；本类 init 首行 XMemset 全清，
     * 仍逐项显式点名初始化（规避位置初始化器串位）。 */
    int      m_pressedRow;             /**< 最近一次 mousePress 命中行（对标 Qt d->pressedIndex 的行；无效 -1）。 */
    int      m_pressedCol;             /**< 同上列。 */
    uint8_t  m_releaseFromDoubleClick : 1; /**< 双击已置位 ⇒ 其尾随 release 不发 clicked（Qt d->releaseFromDoubleClick，qabstractitemview.cpp:2003-2004）。 */
    uint8_t  m_viewportEnteredNeeded : 1;  /**< Enter 视口置位 ⇒ 首次 move 发 viewportEntered（Qt d->viewportEnteredNeeded，qabstractitemview.cpp:1747）。 */
    uint8_t  m_waitForIMCommit : 1;        /**< 输入法预编辑等待提交（Qt d->waitForIMCommit，qabstractitemview.cpp:897）；X 无 IM preedit 通道 ⇒ 运行期恒 false，等价注入口见 XAbstractItemView_setWaitForIMCommit。 */
} XAbstractItemView;

/**
 * @brief 初始化抽象条目视图类虚函数表并返回共享表指针。
 * @return 类共享虚函数表指针（进程期常驻，借用；调用方不得释放或修改）。
 */
XVtable* XAbstractItemView_class_init(void);

/**
 * @brief 初始化嵌入式抽象条目视图。
 *
 * @param self 目标视图指针，不能为空。
 * @param parent 父控件（可空）。
 * @param flags 控件标志位。
 * @return 无返回值。
 */
void XAbstractItemView_init(XAbstractItemView* self, XWidget* parent,
                            XWidgetFlags flags);

/**
 * @brief 堆上创建抽象条目视图。
 *
 * @param memory 内存类型。
 * @param parent 父控件（可空）。
 * @param flags 控件标志位。
 * @return 视图指针；分配失败返回 NULL。
 */
XAbstractItemView* XAbstractItemView_create_ex(XMemoryType memory,
                                               XWidget* parent,
                                               XWidgetFlags flags);
#define XAbstractItemView_create(parent, flags) \
    XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))

/** @brief 析构入口（查表分派父类析构）。 */

/** @brief 删除堆上视图（查表分派析构并释放内存）。 */

/* ==================== 当前索引（对标 QAbstractItemView） ==================== */

/**
 * @brief 设置当前单元格（对标 setCurrentIndex；SelectCurrent 语义）。
 *
 *        选区联动：选择模型已挂接时同步其当前索引；选择模式非 NoSelection
 *        且 (row,column) 有效时按模式分派选择命令（同 Qt 的
 *        setCurrentIndex(index) → selectionCommand(index, nullptr)）：
 *        MultiSelection 走 Toggle 语义（已选中则取消、未选中则追加，
 *        不清空既有选择）；其余模式走 ClearAndSelect（先清空旧选区再
 *        选中当前项）。无选择模型（未懒创建/被外部置空）时仅更新视图
 *        自身当前索引。
 *
 * @param self 目标视图指针。
 * @param row 行号（-1=无当前项，仅同步清除选择模型当前索引）。
 * @param column 列号。
 * @return 无返回值。
 */
void XAbstractItemView_setCurrentIndex(XAbstractItemView* self, int row,
                                       int column);
/**
 * @brief 按给定选择命令移动当前索引（对标 QAbstractItemViewPrivate::
 *        setCurrentIndex(index, command) 的公开承载）。
 *
 *        与 XAbstractItemView_setCurrentIndex 的差别：后者按选择模式
 *        **自行推导**选择命令（单/扩展/连续选择走 ClearAndSelect，
 *        会清空既有选区）；本入口由调用方给命令，`NoUpdate` 即
 *        **只改当前行、不动选区**（与 XTreeWidget_setCurrentItem_2 的
 *        NoUpdate 口径一致）。
 *
 *        用途：视图切换/选择集合程序化重建后，把**视图级当前行**
 *        （m_currentRow，键盘 Return 的激活行与方向键起点都取自它，
 *        XAbstractItemView.c 键盘槽）与已重建的选区对齐；只调选择模型的
 *        setCurrentIndex 不会更新视图级 m_currentRow。
 *
 * @param self 目标视图指针（NULL 忽略）。
 * @param row 行号；负值按「清除当前项」处理（row=-1、column=-1）。
 * @param column 列号；row 有效而 column<0 时取 0。
 * @param command XItemSelectionModelSelectionFlag 位组合
 *        （NoUpdate=不改选区；ClearAndSelect/Select 等按选择模型语义）。
 * @return 无返回值。
 */
void XAbstractItemView_setCurrentIndex_2(XAbstractItemView* self, int row,
                                         int column, int command);
/** @brief 查询当前行。 @param self 目标视图指针。 @return 行号；无当前项返回 -1。 */
int XAbstractItemView_currentRow(const XAbstractItemView* self);
/** @brief 查询当前列。 @param self 目标视图指针。 @return 列号；无当前项返回 -1。 */
int XAbstractItemView_currentColumn(const XAbstractItemView* self);
/**
 * @brief 查询当前索引（对标 currentIndex()；本库以 (row,column) 平面承载）。
 * @param self 目标视图指针。
 * @param outRow 输出行号（可空；无当前项或 self 为空置 -1）。
 * @param outCol 输出列号（可空；无当前项或 self 为空置 -1）。
 * @return 当前索引有效（行、列均 >=0）返回 true。
 */
bool XAbstractItemView_currentIndex(const XAbstractItemView* self,
                                    int* outRow, int* outCol);

/* ==================== 重置与布局（对标 QAbstractItemView） ==================== */

/**
 * @brief 重置视图内部状态（对标 `virtual void reset()`，qabstractitemview.h:205）。
 *
 *        **本入口按虚表槽 `EXAbstractItemView_Reset` 分派**（〔2026-11-21 开放〕
 *        此前 reset 是普通函数、不在虚表 ⇒ 派生视图无法清自己的状态表 ⇒
 *        模型 reset 后展开/行隐藏态全部残留）。缺省槽实现 `VXAbstractItemView_reset`
 *        只做基类部分：清当前索引（-1）、清选择模型当前索引与全部选中、根索引
 *        复位为无效、关闭活动编辑器、清持久编辑器标记与条目控件承载（容量保留），
 *        最后全量重绘。
 *
 *        派生视图覆写时应先 `XClass_Parent(XAbstractItemView,
 *        EXAbstractItemView_Reset, void(*)(XAbstractItemView*))(self);` 调基类，
 *        再清自己的状态表（对标 Qt：QTreeView::reset 清展开/隐藏/跨列三表，
 *        qtreeview.cpp:2194-2202；QListView::reset 清 hiddenRows，
 *        qlistview.cpp:644-651）。
 *
 * @param self 目标视图指针。
 * @return 无返回值。
 */
void XAbstractItemView_reset(XAbstractItemView* self);
/**
 * @brief 触发一次条目全量布局与重绘（对标 `virtual void doItemsLayout()`，
 *        qabstractitemview.h:207）。
 *
 *        **本入口按虚表槽 `EXAbstractItemView_DoItemsLayout` 分派**
 *        （〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法按
 *        自身几何重排条目）。缺省槽实现 `VXAbstractItemView_doItemsLayout`
 *        = 基类口径：请求一次视图全量 update。
 *
 * @param self 目标视图指针。
 * @return 无返回值。
 *
 * @note 平铺模型简化：条目几何由固定网格（visualRect 行高 24/列宽 80）
 *       推导，无独立布局阶段；本实现仅对齐 Qt 的全量重绘效果请求一次
 *       update，滚动条范围仍由派生视图维护。
 *
 *       派生视图覆写时应先 `XClass_Parent(XAbstractItemView,
 *       EXAbstractItemView_DoItemsLayout, void(*)(XAbstractItemView*))(self);`
 *       调基类，再补自己的几何重排（对标 Qt：QTableView::doItemsLayout
 *       覆写里还要恢复表头 updatesEnabled，qtableview.cpp:1307-1313）。
 */
void XAbstractItemView_doItemsLayout(XAbstractItemView* self);
/**
 * @brief 按索引局部刷新（对标 QAbstractItemView::update(const
 *        QModelIndex&)，qabstractitemview.h:214）。
 *
 *        语义（对齐 Qt 6.8）：取条目可视矩形（虚分派 visualRect），与
 *        视口相交才请求一次局部重绘（Qt 同款相交门禁，避免不可见条目
 *        的无效脏区）；视口未懒建时退化为整控件重绘请求（本库收敛）。
 *
 * @param self 目标视图指针。
 * @param row 行号（<0 忽略）。
 * @param col 列号（<0 忽略）。
 * @return 无返回值。
 */
void XAbstractItemView_update(XAbstractItemView* self, int row, int col);

/* ==================== 选择属性 ==================== */

/** @brief 设置选择模式。 @param self 目标视图指针。 @param mode 选择模式枚举。 @return 无返回值。 */
void XAbstractItemView_setSelectionMode(XAbstractItemView* self, int mode);
/** @brief 查询选择模式。 @param self 目标视图指针。 @return 选择模式枚举。 */
int XAbstractItemView_selectionMode(const XAbstractItemView* self);
/** @brief 设置选择行为。 @param self 目标视图指针。 @param behavior 选择行为枚举。 @return 无返回值。 */
void XAbstractItemView_setSelectionBehavior(XAbstractItemView* self,
                                            int behavior);
/** @brief 查询选择行为。 @param self 目标视图指针。 @return 选择行为枚举。 */
int XAbstractItemView_selectionBehavior(const XAbstractItemView* self);

/* ==================== 编辑属性 ==================== */

/** @brief 设置编辑触发。 @param self 目标视图指针。 @param triggers 位组合。 @return 无返回值。 */
void XAbstractItemView_setEditTriggers(XAbstractItemView* self, int triggers);
/** @brief 查询编辑触发。 @param self 目标视图指针。 @return 位组合。 */
int XAbstractItemView_editTriggers(const XAbstractItemView* self);
/**
 * @brief 编辑触发句柄（对标 edit(const QModelIndex&)；缺省以
 *        AllEditTriggers 进入编辑判定）。
 *
 *        语义（K-51 定案，对齐 Qt 6.8.0 实测）：self 为空或 (row,column)
 *        无效时返回 false；**editTriggers 不拦截程序化 edit**——Qt 的
 *        edit(index) 公共槽显式以 AllEditTriggers 调三参版
 *        （qabstractitemview.cpp:1231-1238），shouldEdit 对
 *        AllEditTriggers 直接放行（:4390-4391 "force editing"），
 *        setEditTriggers(NoEditTriggers) 只关**交互触发**（双击/单击/
 *        按键路径按位与过滤），程序化调用仍真开编辑器。是否开成由
 *        itemsEditable 总闸 ∪ 模型 flags ItemIsEditable 决定，**且模型
 *        flags 必须含 ItemIsEnabled**（Qt 6.8.3
 *        `QAbstractItemViewPrivate::shouldEdit`，
 *        qabstractitemview.cpp:4381-4387：ItemIsEditable 与
 *        ItemIsEnabled 缺一不可；该判定在 AllEditTriggers 的「force
 *        editing」分支**之前** ⇒ **不可用条目连程序化 edit 也不开
 *        编辑器**，视图级总闸不能覆盖它）；门禁通过
 *        后进入委托编辑闭环：解析委托（行级→列级→默认）→ createEditor →
 *        setEditorData → updateEditorGeometry（按 visualRect 摆放并
 *        scrollTo 保证可见）→ 显示编辑器并授焦点。同格已在编辑返回 true
 *        （同 Qt）；他格在编辑时先按提交分支关闭旧编辑器（同 Qt 的单
 *        编辑器收敛）。
 *
 * @param self 目标视图指针。
 * @param row 行号（<0 视为无效索引）。
 * @param column 列号（<0 视为无效索引）。
 * @return 编辑会话成功开启返回 true；未开启返回 false。
 *
 * @note 〔2026-11-25 G1c 提槽〕本入口**按虚槽 `EXAbstractItemView_Edit`
 *       分派**（对标 Qt 的 `virtual bool edit(const QModelIndex&,
 *       EditTrigger, QEvent*)`，qabstractitemview.h:263）。两参签名保持
 *       Qt 公共槽 `edit(index)` 的语义：以
 *       `(AllEditTriggers, NULL)` 转调三参虚槽
 *       （qabstractitemview.cpp:1231-1238 原文同款）。交互路径
 *       （mousePress CurrentChanged / mouseRelease SelectedClicked /
 *       mouseDoubleClick DoubleClicked / F2 EditKeyPressed / 可打印键
 *       AnyKeyPressed）把**真实 trigger 与事件**传进同一虚槽，派生覆写
 *       据此区分触发来源。回落用 `XClass_Parent(XAbstractItemView,
 *       EXAbstractItemView_Edit, bool (*)(XAbstractItemView*, int, int,
 *       int, XEvent*))`。
 */
bool XAbstractItemView_edit(XAbstractItemView* self, int row, int column);
/**
 * @brief 三参编辑虚槽的公开分派入口（对标 QAbstractItemView::edit 的
 *        protected 三参虚函数，qabstractitemview.h:263；Qt 缺省
 *        qabstractitemview.cpp:2754-2811）。
 *
 *        按虚槽 `EXAbstractItemView_Edit` 分派；缺省实现 = 原两参函数体。
 *        本入口是**交互点/派生视图**传真实 trigger 与事件的通道：
 *        两参公开槽 `XAbstractItemView_edit(self,row,col)` =
 *        本入口 + `(AllEditTriggers, NULL)`（同 Qt
 *        qabstractitemview.cpp:1231-1238 的公共槽实现）。
 *
 * @param self 目标视图指针。
 * @param row 行号（<0 视为无效索引）。
 * @param column 列号（<0 视为无效索引）。
 * @param trigger XAbstractItemViewEditTrigger 位值（交互点传真实触发位；
 *        程序化路径传 AllEditTriggers）。
 * @param event 触发编辑的事件（借用；程序化路径传 NULL；派生覆写不得存留）。
 * @return 编辑会话成功开启返回 true；未开启返回 false。
 *
 * @note 〔2026-11-25 G1c 提槽〕命名照本库「虚函数入口只留 `_base`」定案
 *       （2026-11-14）：派生视图/交互点在调用前先按 m_editTriggers 位门
 *       过滤（本库既有交互口径，Qt 把该门放在 shouldEdit 内的落点差异见
 *       .c 缺省函数头注），再过本入口把真实 trigger/event 送进虚槽。
 *       回落用 `XClass_Parent(XAbstractItemView, EXAbstractItemView_Edit,
 *       bool (*)(XAbstractItemView*, int, int, int, XEvent*))`。
 */
bool XAbstractItemView_edit_base(XAbstractItemView* self, int row,
                                 int column, int trigger, XEvent* event);
/**
 * @brief 条目可编辑门禁（对标 model flags ItemIsEditable 的视图侧承载）。
 *
 *        默认 false。判定为**并集**：该开关开启 **或** 模型
 *        XAbstractItemModel_flags_base(row,col) 含 ItemIsEditable，二者其一
 *        即允许进入编辑闭环（Qt 只看模型 flags；本库保留视图总闸以兼容
 *        既有接入，Qt 6.8.0 实测「只读模型不开编辑器」已覆盖）。
 *        **但总闸不能越过「条目可用」这一条**：模型 flags 必须含
 *        ItemIsEnabled，否则**一律不可编辑**（Qt 6.8.3
 *        `QAbstractItemViewPrivate::shouldEdit`，
 *        qabstractitemview.cpp:4381-4387）。
 *
 * @param self 目标视图指针。
 * @param editable true 允许进入编辑闭环。
 * @return 无返回值。
 */
void XAbstractItemView_setItemsEditable(XAbstractItemView* self,
                                        bool editable);
/** @brief 查询条目可编辑门禁。 @param self 目标视图指针。 @return 开启返回 true。 */
bool XAbstractItemView_itemsEditable(const XAbstractItemView* self);
/**
 * @brief 是否正在编辑（Qt 无同名公开接口；以内部编辑会话状态承载，
 *        供接入层/测试判定）。
 * @param self 目标视图指针。
 * @return 有打开的编辑器返回 true。
 */
bool XAbstractItemView_isEditing(const XAbstractItemView* self);
/**
 * @brief 提交编辑器数据（对标 commitData(QWidget*) 槽）。
 *
 *        语义（对齐 Qt）：编辑器不是当前会话编辑器、无委托或本次会话
 *        已提交过时为空操作（幂等，对标 Qt 的提交一次性语义）；否则经
 *        委托 setModelData → 模型 setData 落库（dataChanged 驱动视图
 *        刷新）。
 *
 * @param self 目标视图指针。
 * @param editor 编辑器控件指针（委托 createEditor 产物）。
 * @return 无返回值。
 *
 * @note 〔2026-11-25 A1 提槽〕本入口**保留原公开名**，函数体改为按虚槽
 *       `EXAbstractItemView_CommitData` 分派（对标 qabstractitemview.h:231
 *       的 public slot / 虚函数；Qt 实现 qabstractitemview.cpp:3031）；
 *       对象未绑虚表时回落原实现（`VXAbstractItemView_commitData`）。
 *       派生视图覆写槽后用 `XClass_Parent(XAbstractItemView,
 *       EXAbstractItemView_CommitData, void (*)(XAbstractItemView*, XWidget*))`
 *       回落基类提交。
 */
void XAbstractItemView_commitData(XAbstractItemView* self, XWidget* editor);
/**
 * @brief 关闭编辑器（对标 closeEditor(QWidget*, EndEditHint) 槽）。
 *
 *        两分支（对齐 Qt）：hint != RevertModelCache 为提交分支（尚未
 *        提交时先走 commitData 同款提交通路再关闭）；hint ==
 *        RevertModelCache 为放弃分支（不写模型直接关闭）。随后析构编
 *        辑器并清空会话状态；EditNextItem/EditPreviousItem 提示在关闭
 *        后移动当前项并按需重开编辑（对标 Qt 的 Tab 编辑链）。
 *
 * @param self 目标视图指针。
 * @param editor 编辑器控件指针；非当前会话编辑器时忽略。
 * @param hint XItemDelegateEndEditHint 枚举（见 XItemDelegate.h）。
 * @return 无返回值。
 *
 * @note 〔2026-11-25 A1 提槽〕本入口**保留原公开名**，函数体改为按虚槽
 *       `EXAbstractItemView_CloseEditor` 分派（对标 qabstractitemview.h:230
 *       的 public slot / 虚函数；Qt 实现 qabstractitemview.cpp:2938）；
 *       对象未绑虚表时回落原实现（`VXAbstractItemView_closeEditor`）。
 *       派生视图覆写槽后用 `XClass_Parent(XAbstractItemView,
 *       EXAbstractItemView_CloseEditor, void (*)(XAbstractItemView*,
 *       XWidget*, int))` 回落基类关闭。
 */
void XAbstractItemView_closeEditor(XAbstractItemView* self, XWidget* editor,
                                   int hint);

/* ==================== 选择/编辑器关联钩子（对标 QAbstractItemView） ==================== */

/**
 * @brief 当前项变化收口（对标 QAbstractItemView::currentChanged，
 *        qabstractitemview.h:222 protected 虚槽；Qt 缺省 qabstractitemview.cpp:
 *        3808-3859）。
 *
 *        本入口按虚槽 `EXAbstractItemView_CurrentChanged` 分派；派生视图
 *        覆写后在槽内用 `XClass_Parent(XAbstractItemView,
 *        EXAbstractItemView_CurrentChanged, void (*)(XAbstractItemView*,
 *        int, int, int, int))` 回落基类。
 *
 *        缺省语义（Qt 原文可落点部分）：上一格/当前格视口失效；上一格若有
 *        **瞬时编辑器**则先提交（commitData 虚槽）再关闭——行变化用
 *        SubmitModelCache、同行用 NoHint（qabstractitemview.cpp:3822-3828）。
 *        **有界差异**：Qt 3808 末尾还有 autoScroll+scrollTo、按
 *        CurrentChanged 触发位开编辑器、以及 WA_InputMethodEnabled 维护；
 *        本库这些动作在鼠标/键盘入口各自显式执行（重复执行会二次滚动/二次
 *        开编辑器），故不在缺省里重复。
 *
 * @param self 目标视图指针。
 * @param curRow 新当前行（<0 = 无效）。
 * @param curCol 新当前列（<0 = 无效）。
 * @param prevRow 旧当前行（<0 = 无）。
 * @param prevCol 旧当前列（<0 = 无）。
 * @return 无返回值。
 *
 * @note 调用来源是**选择模型的 currentChanged 信号**（同值不调）：
 *       `setCurrentIndex` / `setCurrentIndex_2` → 选择模型 → 信号 → 本槽。
 */
void XAbstractItemView_currentChanged_base(XAbstractItemView* self, int curRow,
                                           int curCol, int prevRow,
                                           int prevCol);
/**
 * @brief 选择集合变化收口（对标 QAbstractItemView::selectionChanged，
 *        qabstractitemview.h:221 protected 虚槽；Qt 缺省 qabstractitemview.cpp:
 *        3791-3800）。
 *
 *        按虚槽 `EXAbstractItemView_SelectionChanged` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView, EXAbstractItemView_SelectionChanged,
 *        void (*)(XAbstractItemView*))`。
 *
 *        缺省语义 = 视口失效（Qt 用 selected|deselected 的视觉区域并集；
 *        本库无 visualRegionForSelection ⇒ 整视图 update 的有界等价）。
 *
 * @param self 目标视图指针。
 * @return 无返回值。
 *
 * @note 槽**不带区间形参**：本库选择模型的选择集合以范围表承载，其
 *       selectionChanged 信号无载荷（XItemSelectionModel.h:519-521）；需要
 *       区间时派生实现向选择模型查询。调用来源 = 选择模型 selectionChanged
 *       信号。
 */
void XAbstractItemView_selectionChanged_base(XAbstractItemView* self);
/**
 * @brief 编辑器析构通知收口（对标 QAbstractItemView::editorDestroyed，
 *        qabstractitemview.h:232 protected 槽；Qt 缺省 qabstractitemview.cpp:
 *        3054-3062）。
 *
 *        按虚槽 `EXAbstractItemView_EditorDestroyed` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView, EXAbstractItemView_EditorDestroyed,
 *        void (*)(XAbstractItemView*, void*))`。
 *
 *        缺省语义：瞬时会话编辑器命中 ⇒ 清 m_editor/编辑坐标/提交位；
 *        持久编辑器命中 ⇒ 摘除该格编辑器槽与打开标记；随后整视图失效。
 *
 * @param self 目标视图指针。
 * @param editor 已析构的编辑器指针（仅供**指针比较**，不得解引用）。
 * @return 无返回值。
 *
 * @note 调用来源 = 编辑器 `destroyed` 信号（视图在 edit()/
 *       openPersistentEditor() 的创建点用 Unique 连接接上，同 Qt
 *       qabstractitemview.cpp:4488/4627）。
 */
void XAbstractItemView_editorDestroyed_base(XAbstractItemView* self,
                                            void* editor);
/**
 * @brief 刷新全部已开编辑器的数据（对标 QAbstractItemView::updateEditorData，
 *        qabstractitemview.h:223 protected 虚槽；Qt 缺省
 *        qabstractitemview.cpp:2818-2822 + private :4502-4530）。
 *
 *        按虚槽 `EXAbstractItemView_UpdateEditorData` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView, EXAbstractItemView_UpdateEditorData,
 *        void (*)(XAbstractItemView*))`。
 *
 *        缺省语义：瞬时编辑器（在编辑时）与全部持久编辑器逐个
 *        `setEditorData` 重载模型现值。dataChanged 的**区间**刷新不走本槽
 *        （Qt :3429 调 private 区间版），两条路径互不叠加。
 *
 * @param self 目标视图指针。
 * @return 无返回值。
 */
void XAbstractItemView_updateEditorData_base(XAbstractItemView* self);
/**
 * @brief 几何重算收口（对标 QAbstractItemView::updateGeometries public
 *        slot/虚槽，qabstractitemview.h:225；Qt 缺省 qabstractitemview.cpp:
 *        2879-2884）。
 *
 *        按虚槽 `EXAbstractItemView_UpdateGeometries` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView, EXAbstractItemView_UpdateGeometries,
 *        void (*)(XAbstractItemView*))`。
 *
 *        缺省语义 = `updateEditorGeometries()`（Qt 原文首句）；Qt 的
 *        fetchMore 定时器与 sizeAdjustPolicy 分支本库无承载（见槽注）。
 *        **调用链**：`XAbstractItemView_doItemsLayout`（基类缺省）→ 本入口 →
 *        视口 update；派生视图把自身滚动范围/表头几何收口放进本槽覆写
 *        （XTableView 已接：`xtv_updateScrollRanges`）。
 *
 * @param self 目标视图指针。
 * @return 无返回值。
 */
void XAbstractItemView_updateGeometries_base(XAbstractItemView* self);
/**
 * @brief 数据变更收口（对标 QAbstractItemView::dataChanged public slot/
 *        virtual，qabstractitemview.h:217；Qt 缺省 qabstractitemview.cpp:
 *        3409-3456）。
 *
 *        按虚槽 `EXAbstractItemView_DataChanged` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView, EXAbstractItemView_DataChanged,
 *        void (*)(XAbstractItemView*, int, int, int, int, int))`。
 *
 *        缺省语义（B8② roles 差异化闸，台账 §六「roles 载荷分发」收口）：
 *        - roles == 0（未指明 = 全部角色）⇒ 全量既有语义（区间失效 +
 *          区间编辑器刷新），与历史行为逐位一致；
 *        - roles 命中任一「可视角色」（Display(0)/Decoration(1)/Edit(2)/
 *          Font(6)/TextAlignment(7)/Background(8)/Foreground(9)/
 *          CheckState(10)/SizeHint(13)/UserRole 及以上/未知位——未知位
 *          保守视为可视）⇒ 同全量既有语义；
 *        - roles 仅含「不可视角色」（ToolTip(3)/StatusTip(4)/WhatsThis(5)）
 *          ⇒ 整槽跳过：不失效区间、不刷编辑器（无可见变化可绘；ToolTip
 *          走 viewportEvent 咨询通道实时取数，不经 dataChanged）。
 *
 * @param self 目标视图指针。
 * @param topRow 左上行。 @param topCol 左上列。
 * @param bottomRow 右下行。 @param bottomCol 右下列。
 * @param roles 角色位掩码（bit i = XItemDataRole i；0=未指明）。
 * @return 无返回值。
 *
 * @note 调用来源 = 模型 dataChanged 信号（static 解码薄壳
 *       `xaiv_dataChangedSlot` → 本入口）+ 派生/测试可直调本入口。
 *       **有界差异（登记）**：Qt 基类本槽对 roles 是 `Q_UNUSED`
 *       （qabstractitemview.cpp:3412）——roles 的 Qt 真实消费方是
 *       QHeaderView::dataChanged 的段尺寸闸（qheaderview.cpp:3089-3119）；
 *       本库把该闸落在基类槽内（可视/不可视二分），表头侧的
 *       ResizeToContents 段尺寸联动待 XHeaderView/XTableView 批接入
 *       （本批文件域不含那两个文件，通道已由本虚槽就位）。
 */
void XAbstractItemView_dataChanged_base(XAbstractItemView* self, int topRow,
                                        int topCol, int bottomRow,
                                        int bottomCol, int roles);
/**
 * @brief 行删除前置收口（对标 QAbstractItemView::rowsAboutToBeRemoved
 *        public slot/virtual，qabstractitemview.h:220；Qt 缺省
 *        qabstractitemview.cpp:3480-3565，信号直连本虚槽 :738-739）。
 *
 *        按虚槽 `EXAbstractItemView_RowsAboutToBeRemoved` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView,
 *        EXAbstractItemView_RowsAboutToBeRemoved,
 *        void (*)(XAbstractItemView*, int, int))`。
 *
 *        缺省语义（B8③，Qt :3488-3565 对位；载荷为**删前**闭区间
 *        first..last，此刻行数尚未收缩）：
 *        - SingleSelection 且当前项落在删除块内 ⇒ 删前迁移当前项：
 *          删后无剩余行 ⇒ 当前项清空 + 清选区；否则自 last+1 向后找
 *          首个「可见 + 启用」行（同列不变，:3506-3518），找不到再自
 *          first-1 向前找（:3521-3533），仍无 ⇒ 清空（:3536
 *          setCurrentIndex(无效)）。迁移走公开入口
 *          `XAbstractItemView_setCurrentIndex(next)`（Qt :3536 →
 *          :1098-1106）：**同步选择模型当前索引 + 按 selectionCommand
 *          清旧选/选中目标 + 发射 currentChanged**（锚点/表头高亮/编辑器
 *          提交链路全部生效）。**平铺坐标映射**：本库 m_currentRow 是
 *          平面 int（Qt 的 current 是持久索引、删后由模型机制自动平移）
 *          ⇒ 探测用删前坐标，镜像与选择模型落删后坐标（块后 −块长）；
 *        - 其余选择模式由**选择模型自己迁移**（Qt
 *          qitemselectionmodel.cpp:649-664：start-1 优先 → end+1 → 无效）
 *          并裁剪/平移选区（:666-707）；视图不按 Single 口径迁移
 *          （Qt :3488 闸），只把另存的平面镜像同步到删后坐标；
 *        - 选择锚点随删除平移/失效（Qt currentSelectionStartIndex 是
 *          持久索引）：块后 −块长、块内清 -1；
 *        - 会话编辑器落在删除块内 ⇒ RevertModelCache 收回
 *          （Qt :3540-3564 删除块编辑器随块收回的对位）。
 *
 * @param self 目标视图指针。
 * @param first 首个被删行（删前编号）。
 * @param last 末个被删行（删前编号，闭区间）。
 * @return 无返回值。
 *
 * @note 调用来源 = 模型 rowsAboutToBeRemoved 信号（static 解码薄壳
 *       `xaiv_rowsAboutToBeRemovedSlot` → 本入口）。**登记差异**：
 *       Qt 首句 `setState(CollapsingState)`（:3484）不落——本库视图状态机
 *       （m_state 2 位）无 Collapsing 值，结构删除与信号消费同帧同步完成。
 */
void XAbstractItemView_rowsAboutToBeRemoved_base(XAbstractItemView* self,
                                                 int first, int last);

/* ==================== 委托（对标 QAbstractItemView） ==================== */

/**
 * @brief 设置条目委托（对标 setItemDelegate(QAbstractItemDelegate*)）。
 *
 * @param self 目标视图指针。
 * @param delegate 委托不透明指针（XItemDelegate* 或其派生；借用，不
 *                 析构；可为 NULL 恢复默认委托）。
 * @return 无返回值（变化时请求一次重绘，同 Qt 委托变化后刷新视口）。
 *
 * @note 委托以 void* 承载（历史签名），编辑闭环经 XItemDelegate 虚表
 *       分派使用（委托解析顺序：行级 → 列级 → 本指针 → 内建默认委托）；
 *       传入非委托指针并在开启编辑后使用为未定义行为。
 *       **XAbstractItemView 基类自身不绘制条目**（本类无 paintEvent），
 *       只提供解析入口 XAbstractItemView_resolveDelegate；是否在绘制里消费
 *       该委托由**各派生视图的 paintEvent 自行决定**（属各视图施工域，
 *       本头文件不代述其接线状态——避免跨域文档不同步）。
 */
void XAbstractItemView_setItemDelegate(XAbstractItemView* self,
                                       void* delegate);
/**
 * @brief 查询条目委托（对标 itemDelegate()）。
 * @param self 目标视图指针。
 * @return 委托不透明指针；未设置返回 NULL。
 */
void* XAbstractItemView_itemDelegate(const XAbstractItemView* self);
/**
 * @brief 设置列级条目委托（对标 setItemDelegateForColumn(column, delegate)）。
 *
 *        该列全部条目优先使用此委托（行级委托优先级更高，见
 *        XAbstractItemView_itemDelegateForRow）；传 NULL 清除该列覆盖
 *        （回落到视图默认委托，同 Qt）。
 *
 * @param self 目标视图指针。
 * @param column 列号（<0 忽略）。
 * @param delegate 委托不透明指针（借用；可为 NULL 清除）。
 * @return 无返回值（变化时请求一次重绘，同 Qt 委托变化后刷新视口）。
 *
 * @note 列级委托仅以 void* 不透明指针承载（按列号平行表，按需扩容），
 *       不析构；参与编辑路径的委托解析——`XAbstractItemView_resolveDelegate`
 *       的行级 → 列级 → 默认解析顺序把本层作为中间档。绘制是否消费由各
 *       派生视图的 paintEvent 自行决定（非本基类契约）。
 */
void XAbstractItemView_setItemDelegateForColumn(XAbstractItemView* self,
                                                int column, void* delegate);
/**
 * @brief 查询列级条目委托（对标 itemDelegateForColumn(column)）。
 * @param self 目标视图指针。
 * @param column 列号。
 * @return 该列委托不透明指针；未设置、列号 <0 或 self 为空返回 NULL。
 */
void* XAbstractItemView_itemDelegateForColumn(const XAbstractItemView* self,
                                              int column);
/**
 * @brief 设置行级条目委托（对标 setItemDelegateForRow(row, delegate)）。
 *
 *        该行全部条目优先使用此委托（行级优先于列级，同 Qt 的
 *        itemDelegate(index) 解析顺序）；传 NULL 清除该行覆盖。
 *
 * @param self 目标视图指针。
 * @param row 行号（<0 忽略）。
 * @param delegate 委托不透明指针（借用；可为 NULL 清除）。
 * @return 无返回值（变化时请求一次重绘，同 Qt 委托变化后刷新视口）。
 *
 * @note 行级委托仅以 void* 不透明指针承载（按行号平行表，按需扩容），
 *       不析构；参与编辑路径的委托解析——`XAbstractItemView_resolveDelegate`
 *       的行级 → 列级 → 默认解析顺序把本层作为最高优先档。绘制是否消费由
 *       各派生视图的 paintEvent 自行决定（非本基类契约）。
 */
void XAbstractItemView_setItemDelegateForRow(XAbstractItemView* self,
                                             int row, void* delegate);
/**
 * @brief 查询行级条目委托（对标 itemDelegateForRow(row)）。
 * @param self 目标视图指针。
 * @param row 行号。
 * @return 该行委托不透明指针；未设置、行号 <0 或 self 为空返回 NULL。
 */
void* XAbstractItemView_itemDelegateForRow(const XAbstractItemView* self,
                                           int row);
/**
 * @brief 综合解析条目委托（对标 itemDelegate(const QModelIndex&)）。
 *
 *        解析优先级（同 Qt）：行级委托 → 列级委托 → 视图默认委托；
 *        逐级未设置时依次回落。
 *
 * @param self 目标视图指针。
 * @param row 行号。
 * @param col 列号。
 * @return 命中层级的委托不透明指针（借用）；全部未设置、行/列号 <0
 *         或 self 为空返回 NULL。
 *
 * @note 〔2026-11-25 G1a① 提槽〕本入口**按虚槽
 *       `EXAbstractItemView_ItemDelegateForIndex` 分派**（对标 Qt 的
 *       `virtual QAbstractItemDelegate *itemDelegateForIndex(const
 *       QModelIndex &) const`，qabstractitemview.h:198）。派生覆写用
 *       `XClass_Parent(XAbstractItemView,
 *       EXAbstractItemView_ItemDelegateForIndex,
 *       void* (*)(const XAbstractItemView*, int, int))` 回落基类解析。
 *       返回 `void*`（保持既有签名兼容；虚分派口径见下）；需要强类型
 *       委托指针并懒创建内建缺省委托时用 `XAbstractItemView_resolveDelegate`。
 */
void* XAbstractItemView_itemDelegateForIndex(const XAbstractItemView* self,
                                             int row, int col);
/**
 * @brief 解析生效委托（对标视图恒持有缺省 QStyledItemDelegate 的解析）。
 *
 *        解析优先级（同 Qt itemDelegate(index)）：行级委托 → 列级委托 →
 *        视图默认委托（m_itemDelegate）；全部未设置时懒创建内建默认委托
 *        （对象拥有，类比 Qt 视图恒持有缺省委托）。返回强类型 XItemDelegate*
 *        （非 void*），供编辑器创建与（派生视图若需）绘制统一取用。
 *
 * @param self 目标视图指针。
 * @param row 行号。
 * @param col 列号。
 * @return 生效委托指针（借用；含懒创建的内建默认委托）；self 为空返回 NULL。
 * @note 本基类只在编辑路径消费它；绘制面是否调用由各派生视图 paintEvent
 *       自行决定（非本基类契约）。
 */
XItemDelegate* XAbstractItemView_resolveDelegate(XAbstractItemView* self,
                                                 int row, int col);

/* ==================== role 数据（对标 model data(index, role)/setData(index, role, v)） ==================== */

/**
 * @brief 读取条目 role 文本（对标 data(index, role) 的文本维度）。
 *
 *        role 语义（对齐 Qt 6.8）：DisplayRole/EditRole 返回模型单元格
 *        文本借用指针（基类平铺模型单文本承载，两 role 同通道，同 Qt
 *        默认模型的 Display/Edit 同值语义）；其余 role 经本族的非文本
 *        接口读取（返回空串）。
 *
 * @param self 目标视图指针。
 * @param row 行号（越界返回空串）。
 * @param col 列号（越界返回空串）。
 * @param role XItemDataRole 枚举（DisplayRole/EditRole 生效）。
 * @return 文本借用指针（UTF-8）；self 为空返回空串。
 */
const char* XAbstractItemView_itemText(const XAbstractItemView* self,
                                       int row, int col, int role);

/* ---- §SP-03 根→子行数据通道（2026-12-05） ----
 * 视图可见行是**根下位置**，不是模型平面行号。下列助手把「第 i 可见行」
 * 解析成当前模型的 XModelIndex（含 internalId），再按索引取角色数据：
 *  - 根无效（(-1,-1)）⇒ 顶层：indexTree(i,col,NULL) 命中节点则用节点索引，
 *    否则构造平面合成索引 (i,col)（既有平面模型口径）；
 *  - 根有效且命中节点 ⇒ indexTree(i,col,root)；子行号不连续（如根下从
 *    (5,0) 起）时回落 XAbstractItemModel_childIndexAt(root,i,col) 按父内
 *    位置取第 i 个子节点；
 *  - 平铺叶子根 ⇒ 无子行（rootRowCount==0），返回无效索引。
 * 数据取值经 XAbstractItemModel_dataRoleIndex / XModelIndex_data ⇒ 子节点
 * 按 internalId 读节点数据，不再读父内行号对应的平面格。 */

/** @brief 视图可见行 → 模型索引（根下位置解析；无效行/无模型返回无效索引）。 */
XModelIndex XAbstractItemView_indexForRow(const XAbstractItemView* self,
                                          int row, int column);
/** @brief 按视图可见行取角色数据（借用 XString*；无效行/无数据返回 NULL）。 */
const XString* XAbstractItemView_itemDataAt(const XAbstractItemView* self,
                                            int row, int column, int role);

/**
 * @brief 写入条目 role 文本（对标 setData(index, value, role)）。
 *
 *        role 为 DisplayRole/EditRole 时转发模型 setData 通路（发射
 *        dataChanged 驱动视图刷新，同 Qt）；其余 role 非文本维度，
 *        返回 false。
 *
 * @param self 目标视图指针。
 * @param row 行号（越界返回 false）。
 * @param col 列号（越界返回 false）。
 * @param role XItemDataRole 枚举（DisplayRole/EditRole 生效）。
 * @param text 新文本（UTF-8）；NULL 等价清空。
 * @return 落库成功返回 true。
 */
bool XAbstractItemView_setItemText(XAbstractItemView* self, int row, int col,
                                   int role, const char* text);
/**
 * @brief 读取复选状态（对标 data(index, CheckStateRole)）。
 * @param self 目标视图指针。
 * @param row 行号。
 * @param col 列号。
 * @return XItemCheckState 值（0..2）；未设置、越界或 self 为空返回 -1
 *         （Qt 无"未设置"承载，本库以 -1 区分默认未勾选）。
 */
int XAbstractItemView_itemCheckState(const XAbstractItemView* self,
                                     int row, int col);
/**
 * @brief 写入复选状态（对标 setData(index, checkState, CheckStateRole)）。
 * @param self 目标视图指针。
 * @param row 行号。
 * @param col 列号。
 * @param state XItemCheckState 值（0..2）；<0 清除该格设置。
 * @return 无返回值（变化时请求一次重绘）。
 */
void XAbstractItemView_setItemCheckState(XAbstractItemView* self,
                                         int row, int col, int state);
/**
 * @brief 读取文本对齐（对标 data(index, TextAlignmentRole)）。
 * @param self 目标视图指针。
 * @param row 行号。
 * @param col 列号。
 * @return XAlignment 位组合；未设置、越界或 self 为空返回 0。
 */
int XAbstractItemView_itemTextAlignment(const XAbstractItemView* self,
                                        int row, int col);
/**
 * @brief 写入文本对齐（对标 setData(index, alignment, TextAlignmentRole)）。
 * @param self 目标视图指针。
 * @param row 行号。
 * @param col 列号。
 * @param alignment XAlignment 位组合；0 清除该格设置。
 * @return 无返回值（变化时请求一次重绘）。
 */
void XAbstractItemView_setItemTextAlignment(XAbstractItemView* self,
                                            int row, int col, int alignment);
/**
 * @brief 读取条目字体（对标 data(index, FontRole)）。
 * @param self 目标视图指针。
 * @param row 行号。
 * @param col 列号。
 * @return 字体借用指针；未设置、越界或 self 为空返回 NULL。
 */
const XFont* XAbstractItemView_itemFont(const XAbstractItemView* self,
                                        int row, int col);
/**
 * @brief 写入条目字体（对标 setData(index, font, FontRole)）。
 * @param self 目标视图指针。
 * @param row 行号。
 * @param col 列号。
 * @param font 字体借用指针（不转移所有权，生命周期归调用方）；NULL 清除。
 * @return 无返回值（变化时请求一次重绘）。
 */
void XAbstractItemView_setItemFont(XAbstractItemView* self, int row, int col,
                                   const XFont* font);
/**
 * @brief 读取条目装饰（对标 data(index, DecorationRole)；本库以不透明
 *        指针承载，通常为 XImage* 图像）。
 * @param self 目标视图指针。
 * @param row 行号。
 * @param col 列号。
 * @return 装饰不透明借用指针；未设置、越界或 self 为空返回 NULL。
 */
const void* XAbstractItemView_itemDecoration(const XAbstractItemView* self,
                                             int row, int col);
/**
 * @brief 写入条目装饰（对标 setData(index, decoration, DecorationRole)）。
 * @param self 目标视图指针。
 * @param row 行号。
 * @param col 列号。
 * @param decoration 装饰不透明借用指针（不转移所有权）；NULL 清除。
 * @return 无返回值（变化时请求一次重绘）。
 */
void XAbstractItemView_setItemDecoration(XAbstractItemView* self, int row,
                                         int col, const void* decoration);

/* ==================== 持久编辑器与条目控件（对标 QAbstractItemView） ==================== */

/**
 * @brief 为单元格打开持久编辑器（对标 openPersistentEditor(index)）。
 *
 *        持久编辑器（真实控件）不随当前索引/选中变化关闭，须显式 close；
 *        随视口滚动/布局变化由 XAbstractItemView_updateEditorGeometries 重摆几何。
 *        实现口径对齐 Qt 6.8 `QAbstractItemView::openPersistentEditor`
 *        （qabstractitemview.cpp:3237-3250）：委托 createEditor → 逐格
 *        setEditorData → updateEditorGeometry(visualRect(index)) → show。
 *        与 Qt 的差异：**不按**模型 flags 的 ItemIsEditable 门禁（Qt 该入口
 *        同样不查 shouldEdit）；编辑器父控件是视图本体（本库临时编辑器既有
 *        约定），不是视口 ⇒ 滚出上边界的条目编辑器可能压到表头带（有界
 *        差异；绘制期由视图自身的脏区分带裁剪，不影响数据/命中）。
 *
 * @param self 目标视图指针。
 * @param row 行号（<0 忽略）。
 * @param col 列号（<0 忽略）。
 * @return 无返回值（状态变化时请求一次重绘）。
 */
void XAbstractItemView_openPersistentEditor(XAbstractItemView* self,
                                            int row, int col);
/**
 * @brief 关闭单元格持久编辑器（对标 closePersistentEditor(index)）。
 *
 *        对齐 Qt 6.8 `closePersistentEditor`（qabstractitemview.cpp:3257-3267）：
 *        摘除该格编辑器并释放。**提交口径**（与 Qt 的差异，必读）：Qt 对
 *        非当前格走 `releaseEditor`（不写模型），本库统一按「提交关闭」
 *        （等价临时编辑器的 NoHint 分支）——调委托 setModelData 后销毁，
 *        避免用户键入内容被静默丢弃；需要放弃编辑时用模型侧回滚。
 *
 * @param self 目标视图指针。
 * @param row 行号（<0 或越界忽略）。
 * @param col 列号（<0 或越界忽略）。
 * @return 无返回值（状态变化时请求一次重绘）。
 */
void XAbstractItemView_closePersistentEditor(XAbstractItemView* self,
                                             int row, int col);
/**
 * @brief 查询单元格持久编辑器是否打开（对标 isPersistentEditorOpen(index)）。
 * @param self 目标视图指针。
 * @param row 行号。
 * @param col 列号。
 * @return 打开返回 true；未打开、越界或 self 为空返回 false。
 */
bool XAbstractItemView_isPersistentEditorOpen(const XAbstractItemView* self,
                                              int row, int col);
/**
 * @brief 重摆全部编辑器与条目控件几何（对标 QAbstractItemView::updateEditorGeometries，
 *        qabstractitemview.cpp:2828-2872）。
 *
 *        逐格取 visualRect：有效 ⇒ show + 委托 updateEditorGeometry；
 *        无效（行/列被隐藏、模型维度收缩）⇒ hide；索引已失效 ⇒ 收回
 *        （releaseEditor：hide + deleteLater）。由滚动（垂直滚动条
 *        valueChanged 钩子）/模型结构变化/布局收口调用；外部也可显式调。
 *
 *        〔2026-11-26 indexWidget〕**持久编辑器与 setIndexWidget 的条目控件同表
 *        同循环处理**（对标 Qt 同一 editorIndexHash；静态/持久只由
 *        QEditorInfo::isStatic 区分）⇒ 条目控件随滚动/几何变化重摆、索引失效
 *        时与持久编辑器同一条路收回。
 *
 * @param self 目标视图指针（NULL/无模型空操作）。
 * @return 无返回值。
 *
 * @note 〔2026-11-25 A1 提槽〕本入口**保留原公开名**，函数体改为按虚槽
 *       `EXAbstractItemView_UpdateEditorGeometries` 分派（对标
 *       qabstractitemview.h:224 的 protected virtual；Qt 实现
 *       qabstractitemview.cpp:2828）；对象未绑虚表时回落原实现
 *       （`VXAbstractItemView_updateEditorGeometries`）。
 *       派生视图覆写槽后用 `XClass_Parent(XAbstractItemView,
 *       EXAbstractItemView_UpdateEditorGeometries,
 *       void (*)(XAbstractItemView*))` 回落基类几何重摆。
 */
void XAbstractItemView_updateEditorGeometries(XAbstractItemView* self);
/**
 * @brief 设置单元格条目控件（对标 `setIndexWidget(const QModelIndex&, QWidget*)`，
 *        qabstractitemview.cpp:3309-3334）。
 *
 *        **接管所有权**：控件被 reparent 到视口（`widget->setParent(viewport())`，
 *        :3323），视图析构/换模型/reset 时随编辑器表一并收回。**替换语义**：
 *        同格已挂控件且指针不同 ⇒ 旧件 `deleteLater()`（:3316-3321，Qt「视图
 *        拥有 widget：A 被 B 替换时 A 会被删除」），新件接管。传 NULL 清除该格
 *        条目控件（旧件同样 deleteLater）。已设置**同款指针**时为空操作（:3314）。
 *
 *        挂载时按 `visualRect(row,col)` 摆位并 `show()`（:3327-3330）；之后随
 *        滚动/几何变化的**重摆与收回**由 `updateEditorGeometries` 与持久编辑器
 *        **同表同循环**处理（两者在 Qt 里同处 editorIndexHash，isStatic 位区分）。
 *
 * @param self 目标视图指针。
 * @param row 行号（<0 忽略）。
 * @param col 列号（<0 忽略）。
 * @param widget 控件不透明指针（`XWidget*`；为 NULL 时清除该格条目控件）。
 * @return 无返回值（变化时请求一次重绘）。
 *
 * @note 与 Qt 一致：**无效索引整调用空操作**（`:3312-3313` 的 isIndexValid 门
 *       ⇒ 无模型或 row/col 越界直接返回，不建表项）；无视口也直接返回。
 * @note 有界偏差：Qt 在 :3331 触发 `doDelayedItemsLayout()` 延迟重排以刷新
 *       滚动范围；本库无延迟布局阶段，挂载时已直接摆位 + 请求重绘，不额外
 *       同步调一次 `doItemsLayout`（避免每次挂件都重算滚动范围）。
 * @note 关闭语义同 Qt：`closePersistentEditor` 对同格条目控件同样收回
 *       （Qt `editorForIndex` 不区分静态/持久，:3257-3267），`indexWidget`
 *       也确实会把持久编辑器指针返回（同一张表，:3341-3348）。
 * @note 有界偏差：Qt :3326 还给条目控件 `installEventFilter(this)`（把控件上的
 *       事件转给委托的 editorEvent）；本库当前**未装**该过滤器 ⇒ 条目控件上的
 *       点击/键盘事件不参与委托 editorEvent 派发，其余所有权/摆位/收回语义不受影响。
 * @note 〔2026-11-27 view-base〕**活动瞬时编辑器纳入同一语义**（对标 Qt：瞬时
 *       编辑器也进 `editorIndexHash`——`openEditor` 收尾 `addEditor(index,
 *       w, false)`，qabstractitemview.cpp:4491，仅 isPersistent=false）：
 *       ① 同格正在编辑时，`setIndexWidget(index, 活动编辑器)` 识别为**同指针**
 *          ⇒ 空操作（:3314 的 `indexWidget(index) == widget` 门）；
 *       ② 同格要换别的控件时，活动瞬时会话按 :3316-3321 `removeEditor(oldWidget)`
 *          收回（会话状态清零、成员置空 + 旧件 deleteLater），**不提交**
 *          （Qt removeEditor 不做 commitData），随后新件照常接管；
 *       ③ `indexWidget(index)` 在编辑期间返回该编辑器（见下条）。
 *       与持久编辑器/条目控件**共用同一张** m_persistentEditors 表的语义不变。
 *       仍存有界偏差：`openPersistentEditor` 对**正在编辑**的格子（Qt 走
 *       `d->editor(index, options)` 复用瞬时会话并把该件升级为持久）本库
 *       不升级——它会另开一个持久编辑器；同一格瞬时/持久并存的这种用法
 *       不受支持（本批未动该路径，见 XAbstractItemView_openPersistentEditor）。
 */
void XAbstractItemView_setIndexWidget(XAbstractItemView* self,
                                      int row, int col, void* widget);
/**
 * @brief 查询单元格条目控件（对标 `indexWidget(const QModelIndex&)`，
 *        qabstractitemview.cpp:3341-3349）。
 * @param self 目标视图指针。
 * @param row 行号。
 * @param col 列号。
 * @return 控件指针；该格无控件（无活动瞬时编辑器、无条目控件、无持久
 *         编辑器）、索引无效（无模型/越界）或 self 为空返回 NULL。
 *         无效索引门与 Qt `d->isIndexValid(index)` 同口径（:3344）。
 *
 * @note 〔2026-11-27 view-base〕**活动瞬时编辑器优先命中**：Qt 的判据是
 *       `d->editorForIndex(index).widget.data()`（:3345-3346），而瞬时编辑器
 *       同样进 `editorIndexHash`（`:4491 addEditor(index, w, false)`）⇒
 *       编辑期间 `indexWidget(index)` 返回**正在用的编辑器**。本库瞬时会话
 *       独占 `m_editor`（不入平行表）⇒ 先按会话坐标 `(m_editRow,m_editCol)`
 *       比对，未命中再查持久表（持久编辑器与 setIndexWidget 条目控件同表）。
 */
void* XAbstractItemView_indexWidget(const XAbstractItemView* self,
                                    int row, int col);

/* ==================== 键盘与导航（对标 QAbstractItemView） ==================== */

/**
 * @brief 键盘搜索（对标 Qt 6.8 `virtual void keyboardSearch(const QString&)`，
 *        qabstractitemview.h:170）。
 *        [10-19 对齐] 原同名开关 getter 与 keyboardSearch_2 后缀变体
 *        删除，行为本体收编至 Qt 名（Qt keyboardSearch 无开关，按键
 *        路径无条件进入搜索）。
 *
 *        **本入口按虚表槽 `EXAbstractItemView_KeyboardSearch` 分派**
 *        （〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法按
 *        自身条目文本口径改写搜索）。缺省槽实现
 *        `VXAbstractItemView_keyboardSearch` = 基类口径（下述语义）。
 *
 *        语义对标 Qt 6.8 `QAbstractItemView::keyboardSearch`
 *        （qabstractitemview.cpp:3074-3135）：400ms 内连续调用把 text 追加
 *        为累积前缀（首次/超时/空串重置为 text）；起点为**当前索引自身**
 *        （Qt start=currentIndex()），新搜索或同键重复时跳过起点一行
 *        （skipRow）；在当前列环形逐行取模型文本做前缀匹配（XStrstr 命中
 *        起始位置即前缀匹配），命中且 ItemIsEnabled 才 setCurrentIndex
 *        （含选区联动）+ scrollTo；**无命中不回退重搜**（Qt 原文无此回退）。
 *        空串按 Qt 处理：重置前缀并可移动到下一个匹配项（空前缀匹配一切）。
 *
 *        派生视图覆写时应先 `XClass_Parent(XAbstractItemView,
 *        EXAbstractItemView_KeyboardSearch,
 *        bool(*)(XAbstractItemView*, const char*))(self, text);` 调基类，
 *        再补自己的匹配口径（对标 Qt：QTreeView::keyboardSearch 覆写用
 *        树节点文本）。
 *
 * @param self 目标视图指针。
 * @param text 本次键入的文本；NULL 等同空串。
 * @return 命中并移动当前索引返回 true；空串（Qt 的"可移动"重置拍）、
 *         无模型或未命中返回 false（bool 返回为本库形状差异，空串不作为
 *         前缀命中计入）。
 *
 * @note 简化：累积前缀为本视图实例状态（m_searchPrefix，对标 Qt 的
 *       视图私有前缀成员），容量 XABSTRACTITEMVIEW_SEARCH_CAPACITY
 *       字节，超出容量的追加字符被丢弃；interval 固定 400ms
 *       （Qt QApplication::keyboardInputInterval() 缺省 400ms，本库不承载
 *       运行期配置）。
 */
bool XAbstractItemView_keyboardSearch(XAbstractItemView* self,
                                      const char* text);
/**
 * @brief 输入法"等待首次提交"状态（对标 Qt 私有 d->waitForIMCommit，
 *        qabstractitemview.cpp:897/2650-2680）。
 *
 *        Qt 在 AnyKeyPressed 触发编辑器但输入法预编辑尚未提交时置位，
 *        inputMethodQuery 仅在该窗口内把查询转给编辑器并把矩形 mapTo(view)。
 *        本框架视图**没有输入方法 preedit 事件通道**，运行期恒 false（对应
 *        Qt 非预编辑路径：ImCursorRectangle 取当前项 visualRect）；本入口
 *        供输入法桥接/对齐测试注入等价状态，使转发与坐标映射链可验证。
 */
void XAbstractItemView_setWaitForIMCommit(XAbstractItemView* self, bool on);
/**
 * @brief 设置 Tab 键焦点导航（对标 QAbstractItemView::setTabKeyNavigation，
 *        qabstractitemview.cpp:1445-1453）。
 *
 *        启用后 Tab/Backtab 在视图条目间移动当前索引而非切换焦点：
 *        - 键路径：keyPressEvent 收到 Tab → moveCursor(MoveNext)、
 *          Backtab → moveCursor(MovePrevious)（qabstractitemview.cpp:2439-2446），
 *          缺省关闭时视图**不因该键改当前项**（事件接受态不变 ⇒
 *          XWidget::event 的 Tab 焦点链判定与开启前逐事件相同）。
 *        - 焦点路径：覆写 focusNextPrevChild（qabstractitemview.cpp:1659-1669），
 *          条件为「tabKeyNavigation 开启 && 视图可见 && 视图可用 && 视口可用」，
 *          合成 Key_Tab/Key_Backtab（**无修饰键**）交给自己的 keyPressEvent；
 *          事件被接受 ⇒ 返回 true（焦点留在视图内），否则回落默认焦点链。
 *        - 落点语义：Qt 6.8 的 moveCursor 是**纯虚**（qabstractitemview.cpp:594-601），
 *          各视图自定；本框架基类是平面网格，取 **QTableView 口径**：
 *          行主序逐格前进/后退，行末换行、**表末回绕首格 / 表首回绕末格**
 *          （Qt 6.8.0 offscreen 探针：3×2 表 (2,1)+Tab ⇒ (0,0)，
 *          (0,0)+Backtab ⇒ (2,1)；qtableview.cpp:1862-1943）。
 *          B24 2026-11-20 起 moveCursor 开放为虚槽、落点**按视图分型**：
 *          XListView/XListWidget 按 QListView 口径（末项 Tab 停住不回绕、
 *          首项 Backtab 停住，qlistview.cpp:1140-1177 + 探针）、
 *          XTreeView/XTreeWidget 按 QTreeView 口径（below/above 末/首项
 *          返回当前项自身停住，qtreeview.cpp:2275-2288 + qtreeview_p.h
 *          :223-226 + 探针）；且两族视图在边界停住时 Qt 的
 *          `newCurrent != oldCurrent` 闸（qabstractitemview.cpp:2449-2450）
 *          不成立 ⇒ 事件未消费（探针 accepted=false）⇒ 焦点经默认链
 *          移出视图、当前项保持不变。
 *
 * @param self 目标视图指针。
 * @param enable true 启用（默认关闭，与 Qt 基类缺省一致——
 *        qabstractitemview.cpp:64 构造置 false；Qt 的 QTableView 构造另置
 *        true，qtableview.cpp:591）。
 * @return 无返回值。
 *
 * @note 缺省 false ⇒ Tab/Backtab 行为零变化：视图不改当前项、事件接受态与
 *        开启前一致 ⇒ 窗口级焦点链的判定逐事件相同。
 * @note 端到端边界（勿读成「与 Qt 完全一致」）：框架的 Tab 端到端路径由
 *        XWidget.c:6220 的「事件未被接受」闸决定，而框架事件缺省已接受
 *        （XEvent.c:78）⇒ 视图不碰事件状态时焦点链在端到端不触发；
 *        Qt 侧 QWidget::event **先**走 focusNextPrevChild
 *        （qwidget.cpp:8992-9003），tabKeyNavigation 关闭时 Tab 直接把
 *        焦点交给下一控件。该差异属 XWidget 域既有行为，本域未改。
 */
void XAbstractItemView_setTabKeyNavigation(XAbstractItemView* self,
                                           bool enable);
/**
 * @brief 查询 Tab 键焦点导航。
 * @param self 目标视图指针。
 * @return 启用返回 true。
 */
bool XAbstractItemView_tabKeyNavigation(const XAbstractItemView* self);

/* ==================== 外观属性 ==================== */

/** @brief 设置交替行色。 @param self 目标视图指针。 @param enable true 启用。 @return 无返回值。 */
void XAbstractItemView_setAlternatingRowColors(XAbstractItemView* self,
                                               bool enable);
/** @brief 查询交替行色。 @param self 目标视图指针。 @return 启用返回 true。 */
bool XAbstractItemView_alternatingRowColors(const XAbstractItemView* self);
/** @brief 设置自动滚动。 @param self 目标视图指针。 @param enable true 启用。 @return 无返回值。 */
void XAbstractItemView_setAutoScroll(XAbstractItemView* self, bool enable);
/** @brief 查询自动滚动。 @param self 目标视图指针。 @return 启用返回 true。 */
bool XAbstractItemView_hasAutoScroll(const XAbstractItemView* self);
/**
 * @brief 设置自动滚动判定边距（对标 setAutoScrollMargin）。
 *
 *        拖动/拖放进入距视口边缘 margin 像素内时触发自动滚动。
 *
 * @param self 目标视图指针。
 * @param margin 边距（像素；默认 16，与 Qt 一致）。
 * @return 无返回值。
 *
 * @note 自动滚动**已实现**：dragMoveEvent 末尾按 shouldAutoScroll 起/停定时器
 *       （逐条目 150ms / 逐像素 50ms，对标 Qt startAutoScroll）。本 setter
 *       改的就是那个判定用的边距。
 */
void XAbstractItemView_setAutoScrollMargin(XAbstractItemView* self,
                                           int margin);
/**
 * @brief 查询自动滚动判定边距。
 * @param self 目标视图指针。
 * @return 边距（像素）。
 */
int XAbstractItemView_autoScrollMargin(const XAbstractItemView* self);
/**
 * @brief 设置文本省略模式（对标 setTextElideMode）。
 * @param self 目标视图指针。
 * @param mode XAbstractItemViewTextElideMode 枚举（默认 ElideRight，与 Qt 一致）。
 * @return 无返回值。
 *
 * @note 省略号绘制由派生视图/委托在绘制条目时读取该值生效。
 */
void XAbstractItemView_setTextElideMode(XAbstractItemView* self, int mode);
/**
 * @brief 查询文本省略模式。
 * @param self 目标视图指针。
 * @return XAbstractItemViewTextElideMode 枚举。
 */
int XAbstractItemView_textElideMode(const XAbstractItemView* self);

/* ==================== 文本省略（对齐 elidedText 消费） ==================== */

/**
 * @brief 按当前 `textElideMode` 省略文本（对齐 Qt 委托绘制前的
 *        `fontMetrics.elidedText(text, opt.textElideMode, width)`）。
 *
 * @param self    目标视图；可为 NULL。
 * @param buf     调用方提供的输出缓冲（承载省略结果）；不能为 NULL。
 * @param bufCap  buf 容量（字节，含结尾 NUL）。
 * @param text    原文（UTF-8）；NULL 或空串按空串处理，不转移所有权。
 * @param maxW    可用宽度（像素）。
 * @param font    测量字体；可为 NULL（用缺省字体）。
 * @return 省略后的文本指针：宽度足够时**原样返回 text**（不写入 buf），
 *         否则返回 buf。调用方不得释放返回值。
 * @note  模式语义对齐 `Qt::TextElideMode`：ElideLeft(0) 省略头部、
 *        ElideRight(1) 省略尾部、ElideMiddle(2) 省略中段、
 *        ElideNone(3) 直接截断不加省略号。
 *        与 `XCommonStyle_elideText` 的 mode 编号**已统一**（均为
 *        `Qt::TextElideMode` 数值，2026-11-03 合并，全库只剩这一套）。
 * @note  `font` 为 NULL 时不做省略（无法测量），返回原 `text`；本函数
 *        不取得 `font` 所有权。
 */
const char* XAbstractItemView_elidedText(const XAbstractItemView* self,
                                          char* buf, int bufCap,
                                          const char* text, int maxW,
                                          const XFont* font);

/* ==================== 滚动步进同步（对齐 QAbstractItemView 滚动模式） ====================
 * 注：边缘自动滚动族（shouldAutoScroll/startAutoScroll/stopAutoScroll/
 * doAutoScroll/updateAutoScrollPointer）在 Qt 对应为
 * QAbstractItemViewPrivate 私有实现，2026-11-13（P2-07~11）已收窄为
 * XAbstractItemView.c 内 static，不再对外声明。 */

/**
 * @brief \u6309\u5f53\u524d\u6eda\u52a8\u6a21\u5f0f\u628a\u6761\u76ee\u5c3a\u5bf8\u540c\u6b65\u5230\u6eda\u52a8\u6761\u7684 singleStep\u3002
 *
 * @param self \u76ee\u6807\u89c6\u56fe\uff1b\u4f20\u5165 NULL \u65f6\u51fd\u6570\u4e0d\u6267\u884c\u4efb\u4f55\u64cd\u4f5c\u3002
 * @return \u65e0\u3002
 * @note  \u5bf9\u9f50 Qt\uff1a`ScrollPerItem` \u65f6 singleStep = \u6761\u76ee\u5b9e\u9645\u9ad8/\u5bbd\uff08\u50cf\u7d20\uff09\uff0c
 *        \u6eda\u8f6e/\u7bad\u5934\u9010\u6761\u76ee\u8df3\uff08qabstractslider.cpp:932-937 \u7684
 *        `itemviewChangeSingleStep`\uff09\uff1b`ScrollPerPixel` \u65f6 singleStep = 1\u3002
 *        **\u6eda\u52a8\u6761\u8303\u56f4\u59cb\u7ec8\u4ee5\u50cf\u7d20\u8ba1**\uff08Qt \u540c\uff09\uff0c\u6a21\u5f0f\u53ea\u5f71\u54cd\u6b65\u8fdb\u91cf\u3002
 * @note  \u5e42\u7b49\uff1a\u53ef\u5728\u5e03\u5c40\u53d8\u66f4\uff08\u884c\u9ad8/\u5217\u5bbd\u53d8\u5316\uff09\u540e\u53cd\u590d\u8c03\u7528\u3002
 */
void XAbstractItemView_syncScrollSteps(XAbstractItemView* self);

/**
 * @brief 设置垂直滚动模式（对标 setVerticalScrollMode）。
 * @param self 目标视图指针。
 * @param mode XAbstractItemViewScrollMode 枚举（默认 ScrollPerItem，与 Qt 一致）。
 * @return 无返回值。
 *
 * @note 派生视图实现滚动时应按该模式选择条目步进或像素平滑滚动。
 */
void XAbstractItemView_setVerticalScrollMode(XAbstractItemView* self,
                                             int mode);
/**
 * @brief 查询垂直滚动模式。
 * @param self 目标视图指针。
 * @return XAbstractItemViewScrollMode 枚举。
 */
int XAbstractItemView_verticalScrollMode(const XAbstractItemView* self);
/**
 * @brief 设置水平滚动模式（对标 setHorizontalScrollMode）。
 * @param self 目标视图指针。
 * @param mode XAbstractItemViewScrollMode 枚举（默认 ScrollPerItem，与 Qt 一致）。
 * @return 无返回值。
 *
 * @note 派生视图实现滚动时应按该模式选择条目步进或像素平滑滚动。
 */
void XAbstractItemView_setHorizontalScrollMode(XAbstractItemView* self,
                                               int mode);
/**
 * @brief 查询水平滚动模式。
 * @param self 目标视图指针。
 * @return XAbstractItemViewScrollMode 枚举。
 */
int XAbstractItemView_horizontalScrollMode(const XAbstractItemView* self);
/**
 * @brief 恢复垂直滚动模式缺省值（对标 resetVerticalScrollMode()）。
 *
 *        〔L4596〕Qt 经样式 hint 取缺省（qabstractitemview.cpp:1319-1324，
 *        :1321 `style()->styleHint(SH_ItemView_ScrollMode)`；构造缺省同源
 *        :119-120）后按新模式重算滚动条步进；本函数同构：经
 *        XWidget_style 当前样式取 SH_ItemView_ScrollMode（XCommonStyle
 *        显式 case / 未实现样式回 0 == ScrollPerItem），守卫**比 hint
 *        值**（非写死 ScrollPerItem——自定样式覆写 hint 时缺省随样式）。
 *
 * @param self 目标视图指针。
 * @return 无返回值（模式变化时请求一次重绘）。
 */
void XAbstractItemView_resetVerticalScrollMode(XAbstractItemView* self);
/**
 * @brief 恢复水平滚动模式缺省值（对标 resetHorizontalScrollMode()）。
 *
 *        语义同 XAbstractItemView_resetVerticalScrollMode（同一
 *        SH_ItemView_ScrollMode 提示，Qt :1356-1361；守卫比 hint 值）。
 *
 * @param self 目标视图指针。
 * @return 无返回值（模式变化时请求一次重绘）。
 */
void XAbstractItemView_resetHorizontalScrollMode(XAbstractItemView* self);

/* ==================== 拖放属性（对标 QAbstractItemView） ==================== */

/**
 * @brief 设置是否允许拖出条目（对标 setDragEnabled）。
 * @param self 目标视图指针。
 * @param enable true 允许拖出（默认 false，与 Qt 一致）。
 * @return 无返回值。
 *
 * @note 拖放本体（dragEnterEvent/dragMoveEvent/dropEvent 与拖放状态机）由
 *       §B6 视图侧事件处理承接（对标 Qt 6.8 qabstractitemview.cpp）：
 *       本开关门控"拖出"，与拖"入"无关（拖入由 acceptDrops 与
 *       dragDropMode 联动决定）。数据编码（mimeData）与写入模型
 *       （dropMimeData）属 §B2 模型侧契约。
 */
void XAbstractItemView_setDragEnabled(XAbstractItemView* self, bool enable);
/**
 * @brief 查询是否允许拖出条目。
 * @param self 目标视图指针。
 * @return 允许返回 true。
 */
bool XAbstractItemView_dragEnabled(const XAbstractItemView* self);
/**
 * @brief 设置拖放模式（对标 setDragDropMode）。
 * @param self 目标视图指针。
 * @param mode XAbstractItemViewDragDropMode 枚举（默认 NoDragDrop，与 Qt 一致）。
 * @return 无返回值。
 *
 * @note 设置 DragOnly/DropOnly/DragDrop/InternalMove 会联动 setDragEnabled
 *       与 acceptDrops（对标 Qt 6.8 setDragDropMode：DragOnly/DragDrop/
 *       InternalMove 开启拖出、DropOnly/DragDrop/InternalMove 接受拖入；
 *       视图侧 dragEnter/Move/Leave/Drop 事件处理随之生效）。拖放数据编
 *       码（mimeData）与写入模型（dropMimeData）属 §B2 模型侧契约。
 */
void XAbstractItemView_setDragDropMode(XAbstractItemView* self, int mode);
/**
 * @brief 查询拖放模式。
 * @param self 目标视图指针。
 * @return XAbstractItemViewDragDropMode 枚举。
 */
int XAbstractItemView_dragDropMode(const XAbstractItemView* self);
/**
 * @brief 设置拖放覆盖模式（对标 setDragDropOverwriteMode）。
 *
 *        true=放下时覆盖既有条目数据；false=作为新条目插入。
 *        Qt 基类默认 false，QTableView 子类为 true。
 *
 * @param self 目标视图指针。
 * @param overwrite 覆盖模式（默认 false，与 Qt 基类一致）。
 * @return 无返回值。
 *
 * @note 放下时是否覆盖既有条目（QTableView 子类默认 true、QAbstractItemView
 *       基类默认 false）。写模型逻辑（dropMimeData 解码插入/覆盖）属 §B2
 *       模型侧契约；本开关经 dragMove/drop 事件读取生效。
 */
void XAbstractItemView_setDragDropOverwriteMode(XAbstractItemView* self,
                                                bool overwrite);
/**
 * @brief 查询拖放覆盖模式。
 * @param self 目标视图指针。
 * @return 覆盖模式返回 true。
 */
bool XAbstractItemView_dragDropOverwriteMode(const XAbstractItemView* self);
/**
 * @brief 设置默认拖放动作（对标 setDefaultDropAction）。
 * @param self 目标视图指针。
 * @param action 动作位值；数值对齐 Qt::DropAction / XDropAction
 *               （0=IgnoreAction、1=CopyAction、2=MoveAction、4=LinkAction；
 *               默认 0=IgnoreAction，与 Qt 一致）。
 * @return 无返回值。
 *
 * @note 默认拖放动作的协商（drop 事件按 defaultDropAction 与
 *       possibleActions/supportedDropActions 选 Copy/Move/Link）由 §B6 视图
 *       侧 dropEvent 承接（对标 Qt 6.8 QAbstractItemView::dropEvent 的
 *       action 推导）。
 */
void XAbstractItemView_setDefaultDropAction(XAbstractItemView* self,
                                            int action);
/**
 * @brief 查询默认拖放动作。
 * @param self 目标视图指针。
 * @return 动作位值（数值对齐 Qt::DropAction）。
 */
int XAbstractItemView_defaultDropAction(const XAbstractItemView* self);
/**
 * @brief 设置是否显示拖放指示器（对标 setDropIndicatorShown）。
 * @param self 目标视图指针。
 * @param enable true 显示（默认 true，与 Qt 一致）。
 * @return 无返回值。
 *
 * @note **本开关已真实生效**（不是承载态）：dragMoveEvent 读它决定是否
 *       写指示线矩形（对标 qabstractitemview.cpp:2074
 *       `if (index.isValid() && d->showDropIndicator)`）；绘制侧由
 *       XAbstractItemView_drawDropIndicator 同一开关门控
 *       （qabstractitemview_p.h:166-167 paintDropIndicator 首两条件）。
 *       XTableView / XTreeView / XListView 的 paintEvent 末尾均已接线
 *       （2026-11-20 B20：三视图统一走基类助手，不再各写一份）。
 */
void XAbstractItemView_setDropIndicatorShown(XAbstractItemView* self,
                                             bool enable);
/**
 * @brief 查询是否显示拖放指示器。
 * @param self 目标视图指针。
 * @return 显示返回 true。
 */
bool XAbstractItemView_showDropIndicator(const XAbstractItemView* self);

/* ==================== 拖放状态机与指示线（§B6 视图侧） ==================== */

/**
 * @brief 查询视图拖放状态机（对标 QAbstractItemView::state）。
 * @param self 目标视图指针。
 * @return XAbstractItemViewDragState 枚举（NoState/DraggingState/
 *         DragSelectingState）。
 */
int XAbstractItemView_state(const XAbstractItemView* self);

/**
 * @brief 查询拖放指示线位置（对标 QAbstractItemView::dropIndicatorPosition）。
 * @param self 目标视图指针。
 * @return XAbstractItemViewDropIndicatorPosition 枚举（OnItem/AboveItem/
 *         BelowItem/OnViewport）。拖放不在视口内时为 OnViewport。
 */
int XAbstractItemView_dropIndicatorPosition(const XAbstractItemView* self);

/**
 * @brief 查询拖放指示线矩形（对标 QAbstractItemViewPrivate::dropIndicatorRect）。
 * @details 指示线矩形由视图自身按当前拖放落点几何计算并缓存（对标 Qt 的
 *          dropIndicatorRect）；无有效指示线（m_hasDropRect==false）时
 *          输出矩形清零。绘制消费点是 XAbstractItemView_drawDropIndicator
 *          （三个派生视图 paintEvent 末尾调用）。
 * @param self 目标视图指针。
 * @param outX 输出矩形 X（可空）。
 * @param outY 输出矩形 Y（可空）。
 * @param outW 输出矩形宽（可空）。
 * @param outH 输出矩形高（可空）。
 * @return 持有有效指示线矩形返回 true（此时 out* 为有效几何）；
 *         否则返回 false（out* 清零），等价于 Qt 的 dropIndicatorRect.isNull()。
 */
bool XAbstractItemView_dropIndicatorRect(const XAbstractItemView* self,
                                         int* outX, int* outY,
                                         int* outW, int* outH);

#if XWINDOWEVENT_ON
/**
 * @brief InternalMove 同父行重排尝试（对标 QTableView::dropEvent /
 *        QListView::dropEvent 的 moveRows 分支，qtableview.cpp:3107-3174 /
 *        qlistview.cpp:891-944）。
 *
 *        Qt 的 moveRows 重排**不在** QAbstractItemView::dropEvent，而在
 *        QTableView/QListView 两个子类 dropEvent：源为自身且
 *        （dropAction==Move || dragDropMode==InternalMove）、非覆盖模式、
 *        落点为「条目之间」（Above/Below，parent 无效）时，按选中行逐行
 *        调 `model()->moveRow(...)`（失败回落基类 dropMimeData 插入路径）。
 *        本库无「拖源视图」标识（XDropEvent.source 恒填接收窗口）⇒ 以
 *        `dragDropMode==InternalMove` 作自身源代理（与 §B6 段注① 同口径）。
 *
 *        视图侧只做**判定 + 调用**：移动经 XAbstractItemModel_moveRows
 *        （本库 move 族**尚非虚槽**，模型侧重载能力归模型域处理；基类
 *        内存模型已实现）。模型 move 不可用（返回 false/不支持 Move 动作）
 *        ⇒ 返回 false，调用方回落基类 dropEvent 的 dropMimeData 插入路径。
 *
 * @param self  目标视图（借用）。
 * @param event 落点事件（借用；读位置/动作/possibleActions）。
 * @return 真发生移动并已接受事件返回 true；不满足条件返回 false
 *         （不改事件接受态）。
 * @note 调用方典型形态：派生视图 dropEvent 覆写里先调本入口，false 再
 *       链回 `XClass_Parent(XAbstractItemView, EXWidget_DropEvent, …)`。
 */
bool XAbstractItemView_tryInternalMoveReorder(XAbstractItemView* self,
                                              XDropEvent* event);
#endif /* XWINDOWEVENT_ON */

/**
 * @brief 绘制拖放指示器（对标 QAbstractItemViewPrivate::paintDropIndicator，
 *        qabstractitemview_p.h:164-177；形状对标 QCommonStyle 的
 *        `PE_IndicatorItemViewItemDrop`，qcommonstyle.cpp:698-704）。
 * @details **门禁与 Qt 逐条同构**：`showDropIndicator`（同
 *          qabstractitemview_p.h:166 首条件）&& 视图状态机为 DraggingState
 *          （同 :166 的 state 判定）&& 持有非空指示矩形（:167
 *          `!dropIndicatorRect.isNull()`；
 *          QRect 仅 W/H 双零算空 ⇒ Above/Below 的 H==0、W>0 仍要画线）。
 *          光标 ForbiddenCursor 分支本框架无承载，省略（同既有视图注释）。
 *
 *          **形状只由矩形决定**（QCommonStyle 原文不看 position）：H==0 画
 *          1px 横线 `topLeft→topRight`（x..x+W-1），否则画 1px 矩形框
 *          （四边 x/y/x+W/y+H，与 QPainter::drawRect(QRect) 一致）。位置语义
 *          由 dragMoveEvent 写入的矩形承载：
 *          - AboveItem：矩形 Y = visualRect.top() ⇒ 条目上缘横线；
 *          - BelowItem：Qt 矩形 Y = visualRect.bottom()；本库 dropOn 缓存
 *            `visualRect.y + height`（插入位），绘制时回退 1px 与 Qt 的
 *            bottom() 逐像素同构；
 *          - OnItem：条目矩形 ⇒ 边框；
 *          - OnViewport：Qt 在 dragMoveEvent 置 `dropIndicatorRect = QRect()`
 *            （qabstractitemview.cpp:2106-2113）⇒ 无矩形、零绘制
 *            （**不是**画视口缘线；本机 Qt 6.8.0 探针已证视口空白落点
 *            整幅 grab 无指示器墨水）。
 *
 * @note 颜色取调色板 WindowText（Qt 原语沿用当前画笔，缺省黑；本库显式
 *       取板色以适配双主题）。**已登记样式差异**：
 *       `XStylePE_IndicatorItemViewItemDrop` 枚举存在
 *       （XStyleOption.h:134）但 XCommonStyle 未实现该分支，故本助手直接
 *       用 XPainter 画与 QCommonStyle 相同的形状，不经样式引擎；语义
 *       （1px 线/框）与 Qt 探针一致。
 * @param self 目标视图指针（借用）。
 * @param painter 已 begin 的绘制器（借用；不改其变换/裁剪）。
 * @return 无返回值。
 */
void XAbstractItemView_drawDropIndicator(XAbstractItemView* self,
                                         XPainter* painter);

/**
 * @brief      查询视图侧读到的**拖入**动作（转发模型虚槽
 *             `XAbstractItemModel_supportedDropActions_base`；无模型回退
 *             Copy）。
 * @details    ⚠ 这**不是** Qt 的 `QAbstractItemView::supportedDropActions`
 *             ——Qt 的 QAbstractItemView **没有**该成员（`supportedDropActions`
 *             属于 QAbstractItemModel，见 qabstractitemmodel.h:298，Qt 侧
 *             即 virtual）；视图侧只在 dropOn 里读
 *             `model->supportedDropActions()`（qabstractitemview.cpp:2230）。
 *             本入口把那次读取包成内联查询，供测试观测。
 *             2026-11-15 B6R 返工③：模型侧已提为虚槽（分派入口 _base），
 *             派生模型重载后本访问器同步生效。
 * @param      self 目标视图；可为 NULL（返回 CopyAction）。
 * @return     XDropAction 位掩码（单一/组合均可能，模型侧决定）。
 */
int XAbstractItemView_supportedDropActions(const XAbstractItemView* self);

/**
 * @brief      查询视图支持的**拖出**动作（对标 startDrag 实参
 *             `model->supportedDragActions()`，qabstractitemview.cpp:4768）。
 * @details    有模型时取 `XAbstractItemModel_supportedDragActions_base`
 *             （模型缺省 = supportedDropActions，qabstractitemmodel.cpp:
 *             2267-2269；虚槽分派，同上 2026-11-15 B6R 返工③），无模型
 *             回退 CopyAction。
 * @param      self 目标视图；可为 NULL（返回 CopyAction）。
 * @return     XDropAction 位掩码。
 */
int XAbstractItemView_supportedDragActions(const XAbstractItemView* self);

#if XWINDOWEVENT_ON
/**
 * @brief 起始拖出收口（对标 QAbstractItemView::startDrag，
 *        qabstractitemview.h:269 protected 纯虚；Qt 缺省实现
 *        qabstractitemview.cpp:3856-3888 / 调用点 :4762-4773）。
 *
 *        按虚槽 `EXAbstractItemView_StartDrag` 分派；缺省实现 = 原文件内
 *        static `xaiv_startDrag` 的完整流程（仅 ItemIsDragEnabled 的选中
 *        索引 → 模型 mimeData → InternalMove 剥 CopyAction →
 *        XPlatformDrag_exec → exec==Moved 且非 InternalMove 时
 *        clearOrRemove → 指示线复位）。mouseMoveEvent 的拖出判定在越过
 *        `XApplication_startDragDistance` 后调本入口。
 *
 * @param self 目标视图指针。
 * @param supportedActions 允许的拖出动作位掩码（XDropAction；调用点取
 *        `XAbstractItemView_supportedDragActions`，同 Qt
 *        `model->supportedDragActions()`，qabstractitemview.cpp:4768）。
 * @return 无返回值。
 *
 * @note 〔2026-11-25 G1b 提槽〕此前拖出逻辑**内联/文件内 static**、派生
 *       视图无法定制拖取数据（Qt 里 QListWidget/QTableWidget/QTreeWidget
 *       都覆写 startDrag 按自身条目生成 QMimeData）。派生覆写用
 *       `XClass_Parent(XAbstractItemView, EXAbstractItemView_StartDrag,
 *       void (*)(XAbstractItemView*, int))` 回落基类拖出。
 *       本入口随 XWINDOWEVENT_ON 裁剪（出站拖放引擎/拖放事件类型同开关）。
 */
void XAbstractItemView_startDrag(XAbstractItemView* self,
                                 int supportedActions);
#endif /* XWINDOWEVENT_ON */

/* ==================== MIME 载荷条目输出槽（对标 Qt 6.8
   QListWidget::items(QMimeData*) / QTableWidget::items(QMimeData*)：
   两者恒返回空列表，本段只保留签名输出槽类型） ==================== */

#if XMIMEDATA_ON

/**
 * @brief      MIME 载荷里的**条目候选输出槽**（对标 Qt 6.8
 *             `QListWidget::items` / `QTableWidget::items` 的返回元素类型）。
 * @details    Qt 的返回元素是**条目对象指针**（QListWidgetItem* /
 *             QTableWidgetItem*），且这两个入口因内部私有 MIME 子类
 *             （`QListWidgetMimeData` / `QTableWidgetMimeData`）在全树
 *             从不实例化而**恒返回空列表**（qlistwidget.cpp:1871-1877、
 *             qtablewidget.cpp:2674-2680）。本框架按该真语义对齐：
 *             `XListWidget_items` / `XTableWidget_items` **恒返回 0**，
 *             本结构体仅作为这两个入口的**签名输出槽类型**保留
 *             （入口会把 out[0..maxCount) 预清零，保证调用方按统一契约
 *             逐槽释放）。
 * @note       没有解码器：不要期待本结构体被填入载荷内容——条目内容请走
 *             视图自己的取用入口（`XListWidget_item` /
 *             `XTableWidget_item`）。
 */
typedef struct XMimeItemEntry
{
    int      m_row;      /**< 行坐标槽（恒 0：入口预清零）。 */
    int      m_column;   /**< 列坐标槽（恒 0：入口预清零）。 */
    XString* m_text;     /**< 文本槽（恒 NULL：入口预清零；若被填入，
                             **新建副本**，调用方逐个 `XClassDelete`）。 */
} XMimeItemEntry;

#endif /* XMIMEDATA_ON */

/* ==================== 尺寸提示（对标 QAbstractItemView） ==================== */

/**
 * @brief 计算列尺寸提示：遍历该列全部行，返回各条目**生效委托** sizeHint
 *        的最大宽度（对标 QAbstractItemView::sizeHintForColumn，
 *        qabstractitemview.cpp:3208-3228）。
 * @param self 目标视图指针。
 * @param column 列号。
 * @return 最大委托宽；视图为空、无模型或列号越界返回 -1（同 Qt）；
 *         列有效但模型 0 行时返回 0（Qt 循环不执行 ⇒ width 初值 0）。
 *
 * @note **[2026-11-22 Qt 对齐] 不再基于 visualRect 网格几何**，而是逐行
 *       解析生效委托并调 `XItemDelegate_sizeHint_base` 取最大宽：行级 →
 *       列级 → 视图 itemDelegate → 内建默认委托（
 *       XAbstractItemView_resolveDelegate，同 Qt QAbstractItemViewPrivate::
 *       delegateForIndex 的三级回落）。选项经
 *       XAbstractItemView_initViewItemOption_base 构造（iconSize/对齐/省略
 *       模式等，同 Qt `initViewItemOption`），字体取视图字体（同 Qt
 *       `option->font = font()`）。有打开的编辑器时按 Qt 原文计入
 *       `editor->sizeHint().width()`（与行方向的 `editor->height()` 口径
 *       不同）；本库只有临时编辑会话持有真控件，持久编辑器仅有打开标记。
 *       基类**无采样/上限**（precision 是 Qt QTableView 覆写口径，
 *       本项目 XTableView_resizeColumnToContents 自带上限，不经本入口）。
 *        **本入口按虚槽 `EXAbstractItemView_SizeHintForColumn` 分派**：
 *       派生视图可覆写槽改写测算口径。
 */
int XAbstractItemView_sizeHintForColumn(const XAbstractItemView* self,
                                        int column);
/**
 * @brief 计算行尺寸提示：遍历该行全部列，返回各条目**生效委托** sizeHint
 *        的最大高度（对标 sizeHintForRow(int)，qabstractitemview.cpp:
 *        3177-3198）。
 * @param self 目标视图指针。
 * @param row 行号。
 * @return 最大委托高；视图为空、无模型或行号越界返回 -1（同 Qt）；
 *         行有效但模型 0 列时返回 0（Qt 循环不执行 ⇒ height 初值 0）。
 *
 * @note **[2026-11-22 Qt 对齐] 不再基于 visualRect 网格几何**，测算口径
 *       与 sizeHintForColumn 同源（逐格生效委托 sizeHint 取最大）；编辑器
 *       分支按 Qt 原文取**实际高** `editor->height()`。派生视图可覆写虚槽
 *       `EXAbstractItemView_SizeHintForRow`。
 */
int XAbstractItemView_sizeHintForRow(const XAbstractItemView* self, int row);
/**
 * @brief 单元格尺寸提示：返回该条目**生效委托**建议的宽高
 *        （对标 sizeHintForIndex(const QModelIndex&)，
 *        qabstractitemview.cpp:3150-3158）。
 *
 *        Qt 返回 QSize；本库以双 int 输出（项目惯例，宽/高分离承载）。
 *
 * @param self 目标视图指针。
 * @param row 行号。
 * @param column 列号。
 * @param outWidth 输出建议宽（可空）。
 * @param outHeight 输出建议高（可空）。
 * @return 索引有效且解析到委托返回 true（输出委托 sizeHint，允许 0×0）；
 *         视图为空、无模型、行列号越界返回 false（输出置 0）。
 *         **false 对应 Qt 的无效 QSize()**，0 是本库双 int 出参的无效值惯例。
 *
 * @note **[2026-11-22 Qt 对齐]** 委托解析与 sizeHint 调用同 Qt：
 *       `delegate ? delegate->sizeHint(option, index) : QSize()`；选项经
 *       XAbstractItemView_initViewItemOption_base 构造（iconSize 等字段
 *       与 Qt initViewItemOption 同口径）。**不读 visualRect**。
 */
bool XAbstractItemView_sizeHintForIndex(const XAbstractItemView* self,
                                        int row, int column,
                                        int* outWidth, int* outHeight);

/* ==================== 滚动 ==================== */

/**
 * @brief 滚动到指定单元格并保证可见（对标 `virtual void scrollTo(const
 *        QModelIndex&, ScrollHint=EnsureVisible) = 0`，qabstractitemview.h:173）。
 *
 *        **本入口按虚表槽 `EXAbstractItemView_ScrollTo` 分派**
 *        （〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法按
 *        自身几何决定滚动落点）。缺省槽实现 `VXAbstractItemView_scrollTo`
 *        = 基类口径：转 `scrollToHint(..., EnsureVisible)`。
 *
 *        基类实现：经垂直/水平滚动条按 visualRect 像素几何滚动；目标在
 *        可视区上方（IndexAbove）时对齐视口顶端，在下方（IndexBelow）时
 *        对齐视口底端。无滚动条或条目无效时为空操作。
 *
 * @param self 目标视图指针。
 * @param row 行号（<0 忽略）。
 * @param column 列号（<0 忽略）。
 * @return 无返回值。
 *
 * @note 滚动范围依赖内容尺寸（setContentSize）由派生视图/调用方维护；
 *       ScrollPerItem/ScrollPerPixel 模式差异仍为状态承载（本实现按像素）。
 *
 *       派生视图覆写时应先 `XClass_Parent(XAbstractItemView,
 *       EXAbstractItemView_ScrollTo, void(*)(XAbstractItemView*, int,
 *       int))(self, row, column);` 调基类，再补自己的几何落点。
 */
void XAbstractItemView_scrollTo(XAbstractItemView* self, int row, int column);
/**
 * @brief 按提示定位滚动到指定单元格（对标 scrollTo(index, hint) 完整形态）。
 * @param self 目标视图指针。
 * @param row 行号（<0 忽略）。
 * @param column 列号（<0 忽略）。
 * @param hint XAbstractItemViewScrollHint 枚举（EnsureVisible/PositionAtTop/
 *             PositionAtBottom/PositionAtCenter）。
 * @return 无返回值。
 */
void XAbstractItemView_scrollToHint(XAbstractItemView* self, int row,
                                    int column, int hint);
/**
 * @brief 滚动到顶部（对标 scrollToTop()）。
 *
 *        将垂直滚动条 value 置为 minimum（setValue 内部收敛进
 *        [minimum, maximum]）；无垂直滚动条时为空操作。
 *
 * @param self 目标视图指针。
 * @return 无返回值。
 */
void XAbstractItemView_scrollToTop(XAbstractItemView* self);
/**
 * @brief 滚动到底部（对标 scrollToBottom()）。
 *
 *        将垂直滚动条 value 置为 maximum；无垂直滚动条时为空操作。
 *
 * @param self 目标视图指针。
 * @return 无返回值。
 */
void XAbstractItemView_scrollToBottom(XAbstractItemView* self);
/**
 * @brief 垂直滚动条值变化收口（对标 QAbstractItemView::
 *        verticalScrollbarValueChanged，qabstractitemview.h:228 protected
 *        virtual；Qt 实现 qabstractitemview.cpp:2890）。
 *
 *        语义（对齐 Qt）：**恰在滚到底**（value == 滚动条 maximum）且模型
 *        对根索引 `canFetchMore` 为真时取一次 `fetchMore`，随后重算布局与
 *        持久编辑器几何；任何滚动值变化都先重摆一次持久编辑器几何
 *        （qabstractitemview.cpp:2890-2895 原文只含取数分支，编辑器重摆
 *        是本库把 Qt 结构信号处理器里的 updateEditorGeometries 并到本收口，
 *        见下 @note）。
 *
 * @param self 目标视图指针。
 * @param value 滚动条新值（信号载荷；<0 视为未知，改读滚动条当前值）。
 * @return 无返回值。
 *
 * @note 〔2026-11-25 A1 提槽〕此前只有一个文件内 static 信号槽
 *       （`xaiv_vScrollValueChangedSlot`）、派生视图无法覆写。现本入口为
 *       唯一公开分派点（按虚槽 `EXAbstractItemView_VerticalScrollbarValueChanged`）；
 *       信号连接仍由 `xaiv_vScrollValueChangedSlot` 解码载荷后转调本入口
 *       （该 static 槽保留，只做 `XVarList` 首参 int 解码 + 空判）。
 *       对象未绑虚表时回落原实现
 *       （`VXAbstractItemView_verticalScrollbarValueChanged`）。
 *       派生视图覆写槽后用 `XClass_Parent(XAbstractItemView,
 *       EXAbstractItemView_VerticalScrollbarValueChanged,
 *       void (*)(XAbstractItemView*, int))` 回落基类判定。
 */
void XAbstractItemView_verticalScrollbarValueChanged(XAbstractItemView* self,
                                                     int value);
/**
 * @brief 水平滚动条值变化收口（对标 QAbstractItemView::
 *        horizontalScrollbarValueChanged，qabstractitemview.h:229 protected
 *        virtual；Qt 实现 qabstractitemview.cpp:2903-2910）。
 *
 *        语义（对齐 Qt 水平侧）：**恰在滚到最右**（value == 水平滚动条
 *        maximum）且模型对根索引 `canFetchMore` 为真时取一次 `fetchMore`，
 *        随后重算布局与持久编辑器几何；任何水平滚动值变化都先重摆一次
 *        持久编辑器几何（与垂直侧对称的库内适配，见垂直入口 @note）。
 *
 * @param self 目标视图指针。
 * @param value 滚动条新值（信号载荷；<0 视为未知，改读滚动条当前值）。
 * @return 无返回值。
 *
 * @note 〔2026-11-25 G1a③ 提槽〕此前**水平侧连实现与接线都没有**。
 *       现本入口为唯一公开分派点（按虚槽
 *       `EXAbstractItemView_HorizontalScrollbarValueChanged`）；水平滚动条
 *       `valueChanged` 信号由 `xaiv_hScrollValueChangedSlot` 解码载荷后
 *       转调本入口。对象未绑虚表时回落
 *       `VXAbstractItemView_horizontalScrollbarValueChanged`。
 *       派生视图覆写槽后用 `XClass_Parent(XAbstractItemView,
 *       EXAbstractItemView_HorizontalScrollbarValueChanged,
 *       void (*)(XAbstractItemView*, int))` 回落基类判定。
 */
void XAbstractItemView_horizontalScrollbarValueChanged(XAbstractItemView* self,
                                                       int value);
/**
 * @brief 垂直滚动条动作收口（对标 QAbstractItemView::
 *        verticalScrollbarAction，qabstractitemview.h:226 protected 虚槽；
 *        Qt 缺省 qabstractitemview.cpp:2916-2919 为**空实现**）。
 *
 *        按虚槽 `EXAbstractItemView_VerticalScrollbarAction` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView,
 *        EXAbstractItemView_VerticalScrollbarAction,
 *        void (*)(XAbstractItemView*, int))`。
 *
 *        调用来源 = 垂直滚动条的 `actionTriggered` 信号（Qt
 *        qabstractitemview.cpp:104-110 同款接线），action 为
 *        XAbstractSliderSliderAction 数值（同 QAbstractSlider::SliderAction）。
 *        **键盘 PageUp/PageDown 不经本入口**：Qt 的翻页键走
 *        moveCursor(MovePageUp/MovePageDown)+scrollTo（qabstractitemview.cpp:
 *        2415-2437），本库翻页键走 keyPressEvent 的行位移分支——两者同口径。
 *
 * @param self 目标视图指针。
 * @param action 滚动条动作码（XAbstractSliderSliderAction）。
 * @return 无返回值。
 */
void XAbstractItemView_verticalScrollbarAction_base(XAbstractItemView* self,
                                                    int action);
/**
 * @brief 水平滚动条动作收口（对标 QAbstractItemView::
 *        horizontalScrollbarAction，qabstractitemview.h:227；Qt 缺省
 *        qabstractitemview.cpp:2924-2927 为**空实现**）。
 *
 *        按虚槽 `EXAbstractItemView_HorizontalScrollbarAction` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView,
 *        EXAbstractItemView_HorizontalScrollbarAction,
 *        void (*)(XAbstractItemView*, int))`。调用来源 = 水平滚动条的
 *        actionTriggered 信号。键盘左右键/翻页键不接（同垂直槽理由）。
 *
 * @param self 目标视图指针。
 * @param action 滚动条动作码（XAbstractSliderSliderAction）。
 * @return 无返回值。
 */
void XAbstractItemView_horizontalScrollbarAction_base(XAbstractItemView* self,
                                                      int action);

/* ==================== 模型与选择（对标 QAbstractItemView） ==================== */

/** @brief 读取数据模型。 @param self 目标视图指针。 @return 模型借用指针；未设置 NULL。 */
XAbstractItemModel* XAbstractItemView_model(const XAbstractItemView* self);
/**
 * @brief 设置数据模型（借用；视图重绘并同步选择模型维度）。
 *
 *        语义（对齐 Qt 6.8 QAbstractItemView::setModel）：**虚槽分派**
 *        （Qt 的 setModel 是虚函数，QTreeView 重载它清展开/隐藏状态；本
 *        库派生视图重载 EXAbstractItemView_SetModel，如 XTreeView）。
 *        本族对外唯一公开入口（2026-11-14 契约收口）：`_base` 只做
 *        空/虚表守卫 + 一次查槽分派，基类业务在本类挂表的 static
 *        VXAbstractItemView_setModel 承载；不再有同名无后缀公开入口，
 *        派生视图槽内回落基类口径用 XClass_Parent(XAbstractItemView,
 *        EXAbstractItemView_SetModel, void(*)(XAbstractItemView*,
 *        XAbstractItemModel*))。
 *        基类实现：同模型重复设置为空操作；换模型后**当前索引失效**
 *        （复位 (-1,-1)）且选择集合清空——旧 (row,col) 与旧选择均属旧
 *        模型（Qt 6.8.0 实测：setModel 后 currentIndex().row() == -1、
 *        selectedIndexes() 为空）。
 *        〔2026-12-03 Qt 6.8 对齐〕换模型即**新建并换挂选择模型**
 *        （qabstractitemview.cpp:759-768：`new QItemSelectionModel(d->model,
 *        this)` + `setSelectionModel(...)`）——旧选择模型**不删**（可能被
 *        多个视图共享，:700-712 文档），作为视图子对象/外部借用对象存活
 *        到视图析构；模型 destroyed → 新选择模型 deleteLater（:766-767，
 *        本库等价 `XObject_deleteLater`）。
 *
 * @param self 目标视图指针。
 * @param model 模型借用指针；可为 NULL（清空）。
 * @return 无返回值。
 */
void XAbstractItemView_setModel_base(XAbstractItemView* self,
                                     XAbstractItemModel* model);
/** @brief 读取选择模型。 @param self 目标视图指针。 @return 选择模型借用指针。 */
XItemSelectionModel* XAbstractItemView_selectionModel(
    const XAbstractItemView* self);
/**
 * @brief 设置选择模型（对标 `virtual void setSelectionModel(QItemSelectionModel*)`，
 *        qabstractitemview.cpp:790-828）。
 *
 *        **本入口按虚表槽 `EXAbstractItemView_SetSelectionModel` 分派**
 *        （〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ 派生视图无法在
 *        换选择模型时做自己的收口）。缺省槽实现
 *        `VXAbstractItemView_setSelectionModel` = 基类口径（〔2026-12-03
 *        Qt 6.8 对齐〕逐条对齐 Qt）：
 *          ① **非空门**：`Q_ASSERT(selectionModel)`（:793）⇒ NULL 为无效
 *             入参。本库按 :792 `###` 注释写明的意图（"if the given model
 *             is null, we should use the original selection model"）处理：
 *             **保持原选择模型不动**（不新建、不发回调）。旧实现「NULL ⇒
 *             懒创建新空模型」不是 Qt 语义，已作废。
 *          ② **模型门**：`selectionModel->model() != d->model` ⇒
 *             qWarning + return（:796-801）⇒ 状态零变化，**纯 no-op 拒收**。
 *             **未绑定模型（`model()==NULL`）同样拒收**（Qt 的选择模型恒带
 *             模型，nullptr 不等于 d->model）；2026-11-27 的「补绑接受」有界
 *             差异已作废。视图自身尚无模型时二者同为 NULL，按同一等式自然
 *             放行。
 *          ③ **所有权**：入参一律**借用**（:782-786 文档"it is up to the
 *             application to delete the old selection model"）；**换挂时视图
 *             不删旧模型**（:806-812）——自建缺省模型是视图的 QObject 子对象
 *             （init setParent，对齐 :759-762），随视图析构回收；外部借用
 *             的旧模型归调用方。旧实现「自建旧模型换挂即删」已作废。
 *          ④ 换连信号（:813-823）后按 Qt :824-826 回调
 *             `selectionChanged` / `currentChanged`。
 *
 *        派生视图覆写时应先 `XClass_Parent(XAbstractItemView,
 *        EXAbstractItemView_SetSelectionModel, void(*)(XAbstractItemView*,
 *        XItemSelectionModel*))(self, sel);` 调基类，再补自己的同步
 *        （对标 Qt：QTableView::setSelectionModel 覆写额外同步表头选择
 *        模型，qtableview.cpp:1318-1329；QTreeView 同 qtreeview.cpp:233-243）。
 *        收口后 `m_selectionModel` 恒非空（采纳新入参，或拒收/NULL 时保持
 *        原模型）⇒ 派生同步可无条件使用该指针。
 *
 * @param self 目标视图指针。
 * @param selectionModel 选择模型；NULL = 无效入参（保持原模型）。传入模型
 *        的所有权**归调用方**（视图不删）。
 * @return 无返回值。
 */
void XAbstractItemView_setSelectionModel(XAbstractItemView* self,
                                         XItemSelectionModel* selectionModel);
/**
 * @brief 清除全部选中（对标 clearSelection()）。
 *
 *        转发至选择模型的 clear；当前索引保持不变（同 Qt）。
 *
 * @param self 目标视图指针。
 * @return 无返回值（有选中变化时由选择模型发射 selectionChanged）。
 */
void XAbstractItemView_clearSelection(XAbstractItemView* self);
/**
 * @brief 全选（对标 selectAll()）。
 *
 *        语义（按模式分支，对标 QAbstractItemView::selectAll，
 *        qabstractitemview.cpp:1199-1217）：MultiSelection/
 *        ExtendedSelection 一次 ClearAndSelect 全选；NoSelection/
 *        SingleSelection **空操作直接返回**（:1214-1215
 *        `case SingleSelection: break;`——单选模式全选不选中任何项，
 *        含无当前项时不回落 (0,0)）；ContiguousSelection 全选。
 *        其余模式选中模型全部单元格（整行/整列行为下全选结果等同
 *        全网格）。
 *
 * @param self 目标视图指针。
 * @return 无返回值（由选择模型发射 selectionChanged）。
 *
 * @note 〔2026-11-25 G1a② 提槽〕本入口**按虚槽
 *       `EXAbstractItemView_SelectAll` 分派**（对标 Qt 的
 *       `virtual void selectAll()` public slot，qabstractitemview.h:208）。
 *       派生覆写用 `XClass_Parent(XAbstractItemView,
 *       EXAbstractItemView_SelectAll, void (*)(XAbstractItemView*))`
 *       回落基类按模式分支的全选语义。
 */
void XAbstractItemView_selectAll(XAbstractItemView* self);
/**
 * @brief 设置根索引（**根真消费**〔2026-11-28 view-root〕；对标 `virtual void
 *        setRootIndex(const QModelIndex&)`，qabstractitemview.h:206）。
 *
 *        **本入口按虚表槽 `EXAbstractItemView_SetRootIndex` 分派**。
 *        缺省槽实现 `VXAbstractItemView_setRootIndex` = Qt 缺省口径
 *        （qabstractitemview.cpp:1163-1183）：
 *        ① **模型归属校验**：row/col 均非负 = 传入有效索引 ⇒ 必须能解析成
 *           当前模型的根级索引（indexTree 命中根级节点，或坐标落在模型
 *           平铺网格内——覆盖无节点表的平铺模型），否则**拒收**（根保持
 *           不变；对标 Qt "index must be from the currently set model" 的
 *           return，不是只写日志）。无模型时任何非负坐标都拒收（Qt：
 *           index.model() != d->model==null）。任一坐标为负 = 无效索引
 *           （QModelIndex()）⇒ 归一 (-1,-1) 收下（Qt 同：无效索引恒收）。
 *        ② **存根** + **根变化重绑定**：换根即全量 doItemsLayout（虚槽
 *           分派 ⇒ 派生视图滚动范围/几何重算，等价 Qt 的
 *           doDelayedItemsLayout+updateGeometry）+ 当前索引/编辑器按
 *           新根有效行数收敛（命中/选择语义随之重算）。
 *
 *        派生视图覆写时应先 `XClass_Parent(XAbstractItemView,
 *        EXAbstractItemView_SetRootIndex, void(*)(XAbstractItemView*, int,
 *        int))(self, row, col);` 调基类，再补自己的转发（对标 Qt：
 *        QListView::setRootIndex 夹紧渲染列 + 清隐藏行，
 *        qlistview.cpp:655-662；QTableView::setRootIndex 转发表头，
 *        qtableview.cpp:1292-1302）。
 *
 * @param self 目标视图指针。
 * @param row 根行；-1=根（无效根）。
 * @param col 根列；-1=根（无效根）。
 * @return 无返回值。
 */
void XAbstractItemView_setRootIndex(XAbstractItemView* self, int row, int col);

/**
 * @brief 根下的有效行数（对标 Qt 视图内部的 `d->model->rowCount(d->root)`，
 *        qabstractitemview.cpp/qlistview.cpp:1147 等根消费点）。
 *
 *        〔2026-11-28 view-root〕根真消费的维度口径（派生视图枚举一律经它）：
 *        - 根无效（(-1,-1)）⇒ 模型顶层行数 m_rows（Qt rowCount(无效根)）；
 *        - 根有效 ⇒ 解析当前模型的根级索引：命中节点取
 *          `XAbstractItemModel_rowCountAt`（该根的子节点数）；未命中
 *          （平铺模型无节点表）⇒ **0**（Qt：平铺模型叶子 index 的
 *          rowCount=0 ⇒ 视图显示空——这就是 Qt 平面模型 setRootIndex 的
 *          等价语义）。
 *
 * @param self 目标视图；可为 NULL（返回 0）。
 * @return 根下有效行数；无模型返回 0。
 */
int XAbstractItemView_rootRowCount(const XAbstractItemView* self);

/**
 * @brief 根下的有效列数（对标 `d->model->columnCount(d->root)`）。
 *        口径同 XAbstractItemView_rootRowCount：根无效 ⇒ m_cols；根有效且
 *        命中节点 ⇒ `XAbstractItemModel_columnCountAt`；未命中 ⇒ 0。
 * @param self 目标视图；可为 NULL（返回 0）。
 * @return 根下有效列数；无模型返回 0。
 */
int XAbstractItemView_rootColumnCount(const XAbstractItemView* self);

/**
 * @brief 计算某个条目的选择命令（对标 QAbstractItemView::selectionCommand
 *        虚函数，qabstractitemview.h:265；虚槽 EXAbstractItemView_SelectionCommand）。
 * @details Qt 6.8.3 qabstractitemview.cpp:4140-4181 的缺省分派：
 *          - NoSelection ⇒ NoUpdate；
 *          - SingleSelection ⇒ ClearAndSelect | selectionBehaviorFlags；
 *          - MultiSelection ⇒ Toggle | selectionBehaviorFlags（无修饰键语义：
 *            逐次翻转）；
 *          - Extended ⇒ 无事件上下文时回落 QGuiApplication::keyboardModifiers
 *            （qabstractitemview.cpp:4233-4234 + :4326-4334）：Shift ⇒
 *            SelectCurrent、Ctrl ⇒ Toggle、否则 ClearAndSelect；
 *          - Contiguous ⇒ contiguousSelectionCommand（:4335-4355）：Shift/Ctrl
 *            都落 SelectCurrent（Ctrl 在连续选择模式下不翻转）、否则
 *            ClearAndSelect。
 *          - 全局修饰键由 XGuiApplication 在鼠标/键盘事件派发时更新
 *            （VXGuiApplication_notify），与 Qt 的应用级状态同源。
 *          派生视图可覆写虚槽定制（Qt 的 QTableView/派生模型视图同权限）。
 * @param self 目标视图；可为 NULL（返回 NoUpdate）。
 * @param row 条目行。 @param col 条目列。
 * @return `XItemSelectionModelSelectionFlag` 位掩码。
 */
int XAbstractItemView_selectionCommand(const XAbstractItemView* self, int row,
                                       int col);
/**
 * @brief 查询根索引（对标 rootIndex()；本库以 (row,column) 平面承载）。
 *
 *        返回**存储的根偏移**（同 Qt 6.8 QAbstractItemView::rootIndex
 *        返回 d->root，qabstractitemview.cpp:1187-1190）：缺省为无效索引，
 *        本库以 (-1,-1) 承载；reset() 经 setRootIndex(-1,-1) 复位。
 *
 * @param self 目标视图指针。
 * @param outRow 输出根行号（可空；self 为空置 -1）。
 * @param outCol 输出根列号（可空；self 为空置 -1）。
 * @return self 非空返回 true；空指针返回 false。
 *
 * @note 〔2026-11-28 view-root〕根偏移已**真消费**：视图枚举（行数/列数/
 *       命中/滚动/选择/键盘）一律经 XAbstractItemView_rootRowCount /
 *       rootColumnCount 按根解析；本函数只回读存储坐标，树形深度解析
 *       （跨层 internalId）受 (row,col) 平面 API 限制取**根级**坐标。
 *       QHeaderView/QTableView 的表头转发在 XHeaderView 侧无根承载
 *       （该头不在本波文件面），属已记录的有界差异。
 */
bool XAbstractItemView_rootIndex(const XAbstractItemView* self,
                                 int* outRow, int* outCol);
/** @brief 命中测试虚函数对外唯一入口：视图坐标 → (row,col)。
 * @param self 目标视图指针。
 * @param x 视图坐标 X。
 * @param y 视图坐标 Y。
 * @param outRow 输出行号（未命中置 -1）。
 * @param outCol 输出列号（未命中置 -1）。
 * @return 命中返回 true。
 * @note 用户 2026-11-14 定案：虚函数入口只留 `_base`，函数体直接按
 *       EXAbstractItemView_IndexAt 虚表槽分派；不提供无后缀同名公开入口，
 *       也不通过另一函数二级转发。派生类业务实现仍是 static VX* 直挂虚表。
 */
bool XAbstractItemView_indexAt_base(const XAbstractItemView* self, int x, int y,
                                    int* outRow, int* outCol);
/** @brief 条目几何：单元格 → 视图矩形（对标 visualRect；未实现时返回 false）。
 * @param self 目标视图指针。
 * @param row 行号。
 * @param col 列号。
 * @param out 输出矩形。
 * @return 计算成功返回 true。
 * @note 用户 2026-11-14 定案：虚函数入口只留 `_base`，函数体直接按
 *       EXAbstractItemView_VisualRect 虚表槽分派；不提供无后缀同名公开
 *       入口，也不通过另一函数二级转发。派生类业务实现仍是 static VX*
 *       直挂虚表。
 */
bool XAbstractItemView_visualRect_base(const XAbstractItemView* self,
                                       int row, int col, XRect* out);

/* ---- C1：偏移几何原语（对标 QAbstractItemView 的两个纯虚 offset） ---- */

/**
 * @brief 水平滚动偏移（对标 `virtual int horizontalOffset() const = 0`，
 *        qabstractitemview.h:254 纯虚；QTableView 实现 qtableview.cpp:
 *        1720-1724 = `horizontalHeader()->offset()`）。
 *
 *        按虚槽 `EXAbstractItemView_HorizontalOffset` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView, EXAbstractItemView_HorizontalOffset,
 *        int (*)(const XAbstractItemView*))`。
 *
 *        缺省返回 0（Qt 该函数为纯虚、基类无实现；0 = 未滚动）。
 *        XTableView 覆写挂上既有 `XTableView_horizontalOffset`
 *        （XTableView.h:525 / .c:2985，返回水平滚动条 value——本库
 *        scrollContentsBy 把该值同步推给水平表头 offset，两者恒等）。
 *
 * @param self 目标视图指针。
 * @return 偏移像素（无滚动返回 0）。
 */
int XAbstractItemView_horizontalOffset_base(const XAbstractItemView* self);
/**
 * @brief 垂直滚动偏移（对标 `virtual int verticalOffset() const = 0`，
 *        qabstractitemview.h:255；QTableView 实现 qtableview.cpp:1734-1738 =
 *        `verticalHeader()->offset()`）。
 *
 *        按虚槽 `EXAbstractItemView_VerticalOffset` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView, EXAbstractItemView_VerticalOffset,
 *        int (*)(const XAbstractItemView*))`。缺省返回 0；
 *        XTableView 覆写挂既有 `XTableView_verticalOffset`
 *        （XTableView.h:533 / .c:2994）。
 *
 * @param self 目标视图指针。
 * @return 偏移像素（无滚动返回 0）。
 */
int XAbstractItemView_verticalOffset_base(const XAbstractItemView* self);

/* ---- C2：隐藏判定 / 选中枚举 / 矩形选区 / 选区可视区域 ---- */

/**
 * @brief 索引在视图中是否隐藏（对标 `virtual bool isIndexHidden(const
 *        QModelIndex&) const = 0`，qabstractitemview.h:257 纯虚；
 *        QTableView 覆写 qtableview.h:139 / qtableview.cpp:3407-3419）。
 *
 *        按虚槽 `EXAbstractItemView_IsIndexHidden` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView, EXAbstractItemView_IsIndexHidden,
 *        bool (*)(const XAbstractItemView*, int, int))`。
 *
 *        缺省返回 false（基类无隐藏概念，安全值）。
 *        XTableView 覆写 = `isRowHidden(row) || isColumnHidden(col) ||
 *        （(row,col) 落在合并区间内且非该区间原点）`——逐条对齐
 *        qtableview.cpp:3410-3418。
 *
 * @param self 目标视图指针。
 * @param row 行号。 @param col 列号。
 * @return 隐藏（或合并区间的非原点格）返回 true。
 */
bool XAbstractItemView_isIndexHidden_base(const XAbstractItemView* self,
                                          int row, int col);
/**
 * @brief 列举**可见**选中索引（对标 QAbstractItemView::selectedIndexes
 *        protected virtual，qabstractitemview.h:261；Qt 基类缺省
 *        qabstractitemview.cpp:2727-2739 经 isIndexHidden 过滤；
 *        QTableView 覆写 qtableview.h:127 / qtableview.cpp:2226-2240）。
 *
 *        按虚槽 `EXAbstractItemView_SelectedIndexes` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView, EXAbstractItemView_SelectedIndexes,
 *        int (*)(const XAbstractItemView*, int*, int*, int))`。
 *
 *        C 侧以平行行/列数组承载 QModelIndexList（同
 *        `XItemSelectionModel_selectedIndexes` 口径）；顺序 = 选择模型的
 *        选区建立顺序（Qt 同）。
 *
 * @param self 目标视图指针。
 * @param outRows 行号输出数组（可为 NULL，只计数）。
 * @param outCols 列号输出数组（可为 NULL，只计数）。
 * @param maxCount 输出容量（<=0 只计数）。
 * @return 可见选中总数（可能大于 maxCount）；self/无选择模型返回 0。
 */
int XAbstractItemView_selectedIndexes_base(const XAbstractItemView* self,
                                           int* outRows, int* outCols,
                                           int maxCount);
/**
 * @brief 按矩形施加选区（对标 `virtual void setSelection(const QRect&,
 *        SelectionFlags) = 0`，qabstractitemview.h:259 纯虚；
 *        QTableView 覆写 qtableview.h:125 / qtableview.cpp:2002-2115）。
 *
 *        按虚槽 `EXAbstractItemView_SetSelection` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView, EXAbstractItemView_SetSelection,
 *        void (*)(XAbstractItemView*, int, int, int, int, int))`。
 *
 *        缺省空实现（Qt 纯虚、基类无实现）。
 *        XTableView 覆写 = indexAt(矩形左上)/indexAt(右下) → 两角有效且
 *        条目可用（模型 flags 含 ItemIsEnabled）→ 以四边归一后的闭区间
 *        调 `XItemSelectionModel_selectSelection(sm, …, command)`
 *        （qtableview.cpp:2004-2115 的选区施加收口；visual 序映射/合并区间
 *        扩张**未落点**，见实现注——本库 selectionsMoved 分支未建）。
 *
 * @param self 目标视图指针。
 * @param x 矩形左（视图坐标）。 @param y 矩形上。
 * @param w 矩形宽（<=0 视作 1 像素线，同 Qt 的 indexAt 端点判定）。
 * @param h 矩形高。
 * @param command `XItemSelectionModelSelectionFlag` 位组合（调用方按
 *                selectionCommand 派生后传入，同 Qt）。
 * @return 无返回值。
 */
void XAbstractItemView_setSelection_base(XAbstractItemView* self, int x, int y,
                                         int w, int h, int command);
/**
 * @brief 选区在视口中的可视区域（对标 `virtual QRegion
 *        visualRegionForSelection(const QItemSelection&) const = 0`，
 *        qabstractitemview.h:260；QTableView 覆写 qtableview.h:126 /
 *        qtableview.cpp:2132-2220）。
 *
 *        按虚槽 `EXAbstractItemView_VisualRegionForSelection` 分派；覆写回落用
 *        `XClass_Parent(XAbstractItemView,
 *        EXAbstractItemView_VisualRegionForSelection,
 *        bool (*)(const XAbstractItemView*, XRect*))`。
 *
 *        **有界差异（承载）**：Qt 出参是 QRegion（矩形列表）且入参是
 *        QItemSelection；本库无区域型公开承载，按任务口径出**可视包络
 *        矩形**，且选择集合取自视图自身的 `selectionModel()`
 *        （本库 selectionChanged 槽不带 selected/deselected 形参，无法传
 *        任意 selection，见 XAbstractItemView.h 的 selectionChanged 槽注）。
 *
 * @param self 目标视图指针。
 * @param out 输出可视包络矩形（XRect；返回 false 时不写）。
 * @return 有可见选中区域返回 true；空选择/全隐藏/出视口返回 false。
 */
bool XAbstractItemView_visualRegionForSelection_base(
    const XAbstractItemView* self, XRect* out);
/** @brief 光标导航虚函数对外唯一入口：计算 Tab/Backtab 等导航动作的
 *         落点索引（对标 QAbstractItemView::moveCursor，qabstractitemview.h
 *         :251-252——Qt 里纯虚，各视图自定语义；本库基类缺省承载
 *         QTableView 口径，XListView/XTreeView 覆写各自口径）。
 *
 *         返回契约（Qt 的 QModelIndex 语义以「返回 true + 输出参数」承载）：
 *         - 返回 true 且落点==当前索引：边界停住（QListView/QTreeView
 *           口径——Qt 返回 current 本身，keyPressEvent 的
 *           `newCurrent != oldCurrent` 闸（qabstractitemview.cpp:2449-2450）
 *           不成立 ⇒ 不改当前项、事件不消费）；
 *         - 返回 true 且落点!=当前：正常落点（基类口径含表末/表首回绕）；
 *         - 返回 false：模型为空或无可用索引（Qt 返回无效 QModelIndex）
 *           ——调用方按「该键未消费」处理。
 *
 * @param self 目标视图指针（const；落点计算只读）。
 * @param action 导航动作（XAbstractItemViewCursorAction，数值同 Qt
 *               CursorAction；基类 keyPressEvent 只传 MoveNext/MovePrevious）。
 * @param outRow 落点行输出（可空；返回 true 时必写）。
 * @param outCol 落点列输出（可空；返回 true 时必写）。
 * @return 落点可计算返回 true（outRow/outCol 有效）；否则 false。
 *
 * @note 用户 2026-11-14 定案：虚函数入口只留 `_base`，函数体直接按
 *       EXAbstractItemView_MoveCursor 虚表槽分派；不提供无后缀同名公开
 *       入口。派生视图业务实现仍是 static VX* 直挂虚表（XListView.c
 *       的 VXListView_moveCursor 范式）；派生槽内回落基类口径用
 *       XClass_Parent(XAbstractItemView, EXAbstractItemView_MoveCursor, …)。
 */
bool XAbstractItemView_moveCursor_base(const XAbstractItemView* self,
                                       int action, int* outRow, int* outCol);
/** @brief 设置图标尺寸（对标 setIconSize(QSize)）。
 * @param self 目标视图指针。
 * @param w 宽（像素；任意整数均接受；负轴=无效 QSize 哨兵 → PM_SmallIconSize）。
 * @param h 高（像素；同上）。
 * @return 无返回值（变化时发射 iconSizeChanged）。
 * @note  [Qt 对齐 2026-11-23] Qt 接受任意 QSize（含 (0,0)、含无效负轴，
 *        qabstractitemview.cpp:1622-1629），无效值仅在 initViewItemOption
 *        的 isValid() 闸回落 PM_SmallIconSize（:3914-3918）。本入口同语义；
 *        仅按 int16 存储域钳位（>32767px 无实际意义，有界差异）。
 */
void XAbstractItemView_setIconSize(XAbstractItemView* self, int w, int h);
/**
 * @brief 查询图标尺寸（对标 `QAbstractItemView::iconSize()` 的 QSize 按值
 *        承载，qabstractitemview.h:165 `QSize iconSize() const`）。
 * @param self 目标视图指针。
 * @return 图标尺寸（m_iconW/m_iconH，**缺省 (-1,-1)**，与 Qt QSize() 同；
 *         负轴表示"用样式默认"，见
 *         XAbstractItemView_initViewItemOption_base）；`self` 为 NULL 时
 *         两轴均为 0（与原双输出入口的逐值口径一致）。
 * @note  [按值返回 2026-11-25] 原 `void(..., int* outWidth, int* outHeight)`
 *        双输出入口已删除（不保留包装）。无效判定口径：**`(0,0)` 是本
 *        入口可合法存储的尺寸**（`setIconSize(0,0)` 合法，Qt QSize::isValid
 *        为真），故不能拿 `XSize_isNull` 当"未设置"；与 Qt 同口径判无效用
 *        `!XSize_isValid(&size)`（两轴均 >=0 才有效）。
 *        尺寸变化经 setIconSize 发射 iconSizeChanged。
 */
XSize XAbstractItemView_iconSize(const XAbstractItemView* self);

#if XSTYLE_ON
/**
 * @brief 按视图状态初始化条目委托选项（对标
 *        QAbstractItemView::initViewItemOption，qabstractitemview.cpp:3903-3930）。
 * @details 派生视图构造 `XStyleOptionViewItem` 后调用本入口，即可把
 *          iconSize 真写进 `option->m_decorationSize`——这是 setIconSize
 *          影响委托绘制的规范落点。逐条对齐 Qt 原文：清 MouseOver/HasFocus
 *          （未获焦再清 Active）、decorationSize（iconSize 有效则用之，否则
 *          取样式 PM_SmallIconSize 方形）、decorationPosition=Left、
 *          decorationAlignment=AlignCenter、displayAlignment=Left|VCenter、
 *          textElideMode、showDecorationSelected（样式提示）、widget=this。
 * @param self 目标视图（借用；可为 NULL，NULL 时仅按样式缺省填尺寸）。
 * @param option 已由 `XStyleOptionViewItem_init` 初始化的选项（必填）。
 * @note   **有界差异**：① 本库主绘制走各派生视图的 XImage 原尺寸自绘
 *         （XTableView.c 等），未对图标做 decorationSize 缩放；本入口只保证
 *         **委托路径**（XItemDelegate.c 的 paint/sizeHint 消费 m_decorationSize）
 *         拿到正确尺寸。② `option->m_font` 为借用 `const XFont*`，而
 *         `XWidget_font` 返回拥有型副本，故本入口不代填字体（派生视图仍按
 *         既有方式设置，委托侧以视图字体兜底）。③ 缺省 m_iconW/H=16 而非
 *         Qt 的 -1,-1，默认样式下数值等于 PM_SmallIconSize，自定义样式下
 *         不自动跟随（未改公共 getter 口径以保历史用例/demo 不破）。
 *
 * @note   〔2026-11-25 A1 提槽〕本入口**保留原公开名**（2026-11-14 定案
 *         「虚函数入口只留 `_base`」），函数体改为按虚槽
 *         `EXAbstractItemView_InitViewItemOption` 分派（对标
 *         qabstractitemview.h:272 的 protected const virtual；Qt 实现
 *         qabstractitemview.cpp:3901）；对象未绑虚表时回落原实现
 *         （`VXAbstractItemView_initViewItemOption`）。派生视图覆写槽后用
 *         `XClass_Parent(XAbstractItemView,
 *         EXAbstractItemView_InitViewItemOption,
 *         void (*)(const XAbstractItemView*, XStyleOptionViewItem*))` 回落基类。
 */
void XAbstractItemView_initViewItemOption_base(
    const XAbstractItemView* self, XStyleOptionViewItem* option);
#endif /* XSTYLE_ON */

/* ==================== 信号（对标 QAbstractItemView） ==================== */

/** @brief pressed(row,col) 信号（按下时发射）。 */
void* XAbstractItemView_pressed_signal(XAbstractItemView* self,
                                       int row, int col);
/** @brief clicked(row,col) 信号（点击释放时发射）。 */
void* XAbstractItemView_clicked_signal(XAbstractItemView* self,
                                       int row, int col);
/** @brief doubleClicked(row,col) 信号（双击时发射）。 */
void* XAbstractItemView_doubleClicked_signal(XAbstractItemView* self,
                                             int row, int col);
/** @brief activated(row,col) 信号（激活时发射；单击释放或当前项上按下 Enter/Return）。 */
void* XAbstractItemView_activated_signal(XAbstractItemView* self,
                                         int row, int col);
/** @brief entered(row,col) 信号（悬停进入时发射）。 */
void* XAbstractItemView_entered_signal(XAbstractItemView* self,
                                       int row, int col);
/** @brief viewportEntered() 信号（悬停进入视口时发射）。 */
void* XAbstractItemView_viewportEntered_signal(XAbstractItemView* self);
/** @brief iconSizeChanged(int,int) 信号（图标尺寸变化时发射）。 */
void* XAbstractItemView_iconSizeChanged_signal(XAbstractItemView* self,
                                               int width, int height);

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */
#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XABSTRACTITEMVIEW_H */
