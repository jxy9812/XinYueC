/**
 * @file       XAbstractItemModel.h
 * @brief      XAbstractItemModel 条目模型基类（对标 Qt 6.8 QAbstractItemModel）。
 * @details    提供内存二维条目模型：行/列数、单元格文本读写、行列表头、
 *             数据变化信号。QModelIndex 以 (row,column) 平面索引表达（本库
 *             控件体系沿用 int 索引风格）；树形 parent/children 接口为后续
 *             XTreeView 预留（当前返回 -1 表示根）。XTableWidget 内建本模型，
 *             XTableView/XListView 等视图经 model() 读取数据。
 * @note       模块总开关 XTABLEWIDGET_ON；XAbstractItemModel 为 XObject 派生。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XABSTRACTITEMMODEL_H
#define XABSTRACTITEMMODEL_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XObject.h"
#include "XString.h"
#include "XVector.h"
#include "XModelIndex.h"
#include "XMap.h"
#include "XStringList.h"
#include "XMimeData.h"

#if XWIDGET_ON && XTABLEWIDGET_ON

/**
 * @brief      条目标志位（对标 Qt 6.8 Qt::ItemFlag，数值一致）。
 */
typedef enum XItemFlag
{
    XItemFlag_NoItemFlags = 0,      /**< 无标志（对标 Qt::NoItemFlags）。 */
    XItemFlag_ItemIsSelectable = 1, /**< 可选中（对标 ItemIsSelectable）。 */
    XItemFlag_ItemIsEditable = 2,   /**< 可编辑（对标 ItemIsEditable）。 */
    XItemFlag_ItemIsDragEnabled = 4,   /**< 可拖出（对标 ItemIsDragEnabled）。 */
    XItemFlag_ItemIsDropEnabled = 8,   /**< 可接收拖放（对标 ItemIsDropEnabled）。 */
    XItemFlag_ItemIsUserCheckable = 16,/**< 可勾选（对标 ItemIsUserCheckable）。 */
    XItemFlag_ItemIsEnabled = 32,   /**< 可用（对标 ItemIsEnabled）。 */
    XItemFlag_ItemIsAutoTristate = 64, /**< 自动三态（对标 ItemIsAutoTristate）。 */
    XItemFlag_ItemNeverHasChildren = 128, /**< 永无子级（对标 ItemNeverHasChildren）。 */
    XItemFlag_ItemIsUserTristate = 256 /**< 用户三态（对标 ItemIsUserTristate）。 */
} XItemFlag;

/**
 * @brief      匹配标志（对标 Qt 6.8 Qt::MatchFlag，**数值逐项一致**；
 *             qnamespace.h:1530-1544）。
 *
 * @note       本库以 int 位组合承载（XAbstractItemModel_match 的 flags
 *             形参）。注意 Qt 6.8 的编号与 Qt5 不同：
 *             类型掩码 = flags & MatchTypeMask(0x0F)（Exactly=0/
 *             Contains=1/StartsWith=2/EndsWith=3/RegularExpression=4/
 *             Wildcard=5/FixedString=8）；MatchCaseSensitive=0x10、
 *             MatchWrap=0x20、MatchRecursive=0x40 是独立位。
 *             语义按 Qt 6.8 实现（qabstractitemmodel.cpp:2515-2600）：
 *             ① MatchExactly 按 **QVariant 相等**比较（对文本即区分
 *             大小写，不受 MatchCaseSensitive 影响）；
 *             ② 其余文本模式按 cs 比较，缺省**不区分大小写**；
 *             ③ 只扫描 start 所在**列**的各行，MatchWrap 从尾回绕；
 *             ④ MatchRegularExpression 把 value 当 QRegularExpression
 *             pattern、按**部分匹配**（Qt `t.contains(rx)`）判定，无效
 *             pattern ⇒ 0 条；MatchWildcard 走
 *             `wildcardToRegularExpression(value, NonPathWildcardConversion)`
 *             （**完整锚定**、`*`/`?`/`[]` 字符类/元字符转义，见 Qt 6.8
 *             qregularexpression.cpp:1930-2033）再匹配。两者均受
 *             MatchCaseSensitive 位控制（无该位 ⇒ CaseInsensitiveOption）。
 */
typedef enum XMatchFlag
{
    XMatchFlag_MatchExactly = 0,          /**< 全等（QVariant 相等）。 */
    XMatchFlag_MatchContains = 1,         /**< 包含（对标 MatchContains）。 */
    XMatchFlag_MatchStartsWith = 2,       /**< 前缀（对标 MatchStartsWith）。 */
    XMatchFlag_MatchEndsWith = 3,         /**< 后缀（对标 MatchEndsWith）。 */
    XMatchFlag_MatchRegularExpression = 4,/**< 正则（QRegularExpression 语义）。 */
    XMatchFlag_MatchWildcard = 5,         /**< 通配（fromWildcard 语义）。 */
    XMatchFlag_MatchFixedString = 8,      /**< 定长串（对标 MatchFixedString）。 */
    XMatchFlag_MatchTypeMask = 0x0F,      /**< 匹配方式掩码（对标 MatchTypeMask）。 */
    XMatchFlag_MatchCaseSensitive = 0x10, /**< 区分大小写（位）。 */
    XMatchFlag_MatchWrap = 0x20,          /**< 到尾部后回绕（对标 MatchWrap）。 */
    XMatchFlag_MatchRecursive = 0x40      /**< 递归子树（平铺模型恒等）。 */
} XMatchFlag;

/**
 * @brief      布局变化提示（对标 Qt 6.8 QAbstractItemModel::LayoutChangeHint，
 *             **数值逐项一致**；qabstractitemmodel.h:334-339）。
 *
 * @note       与 Qt 同义：layoutAboutToBeChanged/layoutChanged 的提示位，
 *             视图据此选择「整体重排」还是「按列排序」的刷新路径。
 *             本库信号只承载 hint（Qt 另有 QList<QPersistentModelIndex>
 *             parents 形参，本库无持久索引对象，见 XAbstractItemModel.h
 *             信号注释）。
 */
typedef enum XLayoutChangeHint
{
    XLayoutChangeHint_NoLayoutChangeHint = 0,   /**< 无提示（对标
                                                     NoLayoutChangeHint）。 */
    XLayoutChangeHint_VerticalSortHint = 1,     /**< 竖向排序（对标
                                                     VerticalSortHint）。 */
    XLayoutChangeHint_HorizontalSortHint = 2    /**< 横向排序（对标
                                                     HorizontalSortHint）。 */
} XLayoutChangeHint;

/**
 * @brief      索引校验选项（对标 Qt 6.8 QAbstractItemModel::CheckIndexOption，
 *             **数值逐项一致**；qabstractitemmodel.h:342-347）。
 *
 * @note       位组合以 int 承载（与 XAbstractItemViewEditTrigger 同一写法），
 *             `checkIndex` 的 options 形参即本枚举按位或。
 */
typedef enum XCheckIndexOption
{
    XCheckIndexOption_NoOption = 0x0000,        /**< 只做基本校验（对标
                                                     NoOption）。 */
    XCheckIndexOption_IndexIsValid = 0x0001,    /**< 索引必须有效（对标
                                                     IndexIsValid）。 */
    XCheckIndexOption_DoNotUseParent = 0x0002,  /**< 跳过父链与区间校验（对标
                                                     DoNotUseParent）。 */
    XCheckIndexOption_ParentIsInvalid = 0x0004  /**< 父索引必须无效（对标
                                                     ParentIsInvalid）。 */
} XCheckIndexOption;

/* ==================== 类定义 ==================== */
XCLASS_DEFINE_BEGING(XAbstractItemModel)
/** @brief 条目标志虚槽（对标 QAbstractItemModel::flags 虚函数，
 *         qabstractitemmodel.h:321）：派生模型可重载本槽给出
 *        ItemIsEditable/ItemIsDropEnabled 等位；分派入口为
 *        XAbstractItemModel_flags_base（缺省 Selectable|Enabled，
 *        由本类挂表的 VXAbstractItemModel_flags 承载）。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, Flags) = XCLASS_VTABLE_GET_SIZE(XObject),
/** @brief 支持的拖入动作虚槽（对标 QAbstractItemModel::supportedDropActions
 *         **virtual**，qabstractitemmodel.h:298——Qt 侧该函数自 Qt4 起即
 *         virtual，派生模型重载它给出 Move/Link 位；本框架 2026-11-15 B6R
 *         返工从普通函数提为虚槽，此前普通函数版派生模型无法重载 ⇒
 *         InternalMove 的 Move 端到端不可达）。分派入口
 *         XAbstractItemModel_supportedDropActions_base（缺省 CopyAction，
 *         由本类挂表的 VXAbstractItemModel_supportedDropActions 承载）；
 *         派生模型槽内回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_SupportedDropActions, int(*)(const
 *         XAbstractItemModel*))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, SupportedDropActions),
/** @brief 支持的拖出动作虚槽（对标 QAbstractItemModel::supportedDragActions
 *         **virtual**，qabstractitemmodel.h:294；Qt 侧缺省实现就是调
 *         supportedDropActions，qabstractitemmodel.cpp:2267-2269）。分派
 *         入口 XAbstractItemModel_supportedDragActions_base（缺省回落
 *         SupportedDropActions 槽，由本类挂表的
 *         VXAbstractItemModel_supportedDragActions 承载）。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, SupportedDragActions),
/** @brief 提交虚槽（对标 QAbstractItemModel::submit **virtual**，
 *         qabstractitemmodel.h:384）。
 *  @details Qt 里由视图消费：`QAbstractItemView::closeEditor` 在
 *           EndEditHint == SubmitModelCache 时调 `d->model->submit()`
 *           （qabstractitemview.cpp:3014-3016）。
 *           〔2026-11-21 开放〕此前是普通函数、不在虚表 ⇒ ① 派生模型无法
 *           覆写；② X 的 closeEditor 从不调用它 ⇒ 全仓零生产消费端
 *           （矩阵 §2 把本条列为能力面缺口）。追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, Submit),
/** @brief 回滚虚槽（对标 QAbstractItemModel::revert **virtual**，
 *         qabstractitemmodel.h:385）；视图在 EndEditHint == RevertModelCache
 *         时调 `d->model->revert()`（qabstractitemview.cpp:3018-3020）
 *         〔2026-11-21 开放〕。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, Revert),
/* ---- 〔2026-11-21 Lane A1〕模型族虚函数面缺口闭合 ----------------------
   Qt 把下面这批成员声明为 **virtual**，而本框架的同名 X 入口此前是
   **普通函数**（不在虚表）⇒ 派生模型无法按 Qt 方式重载（对齐矩阵 §2
   「虚函数面」登记的能力面缺口）。本批把它们提为**虚槽**：槽位号一律
   **追加在既有槽之后**（既有槽位序不变、不平移）。

   契约（与既有 Flags / SupportedDropActions / SupportedDragActions /
   Submit / Revert 五个同款槽一致）：
   - 对外入口仍是原来的公开函数名与签名（调用方遍布全仓，一律不改）；
   - 入口内部只做「空/虚表守卫 → 查虚表槽 → 有则调派生实现、无则调本类
     挂表的基类缺省」，**不转发给另一个公开函数**；
   - 基类缺省实现写在同文件的 static VXAbstractItemModel_<Slot>，由
     XVTABLE_OVERLOAD_DEFAULT 挂表；
   - 派生模型槽内回落父类口径统一用
     `XClass_Parent(XAbstractItemModel, EXAbstractItemModel_<Slot>, <sig>)`
     （查基类虚表槽，不经对象虚表）。
   ------------------------------------------------------------------ */
/** @brief 伙伴索引虚槽（对标 QAbstractItemModel::buddy **virtual**，
 *         qabstractitemmodel.h:323）。Qt 缺省语义是「**每个条目是自己
 *         的伙伴**」（qabstractitemmodel.cpp:2487-2490：文档原文 "The
 *         default implementation of this function has each item as its own
 *         buddy."，实现 `return index;`）；本框架基类缺省同口径（有效索引
 *         原样回传、无效索引原样透传为无效索引）。派生模型可重载给出
 *         「成对编辑伙伴」。槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Buddy,
 *         bool(*)(const XAbstractItemModel*, int, int, int*, int*))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, Buddy),
/** @brief 是否还有更多数据可取虚槽（对标 QAbstractItemModel::canFetchMore
 *         **virtual**，qabstractitemmodel.h:320）。Qt 缺省实现恒返回
 *         false（qabstractitemmodel.cpp:2443-2448，文档原文 "The default
 *         implementation always returns false."）；本框架基类缺省同口径。
 *         派生模型可重载给出增量取数条件。槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_CanFetchMore,
 *         bool(*)(const XAbstractItemModel*, int, int))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, CanFetchMore),
/** @brief 清除全部角色数据虚槽（对标 QAbstractItemModel::clearItemData
 *         **virtual**，qabstractitemmodel.h:290，Qt 6.0 起）。Qt 缺省
 *         实现**不做任何事并返回 false**（qabstractitemmodel.cpp:2058-
 *         2062）；本框架基类缺省**清空单元格文本并返回 true**（既有
 *         语义，本批只开「可覆写」能力、不改语义）。派生模型可重载。
 *         槽内回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_ClearItemData,
 *         bool(*)(XAbstractItemModel*, int, int))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, ClearItemData),
/** @brief 列数虚槽（对标 QAbstractItemModel::columnCount **virtual（纯
 *         虚）**，qabstractitemmodel.h:277）。Qt 侧是纯虚函数（`= 0`）、
 *         无基类缺省；本框架基类缺省给出内存模型的 m_cols（派生模型
 *         覆写后可给出别的列数口径）。槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_ColumnCount,
 *         int(*)(const XAbstractItemModel*))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, ColumnCount),
/** @brief 取更多数据虚槽（对标 QAbstractItemModel::fetchMore **virtual**，
 *         qabstractitemmodel.h:319）。Qt 缺省实现是**空操作**
 *         （qabstractitemmodel.cpp:2427-2430）；本框架基类缺省同口径。
 *         派生模型可重载实现增量取数。槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel, EXAbstractItemModel_FetchMore,
 *         void(*)(XAbstractItemModel*, int, int))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, FetchMore),
/** @brief 是否有子条目虚槽（对标 QAbstractItemModel::hasChildren
 *         **virtual**，qabstractitemmodel.h:278）。Qt 缺省实现是
 *         `(rowCount(parent) > 0) && (columnCount(parent) > 0)`
 *         （qabstractitemmodel.cpp:1983-1986）——即**经由 rowCount /
 *         columnCount 两个虚函数**求值；本框架基类缺省同口径（经本类
 *         的 RowCount / ColumnCount 虚槽求值 ⇒ 派生模型覆写行/列数后
 *         hasChildren 同步跟随）。派生模型可重载。槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_HasChildren,
 *         bool(*)(const XAbstractItemModel*))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, HasChildren),
/** @brief 插入列虚槽（对标 QAbstractItemModel::insertColumns **virtual**，
 *         qabstractitemmodel.h:302）。Qt 缺省实现**不做任何事并返回
 *         false**（qabstractitemmodel.cpp:2328-2331）；本框架基类缺省
 *         **真的插入列**（既有语义，本批不改）。派生模型可重载。槽内
 *         回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_InsertColumns,
 *         bool(*)(XAbstractItemModel*, int, int))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, InsertColumns),
/** @brief 插入行虚槽（对标 QAbstractItemModel::insertRows **virtual**，
 *         qabstractitemmodel.h:301）。Qt 缺省实现**不做任何事并返回
 *         false**（qabstractitemmodel.cpp:2299-2302）；本框架基类缺省
 *         **真的插入行**（既有语义，本批不改）。派生模型可重载。槽内
 *         回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_InsertRows,
 *         bool(*)(XAbstractItemModel*, int, int))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, InsertRows),
/** @brief 取全部预定义角色数据虚槽（对标 QAbstractItemModel::itemData
 *         **virtual**，qabstractitemmodel.h:288）。Qt 缺省实现遍历
 *         `role < Qt::UserRole` 逐个取 data()、有效者入表
 *         （qabstractitemmodel.cpp:2017-2028）；本框架基类缺省同口径
 *         （本模型只有 Display/Edit 同通道有效）。派生模型可重载。槽内
 *         回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_ItemData,
 *         XMap*(*)(const XAbstractItemModel*, int, int))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, ItemData),
/** @brief 生成拖放载荷虚槽（对标 QAbstractItemModel::mimeData
 *         **virtual**，qabstractitemmodel.h:293）。Qt 缺省实现：索引
 *         列表为空或 mimeTypes() 为空 ⇒ 返回 nullptr，否则按
 *         mimeTypes() 的**首个**格式编码（qabstractitemmodel.cpp:2136-
 *         2153）；本框架基类缺省同口径（按 XDataStream 编码进
 *         application/x-qabstractitemmodeldatalist）。派生模型可重载
 *         给出别的格式。槽内回落父类口径用 XClass_Parent(
 *         XAbstractItemModel, EXAbstractItemModel_MimeData,
 *         XMimeData*(*)(const XAbstractItemModel*, const int*, const int*,
 *         int))。
 *  @note 本槽的挂表与缺省实现随 XMIMEDATA_ON 裁剪（枚举槽位恒在）。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, MimeData),
/** @brief 支持的 MIME 类型虚槽（对标 QAbstractItemModel::mimeTypes
 *         **virtual**，qabstractitemmodel.h:292）。Qt 缺省实现返回单
 *         元素 `application/x-qabstractitemmodeldatalist`
 *         （qabstractitemmodel.cpp:2116-2121）；本框架基类缺省同口径。
 *         派生模型可重载扩展格式（Qt 文档要求同时重载 mimeData /
 *         dropMimeData）。槽内回落父类口径用 XClass_Parent(
 *         XAbstractItemModel, EXAbstractItemModel_MimeTypes,
 *         XStringList*(*)(const XAbstractItemModel*))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, MimeTypes),
/** @brief 移除列虚槽（对标 QAbstractItemModel::removeColumns **virtual**，
 *         qabstractitemmodel.h:304）。Qt 缺省实现**不做任何事并返回
 *         false**（qabstractitemmodel.cpp:2370-2373）；本框架基类缺省
 *         **真的移除列**（既有语义，本批不改）。派生模型可重载。槽内
 *         回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_RemoveColumns,
 *         bool(*)(XAbstractItemModel*, int, int))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, RemoveColumns),
/** @brief 移除行虚槽（对标 QAbstractItemModel::removeRows **virtual**，
 *         qabstractitemmodel.h:303）。Qt 缺省实现**不做任何事并返回
 *         false**（qabstractitemmodel.cpp:2349-2352）；本框架基类缺省
 *         **真的移除行**（既有语义，本批不改）。派生模型可重载。槽内
 *         回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_RemoveRows,
 *         bool(*)(XAbstractItemModel*, int, int))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, RemoveRows),
/** @brief 角色名虚槽（对标 QAbstractItemModel::roleNames **virtual**，
 *         qabstractitemmodel.h:330）。Qt 缺省实现返回 Qt 的 6 个默认角色
 *         名（qabstractitemmodel.cpp:2655-2657 → defaultRoleNames:738-
 *         752：display/decoration/edit/toolTip/statusTip/whatsThis）；
 *         本框架基类缺省同口径。派生模型可重载。槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel, EXAbstractItemModel_RoleNames,
 *         XMap*(*)(const XAbstractItemModel*))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, RoleNames),
/** @brief 行数虚槽（对标 QAbstractItemModel::rowCount **virtual（纯虚）**，
 *         qabstractitemmodel.h:276）。Qt 侧是纯虚函数（`= 0`）、无基类
 *         缺省；本框架基类缺省给出内存模型的 m_rows（派生模型覆写后可
 *         给出别的行数口径）。槽内回落父类口径用 XClass_Parent(
 *         XAbstractItemModel, EXAbstractItemModel_RowCount,
 *         int(*)(const XAbstractItemModel*))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, RowCount),
/** @brief 写单元格虚槽（对标 QAbstractItemModel::setData **virtual**，
 *         qabstractitemmodel.h:281）。Qt 缺省实现**不做任何事并返回
 *         false**（qabstractitemmodel.cpp:2041-2047）；本框架基类缺省
 *         **真的写单元格**（既有语义，本批不改）。派生模型可重载给出
 *         自己的数据通路。槽内回落父类口径用 XClass_Parent(
 *         XAbstractItemModel, EXAbstractItemModel_SetData,
 *         bool(*)(XAbstractItemModel*, int, int, const XString*))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, SetData),
/** @brief 写多角色数据虚槽（对标 QAbstractItemModel::setItemData
 *         **virtual**，qabstractitemmodel.h:289）。Qt 缺省实现遍历
 *         roles 逐个 setData、**任一失败即返回 false**
 *         （qabstractitemmodel.cpp:2086-2103）；本框架基类缺省同口径
 *         （且经本类的 SetData 虚槽写入 ⇒ 派生模型覆写 setData 后
 *         setItemData 同步跟随）。派生模型可重载。槽内回落父类口径用
 *         XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_SetItemData,
 *         bool(*)(XAbstractItemModel*, int, int, const XMap*))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, SetItemData),
/** @brief 排序虚槽（对标 QAbstractItemModel::sort **virtual**，
 *         qabstractitemmodel.h:322）。Qt 缺省实现**什么都不做**
 *         （qabstractitemmodel.cpp:2471-2476，文档原文 "The base class
 *         implementation does nothing."）；本框架基类缺省同口径
 *         （**GAP-06 已拆分（2026-11-24）**：基类不再代排序——「设上
 *         就能排」是 QStandardItemModel 一族的职责位，落
 *         XStandardItemModel（覆写本槽给出现成的按列稳定排序）；
 *         此前基类缺省真的按列排序（稳定交换 + layoutChanged），矩阵
 *         表 B 登记的结构性偏差已收口）。派生模型可重载给出自己的
 *         排序。槽内回落父类口径（= 基类空操作）用 XClass_Parent(
 *         XAbstractItemModel, EXAbstractItemModel_Sort,
 *         void(*)(XAbstractItemModel*, int, int))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, Sort),
/** @brief 跨行跨列尺寸虚槽（对标 QAbstractItemModel::span **virtual**，
 *         qabstractitemmodel.h:328）。Qt 缺省实现恒返回 QSize(1,1)
 *         （qabstractitemmodel.cpp:2619-2622，对**无效**索引也是 1,1）；
 *         本框架基类缺省的**跨度输出**同口径（恒 1,1），但额外用返回
 *         值表达「索引是否有效」（既有语义，本批不改）。派生模型可
 *         重载给出合并单元格跨度。槽内回落父类口径用 XClass_Parent(
 *         XAbstractItemModel, EXAbstractItemModel_Span,
 *         bool(*)(const XAbstractItemModel*, int, int, int*, int*))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, Span),
/** @brief 执行拖放虚槽（对标 QAbstractItemModel::dropMimeData
 *         **virtual**，qabstractitemmodel.h:296；QListWidget 的同名
 *         覆写点 qlistwidget.h:251 走的正是本槽）。Qt 缺省实现只受理
 *         Copy/Move 动作并按 decodeData 回写（qabstractitemmodel.cpp:
 *         2213-2249）；本框架基类缺省同口径（XDataStream 解码 +
 *         insertRows/setItemData 落盘）。派生模型可重载。槽内回落父类
 *         口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_DropMimeData, bool(*)(XAbstractItemModel*,
 *         const XMimeData*, int, int, int, const XModelIndex*))。
 *  @note 本槽的挂表与缺省实现随 XMIMEDATA_ON 裁剪（枚举槽位恒在）。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, DropMimeData),
/** @brief 兄弟索引虚槽（对标 QAbstractItemModel::sibling **virtual**，
 *         qabstractitemmodel.h:275
 *         `Q_INVOKABLE virtual QModelIndex sibling(int row, int column,
 *         const QModelIndex &idx) const;`）。
 *  @details 〔2026-11-25 G2 提槽〕此前 `XAbstractItemModel_sibling` 是
 *           **普通函数**、不在虚表 ⇒ 派生模型无法改写「同父兄弟解析」
 *           （Qt 侧 QTableView/QTreeView/QTreeWidget 真消费：视图侧
 *           键盘搜索的禁用命中跳过用 `firstMatch.sibling(row,
 *           firstMatch.column())`，qabstractitemview.cpp:3133；
 *           QTreeView 的 Left/Right 换列用
 *           `current.sibling(current.row(), newColumn)`，
 *           qtreeview.cpp:2309 / :2345）。
 *           槽签名（QModelIndex 以 from/out 的 (row,col) 平面承载，
 *           与 `XAbstractItemModel_index` 同款出参口径）：
 *           `bool (*)(const XAbstractItemModel* self, int row, int column,
 *           int fromRow, int fromCol, int* outRow, int* outCol)`。
 *           缺省实现 = 原函数体（Qt 缺省 qabstractitemmodel.cpp:
 *           2002-2005：`(row == idx.row() && column == idx.column()) ? idx
 *           : index(row, column, parent(idx))`；本库平面模型父恒为根 ⇒
 *           等价 index(row,column)，from* 仅作来源说明）。
 *           公开入口 `XAbstractItemModel_sibling` 保留原名与签名，改为经
 *           本槽分派。追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, Sibling),
/** @brief 移动一段行虚槽（对标 QAbstractItemModel::moveRows
 *         **virtual**，qabstractitemmodel.h:305-306
 *         `Q_INVOKABLE Q_REVISION(6,4) virtual bool moveRows(...)`；
 *         moveColumns :307-308 同形——两者 Qt 均可被派生模型覆写）。
 *  @details 〔2026-11-30 提槽〕此前 `XAbstractItemModel_moveRows` 是
 *           **普通函数**、不在虚表 ⇒ 派生模型无法改写「行块搬移」
 *           （Qt 侧 QmlListModel/自定义树模型的拖放重排都覆写 moveRows；
 *           视图 InternalMove 逐行重排 qabstractitemview.cpp 亦经虚分派）。
 *           槽签名（平铺模型两 parent 恒根已省，矩阵 :4515 形状注记）：
 *           `bool (*)(XAbstractItemModel*, int sourceRow, int count,
 *           int destinationChild)`。
 *           缺省实现 = 原函数体（Qt allowMove 校验 + 整块搬移 +
 *           rowsAboutToBeMoved/rowsMoved 成对发射，XAbstractItemModel.c
 *           原实现逐条等价）。
 *           **派生契约**：覆写槽必须自带与 beginMoveRows/endMoveRows
 *           等价的信号成对发射（rowsAboutToBeMoved/rowsMoved），否则
 *           选区跟随（XItemSelectionModel 的 move 信号通道）与视图刷新
 *           都瞎——Qt 契约同款（beginMoveRows 是 moveRows 实现的义务）。
 *           公开入口 `XAbstractItemModel_moveRows` 保留原名与签名，改为
 *           经本槽分派。追加在尾部，既有槽位序不变。
 *           槽内回落父类口径用 XClass_Parent(XAbstractItemModel,
 *           EXAbstractItemModel_MoveRows,
 *           bool(*)(XAbstractItemModel*, int, int, int))。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, MoveRows),
/** @brief 移动一段列虚槽（对标 QAbstractItemModel::moveColumns
 *         **virtual**，qabstractitemmodel.h:307-308；与 MoveRows 同批
 *         提槽）。槽签名：
 *         `bool (*)(XAbstractItemModel*, int sourceColumn, int count,
 *         int destinationChild)`。缺省实现 = 原函数体（Qt allowMove
 *         校验 + 逐行列块搬移 + columnsAboutToBeMoved/columnsMoved 成对
 *         发射）。派生契约与回落方式同 MoveRows。公开入口
 *         `XAbstractItemModel_moveColumns` 保留原名与签名，改为经本槽
 *         分派。追加在尾部，既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, MoveColumns),
/* ---- 〔2026-12-11 第五波 MODEL 复核〕缺虚槽按「尾部追加 + 默认体=现行为」
   补齐：Qt 6.8 把下列成员声明为 virtual（index/parent/data 纯虚，
   headerData/setHeaderData/canDropMimeData/match/multiData 普通虚），
   本框架同名 X 入口此前是普通函数 ⇒ 派生模型无法按 Qt 方式覆写。槽位
   一律追加在 MoveColumns 之后（既有槽位序不变、不平移）；对外入口名与
   签名不变，内部改为「查虚表槽 → 有则调派生实现、无则调本类挂表的基类
   缺省」。槽内回落父类口径统一用
   `XClass_Parent(XAbstractItemModel, EXAbstractItemModel_<Slot>, <sig>)`。 */
/** @brief 子索引虚槽（对标 QAbstractItemModel::index virtual，
 *         qabstractitemmodel.h:271 `Q_INVOKABLE virtual QModelIndex index(...)`）。
 *         槽签名 `bool (*)(const XAbstractItemModel*, int row, int column,
 *         int* outRow, int* outCol)`；默认体 = 原公开入口的根级实现
 *         （经 hasIndex 规格化输出）；树形入口 XAbstractItemModel_indexTree
 *         继续独立存在（C 无重载，parent 形参由树形入口承载）。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, Index),
/** @brief 父索引虚槽（对标 QAbstractItemModel::parent 纯虚，
 *         qabstractitemmodel.h:273 `... parent(const QModelIndex &child) const = 0`）。
 *         槽签名 `XModelIndex (*)(const XAbstractItemModel*, const XModelIndex*)`；
 *         默认体 = 原 XAbstractItemModel_parentIndex 实现（按 internalId 在
 *         m_nodes 表反查父节点，根/平铺模型返回无效索引）。公开入口
 *         XAbstractItemModel_parentIndex 改为经本槽分派；整型便捷入口
 *         XAbstractItemModel_parent(row,col) 保持根级语义不变。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, Parent),
/** @brief 角色数据虚槽（对标 QAbstractItemModel::data 纯虚，
 *         qabstractitemmodel.h:280 `... data(const QModelIndex&, int role) const = 0`）。
 *         槽签名 `const XString* (*)(const XAbstractItemModel*, int row,
 *         int col, int role)`；默认体 = 原 XAbstractItemModel_dataRole
 *         实现（Display/Edit 走 m_cells 主通道、其余角色走 m_roleCells
 *         逐角色稀疏表）。公开入口 XAbstractItemModel_dataRole 改为经本槽
 *         分派；XAbstractItemModel_data(row,col) 转调 DisplayRole。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, Data),
/** @brief 表头数据虚槽（对标 QAbstractItemModel::headerData virtual，
 *         qabstractitemmodel.h:283；Qt 缺省 qabstractitemmodel.cpp:2697-
 *         2703：Display 返回 section+1、其他 role 返回无效 QVariant）。
 *         槽签名 `const XString* (*)(const XAbstractItemModel*, int section,
 *         int orientation, int role)`；**orientation 以 int 编码登记**：
 *         0=水平列头（Qt::Horizontal）、1=垂直行头（Qt::Vertical），
 *         与既有 XAbstractItemModel_headerData 同口径。默认体在图头未设
 *         且 role==Display 时返回 section+1 的文本（Qt 缺省口径），
 *         非 Display role 返回 NULL（无效）。公开入口
 *         XAbstractItemModel_headerDataRole 经本槽分派，
 *         XAbstractItemModel_headerData(section,orientation) 转调 Display。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, HeaderData),
/** @brief 拖放接收判定虚槽（对标 QAbstractItemModel::canDropMimeData
 *         virtual，qabstractitemmodel.h:294-295；Qt 缺省
 *         qabstractitemmodel.cpp:2165-2182：action ∈ supportedDropActions
 *         且 data 命中 mimeTypes 任一格式）。槽签名
 *         `bool (*)(const XAbstractItemModel*, const XMimeData*, int action,
 *         int row, int column, const XModelIndex* parent)`；默认体 = 原
 *         XAbstractItemModel_canDropMimeData 实现。挂表随 #if XMIMEDATA_ON
 *         裁剪（枚举槽位恒在）。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, CanDropMimeData),
/** @brief 文本查找虚槽（对标 QAbstractItemModel::match virtual，
 *         qabstractitemmodel.h:324；Qt 缺省 qabstractitemmodel.cpp:2513 起）。
 *         槽签名与公开入口 XAbstractItemModel_match 同形：
 *         `int (*)(const XAbstractItemModel*, int startRow, int startCol,
 *         int role, const char* value, int flags, int* outRows, int* outCols,
 *         int maxHits)`；默认体 = 原实现。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, Match),
/** @brief 批量角色取数虚槽（对标 QAbstractItemModel::multiData virtual，
 *         qabstractitemmodel.h:353；Qt 缺省 qabstractitemmodel.cpp:3694-
 *         3698：逐槽 `d.setData(data(index, d.role()))`）。槽签名与公开入口
 *         XAbstractItemModel_multiData 同形：
 *         `void (*)(const XAbstractItemModel*, int row, int col,
 *         XModelRoleData* span, int count)`；默认体 = 原实现。 */
XCLASS_DEFINE_ENUM(XAbstractItemModel, MultiData),
XCLASS_DEFINE_END(XAbstractItemModel)

/**
 * @brief      条目模型对象；m_class 必须是第一个成员（嵌 XObject）。
 * @details    字段含义：
 *             - m_cells：单元格文本向量（行主序 m_rows*m_cols，元素
 *               XString*，对象拥有，可为 NULL）；
 *             - m_hHeader/m_vHeader：列头/行头文本向量（元素 XString*，
 *               对象拥有）；
 *             - m_rows/m_cols：模型维度。
 *             存储容量一律由 XVector 管理，对象不保留裸数组与容量字段。
 *             调用方不得手工修改字段；一律走公开 API。
 */
typedef struct XAbstractItemModel
{
    XObject m_class;    /**< 第一个成员，由 XClass 管理，禁止手工修改。 */
    XVector m_cells;    /**< 单元格文本向量（行主序 m_rows*m_cols；
                             元素 XString*，对象拥有）。 */
    XVector m_hHeader;  /**< 列头文本向量（元素 XString*，对象拥有）。 */
    XVector m_vHeader;  /**< 行头文本向量（元素 XString*，对象拥有）。 */
    int     m_rows;     /**< 行数。 */
    int     m_cols;     /**< 列数。 */
    /* ---- §B2 树形层级（尾部追加字段，铁律 2：位置初始化器同步） ---- */
    XVector m_nodes;    /**< 树节点表（元素 XAbstractItemNode，对象拥有；
                              平铺模型恒空，parent()/child() 退化为单根）。 */
    /* ---- GAP-05 逐角色数据槽（尾部追加，铁律 2：位置初始化器同步） ----
       逐角色单元格稀疏表（对象拥有；key=int64 打包
       ((row<<40)|(col<<16)|role)，value=XString* 对象拥有，经登记的
       值侧析构回调释放）。Display(0)/Edit(2) 仍走 m_cells 主通道；
       其余角色写经 setItemData、读经 dataRole，未写条目等价 Qt 无效
       QVariant（NULL）。 */
    XMap*   m_roleCells;
    /* ---- §SP-03 树节点逐角色数据槽（尾部追加，铁律 2：位置初始化器同步） ----
       仅**子节点索引**（parentId>=0）使用：key=int64 打包
       ((internalId<<16)|role)，value=XString* 对象拥有（值侧析构回调释放）。
       顶层节点/未登记坐标的索引仍回落 m_cells/m_roleCells 平面通道
       （平面 (row,col) API 兼容）；子节点的 data()/setData() 一律按
       internalId 解析本表，不再读父内行号对应的平面格。 */
    XMap*   m_nodeCells;
} XAbstractItemModel;

/* ==================== §B2 树形层级（对标 QModelIndex 内部树） ==================== */

/**
 * @brief      树节点（对标 QModelIndex::internalPointer 所指的私有结构；
 *             QAbstractItemModelPrivate::indexes 以 `void*` 承载）。
 * @details    Qt 的 QModelIndex 经 internalPointer 回指创建它的节点；本库以
 *             节点表中的下标（m_internalId）回指，零指针、跨进程安全。节点
 *             由 index→节点、节点→父子、节点→(row,col) 三部分构成。
 * @warning    XAbstractItemModel 内部使用；调用方不构造、不访问。
 */
typedef struct XAbstractItemNode
{
    int m_row;           /**< 该节点的行号（child 按其 indexInParent 重排）。 */
    int m_col;           /**< 该节点的列号（恒 0 代表行级条目，对标 Qt）。 */
    int m_parentId;      /**< 父节点在 m_nodes 的下标；-1 = 根（即模型自身）。 */
    int m_internalId;    /**< = 自身在 m_nodes 的下标（internalPointer 编码）。 */
} XAbstractItemNode;

/* ==================== 生命周期 ==================== */

/** @brief 初始化模型类虚函数表。 @return 共享虚函数表指针。 */
XVtable* XAbstractItemModel_class_init(void);
/** @brief 初始化空模型（0 行 0 列）。 @param self 目标模型；不可为 NULL。 */
void XAbstractItemModel_init(XAbstractItemModel* self);
/** @brief 使用指定内存类型创建模型。
 * @param memory 内存类型。 @return 新建对象；失败 NULL。 */
XAbstractItemModel* XAbstractItemModel_create_ex(XMemoryType memory);
#define XAbstractItemModel_create() \
    XAbstractItemModel_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)

/* ==================== 维度 ==================== */

/** @brief 查询行数（对标 QAbstractItemModel::rowCount；**虚槽分派入口**，
 *         见虚表槽 EXAbstractItemModel_RowCount）。
 * @param self 目标模型；可为 NULL。
 * @return 当前行数；self 为 NULL 返回 0。
 */
int XAbstractItemModel_rowCount(const XAbstractItemModel* self);
/** @brief 查询列数（对标 columnCount；**虚槽分派入口**，见虚表槽
 *         EXAbstractItemModel_ColumnCount）。
 * @param self 目标模型；可为 NULL。
 * @return 当前列数；self 为 NULL 返回 0。
 */
int XAbstractItemModel_columnCount(const XAbstractItemModel* self);
/** @brief 设置模型维度（扩容时新增单元格为空；缩容裁剪尾部）。
 *
 *        单元格按新维度**重排行主序**：列数变化时既有数据按 (row,col)
 *        搬到新行距位置（列 0 的数据不会因扩列被当成行 0 的列 1）。
 *        行数变化发射 rowsInserted/rowsRemoved，列数变化发射
 *        columnsInserted/columnsRemoved（对标 Qt 的结构变化信号，视图
 *        接 columnsInserted 的刷新槽才能在 setDimension 列变化路径响应）。
 *
 * @param self 目标模型。
 * @param rows 行数（>=0）。
 * @param cols 列数（>=0）。
 * @return 无返回值（维度变化时发射行/列结构变化信号）。
 */
void XAbstractItemModel_setDimension(XAbstractItemModel* self,
                                     int rows, int cols);
/* 【冗余 API 清理 2026-11-11】原 XAbstractItemModel_setRowCount /
 * XAbstractItemModel_setColumnCount 已删除：二者分别只是
 * setDimension(rows, 当前列数) / setDimension(当前行数, cols) 的纯包装；
 * Qt 6.8 的 QAbstractItemModel 没有单维 setRowCount/setColumnCount
 * （qabstractitemmodel.h 只有 insertRows/removeRows 结构操作，单维
 * setRowCount 属 QTableWidget/QTreeWidget 的便捷层）。调用点已迁到主
 * API XAbstractItemModel_setDimension（Test/QtAlign/
 * XAbstractItemModelAlignTest.c、Test/XGuiDemo/xgui_demo_apitest_views.c）。 */

/* ==================== 索引契约（对标 QAbstractItemModel index/hasIndex/sibling） ==================== */

/**
 * @brief 索引是否有效（对标 QAbstractItemModel::hasIndex，qabstractitemmodel.h:270）。
 *
 *        语义（对齐 Qt 6.8 实测）：row < 0 或 column < 0 直接无效；否则
 *        row < rowCount 且 column < columnCount 才有效。平面模型的
 *        parent 恒为根，故无需父索引参数（Qt 的 parent 形参在根处缺省）。
 *        〔2026-12-11 MODEL 复核〕上界经**虚槽入口** XAbstractItemModel_rowCount
 *        / _columnCount 求值（Qt 原文 qabstractitemmodel.cpp:1969
 *        `row < rowCount(parent) && column < columnCount(parent)` 走虚函数），
 *        派生模型覆写行数/列数后 hasIndex 同步跟随；不再是 m_rows/m_cols
 *        直读。
 *
 * @param self 目标模型；可为 NULL（NULL 一律无效）。
 * @param row 行号。
 * @param column 列号。
 * @return 有效返回 true。
 */
bool XAbstractItemModel_hasIndex(const XAbstractItemModel* self, int row,
                                 int column);
/**
 * @brief 规格化索引（对标 QAbstractItemModel::index(row, column, root)）。
 *
 *        Qt 返回 QModelIndex（无效索引的 row()/column() 均为 -1）；本库以
 *        (row,column) 平面承载，故以双输出表达：有效时原样回写，无效时
 *        输出 (-1,-1) 且返回 false（与 XModelIndex 无独立对象的库内口径
 *        一致，见 XAbstractItemView_currentIndex 的先例）。
 *
 * @param self 目标模型；可为 NULL。
 * @param row 行号。
 * @param column 列号。
 * @param outRow 输出行号（可空；无效置 -1）。
 * @param outCol 输出列号（可空；无效置 -1）。
 * @return 索引有效返回 true。
 *
 * @note 〔2026-12-11 MODEL 复核〕本入口**按虚槽 EXAbstractItemModel_Index
 *       分派**（对标 Qt qabstractitemmodel.h:271 virtual index）；默认体为
 *       上述根级实现。树形入口 XAbstractItemModel_indexTree 继续承载 Qt 的
 *       parent 形参重载（C 无函数重载）。
 */
bool XAbstractItemModel_index(const XAbstractItemModel* self, int row,
                              int column, int* outRow, int* outCol);
/**
 * @brief 兄弟索引（对标 QAbstractItemModel::sibling(row, column, idx)）。
 *
 *        Qt 语义：返回与 idx 同父、位于 (row,column) 的索引（缺省实现即
 *        index(row, column, parent(idx))）。平面模型的父恒为根 ⇒ 兄弟
 *        判定与 XAbstractItemModel_index 同源（fromRow/fromCol 仅作来源
 *        合法性说明，不参与计算）。
 *
 * @param self 目标模型；可为 NULL。
 * @param row 目标行。
 * @param column 目标列。
 * @param fromRow 来源索引行（借用 Qt 形参；平面模型不参与计算）。
 * @param fromCol 来源索引列（同上）。
 * @param outRow 输出行号（可空；无效置 -1）。
 * @param outCol 输出列号（可空；无效置 -1）。
 * @return 兄弟索引有效返回 true。
 *
 * @note 〔2026-11-25 G2 提槽〕本入口**按虚槽
 *       `EXAbstractItemModel_Sibling` 分派**（对标 Qt 的
 *       `Q_INVOKABLE virtual QModelIndex sibling(int row, int column,
 *       const QModelIndex &idx) const`，qabstractitemmodel.h:275；Qt 缺省
 *       qabstractitemmodel.cpp:2002-2005）。派生模型覆写用
 *       `XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Sibling,
 *       bool (*)(const XAbstractItemModel*, int, int, int, int, int*,
 *       int*))` 回落基类（平面模型：父恒为根 ⇒ 与 index(row,column) 同源）。
 *       视图侧消费点：`XAbstractItemView` 键盘搜索的「命中但禁用 ⇒
 *       经 sibling 取同行列下一行继续」（qabstractitemview.cpp:3119-3135，
 *       sibling 调用在 :3133）与 `XTreeView` Left/Right 换列
 *       （qtreeview.cpp:2309 / :2345）。
 */
bool XAbstractItemModel_sibling(const XAbstractItemModel* self, int row,
                                int column, int fromRow, int fromCol,
                                int* outRow, int* outCol);
/**
 * @brief 校验索引是否满足调用方声明的前置条件（对标
 *        QAbstractItemModel::checkIndex(index, options)，
 *        qabstractitemmodel.h:351）。
 *
 *        语义（逐条对齐 Qt 6.8 qabstractitemmodel.cpp:3586-3641）：
 *        ① 索引无效（row<0 或 column<0，等价 Qt 的 `!index.isValid()`）：
 *           带 IndexIsValid 返回 false，否则返回 true（Qt 同：无条件信任
 *           无效索引）；
 *        ② row<0 / column<0：返回 false；
 *        ③ 未带 DoNotUseParent 时：ParentIsInvalid 要求 parent 无效
 *           （本库平铺模型 `parent` 恒 -1，恒满足）；随后按父索引的
 *           rowCount/columnCount 做越界校验——本库平铺模型的父恒为根，
 *           即 `row < rowCount(self)` 且 `column < columnCount(self)`；
 *        ④ 带 DoNotUseParent 时**跳过** ③ 的父链与区间校验（Qt 同：
 *           区间校验整段位于 `if (!(options & DoNotUseParent))` 内）。
 *
 * @param self 目标模型；可为 NULL（索引一律视为无效）。
 * @param row 行号。
 * @param col 列号。
 * @param options XCheckIndexOption 位组合。
 * @return 满足全部声明的前置条件返回 true。
 */
bool XAbstractItemModel_checkIndex(const XAbstractItemModel* self, int row,
                                   int col, int options);

/* ==================== 数据 ==================== */

/** @brief 读取单元格文本（内部借用 XString*；不得释放）。
 *  〔2026-12-11 MODEL 复核〕本入口**转调 DisplayRole** 经角色数据虚槽
 *  EXAbstractItemModel_Data（对标 Qt data(index, DisplayRole)）；派生模型
 *  覆写 Data 槽后本入口与 dataRole 同步跟随。
 * @param self 目标模型。
 * @param row 行（越界返回 NULL）。
 * @param col 列（越界返回 NULL）。
 * @return 借用 XString*；空单元格或越界返回 NULL。
 */
const XString* XAbstractItemModel_data(const XAbstractItemModel* self,
                                       int row, int col);
/** @brief 读取单元格文本（UTF-8 借用；越界或空返回空串）。
 * @param self 目标模型；可为 NULL。
 * @param row 行号（越界返回空串）。
 * @param col 列号（越界返回空串）。
 * @return 文本的 UTF-8 借用指针（内部转换缓存，不得释放或修改，随单元
 *         格下次修改失效）；空单元格、越界或 self 为 NULL 返回空串 ""。
 */
const char* XAbstractItemModel_data_2(const XAbstractItemModel* self,
                                      int row, int col);
/** @brief 写入单元格文本（XString 主版本；对标 QAbstractItemModel::setData；
 *         **虚槽分派入口**，见虚表槽 EXAbstractItemModel_SetData）。
 * @param self 目标模型。
 * @param row 行（越界返回 false）。
 * @param col 列（越界返回 false）。
 * @param value 借用 XString*；可为 NULL（清空）。
 * @return 成功返回 true（并发射 dataChanged 的单元格区间：
 *         左上==右下==(row,col)，roles=Display|Edit）。
 */
bool XAbstractItemModel_setData(XAbstractItemModel* self, int row, int col,
                                const XString* value);
/** @brief 写入单元格文本（UTF-8 兼容重载，转发主版本）。
 * @param self 目标模型。
 * @param row 行号（越界返回 false）。
 * @param col 列号（越界返回 false）。
 * @param value UTF-8 文本借用指针（按 UTF-8 解码后深拷贝）；NULL 等价
 *        清空，函数返回后调用方仍可释放或修改源缓冲区。
 * @return 成功返回 true（并发射 dataChanged 单元格区间）；解码、内存分配
 *         失败或越界返回 false，此时原单元格内容保持不变。
 */
bool XAbstractItemModel_setData_2(XAbstractItemModel* self, int row, int col,
                                  const char* value);

/* ==================== 表头 ==================== */

/** @brief 读取表头文本（内部借用 XString*；不得释放）。
 * @param self 目标模型。
 * @param section 行列号（行头=行号、列头=列号；越界返回 NULL）。
 * @param orientation 方向（0=水平列头，1=垂直行头，对标 Qt::Orientation 数值）。
 * @return 借用 XString*；未设置或越界返回 NULL。
 */
const XString* XAbstractItemModel_headerData(const XAbstractItemModel* self,
                                             int section, int orientation);
/** @brief 读取表头文本（UTF-8 借用）。
 * @param self 目标模型；可为 NULL。
 * @param section 行列号（行头=行号、列头=列号；越界返回空串）。
 * @param orientation 方向（0=水平列头，1=垂直行头）。
 * @return 表头文本的 UTF-8 借用指针（内部转换缓存，不得释放或修改）；
 *         未设置、越界或 self 为 NULL 返回空串 ""。
 */
const char* XAbstractItemModel_headerData_2(const XAbstractItemModel* self,
                                            int section, int orientation);
/** @brief 按角色读取表头文本（内部借用 XString*；对标 Qt 6.8
 *         `QAbstractItemModel::headerData(section, orientation, role)`，
 *         qabstractitemmodel.cpp:2697-2703）。
 *  〔2026-12-11 MODEL 复核〕本入口**按虚槽 EXAbstractItemModel_HeaderData
 *  分派**；默认体：role==Display 且图头未设 ⇒ 返回 section+1 的文本
 *  （Qt 基类缺省），非 Display ⇒ NULL（无效）。orientation 编码 0=水平
 *  列头 / 1=垂直行头（与 headerData 同）。
 * @param self 目标模型；可为 NULL。
 * @param section 行列号（越界/未设同上）。
 * @param orientation 方向（0=水平，1=垂直）。
 * @param role 角色（XItemDataRole_*）。
 * @return 借用 XString*；非 Display 或未设且无回退返回 NULL。
 */
const XString* XAbstractItemModel_headerDataRole(const XAbstractItemModel* self,
                                                 int section, int orientation,
                                                 int role);
/** @brief 设置表头文本（XString 主版本）。
 * @param self 目标模型。
 * @param section 行列号。
 * @param orientation 方向（0=水平列头，1=垂直行头）。
 * @param value 借用 XString*；可为 NULL（清空）。
 * @return 成功返回 true（并发射 headerDataChanged(orientation,section,
 *         section)，对标 Qt 表头数据变化驱动表头重绘）。
 */
bool XAbstractItemModel_setHeaderData(XAbstractItemModel* self, int section,
                                      int orientation, const XString* value);
/** @brief 设置表头文本（UTF-8 兼容重载，转发主版本）。
 * @param self 目标模型。
 * @param section 行列号（越界返回 false）。
 * @param orientation 方向（0=水平列头，1=垂直行头）。
 * @param value UTF-8 文本借用指针（按 UTF-8 解码后深拷贝）；NULL 等价
 *        清空，函数返回后调用方仍可释放或修改源缓冲区。
 * @return 成功返回 true；解码、内存分配失败或越界返回 false，此时原表头
 *         内容保持不变。
 */
bool XAbstractItemModel_setHeaderData_2(XAbstractItemModel* self, int section,
                                        int orientation, const char* value);

/* ==================== 树形层级（§B2 真树形） ==================== */

/** @brief 父索引值对象（对标 QAbstractItemModel::parent(QModelIndex)，
 *         qabstractitemmodel.h:273；QModelIndex::parent 经本入口解码，
 *         qabstractitemmodel.h:505-506）。
 *
 *         内部从 m_nodes 表按索引的 internalId 取父节点；父为根返回无效
 *         索引（QModelIndex()）；平铺模型无树节点 ⇒ 恒无效（parent()
 *         不再恒 -1 而是返回无效 QModelIndex，与 Qt 同义：根级子项的父是
 *         无效索引）。
 *
 * @param self 目标模型；可为 NULL（返回无效索引）。
 * @param index 子索引值对象（借用其 model/internalId），可为 NULL。
 * @return 父 XModelIndex 值；根/无模型/节点未登记返回 XModelIndex_invalid。
 * @warning 返回值是值对象，不含独立内存；其 m_model 借用 self，禁止释放。
 */
XModelIndex XAbstractItemModel_parentIndex(const XAbstractItemModel* self,
                                           const XModelIndex* index);
/** @brief 取子索引值（对标 QAbstractItemModel::index(row,column,parent)，
 *         qabstractitemmodel.h:271 的树形重载）。
 *
 *         parent 无效 ⇒ row<0/col<0 ⇒ 无效；否则在 m_nodes 中查 parentId
 *         匹配、行号匹配、列号匹配（平铺模型 parentId=-1 即根）的节点，命中
 *         返回该节点的 XModelIndex，未命中返回无效索引（标准模型用语）。
 *
 * @param self 目标模型；可为 NULL。
 * @param row 子行号。 @param column 子列号。
 * @param parent 父索引值（借用；NULL 按根处理）。
 * @return 子 XModelIndex 值；无命中/越界返回 XModelIndex_invalid。
 * @warning 返回值 m_model 借用 self，禁止释放。
 * @note   命名为 indexTree 以区别于既有坐标型 XAbstractItemModel_index
 *         (row,col,outRow,outCol)（C 无重载）；对标 Qt index(row,column,parent)。
 */
XModelIndex XAbstractItemModel_indexTree(const XAbstractItemModel* self, int row,
                                         int column, const XModelIndex* parent);
/** @brief 按**父内位置**取子索引（§SP-03 根数据通道的「第 i 可见行」助手）。
 *
 *         indexTree(row,column,parent) 按子节点的 m_row 精确匹配；当子节点
 *         行号不连续（例如根下子行从 (5,0) 起）时，视图可见行 0..n-1 与
 *         m_row 对不上。本入口按 m_row 升序（同值按 internalId 升序）取该
 *         父下**第 position 个**列号匹配的子节点，返回它的 XModelIndex
 *         （internalId 为节点下标）⇒ dataRoleIndex 按 internalId 解析节点
 *         数据。position 越界/无子节点返回无效索引。
 *
 * @param self 目标模型；可为 NULL（无效索引）。
 * @param parent 父索引值（借用；NULL 按根处理，即顶层节点）。
 * @param position 父内位置（0 起；视图可见行号）。
 * @param column 子列号。
 * @return 子 XModelIndex 值；无命中返回 XModelIndex_invalid。
 * @warning 返回值 m_model 借用 self，禁止释放。
 */
XModelIndex XAbstractItemModel_childIndexAt(const XAbstractItemModel* self,
                                            const XModelIndex* parent,
                                            int position, int column);
/** @brief 子索引在父内的位置（`childIndexAt` 的逆查询）。
 *
 *        索引的 internalId 命中 m_nodes 且其父恰为 parent、列号参与父内
 *        排序 ⇒ 返回该节点在同父同列子节点中的位置（m_row 升序、同值
 *        internalId 升序，0 起）；否则返回 -1。视图助手用它校验
 *        `indexTree(row,col,root)` 命中的子节点**位置确实是 row**——子行号
 *        不从 0 连续（如从 (1,0) 起）时，indexTree(1,…) 会命中第二个
 *        子节点却被误当成可见行 1，必须回退到 childIndexAt 按位置取。
 *
 * @param self 目标模型；可为 NULL（-1）。
 * @param parent 父索引值（借用；NULL 按根处理）。
 * @param index 子索引值（借用）。
 * @return 父内位置（>=0）；非该父的子/非法/无模型返回 -1。
 */
int XAbstractItemModel_childPosition(const XAbstractItemModel* self,
                                     const XModelIndex* parent,
                                     const XModelIndex* index);
/** @brief 树形父行号（对标 QAbstractItemModel::parent(index) 的整型口径，
 *         qabstractitemmodel.h:273；保留 (row,col) 平面入口给旧调用方）。
 *
 *         只在**根级**节点（parentId == -1）里按 (row,col) 查；根级节点的
 *         父恒为根 ⇒ 对扁平模型与「已登记节点但传的是根级坐标」两种情形
 *         都返回 -1（既有锁 Test/QtAlign/XAbstractItemModelAlignTest.c
 *         与 xgui_demo_apitest_views.c 的「扁平模型 parent 恒 -1」因此
 *         不会被树结构打破）。要取任意深度的父级用 parentIndex。
 *         〔2026-12-11 MODEL 复核〕本整型便捷入口保持**根级**语义（对标
 *         Qt parent(const QModelIndex&) 的虚分派入口是 parentIndex——
 *         经虚槽 EXAbstractItemModel_Parent 分派、默认体为原 parentIndex
 *         实现；本入口只在根级节点表中按 (row,col) 反查父 id，不是虚槽
 *         入口，命名保持以免破坏既有调用方）。
 * @param self 目标模型。 @param row 子行。 @param col 子列。
 * @return 父行号；根/无父/非根级坐标返回 -1。
 */
int XAbstractItemModel_parent(const XAbstractItemModel* self,
                              int row, int col);
/** @brief 树形行数（对标 QAbstractItemModel::rowCount(parent)，
 *         qabstractitemmodel.h:276 的树形重载）。
 *
 *         parent 无效（根）⇒ 顶层行数 = m_rows；否则统计 m_nodes 中
 *         parentId == parent 的 internalId 的子节点数（层级模型子级行数）。
 *
 * @param self 目标模型；可为 NULL（返回 0）。
 * @param parent 父索引值（借用；NULL 按根处理）。
 * @return 该父下的子行数。
 */
int XAbstractItemModel_rowCountAt(const XAbstractItemModel* self,
                                   const XModelIndex* parent);
/** @brief 树形行数（整型 parent 口径）。
 * @param self 目标模型。 @param parentId 父节点下标；-1=根。
 * @return 该父下子行数。
 */
int XAbstractItemModel_rowCountOfId(const XAbstractItemModel* self,
                                    int parentId);
/** @brief 树形列数（对标 QAbstractItemModel::columnCount(parent)，
 *         qabstractitemmodel.h:277 的树形重载）。
 *
 *         parent 无效（根）⇒ m_cols；层级父下：若有子节点取首子节点列数，
 *         否则 0（对标 Qt 列数取父下子项列宽；本库节点列号恒 0，仅做维度
 *         占位，不阻塞接口）。
 *
 * @param self 目标模型；可为 NULL（返回 0）。
 * @param parent 父索引值（借用；NULL 按根处理）。
 * @return 该父下子列数。
 */
int XAbstractItemModel_columnCountAt(const XAbstractItemModel* self,
                                      const XModelIndex* parent);
/** @brief 树形 hasChildren（对标 QAbstractItemModel::hasChildren(index)，
 *         qabstractitemmodel.h:278 的树形重载）。
 *
 *         parent 无效（根）⇒ rowCount(root)>0 && columnCount(root)>0（退化
 *         为 XAbstractItemModel_hasChildren）；否则 parent 下是否有子节点。
 *
 * @param self 目标模型；可为 NULL（返回 false）。
 * @param parent 父索引值（借用；NULL 按根处理）。
 * @return 有子项返回 true。
 */
bool XAbstractItemModel_hasChildrenAtIndex(const XAbstractItemModel* self,
                                           const XModelIndex* parent);
/** @brief 注册树子节点（§B2 树形构建入口；无 Qt 对应物，由派生模型在
 *         insertRows 等结构操作后调用以维护 m_nodes 表）。
 *
 *         在 m_nodes 追加一个节点（parentId 由 parent 索引的 internalId
 *         解码；parent 无效 ⇒ -1=根），row/col 给定；成功返回 internalId
 *         （即 m_nodes 下标，可作为子索引 internalPointer 编码）。
 *
 * @param self 目标模型；可为 NULL（返回 -1）。**非 const**：本入口写
 *        m_nodes（2026-11-15 返工收口：旧签名误取 const 又经强转改表，
 *        -Wdiscarded-qualifiers 即证）。
 * @param parent 父索引值（借用；NULL 按根处理）。
 * @param row 子行号。 @param col 子列号（层级模型通常 0）。
 * @return 新节点 internalId（>=0）；失败返回 -1。
 * @warning 调用方负责在父节点被移除时同步清理 m_nodes（见
 *          XAbstractItemModel_removeTreeNode）；本入口只追加。
 */
int XAbstractItemModel_appendTreeNode(XAbstractItemModel* self,
                                      const XModelIndex* parent, int row,
                                      int col);
/** @brief 移除树节点（§B2 树形维护；与 appendTreeNode 对称）。
 *
 *         从 m_nodes 移除指定 internalId 的节点，并将其所有后代节点一并
 *         级联移除（保证 m_nodes 始终无悬垂父引用）。移除后表内后续节点
 *         的 internalId 重排，已持有的 XModelIndex 在下次结构变化后失效
 *         （与 Qt 持久索引失效同口径，本库不实现持久索引）。
 *
 * @param self 目标模型；可为 NULL（空操作）。**非 const**：本入口写
 *        m_nodes（2026-11-15 返工收口：与 appendTreeNode 同款签名订正）。
 * @param internalId 待移除节点在 m_nodes 的下标（>=0）。
 * @return 实际移除（含后代）节点数；internalId 无效返回 0。
 */
int XAbstractItemModel_removeTreeNode(XAbstractItemModel* self,
                                      int internalId);

/* ==================== §B2 多角色数据（对标 Qt 6.8 QModelIndex 多角色） ==================== */

/** @brief 取指定角色数据（对标 XModelIndex::data(role) 经 model->data(index,role)；
 *         QModelIndex::data 经本入口，qabstractitemmodel.h:517-518）。
 *
 *         本内存模型 Display(0)/Edit(2) 同通道走 m_cells；其余角色查
 *         m_roleCells 逐角色稀疏表（GAP-05，经 setItemData 写入），无
 *         条目返回 NULL（对齐 Qt 未实现角色 ⇒ QVariant()；稀疏表未写
 *         仍 NULL ⇒ XItemDelegate.c 的 SizeHintRole(13) 依赖非破坏）。
 *
 * @param self 目标模型；可为 NULL（NULL）。
 * @param row 行号。 @param col 列号。 @param role XItemDataRole 编号。
 * @return 借用 `const XString*`；无数据/越界/无模型返回 NULL。
 * @warning 借用指针（模型拥有），禁止释放；随该角色下次写入/结构变化失效。
 */
const XString* XAbstractItemModel_dataRole(const XAbstractItemModel* self,
                                          int row, int col, int role);

/* ---- §SP-03 internalId 索引数据通道（对标 model->data(index,role)） ----
 *  2026-12-05：此前 XModelIndex_data 忽略 m_internalId 直接按 (row,col)
 *  平面格取数 ⇒ 根下子节点行号不落在 0..n-1 时读到的是顶层同号行。
 *  下列入口按索引的 internalId 解析树节点：
 *  - 子节点（parentId>=0）⇒ m_nodeCells（internalId→角色映射，对象拥有）；
 *  - 顶层节点/未登记坐标 ⇒ 回落既有平面 dataRole/setData/setItemData
 *    （平面 (row,col) API 兼容不变）。 */

/** @brief 按索引取角色数据（对标 `model->data(index, role)`；QModelIndex::data
 *         经本入口，qabstractitemmodel.h:517-518）。
 *
 *         索引的 internalId 命中 m_nodes 中同 (row,col) 的**子节点** ⇒ 查
 *         m_nodeCells 逐角色稀疏表（未写 ⇒ NULL，等价 Qt 无效 QVariant）；
 *         否则（顶层节点/未登记坐标/无节点表）⇒ 回落
 *         XAbstractItemModel_dataRole(row,col,role) 平面通道。
 *
 * @param self 目标模型；可为 NULL（NULL）。
 * @param index 索引值（借用；可为 NULL ⇒ NULL）。
 * @param role XItemDataRole 编号。
 * @return 借用 `const XString*`；无数据/越界/无模型返回 NULL。
 * @warning 借用指针（模型拥有），禁止释放；随该角色下次写入/结构变化失效。
 */
const XString* XAbstractItemModel_dataRoleIndex(
    const XAbstractItemModel* self, const XModelIndex* index, int role);

/** @brief 按索引取条目标志（对标 `model->flags(index)`）。
 *
 *         internalId 命中树节点（任意层级）⇒ 基类缺省
 *         Selectable|Enabled（节点存在即可选可用）；未登记坐标 ⇒ 回落
 *         XAbstractItemModel_flags_base(row,col) 平面口径。
 *
 * @param self 目标模型；可为 NULL（NoItemFlags）。
 * @param index 索引值（借用）。
 * @return XItemFlag 位组合。
 */
int XAbstractItemModel_flagsIndex(const XAbstractItemModel* self,
                                  const XModelIndex* index);

/** @brief 按索引写单角色数据（对标 `model->setData(index, value, role)`）。
 *
 *         子节点索引 ⇒ 深拷贝入 m_nodeCells（value==NULL 擦除该角色）；
 *         其余索引 ⇒ Display/Edit 走虚槽 setData、其余角色走 m_roleCells
 *         平面通道（与 setItemData/setData 既有口径一致）。成功后发射
 *         dataChanged（行/列取索引的 row/column；角色位=该 role）。
 *
 * @param self 目标模型；NULL 返回 false。
 * @param index 索引值（借用）。
 * @param role XItemDataRole 编号（负值/超打包边界 fail-closed）。
 * @param value 借用值；NULL 擦除。
 * @return 成功 true；无效索引/越界角色/分配失败 false。
 * @warning value 借用，返回后调用方仍可释放或修改源指针。
 */
bool XAbstractItemModel_setDataRoleIndex(XAbstractItemModel* self,
                                         const XModelIndex* index, int role,
                                         const XString* value);

/** @brief 按索引写多角色数据（对标 `QAbstractItemModel::setItemData(index, roles)`，
 *         qabstractitemmodel.cpp:2086-2103）。
 *
 *         子节点索引 ⇒ 逐角色深拷贝入 m_nodeCells；其余索引 ⇒ 转发既有
 *         XAbstractItemModel_setItemData(row,col,map)（虚槽分派）。任一角色
 *         失败即返回 false（Qt 基类缺省口径）。
 *
 * @param self 目标模型；NULL 返回 false。
 * @param index 索引值（借用）。
 * @param map XMap<int,const XString*>（借用）。
 * @return 全部角色写入成功 true。
 */
bool XAbstractItemModel_setItemDataIndex(XAbstractItemModel* self,
                                         const XModelIndex* index,
                                         const XMap* map);

/** @brief 取全部预定义角色数据映射（对标 QAbstractItemModel::itemData(index)；
 *         **虚槽分派入口**，见虚表槽 EXAbstractItemModel_ItemData；
 *         qabstractitemmodel.cpp:2017-2031；QModelIndex 不承载、经 model）。
 *
 *         Qt 遍历 role < UserRole 逐一 data(index,i)，有效者入表。本库映射为
 *         XMap<int, const XString*>（value 为借用指针，禁止释放；map 由调用方
 *         XClassDelete）。枚举口径（GAP-05 存储面定案，纯存储面、未对本机
 *         Qt 实测——本机无 Qt 探针，不冒充 Qt 对齐）：0..UserRole-1 经
 *         dataRole 统一取（m_cells 与 m_roleCells 两通道天然合并），再追加
 *         m_roleCells 中该格 ≥UserRole 的已存角色去重后入表 ⇒ 写进来的
 *         任意角色可从 itemData 取回。
 *
 * @param self 目标模型；可为 NULL（返回空 map）。
 * @param row 行号。 @param col 列号。
 * @return 新建 XMap<int,const XString*>；调用方用 XClassDelete 释放。
 * @warning map 的 value 是借用 XString*，禁止释放。
 */
XMap* XAbstractItemModel_itemData(const XAbstractItemModel* self, int row,
                                  int col);
/** @brief 批量取角色数据（对标 QAbstractItemModel::multiData(index,span)，
 *         qabstractitemmodel.cpp:3694-3704 + QModelIndex::multiData）。
 *
 *         Qt 先 `Q_ASSERT(checkIndex(index, IndexIsValid))`，再对每个 role
 *         槽 `d.setData(data(index, role))`。本库对 span[i].m_role 调
 *         dataRole 填入 span[i].m_data（借用）；无效索引时各槽置 NULL（不
 *         assert，C 侧以注释约定 [[nodiscard]] 语义）。
 *
 * @param self 目标模型；可为 NULL（各槽置 NULL）。
 * @param row 行号。 @param col 列号。
 * @param span XModelRoleData 槽数组（借用；m_role 输入，m_data 输出）。
 * @param count 槽数量（<=0 空操作）。
 * @warning span[i].m_data 借用指针，禁止释放。
 *  @note 〔2026-12-11 MODEL 复核〕本入口**按虚槽 EXAbstractItemModel_MultiData
 *        分派**（对标 Qt virtual multiData，qabstractitemmodel.h:353）；
 *        默认体为上述实现，派生模型可覆写批量取数。
 */
void XAbstractItemModel_multiData(const XAbstractItemModel* self, int row,
                                  int col, XModelRoleData* span, int count);
/** @brief 写多角色数据（对标 QAbstractItemModel::setItemData(index,roles)；
 *         **虚槽分派入口**，见虚表槽 EXAbstractItemModel_SetItemData；
 *         qabstractitemmodel.cpp:2086-2103）。
 *
 *         Qt 遍历 roles 逐一 setData(index,val,key)，任一失败即返回 false。
 *         本内存模型（GAP-05 起）：Display/Edit(0/2) 仍走 setData 既有同
 *         对象守卫写 m_cells；其余角色深拷贝入 m_roleCells 逐角色稀疏表
 *         （value==NULL 擦除该角色条目）。写入校验 fail-closed：越界格、
 *         负值、超打包边界（row≥2^23/col≥2^24/role≥2^16）一律拒（本仓
 *         定案非 Qt 口径）。成功后发射 dataChanged（role 位掩码=Display|Edit
 *         或对应角色位）。
 *
 * @param self 目标模型。**非 const**（对标 Qt 6.8 qabstractitemmodel.h:289
 *        的非 const setItemData；写 m_cells 必须持可写指针——2026-11-15
 *        返工收口：旧签名误取 const 又经强转写格，-Wdiscarded-qualifiers）。
 * @param row 行号。 @param col 列号。
 * @param map XMap<int,const XString*>（借用；value 为借用 XString*）。
 * @return 全部角色写入成功返回 true；越界/无模型/非法角色/分配失败返回 false。
 */
bool XAbstractItemModel_setItemData(XAbstractItemModel* self, int row,
                                    int col, const XMap* map);
/** @brief 清除全部角色数据（对标 QAbstractItemModel::clearItemData(index)；
 *         **虚槽分派入口**，见虚表槽 EXAbstractItemModel_ClearItemData；
 *         qabstractitemmodel.cpp:2058-2070；6.0 起）。
 *
 *         清单元格文本（m_cells 置 NULL）**并连带清该格 m_roleCells 逐角色
 *         条目**（GAP-05；覆盖 XAbstractItemView.c 拖放 clearItemData 清格
 *         调用，逐角色数据不残留）；成功后发射 dataChanged（role 位掩码=
 *         Display|Edit）。
 *
 * @param self 目标模型。**非 const**（对标 Qt 6.8 qabstractitemmodel.h:290
 *        的非 const clearItemData；写 m_cells 必须持可写指针——2026-11-15
 *        返工收口，与 setItemData 同款签名订正）。
 * @param row 行号。 @param col 列号。
 * @return 成功返回 true；越界/无模型返回 false。
 */
bool XAbstractItemModel_clearItemData(XAbstractItemModel* self, int row,
                                      int col);

/* ==================== §B2 MIME（对标 Qt 6.8 拖放族，模型侧） ==================== */

/* 整个 MIME 族都以 XMimeData 类型出现在签名里，而 XMimeData.h 的全部符号
   （含类型定义，XMimeData.h:35/:48）受 XMIMEDATA_ON 包裹；XGuiConfig.h:1078-1079
   在 XGUI_ON=0 裁剪时会把它置 0 ⇒ 此处必须同步裁剪，否则裁剪构建
   `unknown type name 'XMimeData'` 直接编译失败。 */
#if XMIMEDATA_ON

/** @brief 支持的 MIME 类型（对标 QAbstractItemModel::mimeTypes()；
 *         **虚槽分派入口**，见虚表槽 EXAbstractItemModel_MimeTypes；
 *         qabstractitemmodel.cpp:2116-2122）。
 *
 *         基类缺省返回单元素 { application/x-qabstractitemmodeldatalist }
 *         （与 Qt 同文本）；派生模型重载以扩展。
 *
 * @param self 目标模型；可为 NULL。
 * @return 新建 XStringList（调用方用 XClassDelete 释放）；恒含 1 项。
 * @warning XStringList 元素为新建 XString*，调用方逐个释放或整体 delete。
 */
XStringList* XAbstractItemModel_mimeTypes(const XAbstractItemModel* self);
/** @brief 生成拖放载荷（对标 QAbstractItemModel::mimeData(indexes)；
 *         **虚槽分派入口**，见虚表槽 EXAbstractItemModel_MimeData；
 *         qabstractitemmodel.cpp:2136-2154 + encodeData:2756-2763）。
 *
 *         以 XDataStream（框架已有，对标 Qt QDataStream）按
 *         `(row, col, itemData)` 逐索引编码进 XMimeData 的自定义字段
 *         `application/x-qabstractitemmodeldatalist`。空索引列表或模型无
 *         MIME 类型 ⇒ 返回 NULL（对齐 Qt）。
 *
 * @param self 目标模型；可为 NULL（返回 NULL）。
 * @param rows 索引行号数组（借用；长度 nRows）。
 * @param cols 索引列号数组（借用；长度 nRows）。
 * @param nRows 索引数（<=0 ⇒ 返回 NULL）。
 * @return 新建 XMimeData（调用方用 XClassDelete 释放）；失败返回 NULL。
 * @warning 返回 XMimeData 拥有载荷，调用方释放；内部 MIME 字段按字节透明存。
 */
XMimeData* XAbstractItemModel_mimeData(const XAbstractItemModel* self,
                                       const int* rows, const int* cols,
                                       int nRows);
/** @brief 是否可接收拖放（对标 QAbstractItemModel::canDropMimeData(data,action,row,column,parent)，
 *         qabstractitemmodel.cpp:2165-2171）。
 *
 *         基类仅校验：action 是 supportedDropActions 之一，且 data 至少含
 *         mimeTypes 之一（逐格式查 XMimeData_hasFormat）。row/col/parent
 *         守卫留给派生模型；本基类不做位置语义判定。
 *
 * @param self 目标模型；可为 NULL（false）。
 * @param data 拖放数据（借用；可为 NULL ⇒ false）。
 * @param action XPlatformDragAction 位（Copy/Move/Link；与 Qt DropAction 同值）。
 * @param row 落点行（占位，基类不消费）。
 * @param column 落点列（占位，基类不消费）。
 * @param parent 落点父索引值（借用；占位，基类不消费）。
 * @return 可接收返回 true。
 *  @note 〔2026-12-11 MODEL 复核〕本入口**按虚槽
 *        EXAbstractItemModel_CanDropMimeData 分派**（对标 Qt virtual
 *        canDropMimeData，qabstractitemmodel.h:294）；默认体为上述实现。
 */
bool XAbstractItemModel_canDropMimeData(const XAbstractItemModel* self,
                                        const XMimeData* data, int action,
                                        int row, int column,
                                        const XModelIndex* parent);
/** @brief 执行拖放（对标 QAbstractItemModel::dropMimeData(data,action,row,column,parent)；
 *         **虚槽分派入口**，见虚表槽 EXAbstractItemModel_DropMimeData；
 *         qabstractitemmodel.cpp:2213-2249 + decodeData:2765-2878）。
 *
 *         基类解码 `application/x-qabstractitemmodeldatalist` 的 XDataStream
 *         （row,col,itemData 三元组），按 Qt decodeData 的同款算法把数据写回
 *         模型（插入空行/列、用 setItemData 落盘）。仅受理 CopyAction/MoveAction
 *         （与 Qt 同）；action 不支持/格式不符/数据为空 ⇒ 返回 false。
 *
 * @param self 目标模型；可为 NULL（false）。
 * @param data 拖放数据（借用）。
 * @param action XPlatformDragAction 位。
 * @param row 落点行（-1 或越界 ⇒ 末尾）。
 * @param column 落点列（-1 ⇒ 0）。
 * @param parent 落点父索引值（借用；NULL 按根）。
 * @return 处理成功返回 true。
 * @warning 仅在模型实现了 insertRows/setItemData 时真正生效；平铺内存模型
 *          支持（已接通 insertRows + setItemData）。**非 const**（对标
 *          Qt 6.8 qabstractitemmodel.h:296-297——Qt 6 已把 dropMimeData
 *          从 Qt5 的 const 改为非 const；落盘写模型本就需要可写指针，
 *          2026-11-15 返工收口）。
 */
bool XAbstractItemModel_dropMimeData(XAbstractItemModel* self,
                                     const XMimeData* data, int action,
                                     int row, int column,
                                     const XModelIndex* parent);
/** @brief 支持的拖入动作（对标 QAbstractItemModel::supportedDropActions()，
 *         qabstractitemmodel.cpp:2251-2257；**虚槽分派**——Qt 侧该函数
 *         即 virtual，派生模型可重载给出 Move/Link 位，2026-11-15 B6R
 *         返工从普通函数提为虚槽）。
 *
 *         本族对外唯一公开入口（同 flags_base 契约）：`_base` 只做
 *         空/虚表守卫 + 一次查槽分派，缺省业务在本类 class_init 挂表的
 *         static VXAbstractItemModel_supportedDropActions；派生模型槽内
 *         回落父类口径用 XClass_Parent(XAbstractItemModel,
 *         EXAbstractItemModel_SupportedDropActions, int(*)(const
 *         XAbstractItemModel*))。
 *
 *         基类缺省返回 XPlatformDragAction_Copy（= Qt::CopyAction）。
 * @param self 目标模型；可为 NULL（返回 Copy）。
 * @return XPlatformDragAction 位。
 */
int XAbstractItemModel_supportedDropActions_base(const XAbstractItemModel* self);
/** @brief 支持的拖出动作（对标 QAbstractItemModel::supportedDragActions()，
 *         qabstractitemmodel.cpp:2267-2269；缺省 = supportedDropActions；
 *         **虚槽分派**，同上）。分派入口契约同
 *         XAbstractItemModel_supportedDropActions_base。
 * @param self 目标模型；可为 NULL（返回 Copy）。
 * @return XPlatformDragAction 位。
 */
int XAbstractItemModel_supportedDragActions_base(const XAbstractItemModel* self);
#endif /* XMIMEDATA_ON —— 以下 roleNames 不涉 XMimeData，恒定可用 */
/** @brief 角色名（对标 QAbstractItemModel::roleNames()；
 *         **虚槽分派入口**，见虚表槽 EXAbstractItemModel_RoleNames；
 *         qabstractitemmodel.cpp:2655-2657 + defaultRoleNames:738-752）。
 *
 *         基类缺省返回 Qt 同款 5 个角色名（display/decoration/edit/toolTip/
 *         statusTip/whatsThis 由 defaultRoleNames 全量给出；本库取对齐 Qt
 *         6.8 实测的那几项）。
 *
 * @param self 目标模型；可为 NULL。
 * @return 新建 XMap<int,const char*>（value 为静态字符串常量，禁止释放）；
 *         调用方用 XClassDelete 释放。
 * @warning map 的 value 是静态字符串字面量，禁止释放、禁止改写。
 */
XMap* XAbstractItemModel_roleNames(const XAbstractItemModel* self);

/* ==================== 结构操作（对标 QAbstractItemModel） ==================== */

/** @brief 查询条目标志（对标 QAbstractItemModel::flags；**虚槽分派**）。
 *
 *        本族对外唯一公开入口（2026-11-14 契约收口）：`_base` 只做
 *        空/虚表守卫 + 一次查槽分派，缺省业务在本类 class_init 挂表的
 *        static VXAbstractItemModel_flags；不再有同名无后缀公开入口，
 *        派生模型槽内回落父类口径用 XClass_Parent(XAbstractItemModel,
 *        EXAbstractItemModel_Flags, int(*)(const XAbstractItemModel*,
 *        int, int))。
 *
 *        语义（对齐 Qt 6.8 基类缺省，qabstractitemmodel.h:321）：无效索引
 *        返回 NoItemFlags；有效索引返回 ItemIsSelectable|ItemIsEnabled
 *        （不携带基类缺省的 ItemIsDropEnabled——本库拖放基础设施未建）。
 *        可编辑位由**派生模型重载虚槽**给出（对标 Qt 派生模型在
 *        flags() 里并 ItemIsEditable，如 QStandardItemModel 实测 47=
 *        Selectable|Editable|DragEnabled|DropEnabled|Enabled）；重载方式：
 *        `XCLASS_DEFINE_ENUM` 继承本类虚表并在 class_init 里
 *        `XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Flags, 函数)`。
 *        视图侧编辑门禁另有总闸 XAbstractItemView_itemsEditable（历史
 *        约定，与模型 flags 取并集）。
 *
 * @param self 目标模型；可为 NULL（NULL 一律 NoItemFlags）。
 * @param row 行号。
 * @param col 列号。
 * @return XItemFlag 位组合。
 */
int XAbstractItemModel_flags_base(const XAbstractItemModel* self, int row,
                                  int col);
/** @brief 查询模型是否有条目（对标 QAbstractItemModel::hasChildren 的
 *        扁平收敛：根索引下 行数、列数均大于 0 即有子级；**虚槽分派入口**，
 *        见虚表槽 EXAbstractItemModel_HasChildren）。
 * @param self 目标模型；可为 NULL。
 * @return 有条目返回 true。
 */
bool XAbstractItemModel_hasChildren(const XAbstractItemModel* self);
/** @brief 指定父索引下是否有子条目（对标 hasChildren(index) 的虚函数，
 *        qabstractitemmodel.h:305）。
 *
 *        语义（对齐 Qt 基类缺省）：parent 无效 ⇒ 等价根查询
 *        XAbstractItemModel_hasChildren；parent 有效 ⇒ rowCount(parent) > 0
 *        ——本库为平铺模型（无层级），任何有效索引的 rowCount 恒 0，
 *        故返回 false（与 Qt 平铺模型上 hasChildren(子索引)==false 同）。
 *
 * @param self 目标模型；可为 NULL（false）。
 * @param row 父索引行号。
 * @param col 父索引列号。
 * @return 有子条目返回 true。
 */
bool XAbstractItemModel_hasChildrenAt(const XAbstractItemModel* self,
                                      int row, int col);
/** @brief 在 row 前插入 count 行（对标 QAbstractItemModel::insertRows；
 *        扁平模型的真实现，非虚占位；**虚槽分派入口**，见虚表槽
 *        EXAbstractItemModel_InsertRows）。
 *
 *        新行为空行；row 及其后行整体后移，单元格文本/表头随之搬移。
 *        成功后发射 rowsAboutToBeInserted/rowsInserted(first,last)（闭区间）。
 *
 * @param self 目标模型。
 * @param row 插入位置（0..rowCount；越界或 count<=0 返回 false）。
 * @param count 插入行数。
 * @return 成功返回 true。
 */
bool XAbstractItemModel_insertRows(XAbstractItemModel* self, int row,
                                   int count);
/** @brief 自 row 起移除 count 行（对标 QAbstractItemModel::removeRows；
 *        **虚槽分派入口**，见虚表槽 EXAbstractItemModel_RemoveRows）。
 *
 *        越界部分收敛为移除至模型末尾（本库收敛口径）；成功后发射
 *        rowsAboutToBeRemoved/rowsRemoved(first,last)（闭区间）。
 *
 * @param self 目标模型。
 * @param row 起始行号。
 * @param count 移除行数（<=0 返回 false）。
 * @return 实际移除成功返回 true。
 */
bool XAbstractItemModel_removeRows(XAbstractItemModel* self, int row,
                                   int count);
/** @brief 在 column 前插入 count 列（对标 insertColumns；行为同
 *        insertRows，成功后发射 columnsAboutToBeInserted/columnsInserted
 *        (first,last) 闭区间；**虚槽分派入口**，见虚表槽
 *        EXAbstractItemModel_InsertColumns）。
 * @param self 目标模型。
 * @param column 插入位置（0..columnCount；越界或 count<=0 返回 false）。
 * @param count 插入列数。
 * @return 成功返回 true。
 */
bool XAbstractItemModel_insertColumns(XAbstractItemModel* self, int column,
                                      int count);
/** @brief 自 column 起移除 count 列（对标 removeColumns；行为同
 *        removeRows，成功后发射 columnsAboutToBeRemoved/columnsRemoved
 *        (first,last) 闭区间；**虚槽分派入口**，见虚表槽
 *        EXAbstractItemModel_RemoveColumns）。
 * @param self 目标模型。
 * @param column 起始列号。
 * @param count 移除列数（<=0 返回 false）。
 * @return 实际移除成功返回 true。
 */
bool XAbstractItemModel_removeColumns(XAbstractItemModel* self, int column,
                                      int count);

/* ---- 单行/单列便捷形态（对标 QAbstractItemModel::insertRow/removeRow/
 *      insertColumn/removeColumn，qabstractitemmodel.h:310-313；Qt 为
 *      insertRows(row,1,root) / removeRows(row,1,root) 的内联转发） ---- */

/** @brief 插入一行（对标 insertRow(row)：等价 insertRows(row,1)）。
 * @param self 目标模型。
 * @param row 插入位置（0..rowCount）。
 * @return 成功返回 true。
 */
bool XAbstractItemModel_insertRow(XAbstractItemModel* self, int row);
/** @brief 移除一行（对标 removeRow(row)：等价 removeRows(row,1)）。
 * @param self 目标模型。
 * @param row 起始行号。
 * @return 实际移除成功返回 true。
 */
bool XAbstractItemModel_removeRow(XAbstractItemModel* self, int row);
/** @brief 插入一列（对标 insertColumn(column)：等价 insertColumns(column,1)）。
 * @param self 目标模型。
 * @param column 插入位置（0..columnCount）。
 * @return 成功返回 true。
 */
bool XAbstractItemModel_insertColumn(XAbstractItemModel* self, int column);
/** @brief 移除一列（对标 removeColumn(column)：等价 removeColumns(column,1)）。
 * @param self 目标模型。
 * @param column 起始列号。
 * @return 实际移除成功返回 true。
 */
bool XAbstractItemModel_removeColumn(XAbstractItemModel* self, int column);
/** @brief 按列文本排序行（对标 QAbstractItemModel::sort；**虚槽分派
 *        入口**，见虚表槽 EXAbstractItemModel_Sort）。
 *
 *        语义（**GAP-06 拆分后，2026-11-24**）：本入口只按虚表槽分派
 *        ——基类缺省**空操作**（Qt 同款，qabstractitemmodel.cpp:
 *        2471-2476 "The base class implementation does nothing."）；
 *        「设上就能排」的标准排序由 XStandardItemModel 覆写本槽承载
 *        （按 column 列文本稳定重排整行、GAP-05 逐角色条目跟随、发射
 *        layoutAboutToBeChanged/layoutChanged，hint=VerticalSortHint）。
 *        视图 sortByColumn/表头点击即走本入口 ⇒ 模型是否有序由模型
 *        决定（Qt 契约：setSortingEnabled 要求模型实现 sort）。
 *
 * @param self 目标模型；可为 NULL（空操作）。
 * @param column 排序列（越界由模型实现自行忽略）。
 * @param order 0=升序，非 0=降序（对标 Qt::SortOrder 数值）。
 * @return 无返回值。
 */
void XAbstractItemModel_sort(XAbstractItemModel* self, int column, int order);

/* ==================== 增量取数（对标 QAbstractItemModel::canFetchMore/
 *      fetchMore，qabstractitemmodel.h:325-326） ==================== */

/** @brief 是否还有更多数据可取（对标 canFetchMore(parent)；**虚槽分派
 *        入口**，见虚表槽 EXAbstractItemModel_CanFetchMore）。
 *
 *        基类缺省返回 false（Qt 的 QAbstractItemModel::canFetchMore 缺省
 *        亦 false，qabstractitemmodel.cpp）；本内存模型一次性持有全部
 *        单元格，无增量来源，恒 false。派生模型可按需重载（C 虚表子类）。
 *
 * @param self 目标模型；可为 NULL（false）。
 * @param row 父索引行号（-1=根；平铺模型不使用）。
 * @param col 父索引列号（-1=根）。
 * @return 还有更多数据返回 true。
 */
bool XAbstractItemModel_canFetchMore(const XAbstractItemModel* self,
                                     int row, int col);
/** @brief 取更多数据（对标 fetchMore(parent)；**虚槽分派入口**，见虚表槽
 *        EXAbstractItemModel_FetchMore）。
 *
 *        基类缺省为空操作（Qt 缺省实现不做任何事）；本内存模型无增量
 *        来源，恒空操作。
 *
 * @param self 目标模型；可为 NULL（空操作）。
 * @param row 父索引行号（-1=根）。
 * @param col 父索引列号（-1=根）。
 * @return 无返回值。
 */
void XAbstractItemModel_fetchMore(XAbstractItemModel* self, int row, int col);

/* ==================== 行/列移动（对标 moveRows/moveColumns） ==================== */

/** @brief 在模型内移动一段行（对标 QAbstractItemModel::moveRows，
 *        qabstractitemmodel.h:305-306；**虚槽分派入口**，见虚表槽
 *        EXAbstractItemModel_MoveRows〔2026-11-30 提槽〕——派生模型可
 *        覆写自己的行块搬移；未覆写走基类缺省 = 原实现）。
 *
 *        语义（对齐 Qt 6.8）：源区间 [sourceRow, sourceRow+count) 整体搬到
 *        destinationChild 之前；destinationChild 的下标按**移动前**的模型
 *        解释（Qt 同款）。合法目标位只能是源块**之前**（< sourceRow）或
 *        **之后**（> sourceRow+count）：两端点（== sourceRow /
 *        == sourceRow+count）是空操作，**[sourceRow, sourceRow+count]
 *        区间内部的任何目标位均非法**，三者一律返回 false 且模型不变、
 *        不发信号（Qt `QAbstractItemModelPrivate::allowMove`，
 *        qabstractitemmodel.cpp:2979-2983；文档 :3040-3045 "you must
 *        ensure that the destinationChild is not within the range of
 *        sourceFirst and sourceLast + 1 ... This method returns false"）。
 *        成功后发射 rowsAboutToBeMoved/rowsMoved（first,last,destinationRow）
 *        ——**只此两个信号，不发布局族**（layoutAboutToBeChanged/
 *        layoutChanged 只在 sort 路径；Qt beginMoveRows/endMoveRows 同，
 *        qabstractitemmodel.cpp:3120 / :3155）。Qt 的 sourceParent/
 *        destinationParent 在本库平铺模型下恒为根 ⇒ **跨父移动 N/A**，
 *        形参省去。派生覆写槽必须自带 beginMoveRows/endMoveRows 等价的
 *        两信号成对发射（否则选区跟随与视图刷新都瞎，见虚表槽注释）。
 *
 * @param self 目标模型。
 * @param sourceRow 源起始行（>=0）。
 * @param count 移动行数（>0）。
 * @param destinationChild 目标位置（0..rowCount；不得落在
 *        [sourceRow, sourceRow+count] 内）。
 * @return 实际移动返回 true；越界/空操作/目标位落在源区间内返回 false。
 */
bool XAbstractItemModel_moveRows(XAbstractItemModel* self, int sourceRow,
                                 int count, int destinationChild);
/** @brief 移动一行（对标 QAbstractItemModel::moveRow(sourceRow,
 *        destinationChild)：等价 moveRows(sourceRow, 1, destinationChild)，
 *        qabstractitemmodel.h:314-315）。
 *
 *        目标位按**移动前**下标解释（Qt 同款）；目标 == 源行或源行+1
 *        为空操作 ⇒ false（单行移动无"区间内部"，Qt allowMove 同父判定
 *        qabstractitemmodel.cpp:2979-2983 在 count==1 时等价于这两个端点）。
 *        成功后发射 rowsAboutToBeMoved/rowsMoved
 *        (sourceRow, sourceRow, destinationChild)。Qt 形参里的
 *        sourceParent/destinationParent 在本库平铺模型下恒为根，故省去
 *        （与 moveRows 省父索引同一口径）。
 *
 * @param self 目标模型。
 * @param sourceRow 源行（>=0）。
 * @param destinationChild 目标位置（0..rowCount）。
 * @return 实际移动返回 true；越界/空操作返回 false。
 */
bool XAbstractItemModel_moveRow(XAbstractItemModel* self, int sourceRow,
                                int destinationChild);
/** @brief 在模型内移动一段列（对标 moveColumns，语义同 moveRows，
 *        qabstractitemmodel.h:307-308；**虚槽分派入口**，见虚表槽
 *        EXAbstractItemModel_MoveColumns〔2026-11-30 提槽〕）。
 *
 *        平铺模型按行主序存储：逐行把列块搬到新列位（整列数据随动）。
 *        合法目标位与 moveRows 同（Qt allowMove 同父判定，
 *        qabstractitemmodel.cpp:2979-2983）：只能在源块之前（<
 *        sourceColumn）或之后（> sourceColumn+count）；两端点空操作、
 *        [sourceColumn, sourceColumn+count] 区间内部非法 ⇒ false 且不发
 *        信号。成功后只发 columnsAboutToBeMoved/columnsMoved（不发布局族）；
 *        Qt 的 sourceParent/destinationParent 在平铺模型下恒为根（跨父
 *        N/A），形参省去。派生契约与回落方式同 MoveRows 槽。
 *
 * @param self 目标模型。
 * @param sourceColumn 源起始列（>=0）。
 * @param count 移动列数（>0）。
 * @param destinationChild 目标位置（0..columnCount；不得落在
 *        [sourceColumn, sourceColumn+count] 内）。
 * @return 实际移动返回 true；越界/空操作/目标位落在源区间内返回 false。
 */
bool XAbstractItemModel_moveColumns(XAbstractItemModel* self, int sourceColumn,
                                    int count, int destinationChild);
/** @brief 移动一列（对标 QAbstractItemModel::moveColumn(sourceColumn,
 *        destinationChild)：等价 moveColumns(sourceColumn, 1,
 *        destinationChild)，qabstractitemmodel.h:316-317；Qt 形参的
 *        sourceParent/destinationParent 在平铺模型下恒为根，故省去）。
 *
 *        成功后发射 columnsAboutToBeMoved/columnsMoved(sourceColumn,
 *        sourceColumn, destinationChild)；空操作/越界返回 false（单列
 *        移动无"区间内部"，Qt allowMove 同父判定
 *        qabstractitemmodel.cpp:2979-2983 在 count==1 时等价于这两个端点）。
 *
 * @param self 目标模型。
 * @param sourceColumn 源列（>=0）。
 * @param destinationChild 目标位置（0..columnCount）。
 * @return 实际移动返回 true；越界/空操作返回 false。
 */
bool XAbstractItemModel_moveColumn(XAbstractItemModel* self,
                                   int sourceColumn, int destinationChild);

/* ==================== 搜索（对标 QAbstractItemModel::match） ==================== */

/** @brief 按文本在模型中查找匹配项（对标 QAbstractItemModel::match）。
 *
 *        Qt 返回 QModelIndexList；本库以 (row,column) 平面承载，命中序号
 *        写入调用方数组（outRows/outCols 按命中序号对齐，均可为 NULL 表示
 *        只统计）。**扫描范围对齐 Qt 6.8**（qabstractitemmodel.cpp:2529-
 *        2538）：只扫 start 所在**列**，从 startRow 向下；MatchWrap 到尾
 *        后从第 0 行继续到 startRow-1（不跨列；平铺模型无子树，
 *        MatchRecursive 恒等）。
 *
 *        role 语义：经 dataRole 统一取数（GAP-05 收尾，2026-11-24）——
 *        DisplayRole(0)/EditRole(2) 走单元格文本（本模型 Display/Edit
 *        同通道，同 Qt 缺省模型），其余 role 走逐角色稀疏表
 *        （setItemData 写入）；未写角色等价无效值（空单元格口径：
 *        非 Exactly 模式空 needle 命中、Exactly 不命中，同 Qt 无效
 *        QVariant 语义）。
 *
 *        匹配方式取 flags & MatchTypeMask(0x0F)：MatchExactly 按值相等
 *        （**区分大小写**，Qt 用 QVariant::operator==）；MatchContains/
 *        MatchStartsWith/MatchEndsWith/MatchFixedString 按 cs 比较，缺省
 *        不区分大小写（flags & MatchCaseSensitive 才区分）。
 *        MatchRegularExpression 以 value 为 QRegularExpression pattern
 *        做**部分匹配**（Qt `t.contains(rx)`），MatchWildcard 以
 *        `QRegularExpression::fromWildcard(value, cs,
 *        NonPathWildcardConversion)` 的**完整锚定**语义匹配；两者缺省
 *        不区分大小写，MatchCaseSensitive 位生效；无效 pattern ⇒ 0 条
 *        （不降级成子串匹配）。
 *
 * @param self 目标模型；可为 NULL（0）。
 * @param startRow 起始行（越界按 0 收敛）。
 * @param startCol 起始列（决定扫描列；越界按末列收敛）。
 * @param role XItemDataRole（DisplayRole/EditRole 生效）。
 * @param value 匹配文本（UTF-8 借用；NULL 按空串）。
 * @param flags XMatchFlag 位组合。
 * @param outRows 命中行号输出数组（借用；可 NULL）。
 * @param outCols 命中列号输出数组（借用；可 NULL）。
 * @param maxHits 输出容量（<=0 只统计）。
 * @return 命中总数（可能大于 maxHits 表示输出截断）。
 *  @note 〔2026-12-11 MODEL 复核〕本入口**按虚槽 EXAbstractItemModel_Match
 *        分派**（对标 Qt virtual match，qabstractitemmodel.h:324）；默认体
 *        为上述实现，派生模型可覆写匹配规则。
 */
int XAbstractItemModel_match(const XAbstractItemModel* self, int startRow,
                             int startCol, int role, const char* value,
                             int flags, int* outRows, int* outCols,
                             int maxHits);

/* ==================== 其它基类缺省（对标 QAbstractItemModel 基类实现） ==================== */

/** @brief 条目跨行跨列尺寸（对标 QAbstractItemModel::span，缺省 (1,1)；
 *        **虚槽分派入口**，见虚表槽 EXAbstractItemModel_Span）。
 * @param self 目标模型；可为 NULL（输出 1,1 并返回 false）。
 * @param row 行号。
 * @param col 列号。
 * @param outRowSpan 输出行跨（可空；恒 1）。
 * @param outColSpan 输出列跨（可空；恒 1）。
 * @return 索引有效返回 true。
 */
bool XAbstractItemModel_span(const XAbstractItemModel* self, int row, int col,
                             int* outRowSpan, int* outColSpan);
/** @brief 提交编辑（对标 QAbstractItemModel::submit，缺省 true）。
 *
 *        基类无编辑暂存区，恒成功（Qt 缺省 submit 返回 true、revert 空
 *        操作，qabstractitemmodel.cpp）。
 *
 * @param self 目标模型；可为 NULL（false）。
 * @return true。
 */
bool XAbstractItemModel_submit(XAbstractItemModel* self);
/** @brief 放弃编辑（对标 QAbstractItemModel::revert，缺省空操作）。
 * @param self 目标模型；可为 NULL（空操作）。
 * @return 无返回值。
 */
void XAbstractItemModel_revert(XAbstractItemModel* self);
/** @brief 伙伴索引（对标 QAbstractItemModel::buddy，缺省无效索引；
 *         **虚槽分派入口**，见虚表槽 EXAbstractItemModel_Buddy）。
 *
 *        Qt 缺省返回无效 QModelIndex；本库以 (row,column) 双输出承载，
 *        无效时输出 (-1,-1) 并返回 false（同 XAbstractItemModel_index
 *        的无效约定）。
 *
 * @param self 目标模型；可为 NULL。
 * @param row 行号。
 * @param col 列号。
 * @param outRow 输出伙伴行（可空；无效置 -1）。
 * @param outCol 输出伙伴列（可空；无效置 -1）。
 * @return 有伙伴返回 true（基类恒 false）。
 */
bool XAbstractItemModel_buddy(const XAbstractItemModel* self, int row,
                              int col, int* outRow, int* outCol);

/* ==================== 重置协议（对标 beginResetModel/endResetModel） ==================== */

/** @brief 模型重置前置通知（对标 QAbstractItemModel::beginResetModel）。
 *
 *        发射 modelAboutToBeReset，随即 modelReset 由
 *        XAbstractItemModel_endResetModel 发射（Qt 的 begin/end 配对协议）。
 *        只发信号、不改数据（Qt 同：数据清理由具体模型在两步之间完成）。
 *
 * @param self 目标模型；可为 NULL（不发射）。
 * @return 无返回值。
 */
void XAbstractItemModel_beginResetModel(XAbstractItemModel* self);
/** @brief 模型重置后置通知（对标 QAbstractItemModel::endResetModel）。
 *
 *        发射 modelReset，视图清空缓存/当前索引（本库视图经
 *        modelReset 信号接刷新槽）。
 *
 * @param self 目标模型；可为 NULL（不发射）。
 * @return 无返回值。
 */
void XAbstractItemModel_endResetModel(XAbstractItemModel* self);

/* ==================== 信号（对标 QAbstractItemModel） ==================== */

/**
 * @brief dataChanged(topLeftRow,topLeftCol,bottomRightRow,bottomRightCol,
 *        roles) 信号（单元格数据变化时发射）。
 *
 *        载荷形状对齐 Qt 6.8（qabstractitemmodel.h:356）：
 *        `dataChanged(const QModelIndex &topLeft, const QModelIndex
 *        &bottomRight, const QList<int> &roles)` ⇒ 本库以 5 个 int 承载：
 *        左上 (row,col)、右下 (row,col)、角色位掩码。**前两个参数仍是
 *        左上角**，单格写入时右下==左上（既有按前两参读取的槽无需改动）。
 *
 *        roles 编码：位 N = 角色 N 变化（如 DisplayRole=0、EditRole=2 ⇒
 *        0x5）；0 表示“未指明角色”（对齐 Qt 空 roles 列表 = 全部角色）。
 *
 * @param self 目标模型；可为 NULL，NULL 时不发射、仅返回信号标识。
 * @param topRow 变化区间左上角行号。
 * @param topCol 变化区间左上角列号。
 * @param bottomRow 变化区间右下角行号。
 * @param bottomCol 变化区间右下角列号。
 * @param roles 角色位掩码（见上）。
 * @return 信号标识借用指针（内部存储，不得释放、不得解引用）。
 */
void* XAbstractItemModel_dataChanged_signal(XAbstractItemModel* self,
                                            int topRow, int topCol,
                                            int bottomRow, int bottomCol,
                                            int roles);
/** @brief modelReset() 信号（模型整体重置后发射；对标 modelReset）。 */
void* XAbstractItemModel_modelReset_signal(XAbstractItemModel* self);
/** @brief modelAboutToBeReset() 信号（重置前置；对标 modelAboutToBeReset）。 */
void* XAbstractItemModel_modelAboutToBeReset_signal(XAbstractItemModel* self);
/** @brief layoutAboutToBeChanged(hint) 信号（布局重排前置；对标
 *        QAbstractItemModel::layoutAboutToBeChanged(parents, hint)，
 *        qabstractitemmodel.h:360）。
 *
 *        载荷为单 int：XLayoutChangeHint（Qt 的 parents 列表形参在本库
 *        无持久索引承载，省去；hint 即 Qt 的末位形参）。发射点：
 *        XStandardItemModel 的排序（VerticalSortHint，GAP-06 拆分后
 *        sort 本体在标准模型）、基类 move 族之外的布局段（同传
 *        VerticalSortHint 或 NoLayoutChangeHint——Qt 的 moveRows/
 *        moveColumns 只发 rowsMoved/columnsMoved，不发布局族信号，
 *        本库同）。
 *
 * @param self 目标模型；可为 NULL，NULL 时不发射、仅返回信号标识
 *        （**不读取 hint**，XSignal 以单参 NULL 调用的既有契约）。
 * @param hint XLayoutChangeHint 取值。
 * @return 信号标识借用指针（内部存储，不得释放、不得解引用）。
 */
void* XAbstractItemModel_layoutAboutToBeChanged_signal(
    XAbstractItemModel* self, int hint);
/** @brief rowsAboutToBeInserted(first,last) 信号（插入前置）。
 * @note 载荷 (first,last) 为**闭区间**（Qt rowsAboutToBeInserted(parent,
 *       first, last)）；rowsInserted 同形。
 */
void* XAbstractItemModel_rowsAboutToBeInserted_signal(
    XAbstractItemModel* self, int first, int last);
/** @brief rowsAboutToBeRemoved(first,last) 信号（移除前置；闭区间）。 */
void* XAbstractItemModel_rowsAboutToBeRemoved_signal(
    XAbstractItemModel* self, int first, int last);
/** @brief columnsAboutToBeInserted(first,last) 信号（插入前置；闭区间）。 */
void* XAbstractItemModel_columnsAboutToBeInserted_signal(
    XAbstractItemModel* self, int first, int last);
/** @brief columnsAboutToBeRemoved(first,last) 信号（移除前置；闭区间）。 */
void* XAbstractItemModel_columnsAboutToBeRemoved_signal(
    XAbstractItemModel* self, int first, int last);
/** @brief rowsInserted(first,last) 信号（行插入后发射；闭区间）。
 * @param self 目标模型；可为 NULL，NULL 时不发射、仅返回信号标识。
 * @param first 插入区间首行（含）。
 * @param last 插入区间末行（含）。
 * @return 信号标识借用指针（内部存储，不得释放、不得解引用）。
 */
void* XAbstractItemModel_rowsInserted_signal(XAbstractItemModel* self,
                                             int first, int last);
/** @brief rowsRemoved(first,last) 信号（行移除后发射；闭区间）。 */
void* XAbstractItemModel_rowsRemoved_signal(XAbstractItemModel* self,
                                            int first, int last);
/** @brief headerDataChanged(orientation,first,last) 信号（表头数据变化时
 *        发射；对标 QAbstractItemModel::headerDataChanged 信号，
 *        qabstractitemmodel.h:358）。
 *
 *        发射点：setHeaderData 落库成功后（first==last==section，单段
 *        口径）。QHeaderView 侧经 XHeaderView_setModel 接线本信号驱动
 *        表头重绘（对标 Qt 模型信号 → QHeaderView::headerDataChanged
 *        槽链路）。
 *
 * @param self 目标模型；可为 NULL，NULL 时不发射、仅返回信号标识。
 * @param orientation 方向（0=水平列头，1=垂直行头）。
 * @param first 变化首段号。
 * @param last 变化末段号。
 * @return 信号标识借用指针（内部存储，不得释放、不得解引用）。
 */
void* XAbstractItemModel_headerDataChanged_signal(XAbstractItemModel* self,
                                                  int orientation, int first,
                                                  int last);
/** @brief columnsInserted(first,last) 信号（列插入后发射；闭区间）。 */
void* XAbstractItemModel_columnsInserted_signal(XAbstractItemModel* self,
                                                int first, int last);
/** @brief columnsRemoved(first,last) 信号（列移除后发射；闭区间）。 */
void* XAbstractItemModel_columnsRemoved_signal(XAbstractItemModel* self,
                                               int first, int last);
/** @brief rowsAboutToBeMoved(first,last,destinationRow) 信号（行移动前置；
 *        对标 rowsAboutToBeMoved(parent,start,end,destParent,destRow)）。
 * @note 本库无父索引（平铺模型），载荷省去两个 parent 参数（3 int）。
 */
void* XAbstractItemModel_rowsAboutToBeMoved_signal(XAbstractItemModel* self,
                                                   int first, int last,
                                                   int destinationRow);
/** @brief rowsMoved(first,last,destinationRow) 信号（行移动后发射）。 */
void* XAbstractItemModel_rowsMoved_signal(XAbstractItemModel* self, int first,
                                          int last, int destinationRow);
/** @brief columnsAboutToBeMoved(first,last,destinationColumn) 信号。 */
void* XAbstractItemModel_columnsAboutToBeMoved_signal(
    XAbstractItemModel* self, int first, int last, int destinationColumn);
/** @brief columnsMoved(first,last,destinationColumn) 信号。 */
void* XAbstractItemModel_columnsMoved_signal(XAbstractItemModel* self,
                                             int first, int last,
                                             int destinationColumn);
/** @brief layoutChanged(hint) 信号（条目布局重排后发射；对标
 *        QAbstractItemModel::layoutChanged(parents, hint)，
 *        qabstractitemmodel.h:359；载荷与发射点口径见
 *        layoutAboutToBeChanged(hint)）。
 * @param self 目标模型；可为 NULL，NULL 时不发射、仅返回信号标识。
 * @param hint XLayoutChangeHint 取值。
 * @return 信号标识借用指针（内部存储，不得释放、不得解引用）。
 */
void* XAbstractItemModel_layoutChanged_signal(XAbstractItemModel* self,
                                              int hint);

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XABSTRACTITEMMODEL_H */
