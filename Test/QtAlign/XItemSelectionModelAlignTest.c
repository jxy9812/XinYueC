/**
 * @file       XItemSelectionModelAlignTest.c
 * @brief      XItemSelectionModel × Qt 6.8 QItemSelectionModel 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtCore/
 *               qitemselectionmodel.h（isSelected/isRowSelected/
 *               isColumnSelected/rowIntersectsSelection/
 *               columnIntersectsSelection/selectedIndexes/selectedRows/
 *               selectedColumns/hasSelection、setModel/model、
 *               setCurrentIndex/clear/clearSelection/reset、
 *               modelChanged/selectionChanged/currentChanged 族信号）；
 *             - 本机 Qt 6.8.0 实测（QT_QPA_PLATFORM=offscreen）：
 *               ① 未绑定模型时 select 为空操作、isRowSelected 恒 false；
 *               ② 3 列表选中 2 格 ⇒ isRowSelected=false 而
 *                  rowIntersectsSelection=true；整行 2 选中 ⇒
 *                  selectedRows(1) 只含行 2；整列 2 选中 ⇒
 *                  selectedColumns(0) 只含列 2；
 *               ③ selectedIndexes 按选区建立顺序输出（实测
 *                  (1,1)(2,0)(2,1)(2,2)）；
 *               ④ setModel 同指针为空操作、不发 modelChanged；指针变化
 *                  时静默清空选区与当前索引后发一次 modelChanged
 *                  （selectionChanged/currentChanged 命中 0）；
 *               ⑤ reset() 静默清空（两信号命中 0）。
 *
 *             覆盖：缺省矩阵、选择命令与整行/整列查询、当前索引信号时序、
 *             setModel/modelChanged 与 reset 的静默口径、对象析构。
 * @note       C99；选择模型/模型全部释放，漏删即运行器判 `[LEAK]`。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XItemSelectionModel.h"
#include "XStandardItemModel.h" /* [§sort 置换迁移 2026-12-10] 排序本体与
                                 * 置换发布点在标准模型（基类 sort 空操作）。 */

/* ==================== 信号探针 ==================== */

static int g_ismSelHits;      /**< selectionChanged 命中次数。 */
static int g_ismCurHits;      /**< currentChanged 命中次数。 */
static int g_ismRowHits;      /**< currentRowChanged 命中次数。 */
static int g_ismColHits;      /**< currentColumnChanged 命中次数。 */
static int g_ismModelHits;    /**< modelChanged 命中次数。 */
static int g_ismCurRow;       /**< currentChanged 当前行载荷。 */

/** @brief selectionChanged 槽。 */
static void xqIsm_selSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_ismSelHits;
}

/** @brief currentChanged(row,col,prevRow,prevCol) 槽。 */
static void xqIsm_curSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_ismCurHits;
    if (!args) return;
    XVarList_args_4(args, int, row, int, col, int, prevRow, int, prevCol);
    (void)col;
    (void)prevRow;
    (void)prevCol;
    g_ismCurRow = row;
}

/** @brief currentRowChanged(row,prevRow) 槽。 */
static void xqIsm_rowSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_ismRowHits;
}

/** @brief currentColumnChanged(col,prevCol) 槽。 */
static void xqIsm_colSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_ismColHits;
}

/** @brief modelChanged(model) 槽。 */
static void xqIsm_modelSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_ismModelHits;
}

/** @brief 建 4 行 3 列模型。 */
static XAbstractItemModel* xqIsm_makeModel(int rows, int cols)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    if (m) XAbstractItemModel_setDimension(m, rows, cols);
    return m;
}

/* ==================== 缺省值矩阵 ==================== */

/** @brief 未绑定模型的缺省态（Qt 实测：select 空操作、查询恒 false）。 */
XQ_TEST(XItemSelectionModel, defaults)
{
    XItemSelectionModel* sm = XItemSelectionModel_create();
    int row = -9;
    int col = -9;
    XQ_REQUIRE(sm != NULL);

    XQ_CHECK(XItemSelectionModel_model(sm) == NULL);
    XQ_CHECK(!XItemSelectionModel_hasSelection(sm));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 0);
    XQ_CHECK(!XItemSelectionModel_currentIndex(sm, &row, &col));
    XQ_EQ_I64(row, -1);
    XQ_EQ_I64(col, -1);
    /* Qt 6.8 规定未绑定模型的 select 为空操作（qitemselectionmodel.cpp:
     * 1284-1290 `if (!d->model.value()) { qWarning("... Selecting when no
     * model has been set will result in a no-op."); return; }`；本机
     * Qt 6.8.0 实测打印该告警且选区不变）。gap 164 已按 Qt 修：旧实现
     * 允许无模型维护选区，演示套件 xgui_demo_apitest_views.c:1590 起
     * 反向锁着旧口径（迁移台账）。 */
    XQ_CHECK(!XItemSelectionModel_select(
        sm, 0, 0, XItemSelectionModelSelectionFlag_Select));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 0);
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));
    /* 未绑定模型的 setCurrentIndex 同样空操作（Qt :1392-1395 同款守卫）。 */
    XItemSelectionModel_setCurrentIndex(
        sm, 1, 1, XItemSelectionModelSelectionFlag_SelectCurrent);
    XQ_CHECK(!XItemSelectionModel_currentIndex(sm, &row, &col));
    XQ_EQ_I64(row, -1);
    XQ_EQ_I64(col, -1);
    /* 整行/整列判定需要模型取行列数 ⇒ 无模型恒 false（Qt 同）。 */
    XQ_CHECK(!XItemSelectionModel_isRowSelected(sm, 0));
    XQ_CHECK(!XItemSelectionModel_isColumnSelected(sm, 0));
    XQ_CHECK(!XItemSelectionModel_rowIntersectsSelection(sm, 0));
    XQ_CHECK(!XItemSelectionModel_columnIntersectsSelection(sm, 0));
    XQ_EQ_I64(XItemSelectionModel_selectedIndexes(sm, NULL, NULL, 0), 0);
    XQ_EQ_I64(XItemSelectionModel_selectedRows(sm, 0, NULL, 0), 0);
    XQ_EQ_I64(XItemSelectionModel_selectedColumns(sm, 0, NULL, 0), 0);
    XItemSelectionModel_reset(sm); /* 静默清空（含无模型态） */
    XQ_CHECK(!XItemSelectionModel_hasSelection(sm));

    XClassDelete((XClass*)sm);
}

/* ==================== 选择命令与整行/整列查询 ==================== */

/** @brief select/整行整列展开与 isRowSelected/selectedRows 等查询。 */
XQ_TEST(XItemSelectionModel, selectAndQueries)
{
    XItemSelectionModel* sm = XItemSelectionModel_create();
    XAbstractItemModel* m = xqIsm_makeModel(4, 3);
    int outRows[8];
    int outCols[8];
    int n;
    XQ_REQUIRE(sm != NULL && m != NULL);
    XItemSelectionModel_setModel(sm, m);
    XQ_CHECK(XItemSelectionModel_model(sm) == m);

    /* ① 单格并入：只 1 格选中，整行/整列均不成立（实测 2/3 格仍 false）。 */
    XQ_CHECK(XItemSelectionModel_select(
        sm, 1, 1, XItemSelectionModelSelectionFlag_Select));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 1));
    XQ_CHECK(!XItemSelectionModel_isRowSelected(sm, 1));
    XQ_CHECK(!XItemSelectionModel_isColumnSelected(sm, 1));
    XQ_CHECK(XItemSelectionModel_rowIntersectsSelection(sm, 1));
    XQ_CHECK(XItemSelectionModel_columnIntersectsSelection(sm, 1));

    /* ② Rows 展开：整行 2 并入（模型 3 列 ⇒ 追加 3 格）。 */
    XQ_CHECK(XItemSelectionModel_select(
        sm, 2, 0,
        XItemSelectionModelSelectionFlag_Select |
            XItemSelectionModelSelectionFlag_Rows));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 4);
    XQ_CHECK(XItemSelectionModel_isRowSelected(sm, 2));
    XQ_CHECK(!XItemSelectionModel_isRowSelected(sm, 1));
    /* selectedRows：只列整行选中者（实测 selectedRows(1) 只含行 2）。 */
    n = XItemSelectionModel_selectedRows(sm, 1, outRows, 8);
    XQ_EQ_I64(n, 1);
    XQ_EQ_I64(outRows[0], 2);

    /* ③ 选区顺序：Qt 按选区建立顺序输出（实测 (1,1)(2,0)(2,1)(2,2)）。 */
    n = XItemSelectionModel_selectedIndexes(sm, outRows, outCols, 8);
    XQ_EQ_I64(n, 4);
    XQ_EQ_I64(outRows[0], 1);
    XQ_EQ_I64(outCols[0], 1);
    XQ_EQ_I64(outRows[1], 2);
    XQ_EQ_I64(outCols[1], 0);

    /* ④ Columns 展开：整列 2 并入（模型 4 行）⇒ 整列成立。 */
    XQ_CHECK(XItemSelectionModel_select(
        sm, 0, 2,
        XItemSelectionModelSelectionFlag_Select |
            XItemSelectionModelSelectionFlag_Columns));
    XQ_CHECK(XItemSelectionModel_isColumnSelected(sm, 2));
    n = XItemSelectionModel_selectedColumns(sm, 0, outCols, 8);
    XQ_EQ_I64(n, 1);
    XQ_EQ_I64(outCols[0], 2);

    /* ⑤ Deselect/Toggle：已选中格移出返回 true，重复移出幂等返回 false，
     * Toggle 再翻转回来（Qt QItemSelectionModel 的逐格语义）。 */
    XQ_CHECK(XItemSelectionModel_select(
        sm, 2, 2, XItemSelectionModelSelectionFlag_Deselect));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 2, 2));
    XQ_CHECK(!XItemSelectionModel_isRowSelected(sm, 2)); /* 行 2 缺一格 */
    XQ_CHECK(!XItemSelectionModel_select(
        sm, 2, 2, XItemSelectionModelSelectionFlag_Deselect)); /* 幂等 */
    XQ_CHECK(XItemSelectionModel_select(
        sm, 2, 2, XItemSelectionModelSelectionFlag_Toggle));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 2));
    XQ_CHECK(XItemSelectionModel_isRowSelected(sm, 2));

    /* ⑥ 区间 + ClearAndSelect：清空后只留区间。 */
    XQ_CHECK(XItemSelectionModel_selectSelection(
        sm, 0, 0, 1, 1, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 4); /* 2 行 × 2 列 */
    XQ_CHECK(XItemSelectionModel_clearSelection(sm));
    XQ_CHECK(!XItemSelectionModel_hasSelection(sm));

    XClassDelete((XClass*)sm);
    XClassDelete((XClass*)m);
}

/* ==================== 当前索引信号时序 ==================== */

/** @brief setCurrentIndex 的 currentChanged 族发射与载荷。 */
XQ_TEST(XItemSelectionModel, currentIndexSignals)
{
    XItemSelectionModel* sm = XItemSelectionModel_create();
    XAbstractItemModel* m = xqIsm_makeModel(3, 3);
    int row = -9;
    int col = -9;
    XQ_REQUIRE(sm != NULL && m != NULL);
    XItemSelectionModel_setModel(sm, m);

    g_ismSelHits = 0;
    g_ismCurHits = 0;
    g_ismRowHits = 0;
    g_ismColHits = 0;
    XObject_connect((XObject*)sm,
                      XSignal(XItemSelectionModel_selectionChanged_signal),
                      (XObject*)sm, xqIsm_selSlot, XConnectionType_Direct);
    XObject_connect((XObject*)sm,
                      XSignal(XItemSelectionModel_currentChanged_signal),
                      (XObject*)sm, xqIsm_curSlot, XConnectionType_Direct);
    XObject_connect((XObject*)sm,
                      XSignal(XItemSelectionModel_currentRowChanged_signal),
                      (XObject*)sm, xqIsm_rowSlot, XConnectionType_Direct);
    XObject_connect((XObject*)sm,
                      XSignal(XItemSelectionModel_currentColumnChanged_signal),
                      (XObject*)sm, xqIsm_colSlot, XConnectionType_Direct);

    /* 首次设置：行列同时变化 ⇒ currentChanged + currentRowChanged +
     * currentColumnChanged 各一次。 */
    XItemSelectionModel_setCurrentIndex(
        sm, 1, 2, XItemSelectionModelSelectionFlag_SelectCurrent);
    XQ_CHECK(XItemSelectionModel_currentIndex(sm, &row, &col));
    XQ_EQ_I64(row, 1);
    XQ_EQ_I64(col, 2);
    XQ_EQ_I64(g_ismCurHits, 1);
    XQ_EQ_I64(g_ismCurRow, 1);
    XQ_EQ_I64(g_ismRowHits, 1);
    XQ_EQ_I64(g_ismColHits, 1);
    XQ_EQ_I64(g_ismSelHits, 1); /* SelectCurrent 同时并入选区 */

    /* 只换列：currentChanged + currentColumnChanged，不发 currentRowChanged。 */
    XItemSelectionModel_setCurrentIndex(
        sm, 1, 0, XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_EQ_I64(g_ismCurHits, 2);
    XQ_EQ_I64(g_ismRowHits, 1);
    XQ_EQ_I64(g_ismColHits, 2);
    XQ_EQ_I64(g_ismSelHits, 1); /* NoUpdate 不动选区 */

    /* 同格重设：不发射 currentChanged 族（但可改变选区）。 */
    XItemSelectionModel_setCurrentIndex(
        sm, 1, 0, XItemSelectionModelSelectionFlag_Select);
    XQ_EQ_I64(g_ismCurHits, 2);
    XQ_EQ_I64(g_ismSelHits, 2);

    /* clearCurrentIndex：复位并发射三信号。 */
    XItemSelectionModel_clearCurrentIndex(sm);
    XQ_CHECK(!XItemSelectionModel_currentIndex(sm, &row, &col));
    XQ_EQ_I64(g_ismCurHits, 3);
    XQ_EQ_I64(g_ismRowHits, 2);
    XQ_EQ_I64(g_ismColHits, 3);

    XClassDelete((XClass*)sm);
    XClassDelete((XClass*)m);
}

/* ==================== setModel/modelChanged 与 reset 的静默口径 ==================== */

/** @brief setModel 变化才发 modelChanged 且静默清空；reset 静默清空。 */
XQ_TEST(XItemSelectionModel, modelChangedAndReset)
{
    XItemSelectionModel* sm = XItemSelectionModel_create();
    XAbstractItemModel* m1 = xqIsm_makeModel(3, 3);
    XAbstractItemModel* m2 = xqIsm_makeModel(2, 2);
    int row = 0;
    int col = 0;
    XQ_REQUIRE(sm != NULL && m1 != NULL && m2 != NULL);

    g_ismModelHits = 0;
    g_ismSelHits = 0;
    g_ismCurHits = 0;
    XObject_connect((XObject*)sm,
                      XSignal(XItemSelectionModel_modelChanged_signal),
                      (XObject*)sm, xqIsm_modelSlot, XConnectionType_Direct);
    XObject_connect((XObject*)sm,
                      XSignal(XItemSelectionModel_selectionChanged_signal),
                      (XObject*)sm, xqIsm_selSlot, XConnectionType_Direct);
    XObject_connect((XObject*)sm,
                      XSignal(XItemSelectionModel_currentChanged_signal),
                      (XObject*)sm, xqIsm_curSlot, XConnectionType_Direct);

    XItemSelectionModel_setModel(sm, m1);
    XQ_EQ_I64(g_ismModelHits, 1); /* NULL → m1 变化一次 */
    XItemSelectionModel_setModel(sm, m1);
    XQ_EQ_I64(g_ismModelHits, 1); /* 同指针空操作（实测 Qt 亦不发） */

    XItemSelectionModel_select(sm, 1, 1, XItemSelectionModelSelectionFlag_Select);
    XItemSelectionModel_setCurrentIndex(sm, 1, 1,
                                        XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_EQ_I64(g_ismSelHits, 1);
    XQ_EQ_I64(g_ismCurHits, 1);

    /* 换模型：静默清空选区与当前索引，只发 modelChanged（实测口径）。 */
    XItemSelectionModel_setModel(sm, m2);
    XQ_EQ_I64(g_ismModelHits, 2);
    XQ_EQ_I64(g_ismSelHits, 1); /* 未发 selectionChanged */
    XQ_EQ_I64(g_ismCurHits, 1); /* 未发 currentChanged */
    XQ_CHECK(!XItemSelectionModel_hasSelection(sm));
    XQ_CHECK(!XItemSelectionModel_currentIndex(sm, &row, &col));

    /* reset：静默清空（Qt 实测两信号命中 0）。 */
    XItemSelectionModel_select(sm, 0, 0, XItemSelectionModelSelectionFlag_Select);
    XItemSelectionModel_setCurrentIndex(sm, 0, 0,
                                        XItemSelectionModelSelectionFlag_NoUpdate);
    g_ismSelHits = 0;
    g_ismCurHits = 0;
    XItemSelectionModel_reset(sm);
    XQ_CHECK(!XItemSelectionModel_hasSelection(sm));
    XQ_CHECK(!XItemSelectionModel_currentIndex(sm, &row, &col));
    XQ_EQ_I64(g_ismSelHits, 0);
    XQ_EQ_I64(g_ismCurHits, 0);

    XClassDelete((XClass*)sm);
    XClassDelete((XClass*)m1);
    XClassDelete((XClass*)m2);
}

/* ==================== 虚槽：select / setCurrentIndex（2026-11-21 开放） ==================== */

/**
 * @brief 派生选择模型：**只覆写 select 虚槽**（记录调用次数、改写返回值）。
 * @details select 保持未覆写 ⇒ 用例可同时验证「未覆写的槽仍走基类缺省」。
 */
XCLASS_DEFINE_BEGING(XQSlotSelectionModel)
XCLASS_DEFINE_EXTEND_END(XQSlotSelectionModel, XItemSelectionModel)

typedef struct XQSlotSelectionModel
{
    XItemSelectionModel m_base;  /**< 基类成员；必须是第一个。 */
    int m_selectCalls;            /**< select 覆写被调次数（副作用可观测）。 */
    bool m_selectResult;          /**< 覆写要返回的值（返回值可观测）。 */
} XQSlotSelectionModel;

/** @brief select 虚槽覆写：计数 + 回落父类口径 + 改写返回值。 */
static bool xqSlotSelectionModel_select(XItemSelectionModel* self, int row,
                                         int col, int command)
{
    XQSlotSelectionModel* derived = (XQSlotSelectionModel*)self;
    if (!derived) return false;
    ++derived->m_selectCalls;
    /* 槽内回落父类口径：查基类虚表槽（不经派生重载）。 */
    (void)XClass_Parent(XItemSelectionModel, EXItemSelectionModel_Select,
                         bool (*)(XItemSelectionModel*, int, int, int))(
                             self, row, col, command);
    return derived->m_selectResult;
}

static void xqSlotSelectionModel_deinit(XQSlotSelectionModel* self)
{
    if (!self) return;
    XClass_Parent(XItemSelectionModel, EXClass_Deinit,
                  void (*)(XItemSelectionModel*))(&self->m_base);
}

/* 命名必须与 XClassSetVtable(XQSlotSelectionModel) 展开的符号逐字一致：
 * 宏展开 `XQSlotSelectionModel_class_init()`。 */
static XVtable* XQSlotSelectionModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQSlotSelectionModel)
    XVTABLE_INHERIT_XCLASS(XItemSelectionModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqSlotSelectionModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXItemSelectionModel_Select,
                             xqSlotSelectionModel_select);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化派生选择模型（栈对象；析构用 XClassDeinit）。 */
static void xqSlotSelectionModel_init(XQSlotSelectionModel* self)
{
    if (!self) return;
    XItemSelectionModel_init(&self->m_base);
    XClassSetVtable(self, XQSlotSelectionModel);
    /* 结构体新增字段一律显式初始化（结构体初值铁律：不用位置初始化器）。 */
    self->m_selectCalls = 0;
    self->m_selectResult = true;
}

/* ============ 虚槽：区间版 select（SelectSelection，2026-11-21 主线程补） ============ */

/**
 * @brief 派生选择模型：**只覆写区间版 select 虚槽**（记录调用次数、改写返回值）。
 * @details 矩阵里 `select` 条目**合两个重载**（qitemselectionmodel.h:153 单格 /
 *          :154 区间），只提第一重载时该行只闭合一半 ⇒ 本类补第二重载的覆盖能力。
 */
XCLASS_DEFINE_BEGING(XQSlotRangeSelectionModel)
XCLASS_DEFINE_EXTEND_END(XQSlotRangeSelectionModel, XItemSelectionModel)

typedef struct XQSlotRangeSelectionModel
{
    XItemSelectionModel m_base;  /**< 基类成员；必须是第一个。 */
    int m_calls;                 /**< selectSelection 覆写被调次数。 */
    bool m_result;               /**< 覆写要返回的值（返回值可观测）。 */
} XQSlotRangeSelectionModel;

/** @brief 区间版 select 虚槽覆写：计数 + 回落父类口径 + 改写返回值。 */
static bool xqSlotRangeSelectionModel_selectSelection(XItemSelectionModel* self,
                                                      int topRow, int leftCol,
                                                      int bottomRow,
                                                      int rightCol, int command)
{
    XQSlotRangeSelectionModel* derived = (XQSlotRangeSelectionModel*)self;
    if (!derived) return false;
    ++derived->m_calls;
    /* 槽内回落父类口径：查基类虚表槽（不经派生重载）。 */
    (void)XClass_Parent(XItemSelectionModel,
                         EXItemSelectionModel_SelectSelection,
                         bool (*)(XItemSelectionModel*, int, int, int, int,
                                  int))(self, topRow, leftCol, bottomRow,
                                       rightCol, command);
    return derived->m_result;
}

static void xqSlotRangeSelectionModel_deinit(XQSlotRangeSelectionModel* self)
{
    if (!self) return;
    XClass_Parent(XItemSelectionModel, EXClass_Deinit,
                  void (*)(XItemSelectionModel*))(&self->m_base);
}

static XVtable* XQSlotRangeSelectionModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQSlotRangeSelectionModel)
    XVTABLE_INHERIT_XCLASS(XItemSelectionModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit,
                             xqSlotRangeSelectionModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXItemSelectionModel_SelectSelection,
                             xqSlotRangeSelectionModel_selectSelection);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化派生区间选择模型（栈对象；析构用 XClassDeinit）。 */
static void xqSlotRangeSelectionModel_init(XQSlotRangeSelectionModel* self)
{
    if (!self) return;
    XItemSelectionModel_init(&self->m_base);
    XClassSetVtable(self, XQSlotRangeSelectionModel);
    /* 结构体新增字段一律显式初始化（结构体初值铁律：不用位置初始化器）。 */
    self->m_calls = 0;
    self->m_result = true;
}

/**
 * @brief      区间版 select 是**虚槽**（派生可覆写），缺省口径不变。
 * @details    对标 Qt 6.8 `virtual void select(const QItemSelection&,
 *             SelectionFlags)`（qitemselectionmodel.h:154）——此前 X 侧是
 *             普通函数、不在虚表 ⇒ 派生选择模型无法覆写区间选择；矩阵里
 *             `select` 条目合两个重载 ⇒ 只提单格版时该行只闭合一半。
 *             本用例锁三件事：① 槽已注册；② 基类缺省行为与提槽前一致
 *             （区间选择真生效）；③ 派生覆写经公开入口分派**生效**
 *             （调用次数 + 返回值可观测），且槽内父类回落可用。
 */
XQ_TEST(XItemSelectionModel, selectSelectionIsVirtual)
{
    XItemSelectionModel* base = XItemSelectionModel_create();
    XAbstractItemModel* m = xqIsm_makeModel(3, 3);
    XQSlotRangeSelectionModel derived;

    XQ_REQUIRE(base != NULL && m != NULL);

    /* ① 槽已注册（能力面：派生可覆写）。 */
    XQ_CHECK(XClassGetVirtualFunc(base, EXItemSelectionModel_SelectSelection,
                                  void*) != NULL);

    /* ② 基类缺省口径不变：区间选择真生效（2×2 四格被选中）。 */
    XItemSelectionModel_setModel(base, m);
    XQ_CHECK(XItemSelectionModel_selectSelection(
        base, 0, 0, 1, 1, XItemSelectionModelSelectionFlag_Select));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(base), 4);
    XQ_CHECK(XItemSelectionModel_isSelected(base, 1, 1));

    /* ③ 派生覆写：分派入口转发到派生实现（副作用 + 返回值可观测），
     *    且槽内回落父类 ⇒ 基类缺省仍真的施加了区间选择。 */
    xqSlotRangeSelectionModel_init(&derived);
    XItemSelectionModel_setModel(&derived.m_base, m);
    derived.m_calls = 0;
    derived.m_result = false;
    XQ_CHECK(!XItemSelectionModel_selectSelection(
        &derived.m_base, 2, 2, 2, 2, XItemSelectionModelSelectionFlag_Select));
    XQ_EQ_I64(derived.m_calls, 1);
    XQ_CHECK(XItemSelectionModel_isSelected(&derived.m_base, 2, 2));

    XClassDeinit((XClass*)&derived);
    XClassDelete((XClass*)base);
    XClassDelete((XClass*)m);
}

/**
 * @brief      select / setCurrentIndex 是**虚槽**（派生可覆写），缺省口径不变。
 * @details    对标 Qt 6.8 `virtual void select(const QModelIndex&,
 *             SelectionFlags)`（qitemselectionmodel.h:153）与
 *             `virtual void setCurrentIndex(...)`（qitemselectionmodel.h:152）
 *             ——此前 X 侧两者是普通函数、不在虚表 ⇒ 派生选择模型无法覆写
 *             （矩阵 §2 的能力面缺口）。本用例锁住四件事：
 *             ① 两个槽已注册（能力面）；② 基类缺省行为与提槽前一致
 *             （选择集合/当前索引/信号时序）；③ 派生覆写经公开入口
 *             分派**生效**（调用次数 + 返回值可观测）；④ 未覆写的槽
 *             （setCurrentIndex）仍走基类缺省，且父类回落可用。
 * @note       Qt 的 setCurrentIndex 内部调用的是**虚函数** select
 *             （qitemselectionmodel.cpp:1398/1401）⇒ 派生覆写 select 后，
 *             基类 setCurrentIndex 施加选择命令时同样会调到派生实现。
 */
XQ_TEST(XItemSelectionModel, selectAndSetCurrentIndexAreVirtual)
{
    XItemSelectionModel* base = XItemSelectionModel_create();
    XAbstractItemModel* m = xqIsm_makeModel(3, 3);
    XQSlotSelectionModel derived;
    int row = -9;
    int col = -9;

    XQ_REQUIRE(base != NULL && m != NULL);

    /* ① 槽已注册（能力面：派生可覆写）。 */
    XQ_CHECK(XClassGetVirtualFunc(base, EXItemSelectionModel_Select,
                                  void*) != NULL);
    XQ_CHECK(XClassGetVirtualFunc(base, EXItemSelectionModel_SetCurrentIndex,
                                  void*) != NULL);

    /* ② 基类缺省口径不变：select 施加命令并返回 true；setCurrentIndex
     *    写当前索引并发射 currentChanged 族。 */
    XItemSelectionModel_setModel(base, m);
    g_ismSelHits = 0;
    g_ismCurHits = 0;
    XObject_connect((XObject*)base,
                      XSignal(XItemSelectionModel_selectionChanged_signal),
                      (XObject*)base, xqIsm_selSlot, XConnectionType_Direct);
    XObject_connect((XObject*)base,
                      XSignal(XItemSelectionModel_currentChanged_signal),
                      (XObject*)base, xqIsm_curSlot, XConnectionType_Direct);
    XQ_CHECK(XItemSelectionModel_select(
        base, 1, 1, XItemSelectionModelSelectionFlag_Select));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(base), 1);
    XQ_EQ_I64(g_ismSelHits, 1);
    XItemSelectionModel_setCurrentIndex(
        base, 2, 2, XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_CHECK(XItemSelectionModel_currentIndex(base, &row, &col));
    XQ_EQ_I64(row, 2);
    XQ_EQ_I64(col, 2);
    XQ_EQ_I64(g_ismCurHits, 1);

    /* ③ 派生覆写 select：分派入口转发到派生实现（副作用 + 返回值可观测）。 */
    xqSlotSelectionModel_init(&derived);
    XItemSelectionModel_setModel(&derived.m_base, m);
    derived.m_selectCalls = 0;
    derived.m_selectResult = false;
    XQ_CHECK(!XItemSelectionModel_select(
        &derived.m_base, 0, 0, XItemSelectionModelSelectionFlag_Select));
    XQ_EQ_I64(derived.m_selectCalls, 1);
    /* 覆写内回落父类口径 ⇒ 基类缺省仍真的施加了选择命令。 */
    XQ_CHECK(XItemSelectionModel_isSelected(&derived.m_base, 0, 0));

    /* ④ 未覆写的槽（setCurrentIndex）仍走基类缺省：当前索引被写入、
     *    currentChanged 族照发；且 Qt 口径下 setCurrentIndex 内部调的是
     *    **虚函数** select ⇒ 派生 select 被触发一次。 */
    g_ismCurHits = 0;
    derived.m_selectCalls = 0;
    XObject_connect((XObject*)&derived.m_base,
                      XSignal(XItemSelectionModel_currentChanged_signal),
                      (XObject*)&derived.m_base, xqIsm_curSlot,
                      XConnectionType_Direct);
    XItemSelectionModel_setCurrentIndex(
        &derived.m_base, 1, 1,
        XItemSelectionModelSelectionFlag_SelectCurrent);
    XQ_CHECK(XItemSelectionModel_currentIndex(&derived.m_base, &row, &col));
    XQ_EQ_I64(row, 1);
    XQ_EQ_I64(col, 1);
    XQ_EQ_I64(g_ismCurHits, 1);
    XQ_EQ_I64(derived.m_selectCalls, 1);

    /* ⑤ 父类回落可用：XClass_Parent 查基类虚表槽，不经派生重载。 */
    XQ_CHECK(XClass_Parent(XItemSelectionModel, EXItemSelectionModel_Select,
                            bool (*)(XItemSelectionModel*, int, int, int))(
                                &derived.m_base, 2, 2,
                                XItemSelectionModelSelectionFlag_Select));
    XQ_EQ_I64(derived.m_selectCalls, 1); /* 未增加（未走派生重载） */
    XQ_CHECK(XItemSelectionModel_isSelected(&derived.m_base, 2, 2));

    XClassDeinit((XClass*)&derived);
    XClassDelete((XClass*)base);
    XClassDelete((XClass*)m);
}

/* ==================== [§4515 欠账②] 模型 move 族选区跟随 ====================
 * 对标 Qt 6.8.3：QItemSelectionModel 在 initModel（qitemselectionmodel.cpp:
 * 578-585）把 rowsAboutToBeMoved/columnsAboutToBeMoved → triggerLayoutToBe
 * Changed、rowsMoved/columnsMoved → triggerLayoutChanged（转发 layout 族私有
 * 槽）；持久索引（含 currentIndex，qitemselectionmodel_p.h:82）随模型迁移自
 * 动改指新位，layoutChanged 段只做排序+合并（qitemselectionmodel.cpp:
 * 1003-1050）且**不发** selectionChanged。X 侧无 QPersistentModelIndex 子系统
 * ⇒ 按信号载荷 (first,last,dest) 做块映射平移（与 Qt「坐标自动跟随 + 几何
 * 重建」等效，通道差异已登记矩阵）。 */

/** @brief 行 move 后选区与当前索引随块映射迁移、迁移全程静默。
 *  @details 旧代码（未接线）下本用例红：选区停旧行号、无静默通道可言。
 *           跨父两态：本库平铺模型父恒根（矩阵形状注记），Qt 的
 *           sourceParent/destinationParent 两形参已省，跨父 N/A（同父即
 *           全部）。 */
XQ_TEST(XItemSelectionModel, selectionFollowsRowMove)
{
    XAbstractItemModel* m = xqIsm_makeModel(6, 3);
    XItemSelectionModel* sm = XItemSelectionModel_create();
    int row = -1;
    int col = -1;
    XQ_REQUIRE(m != NULL);
    XQ_REQUIRE(sm != NULL);
    XItemSelectionModel_setModel(sm, m);
    g_ismSelHits = 0;

    /* 整行 1 选中（3 格）+ 当前 (1,1)。 */
    XQ_CHECK(XItemSelectionModel_selectSelection(
        sm, 1, 0, 1, 2, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 3);
    XItemSelectionModel_setCurrentIndex(
        sm, 1, 1, XItemSelectionModelSelectionFlag_NoUpdate);

    /* 块下移：moveRows(1, count=1, dest=5) ⇒ 源块 [1,1]→[4,4]、
     * 夹段 [2,4]→[1,3]（Qt allowMove：dest=5 > src+count=2 合法）。 */
    XQ_CHECK(XAbstractItemModel_moveRows(m, 1, 1, 5));
    /* 选区随块映射：选中的还是同一个条目（原行 1 三格现居行 4）。 */
    XQ_CHECK_MSG(XItemSelectionModel_isSelected(sm, 4, 0),
                 "moveRows 后选区必须随行迁移（Qt 持久索引语义）");
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 4, 1));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 4, 2));
    XQ_CHECK_MSG(!XItemSelectionModel_isSelected(sm, 1, 0),
                 "旧行号不得残留选中");
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 2, 1));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 3);
    /* 迁移全程静默（Qt 持久迁移不发 selectionChanged，
     * qitemselectionmodel.cpp:1003-1050 同口径）。 */
    XQ_EQ_I64(g_ismSelHits, 0);
    /* 当前索引随行（静默直写，Qt currentIndex 为持久索引 p.h:82）。 */
    XQ_CHECK(XItemSelectionModel_currentIndex(sm, &row, &col));
    XQ_EQ_I64(row, 4);
    XQ_EQ_I64(col, 1);

    /* 块上移：moveRows(4, 1, dest=0) ⇒ 源块 [4,4]→[0,0]、夹段 [0,3]→[1,4]。 */
    XQ_CHECK(XAbstractItemModel_moveRows(m, 4, 1, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 1));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 4, 1));
    XQ_EQ_I64(g_ismSelHits, 0);
    XQ_CHECK(XItemSelectionModel_currentIndex(sm, &row, &col));
    XQ_EQ_I64(row, 0);
    XQ_EQ_I64(col, 1);

    /* 非法目标位（Qt allowMove 端点/区间内部）⇒ false，选区不动。 */
    XQ_CHECK(!XAbstractItemModel_moveRows(m, 0, 1, 0)); /* dest==src 空操作 */
    XQ_CHECK(!XAbstractItemModel_moveRows(m, 0, 1, 1)); /* dest==src+count */
    XQ_CHECK(!XAbstractItemModel_moveRows(m, 0, 2, 1)); /* dest 落源区间内 */
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 1));
    XQ_EQ_I64(g_ismSelHits, 0);

    XClassDelete((XClass*)sm);
    XClassDelete((XClass*)m);
}

/** @brief 列 move 后选区与当前索引随列块映射迁移、迁移全程静默。 */
XQ_TEST(XItemSelectionModel, selectionFollowsColumnMove)
{
    XAbstractItemModel* m = xqIsm_makeModel(6, 3);
    XItemSelectionModel* sm = XItemSelectionModel_create();
    int row = -1;
    int col = -1;
    XQ_REQUIRE(m != NULL);
    XQ_REQUIRE(sm != NULL);
    XItemSelectionModel_setModel(sm, m);
    g_ismSelHits = 0;

    /* 整列 0 选中（6 格）+ 当前 (2,0)。 */
    XQ_CHECK(XItemSelectionModel_selectSelection(
        sm, 0, 0, 5, 0, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 6);
    XItemSelectionModel_setCurrentIndex(
        sm, 2, 0, XItemSelectionModelSelectionFlag_NoUpdate);

    /* 列块右移：moveColumns(0, count=1, dest=3) ⇒ 源块 [0,0]→[2,2]、
     * 夹段 [1,2]→[0,1]。 */
    XQ_CHECK(XAbstractItemModel_moveColumns(m, 0, 1, 3));
    XQ_CHECK_MSG(XItemSelectionModel_isSelected(sm, 2, 2),
                 "moveColumns 后选区必须随列迁移（Qt 持久索引语义）");
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 5, 2));
    XQ_CHECK_MSG(!XItemSelectionModel_isSelected(sm, 2, 0),
                 "旧列号不得残留选中");
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 6);
    XQ_EQ_I64(g_ismSelHits, 0);
    XQ_CHECK(XItemSelectionModel_currentIndex(sm, &row, &col));
    XQ_EQ_I64(row, 2);
    XQ_EQ_I64(col, 2);

    /* 列块左移：moveColumns(2, 1, dest=0) ⇒ 源块 [2,2]→[0,0]、夹段
     * [0,1]→[1,2]。 */
    XQ_CHECK(XAbstractItemModel_moveColumns(m, 2, 1, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 2, 2));
    XQ_EQ_I64(g_ismSelHits, 0);
    XQ_CHECK(XItemSelectionModel_currentIndex(sm, &row, &col));
    XQ_EQ_I64(row, 2);
    XQ_EQ_I64(col, 0);

    /* 非法目标位 ⇒ false，选区不动。 */
    XQ_CHECK(!XAbstractItemModel_moveColumns(m, 0, 1, 0));
    XQ_CHECK(!XAbstractItemModel_moveColumns(m, 0, 2, 1));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 0));
    XQ_EQ_I64(g_ismSelHits, 0);

    XClassDelete((XClass*)sm);
    XClassDelete((XClass*)m);
}

/* ==================== [§sort 置换迁移 2026-12-10] layoutChanged(VerticalSortHint) 选区跟随 ====================
 * 对标 Qt 6.8：QStandardItemModel::sortChildren 经 changePersistentIndex
 * List 把持久索引（选区范围 + currentIndex，qitemselectionmodel_p.h:82）
 * 改指新位（qstandarditemmodel.cpp:2002-2016 收集 / :347 落点）；选择模型
 * 的 layout 私有槽在 layoutChanged(VerticalSortHint) 重建且**不发**
 * selectionChanged（qitemselectionmodel.cpp:1003-1058）。X 侧置换经
 * XStandardItemModel_lastSortPermutation 发布（通道差异已登记矩阵）。
 * 旧代码（layoutChanged 无接线）下本用例红：选区/当前项停旧行号。 */

/** @brief 标准模型 sort 后选区与当前索引随置换迁移、迁移全程静默、
 *         非发布模型的绑定不受影响。 */
XQ_TEST(XItemSelectionModel, selectionFollowsStandardItemSort)
{
    XStandardItemModel* m = XStandardItemModel_create();
    XItemSelectionModel* sm = XItemSelectionModel_create();
    XItemSelectionModel* other = XItemSelectionModel_create();
    XAbstractItemModel* otherModel = NULL;
    int row = -1;
    int col = -1;
    XQ_REQUIRE(m != NULL && sm != NULL && other != NULL);
    XAbstractItemModel_setDimension((XAbstractItemModel*)m, 3, 2);
    XAbstractItemModel_setData_2((XAbstractItemModel*)m, 0, 0, "c");
    XAbstractItemModel_setData_2((XAbstractItemModel*)m, 1, 0, "a");
    XAbstractItemModel_setData_2((XAbstractItemModel*)m, 2, 0, "b");
    XItemSelectionModel_setModel(sm, (XAbstractItemModel*)m);
    g_ismSelHits = 0;

    /* 整行 1（"a"）选中 + 当前 (1,1)。 */
    XQ_CHECK(XItemSelectionModel_selectSelection(
        sm, 1, 0, 1, 1, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
    XItemSelectionModel_setCurrentIndex(
        sm, 1, 1, XItemSelectionModelSelectionFlag_NoUpdate);

    /* 升序排：a(1)->0、b(2)->1、c(0)->2；选中与当前随条目迁到行 0。 */
    XAbstractItemModel_sort((XAbstractItemModel*)m, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2((XAbstractItemModel*)m, 0, 0), "a");
    XQ_CHECK_MSG(XItemSelectionModel_isSelected(sm, 0, 0) &&
                     XItemSelectionModel_isSelected(sm, 0, 1),
                 "sort 后选区必须随置换迁到新行（Qt 持久索引语义）");
    XQ_CHECK_MSG(!XItemSelectionModel_isSelected(sm, 1, 0),
                 "旧行号不得残留选中");
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
    /* 迁移全程静默（Qt layoutChanged 重建段不发 selectionChanged，
     * qitemselectionmodel.cpp:1003-1058 同口径）。 */
    XQ_EQ_I64(g_ismSelHits, 0);
    XQ_CHECK(XItemSelectionModel_currentIndex(sm, &row, &col));
    XQ_EQ_I64(row, 0);
    XQ_EQ_I64(col, 1);

    /* 降序排：现序 a,b,c -> c,b,a；选中行 2（"c"）迁到行 0。 */
    XQ_CHECK(XItemSelectionModel_selectSelection(
        sm, 2, 0, 2, 1, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XItemSelectionModel_setCurrentIndex(
        sm, 2, 1, XItemSelectionModelSelectionFlag_NoUpdate);
    XAbstractItemModel_sort((XAbstractItemModel*)m, 0, 1);
    XQ_EQ_STR(XAbstractItemModel_data_2((XAbstractItemModel*)m, 0, 0), "c");
    XQ_CHECK_MSG(XItemSelectionModel_isSelected(sm, 0, 0),
                 "降序 sort 后选中条目（c）必须随置换迁到行 0");
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 2, 0));
    XQ_CHECK(XItemSelectionModel_currentIndex(sm, &row, &col));
    XQ_EQ_I64(row, 0);
    XQ_EQ_I64(col, 1);

    /* 发布域外 fail-closed：绑定**另一模型**的选择模型不随本模型 sort
     * 迁移（发布点模型指针不匹配 -> 保持旧坐标）。 */
    otherModel = XAbstractItemModel_create();
    XQ_REQUIRE(otherModel != NULL);
    XAbstractItemModel_setDimension(otherModel, 2, 1);
    XItemSelectionModel_setModel(other, otherModel);
    XQ_CHECK(XItemSelectionModel_select(
        other, 1, 0, XItemSelectionModelSelectionFlag_Select));
    XAbstractItemModel_sort((XAbstractItemModel*)m, 0, 0);
    XQ_CHECK_MSG(XItemSelectionModel_isSelected(other, 1, 0),
                 "非发布模型的选区不得被连带迁移");

    XClassDelete((XClass*)sm);
    XClassDelete((XClass*)other);
    XClassDelete((XClass*)otherModel);
    XClassDelete((XClass*)m);
}

/* ==================== [2026-12-11 VIEW] modelReset → 静默复位 ==================== */
/** Qt QItemSelectionModel::initModel 把模型 modelReset 直连
 *  QItemSelectionModel::reset（qitemselectionmodel.cpp:590-591），reset =
 *  QSignalBlocker + clear()（:1359-1363）⇒ 选区/当前索引清空且**不发任何
 *  信号**。旧 X 选择模型不接该信号 ⇒ 复位后选区/当前项残留，必红。 */
XQ_TEST(XItemSelectionModel, modelResetSilentlyClearsSelectionAndCurrent)
{
    XItemSelectionModel* sm = XItemSelectionModel_create();
    XAbstractItemModel* m = xqIsm_makeModel(4, 3);
    int r = -9;
    int c = -9;
    XQ_REQUIRE(sm != NULL && m != NULL);
    XItemSelectionModel_setModel(sm, m);
    XObject_connect((XObject*)sm,
                    XSignal(XItemSelectionModel_selectionChanged_signal),
                    (XObject*)sm, xqIsm_selSlot, XConnectionType_Direct);
    XObject_connect((XObject*)sm,
                    XSignal(XItemSelectionModel_currentChanged_signal),
                    (XObject*)sm, xqIsm_curSlot, XConnectionType_Direct);
    XObject_connect((XObject*)sm,
                    XSignal(XItemSelectionModel_currentRowChanged_signal),
                    (XObject*)sm, xqIsm_rowSlot, XConnectionType_Direct);
    XObject_connect((XObject*)sm,
                    XSignal(XItemSelectionModel_currentColumnChanged_signal),
                    (XObject*)sm, xqIsm_colSlot, XConnectionType_Direct);

    g_ismSelHits = 0;
    g_ismCurHits = 0;
    g_ismRowHits = 0;
    g_ismColHits = 0;
    XQ_CHECK(XItemSelectionModel_select(
        sm, 2, 1, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XItemSelectionModel_setCurrentIndex(
        sm, 2, 1, XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 1));
    XQ_CHECK(XItemSelectionModel_currentIndex(sm, &r, &c) && r == 2 && c == 1);

    g_ismSelHits = 0;
    g_ismCurHits = 0;
    g_ismRowHits = 0;
    g_ismColHits = 0;
    XAbstractItemModel_beginResetModel(m);
    XAbstractItemModel_endResetModel(m);

    XQ_CHECK_MSG(!XItemSelectionModel_isSelected(sm, 2, 1),
                 "modelReset 必须清空选区（旧无连接会残留）");
    XQ_CHECK_MSG(!XItemSelectionModel_currentIndex(sm, &r, &c),
                 "modelReset 必须清当前索引（旧无连接会残留）");
    XQ_CHECK_MSG((g_ismSelHits) == (0), "reset 静默：selectionChanged 不得发");
    XQ_CHECK_MSG((g_ismCurHits) == (0), "reset 静默：currentChanged 不得发");
    XQ_CHECK_MSG((g_ismRowHits) == (0), "reset 静默：currentRowChanged 不得发");
    XQ_CHECK_MSG((g_ismColHits) == (0), "reset 静默：currentColumnChanged 不得发");

    XClassDelete((XClass*)sm);
    XClassDelete((XClass*)m);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
