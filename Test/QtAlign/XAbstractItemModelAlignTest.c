/**
 * @file       XAbstractItemModelAlignTest.c
 * @brief      XAbstractItemModel × Qt 6.8 QAbstractItemModel 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtCore/qabstractitemmodel.h
 *               （index/hasIndex/sibling/insertRow…/rowCount/columnCount/
 *               data/flags/headerData 与 rows/columns 结构信号）；
 *             - 本机 Qt 6.8.0 实测（QStringListModel 探针）：hasIndex 的
 *               负值/越界判定、hasChildren(root)、parent(root) 无效、
 *               sibling 与 index 同源、insertRow/removeRow/insertColumn/
 *               removeColumn 的单行/列形态。
 *
 *             覆盖：缺省维度、setDimension 的**行主序重排**（扩/缩列后
 *             列 0 数据不错位）、index/hasIndex/sibling 契约、单行/列
 *             便捷操作、行/列结构信号（rowsInserted/rowsRemoved/
 *             columnsInserted/columnsRemoved 的发射次数与载荷区间）、
 *             dataChanged/headerDataChanged、空模型插行后行头可用、
 *             0 列模型的行操作、flags/hasChildren/parent；
 *             **2026-11-11 补齐对齐缺口**：moveRow/moveColumn 的转发语义
 *             （P3-10/P3-11）、checkIndex 的 CheckIndexOption 四分支
 *             （P3-13/P3-14）、layout 族信号的 hint 末位载荷
 *             （P3-12，按列排序 ⇒ VerticalSortHint）。
 *             **2026-11-24 GAP-06**：基类 sort 空实现 / 标准模型排序
 *             拆分回归锁（sortBaseNoopStandardItemSorts）——裸基类与
 *             未覆写派生模型的 sort 静默，XStandardItemModel 经虚槽
 *             分派入口真排序（升/降/越界 + 布局信号 + hint 载荷）。
 *             **2026-11-24 move 族语义锁**（moveRowsColumnsQtSemantics）：
 *             §2「move 族整族未接线」复核——模型实现已在位（视图
 *             InternalMove 拖放经 XAbstractItemView.c:4579 真消费），
 *             本批补 Qt allowMove 非法目标位校验（区间内部一律拒；
 *             旧实现会覆盖错行/巨量 memmove）+ 行/列块中间插入、
 *             表头跟随、aboutTo/moved 载荷、0 列模型与标准模型继承。
 * @note       C99；对象全部显式释放（模型无父对象），漏删即运行器判
 *             `[LEAK]`。
 * @author     XinYueC 团队
 */
#include "xq_align.h"
#include "XMemory.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XAbstractItemModel.h"
#include "XStandardItemModel.h"
#include "XAbstractItemView.h" /* XItemDataRole（节点角色锁用）。 */
#include "XObject.h"

/* ==================== 派生模型（验证 flags 虚槽可重载，gap 137） ==================== */

XCLASS_DEFINE_BEGING(XQEditableModel)
XCLASS_DEFINE_EXTEND_END(XQEditableModel, XAbstractItemModel)

/** @brief 最小派生模型：只重载 flags 虚槽，给出 ItemIsEditable。 */
typedef struct XQEditableModel
{
    XAbstractItemModel m_base;
} XQEditableModel;

static int xqEditableModel_flags(const XAbstractItemModel* self, int row,
                                 int col)
{
    /* 槽内回落父类口径走 XClass_Parent（查基类虚表槽，不经对象虚表，
     * 2026-11-14 契约：XAbstractItemModel_flags_base 已是分派入口）。 */
    int base = XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Flags,
                             int (*)(const XAbstractItemModel*, int, int))
                   (self, row, col);
    if (base == XItemFlag_NoItemFlags) return base;
    return base | XItemFlag_ItemIsEditable;
}

static void xqEditableModel_deinit(XQEditableModel* self)
{
    if (!self) return;
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))(&self->m_base);
}

/* 命名必须与 XClassSetVtable(XQEditableModel) 展开的符号逐字一致：
 * 宏展开 `XQEditableModel_class_init()`，故不能用小写前缀（否则隐式
 * 声明 + 链接期 undefined reference）。 */
static XVtable* XQEditableModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQEditableModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqEditableModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Flags,
                             xqEditableModel_flags);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化派生模型（栈对象，维度 1x1；析构用 XClassDeinit）。 */
static void xqEditableModel_init(XQEditableModel* self)
{
    if (!self) return;
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XQEditableModel);
    XAbstractItemModel_setDimension(&self->m_base, 1, 1);
}

/* ==================== 信号探针 ==================== */

/** @brief 结构变化事件的累计快照（rowsInserted 等共用同一槽）。 */
typedef struct XQModelSignals
{
    int rowsInserted;      /**< rowsInserted 次数。 */
    int rowsRemoved;       /**< rowsRemoved 次数。 */
    int columnsInserted;   /**< columnsInserted 次数。 */
    int columnsRemoved;    /**< columnsRemoved 次数。 */
    int dataChanged;       /**< dataChanged 次数。 */
    int headerChanged;     /**< headerDataChanged 次数。 */
    int first;             /**< 最近一次载荷首值（row/column/section）。 */
    int last;              /**< 最近一次载荷末值（闭区间 last / section）。 */
    int aboutToRowsInserted;  /**< rowsAboutToBeInserted 次数。 */
    int aboutToRowsRemoved;   /**< rowsAboutToBeRemoved 次数。 */
    int aboutToColsInserted;  /**< columnsAboutToBeInserted 次数。 */
    int aboutToColsRemoved;   /**< columnsAboutToBeRemoved 次数。 */
    int aboutToReset;         /**< modelAboutToBeReset 次数。 */
    int modelReset;           /**< modelReset 次数。 */
    int layoutAboutTo;        /**< layoutAboutToBeChanged 次数。 */
    int layoutChanged;        /**< layoutChanged 次数。 */
    int layoutHint;           /**< 最近一次 layout 族信号的 hint 载荷。 */
    int rowsMoved;            /**< rowsMoved 次数。 */
    int columnsMoved;         /**< columnsMoved 次数。 */
    int movedFirst;           /**< rowsMoved/columnsMoved 首值。 */
    int movedLast;            /**< rowsMoved/columnsMoved 末值。 */
    int movedDest;            /**< rowsMoved/columnsMoved 目标位。 */
    int aboutToRowsMoved;     /**< rowsAboutToBeMoved 次数。 */
    int aboutToColsMoved;     /**< columnsAboutToBeMoved 次数。 */
    int aboutToMovedFirst;    /**< rows/columnsAboutToBeMoved 首值。 */
    int aboutToMovedLast;     /**< rows/columnsAboutToBeMoved 末值。 */
    int aboutToMovedDest;     /**< rows/columnsAboutToBeMoved 目标位。 */
    int roles;             /**< dataChanged 角色位掩码。 */
    int bottomRow;         /**< dataChanged 右下行。 */
    int bottomCol;         /**< dataChanged 右下列。 */
    int dataTopRow;        /**< dataChanged 左上行（前两参与 bottom 区分）。 */
    int dataTopCol;        /**< dataChanged 左上列。 */
    /* 〔2026-12-11 MODEL 复核〕rowsAboutToBeInserted 处理器内读到的
       插入前快照（Qt beginInsertRows 契约：处理器必须看到旧数据）。 */
    int aboutToRowCount;   /**< aboutTo 处理器内 rowCount（应=插入前）。 */
    char aboutToCell[64];  /**< aboutTo 处理器内 (0,0) 文本（应=插入前）。 */
} XQModelSignals;

static XQModelSignals g_qm;

/** @brief 双 int 载荷槽（rows/columns 结构信号与 dataChanged 前缀共用）。 */
static void xqModel_int2Slot(XObject* receiver, XVarList* args)
{
    long long a = -1;
    long long b = -1;
    (void)receiver;
    if (!args) return;
    XVarList_args_2(args, int, v1, int, v2);
    a = v1;
    b = v2;
    g_qm.first = (int)a;
    g_qm.last = (int)b;
}

/** @brief rowsInserted 计数槽。 */
static void xqModel_rowsInserted(XObject* r, XVarList* args)
{ ++g_qm.rowsInserted; xqModel_int2Slot(r, args); }
/** @brief rowsRemoved 计数槽。 */
static void xqModel_rowsRemoved(XObject* r, XVarList* args)
{ ++g_qm.rowsRemoved; xqModel_int2Slot(r, args); }
/** @brief columnsInserted 计数槽。 */
static void xqModel_columnsInserted(XObject* r, XVarList* args)
{ ++g_qm.columnsInserted; xqModel_int2Slot(r, args); }
/** @brief columnsRemoved 计数槽。 */
static void xqModel_columnsRemoved(XObject* r, XVarList* args)
{ ++g_qm.columnsRemoved; xqModel_int2Slot(r, args); }
/** @brief dataChanged 计数槽（Qt 五参数：左上、右下、roles）。 */
static void xqModel_dataChanged(XObject* r, XVarList* args)
{
    (void)r;
    ++g_qm.dataChanged;
    if (!args) return;
    XVarList_args_5(args, int, topRow, int, topCol, int, bottomRow, int,
                    bottomCol, int, roles);
    g_qm.dataTopRow = topRow;
    g_qm.dataTopCol = topCol;
    g_qm.first = topRow;
    g_qm.last = topCol;
    g_qm.bottomRow = bottomRow;
    g_qm.bottomCol = bottomCol;
    g_qm.roles = roles;
}
/** @brief headerDataChanged 计数槽（三载荷：只记首末段）。 */
static void xqModel_headerChanged(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_qm.headerChanged;
    if (!args) return;
    XVarList_args_3(args, int, orient, int, first, int, last);
    (void)orient;
    g_qm.first = first;
    g_qm.last = last;
}

/** @brief rowsAboutToBeInserted 计数槽（兼抓插入前快照，验证 aboutTo 时序）。 */
static void xqModel_rowsAboutToInserted(XObject* r, XVarList* args)
{
    const char* s;
    ++g_qm.aboutToRowsInserted;
    xqModel_int2Slot(r, args);
    g_qm.aboutToRowCount = XAbstractItemModel_rowCount((XAbstractItemModel*)r);
    s = XAbstractItemModel_data_2((XAbstractItemModel*)r, 0, 0);
    if (s) {
        size_t n = strlen(s);
        if (n >= sizeof(g_qm.aboutToCell)) n = sizeof(g_qm.aboutToCell) - 1;
        XMemcpy(g_qm.aboutToCell, s, n);
        g_qm.aboutToCell[n] = '\0';
    }
}
/** @brief rowsAboutToBeRemoved 计数槽。 */
static void xqModel_rowsAboutToRemoved(XObject* r, XVarList* args)
{ ++g_qm.aboutToRowsRemoved; xqModel_int2Slot(r, args); }
/** @brief columnsAboutToBeInserted 计数槽。 */
static void xqModel_colsAboutToInserted(XObject* r, XVarList* args)
{ ++g_qm.aboutToColsInserted; xqModel_int2Slot(r, args); }
/** @brief columnsAboutToBeRemoved 计数槽。 */
static void xqModel_colsAboutToRemoved(XObject* r, XVarList* args)
{ ++g_qm.aboutToColsRemoved; xqModel_int2Slot(r, args); }
/** @brief modelAboutToBeReset 计数槽。 */
static void xqModel_aboutToReset(XObject* r, XVarList* args)
{ (void)r; (void)args; ++g_qm.aboutToReset; }
/** @brief modelReset 计数槽。 */
static void xqModel_modelReset(XObject* r, XVarList* args)
{ (void)r; (void)args; ++g_qm.modelReset; }
/** @brief layoutAboutToBeChanged(hint) 计数槽（P3-12：hint 末位形参）。 */
static void xqModel_layoutAboutTo(XObject* r, XVarList* args)
{
    (void)r;
    ++g_qm.layoutAboutTo;
    if (!args) return;
    XVarList_args_1(args, int, hint);
    g_qm.layoutHint = hint;
}
/** @brief layoutChanged(hint) 计数槽（P3-12：hint 末位形参）。 */
static void xqModel_layoutChanged(XObject* r, XVarList* args)
{
    (void)r;
    ++g_qm.layoutChanged;
    if (!args) return;
    XVarList_args_1(args, int, hint);
    g_qm.layoutHint = hint;
}
/** @brief rowsMoved/columnsMoved 三载荷槽。 */
static void xqModel_movedSlot(XObject* r, XVarList* args)
{
    (void)r;
    if (!args) return;
    XVarList_args_3(args, int, first, int, last, int, dest);
    g_qm.movedFirst = first;
    g_qm.movedLast = last;
    g_qm.movedDest = dest;
}
static void xqModel_rowsMoved(XObject* r, XVarList* args)
{ ++g_qm.rowsMoved; xqModel_movedSlot(r, args); }
static void xqModel_columnsMoved(XObject* r, XVarList* args)
{ ++g_qm.columnsMoved; xqModel_movedSlot(r, args); }

/** @brief rowsAboutToBeMoved/columnsAboutToBeMoved 三载荷槽（结构改动前）。 */
static void xqModel_aboutToMovedSlot(XObject* r, XVarList* args)
{
    (void)r;
    if (!args) return;
    XVarList_args_3(args, int, first, int, last, int, dest);
    g_qm.aboutToMovedFirst = first;
    g_qm.aboutToMovedLast = last;
    g_qm.aboutToMovedDest = dest;
}
static void xqModel_rowsAboutToMoved(XObject* r, XVarList* args)
{ ++g_qm.aboutToRowsMoved; xqModel_aboutToMovedSlot(r, args); }
static void xqModel_colsAboutToMoved(XObject* r, XVarList* args)
{ ++g_qm.aboutToColsMoved; xqModel_aboutToMovedSlot(r, args); }

/** @brief 清零探针。 */
static void xqModel_resetSignals(void)
{
    XMemset(&g_qm, 0, sizeof(g_qm));
}

/** @brief 挂接全部结构/数据信号到计数槽（每模型一次）。 */
static void xqModel_connect(XAbstractItemModel* m)
{
    XObject* o = (XObject*)m;
    XObject_connect(o, XSignal(XAbstractItemModel_rowsInserted_signal), o,
                      xqModel_rowsInserted, XConnectionType_Direct);
    XObject_connect(o, XSignal(XAbstractItemModel_rowsRemoved_signal), o,
                      xqModel_rowsRemoved, XConnectionType_Direct);
    XObject_connect(o, XSignal(XAbstractItemModel_columnsInserted_signal), o,
                      xqModel_columnsInserted, XConnectionType_Direct);
    XObject_connect(o, XSignal(XAbstractItemModel_columnsRemoved_signal), o,
                      xqModel_columnsRemoved, XConnectionType_Direct);
    XObject_connect(o, XSignal(XAbstractItemModel_dataChanged_signal), o,
                      xqModel_dataChanged, XConnectionType_Direct);
    XObject_connect(o, XSignal(XAbstractItemModel_headerDataChanged_signal),
                      o, xqModel_headerChanged, XConnectionType_Direct);
    XObject_connect(o, XSignal(XAbstractItemModel_rowsAboutToBeInserted_signal),
                      o, xqModel_rowsAboutToInserted,
                      XConnectionType_Direct);
    XObject_connect(o, XSignal(XAbstractItemModel_rowsAboutToBeRemoved_signal),
                      o, xqModel_rowsAboutToRemoved, XConnectionType_Direct);
    XObject_connect(o,
                      XSignal(XAbstractItemModel_columnsAboutToBeInserted_signal),
                      o, xqModel_colsAboutToInserted, XConnectionType_Direct);
    XObject_connect(o,
                      XSignal(XAbstractItemModel_columnsAboutToBeRemoved_signal),
                      o, xqModel_colsAboutToRemoved, XConnectionType_Direct);
    XObject_connect(o, XSignal(XAbstractItemModel_modelAboutToBeReset_signal),
                      o, xqModel_aboutToReset, XConnectionType_Direct);
    XObject_connect(o, XSignal(XAbstractItemModel_modelReset_signal), o,
                      xqModel_modelReset, XConnectionType_Direct);
    XObject_connect(o,
                      XSignal(XAbstractItemModel_layoutAboutToBeChanged_signal),
                      o, xqModel_layoutAboutTo, XConnectionType_Direct);
    XObject_connect(o, XSignal(XAbstractItemModel_layoutChanged_signal), o,
                      xqModel_layoutChanged, XConnectionType_Direct);
    XObject_connect(o, XSignal(XAbstractItemModel_rowsMoved_signal), o,
                      xqModel_rowsMoved, XConnectionType_Direct);
    XObject_connect(o, XSignal(XAbstractItemModel_columnsMoved_signal), o,
                      xqModel_columnsMoved, XConnectionType_Direct);
    XObject_connect(o,
                      XSignal(XAbstractItemModel_rowsAboutToBeMoved_signal),
                      o, xqModel_rowsAboutToMoved, XConnectionType_Direct);
    XObject_connect(o,
                      XSignal(XAbstractItemModel_columnsAboutToBeMoved_signal),
                      o, xqModel_colsAboutToMoved, XConnectionType_Direct);
}

/* ==================== 用例 ==================== */

/** @brief 缺省维度与 index/hasIndex/sibling 契约（qabstractitemmodel.h:270）。 */
XQ_TEST(XAbstractItemModel, indexContract)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    int row = -9;
    int col = -9;
    XQ_REQUIRE(m != NULL);

    /* 空模型：Qt 新建模型 rowCount=columnCount=0，任何 (row,col) 都无索引。 */
    XQ_EQ_I64(XAbstractItemModel_rowCount(m), 0);
    XQ_EQ_I64(XAbstractItemModel_columnCount(m), 0);
    XQ_CHECK(!XAbstractItemModel_hasIndex(m, 0, 0));
    XQ_CHECK(!XAbstractItemModel_index(m, 0, 0, &row, &col));
    XQ_CHECK(row == -1 && col == -1); /* 无效索引输出 (-1,-1)，同 Qt row()/-1。 */

    XAbstractItemModel_setDimension(m, 2, 3);
    /* Qt 6.8 实测：hasIndex 负值一律无效、越界无效、范围内有效。 */
    XQ_CHECK(XAbstractItemModel_hasIndex(m, 0, 0));
    XQ_CHECK(XAbstractItemModel_hasIndex(m, 1, 2));
    XQ_CHECK(!XAbstractItemModel_hasIndex(m, -1, 0));
    XQ_CHECK(!XAbstractItemModel_hasIndex(m, 0, -1));
    XQ_CHECK(!XAbstractItemModel_hasIndex(m, 2, 0));
    XQ_CHECK(!XAbstractItemModel_hasIndex(m, 0, 3));

    XQ_CHECK(XAbstractItemModel_index(m, 1, 2, &row, &col));
    XQ_EQ_I64(row, 1);
    XQ_EQ_I64(col, 2);

    /* sibling：平面模型父恒为根 ⇒ 与 index 同源（Qt 实测 sibling(0,0) 有效）。 */
    XQ_CHECK(XAbstractItemModel_sibling(m, 0, 1, 1, 2, &row, &col));
    XQ_EQ_I64(row, 0);
    XQ_EQ_I64(col, 1);
    XQ_CHECK(!XAbstractItemModel_sibling(m, 5, 0, 0, 0, &row, &col));
    XQ_CHECK(row == -1 && col == -1);

    /* 平面模型 parent 恒为根（Qt 实测 parent(root) 无效）。 */
    XQ_EQ_I64(XAbstractItemModel_parent(m, 1, 1), -1);
    /* hasChildren(root)：行、列均大于 0（Qt 实测 hasChildren(root)=true）。 */
    XQ_CHECK(XAbstractItemModel_hasChildren(m));

    /* flags：有效索引 = Selectable|Enabled（Qt 基类缺省，qabstractitemmodel.h:321）；
       无效索引 = NoItemFlags。 */
    XQ_EQ_I64(XAbstractItemModel_flags_base(m, 0, 0),
              XItemFlag_ItemIsSelectable | XItemFlag_ItemIsEnabled);
    XQ_EQ_I64(XAbstractItemModel_flags_base(m, 9, 9), XItemFlag_NoItemFlags);

    XClassDelete((XClass*)m);
}

/** @brief setDimension 的行主序重排：扩/缩列后列 0 数据不串位。 */
XQ_TEST(XAbstractItemModel, setDimensionReordersRowMajor)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(m != NULL);

    /* 2 行 1 列：a/b 落在 (0,0)/(1,0)。 */
    XAbstractItemModel_setDimension(m, 2, 1);
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 0, "a"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 1, 0, "b"));

    /* 扩到 2x2：原始数据必须按 (row,col) 搬到新行距位置——(0,0)=a、(1,0)=b，
       新增 (0,1)/(1,1) 为空（Qt 扩列不改变既有单元格内容）。 */
    XAbstractItemModel_setDimension(m, 2, 2);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "a");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "b");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 1), "");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 1), "");

    /* 列 1 写值后再缩回 1 列：列 0 数据仍在 (row,0)，被裁的列 1 消失。 */
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 1, "c"));
    XAbstractItemModel_setDimension(m, 2, 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "a");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "b");
    XQ_EQ_I64(XAbstractItemModel_columnCount(m), 1);

    /* 行扩展/收缩：缩掉的尾部行释放，新增行空白。 */
    XAbstractItemModel_setDimension(m, 3, XAbstractItemModel_columnCount(m));
    XQ_EQ_I64(XAbstractItemModel_rowCount(m), 3);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "");
    XAbstractItemModel_setDimension(m, 1, XAbstractItemModel_columnCount(m));
    XQ_EQ_I64(XAbstractItemModel_rowCount(m), 1);

    XClassDelete((XClass*)m);
}

/** @brief 单行/列便捷操作与结构信号（rows/columns 族发射次数与载荷）。 */
XQ_TEST(XAbstractItemModel, structuralSignals)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(m != NULL);

    xqModel_resetSignals();
    xqModel_connect(m);

    /* insertRow = insertRows(row,1)（qabstractitemmodel.h:310）。载荷为
       **闭区间 first..last**（Qt rowsInserted(parent,first,last)）⇒ 0..0；
       aboutTo 先于改动发射。 */
    XQ_CHECK(XAbstractItemModel_insertRow(m, 0));
    XQ_EQ_I64(g_qm.rowsInserted, 1);
    XQ_EQ_I64(g_qm.aboutToRowsInserted, 1);
    XQ_EQ_I64(g_qm.first, 0);
    XQ_EQ_I64(g_qm.last, 0);
    XQ_EQ_I64(XAbstractItemModel_rowCount(m), 1);

    /* 无列模型也能插行（Qt 的 rowCount/columnCount 相互独立）。 */
    XQ_EQ_I64(XAbstractItemModel_columnCount(m), 0);

    /* 补两列：发 columnsAboutToBeInserted/columnsInserted（区间 0..1）。 */
    XQ_CHECK(XAbstractItemModel_insertColumns(m, 0, 2));
    XQ_EQ_I64(g_qm.columnsInserted, 1);
    XQ_EQ_I64(g_qm.aboutToColsInserted, 1);
    XQ_EQ_I64(g_qm.first, 0);
    XQ_EQ_I64(g_qm.last, 1);
    XQ_EQ_I64(XAbstractItemModel_columnCount(m), 2);

    /* removeRow / removeColumn 对称（区间闭区间，aboutTo 计数同步）。 */
    XQ_CHECK(XAbstractItemModel_removeRow(m, 0));
    XQ_EQ_I64(g_qm.rowsRemoved, 1);
    XQ_EQ_I64(g_qm.aboutToRowsRemoved, 1);
    XQ_EQ_I64(XAbstractItemModel_rowCount(m), 0);
    XQ_CHECK(XAbstractItemModel_removeColumn(m, 1));
    XQ_EQ_I64(g_qm.columnsRemoved, 1);
    XQ_EQ_I64(g_qm.aboutToColsRemoved, 1);
    XQ_EQ_I64(XAbstractItemModel_columnCount(m), 1);

    /* 越界与非法 count：一律 false 且不发信号（aboutTo 也不发）。 */
    xqModel_resetSignals();
    XQ_CHECK(!XAbstractItemModel_insertRow(m, 99));
    XQ_CHECK(!XAbstractItemModel_removeRow(m, 5));
    XQ_CHECK(!XAbstractItemModel_insertColumn(m, 99));
    XQ_CHECK(!XAbstractItemModel_removeColumn(m, 5));
    XQ_EQ_I64(g_qm.rowsInserted + g_qm.rowsRemoved +
              g_qm.columnsInserted + g_qm.columnsRemoved, 0);
    XQ_EQ_I64(g_qm.aboutToRowsInserted + g_qm.aboutToRowsRemoved +
              g_qm.aboutToColsInserted + g_qm.aboutToColsRemoved, 0);

    /* setDimension 的列变化同样发列族信号（Qt setColumnCount 等价路径），
       区间 1..2（旧列数 1 起增 2 列）。 */
    xqModel_resetSignals();
    XAbstractItemModel_setDimension(m, 1, 3);
    XQ_EQ_I64(g_qm.columnsInserted, 1);
    XQ_EQ_I64(g_qm.aboutToColsInserted, 1);
    XQ_EQ_I64(g_qm.first, 1);
    XQ_EQ_I64(g_qm.last, 2);
    xqModel_resetSignals();
    XAbstractItemModel_setDimension(m, 1, 1);
    XQ_EQ_I64(g_qm.columnsRemoved, 1);
    XQ_EQ_I64(g_qm.aboutToColsRemoved, 1);

    XClassDelete((XClass*)m);
}

/** @brief data/headerData 通路与空模型插行后行头可用。 */
XQ_TEST(XAbstractItemModel, dataAndHeader)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(m != NULL);

    xqModel_resetSignals();
    xqModel_connect(m);

    /* 空模型插行：行头表必须随行数就位（此前 m_rows>0 门限使然，
       空模型插行后 headerData(row,1) 永远越界）。 */
    XQ_CHECK(XAbstractItemModel_insertRow(m, 0));
    XQ_CHECK(XAbstractItemModel_setHeaderData_2(m, 0, 1, "行一"));
    XQ_EQ_STR(XAbstractItemModel_headerData_2(m, 0, 1), "行一");
    XQ_EQ_I64(g_qm.headerChanged, 1);
    XQ_EQ_I64(g_qm.first, 0);  /* headerDataChanged(orientation,section,section)。 */
    XQ_EQ_I64(g_qm.last, 0);

    /* 单元格读写：借用的 XString* 与 UTF-8 双通路同源。 */
    XAbstractItemModel_setDimension(m, 1, 2);
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 0, "甲"));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "甲");
    XQ_CHECK_PTR(XAbstractItemModel_data(m, 0, 0));
    XQ_EQ_I64(g_qm.dataChanged, 1);
    XQ_EQ_I64(g_qm.first, 0);
    XQ_EQ_I64(g_qm.last, 0);
    /* Qt 五参数 dataChanged：单格写入时右下==左上，roles = Display|Edit
       （bit0|bit2 = 0x5；0 表示"未指明角色"）。 */
    XQ_EQ_I64(g_qm.dataTopRow, 0);
    XQ_EQ_I64(g_qm.dataTopCol, 0);
    XQ_EQ_I64(g_qm.bottomRow, 0);
    XQ_EQ_I64(g_qm.bottomCol, 0);
    XQ_EQ_I64(g_qm.roles, 0x5);

    /* 越界读写：读返回 NULL/空串、写返回 false（不发射 dataChanged）。 */
    XQ_CHECK(XAbstractItemModel_data(m, 5, 0) == NULL);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 5, 0), "");
    XQ_CHECK(!XAbstractItemModel_setData_2(m, 5, 0, "x"));
    XQ_EQ_I64(g_qm.dataChanged, 1);

    /* 列头：按列号承载，越界写失败。 */
    XQ_CHECK(XAbstractItemModel_setHeaderData_2(m, 1, 0, "乙列"));
    XQ_EQ_STR(XAbstractItemModel_headerData_2(m, 1, 0), "乙列");
    XQ_CHECK(!XAbstractItemModel_setHeaderData_2(m, 9, 0, "越界"));

    XClassDelete((XClass*)m);
}

/** @brief 行/列移动、match、增量取数与其它的 Qt 基类缺省（gap 135）。 */
XQ_TEST(XAbstractItemModel, moveSearchAndBaseDefaults)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    int rowsOut[8];
    int colsOut[8];
    int hits;
    int outRow = -9;
    int outCol = -9;
    int spanR = -9;
    int spanC = -9;
    XQ_REQUIRE(m != NULL);

    /* 4x2：列 0 = 行号文本，列 1 = a..d。 */
    XAbstractItemModel_setDimension(m, 4, 2);
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 0, "0"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 1, 0, "1"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 2, 0, "2"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 3, 0, "3"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 1, "a"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 1, 1, "b"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 2, 1, "c"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 3, 1, "d"));

    /* hasChildren(index)：平铺模型任何有效索引无子行（Qt 缺省语义）。 */
    XQ_CHECK(!XAbstractItemModel_hasChildrenAt(m, 0, 0));
    /* 无效父索引（根）⇒ 根查询。 */
    XQ_CHECK(XAbstractItemModel_hasChildrenAt(m, -1, -1));

    xqModel_resetSignals();
    xqModel_connect(m);

    /* moveRows：源 [0,1] 搬到 destinationChild=4（移动前下标）⇒ 2,3,0,1。 */
    XQ_CHECK(XAbstractItemModel_moveRows(m, 0, 2, 4));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "2");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "3");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 3, 0), "1");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 1), "a");
    XQ_EQ_I64(g_qm.rowsMoved, 1);
    XQ_EQ_I64(g_qm.movedFirst, 0);
    XQ_EQ_I64(g_qm.movedLast, 1);
    XQ_EQ_I64(g_qm.movedDest, 4);

    /* 空操作目标（==源首 / ==源尾）⇒ false（Qt beginMoveRows 判定）。 */
    XQ_CHECK(!XAbstractItemModel_moveRows(m, 1, 1, 1));
    XQ_CHECK(!XAbstractItemModel_moveRows(m, 1, 1, 2));
    XQ_CHECK(!XAbstractItemModel_moveRows(m, 9, 1, 0));
    XQ_EQ_I64(g_qm.rowsMoved, 1);

    /* moveRows 反向（dest < src）：把行 2 搬到 0 ⇒ 0,2,3,1。 */
    XQ_CHECK(XAbstractItemModel_moveRows(m, 2, 1, 0));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "2");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "3");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 3, 0), "1");
    XQ_EQ_I64(g_qm.movedDest, 0);

    /* moveColumns：2 列扩到 3 列后把列 0 搬到 2（dest>src）。 */
    XAbstractItemModel_insertColumn(m, 2);
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 1, "x"));
    xqModel_resetSignals(); /* 信号已连接，只清计数（勿重复 connect）。 */
    XQ_CHECK(XAbstractItemModel_moveColumns(m, 0, 1, 2));
    /* 原列序 (0,1,2) → (1,0,2)：destinationChild 按移动前下标解释，
       插入位 = dest-count = 1。行 0 原为 ("0","x","")。 */
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "x");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 1), "0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 2), "");
    XQ_EQ_I64(g_qm.columnsMoved, 1);
    XQ_EQ_I64(g_qm.movedDest, 2);
    XQ_CHECK(!XAbstractItemModel_moveColumns(m, 0, 1, 0));

    /* match：Contains + 不区分大小写（Qt 缺省大小写不敏感）。 */
    {
        XAbstractItemModel* s = XAbstractItemModel_create();
        XQ_REQUIRE(s != NULL);
        XAbstractItemModel_setDimension(s, 2, 2);
        XQ_CHECK(XAbstractItemModel_setData_2(s, 0, 0, "Alpha"));
        XQ_CHECK(XAbstractItemModel_setData_2(s, 0, 1, "beta"));
        XQ_CHECK(XAbstractItemModel_setData_2(s, 1, 0, "alphabet"));
        XQ_CHECK(XAbstractItemModel_setData_2(s, 1, 1, "Gamma"));

        hits = XAbstractItemModel_match(
            s, 0, 0, 0, "alpha", XMatchFlag_MatchExactly, rowsOut, colsOut,
            8);
        XQ_EQ_I64(hits, 0); /* 缺省不区分大小写，但 Exactly 要求全等。 */
        hits = XAbstractItemModel_match(
            s, 0, 0, 0, "Alpha", XMatchFlag_MatchExactly, rowsOut, colsOut,
            8);
        XQ_EQ_I64(hits, 1);
        XQ_EQ_I64(rowsOut[0], 0);
        XQ_EQ_I64(colsOut[0], 0);
        hits = XAbstractItemModel_match(
            s, 0, 0, 0, "alpha", XMatchFlag_MatchContains, rowsOut, colsOut,
            8);
        XQ_EQ_I64(hits, 2); /* Alpha + alphabet。 */
        hits = XAbstractItemModel_match(
            s, 0, 0, 0, "gt", XMatchFlag_MatchEndsWith |
                               XMatchFlag_MatchCaseSensitive,
            rowsOut, colsOut, 8);
        XQ_EQ_I64(hits, 0);
        hits = XAbstractItemModel_match(
            s, 0, 0, 0, "ha", XMatchFlag_MatchEndsWith, rowsOut, colsOut, 8);
        XQ_EQ_I64(hits, 1); /* Alpha 以 ha 结尾（大小写不敏感）。 */
        /* match 只扫 start 所在**列**（Qt 6.8 qabstractitemmodel.cpp:2529）：
           从 (1,0) 起不回绕扫不到 (0,0) 的 Alpha（本列只有 alphabet），
           带 MatchWrap 才回绕命中 (0,0)。列 1 不含 Alpha ⇒ 恒 0 条。 */
        hits = XAbstractItemModel_match(
            s, 1, 0, 0, "Alpha", XMatchFlag_MatchExactly, rowsOut, colsOut, 8);
        XQ_EQ_I64(hits, 0);
        hits = XAbstractItemModel_match(
            s, 1, 0, 0, "Alpha",
            XMatchFlag_MatchExactly | XMatchFlag_MatchWrap, rowsOut, colsOut,
            8);
        XQ_EQ_I64(hits, 1);
        XQ_EQ_I64(rowsOut[0], 0);
        XQ_EQ_I64(colsOut[0], 0);
        XQ_EQ_I64(XAbstractItemModel_match(
                      s, 0, 1, 0, "Alpha", XMatchFlag_MatchExactly, NULL,
                      NULL, 0), 0);
        /* 非文本角色无承载 ⇒ 0 条；正则/通配分支已接 XRegularExpression
           （详见 XModelMatchAlignTest.c），此处用不命中 pattern 保持 0 条。 */
        XQ_EQ_I64(XAbstractItemModel_match(
                      s, 0, 0, 1, "Alpha", XMatchFlag_MatchExactly, NULL,
                      NULL, 0), 0);
        XQ_EQ_I64(XAbstractItemModel_match(
                      s, 0, 0, 0, "Z.*", XMatchFlag_MatchRegularExpression,
                      NULL, NULL, 0), 0);
        XClassDelete((XClass*)s);
    }

    /* span（缺省 1x1）、buddy（Qt 缺省「每个条目是自己的伙伴」）、submit/revert。 */
    XQ_CHECK(XAbstractItemModel_span(m, 0, 0, &spanR, &spanC));
    XQ_CHECK(spanR == 1 && spanC == 1);
    XQ_CHECK(!XAbstractItemModel_span(m, 99, 0, &spanR, &spanC));
    /* 〔2026-11-21 主线程 Qt 对齐〕Qt 缺省「每个条目是自己的伙伴」
     * （qabstractitemmodel.cpp:2485-2490 文档原文 "The default implementation
     * of this function has each item as its own buddy."，实现 `return index;`）
     * ⇒ buddy(0,0) 返回 (0,0)。旧实现恒返无效索引，与 Qt 相反。 */
    XQ_CHECK(XAbstractItemModel_buddy(m, 0, 0, &outRow, &outCol));
    XQ_CHECK(outRow == 0 && outCol == 0);
    /* 无效索引 ⇒ 原样透传（仍是无效索引，Qt 同款）。 */
    XQ_CHECK(!XAbstractItemModel_buddy(m, -1, -1, &outRow, &outCol));
    XQ_CHECK(outRow == -1 && outCol == -1);
    XQ_CHECK(XAbstractItemModel_submit(m));
    XAbstractItemModel_revert(m);
    /* 增量取数：基类缺省 false / 空操作。 */
    XQ_CHECK(!XAbstractItemModel_canFetchMore(m, -1, -1));
    XAbstractItemModel_fetchMore(m, -1, -1);

    XClassDelete((XClass*)m);
}

/** @brief 单行/单列移动转发（P3-10/P3-11）与 checkIndex（P3-13/P3-14）。 */
XQ_TEST(XAbstractItemModel, moveRowColumnAndCheckIndex)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(m != NULL);

    /* 3x2：列 0 = 行号文本、列 1 = 字母。 */
    XAbstractItemModel_setDimension(m, 3, 2);
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 0, "0"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 1, 0, "1"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 2, 0, "2"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 1, "a"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 1, 1, "b"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 2, 1, "c"));

    xqModel_resetSignals();
    xqModel_connect(m);

    /* P3-10 moveRow(source, dest) = moveRows(source, 1, dest)（Qt 自身
       就是这一行 inline 转发）：把行 0 搬到行尾（dest=3，按移动前下标）
       ⇒ 1,2,0；整行内容（含列 1）随动；信号载荷 first==last==0。 */
    XQ_CHECK(XAbstractItemModel_moveRow(m, 0, 3));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "1");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "2");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 1), "b");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 1), "a");
    XQ_EQ_I64(g_qm.rowsMoved, 1);
    XQ_EQ_I64(g_qm.movedFirst, 0);
    XQ_EQ_I64(g_qm.movedLast, 0);
    XQ_EQ_I64(g_qm.movedDest, 3);

    /* 反向：行 2 搬到 0 ⇒ 0,1,2（dest < source 分支）。 */
    xqModel_resetSignals();
    XQ_CHECK(XAbstractItemModel_moveRow(m, 2, 0));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "1");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "2");
    XQ_EQ_I64(g_qm.rowsMoved, 1);
    XQ_EQ_I64(g_qm.movedDest, 0);

    /* 空操作：dest == source / dest == source+1 ⇒ false 且不发信号
       （Qt beginMoveRows 判定，转发层不得吞掉该语义）。 */
    xqModel_resetSignals();
    XQ_CHECK(!XAbstractItemModel_moveRow(m, 1, 1));
    XQ_CHECK(!XAbstractItemModel_moveRow(m, 1, 2));
    XQ_CHECK(!XAbstractItemModel_moveRow(m, 9, 0));
    XQ_EQ_I64(g_qm.rowsMoved, 0);

    /* P3-11 moveColumn(source, dest) = moveColumns(source, 1, dest)：
       列 0 搬到行尾（dest=2）⇒ 原列序 (0,1) → (1,0)。 */
    xqModel_resetSignals();
    XQ_CHECK(XAbstractItemModel_moveColumn(m, 0, 2));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "a");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 1), "0");
    XQ_EQ_I64(g_qm.columnsMoved, 1);
    XQ_EQ_I64(g_qm.movedFirst, 0);
    XQ_EQ_I64(g_qm.movedLast, 0);
    XQ_EQ_I64(g_qm.movedDest, 2);
    /* 反向：把末列搬到列首。 */
    XQ_CHECK(XAbstractItemModel_moveColumn(m, 1, 0));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 1), "a");
    xqModel_resetSignals();
    XQ_CHECK(!XAbstractItemModel_moveColumn(m, 1, 1));
    XQ_CHECK(!XAbstractItemModel_moveColumn(m, 0, 1));
    XQ_EQ_I64(g_qm.columnsMoved, 0);

    /* P3-13/P3-14：checkIndex 逐条对齐 Qt 6.8
       （qabstractitemmodel.cpp:3586-3641）。 */
    /* 有效索引 + 默认选项：通过。 */
    XQ_CHECK(XAbstractItemModel_checkIndex(m, 0, 0,
                                           XCheckIndexOption_NoOption));
    XQ_CHECK(XAbstractItemModel_checkIndex(m, 2, 1,
                                           XCheckIndexOption_NoOption));
    /* 越界：默认选项做父索引（根）的 rowCount/columnCount 区间校验 ⇒ 拒绝。 */
    XQ_CHECK(!XAbstractItemModel_checkIndex(m, 3, 0,
                                            XCheckIndexOption_NoOption));
    XQ_CHECK(!XAbstractItemModel_checkIndex(m, 0, 2,
                                            XCheckIndexOption_NoOption));
    XQ_CHECK(!XAbstractItemModel_checkIndex(m, 3, 0,
                                            XCheckIndexOption_IndexIsValid));
    /* DoNotUseParent：Qt 把区间校验整段放在该 if 内 ⇒ 越界也放过。 */
    XQ_CHECK(XAbstractItemModel_checkIndex(m, 3, 0,
                                           XCheckIndexOption_DoNotUseParent));
    /* 无效索引（本库以 (-1,-1) 表达）：默认选项**放过**（Qt 无条件信任
       无效索引），声明 IndexIsValid 才拒绝。 */
    XQ_CHECK(XAbstractItemModel_checkIndex(m, -1, -1,
                                           XCheckIndexOption_NoOption));
    XQ_CHECK(!XAbstractItemModel_checkIndex(m, -1, -1,
                                            XCheckIndexOption_IndexIsValid));
    /* ParentIsInvalid：平铺模型 parent 恒为根（-1）⇒ 恒满足。 */
    XQ_CHECK(XAbstractItemModel_checkIndex(m, 0, 0,
                                           XCheckIndexOption_ParentIsInvalid));
    XQ_CHECK(XAbstractItemModel_checkIndex(
        m, 0, 0, XCheckIndexOption_DoNotUseParent |
                     XCheckIndexOption_ParentIsInvalid));
    /* NULL 模型：默认选项无行/列数可验 ⇒ 拒绝；DoNotUseParent 跳过校验
       ⇒ 放过（与 Qt 的「索引不属于本模型」分支同向：无可校验即不信）。 */
    XQ_CHECK(!XAbstractItemModel_checkIndex(NULL, 0, 0,
                                            XCheckIndexOption_NoOption));
    XQ_CHECK(XAbstractItemModel_checkIndex(NULL, 0, 0,
                                           XCheckIndexOption_DoNotUseParent));
    XQ_CHECK(!XAbstractItemModel_checkIndex(NULL, 0, 0,
                                            XCheckIndexOption_IndexIsValid));

    XClassDelete((XClass*)m);
}

/**
 * @brief      moveRows/moveColumns 的 Qt 6.8 同父重排语义锁（「move 族」
 *             专项复核：模型实现已在位，本锁钉语义与非法目标位）。
 * @details    Qt 取证：
 *             - 合法目标位：`QAbstractItemModelPrivate::allowMove`
 *               （qabstractitemmodel.cpp:2979-2983）同父下
 *               `return !(destinationStart >= start
 *                         && destinationStart <= end + 1);`
 *               ⇒ 目标只能落在源块**之前**（< sourceRow）或**之后**
 *               （> sourceRow+count）；两端点是空操作、区间内部非法，
 *               一律返回 false 且模型不变、不发信号（文档
 *               qabstractitemmodel.cpp:3040-3045 "you must ensure that the
 *               destinationChild is not within the range of sourceFirst and
 *               sourceLast + 1 ... This method returns false"）。
 *             - 信号：beginMoveRows/endMoveRows 只发
 *               rowsAboutToBeMoved + rowsMoved（qabstractitemmodel.cpp:
 *               3120 / :3155），**不发** layoutAboutToBeChanged/
 *               layoutChanged（布局族只在 sort 路径发）。
 *             - 跨父：Qt 的 sourceParent/destinationParent 在本库平铺模型
 *               下恒为根（形参已省，XAbstractItemModel.h moveRows 注释）⇒
 *               `sourceParent != destinationParent` 分支无从表达，N/A。
 *             - 逐角色数据跟随：已由 XModelIndexSelectionAlignTest.c 的
 *               `roleCellsFollowStructuralChanges` ⑦⑧ 锁住，此处不重复。
 *             - 选区跟随：Qt 由持久索引（QPersistentModelIndex）经
 *               QItemSelectionModel 的 rowsAboutToBeMoved/rowsMoved →
 *               layout 两段转接维护；本库无持久索引子系统、选择模型未接
 *               模型结构信号 ⇒ 属**独立缺口**，不在模型侧伪造。
 *             [本用例实抓缺陷] 修复前只拒两端点：dest 落在源区间内部时
 *             行移动覆盖错行（如 5 行 moveRows(1,2,2) 把 r0 行覆盖成
 *             r2）、列移动以负 shift 转 `(size_t)` 触发巨量 memmove
 *             （越界写/崩溃）——故下方"内部目标位"断言先红后绿。
 */
XQ_TEST(XAbstractItemModel, moveRowsColumnsQtSemantics)
{
    static const char* const rowText[5] = {"r0", "r1", "r2", "r3", "r4"};
    static const char* const colText[5] = {"c0", "c1", "c2", "c3", "c4"};
    static const char* const headText[5] = {"h0", "h1", "h2", "h3", "h4"};
    XAbstractItemModel* m = XAbstractItemModel_create();
    int i;
    XQ_REQUIRE(m != NULL);
    XAbstractItemModel_setDimension(m, 5, 2);
    for (i = 0; i < 5; ++i) {
        XQ_CHECK(XAbstractItemModel_setData_2(m, i, 0, rowText[i]));
        XQ_CHECK(XAbstractItemModel_setData_2(m, i, 1, colText[i]));
        XQ_CHECK(XAbstractItemModel_setHeaderData_2(m, i, 1, headText[i]));
    }
    xqModel_resetSignals();
    xqModel_connect(m);

    /* ① 行块向后插到**中间**（合法区：dest < 1 或 dest > 3）：
       源 [1,2] 搬到 4 ⇒ r0,r3,r1,r2,r4；整行内容与行头随动；
       aboutTo/moved 各一次且载荷一致；move 不发 layout 族信号。 */
    XQ_CHECK(XAbstractItemModel_moveRows(m, 1, 2, 4));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "r0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "r3");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "r1");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 3, 0), "r2");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 4, 0), "r4");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 1), "c1");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 3, 1), "c2");
    XQ_EQ_STR(XAbstractItemModel_headerData_2(m, 1, 1), "h3");
    XQ_EQ_STR(XAbstractItemModel_headerData_2(m, 2, 1), "h1");
    XQ_EQ_STR(XAbstractItemModel_headerData_2(m, 3, 1), "h2");
    XQ_EQ_I64(g_qm.aboutToRowsMoved, 1);
    XQ_EQ_I64(g_qm.rowsMoved, 1);
    XQ_EQ_I64(g_qm.aboutToMovedFirst, 1);
    XQ_EQ_I64(g_qm.aboutToMovedLast, 2);
    XQ_EQ_I64(g_qm.aboutToMovedDest, 4);
    XQ_EQ_I64(g_qm.movedFirst, 1);
    XQ_EQ_I64(g_qm.movedLast, 2);
    XQ_EQ_I64(g_qm.movedDest, 4);
    XQ_EQ_I64(g_qm.layoutAboutTo, 0);
    XQ_EQ_I64(g_qm.layoutChanged, 0);

    /* ② 行块向前插到中间：源 [3,4]（r2,r4）搬到 1 ⇒ r0,r2,r4,r3,r1。 */
    xqModel_resetSignals();
    XQ_CHECK(XAbstractItemModel_moveRows(m, 3, 2, 1));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "r0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "r2");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "r4");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 3, 0), "r3");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 4, 0), "r1");
    XQ_EQ_STR(XAbstractItemModel_headerData_2(m, 1, 1), "h2");
    XQ_EQ_STR(XAbstractItemModel_headerData_2(m, 2, 1), "h4");
    XQ_EQ_I64(g_qm.aboutToRowsMoved, 1);
    XQ_EQ_I64(g_qm.rowsMoved, 1);
    XQ_EQ_I64(g_qm.movedFirst, 3);
    XQ_EQ_I64(g_qm.movedLast, 4);
    XQ_EQ_I64(g_qm.movedDest, 1);

    /* ③ 非法目标位（Qt allowMove）：dest 落在 [src, src+count] 内 ⇒
       false、模型原样、零信号。修复前 dest=2（源 [1,2] 的内部）会返回
       true 并把 r0 行覆盖成 r2（错行）。 */
    xqModel_resetSignals();
    XQ_CHECK(!XAbstractItemModel_moveRows(m, 1, 2, 2));
    /* 块内更深处同样非法：源 [1,3]，dest=2/3 ∈ [1,4] ⇒ 拒（旧实现在
       这里会以写入位 -1 越界写单元格向量）。 */
    XQ_CHECK(!XAbstractItemModel_moveRows(m, 1, 3, 2));
    XQ_CHECK(!XAbstractItemModel_moveRows(m, 1, 3, 3));
    XQ_CHECK(!XAbstractItemModel_moveRows(m, 1, 1, 1)); /* 端点=空操作。 */
    XQ_CHECK(!XAbstractItemModel_moveRows(m, 1, 1, 2)); /* 端点=空操作。 */
    XQ_EQ_I64(g_qm.aboutToRowsMoved, 0);
    XQ_EQ_I64(g_qm.rowsMoved, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "r0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "r2");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "r4");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 3, 0), "r3");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 4, 0), "r1");
    XQ_EQ_STR(XAbstractItemModel_headerData_2(m, 0, 1), "h0");
    XQ_EQ_STR(XAbstractItemModel_headerData_2(m, 2, 1), "h4");

    XClassDelete((XClass*)m);

    /* ④ 列块（2x4）：源列 [0,1] 搬到 3 ⇒ C,A,B,D；列头随动 + 载荷。 */
    {
        static const char* const hdr[4] = {"H0", "H1", "H2", "H3"};
        XAbstractItemModel* cm = XAbstractItemModel_create();
        XQ_REQUIRE(cm != NULL);
        XAbstractItemModel_setDimension(cm, 2, 4);
        XQ_CHECK(XAbstractItemModel_setData_2(cm, 0, 0, "A"));
        XQ_CHECK(XAbstractItemModel_setData_2(cm, 0, 1, "B"));
        XQ_CHECK(XAbstractItemModel_setData_2(cm, 0, 2, "C"));
        XQ_CHECK(XAbstractItemModel_setData_2(cm, 0, 3, "D"));
        XQ_CHECK(XAbstractItemModel_setData_2(cm, 1, 0, "a"));
        XQ_CHECK(XAbstractItemModel_setData_2(cm, 1, 1, "b"));
        XQ_CHECK(XAbstractItemModel_setData_2(cm, 1, 2, "c"));
        XQ_CHECK(XAbstractItemModel_setData_2(cm, 1, 3, "d"));
        for (i = 0; i < 4; ++i)
            XQ_CHECK(XAbstractItemModel_setHeaderData_2(cm, i, 0, hdr[i]));
        xqModel_resetSignals();
        xqModel_connect(cm);
        XQ_CHECK(XAbstractItemModel_moveColumns(cm, 0, 2, 3));
        XQ_EQ_STR(XAbstractItemModel_data_2(cm, 0, 0), "C");
        XQ_EQ_STR(XAbstractItemModel_data_2(cm, 0, 1), "A");
        XQ_EQ_STR(XAbstractItemModel_data_2(cm, 0, 2), "B");
        XQ_EQ_STR(XAbstractItemModel_data_2(cm, 0, 3), "D");
        XQ_EQ_STR(XAbstractItemModel_data_2(cm, 1, 1), "a");
        XQ_EQ_STR(XAbstractItemModel_headerData_2(cm, 0, 0), "H2");
        XQ_EQ_STR(XAbstractItemModel_headerData_2(cm, 1, 0), "H0");
        XQ_EQ_STR(XAbstractItemModel_headerData_2(cm, 2, 0), "H1");
        XQ_EQ_I64(g_qm.aboutToColsMoved, 1);
        XQ_EQ_I64(g_qm.columnsMoved, 1);
        XQ_EQ_I64(g_qm.aboutToMovedFirst, 0);
        XQ_EQ_I64(g_qm.aboutToMovedLast, 1);
        XQ_EQ_I64(g_qm.aboutToMovedDest, 3);
        XQ_EQ_I64(g_qm.movedDest, 3);
        XQ_EQ_I64(g_qm.layoutAboutTo, 0);
        XQ_EQ_I64(g_qm.layoutChanged, 0);
        /* 反向单列：B（当前列 2）搬到列首 ⇒ B,C,A,D。 */
        xqModel_resetSignals();
        XQ_CHECK(XAbstractItemModel_moveColumn(cm, 2, 0));
        XQ_EQ_STR(XAbstractItemModel_data_2(cm, 0, 0), "B");
        XQ_EQ_STR(XAbstractItemModel_data_2(cm, 0, 1), "C");
        XQ_EQ_STR(XAbstractItemModel_data_2(cm, 0, 2), "A");
        XQ_EQ_STR(XAbstractItemModel_headerData_2(cm, 0, 0), "H1");
        XQ_EQ_STR(XAbstractItemModel_headerData_2(cm, 1, 0), "H2");
        XQ_EQ_I64(g_qm.columnsMoved, 1);
        /* 列的内部目标位非法：源 [0,2] ⇒ dest=1/2 ∈ [0,3] 均拒；旧实现
           在此以负 shift 转 (size_t) 触发巨量 memmove（越界写/崩溃）。 */
        xqModel_resetSignals();
        XQ_CHECK(!XAbstractItemModel_moveColumns(cm, 0, 2, 1));
        XQ_CHECK(!XAbstractItemModel_moveColumns(cm, 0, 2, 2));
        XQ_CHECK(!XAbstractItemModel_moveColumns(cm, 0, 3, 2));
        XQ_EQ_I64(g_qm.aboutToColsMoved, 0);
        XQ_EQ_I64(g_qm.columnsMoved, 0);
        XQ_EQ_STR(XAbstractItemModel_data_2(cm, 0, 0), "B");
        XQ_EQ_STR(XAbstractItemModel_data_2(cm, 0, 1), "C");
        XQ_EQ_STR(XAbstractItemModel_data_2(cm, 0, 2), "A");
        XQ_EQ_STR(XAbstractItemModel_headerData_2(cm, 0, 0), "H1");
        XClassDelete((XClass*)cm);
    }

    /* ⑤ 0 列模型的行移动（仅行头随动；cols==0 不得解引用空单元格向量）。 */
    {
        XAbstractItemModel* zm = XAbstractItemModel_create();
        XQ_REQUIRE(zm != NULL);
        XAbstractItemModel_setDimension(zm, 3, 0);
        XQ_CHECK(XAbstractItemModel_setHeaderData_2(zm, 0, 1, "z0"));
        XQ_CHECK(XAbstractItemModel_setHeaderData_2(zm, 1, 1, "z1"));
        XQ_CHECK(XAbstractItemModel_setHeaderData_2(zm, 2, 1, "z2"));
        xqModel_resetSignals();
        xqModel_connect(zm);
        XQ_CHECK(XAbstractItemModel_moveRows(zm, 0, 1, 3));
        XQ_EQ_STR(XAbstractItemModel_headerData_2(zm, 0, 1), "z1");
        XQ_EQ_STR(XAbstractItemModel_headerData_2(zm, 1, 1), "z2");
        XQ_EQ_STR(XAbstractItemModel_headerData_2(zm, 2, 1), "z0");
        XQ_EQ_I64(g_qm.rowsMoved, 1);
        /* 0 列模型的内部目标位同样拒（旧实现会以 heads + (-1) 越界写）。 */
        XQ_CHECK(!XAbstractItemModel_moveRows(zm, 0, 2, 1));
        XQ_CHECK(!XAbstractItemModel_moveRows(zm, 0, 2, 2));
        XQ_EQ_STR(XAbstractItemModel_headerData_2(zm, 0, 1), "z1");
        XQ_EQ_STR(XAbstractItemModel_headerData_2(zm, 2, 1), "z0");
        XClassDelete((XClass*)zm);
    }

    /* ⑥ 标准模型（GAP-06）经基类实现继承 move 语义——视图 InternalMove
       拖放路径（XAbstractItemView.c:4579）走的正是该入口。 */
    {
        XAbstractItemModel* sm =
            (XAbstractItemModel*)XStandardItemModel_create();
        XQ_REQUIRE(sm != NULL);
        XAbstractItemModel_setDimension(sm, 3, 2);
        XQ_CHECK(XAbstractItemModel_setData_2(sm, 0, 0, "s0"));
        XQ_CHECK(XAbstractItemModel_setData_2(sm, 1, 0, "s1"));
        XQ_CHECK(XAbstractItemModel_setData_2(sm, 2, 0, "s2"));
        XQ_CHECK(XAbstractItemModel_setData_2(sm, 1, 1, "y1"));
        xqModel_resetSignals();
        xqModel_connect(sm);
        XQ_CHECK(XAbstractItemModel_moveRow(sm, 0, 3));
        XQ_EQ_STR(XAbstractItemModel_data_2(sm, 0, 0), "s1");
        XQ_EQ_STR(XAbstractItemModel_data_2(sm, 1, 0), "s2");
        XQ_EQ_STR(XAbstractItemModel_data_2(sm, 2, 0), "s0");
        XQ_EQ_STR(XAbstractItemModel_data_2(sm, 0, 1), "y1");
        XQ_EQ_I64(g_qm.rowsMoved, 1);
        XClassDelete((XClass*)sm);
    }
}

/** @brief 重置/布局协议与 flags 虚槽重载（gap 133/137）。 */
XQ_TEST(XAbstractItemModel, resetLayoutAndFlagsSlot)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQEditableModel em;
    XQ_REQUIRE(m != NULL);

    xqModel_resetSignals();
    xqModel_connect(m);
    /* beginResetModel/endResetModel 成对发 aboutTo + 事后信号（只发信号，
       不改数据）。 */
    XAbstractItemModel_beginResetModel(m);
    XQ_EQ_I64(g_qm.aboutToReset, 1);
    XQ_EQ_I64(g_qm.modelReset, 0);
    XAbstractItemModel_endResetModel(m);
    XQ_EQ_I64(g_qm.modelReset, 1);

    /* sort（GAP-06 拆分后基类缺省 = 空操作，Qt 口径）：**不排序、零
       信号**——「设上就能排」落标准模型（见 sortBaseNoopStandardItemSorts
       用例，那里同时锁 VerticalSortHint 载荷）。 */
    XAbstractItemModel_setDimension(m, 2, 1);
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 0, "b"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 1, 0, "a"));
    xqModel_resetSignals();
    XAbstractItemModel_sort(m, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "b");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "a");
    XQ_EQ_I64(g_qm.layoutAboutTo, 0);
    XQ_EQ_I64(g_qm.layoutChanged, 0);

    /* flags 虚槽：基类 Selectable|Enabled（33）；派生重载后并上
       ItemIsEditable（2）⇒ 35。无效索引不受重载影响（NoItemFlags）。 */
    XQ_EQ_I64(XAbstractItemModel_flags_base(m, 0, 0),
              XItemFlag_ItemIsSelectable | XItemFlag_ItemIsEnabled);
    xqEditableModel_init(&em);
    XQ_EQ_I64(XAbstractItemModel_flags_base(&em.m_base, 0, 0),
              XItemFlag_ItemIsSelectable | XItemFlag_ItemIsEnabled |
                  XItemFlag_ItemIsEditable);
    XQ_EQ_I64(XAbstractItemModel_flags_base(&em.m_base, 9, 9),
              XItemFlag_NoItemFlags);
    /* 基类缺省口径保持原值（经 XClass_Parent 查基类虚表槽取，
     * 不经派生重载）。 */
    XQ_EQ_I64(XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Flags,
                            int (*)(const XAbstractItemModel*, int, int))
                  (&em.m_base, 0, 0),
              XItemFlag_ItemIsSelectable | XItemFlag_ItemIsEnabled);
    XClassDeinit((XClass*)&em);

    XClassDelete((XClass*)m);
}

/** @brief GAP-06 回归锁：基类 sort 空实现 / 标准模型排序（2026-11-24）。
 *
 *  对齐 Qt 6.8：QAbstractItemModel::sort 缺省「什么都不做」
 *  （qabstractitemmodel.cpp:2471-2476，文档原文 "The base class
 *  implementation does nothing."）；「设上就能排」是 QStandardItemModel
 *  一族的职责位。本框架拆分后：基类缺省 = 空操作（不排序、零信号）；
 *  XStandardItemModel 覆写 EXAbstractItemModel_Sort 承载原排序口径
 *  （按列文本稳定重排整行 + layoutAboutToBeChanged/layoutChanged +
 *  VerticalSortHint）。覆盖：① 裸基类 sort 三种入参都不排、零信号；
 *  ② **未覆写 sort 的派生模型继承同一空缺省**（XQEditableModel）；
 *  ③ 标准模型经 **XAbstractItemModel_sort 虚槽分派入口**（即视图
 *  sortByColumn/表头点击走的那条路）真排序 + 两族布局信号 + hint
 *  载荷（P3-12 断言随迁至此）+ 升序/降序双向；④ 越界列照旧零信号
 *  早退。 */
XQ_TEST(XAbstractItemModel, sortBaseNoopStandardItemSorts)
{
    XAbstractItemModel* base = XAbstractItemModel_create();
    XQEditableModel em;                 /* 未覆写 sort 的派生模型。 */
    XStandardItemModel* std = XStandardItemModel_create();
    XQ_REQUIRE(base != NULL && std != NULL);

    /* ① 裸基类：sort 是空操作——行序不动、布局族零信号（升序/降序/
     *    越界列三种入参同口径；早退在派生实现里，基类根本不判列）。 */
    XAbstractItemModel_setDimension(base, 3, 1);
    XQ_CHECK(XAbstractItemModel_setData_2(base, 0, 0, "c"));
    XQ_CHECK(XAbstractItemModel_setData_2(base, 1, 0, "a"));
    XQ_CHECK(XAbstractItemModel_setData_2(base, 2, 0, "b"));
    xqModel_resetSignals();
    xqModel_connect(base);
    XAbstractItemModel_sort(base, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(base, 0, 0), "c");
    XQ_EQ_STR(XAbstractItemModel_data_2(base, 1, 0), "a");
    XQ_EQ_STR(XAbstractItemModel_data_2(base, 2, 0), "b");
    XQ_EQ_I64(g_qm.layoutAboutTo, 0);
    XQ_EQ_I64(g_qm.layoutChanged, 0);
    XAbstractItemModel_sort(base, 0, 1);
    XAbstractItemModel_sort(base, 9, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(base, 0, 0), "c");
    XQ_EQ_I64(g_qm.layoutAboutTo, 0);
    XQ_EQ_I64(g_qm.layoutChanged, 0);
    XClassDelete((XClass*)base);

    /* ② 派生模型未覆写 sort ⇒ 继承基类空缺省（Qt 同）：排序静默。 */
    xqEditableModel_init(&em);
    XAbstractItemModel_setDimension(&em.m_base, 2, 1);
    XQ_CHECK(XAbstractItemModel_setData_2(&em.m_base, 0, 0, "b"));
    XQ_CHECK(XAbstractItemModel_setData_2(&em.m_base, 1, 0, "a"));
    xqModel_resetSignals();
    xqModel_connect(&em.m_base);
    XAbstractItemModel_sort(&em.m_base, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(&em.m_base, 0, 0), "b");
    XQ_EQ_STR(XAbstractItemModel_data_2(&em.m_base, 1, 0), "a");
    XQ_EQ_I64(g_qm.layoutAboutTo, 0);
    XQ_EQ_I64(g_qm.layoutChanged, 0);
    XClassDeinit((XClass*)&em);

    /* ③ 标准模型：同一批数据（c/a/b）经虚槽分派入口真排序。 */
    XAbstractItemModel_setDimension(&std->m_base, 3, 1);
    XQ_CHECK(XAbstractItemModel_setData_2(&std->m_base, 0, 0, "c"));
    XQ_CHECK(XAbstractItemModel_setData_2(&std->m_base, 1, 0, "a"));
    XQ_CHECK(XAbstractItemModel_setData_2(&std->m_base, 2, 0, "b"));
    xqModel_resetSignals();
    xqModel_connect(&std->m_base);
    XAbstractItemModel_sort(&std->m_base, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(&std->m_base, 0, 0), "a");
    XQ_EQ_STR(XAbstractItemModel_data_2(&std->m_base, 1, 0), "b");
    XQ_EQ_STR(XAbstractItemModel_data_2(&std->m_base, 2, 0), "c");
    XQ_EQ_I64(g_qm.layoutAboutTo, 1);
    XQ_EQ_I64(g_qm.layoutChanged, 1);
    /* P3-12（随迁）：layout 族的 hint 末位形参真的带载荷。按列重排行
     * = Qt 的「竖向排序」⇒ VerticalSortHint（qsortfilterproxymodel.cpp:
     * 609/619 同款）。 */
    XQ_EQ_I64(g_qm.layoutHint, XLayoutChangeHint_VerticalSortHint);
    /* 降序反向。 */
    xqModel_resetSignals();
    XAbstractItemModel_sort(&std->m_base, 0, 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(&std->m_base, 0, 0), "c");
    XQ_EQ_STR(XAbstractItemModel_data_2(&std->m_base, 2, 0), "a");
    XQ_EQ_I64(g_qm.layoutChanged, 1);
    /* 越界列：标准模型实现的列校验早退 ⇒ 零信号（与基类时代口径一致）。 */
    xqModel_resetSignals();
    XAbstractItemModel_sort(&std->m_base, 9, 0);
    XQ_EQ_I64(g_qm.layoutAboutTo, 0);
    XQ_EQ_I64(g_qm.layoutChanged, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(&std->m_base, 0, 0), "c");
    XClassDelete((XClass*)std);
}

/* ==================== ⑨ submit / revert 虚槽（2026-11-21 开放） ========== */

/** @brief 计数型派生模型：重载 submit/revert，记录调用次数与返回值。 */
XCLASS_DEFINE_BEGING(XQSubmitModel)
XCLASS_DEFINE_EXTEND_END(XQSubmitModel, XAbstractItemModel)

typedef struct XQSubmitModel
{
    XAbstractItemModel m_base;
} XQSubmitModel;

static int g_xqSubmits;
static int g_xqReverts;
static bool g_xqSubmitResult;

static bool xqSubmitModel_submit(XAbstractItemModel* self)
{
    (void)self;
    ++g_xqSubmits;
    return g_xqSubmitResult;
}

static void xqSubmitModel_revert(XAbstractItemModel* self)
{
    (void)self;
    ++g_xqReverts;
}

static void xqSubmitModel_deinit(XQSubmitModel* self)
{
    if (!self) return;
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))(&self->m_base);
}

static XVtable* XQSubmitModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQSubmitModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqSubmitModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Submit, xqSubmitModel_submit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Revert, xqSubmitModel_revert);
    return XVTABLE_DEFAULT;
}

static void xqSubmitModel_init(XQSubmitModel* self)
{
    if (!self) return;
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XQSubmitModel);
    XAbstractItemModel_setDimension(&self->m_base, 1, 1);
}

/**
 * @brief      submit/revert 是**虚槽**（派生模型可覆写）且缺省口径同 Qt。
 * @details    对标 Qt `virtual bool submit()` / `virtual void revert()`
 *             （qabstractitemmodel.h:384-385）：
 *             - 基类缺省 submit 返回 **true**（基类无编辑暂存区，
 *               qabstractitemmodel.cpp:2455-2460）、revert 空操作；
 *             - 派生覆写后经 `XAbstractItemModel_submit/revert` 分派**生效**。
 * @note       〔2026-11-21 开放〕此前两者是普通函数、不在虚表 ⇒ 派生模型
 *             无法覆写（矩阵 §2「虚函数面」能力面缺口）。本用例锁住
 *             「槽已注册 + 覆写生效 + 缺省不变」三件事。
 */
XQ_TEST(XAbstractItemModel, submitRevertAreVirtual)
{
    XAbstractItemModel* base = XAbstractItemModel_create();
    XQSubmitModel derived;
    XQ_REQUIRE(base != NULL);
    XAbstractItemModel_setDimension(base, 1, 1);

    /* ① 槽已注册（能力面：派生可覆写）。 */
    XQ_CHECK(XClassGetVirtualFunc(base, EXAbstractItemModel_Submit, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(base, EXAbstractItemModel_Revert, bool) !=
             NULL);
    /* ② 基类缺省口径：submit 恒 true、revert 空操作（可反复调用不崩）。 */
    XQ_CHECK(XAbstractItemModel_submit(base));
    XAbstractItemModel_revert(base);
    XAbstractItemModel_revert(base);

    /* ③ 派生覆写经公开入口分派生效，且返回值透传。 */
    xqSubmitModel_init(&derived);
    g_xqSubmits = 0;
    g_xqReverts = 0;
    g_xqSubmitResult = false;
    XQ_CHECK(!XAbstractItemModel_submit(&derived.m_base));
    XQ_EQ_I64(g_xqSubmits, 1);
    g_xqSubmitResult = true;
    XQ_CHECK(XAbstractItemModel_submit(&derived.m_base));
    XQ_EQ_I64(g_xqSubmits, 2);
    XAbstractItemModel_revert(&derived.m_base);
    XQ_EQ_I64(g_xqReverts, 1);
    XClassDeinit((XClass*)&derived);

    XClassDelete((XClass*)base);
}

/* ==================== ⑩ 模型族虚槽（2026-11-21 Lane A1） ==================== */

/**
 * @brief 派生模型附加状态（**指定初始化器**——结构体初值铁律：新增/插位
 *        字段不牵连其余初值，禁止位置初始化器）。
 */
typedef struct XQVirtualState
{
    int m_setDataCalls;      /**< 派生 SetData 槽被调次数。 */
    int m_rowCountDelta;     /**< 派生 RowCount 槽相对基类的增量。 */
    int m_parentFallbackOk;  /**< 派生槽内 XClass_Parent 回落是否成功（1/0）。 */
    int m_blockedRow;        /**< 该行上的 setData 被派生拒绝（-1=不拦）。 */
    /* 〔2026-11-30 提槽〕moveRows 覆写观测（槽位追加批次）。 */
    int m_moveCalls;         /**< 派生 MoveRows 槽被调次数。 */
    int m_moveBlockedRow;    /**< 该行上的 moveRows 被派生拒绝（-1=不拦）。 */
    int m_moveParentOk;      /**< moveRows 槽内父类回落成功（1/0）。 */
} XQVirtualState;

static XQVirtualState g_xqVirtual = {
    .m_setDataCalls = 0,
    .m_rowCountDelta = 0,
    .m_parentFallbackOk = 0,
    .m_blockedRow = -1,
    .m_moveCalls = 0,
    .m_moveBlockedRow = -1,
    .m_moveParentOk = 0,
};

/** @brief 派生模型：只覆写 SetData / RowCount 两个虚槽（其余 18 个走基类
 *         缺省，用例里逐项验证）。 */
XCLASS_DEFINE_BEGING(XQVirtualModel)
XCLASS_DEFINE_EXTEND_END(XQVirtualModel, XAbstractItemModel)

typedef struct XQVirtualModel
{
    XAbstractItemModel m_base; /**< 基类子对象（必须是第一个成员）。 */
} XQVirtualModel;

/** @brief 派生 SetData 覆写：记调用次数 → 经 XClass_Parent 回落父类口径
 *         完成真正的写入 → 指定行上「拒绝写入」以证明返回值透传。
 *  @note 槽内回落父类口径走 XClass_Parent（查**基类虚表槽**，不经对象
 *        虚表），与 XQEditableModel 的 flags 回落同款契约。 */
static bool xqVirtualModel_setData(XAbstractItemModel* self, int row, int col,
                                    const XString* value)
{
    ++g_xqVirtual.m_setDataCalls;
    if (row == g_xqVirtual.m_blockedRow) return false;
    g_xqVirtual.m_parentFallbackOk =
        XClass_Parent(XAbstractItemModel, EXAbstractItemModel_SetData,
                      bool (*)(XAbstractItemModel*, int, int,
                               const XString*))(self, row, col, value) ? 1 : 0;
    return g_xqVirtual.m_parentFallbackOk != 0;
}

/** @brief 派生 RowCount 覆写：在基类行数上加 m_rowCountDelta。 */
static int xqVirtualModel_rowCount(const XAbstractItemModel* self)
{
    int base = XClass_Parent(XAbstractItemModel, EXAbstractItemModel_RowCount,
                             int (*)(const XAbstractItemModel*))(self);
    return base + g_xqVirtual.m_rowCountDelta;
}

/* 〔2026-11-30 提槽〕派生 MoveRows 覆写：记调用次数 → 指定行拒绝（返回值
 * 透传）→ 经 XClass_Parent 回落父类口径完成真正的搬移（基类缺省实现含
 * rowsAboutToBeMoved/rowsMoved 成对发射——Qt beginMoveRows/endMoveRows
 * 的等价义务由父类缺省承担，派生覆写须自带同款发射的契约由此用例佐证：
 * 覆写经父类回落时两信号照发 ⇒ 选区跟随/视图刷新链路不断）。 */
static bool xqVirtualModel_moveRows(XAbstractItemModel* self, int sourceRow,
                                    int count, int destinationChild)
{
    bool ok;
    ++g_xqVirtual.m_moveCalls;
    if (sourceRow == g_xqVirtual.m_moveBlockedRow) return false;
    ok = XClass_Parent(XAbstractItemModel, EXAbstractItemModel_MoveRows,
                       bool (*)(XAbstractItemModel*, int, int, int))(
                           self, sourceRow, count, destinationChild);
    if (ok) g_xqVirtual.m_moveParentOk = 1;
    return ok;
}

static void xqVirtualModel_deinit(XQVirtualModel* self)
{
    if (!self) return;
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))(&self->m_base);
}

/* 命名必须与 XClassSetVtable(XQVirtualModel) 展开的符号逐字一致。 */
static XVtable* XQVirtualModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQVirtualModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqVirtualModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_SetData,
                             xqVirtualModel_setData);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_RowCount,
                             xqVirtualModel_rowCount);
    /* 〔2026-11-30 提槽〕派生覆写 moveRows（虚槽注册批次的覆写样板）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_MoveRows,
                             xqVirtualModel_moveRows);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化派生模型（栈对象，2x2；析构用 XClassDeinit）。 */
static void xqVirtualModel_init(XQVirtualModel* self)
{
    if (!self) return;
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XQVirtualModel);
    XAbstractItemModel_setDimension(&self->m_base, 2, 2);
}

/**
 * @brief      模型族 20 个虚槽已登记（能力面：派生模型可覆写）。
 * @details    〔2026-11-21 Lane A1〕Qt 把这批成员声明为 virtual，而本框架
 *             同名 X 入口此前是**普通函数**（不在虚表）⇒ 派生模型无法按
 *             Qt 方式重载（对齐矩阵 §2「虚函数面」能力面缺口）。本用例
 *             锁住「槽已挂进虚表」这件事（逐槽查虚表槽非空）。
 */
XQ_TEST(XAbstractItemModel, virtualSlotsRegistered)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(m != NULL);

    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_Buddy, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_CanFetchMore, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_ClearItemData, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_ColumnCount, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_FetchMore, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_HasChildren, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_InsertColumns, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_InsertRows, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_ItemData, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_MimeTypes, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_RemoveColumns, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_RemoveRows, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_RoleNames, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_RowCount, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_SetData, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_SetItemData, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_Sort, bool) != NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_Span, bool) != NULL);
    /* 〔2026-11-30 提槽〕moveRows/moveColumns 虚槽（槽位追加批次；
     *  摘除 class_init 的两条挂表即本断言红——抓「槽未注册」回归）。 */
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_MoveRows, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_MoveColumns, bool) !=
             NULL);
#if XMIMEDATA_ON
    /* mimeData / dropMimeData 的挂表随 XMIMEDATA_ON 裁剪（枚举槽位恒在）。 */
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_MimeData, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(m, EXAbstractItemModel_DropMimeData, bool) !=
             NULL);
#endif

    XClassDelete((XClass*)m);
}

/**
 * @brief      派生模型覆写虚槽真的生效；未覆写的槽仍走基类缺省；派生槽内
 *             的父类回落（XClass_Parent）拿到正确的基类口径。
 * @details    〔2026-11-21 Lane A1〕派生模型 XQVirtualModel 覆写 SetData 与
 *             RowCount 两个虚槽：
 *             - 覆写生效：经**基类公开入口** XAbstractItemModel_setData /
 *               XAbstractItemModel_rowCount 调用时，派生实现被调到
 *               （计数 +1）、副作用落到模型、返回值透传；
 *             - 未覆写的槽（columnCount / hasChildren / span / buddy /
 *               itemData / roleNames / mimeTypes / canFetchMore）仍走基类
 *               缺省；
 *             - 父类回落：派生槽内 XClass_Parent 拿到基类口径（rowCount
 *               基值 = m_rows、setData 父实现真写入）。
 */
XQ_TEST(XAbstractItemModel, derivedOverridesVirtualSlots)
{
    XQVirtualModel derived;
    XMap* map;
    XStringList* types;
    int outRow = -9;
    int outCol = -9;
    int spanR = -9;
    int spanC = -9;

    g_xqVirtual.m_setDataCalls = 0;
    g_xqVirtual.m_rowCountDelta = 0;
    g_xqVirtual.m_parentFallbackOk = 0;
    g_xqVirtual.m_blockedRow = -1;
    xqVirtualModel_init(&derived);

    /* ① 未覆写的槽仍走基类缺省（回归：派生化不得改动缺省口径）。 */
    XQ_EQ_I64(XAbstractItemModel_columnCount(&derived.m_base), 2);
    XQ_EQ_I64(XAbstractItemModel_rowCount(&derived.m_base), 2);
    XQ_CHECK(XAbstractItemModel_hasChildren(&derived.m_base));
    XQ_CHECK(XAbstractItemModel_span(&derived.m_base, 0, 0, &spanR, &spanC));
    XQ_CHECK(spanR == 1 && spanC == 1);
    /* buddy：Qt 缺省「每个条目是自己的伙伴」（qabstractitemmodel.cpp:2487）。 */
    XQ_CHECK(XAbstractItemModel_buddy(&derived.m_base, 1, 1, &outRow, &outCol));
    XQ_CHECK(outRow == 1 && outCol == 1);
    XQ_CHECK(!XAbstractItemModel_canFetchMore(&derived.m_base, -1, -1));
    /* itemData / roleNames / mimeTypes：基类缺省集合（须释放，见下方）。 */
    map = XAbstractItemModel_itemData(&derived.m_base, 0, 0);
    XQ_CHECK(map != NULL);
    XQ_EQ_I64((long long)XMap_size_base((XMapBase*)map), 0);
    XClassDelete((XClass*)map);
    map = XAbstractItemModel_roleNames(&derived.m_base);
    XQ_CHECK(map != NULL);
    XQ_EQ_I64((long long)XMap_size_base((XMapBase*)map), 6);
    XClassDelete((XClass*)map);
    types = XAbstractItemModel_mimeTypes(&derived.m_base);
    XQ_CHECK(types != NULL);
    XQ_EQ_I64((long long)XStringList_size_base(types), 1);
    XClassDelete(types);

    /* ② 覆写真的生效：基类入口调用后派生实现被调到、副作用落到模型、
       返回值透传。 */
    XQ_CHECK(XAbstractItemModel_setData_2(&derived.m_base, 0, 0, "v"));
    XQ_EQ_I64(g_xqVirtual.m_setDataCalls, 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(&derived.m_base, 0, 0), "v");
    /* ③ 父类回落可用：派生槽内 XClass_Parent 拿到的基类口径正确
       （setData 父实现真写入 ⇒ 回落成功）。 */
    XQ_EQ_I64(g_xqVirtual.m_parentFallbackOk, 1);

    /* ④ 派生拒绝：指定行上的 setData 返回 false（返回值透传）、不写入。 */
    g_xqVirtual.m_blockedRow = 1;
    XQ_CHECK(!XAbstractItemModel_setData_2(&derived.m_base, 1, 0, "blocked"));
    XQ_EQ_I64(g_xqVirtual.m_setDataCalls, 2);
    XQ_EQ_STR(XAbstractItemModel_data_2(&derived.m_base, 1, 0), "");

    /* ⑤ RowCount 覆写生效；父类回落给出基类真值（m_rows）。 */
    g_xqVirtual.m_rowCountDelta = 100;
    XQ_EQ_I64(XAbstractItemModel_rowCount(&derived.m_base), 102);
    XQ_EQ_I64(XClass_Parent(XAbstractItemModel, EXAbstractItemModel_RowCount,
                            int (*)(const XAbstractItemModel*))(
                                &derived.m_base),
              2);
    /* ⑥ 基类缺省 HasChildren 经 RowCount/ColumnCount 虚槽求值（Qt 同款：
       `rowCount(parent) > 0 && columnCount(parent) > 0`）⇒ 派生覆写行数
       后仍为 true。 */
    XQ_CHECK(XAbstractItemModel_hasChildren(&derived.m_base));
    g_xqVirtual.m_rowCountDelta = 0;
    g_xqVirtual.m_blockedRow = -1;

    /* ⑦ 基类未覆写的 setItemData 经 SetData 虚槽写入 ⇒ 派生 setData 同样
       被调到（Qt 同款耦合：setItemData 的缺省实现逐 role 调 setData）。
       本模型的 itemData 映射含 Display(0) 与 Edit(2) **两项**（同通道、
       同一 XString 借用指针）⇒ 派生 setData 被调 **2 次**。 */
    {
        XMap* roles = XAbstractItemModel_itemData(&derived.m_base, 0, 0);
        XQ_REQUIRE(roles != NULL);
        XQ_EQ_I64((long long)XMap_size_base((XMapBase*)roles), 2);
        XQ_CHECK(XAbstractItemModel_setItemData(&derived.m_base, 0, 0, roles));
        XQ_EQ_I64(g_xqVirtual.m_setDataCalls, 4);
        XClassDelete((XClass*)roles);
    }

    /* ⑧ 〔2026-11-30 提槽〕moveRows 覆写生效：公开入口调用后派生实现被
       调到；拒绝行返回 false（返回值透传）、模型不动；放行经父类回落
       完成真搬移（行文本随动 ⇒ rowsAboutToBeMoved/rowsMoved 由父类
       缺省成对发射）。便捷入口 moveRow 走公开入口 ⇒ 同样虚分派。 */
    /* 扩到 3 行 1 列（moveRows(0,2,3) 需 dest=3 ≤ rowCount=3）。 */
    XAbstractItemModel_setDimension(&derived.m_base, 3, 1);
    XAbstractItemModel_setData_2(&derived.m_base, 0, 0, "m0");
    XAbstractItemModel_setData_2(&derived.m_base, 1, 0, "m1");
    XAbstractItemModel_setData_2(&derived.m_base, 2, 0, "m2");
    g_xqVirtual.m_moveCalls = 0;
    g_xqVirtual.m_moveParentOk = 0;
    g_xqVirtual.m_moveBlockedRow = -1;
    /* 放行：moveRows(0,2,3) ⇒ [0,1]→[1,2]；派生槽被调、父类回落成功。 */
    XQ_CHECK(XAbstractItemModel_moveRows(&derived.m_base, 0, 2, 3));
    XQ_EQ_I64(g_xqVirtual.m_moveCalls, 1);
    XQ_EQ_I64(g_xqVirtual.m_moveParentOk, 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(&derived.m_base, 1, 0), "m0");
    XQ_EQ_STR(XAbstractItemModel_data_2(&derived.m_base, 2, 0), "m1");
    XQ_EQ_STR(XAbstractItemModel_data_2(&derived.m_base, 0, 0), "m2");
    /* 便捷入口 moveRow 同样经公开入口虚分派到派生实现。 */
    g_xqVirtual.m_moveCalls = 0;
    g_xqVirtual.m_moveParentOk = 0;
    XQ_CHECK(XAbstractItemModel_moveRow(&derived.m_base, 2, 0));
    XQ_EQ_I64(g_xqVirtual.m_moveCalls, 1);
    XQ_EQ_I64(g_xqVirtual.m_moveParentOk, 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(&derived.m_base, 0, 0), "m1");
    /* 拒绝行：派生槽直接 false（父类不落、模型不动）。 */
    g_xqVirtual.m_moveBlockedRow = 0;
    XQ_CHECK(!XAbstractItemModel_moveRows(&derived.m_base, 0, 1, 3));
    XQ_EQ_STR(XAbstractItemModel_data_2(&derived.m_base, 0, 0), "m1");
    g_xqVirtual.m_moveBlockedRow = -1;
    g_xqVirtual.m_moveCalls = 0;
    g_xqVirtual.m_moveParentOk = 0;

    XClassDeinit((XClass*)&derived);
}

/* ==================== [B7 2026-12-08 ③] 树形两表 copy 深拷贝 ====================
 *
 * 缺陷：VXAbstractItemModel_copy 只深拷 m_cells/m_roleCells（平面通道），
 * 漏拷 §B2 树节点表 m_nodes 与 §SP-03 节点逐角色表 m_nodeCells ⇒ 两层树
 * 模型 copy 后 parentIndex()/rowCountAt()/data(子索引) 全部丢失，树形结构
 * 退化成平铺模型（Node 的角色数据连"读回 NULL"都算不上，是结构层面丢失）。
 * Qt 的 QAbstractItemModel 不可拷贝（QObject/Q_DISABLE_COPY），本库的
 * XClassCopy 深拷贝是框架扩展 ⇒ 契约是「副本与原模型同形、互不共享可变
 * 数据」。本用例锁：
 *   ① copy 后 rowCount（顶层 = m_rows）/ rowCountAt（父节点的子数）一致；
 *   ② parentIndex 一致（行/列/internalId/模型指针都指向副本自己）；
 *   ③ 节点角色数据（DisplayRole 与普通 role）读回一致；
 *   ④ 改副本不波及原模型、改原模型不波及副本（深拷贝证据）；
 *   ⑤ 结构独立：副本 appendTreeNode 不改变原子节点数；
 *   ⑥ move 面不受影响：整表转移后树与节点数据随行、源已空。
 */

/** @brief 给索引写一条角色文本（借用 XString，内部深拷贝）。 */
static bool xqModelWriteRoleIndex(XAbstractItemModel* m,
                                  const XModelIndex* idx, int role,
                                  const char* utf8)
{
    XString* s = utf8 ? XString_create_utf8(utf8) : NULL;
    bool ok;
    if (utf8 && !s) return false;
    ok = XAbstractItemModel_setDataRoleIndex(m, idx, role, s);
    if (s) XClassDelete((XClass*)s);
    return ok;
}

XQ_TEST(XAbstractItemModel, copyDeepCopiesTreeNodesAndNodeCells)
{
    XAbstractItemModel* src = XAbstractItemModel_create();
    XAbstractItemModel* dst = XAbstractItemModel_create();
    XAbstractItemModel* moved = XAbstractItemModel_create();
    XModelIndex rootS, c0S, c1S;
    XModelIndex rootD, c0D, c1D;
    XQ_REQUIRE(src != NULL && dst != NULL && moved != NULL);

    /* 造两层树：顶层行 (2,0) 是节点，其下两个子节点 (5,0)/(6,0)；
       子节点数据只存在于 m_nodeCells（节点通道）。 */
    XAbstractItemModel_setDimension(src, 4, 2);
    XQ_CHECK(XAbstractItemModel_setData_2(src, 0, 0, "r0"));
    XQ_CHECK(XAbstractItemModel_setData_2(src, 1, 0, "r1"));
    XQ_CHECK(XAbstractItemModel_setData_2(src, 2, 0, "root"));
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(src, NULL, 2, 0) >= 0);
    rootS = XAbstractItemModel_indexTree(src, 2, 0, NULL);
    XQ_REQUIRE(XModelIndex_isValid(&rootS));
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(src, &rootS, 5, 0) >= 0);
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(src, &rootS, 6, 0) >= 0);
    c0S = XAbstractItemModel_indexTree(src, 5, 0, &rootS);
    c1S = XAbstractItemModel_indexTree(src, 6, 0, &rootS);
    XQ_REQUIRE(XModelIndex_isValid(&c0S) && XModelIndex_isValid(&c1S));
    XQ_CHECK(xqModelWriteRoleIndex(src, &c0S, XItemDataRole_DisplayRole,
                                   "c5"));
    XQ_CHECK(xqModelWriteRoleIndex(src, &c1S, XItemDataRole_DisplayRole,
                                   "c6"));
    /* 非文本角色也走同一张 m_nodeCells（role 5）。 */
    XQ_CHECK(xqModelWriteRoleIndex(src, &c0S, 5, "c5-role5"));
    XQ_EQ_I64(XAbstractItemModel_rowCountAt(src, &rootS), 2);

    /* copy：节点表与节点角色表都必须随副本走。 */
    XClassCopy((XClass*)dst, (const XClass*)src);
    /* ① rowCount / rowCountAt 一致。 */
    XQ_EQ_I64(XAbstractItemModel_rowCount(dst), 4);
    rootD = XAbstractItemModel_indexTree(dst, 2, 0, NULL);
    XQ_REQUIRE(XModelIndex_isValid(&rootD));
    XQ_CHECK(XModelIndex_model(&rootD) == dst);
    XQ_EQ_I64(XModelIndex_internalId(&rootD),
              XModelIndex_internalId(&rootS));
    XQ_EQ_I64(XAbstractItemModel_rowCountAt(dst, &rootD), 2);
    c0D = XAbstractItemModel_indexTree(dst, 5, 0, &rootD);
    c1D = XAbstractItemModel_indexTree(dst, 6, 0, &rootD);
    XQ_REQUIRE(XModelIndex_isValid(&c0D) && XModelIndex_isValid(&c1D));
    /* ② parentIndex 一致（父坐标 + internalId + 归属副本）。 */
    {
        XModelIndex p0 = XAbstractItemModel_parentIndex(dst, &c0D);
        XQ_CHECK(XModelIndex_isValid(&p0));
        XQ_EQ_I64(XModelIndex_row(&p0), 2);
        XQ_EQ_I64(XModelIndex_column(&p0), 0);
        XQ_EQ_I64(XModelIndex_internalId(&p0),
                  XModelIndex_internalId(&rootD));
        XQ_CHECK(XModelIndex_model(&p0) == dst);
        XQ_EQ_I64(XAbstractItemModel_childPosition(dst, &rootD, &c0D), 0);
        XQ_EQ_I64(XAbstractItemModel_childPosition(dst, &rootD, &c1D), 1);
    }
    /* ③ 节点数据（DisplayRole / 普通 role）读回一致；平面数据也在。 */
    XQ_EQ_STR(XString_toUtf8(XModelIndex_data(&c0D,
                                              XItemDataRole_DisplayRole)),
              "c5");
    XQ_EQ_STR(XString_toUtf8(XModelIndex_data(&c1D,
                                              XItemDataRole_DisplayRole)),
              "c6");
    XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRoleIndex(dst, &c0D, 5)),
              "c5-role5");
    XQ_EQ_STR(XAbstractItemModel_data_2(dst, 1, 0), "r1");
    /* ④ 深拷贝独立性：改副本不影响原模型。 */
    XQ_CHECK(xqModelWriteRoleIndex(dst, &c0D, XItemDataRole_DisplayRole,
                                   "c5-copy"));
    XQ_EQ_STR(XString_toUtf8(XModelIndex_data(&c0S,
                                              XItemDataRole_DisplayRole)),
              "c5");
    /* 改原模型不影响副本。 */
    XQ_CHECK(xqModelWriteRoleIndex(src, &c1S, XItemDataRole_DisplayRole,
                                   "c6-src"));
    XQ_EQ_STR(XString_toUtf8(XModelIndex_data(&c1D,
                                              XItemDataRole_DisplayRole)),
              "c6");
    /* ⑤ 结构独立：副本追加节点不改变原模型子节点数。 */
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(dst, &rootD, 7, 0) >= 0);
    XQ_EQ_I64(XAbstractItemModel_rowCountAt(src, &rootS), 2);
    XQ_EQ_I64(XAbstractItemModel_rowCountAt(dst, &rootD), 3);

    /* ⑥ move 面不受影响：整表转移后树结构与节点角色数据随行。 */
    XClassMove((XClass*)moved, (XClass*)dst);
    XQ_EQ_I64(XAbstractItemModel_rowCount(moved), 4);
    {
        XModelIndex mroot = XAbstractItemModel_indexTree(moved, 2, 0, NULL);
        XModelIndex mc0;
        XQ_REQUIRE(XModelIndex_isValid(&mroot));
        XQ_EQ_I64(XAbstractItemModel_rowCountAt(moved, &mroot), 3);
        mc0 = XAbstractItemModel_indexTree(moved, 5, 0, &mroot);
        XQ_REQUIRE(XModelIndex_isValid(&mc0));
        XQ_EQ_STR(XString_toUtf8(XModelIndex_data(
                      &mc0, XItemDataRole_DisplayRole)), "c5-copy");
        XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRoleIndex(moved,
                                                                  &mc0, 5)),
                  "c5-role5");
    }
    /* 被移空的源模型退回空维度/空节点表（XClassMove 契约）。 */
    XQ_EQ_I64(XAbstractItemModel_rowCount(dst), 0);
    {
        XModelIndex stale = XAbstractItemModel_indexTree(dst, 2, 0, NULL);
        XQ_CHECK(!XModelIndex_isValid(&stale));
    }

    XClassDelete((XClass*)moved);
    XClassDelete((XClass*)dst);
    XClassDelete((XClass*)src);
}

/* ==================== [2026-12-11 第五波 MODEL 复核] 回归锁 ==================== */

/** @brief rowsAboutToBeInserted 处理器必须看到**插入前**数据与行数。
 *  Qt beginInsertRows（qabstractitemmodel.cpp:2889-2897）先发 aboutTo、
 *  模型随后才改底层数据；旧 X 实现先插 cells/headers 再发 ⇒ 处理器读到
 *  已平移的格子。本断言直接杀死旧时序。 */
XQ_TEST(XAbstractItemModel, rowsAboutToInsertedSeesPreInsertState)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(m != NULL);
    XAbstractItemModel_setDimension(m, 2, 1);
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 0, "old0"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 1, 0, "old1"));

    xqModel_resetSignals();
    xqModel_connect(m);
    XQ_CHECK(XAbstractItemModel_insertRows(m, 0, 1));
    XQ_EQ_I64(g_qm.aboutToRowsInserted, 1);
    XQ_EQ_I64(g_qm.aboutToRowCount, 2);      /* 插入前行数。 */
    XQ_EQ_STR(g_qm.aboutToCell, "old0");     /* 插入前 (0,0) 文本。 */
    XQ_EQ_I64(g_qm.rowsInserted, 1);
    /* 插入完成后新行在 0、旧数据顺延。 */
    XQ_EQ_I64(XAbstractItemModel_rowCount(m), 3);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "old0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "old1");
    XClassDelete((XClass*)m);
}

/** @brief hasIndex/index 上界走**虚槽** rowCount/columnCount（Qt
 *  qabstractitemmodel.cpp:1969）。派生覆写行数后 hasIndex 同步跟随；
 *  旧 m_rows 直读在 (2,0) 会误判无效。 */
XQ_TEST(XAbstractItemModel, hasIndexFollowsVirtualRowCount)
{
    XQVirtualModel derived;
    int r = -9;
    int c = -9;
    g_xqVirtual.m_rowCountDelta = 100;
    g_xqVirtual.m_blockedRow = -1;
    xqVirtualModel_init(&derived);
    XQ_EQ_I64(XAbstractItemModel_rowCount(&derived.m_base), 102);
    XQ_CHECK(XAbstractItemModel_hasIndex(&derived.m_base, 50, 0));
    XQ_CHECK(XAbstractItemModel_hasIndex(&derived.m_base, 2, 0));
    XQ_CHECK(!XAbstractItemModel_hasIndex(&derived.m_base, 102, 0));
    XQ_CHECK(!XAbstractItemModel_hasIndex(&derived.m_base, 50, 2));
    XQ_CHECK(XAbstractItemModel_index(&derived.m_base, 50, 1, &r, &c));
    XQ_EQ_I64(r, 50);
    XQ_EQ_I64(c, 1);
    g_xqVirtual.m_rowCountDelta = 0;
    XClassDeinit((XClass*)&derived);
}

/** @brief insertColumns/insertColumn 多行布局：每行都在 column 位插空，
 *  既有列数据不错位（旧实现用新行距且 m_cols 逐轮自增 ⇒ r>0 全错）。 */
XQ_TEST(XAbstractItemModel, insertColumnsMultiRowLayout)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    XAbstractItemModel* z;
    XQ_REQUIRE(m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 0, "a0"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 1, "a1"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 1, 0, "b0"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 1, 1, "b1"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 2, 0, "c0"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 2, 1, "c1"));
    XQ_CHECK(XAbstractItemModel_insertColumns(m, 1, 1));
    XQ_EQ_I64(XAbstractItemModel_columnCount(m), 3);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "a0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 1), "");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 2), "a1");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "b0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 1), "");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 2), "b1");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "c0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 1), "");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 2), "c1");
    /* 便捷入口 insertColumn 转发 insertColumns ⇒ 多行同款。 */
    XQ_CHECK(XAbstractItemModel_insertColumn(m, 0));
    XQ_EQ_I64(XAbstractItemModel_columnCount(m), 4);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 1), "b0");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 1), "c0");
    /* 0 列模型：一次性扩到 rows*count 个空槽。 */
    z = XAbstractItemModel_create();
    XQ_REQUIRE(z != NULL);
    XAbstractItemModel_setDimension(z, 2, 0);
    XQ_CHECK(XAbstractItemModel_insertColumns(z, 0, 2));
    XQ_EQ_I64(XAbstractItemModel_columnCount(z), 2);
    XQ_CHECK(XAbstractItemModel_setData_2(z, 1, 1, "z11"));
    XQ_EQ_STR(XAbstractItemModel_data_2(z, 1, 1), "z11");
    XClassDelete((XClass*)z);
    XClassDelete((XClass*)m);
}

/** @brief removeColumns/removeColumn 多行按**旧行距**删除不错列；越界
 *  count 一律 false 且一列不删、不发信号（旧实现夹取后返回 true）。
 *  removeRows 越界同款 fail-closed。 */
XQ_TEST(XAbstractItemModel, structuralBoundsFailClosed)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(m != NULL);
    XAbstractItemModel_setDimension(m, 3, 3);
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 0, "00"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 1, "01"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 2, "02"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 1, 0, "10"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 1, 1, "11"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 1, 2, "12"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 2, 0, "20"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 2, 1, "21"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 2, 2, "22"));
    xqModel_resetSignals();
    xqModel_connect(m);
    /* 删列 1：每行应剩 [原列0, 原列2]（旧实现 r>0 删错列）。 */
    XQ_CHECK(XAbstractItemModel_removeColumns(m, 1, 1));
    XQ_EQ_I64(XAbstractItemModel_columnCount(m), 2);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "00");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 1), "02");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "10");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 1), "12");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "20");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 1), "22");
    /* removeColumn 便捷入口同款。 */
    XQ_CHECK(XAbstractItemModel_removeColumn(m, 1));
    XQ_EQ_I64(XAbstractItemModel_columnCount(m), 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "10");
    /* 越界：false、维度不变、零信号。 */
    xqModel_resetSignals();
    XQ_CHECK(!XAbstractItemModel_removeColumns(m, 0, 99));
    XQ_EQ_I64(XAbstractItemModel_columnCount(m), 1);
    XQ_CHECK(!XAbstractItemModel_removeRows(m, 0, 99));
    XQ_EQ_I64(XAbstractItemModel_rowCount(m), 3);
    XQ_EQ_I64(g_qm.columnsRemoved + g_qm.rowsRemoved, 0);
    XQ_EQ_I64(g_qm.aboutToColsRemoved + g_qm.aboutToRowsRemoved, 0);
    XClassDelete((XClass*)m);
}

/** @brief headerData 角色面：Display 未设 ⇒ section+1（Qt 基类缺省
 *  qabstractitemmodel.cpp:2699-2701），非 Display ⇒ 无效；已设文本优先。 */
XQ_TEST(XAbstractItemModel, headerDataRoleDisplayFallback)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(m != NULL);
    XAbstractItemModel_setDimension(m, 2, 2);
    XQ_CHECK(XAbstractItemModel_setHeaderData_2(m, 0, 0, "H0"));
    XQ_EQ_STR(XAbstractItemModel_headerData_2(m, 0, 0), "H0");
    /* 未设（但合法 section）：Display 回退 section+1，横/纵两向。 */
    XQ_EQ_STR(XAbstractItemModel_headerData_2(m, 1, 0), "2");
    XQ_EQ_STR(XAbstractItemModel_headerData_2(m, 0, 1), "1");
    XQ_CHECK_PTR(XAbstractItemModel_headerDataRole(
        m, 1, 0, XItemDataRole_DisplayRole));
    /* 非 Display role 无效（NULL），且不冲掉已设文本。 */
    XQ_CHECK(XAbstractItemModel_headerDataRole(
                 m, 0, 0, XItemDataRole_EditRole) == NULL);
    XQ_EQ_STR(XAbstractItemModel_headerData_2(m, 0, 0), "H0");
    /* 越界 section 仍 NULL（既有 fail-closed 口径）。 */
    XQ_CHECK(XAbstractItemModel_headerData(m, 99, 0) == NULL);
    XClassDelete((XClass*)m);
}

/* ---- 新虚槽覆写观测模型（尾部槽位追加批次的派生样板） ---- */
typedef struct XQModelV2State
{
    int m_index;
    int m_parent;
    int m_data;
    int m_header;
    int m_match;
    int m_multi;
#if XMIMEDATA_ON
    int m_canDrop;
#endif
} XQModelV2State;

static XQModelV2State g_v2 = {0};

XCLASS_DEFINE_BEGING(XQModelV2)
XCLASS_DEFINE_EXTEND_END(XQModelV2, XAbstractItemModel)

typedef struct XQModelV2
{
    XAbstractItemModel m_base;
} XQModelV2;

static bool xqv2_index(const XAbstractItemModel* self, int row, int column,
                       int* o, int* c)
{
    ++g_v2.m_index;
    return XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Index,
                         bool (*)(const XAbstractItemModel*, int, int, int*,
                                  int*))(self, row, column, o, c);
}
static XModelIndex xqv2_parent(const XAbstractItemModel* self,
                               const XModelIndex* idx)
{
    ++g_v2.m_parent;
    return XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Parent,
                         XModelIndex (*)(const XAbstractItemModel*,
                                         const XModelIndex*))(self, idx);
}
static const XString* xqv2_data(const XAbstractItemModel* self, int row,
                                int col, int role)
{
    ++g_v2.m_data;
    return XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Data,
                         const XString* (*)(const XAbstractItemModel*, int,
                                            int, int))(self, row, col, role);
}
static const XString* xqv2_header(const XAbstractItemModel* self, int section,
                                  int orientation, int role)
{
    ++g_v2.m_header;
    return XClass_Parent(XAbstractItemModel, EXAbstractItemModel_HeaderData,
                         const XString* (*)(const XAbstractItemModel*, int,
                                            int, int))(self, section,
                                                       orientation, role);
}
static int xqv2_match(const XAbstractItemModel* self, int sr, int sc, int role,
                      const char* value, int flags, int* orows, int* ocols,
                      int maxHits)
{
    ++g_v2.m_match;
    return XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Match,
                         int (*)(const XAbstractItemModel*, int, int, int,
                                 const char*, int, int*, int*, int))(
                             self, sr, sc, role, value, flags, orows, ocols,
                             maxHits);
}
static void xqv2_multi(const XAbstractItemModel* self, int row, int col,
                       XModelRoleData* span, int count)
{
    ++g_v2.m_multi;
    XClass_Parent(XAbstractItemModel, EXAbstractItemModel_MultiData,
                  void (*)(const XAbstractItemModel*, int, int,
                           XModelRoleData*, int))(self, row, col, span, count);
}
#if XMIMEDATA_ON
static bool xqv2_canDrop(const XAbstractItemModel* self,
                         const XMimeData* data, int action, int row, int column,
                         const XModelIndex* parent)
{
    ++g_v2.m_canDrop;
    return XClass_Parent(XAbstractItemModel,
                         EXAbstractItemModel_CanDropMimeData,
                         bool (*)(const XAbstractItemModel*, const XMimeData*,
                                  int, int, int, const XModelIndex*))(
                             self, data, action, row, column, parent);
}
#endif
static void XQModelV2_deinit(XQModelV2* self)
{
    if (!self) return;
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))(&self->m_base);
}
static XVtable* XQModelV2_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQModelV2)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, XQModelV2_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Index, xqv2_index);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Parent, xqv2_parent);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Data, xqv2_data);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_HeaderData, xqv2_header);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Match, xqv2_match);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_MultiData, xqv2_multi);
#if XMIMEDATA_ON
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_CanDropMimeData,
                             xqv2_canDrop);
#endif
    return XVTABLE_DEFAULT;
}
static void xqv2_init(XQModelV2* self)
{
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XQModelV2);
    XAbstractItemModel_setDimension(&self->m_base, 2, 2);
    XAbstractItemModel_setData_2(&self->m_base, 0, 0, "v0");
}

/** @brief 尾部追加的 7 个虚槽已挂表且派生覆写真的经公开入口分派
 *  （旧实现全是普通函数 ⇒ 派生无法覆写、虚表槽查不到）。 */
XQ_TEST(XAbstractItemModel, newlyVirtualizedSlotsAreOverridable)
{
    XQModelV2 d;
    XModelIndex idx;
    XModelIndex p;
    XModelRoleData span[1];
    int r = -9;
    int c = -9;
    int hits;
    XMemset(&g_v2, 0, sizeof(g_v2));
    xqv2_init(&d);

    /* 槽已挂表（任一摘除即对应 XClassGetVirtualFunc 断言红）。 */
    XQ_CHECK(XClassGetVirtualFunc(&d.m_base, EXAbstractItemModel_Index, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(&d.m_base, EXAbstractItemModel_Parent, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(&d.m_base, EXAbstractItemModel_Data, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(&d.m_base, EXAbstractItemModel_HeaderData,
                                  bool) != NULL);
    XQ_CHECK(XClassGetVirtualFunc(&d.m_base, EXAbstractItemModel_Match, bool) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(&d.m_base, EXAbstractItemModel_MultiData,
                                  bool) != NULL);
#if XMIMEDATA_ON
    XQ_CHECK(XClassGetVirtualFunc(&d.m_base,
                                  EXAbstractItemModel_CanDropMimeData, bool) !=
             NULL);
#endif

    /* ① index 经公开入口虚分派到派生槽。 */
    XQ_CHECK(XAbstractItemModel_index(&d.m_base, 0, 0, &r, &c));
    XQ_EQ_I64(g_v2.m_index, 1);
    XQ_EQ_I64(r, 0);
    XQ_EQ_I64(c, 0);
    /* ② parent（XModelIndex 虚入口 parentIndex）虚分派。 */
    idx = XAbstractItemModel_indexTree(&d.m_base, 0, 0, NULL);
    p = XAbstractItemModel_parentIndex(&d.m_base, &idx);
    (void)p;
    XQ_EQ_I64(g_v2.m_parent, 1);
    /* ③ data() 转调 DisplayRole 经 Data 槽。 */
    XQ_EQ_STR(XAbstractItemModel_data_2(&d.m_base, 0, 0), "v0");
    XQ_CHECK(g_v2.m_data >= 1);
    /* ④ headerDataRole 经 HeaderData 槽。 */
    XQ_CHECK_PTR(XAbstractItemModel_headerDataRole(
        &d.m_base, 1, 0, XItemDataRole_DisplayRole));
    XQ_EQ_I64(g_v2.m_header, 1);
    /* ⑤ match 经 Match 槽。 */
    hits = XAbstractItemModel_match(&d.m_base, 0, 0,
                                    XItemDataRole_DisplayRole, "v0",
                                    XMatchFlag_MatchExactly, NULL, NULL, 0);
    XQ_EQ_I64(hits, 1);
    XQ_EQ_I64(g_v2.m_match, 1);
    /* ⑥ multiData 经 MultiData 槽。 */
    span[0].m_role = XItemDataRole_DisplayRole;
    span[0].m_data = NULL;
    XAbstractItemModel_multiData(&d.m_base, 0, 0, span, 1);
    XQ_EQ_I64(g_v2.m_multi, 1);
    XQ_CHECK_PTR(span[0].m_data);
#if XMIMEDATA_ON
    /* ⑦ canDropMimeData 经 CanDropMimeData 槽（返回值由基类判定，
       这里只锁「派生槽被调到」）。 */
    {
        int rows[1];
        int cols[1];
        XMimeData* md;
        rows[0] = 0;
        cols[0] = 0;
        md = XAbstractItemModel_mimeData(&d.m_base, rows, cols, 1);
        XQ_REQUIRE(md != NULL);
        (void)XAbstractItemModel_canDropMimeData(
            &d.m_base, md, XPlatformDragAction_Copy, 0, 0, NULL);
        XQ_EQ_I64(g_v2.m_canDrop, 1);
        XClassDelete((XClass*)md);
    }
#endif
    XClassDeinit((XClass*)&d);
}

#if XMIMEDATA_ON
/* ---- mimeTypes 覆写模型：锁 mimeData/dropMimeData 的格式键取首元素 ---- */
XCLASS_DEFINE_BEGING(XQMimeTypeModel)
XCLASS_DEFINE_EXTEND_END(XQMimeTypeModel, XAbstractItemModel)

typedef struct XQMimeTypeModel
{
    XAbstractItemModel m_base;
} XQMimeTypeModel;

static XStringList* xqmt_mimeTypes(const XAbstractItemModel* self)
{
    XStringList* types = XStringList_create();
    (void)self;
    if (types) XStringList_push_back_utf8(types, "application/x-qtest-mine");
    return types;
}
static void XQMimeTypeModel_deinit(XQMimeTypeModel* self)
{
    if (!self) return;
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))(&self->m_base);
}
static XVtable* XQMimeTypeModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQMimeTypeModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, XQMimeTypeModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_MimeTypes, xqmt_mimeTypes);
    return XVTABLE_DEFAULT;
}
static void xqmt_init(XQMimeTypeModel* self)
{
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XQMimeTypeModel);
    XAbstractItemModel_setDimension(&self->m_base, 1, 1);
    XAbstractItemModel_setData_2(&self->m_base, 0, 0, "mine");
}

/** @brief mimeData/dropMimeData 格式键取 mimeTypes().at(0)（Qt
 *  qabstractitemmodel.cpp:2142/2221）。旧实现写死默认字面量 ⇒ 派生格式
 *  既存不进 QMimeData、也读不出来；本断言杀死旧行为。
 *  同时锁 dropMimeData 经 setItemData 写回非零 Display 文本。 */
XQ_TEST(XAbstractItemModel, mimeDataFirstTypeAndDropWritesData)
{
    XQMimeTypeModel src;
    XQMimeTypeModel dst;
    int rows[1];
    int cols[1];
    XMimeData* md;
    xqmt_init(&src);
    /* 目标同样是自定义类型模型 ⇒ dropMimeData 按 mimeTypes 首元素读取。 */
    xqmt_init(&dst);
    XAbstractItemModel_setDimension(&dst.m_base, 0, 0); /* 0x0 ⇒ 补行补列。 */
    rows[0] = 0;
    cols[0] = 0;

    md = XAbstractItemModel_mimeData(&src.m_base, rows, cols, 1);
    XQ_REQUIRE(md != NULL);
    XQ_CHECK(XMimeData_hasFormat(md, "application/x-qtest-mine"));
    XQ_CHECK(!XMimeData_hasFormat(md,
                "application/x-qabstractitemmodeldatalist"));

    XQ_CHECK(XAbstractItemModel_dropMimeData(&dst.m_base, md,
                 XPlatformDragAction_Copy, 0, 0, NULL));
    XQ_CHECK(XAbstractItemModel_rowCount(&dst.m_base) >= 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(&dst.m_base, 0, 0), "mine");

    XClassDelete((XClass*)md);
    XClassDeinit((XClass*)&dst);
    XClassDeinit((XClass*)&src);
}
#endif /* XMIMEDATA_ON */

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
