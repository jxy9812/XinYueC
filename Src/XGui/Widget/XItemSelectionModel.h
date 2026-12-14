/**
 * @file       XItemSelectionModel.h
 * @brief      XItemSelectionModel 条目选择模型（对标 Qt 6.8 QItemSelectionModel）。
 * @details    维护 (row,col) 平面索引的选中集合与当前索引；供
 *             XAbstractItemView/XTableView/XTableWidget 使用。
 *             [§selrange 2026-11-16] 事实源改为 Qt 同款**范围表命令历史**
 *             （ranges + currentSelection/currentCommand + finalize），复用
 *             §B2 的 XItemSelection/XItemSelectionRange 值类型；旧的
 *             (row<<16)|col 平铺集降为派生镜像（绘制/读热路径快速通道，
 *             与 §B4 的 R×C 位图快照职责分离、不互相顶掉）。
 * @note       模块总开关 XTABLEWIDGET_ON；XObject 派生。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XITEMSELECTIONMODEL_H
#define XITEMSELECTIONMODEL_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XObject.h"
#include "XAbstractItemModel.h"
#include "XVector.h"
#include "XItemSelection.h" /* §selrange 范围表复用 B2 值类型（merge/split/
                               * intersects 已落码，禁止重写）。 */

#if XWIDGET_ON && XTABLEWIDGET_ON

/**
 * @brief 选择命令位（对标 Qt 6.8 QItemSelectionModel::SelectionFlag，
 *        数值与 Qt 逐一一致：qitemselectionmodel.h:108-120）。
 *
 *        语义（对齐 Qt 6.8 qitemselectionmodel.cpp:1284-1330）：
 *        - Clear：先清空既有选区再施加后续命令（ClearAndSelect =
 *          Clear|Select）。
 *        - Select：把目标格并入选区（已选中为幂等，无变化不发射）。
 *        - Deselect：把目标格移出选区（未选中为幂等）。
 *        - Toggle：逐格翻转选中态（Qt 的 ToggleCurrent 同理）。
 *        - Current：仅表示"当前项相关的选择"（Qt 用它区分当前选择缓冲
 *          与常规选区）；本库平铺模型的选择集合与当前索引分离承载，
 *          Current 不改变集合内容，仅作为命令修饰位透传。
 *        - Rows / Columns：把目标格展开为整行 / 整列（对标 Qt 的
 *          expandSelection，qitemselectionmodel.cpp:1309-1311）。
 *        - NoUpdate：不改变任何状态（Qt 的空操作命令）。
 */
typedef enum XItemSelectionModelSelectionFlag
{
    XItemSelectionModelSelectionFlag_NoUpdate = 0x0000, /**< 不更新（空操作）。 */
    XItemSelectionModelSelectionFlag_Clear = 0x0001,    /**< 先清空既有选区。 */
    XItemSelectionModelSelectionFlag_Select = 0x0002,   /**< 并入选区。 */
    XItemSelectionModelSelectionFlag_Deselect = 0x0004, /**< 移出选区。 */
    XItemSelectionModelSelectionFlag_Toggle = 0x0008,   /**< 逐格翻转选中态。 */
    XItemSelectionModelSelectionFlag_Current = 0x0010,  /**< 当前项相关选择。 */
    XItemSelectionModelSelectionFlag_Rows = 0x0020,     /**< 展开为整行。 */
    XItemSelectionModelSelectionFlag_Columns = 0x0040,  /**< 展开为整列。 */
    XItemSelectionModelSelectionFlag_SelectCurrent = 0x0012, /**< Select|Current。 */
    XItemSelectionModelSelectionFlag_ToggleCurrent = 0x0018, /**< Toggle|Current。 */
    XItemSelectionModelSelectionFlag_ClearAndSelect = 0x0003 /**< Clear|Select。 */
} XItemSelectionModelSelectionFlag;

/* ==================== 类定义 ==================== */
XCLASS_DEFINE_BEGING(XItemSelectionModel)
/**
 * @brief      选择命令施加虚槽（对标 QItemSelectionModel::select
 *             **virtual**，qitemselectionmodel.h:153）。
 * @details    Qt 6.8 的 select（单索引重载）是 public slot 且带 virtual ⇒
 *             派生选择模型可按 Qt 方式覆写选择策略。本框架 2026-11-21
 *             把它从普通函数提为虚槽（此前不在虚表 ⇒ 派生类无法覆写，
 *             矩阵 §2 登记的能力面缺口）。
 *             @note  Qt 的**区间重载** `select(const QItemSelection&, flags)`
 *             （qitemselectionmodel.h:154）对应 X 的
 *             `XItemSelectionModel_selectSelection`，**本批未提为虚槽**
 *             （不在本批清单内，仍是普通函数）。
 *             - **Qt 缺省语义**：未绑定模型时为空操作（Qt 原文告警后
 *               return，qitemselectionmodel.cpp:1284-1290）；command ==
 *               NoUpdate 为空操作；Rows/Columns 先展开为整行/整列；
 *               Clear 先清空既有选区；Select/Deselect/Toggle 逐格并入/
 *               移出/翻转；仅集合实际变化时发射一次 selectionChanged。
 *             - **派生如何回落**：槽内用
 *               `XClass_Parent(XItemSelectionModel, EXItemSelectionModel_
 *               Select, bool(*)(XItemSelectionModel*,int,int,int))` 调基类
 *               缺省口径（查基类虚表槽，不经派生重载）。
 *             - 对外入口 `XItemSelectionModel_select` 保持函数名与签名
 *               不变，只把内部实现改为「查槽分派」。
 * @note       槽位号**追加在虚表枚举末尾**（既有槽位序不变）。
 */
XCLASS_DEFINE_ENUM(XItemSelectionModel, Select) = XCLASS_VTABLE_GET_SIZE(XObject),
/**
 * @brief      设置当前索引虚槽（对标 QItemSelectionModel::setCurrentIndex
 *             **virtual**，qitemselectionmodel.h:152）。
 * @details    Qt 6.8 的 setCurrentIndex 是 public slot 且带 virtual ⇒
 *             派生选择模型可覆写「当前项迁移」策略。本框架 2026-11-21
 *             把它从普通函数提为虚槽（此前不在虚表 ⇒ 派生类无法覆写）。
 *             - **Qt 缺省语义**：未绑定模型时为空操作（qitemselectionmodel.
 *               cpp:1392-1395）；索引与当前索引相同时仍按 command 施加
 *               选择命令、随后返回、**不发射** currentChanged 族；索引
 *               变化时先写当前索引、再施加选择命令（其 selectionChanged
 *               先于 currentChanged），最后发射 currentChanged 及行/列
 *               分别变化时的 currentRowChanged/currentColumnChanged。
 *             - **派生如何回落**：槽内用
 *               `XClass_Parent(XItemSelectionModel,
 *               EXItemSelectionModel_SetCurrentIndex,
 *               void(*)(XItemSelectionModel*,int,int,int))` 调基类缺省。
 *             - 对外入口 `XItemSelectionModel_setCurrentIndex` 保持函数名
 *               与签名不变，只把内部实现改为「查槽分派」。
 * @note       Qt 的 setCurrentIndex 内部调用的是**虚函数** select
 *             （qitemselectionmodel.cpp:1398/1401）⇒ 本框架基类缺省
 *             实现同样经分派入口 `XItemSelectionModel_select` 施加选择
 *             命令（派生覆写 select 后同样被触发）。
 */
XCLASS_DEFINE_ENUM(XItemSelectionModel, SetCurrentIndex),
/**
 * @brief      区间选择虚槽（对标 QItemSelectionModel::select(const QItemSelection &,
 *             SelectionFlags) **virtual**，qitemselectionmodel.h:154）。
 * @details    Qt 6.8 的区间版 select 是 public slot 且带 virtual ⇒ 派生选择
 *             模型可覆写「区间选择」策略。本框架 2026-11-21 把它从普通函数
 *             提为虚槽（此前不在虚表 ⇒ 派生类无法覆写；且矩阵里 `select`
 *             条目把**两个重载合在一行**，只提第一重载时该行只闭合一半）。
 *             - **Qt 缺省语义**：未绑定模型时为空操作；`NoUpdate` 也空操作；
 *               否则按区间逐格施加命令（Select/Deselect/Toggle/Clear/Rows/
 *               Columns），集合真变化时单发 `selectionChanged`。
 *             - 分派入口 `XItemSelectionModel_selectSelection` 保持函数名
 *               与签名不变，只把内部实现改为「查槽分派」；基类缺省 =
 *               `VXItemSelectionModel_selectSelection`（与提槽前逐条等价）；
 *               派生可用
 *               `XClass_Parent(XItemSelectionModel,
 *               EXItemSelectionModel_SelectSelection,
 *               bool(*)(XItemSelectionModel*,int,int,int,int,int))` 回落父类。
 */
XCLASS_DEFINE_ENUM(XItemSelectionModel, SelectSelection),
XCLASS_DEFINE_END(XItemSelectionModel)

/** @brief 选择模型对象；m_base 必须是第一个成员（嵌 XObject）。
 *  @note [§selrange 2026-11-16] 范围表改造：对齐 Qt 6.8
 *        QItemSelectionModelPrivate（qitemselectionmodel_p.h:80-83）引入
 *        `ranges`/`currentSelection`/`currentCommand` 三段命令历史，命令
 *        事实源改为范围表；`m_selected` 平铺集降为**派生快速通道镜像**
 *        （绘制热路径 isSelected/selectedIndexes 仍 O(1)/O(N)，由每次
 *        命令收尾从范围表重建，职责不互相顶掉）。新增字段一律**尾部追加**
 *        并用 `XItemSelection_init` 显式清零（结构体初值铁律 + MSVC /RTC1）。
 */
typedef struct XItemSelectionModel
{
    XObject m_base;          /**< 基类成员；必须是第一个，由 XClass 管理。 */
    /* ---- 指针组（8 字节对齐，置顶） ---- */
    XVector* m_selected;     /**< 选中索引集合（int64 键：row<<32 | col，拥有）；
                               *  §selrange：范围表的派生镜像（绘制/读热路径）。 */
    XAbstractItemModel* m_model; /**< 绑定模型（借用；对标
                                      QItemSelectionModel::model()；可 NULL）。 */
    /* ---- 2 字节组 ---- */
    int16_t m_currentRow;    /**< 当前行；-1=无（负值哨兵，故有符号）。 */
    int16_t m_currentCol;    /**< 当前列；-1=无。 */
    /* ---- [§selrange 2026-11-16] 范围表三段（尾部追加） ---- */
    XItemSelection m_ranges;           /**< 已 finalize 的固化范围表（事实源；
                                         *   XItemSelection 值对象，须 init/deinit）。 */
    XItemSelection m_currentSelection;  /**< 当前命令的选区（未 finalize；
                                         *   对标 Qt d->currentSelection）。 */
    int m_currentCommand;              /**< 当前命令（对标 Qt d->currentCommand，
                                       *   缺省 NoUpdate=0）。 */
    /* ---- 尾部追加（2026-11-21） ---- */
    uint8_t m_quiet : 1;                /**< 静默窗口闸：批量迁移（排序后的
                                       *   选区/当前索引重映射）期间**不发
                                       *   射任何选择/当前信号**——对标 Qt
                                       *   持久索引迁移的静默口径
                                       *   （qitemselectionmodel.cpp:1005-1057
                                       *   的 layoutChanged 只重排不发信号）。 */
    /* ---- 尾部追加（2026-11-30 move 选区跟随） ---- */
    int m_moveFirst;          /**< aboutTo 槽记录的源块首（rows/columns
                               *   AboutToBeMoved 载荷 first；诊断用，
                               *   映射以 moved 槽自身载荷为准）。 */
    int m_moveLast;           /**< aboutTo 槽记录的源块末（闭区间）。 */
    int m_moveDest;           /**< aboutTo 槽记录的目标插入位（移动前
                               *   下标语义，与 moved 载荷同形）。 */
    uint8_t m_movePending : 1; /**< aboutTo 已见、moved 未收口的在途标记
                               *   （moved 槽收口时清零；异常时序下
                               *   moved 无 pending 也照常映射）。 */
} XItemSelectionModel;

/* ==================== 生命周期 ==================== */

XVtable* XItemSelectionModel_class_init(void);
/** @brief 初始化选择模型。 @param self 目标对象；不可为 NULL。 */
void XItemSelectionModel_init(XItemSelectionModel* self);
/** @brief 使用指定内存类型创建选择模型。
 * @param memory 内存类型。 @return 新建对象；失败 NULL。 */
XItemSelectionModel* XItemSelectionModel_create_ex(XMemoryType memory);
#define XItemSelectionModel_create() \
    XItemSelectionModel_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)

/* ==================== 选择操作 ==================== */

/** @brief 按选择命令施加于单个条目（对标 select(const QModelIndex&,
 *        SelectionFlags)；qitemselectionmodel.h:153）。
 *
 *        语义（对齐 Qt 6.8 qitemselectionmodel.cpp:1284-1330）：
 *        **未绑定模型时为空操作**（Qt 原文 `if (!d->model.value()) {
 *        qWarning("...Selecting when no model has been set will result in
 *        a no-op."); return; }`；gap 164）；
 *        command == NoUpdate 时为空操作；Rows/Columns 先把目标格展开为
 *        整行/整列（对标 Qt expandSelection）；Clear 先清空既有选区；
 *        Select/Deselect/Toggle 逐格并入/移出/翻转（已处于目标态为
 *        幂等）。仅集合实际变化时发射一次 selectionChanged（对标 Qt
 *        单次发射）。
 *
 * @param self 目标对象。
 * @param row 行号（>=0）。
 * @param col 列号（>=0）。
 * @param command XItemSelectionModelSelectionFlag 位组合。
 * @return 集合变化返回 true。
 * @note 〔2026-11-21 开放〕本入口是**虚槽**的分派口（虚表槽
 *       `EXItemSelectionModel_Select`，对标 Qt 的 virtual select，
 *       qitemselectionmodel.h:153）：派生选择模型覆写该槽后，本入口
 *       转发到派生实现；未覆写时走基类缺省（`VXItemSelectionModel_
 *       select`，语义与提槽前逐条等价）。
 */
bool XItemSelectionModel_select(XItemSelectionModel* self, int row, int col,
                                int command);
/** @brief 按选择命令施加于矩形区间（对标 select(const QItemSelection&,
 *        SelectionFlags)；qitemselectionmodel.h:154）。
 *
 *        语义（对齐 Qt 6.8 qitemselectionmodel.cpp:1284-1330，§selrange
 *        命令历史改造）：区间归一后构造单矩形选区，走
 *        `old = ranges + merge(currentSelection,currentCommand)` → Clear →
 *        非 Current 时 finalize → 更新 currentSelection/currentCommand →
 *        `newSelection = ranges + merge(currentSelection,currentCommand)`
 *        的 Qt 同款流程。范围表（而非平铺集）为事实源，L 形/十字形的
 *        切分由命令历史决定；逐格 O(N²) 查重路径已退役（矩形 merge
 *        O(R)，R=范围数）。仅 old/new 范围表实际不等时发射一次
 *        selectionChanged（对标 Qt emitSelectionChanged:1901-1907）。
 *
 * @param self 目标对象。
 * @param topRow 区间首行。
 * @param leftCol 区间首列。
 * @param bottomRow 区间末行。
 * @param rightCol 区间末列。
 * @param command XItemSelectionModelSelectionFlag 位组合。
 * @return 集合变化返回 true。
 */
bool XItemSelectionModel_selectSelection(XItemSelectionModel* self, int topRow,
                                         int leftCol, int bottomRow,
                                         int rightCol, int command);
/* 注：整行/整列选择的 Qt 形态是 QTableView::selectRow/selectColumn
 * （qtableview.h:87-88），QItemSelectionModel 侧无此方法；2026-11-13
 * P2-41/42 已删本类的 selectRow/selectColumn，等价写法——
 *   整行：XItemSelectionModel_selectSelection(sm, row, 0, row,
 *         XAbstractItemModel_columnCount(model) - 1, Select)；
 *   整列：XItemSelectionModel_selectSelection(sm, 0, column,
 *         XAbstractItemModel_rowCount(model) - 1, column, Select)。 */
/** @brief 查询条目是否选中。
 * @param self 目标对象。
 * @param row 行号。
 * @param col 列号。
 * @return 选中返回 true。
 */
bool XItemSelectionModel_isSelected(const XItemSelectionModel* self,
                                    int row, int col);
/** @brief 清空全部选中（对标 QItemSelectionModel::clearSelection）。
 *
 *        语义（对齐 Qt 6.8 qitemselectionmodel.cpp:1369-1376）：仅清
 *        选择集合，**当前索引保持不变**（同 Qt）。
 *
 * @param self 目标对象。
 * @return 有变化返回 true（并发射 selectionChanged）。
 */
bool XItemSelectionModel_clearSelection(XItemSelectionModel* self);
/**
 * @brief 以给定坐标集**静默批量重建**选中集合（对标 Qt 6.8
 *        QAbstractItemModel::changePersistentIndexList 的 O(n) 批量迁移，
 *        qabstractitemmodel.cpp:2228-2260）。
 *
 * @details 语义：清空既有选中集合后按 (rows[i], cols[i]) **保序批量
 *          装载**，尾部集合有实际变化时发射**一次** selectionChanged。
 *          与 select/selectSelection 的差别：装载不做逐格查重（调用方
 *          保证坐标集自身无重复——持久迁移/裁剪/重映射产物天然满足），
 *          负坐标整格跳过。供表格维度变更/排序的选区跟随路径使用
 *          （XTableWidget 的 remap/trim/permutation 三处，§B4 返工③④①）。
 *          [§selrange] 范围表同步重建：坐标按 (row,col) 升序排序后按 Qt
 *          `mergeIndexes`（qitemselectionmodel.cpp:920-979）的「先合并同行
 *          连续列段、再合并同跨度连续行」口径压成无重叠矩形装入 m_ranges；
 *          currentSelection/currentCommand 清空。平铺镜像与范围表同源。
 *
 * @param self 目标对象。
 * @param rows 行号数组（长度 >= n；负值该格跳过）。
 * @param cols 列号数组（长度 >= n；负值该格跳过）。
 * @param n    装载格数。
 * @return 集合有实际变化返回 true（含「非空→空」）。
 */
bool XItemSelectionModel_rebuildSelection(XItemSelectionModel* self,
                                          const int* rows, const int* cols,
                                          int n);
/**
 * @brief 开关**静默窗口**（批量迁移期间不发射任何选择/当前信号）。
 *
 * @details 对标 Qt 持久索引迁移的静默口径：QItemSelectionModel 在
 *          `_q_layoutChanged`（竖排提示分支 mergeRowLengths，
 *          qitemselectionmodel.cpp:1005-1057）里**只重排 ranges 与
 *          currentSelection、不发任何信号** ⇒ 排序（垂直重排）后
 *          「选中的还是同一个条目」但监听者收不到选择变化。
 *          本框架的排序迁移路径（列表/树控件 sortItems）在搬运选区与
 *          当前索引期间置此闸 ⇒ 迁移静默、迁移完恢复。
 *
 * @param self  目标对象。
 * @param quiet true=进入静默窗口；false=恢复发射。
 */
void XItemSelectionModel_setQuiet(XItemSelectionModel* self, bool quiet);
/** @brief 清空选中与当前索引（对标 QItemSelectionModel::clear）。
 *
 *        语义（对齐 Qt 6.8 qitemselectionmodel.cpp:1335-1339）：
 *        clear = clearSelection() + clearCurrentIndex()（两者各自发射
 *        对应信号）。
 *
 * @param self 目标对象。
 * @return 选择集合有变化返回 true。
 */
bool XItemSelectionModel_clear(XItemSelectionModel* self);
/** @brief 查询是否有选中条目（对标 hasSelection）。 @param self 目标对象。 @return 有选中返回 true。 */
bool XItemSelectionModel_hasSelection(const XItemSelectionModel* self);
/** @brief 查询选中条目数。 @param self 目标对象。 @return 选中数。 */
int XItemSelectionModel_selectedCount(const XItemSelectionModel* self);
/**
 * @brief 查询某行是否**整行**选中（对标 QItemSelectionModel::isRowSelected）。
 *
 *        语义（对齐 Qt 6.8 qitemselectionmodel.cpp:isRowSelected 与实测）：
 *        需绑定模型取列数，且 [0, columnCount) 每格都在选区内才返回
 *        true；只选中行内一部分 ⇒ false（本机 Qt 6.8.0 实测：3 列表选中
 *        2 格时 isRowSelected=false）。未绑定模型、空模型（列数 0）、
 *        行号越界或为负一律 false（实测：无模型时恒 false）。
 *
 * @param self 目标对象。
 * @param row 行号（>=0）。
 * @return 整行选中返回 true。
 */
bool XItemSelectionModel_isRowSelected(const XItemSelectionModel* self,
                                       int row);
/**
 * @brief 查询某列是否**整列**选中（对标 QItemSelectionModel::isColumnSelected）。
 *
 *        语义同 isRowSelected 的对称面：需绑定模型取行数，[0, rowCount)
 *        每格都在选区内才返回 true；未绑定模型/空模型/越界一律 false。
 *
 * @param self 目标对象。
 * @param column 列号（>=0）。
 * @return 整列选中返回 true。
 */
bool XItemSelectionModel_isColumnSelected(const XItemSelectionModel* self,
                                          int column);
/**
 * @brief 查询某行是否**有任一格**选中（对标 QItemSelectionModel::
 *        rowIntersectsSelection）。
 *
 *        语义（对齐 Qt 6.8）：与 isRowSelected 的区别是"相交即可"——
 *        行内任一选中格即 true（本机实测：行内选 2/3 格 ⇒ isRowSelected
 *        为 false 而 rowIntersectsSelection 为 true）。不要求绑定模型；
 *        未绑定模型时选区必空（Qt 对空模型的 select 是空操作）⇒ false。
 *
 * @param self 目标对象。
 * @param row 行号（>=0）。
 * @return 行内有选中格返回 true。
 */
bool XItemSelectionModel_rowIntersectsSelection(const XItemSelectionModel* self,
                                                int row);
/**
 * @brief 查询某列是否有任一格选中（对标 columnIntersectsSelection）。
 * @param self 目标对象。
 * @param column 列号（>=0）。
 * @return 列内有选中格返回 true。
 */
bool XItemSelectionModel_columnIntersectsSelection(
    const XItemSelectionModel* self, int column);
/**
 * @brief 列举全部选中索引（对标 QItemSelectionModel::selectedIndexes）。
 *
 *        对标 Qt 返回 QModelIndexList；C 端以平行的行/列输出数组承载，
 *        顺序为**选区建立顺序**（Qt 亦按选区插入顺序输出，本机实测：
 *        选中 (1,1) 再加整行 2 ⇒ (1,1)(2,0)(2,1)(2,2)）。
 *
 * @param self 目标对象。
 * @param outRows 行号输出数组（可为 NULL，此时只计数）。
 * @param outCols 列号输出数组（可为 NULL，此时只计数）。
 * @param maxCount 输出数组容量（<=0 只计数）。
 * @return 选中总数（可能大于 maxCount）。
 */
int XItemSelectionModel_selectedIndexes(const XItemSelectionModel* self,
                                        int* outRows, int* outCols,
                                        int maxCount);

/* ==================== 范围表直读（§selrange） ==================== */

/**
 * @brief 读取选择模型的**范围表**（对标 QItemSelectionModel::selection()，
 *        qitemselectionmodel.cpp:1816-1825）。
 *
 * @details §selrange 命令历史改造：Qt 的 selection() = `ranges` +
 *          `merge(currentSelection, currentCommand)`，是无重叠矩形列表，
 *          L 形/十字形的切分由命令历史决定。本接口把该结果**按值输出**
 *          到调用方提供的 `XItemSelection`（已 init）中：
 *          逐个 `XItemSelection_at` 追加 `XItemSelectionRange`。
 *          供 `XTableWidget_selectedRanges` 直读（不再逐行重建）；Qt 原文
 *          qtablewidget.cpp:2381-2392 亦直接 `selectionModel()->selection()`。
 *
 * @param self 目标对象；NULL 时 out 保持为空。
 * @param out  输出选择集合（调用方先 `XItemSelection_init`，用完
 *             `XItemSelection_deinit`）；NULL 时只统计范围数。
 * @return 范围数（out 为 NULL 时仅计数）。
 * @warning 输出的 XItemSelectionRange 内 XModelIndex 的 m_model 为**借用**
 *          指针（随模型析构失效）；按值拷贝即可，禁止释放。
 */
int XItemSelectionModel_selection(const XItemSelectionModel* self,
                                  XItemSelection* out);
/**
 * @brief 列举整行选中的行号（对标 QItemSelectionModel::selectedRows(column)）。
 *
 *        Qt 返回"整行选中的行在给定 column 处的索引列表"；C 端以行号
 *        数组承载（列号由调用方给入，逐行相同）。只统计**整行**选中者
 *        （实测：整行 2 选中 ⇒ selectedRows(1) 只含行 2）。
 *
 * @param self 目标对象。
 * @param column 取索引的列号（参与"整行"判定所需的列数由模型决定；
 *               负值按 0 处理）。
 * @param outRows 行号输出数组（可为 NULL，此时只计数）。
 * @param maxCount 输出数组容量（<=0 只计数）。
 * @return 整行选中的行数（可能大于 maxCount）。
 */
int XItemSelectionModel_selectedRows(const XItemSelectionModel* self,
                                     int column, int* outRows, int maxCount);
/**
 * @brief 列举整列选中的列号（对标 QItemSelectionModel::selectedColumns(row)）。
 * @param self 目标对象。
 * @param row 取索引的行号（负值按 0 处理）。
 * @param outCols 列号输出数组（可为 NULL，此时只计数）。
 * @param maxCount 输出数组容量（<=0 只计数）。
 * @return 整列选中的列数（可能大于 maxCount）。
 */
int XItemSelectionModel_selectedColumns(const XItemSelectionModel* self,
                                        int row, int* outCols,
                                        int maxCount);
/**
 * @brief 复位选择模型（对标 QItemSelectionModel::reset）。
 *
 *        语义（对齐 Qt 6.8.0 实测）：清空选区并把当前索引置无效，
 *        **不发射** selectionChanged/currentChanged（Qt 的 reset 走
 *        内部静默清理，实测两信号的命中数均为 0）。与 clear() 的区别
 *        正在于此：clear() 逐项发射、reset() 静默。
 *
 * @param self 目标对象。
 * @return 无返回值。
 */
void XItemSelectionModel_reset(XItemSelectionModel* self);

/* ==================== 模型绑定（对标 model()/setModel()） ==================== */

/** @brief 绑定模型（借用；对标 QItemSelectionModel::setModel）。
 *
 *        selectRow/selectColumn 经绑定的模型读取行/列数；视图
 *        （XAbstractItemView）在 setModel/setSelectionModel 时负责
 *        同步两侧绑定（对标 Qt 视图创建选择模型时传入模型的链路）。
 *
 *        [§4515 欠账② 2026-11-30] 换绑模型时同步接线 **move 族四信号**
 *        （rows/columnsAboutToBeMoved + rows/columnsMoved，Direct）——
 *        对标 Qt initModel 的四条连接（qitemselectionmodel.cpp:578-585，
 *        转 triggerLayout 族私有槽）；槽内按信号载荷做选区/当前索引的
 *        块映射迁移（Qt 由持久索引自动跟随 + layoutChanged 重建，X 无
 *        QPersistentModelIndex 子系统 ⇒ 信号载荷驱动，通道差异登记矩
 *        阵）。旧模型指针仍有效时先断开四条（Qt modelDestroyed /
 *        换模型同款；deinit 亦断开）。
 *
 *        〔2026-12-09 B8③ 返修〕另接 **rowsAboutToBeRemoved**（Qt
 *        initModel 首条连接，qitemselectionmodel.cpp:578-580）：删前
 *        迁移当前索引（:649-664）并把选区裁到删后坐标（:666-707），
 *        修复「删除块含当前行/选中行后选择模型停在已删行」。旧模型
 *        断开时同批摘除。
 *
 *        @note 对齐 Qt 6.8.0 实测语义：**模型指针未变时为空操作**
 *        （不发射 modelChanged）；指针实际变化时先静默清空选区与当前
 *        索引（实测：setModel(nullptr) 后 hasSelection=false、
 *        currentIndex 无效，而 selectionChanged/currentChanged 的命中数
 *        均为 0），最后发射一次 modelChanged。
 *
 * @param self 目标对象。
 * @param model 模型借用指针；可为 NULL（解除绑定）。
 * @return 无返回值。
 */
void XItemSelectionModel_setModel(XItemSelectionModel* self,
                                  XAbstractItemModel* model);
/** @brief 读取绑定模型（对标 model()）。 @param self 目标对象。 @return 模型借用指针；未绑定 NULL。 */
XAbstractItemModel* XItemSelectionModel_model(const XItemSelectionModel* self);

/* ==================== 当前索引 ==================== */

/** @brief 设置当前索引（对标 QItemSelectionModel::setCurrentIndex）。
 *
 *        语义（对齐 Qt 6.8 qitemselectionmodel.cpp:1389-1409）：
 *        **未绑定模型时为空操作**（qitemselectionmodel.cpp:1392-1395 无
 *        模型时告警并 return，与 select 同款守卫）；
 *        - 索引与当前索引相同时：command != NoUpdate 则仍对该格施加
 *          选择命令（Qt 允许"保持当前格但改变选择"），随后返回，
 *          **不发射** currentChanged 族信号。
 *        - 索引变化时：先写入当前索引，再按 command 施加选择命令
 *          （NoUpdate 时不动选择集合），最后发射 currentChanged
 *          （及行/列分别变化时的 currentRowChanged/currentColumnChanged，
 *          载荷为当前/前值成对，对标 Qt QModelIndex 对）。
 *
 * @param self 目标对象。
 * @param row 行号（-1=无）。
 * @param col 列号（-1=无）。
 * @param command XItemSelectionModelSelectionFlag 位组合
 *                （NoUpdate=仅改当前索引；SelectCurrent=设当前并选中）。
 * @return 无返回值。
 * @note 〔2026-11-21 开放〕本入口是**虚槽**的分派口（虚表槽
 *       `EXItemSelectionModel_SetCurrentIndex`，对标 Qt 的 virtual
 *       setCurrentIndex，qitemselectionmodel.h:152）：派生选择模型覆写
 *       该槽后，本入口转发到派生实现；未覆写时走基类缺省
 *       （`VXItemSelectionModel_setCurrentIndex`，语义与提槽前逐条等价）。
 */
void XItemSelectionModel_setCurrentIndex(XItemSelectionModel* self,
                                         int row, int col, int command);
/** @brief 清除当前索引（对标 QItemSelectionModel::clearCurrentIndex）。
 *
 *        语义（对齐 Qt 6.8 qitemselectionmodel.cpp:1344-1353）：当前
 *        索引复位为无效并发射 currentChanged/currentRowChanged/
 *        currentColumnChanged；原本无当前索引时为空操作。
 *
 * @param self 目标对象。
 * @return 无返回值。
 */
void XItemSelectionModel_clearCurrentIndex(XItemSelectionModel* self);
/**
 * @brief 查询当前索引（对标 QItemSelectionModel::currentIndex；
 *        qitemselectionmodel.h:129）。
 * @param self 目标对象。
 * @param outRow 输出行号（可空；无当前项置 -1）。
 * @param outCol 输出列号（可空；无当前项置 -1）。
 * @return 当前索引有效（行、列均 >=0）返回 true。
 */
bool XItemSelectionModel_currentIndex(const XItemSelectionModel* self,
                                      int* outRow, int* outCol);

/* ==================== 信号 ==================== */

/** @brief selectionChanged() 信号（选择集合变化时发射）。 */
void* XItemSelectionModel_selectionChanged_signal(
    XItemSelectionModel* self);
/** @brief currentChanged(row,col,prevRow,prevCol) 信号（当前索引变化时
 *        发射；对标 QItemSelectionModel::currentChanged(current,
 *        previous)，Qt QModelIndex 对以四 int 平面承载）。 */
void* XItemSelectionModel_currentChanged_signal(XItemSelectionModel* self,
                                                int row, int col, int prevRow,
                                                int prevCol);
/** @brief currentRowChanged(row,prevRow) 信号（当前行变化时发射；对标
 *        QItemSelectionModel::currentRowChanged）。 */
void* XItemSelectionModel_currentRowChanged_signal(XItemSelectionModel* self,
                                                   int row, int prevRow);
/** @brief currentColumnChanged(col,prevCol) 信号（当前列变化时发射；
 *        对标 QItemSelectionModel::currentColumnChanged）。 */
void* XItemSelectionModel_currentColumnChanged_signal(
    XItemSelectionModel* self, int col, int prevCol);
/**
 * @brief modelChanged(model) 信号（绑定模型实际变化时发射；对标
 *        QItemSelectionModel::modelChanged）。
 * @note 发射点：XItemSelectionModel_setModel（指针实际变化时一次；
 *       同指针重复设置为空操作，实测 Qt 亦不发）。载荷为模型借用指针
 *       （可为 NULL，表示解除绑定）。
 */
void* XItemSelectionModel_modelChanged_signal(XItemSelectionModel* self,
                                              XAbstractItemModel* model);

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */

#endif /* XITEMSELECTIONMODEL_H */
