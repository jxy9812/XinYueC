/**
 * @file       XTableViewAlignTest.c
 * @brief      XTableView × Qt 6.8 QTableView 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/qtableview.h
 *               （setRowHeight/rowHeight、setColumnWidth/columnWidth、
 *               setRowHidden/setColumnHidden、visualRect、rowAt/columnAt、
 *               rowViewportPosition/columnViewportPosition、setSpan、
 *               showGrid/gridStyle、sortingEnabled、cornerButtonEnabled、
 *               wordWrap）；
 *             - [B23 2026-11-20] 缺省 tabKeyNavigation=**true**
 *               （QTableViewPrivate::init，qtableview.cpp:591；基类缺省
 *               false，qabstractitemview.cpp:64。本机 Qt 6.8.0 offscreen
 *               探针：QTableView/QTableWidget=1、QTreeView/QTreeWidget/
 *               QListView=0——仅表格族覆写）；
 *             - 本机 Qt 6.8.0 实测（QT_QPA_PLATFORM=offscreen）：
 *               ① 缺省 showGrid=true、gridStyle=1(SolidLine)、
 *                 sortingEnabled=false、cornerButtonEnabled=true、
 *                 wordWrap=**true**；② 构造即建 horizontalHeader/
 *                 verticalHeader 两个 QHeaderView 子控件，且二者
 *                 sectionsClickable/highlightSections 均为 true
 *                 （qtableview.cpp:577-589 显式置真，与独立表头缺省
 *                 false 相区分）；
 *               ③ setColumnHidden 转发 horizontalHeader->setSectionHidden
 *                 （qtableview.cpp:2705-2711），setRowHidden 转发
 *                 verticalHeader（qtableview.cpp:2680-2686）；
 *               ④ columnWidth = horizontalHeader->sectionSize
 *                 （qtableview.cpp:2658-2662），隐藏段返回 0；
 *                 setColumnWidth(0,10) ⇒ columnWidth 40（min 钳制）、
 *                 setRowHeight(0,10) ⇒ rowHeight 21；
 *               ⑤ 隐藏行/列不占视觉几何（rowAt/columnAt 跳过），
 *                 rowHeight(隐藏行)==0；
 *               ⑥ 表头与视图由 4 条信号回接（sectionResized/
 *                 sectionMoved/sectionCountChanged/geometriesChanged）；
 *               ⑦ setHorizontalHeader 删除旧子表头并 setParent(this)
 *                 （qtableview.cpp:1366-1399）。
 *
 *             覆盖：缺省矩阵、表头子控件挂接与列宽/行高转发、隐藏行/列的
 *             表头联动与几何（visualRect/rowAt/columnAt/indexAt 同源）、
 *             表头信号回接、表头所有权、合并区间吸附、父子所有权、
 *             排序四步与模型 sort 监听（B5）、整行/整列选择（P0-74/75）、
 *             0 高行全路径（B5，哨兵 -1）、gridStyle 全 7 值笔型（B5）、
 *             缺省 tabKeyNavigation=true 与逐格导航/显式回落（B23）、
 *             [2026-11-22] doItemsLayout 覆写后滚动范围与内容尺寸同步、
 *             visualRect 的 showGrid 网格内缩（宽高各 −1，0 尺寸钳 0）、
 *             indexAt 越界（负 x/超右缘）返回无效索引、横向滚动推水平
 *             表头 offset（QTableView 四条派生覆写口径）、
 *             〔2026-11-25 G4〕initViewItemOption 覆写把
 *             `showDecorationSelected` 恒置真（委托选项端到端 + 选中行
 *             图标底板 = 高亮色的像素锁，含 Qt 委托样式面板路径）；
 *             [TABLESPAN 2026-12-10] 模型插删行列端到端驱动 span 迁移
 *             （setModel 断旧接新四后置信号，qtableview.cpp:1259-1289）、
 *             表头手柄双击 → resize*ToContents（:1392-1393/:1434-1435）、
 *             setRowHidden 越段钳制与裸配置旗标的维度同步补推
 *             （:2680-2686）。
 * @note       C99；视图/模型/宿主全部释放，漏删即运行器判 `[LEAK]`。
 * @note       xgui_demo_apitest_views.c:2842 反向锁着 wordWrap=false 与
 *             :3507/3509/3614-3617 的旧段尺寸/0 尺寸/越界段口径，均属
 *             测试迁移台账（本轮已按 Qt 修实现）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XTableView.h"
#include "XTableWidget.h" /* [B23] 派生宿主继承 tabKeyNavigation 缺省的断言。 */
#include "XHeaderView.h"
#include "XWidget_Protected.h" /* [B23] XWidget_keyPressEvent_base（Tab 导航注入）。 */
#include "XAbstractItemView.h"
#include "XAbstractItemModel.h"
#include "XStandardItemModel.h" /* [GAP-06] 排序本体在标准模型（基类空操作）。 */
#include "XAbstractScrollArea.h"
#include "XScrollBar.h"
#include "XPainter.h" /* [K-61 2026-11-22] XPainter_textWidth 复算单元格文本宽。 */
#include "XItemSelectionModel.h" /* [B26] 表头选择模型借用/换挂断言。 */
#include "XStyle.h" /* [C3] PM_SmallIconSize（iconSize 缺省盒）。 */
#include "XImage.h" /* [C3] 装饰图（iconSize 缩放像素断言）。 */
#include "XItemDelegate.h" /* 〔G4〕探针委托（Paint 覆写观测 initViewItemOption）。 */
#include "XClass.h" /* 〔G4〕XClassGetVirtualFunc / XClass_Parent（槽注册断言）。 */
#include "XLineEdit.h" /* [B1① 2026-11-25] 瞬时编辑器文本改写（提交断言）。 */
#include "XCoreApplication.h" /* 〔2026-12-03〕模型 destroyed→选择模型 deleteLater 排空。 */
#include "XEventType.h"       /* XEVENT_TYPE_DEFERRED_DELETE。 */

/* ==================== 缺省值矩阵 ==================== */

/** @brief 缺省属性（Qt 6.8.0 实测逐项；差异项注明登记状态）。 */
XQ_TEST(XTableView, defaults)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XQ_REQUIRE(tv != NULL);

    XQ_CHECK(XTableView_showGrid(tv));                      /* Qt 实测 1 */
    XQ_EQ_I64(XTableView_gridStyle(tv), XTABLEVIEW_GRID_SOLID); /* SolidLine */
    XQ_CHECK(!XTableView_isSortingEnabled(tv));             /* Qt 实测 0 */
    XQ_CHECK(XTableView_isCornerButtonEnabled(tv));         /* Qt 实测 1 */
    /* Qt QTableView 缺省 wordWrap=true（qtableview_p.h:115 wrapItemText=true；
     * 本机实测 true），gap 152 已修。 */
    XQ_CHECK(XTableView_wordWrap(tv));
    XQ_EQ_I64(XTableView_rowHeight(tv, 0), 24);   /* XTV_DEFAULT_ROW_HEIGHT */
    XQ_EQ_I64(XTableView_columnWidth(tv, 0), 80); /* XTV_DEFAULT_COL_WIDTH */

    /* 对标 Qt：构造即建双表头子控件（QTableViewPrivate::init 建
     * horizontalHeader/verticalHeader，qtableview.cpp:577-589）。 */
    {
        XHeaderView* hh = XTableView_horizontalHeader(tv);
        XHeaderView* vh = XTableView_verticalHeader(tv);
        XQ_CHECK_PTR(hh);
        XQ_CHECK_PTR(vh);
        XQ_EQ_I64(XHeaderView_orientation(hh), 0);
        XQ_EQ_I64(XHeaderView_orientation(vh), 1);
        /* 表格自建表头 clickable/highlight 缺省 true（Qt 实测；独立表头
         * 为 false，见 XHeaderViewAligntest.defaults）。 */
        XQ_CHECK(XHeaderView_sectionsClickable(hh));
        XQ_CHECK(XHeaderView_sectionsClickable(vh));
        XQ_CHECK(XHeaderView_highlightSections(hh));
        XQ_CHECK(XHeaderView_highlightSections(vh));
        /* 表头是视图的子控件（Qt 造 QHeaderView(orientation, this)）。 */
        XQ_CHECK(XWidget_parentWidget((XWidget*)hh) == (XWidget*)tv);
        XQ_CHECK(XWidget_parentWidget((XWidget*)vh) == (XWidget*)tv);
    }

    XClassDelete((XClass*)tv);
}

/* ==================== 列宽/行高与表头转发（集成关系） ==================== */

/** @brief setColumnWidth/setRowHeight 转发表头段；隐藏列/行同步段状态。 */
XQ_TEST(XTableView, headerForwarding)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XHeaderView* hh;
    XHeaderView* vh;
    XQ_REQUIRE(tv != NULL && model != NULL);
    /* 视口位置查询以模型列数为上界（同 Qt header 段数由模型驱动）。 */
    XAbstractItemModel_setDimension(model, 2, 3);
    XAbstractItemView_setModel_base(&tv->m_base, model);
    hh = XTableView_horizontalHeader(tv);
    vh = XTableView_verticalHeader(tv);
    XQ_REQUIRE(hh != NULL && vh != NULL);

    /* 列宽写入即扩段（Qt：列由模型驱动段数；本库 setColumnWidth 是列
     * 存在性写入点）。新段用 defaultSectionSize：水平缺省 100。 */
    XTableView_setColumnWidth(tv, 2, 120);
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    XQ_EQ_I64(XTableView_columnWidth(tv, 2), 120);
    XQ_EQ_I64(XTableView_columnWidth(tv, 0), 100);

    /* 行高逐行覆写（对齐 setRowHeight：只影响该行）。
     * [夹具修正 2026-11-18 / B5] 取值必须**高于**表头 minimumSectionSize：
     * Qt resizeSection 把 size 钳到 [minimumSectionSize, maximum]
     * （qheaderview.cpp:822-830），缺省 minimumSectionSize 是字体度量
     * 派生（垂直 = fontMetrics().height() + 2×PM_HeaderMargin，
     * qheaderview.cpp:1549-1560）⇒ 字体变则阈值变，写死 30 会被钳到
     * 31（本机 offscreen 实测）。旧夹具写死 30 只在旧常量口径下成立。 */
    {
        int want = XHeaderView_minimumSectionSize(vh) + 9;
        XTableView_setRowHeight(tv, 1, want);
        XQ_EQ_I64(XHeaderView_count(vh), 2);
        XQ_EQ_I64(XHeaderView_sectionSize(vh, 1), want);
        XQ_EQ_I64(XTableView_rowHeight(tv, 1), want);
    }
    XQ_EQ_I64(XTableView_rowHeight(tv, 0), 24);

    /* 表头信号回接（gap 167）：直接调 XHeaderView_resizeSection 后视图
     * 数组/列宽查询/内容尺寸跟随（Qt qtableview.cpp:1385-1395）。 */
    XHeaderView_resizeSection(hh, 1, 70);
    XQ_EQ_I64(XTableView_columnWidth(tv, 1), 70);
    XQ_EQ_I64(tv->m_colWidths[1], 70);
    /* 越界 0 尺寸段：Qt resizeSection(0) 原样存储（gap 155）。 */
    XHeaderView_resizeSection(hh, 0, 0);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 0);
    XQ_EQ_I64(tv->m_colWidths[0], 0);
    XHeaderView_resizeSection(hh, 0, 100);

    /* 隐藏列：视图状态表与表头段同步（qtableview.cpp:2705-2711），
     * 列宽按隐藏段计 0、可见列视口位置不计隐藏列宽。 */
    XTableView_hideColumn(tv, 1);
    XQ_CHECK(XTableView_isColumnHidden(tv, 1));
    XQ_CHECK(XHeaderView_isSectionHidden(hh, 1));
    XQ_EQ_I64(XTableView_columnWidth(tv, 1), 0);
    /* 列 0 = 100，列 1 隐藏占 0 ⇒ 列 2 起点 100。 */
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 2), 100);
    {
        /* 隐藏列不可见：视觉矩形为空（对标 Qt 对隐藏条目返回空矩形）。 */
        XRect empty = XTableView_visualRect(tv, 0, 1);
        XQ_CHECK(empty.width == 0 && empty.height == 0);
    }
    XTableView_showColumn(tv, 1);
    XQ_CHECK(!XHeaderView_isSectionHidden(hh, 1));
    XQ_EQ_I64(XTableView_columnWidth(tv, 1), 70); /* 隐藏期尺寸保留 */

    /* 隐藏行：verticalHeader 段同步，隐藏行不占高且 rowHeight 为 0
     * （gap 168；Qt 实测 setRowHidden 后 rowHeight==0）。 */
    XTableView_hideRow(tv, 0);
    XQ_CHECK(XTableView_isRowHidden(tv, 0));
    XQ_CHECK(XHeaderView_isSectionHidden(vh, 0));
    XQ_EQ_I64(XHeaderView_sectionSize(vh, 0), 0);
    XQ_EQ_I64(XTableView_rowHeight(tv, 0), 0);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== [TABLESPAN 2026-12-10] setRowHidden 边界钳制 ==================== */

/**
 * @brief setRowHidden 的越段钳制与裸配置旗标的维度同步补推。
 * @details Qt 依据：QTableView::setRowHidden（qtableview.cpp:2680-2686）
 *          `if (row < 0 || row >= d->verticalHeader->count()) return;`
 *          ——表头段数以外的行号直接拒绝；isRowHidden = verticalHeader->
 *          isSectionHidden（:2669-2672），表头段隐藏态即事实源。
 *          旧行为：越段 row 照写自管状态表并立即 isRowHidden==true，
 *          模型日后扩行时静默生效、表头段隐藏态不置位（两条读取入口
 *          打架）。裸配置（表头段数 0）保留本库扩展：先收自管表，扩段
 *          后由维度同步把存量旗标补推 setSectionHidden（单一事实源）。
 */
XQ_TEST(XTableView, setRowHiddenClampsToHeaderCount)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XTableView* bare = XTableView_create(NULL, 0);
    XHeaderView* vh;
    int row = -9;
    int col = -9;
    XQ_REQUIRE(tv != NULL && m != NULL && bare != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    vh = XTableView_verticalHeader(tv);
    XQ_REQUIRE(vh != NULL);
    XQ_EQ_I64(XHeaderView_count(vh), 3);

    /* ① 越段拒绝（旧行为：isRowHidden(5) 立即真——本断言杀死旧行为）。 */
    XTableView_setRowHidden(tv, 5, true);
    XQ_CHECK(!XTableView_isRowHidden(tv, 5));
    XQ_CHECK(!XHeaderView_isSectionHidden(vh, 5));

    /* ② 段内照常生效（状态表与表头段同写），且越段请求不扰动既有状态。 */
    XTableView_setRowHidden(tv, 1, true);
    XQ_CHECK(XTableView_isRowHidden(tv, 1));
    XQ_CHECK(XHeaderView_isSectionHidden(vh, 1));
    XQ_EQ_I64(XHeaderView_sectionSize(vh, 1), 0);
    XTableView_setRowHidden(tv, 5, true);
    XQ_CHECK(XTableView_isRowHidden(tv, 1));
    XQ_CHECK(XHeaderView_isSectionHidden(vh, 1));
    XTableView_setRowHidden(tv, 1, false);
    XQ_CHECK(!XTableView_isRowHidden(tv, 1));

    /* ③ 裸配置扩展保留：表头段数 0（未挂模型）时先收自管表。 */
    XQ_EQ_I64(XHeaderView_count(XTableView_verticalHeader(bare)), 0);
    XTableView_setRowHidden(bare, 2, true);
    XQ_CHECK(XTableView_isRowHidden(bare, 2));

    /* ④ 裸视图挂模型扩段 ⇒ 维度同步把存量旗标补推表头段（旧行为：表头
     *    段隐藏态不置位——本断言杀死旧行为）。 */
    {
        XAbstractItemModel* m4 = XAbstractItemModel_create();
        XHeaderView* bvh;
        XQ_REQUIRE(m4 != NULL);
        XAbstractItemModel_setDimension(m4, 4, 2);
        XAbstractItemView_setModel_base(&bare->m_base, m4);
        bvh = XTableView_verticalHeader(bare);
        XQ_REQUIRE(bvh != NULL);
        XQ_EQ_I64(XHeaderView_count(bvh), 4);
        /* 行/列数变化生效入口（虚入口内先跑维度同步），再读表头段。 */
        (void)XAbstractItemView_indexAt_base(&bare->m_base, 5, 5, &row, &col);
        XQ_CHECK_MSG(XHeaderView_isSectionHidden(bvh, 2),
                     "裸配置旗标应在扩段同步时补推表头段");
        XQ_CHECK(XTableView_isRowHidden(bare, 2));
        XClassDelete((XClass*)m4);
    }

    XClassDelete((XClass*)bare);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== [TABLESPAN 2026-12-10] setColumnHidden 边界钳制 ==================== */

/**
 * @brief setColumnHidden 的越段钳制与裸配置旗标的维度同步补推。
 * @details Qt 依据：QTableView::setColumnHidden（qtableview.cpp:2705-2711）
 *          `if (column < 0 || column >= d->horizontalHeader->count())
 *          return;`——与行侧（:2680-2686）同构，表头段数以外的列号直接
 *          拒绝。旧行为：越段 column 照写自管状态表并立即
 *          isColumnHidden==true，模型日后扩列时静默生效、表头段隐藏态
 *          不置位（两条读取入口打架）。裸配置（表头段数 0）保留本库
 *          扩展：先收自管表，扩列后由维度同步把存量旗标补推
 *          setSectionHidden（xtv_syncHiddenTables 已覆盖列侧）。
 */
XQ_TEST(XTableView, setColumnHiddenClampsToHeaderCount)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XTableView* bare = XTableView_create(NULL, 0);
    XHeaderView* hh;
    int row = -9;
    int col = -9;
    XQ_REQUIRE(tv != NULL && m != NULL && bare != NULL);
    XAbstractItemModel_setDimension(m, 2, 3);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    hh = XTableView_horizontalHeader(tv);
    XQ_REQUIRE(hh != NULL);
    XQ_EQ_I64(XHeaderView_count(hh), 3);

    /* ① 越段拒绝（旧行为：isColumnHidden(5) 立即真——本断言杀死旧行为）。 */
    XTableView_setColumnHidden(tv, 5, true);
    XQ_CHECK(!XTableView_isColumnHidden(tv, 5));
    XQ_CHECK(!XHeaderView_isSectionHidden(hh, 5));

    /* ② 段内照常生效（状态表与表头段同写），越段请求不扰动既有状态。 */
    XTableView_setColumnHidden(tv, 1, true);
    XQ_CHECK(XTableView_isColumnHidden(tv, 1));
    XQ_CHECK(XHeaderView_isSectionHidden(hh, 1));
    XQ_EQ_I64(XTableView_columnWidth(tv, 1), 0);
    XTableView_setColumnHidden(tv, 5, true);
    XQ_CHECK(XTableView_isColumnHidden(tv, 1));
    XQ_CHECK(XHeaderView_isSectionHidden(hh, 1));
    XTableView_setColumnHidden(tv, 1, false);
    XQ_CHECK(!XTableView_isColumnHidden(tv, 1));

    /* ③ 裸配置扩展保留：表头段数 0（未挂模型）时先收自管表。 */
    XQ_EQ_I64(XHeaderView_count(XTableView_horizontalHeader(bare)), 0);
    XTableView_setColumnHidden(bare, 2, true);
    XQ_CHECK(XTableView_isColumnHidden(bare, 2));

    /* ④ 裸视图挂模型扩段 ⇒ 维度同步把存量旗标补推表头段（旧行为：表头
     *    段隐藏态不置位——本断言杀死旧行为）。 */
    {
        XAbstractItemModel* m4 = XAbstractItemModel_create();
        XHeaderView* bhh;
        XQ_REQUIRE(m4 != NULL);
        XAbstractItemModel_setDimension(m4, 2, 4);
        XAbstractItemView_setModel_base(&bare->m_base, m4);
        bhh = XTableView_horizontalHeader(bare);
        XQ_REQUIRE(bhh != NULL);
        XQ_EQ_I64(XHeaderView_count(bhh), 4);
        /* 行/列数变化生效入口（虚入口内先跑维度同步），再读表头段。 */
        (void)XAbstractItemView_indexAt_base(&bare->m_base, 5, 5, &row, &col);
        XQ_CHECK_MSG(XHeaderView_isSectionHidden(bhh, 2),
                     "裸配置列旗标应在扩段同步时补推表头段");
        XQ_CHECK(XTableView_isColumnHidden(bare, 2));
        XClassDelete((XClass*)m4);
    }

    XClassDelete((XClass*)bare);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== [TABLESPAN 2026-12-10] setSpan 的 0 跨度与相交闸 ==================== */

/**
 * @brief setSpan 拒 0 跨度、拒任意区域相交，同原点替换/移除不受影响。
 * @details Qt 依据：公开入口只拦负值（qtableview.cpp:3429-3432），0 落
 *          私有闸 QTableViewPrivate::setSpan 的 `rowSpan <= 0 ||
 *          columnSpan <= 0`（qtableview.cpp:706-711）⇒ 净语义 = 0/负全
 *          拒；重叠判据 = spanAt(原点) 覆盖命中且非同原点即拒
 *          （qtableview.cpp:713-718 "span cannot overlap"），同原点则
 *          原地替换（:719-726）；未命中既有区间的 1×1 跨度同样不入库
 *          （qtableview.cpp:727-730 "single cell span won't be added"）
 *          ⇒ 「只行相交」的探针必须用非 1×1 跨度。旧行为：0 跨度入库成
 *          不覆盖任何格的垃圾条目、相交只查同原点（交叉重叠静默共存）。
 */
XQ_TEST(XTableView, setSpanRejectsZeroAndOverlap)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 4, 4);
    XAbstractItemView_setModel_base(&tv->m_base, m);

    /* ① 0/负跨度拒绝：不入库（旧行为 m_spanCount 会 +1——本断言杀死
     *    旧行为），查询仍报 1。 */
    XTableView_setSpan(tv, 0, 0, 0, 2);
    XQ_EQ_I64(tv->m_spanCount, 0);
    XQ_EQ_I64(XTableView_rowSpan(tv, 0, 0), 1);
    XTableView_setSpan(tv, 0, 0, 2, 0);
    XQ_EQ_I64(tv->m_spanCount, 0);
    XTableView_setSpan(tv, 0, 0, -1, 2);
    XQ_EQ_I64(tv->m_spanCount, 0);

    /* ② 正常区间入库 + 被覆盖格查询同源。 */
    XTableView_setSpan(tv, 0, 0, 2, 2);
    XQ_EQ_I64(tv->m_spanCount, 1);
    XQ_EQ_I64(XTableView_rowSpan(tv, 1, 1), 2);
    XQ_EQ_I64(XTableView_columnSpan(tv, 1, 1), 2);

    /* ③ 任意相交拒绝（旧行为静默共存入库——count/原区间两断言杀死）。 */
    XTableView_setSpan(tv, 1, 1, 2, 2); /* 与 (0,0,2,2) 相交 */
    XQ_EQ_I64(tv->m_spanCount, 1);
    XQ_EQ_I64(XTableView_rowSpan(tv, 1, 1), 2); /* 原区间未被改写 */
    /* 行相交但列不相交 ⇒ 矩形不相交 ⇒ 照常入库。探针用 2×1 而非 1×1：
     * 未命中既有区间的 1×1 单格跨度 Qt 不入库（:727-730）。 */
    XTableView_setSpan(tv, 0, 3, 2, 1); /* 行 0 ∈ [0,2)，列 3 ∉ [0,2) */
    XQ_EQ_I64(tv->m_spanCount, 2);
    XQ_EQ_I64(XTableView_rowSpan(tv, 1, 3), 2); /* 新区间确实覆盖 (1,3) */
    XTableView_setSpan(tv, 3, 0, 1, 3); /* 行 3 ∉ [0,2) ⇒ 不相交 */
    XQ_EQ_I64(tv->m_spanCount, 3);
    XQ_EQ_I64(XTableView_columnSpan(tv, 3, 2), 3);
    /* 未覆盖单格 1×1 = 空操作（Qt :727-730），不得撑大区间表。 */
    XTableView_setSpan(tv, 2, 3, 1, 1);
    XQ_EQ_I64(tv->m_spanCount, 3);

    /* ④ 同原点替换/移除不受相交闸影响（Qt :719-726 同口径）。 */
    XTableView_setSpan(tv, 0, 0, 3, 3);
    XQ_EQ_I64(tv->m_spanCount, 3);
    XQ_EQ_I64(XTableView_rowSpan(tv, 0, 0), 3);
    XTableView_setSpan(tv, 0, 0, 1, 1);
    XQ_EQ_I64(tv->m_spanCount, 2); /* 移除 (0,0) */
    XQ_EQ_I64(XTableView_rowSpan(tv, 0, 0), 1);

    XTableView_clearSpans(tv);
    XQ_EQ_I64(tv->m_spanCount, 0);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== [TABLESPAN 2026-12-10] rowHeight 负行号返 0 ==================== */

/**
 * @brief rowHeight(row<0) 必须返 0（Qt sectionSize 越界段恒 0）。
 * @details Qt 依据：QTableView::rowHeight = verticalHeader->sectionSize
 *          （qtableview.cpp:2611-2615），sectionSize 对
 *          `logicalIndex < 0 || logicalIndex >= count()` 恒返 0
 *          （qheaderview.cpp:604-606）。旧行为负行号回落缺省高 24
 *          （本断言杀死旧行为）。
 * @note    未覆写行的回落口径（[TABLEVIEW2 2026-12-10] 本库已按 Qt 翻回
 *          恒返回段缺省尺寸，查询路径不测内容；显式 resize 才写覆写，
 *          锁在 XTableViewWrapAlignTest）不在本用例射程内。
 */
XQ_TEST(XTableView, rowHeightNegativeReturnsZero)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 2, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XQ_EQ_I64(XTableView_rowHeight(tv, -1), 0);
    XQ_EQ_I64(XTableView_rowHeight(tv, -7), 0);
    XQ_EQ_I64(XTableView_rowHeight(tv, 0), 24); /* 有效行不受影响 */
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== [§sort 置换迁移 2026-12-10] sortByColumn 选区跟随 ==================== */

/**
 * @brief 视图入口 sortByColumn 排模型后，视图选择模型的选区与当前项
 *        随置换迁移、迁移静默。
 * @details Qt 依据：QTableView::sortByColumn 尾段 model->sort(column,
 *          order)（qtableview.cpp:3375-3385）⇒ QStandardItemModel
 *          sortChildren 经 changePersistentIndexList 迁移持久索引
 *          （qstandarditemmodel.cpp:2002-2016/:347），选择模型在
 *          layoutChanged(VerticalSortHint) 重建且不发 selectionChanged
 *          （qitemselectionmodel.cpp:1003-1058）。旧代码（无接线）下
 *          本用例红：选区/当前项停旧行号。模型级置换通道的直锁在
 *          XItemSelectionModelAlignTest.selectionFollowsStandardItemSort。
 */
XQ_TEST(XTableView, sortByColumnSelectionFollowsSort)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = (XAbstractItemModel*)XStandardItemModel_create();
    XHeaderView* hh;
    XItemSelectionModel* sm;
    int row = -1;
    int col = -1;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "c");
    XAbstractItemModel_setData_2(m, 1, 0, "a");
    XAbstractItemModel_setData_2(m, 2, 0, "b");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    hh = XTableView_horizontalHeader(tv);
    sm = XAbstractItemView_selectionModel(&tv->m_base);
    XQ_REQUIRE(hh != NULL && sm != NULL);

    /* 整行 1（"a"）选中 + 当前 (1,1)。 */
    XTableView_selectRow(tv, 1);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
    XItemSelectionModel_setCurrentIndex(
        sm, 1, 1, XItemSelectionModelSelectionFlag_NoUpdate);

    /* sortByColumn 升序：a(1)->0；选区与当前项随条目迁到行 0。 */
    XTableView_sortByColumn(tv, 0, 0);
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(hh), 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "a");
    XQ_CHECK_MSG(XItemSelectionModel_isSelected(sm, 0, 0) &&
                     XItemSelectionModel_isSelected(sm, 0, 1),
                 "sortByColumn 后选区必须随置换迁到新行（Qt 持久索引语义）");
    XQ_CHECK_MSG(!XItemSelectionModel_isSelected(sm, 1, 0),
                 "旧行号不得残留选中");
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
    XQ_CHECK(XItemSelectionModel_currentIndex(sm, &row, &col));
    XQ_EQ_I64(row, 0);
    XQ_EQ_I64(col, 1);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== 命中/几何（rowAt/columnAt/visualRect/indexAt） ==================== */

/** @brief 命中与视觉矩形同源：行高覆写、隐藏行列、合并区间吸附。 */
XQ_TEST(XTableView, geometry)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XRect r;
    int row = -9;
    int col = -9;
    XQ_REQUIRE(tv != NULL && model != NULL);

    XWidget_resize((XWidget*)tv, 320, 200);
    XAbstractItemModel_setDimension(model, 3, 2);
    XAbstractItemView_setModel_base(&tv->m_base, model);
    /* [夹具修正 2026-11-12 / P0-32] setModel 现在把模型下发给双表头并同步
     * 段数（对标 Qt QTableView::setModel 的 verticalHeader/horizontalHeader
     * ->setModel，qtableview.cpp:1284-1285）⇒ 列宽查询走表头段尺寸，缺省段
     * 尺寸是 defaultSectionSize=100（Qt 同口径，此前无段时回落视图数组 80）。
     * 本用例只测几何反查公式，故显式把两列设回 80 保持夹具常量。 */
    XTableView_setColumnWidth(tv, 0, 80);
    XTableView_setColumnWidth(tv, 1, 80);
    XQ_EQ_I64(XTableView_columnWidth(tv, 0), 80);

    /* 缺省几何：x 自 0（无左侧表头区）、y 自顶部内嵌表头带 20。
     * [Qt 对齐 2026-11-22] 缺省 showGrid=true ⇒ visualRect 宽高各少 1
     * （qtableview.cpp:2872-2895 的 `colw - i / rowh - i`，i=showGrid?1:0）；
     * 改前的整格 80×24 断言已按 Qt 网格内缩口径迁移。 */
    r = XTableView_visualRect(tv, 0, 0);
    XQ_CHECK(r.x == 0 && r.y == 20 && r.width == 79 && r.height == 23);
    XQ_EQ_I64(XTableView_rowViewportPosition(tv, 1), 44);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 1), 80);

    /* 命中：列 0=0..80、列 1=80..160；行 0=20..44、行 1=44..68。 */
    XQ_EQ_I64(XTableView_columnAt(tv, 85), 1);
    XQ_EQ_I64(XTableView_rowAt(tv, 49), 1);
    XQ_CHECK(XTableView_indexAt(tv, 85, 49, &row, &col));
    XQ_EQ_I64(row, 1);
    XQ_EQ_I64(col, 1);

    /* 逐行行高覆写后几何跟随（rowViewportPosition/visualRect 同源）。
     * showGrid 网格内缩 1px ⇒ 40 高行 visualRect 高 39。 */
    XTableView_setRowHeight(tv, 1, 40);
    XQ_EQ_I64(XTableView_visualRect(tv, 1, 0).height, 39);
    XQ_EQ_I64(XTableView_rowViewportPosition(tv, 2), 84);

    /* 合并区间：被覆盖格吸附到区间原点（对齐 QTableView::indexAt）。 */
    XTableView_setSpan(tv, 0, 0, 2, 1);
    XQ_CHECK(XTableView_indexAt(tv, 5, 60, &row, &col));
    XQ_EQ_I64(row, 0);
    XQ_EQ_I64(col, 0);
    XTableView_clearSpans(tv);

    /* 隐藏行：不占高、命中跳过、视觉矩形为空。 */
    XTableView_hideRow(tv, 0);
    XQ_EQ_I64(XTableView_rowAt(tv, 20), 1);
    XQ_EQ_I64(XTableView_rowViewportPosition(tv, 1), 20);
    r = XTableView_visualRect(tv, 0, 0);
    XQ_CHECK(r.width == 0 && r.height == 0);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== K-68 残留 a：视觉序映射（命中/几何/绘制） ==================== */

/* 对齐依据：Qt 6.8.3——QTableView::columnViewportPosition(logical) =
 * horizontalHeader->sectionViewportPosition（qtableview.cpp:2621-2625，
 * 段几何按视觉序累加 qheaderview.cpp:625-633/3890-3898）；
 * columnAt = logicalIndexAt（qtableview.cpp:2636-2640 = visualIndexAt +
 * logicalIndex，qheaderview.cpp:585-591）；paintEvent 外层视觉序
 * visualColumnIndex 后 logicalIndex 换算（qtableview.cpp:1600-1611）。
 * 本库映射事实源 = 内建水平表头 m_visualToLogical（moveSection 真改
 * 映射），经 XHeaderView_visualIndex/logicalIndex 公开接口取；未拖拽
 * 时映射未建 ⇒ 恒等，与既有 geometry 用例逐位一致。列宽 100/150/200
 * ⇒ 未拖拽列 0=[0,100)、列 1=[100,250)、列 2=[250,450)。 */
XQ_TEST(XTableView, visualOrderFollowsMoveSection)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XHeaderView* hh;
    XImage* img;
    XRect r;
    int row = -9;
    int col = -9;
    XQ_REQUIRE(tv != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 2, 3); /* 空格：避开文本墨迹 */
    XAbstractItemView_setModel_base(&tv->m_base, model);
    XTableView_setColumnWidth(tv, 0, 100);
    XTableView_setColumnWidth(tv, 1, 150);
    XTableView_setColumnWidth(tv, 2, 200);
    hh = XTableView_horizontalHeader(tv);
    XQ_REQUIRE(hh != NULL);

    /* ① 未拖拽基准（映射恒等 ⇒ 与既有 geometry 用例逐位一致）。 */
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 0), 0);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 1), 100);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 2), 250);
    XQ_EQ_I64(XTableView_columnAt(tv, 85), 0);
    XQ_EQ_I64(XTableView_columnAt(tv, 215), 1);
    XQ_EQ_I64(XTableView_columnAt(tv, 300), 2);
    r = XTableView_visualRect(tv, 0, 1);
    /* showGrid 网格内缩 1px：宽 150 ⇒ 149（Qt visualRect 的 colw - i）。 */
    XQ_CHECK(r.x == 100 && r.width == 149);

    /* ② moveSection(0,2)（参数=视觉序）⇒ 视觉序 [1,2,0]：视觉
     * 0=[0,150)=逻辑 1、视觉 1=[150,350)=逻辑 2、视觉 2=[350,450)=
     * 逻辑 0；列宽事实源不被搬动（尺寸按逻辑段存放）。 */
    XHeaderView_moveSection(hh, 0, 2);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 1), 0);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 2), 1);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 2);
    XQ_EQ_I64(XTableView_columnWidth(tv, 0), 100);
    XQ_EQ_I64(XTableView_columnWidth(tv, 1), 150);
    XQ_EQ_I64(XTableView_columnWidth(tv, 2), 200);
    /* 命中跟随视觉位置、返回逻辑列（Qt columnAt = logicalIndexAt）。 */
    XQ_EQ_I64(XTableView_columnAt(tv, 85), 1);
    XQ_EQ_I64(XTableView_columnAt(tv, 215), 2);
    XQ_EQ_I64(XTableView_columnAt(tv, 400), 0);
    /* 几何跟随视觉序（columnViewportPosition = 视觉段起点）。 */
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 1), 0);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 2), 150);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 0), 350);
    r = XTableView_visualRect(tv, 0, 0);
    XQ_CHECK(r.x == 350 && r.width == 99);
    r = XTableView_visualRect(tv, 0, 1);
    XQ_CHECK(r.x == 0 && r.width == 149);
    /* indexAt 同源（命中 → 逻辑列）。 */
    XQ_CHECK(XTableView_indexAt(tv, 400, 30, &row, &col));
    XQ_EQ_I64(row, 0);
    XQ_EQ_I64(col, 0);

    /* ③ 隐藏列不占视觉位：hide 逻辑 1（视觉首段）⇒ 后续段前移。 */
    XTableView_hideColumn(tv, 1);
    XQ_EQ_I64(XTableView_columnAt(tv, 85), 2); /* 视觉0 段=[0,200)=逻辑 2 */
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 2), 0);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 0), 200);
    XTableView_showColumn(tv, 1);

    /* ④ 拖回恒等：moveSection(2,0) ⇒ 命中/几何回未拖拽口径（回归锁）。 */
    XHeaderView_moveSection(hh, 2, 0);
    XQ_EQ_I64(XTableView_columnAt(tv, 85), 0);
    XQ_EQ_I64(XTableView_columnAt(tv, 215), 1);
    XQ_EQ_I64(XTableView_columnAt(tv, 300), 2);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 1), 100);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 2), 250);

    /* ⑤ 绘制像素序 = 视觉序：selectColumn(0) 的整列高亮填充（缺省
     * Fusion Highlight #308cc6）跟逻辑 0 的**视觉**位置走——裸视图
     * paint 的列累计与命中/几何同一映射入口（离屏 grab）。 */
    XWidget_resize((XWidget*)tv, 500, 200);
    XTableView_selectColumn(tv, 0);
    img = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(img != NULL);
    XQ_EQ_I64(XImage_pixel(img, 50, 36), 0xFF308CC6u); /* 列0 [0,100) */
    XClassDelete((XClass*)img);
    XHeaderView_moveSection(hh, 0, 2); /* 视觉序 [1,2,0] ⇒ 列0 移到尾部 */
    img = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(img != NULL);
    XQ_EQ_I64(XImage_pixel(img, 400, 36), 0xFF308CC6u); /* 列0 [350,450) */
    XQ_CHECK(XImage_pixel(img, 50, 36) != 0xFF308CC6u); /* 原位让给逻辑 1 */
    XClassDelete((XClass*)img);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== 表头所有权（setHorizontalHeader） ==================== */

static int g_tvOldHeaderDestroyed; /**< 旧表头 destroyed 命中次数。 */

/** @brief destroyed 槽（只计数）。 */
static void xqTv_destroyedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_tvOldHeaderDestroyed;
}

/** @brief 替换表头：旧内建表头被删除、新表头 setParent(this) 且信号重接。 */
XQ_TEST(XTableView, headerOwnership)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XHeaderView* old;
    XHeaderView* fresh;
    XQ_REQUIRE(tv != NULL);
    old = XTableView_horizontalHeader(tv);
    fresh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(old != NULL && fresh != NULL);
    XHeaderView_setCount(old, 2);

    g_tvOldHeaderDestroyed = 0;
    XObject_connect((XObject*)old, XSignal(XObject_destroyed_signal),
                      (XObject*)tv, xqTv_destroyedSlot, XConnectionType_Direct);
    /* Qt 6.8 setHorizontalHeader（qtableview.cpp:1366-1399）：旧表头
     * （父为本视图）删除、新表头 setParent(this)、首段可动置真、四条
     * 几何信号重接。 */
    XTableView_setHorizontalHeader(tv, fresh);
    XQ_CHECK(XTableView_horizontalHeader(tv) == fresh);
    XQ_EQ_I64(g_tvOldHeaderDestroyed, 1);
    XQ_CHECK(XWidget_parentWidget((XWidget*)fresh) == (XWidget*)tv);
    XQ_CHECK(XHeaderView_isFirstSectionMovable(fresh));

    /* 新表头的段尺寸成为视图列宽事实源（sectionResized 回接）。 */
    XHeaderView_setCount(fresh, 3);
    XHeaderView_resizeSection(fresh, 0, 90);
    XQ_EQ_I64(XTableView_columnWidth(tv, 0), 90);
    XHeaderView_setSectionHidden(fresh, 1, true);
    XQ_EQ_I64(XTableView_columnWidth(tv, 1), 0);

    /* NULL 是本库扩展：只解挂、不析构（Qt 头指针不可为空）。 */
    g_tvOldHeaderDestroyed = 0;
    XTableView_setHorizontalHeader(tv, NULL);
    XQ_CHECK(XTableView_horizontalHeader(tv) == NULL);
    XQ_EQ_I64(g_tvOldHeaderDestroyed, 0);
    XQ_CHECK(XWidget_parentWidget((XWidget*)fresh) == (XWidget*)tv);
    /* fresh 仍是视图子控件，随视图析构（漏删即判 [LEAK]）。 */
    XClassDelete((XClass*)tv);
}

/* ==================== 父子所有权 ==================== */

/** @brief 视图（连同其双表头子控件）随父控件析构。 */
XQ_TEST(XTableView, parentOwnership)
{
    XWidget* host = XWidget_create(NULL, 0);
    XTableView* tv;
    XQ_REQUIRE(host != NULL);

    tv = XTableView_create(host, 0);
    XQ_REQUIRE(tv != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)tv) == host);
    XQ_CHECK(XWidget_isAncestorOf(host, (XWidget*)tv));
    XQ_CHECK(XWidget_isAncestorOf(host,
                                  (XWidget*)XTableView_horizontalHeader(tv)));
    /* 子控件随 host 析构，漏删即判 [LEAK]。 */
    XClassDelete((XClass*)host);
}

/* ==================== setModel 下发双表头（P0-32） ==================== */

/** @brief setModel 把模型下发给双表头并同步段数（对标 Qt。
 *
 *  [P0-32 2026-11-12] QTableView::setModel（qtableview.cpp:1259-1287）在基类
 *  setModel 之前 `d->verticalHeader->setModel(model)` 与
 *  `d->horizontalHeader->setModel(model)`；本库对应 XHeaderView_setModel +
 *  setCount（段数由模型行列数驱动）。 */
XQ_TEST(XTableView, modelHeaderPropagation)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m1 = XAbstractItemModel_create();
    XAbstractItemModel* m2 = XAbstractItemModel_create();
    XHeaderView* hh;
    XHeaderView* vh;
    XQ_REQUIRE(tv != NULL && m1 != NULL && m2 != NULL);
    hh = XTableView_horizontalHeader(tv);
    vh = XTableView_verticalHeader(tv);
    XQ_REQUIRE(hh != NULL && vh != NULL);

    /* 初始无模型 ⇒ 双表头 0 段。 */
    XQ_EQ_I64(XHeaderView_count(hh), 0);
    XQ_EQ_I64(XHeaderView_count(vh), 0);

    XAbstractItemModel_setDimension(m1, 3, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m1);
    XQ_EQ_I64(XHeaderView_count(hh), 2); /* 列数 */
    XQ_EQ_I64(XHeaderView_count(vh), 3); /* 行数 */
    /* 表头关联同一模型（Qt header->setModel 的可观察效果）。 */
    XQ_CHECK(hh->m_model == (void*)m1);
    XQ_CHECK(vh->m_model == (void*)m1);

    /* 换模型：段数跟随新模型尺寸。 */
    XAbstractItemModel_setDimension(m2, 4, 1);
    XAbstractItemView_setModel_base(&tv->m_base, m2);
    XQ_EQ_I64(XHeaderView_count(hh), 1);
    XQ_EQ_I64(XHeaderView_count(vh), 4);
    XQ_CHECK(hh->m_model == (void*)m2);
    XQ_CHECK(vh->m_model == (void*)m2);

    /* 清模型：段数归零（表头解除关联）。 */
    XAbstractItemView_setModel_base(&tv->m_base, NULL);
    XQ_EQ_I64(XHeaderView_count(hh), 0);
    XQ_EQ_I64(XHeaderView_count(vh), 0);
    XQ_CHECK(hh->m_model == NULL);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m1);
    XClassDelete((XClass*)m2);
}

/* ==================== 合并区间随行列增删迁移（P0-32） ==================== */

/** @brief 行/列插入与删除后合并区间迁移（Qt QSpanCollection 同式）。
 *
 *  对齐 QTableViewPrivate::updateSpanInsertedRows/…（qtableview.cpp:978-1012）
 *  → QSpanCollection::updateInsertedRows（:185-229）/ updateInsertedColumns
 *  （:231-…）/ updateRemovedRows（:310-…）/ updateRemovedColumns（:435-…）。
 *  此前 span 只在 setSpan/clearSpans 增删 ⇒ 插/删行列后合并区间不迁移。 */
XQ_TEST(XTableView, spanMigration)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 6, 6);
    XAbstractItemView_setModel_base(&tv->m_base, m);

    /* ---- 行插入：整体在插入位之后的区间平移 ---- */
    XTableView_setSpan(tv, 2, 2, 2, 2); /* 原点 (2,2)，跨 2×2（行 2..3） */
    XTableView_shiftSpansForInsert(tv, true, 1, 1);
    XQ_EQ_I64(XTableView_rowSpan(tv, 2, 2), 1); /* 原原点已无区间 */
    XQ_EQ_I64(XTableView_rowSpan(tv, 3, 2), 2); /* 平移 +1 到行 3..4 */
    XQ_EQ_I64(XTableView_columnSpan(tv, 3, 2), 2); /* 列轴不受行插入影响 */

    /* ---- 行插入：插入位落在区间底边 ⇒ 区间被拉长（底边推进） ---- */
    XTableView_shiftSpansForInsert(tv, true, 4, 4); /* 行 3..4 → 3..5 */
    XQ_EQ_I64(XTableView_rowSpan(tv, 3, 2), 3);
    XTableView_shiftSpansForInsert(tv, true, 0, 0); /* 行 3..5 → 4..6 */
    XQ_EQ_I64(XTableView_rowSpan(tv, 4, 2), 3);

    /* ---- 行删除：整段落在删除区间的区间消失 ---- */
    XTableView_shiftSpansForDelete(tv, true, 4, 6); /* 区间 4..6 全删 */
    XQ_EQ_I64(XTableView_rowSpan(tv, 4, 2), 1);
    XQ_EQ_I64(XTableView_columnSpan(tv, 4, 2), 1);

    /* ---- 行删除：横跨删除段的区间跳过删除段（跨度减 delta） ---- */
    XTableView_setSpan(tv, 1, 1, 4, 1); /* 行 1..4 */
    XTableView_shiftSpansForDelete(tv, true, 2, 2); /* 删 1 行 */
    XQ_EQ_I64(XTableView_rowSpan(tv, 1, 1), 3); /* 4-1，行 1..3 */
    XTableView_shiftSpansForDelete(tv, true, 1, 1); /* 删原点行 ⇒ 贴上界 */
    XQ_EQ_I64(XTableView_rowSpan(tv, 1, 1), 2); /* 行 1..2 */

    /* ---- 列轴：插入/删除对称 ---- */
    XTableView_setSpan(tv, 0, 1, 1, 2); /* 原点 (0,1)，跨 1×2（列 1..2） */
    XTableView_shiftSpansForInsert(tv, false, 2, 2); /* 后半段插入：拉长 */
    XQ_EQ_I64(XTableView_columnSpan(tv, 0, 1), 3); /* 列 1..3 */
    XQ_EQ_I64(XTableView_columnSpan(tv, 0, 3), 3); /* 被覆盖格吸附同区间 */
    XTableView_shiftSpansForDelete(tv, false, 2, 2); /* 删回：跨列恢复 2 */
    XQ_EQ_I64(XTableView_columnSpan(tv, 0, 1), 2);

    /* ---- 缩到 1×1 的区间一并删除（qtableview.cpp:336-337） ---- */
    XTableView_clearSpans(tv);
    XTableView_setSpan(tv, 0, 0, 2, 1);
    XTableView_shiftSpansForDelete(tv, true, 1, 1); /* 2 跨行删 1 行 ⇒ 1×1 */
    XQ_EQ_I64(XTableView_rowSpan(tv, 0, 0), 1);
    XQ_EQ_I64(XTableView_columnSpan(tv, 0, 0), 1);

    /* 空表/非法入参安全。 */
    XTableView_shiftSpansForInsert(tv, true, -1, 0);
    XTableView_shiftSpansForDelete(tv, false, 2, 1);
    XQ_EQ_I64(XTableView_rowSpan(tv, 0, 0), 1);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== [TABLESPAN 2026-12-10] span 随模型增删迁移（端到端） ==================== */

/**
 * @brief 模型插删行列（后置信号）端到端驱动 span 表迁移；换模型断旧接线。
 * @details Qt 依据：QTableView::setModel（qtableview.cpp:1259-1289）断旧
 *          模型连接、给新模型接 rowsInserted/columnsInserted/rowsRemoved/
 *          columnsRemoved 四条**后置**信号（:1272-1281，非 aboutTo 前置）
 *          → QTableViewPrivate::updateSpanInsertedRows/…/updateSpanRemoved
 *          Columns（:978-1012）→ QSpanCollection::updateInsertedRows（:185）
 *          /updateRemovedRows（:310）平移/收缩。旧行为：裸视图 span 表
 *          只在 setSpan/clearSpans/XTableWidget 内部插删时维护——模型
 *          插删后合并格错位、删行残留失效坐标（本用例各断言均杀死旧行为）。
 */
XQ_TEST(XTableView, spanFollowsModelInsertRemove)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m1 = XAbstractItemModel_create();
    XAbstractItemModel* m2 = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m1 != NULL && m2 != NULL);
    XAbstractItemModel_setDimension(m1, 4, 3);
    XAbstractItemView_setModel_base(&tv->m_base, m1);

    /* 前置：区间原点 (1,1) 跨 2×2（行 1..2 / 列 1..2）。 */
    XTableView_setSpan(tv, 1, 1, 2, 2);
    XQ_EQ_I64(XTableView_rowSpan(tv, 1, 1), 2);

    /* ① 模型插行（rowsInserted 后置）→ 行轴整体平移。旧实现 span 表不动
     *    ⇒ rowSpan(1,1) 仍 2、rowSpan(2,1) 仍 1（前两条断言杀死旧行为）。 */
    XQ_REQUIRE(XAbstractItemModel_insertRows(m1, 0, 1));
    XQ_EQ_I64(XTableView_rowSpan(tv, 1, 1), 1);    /* 旧原点清空 */
    XQ_EQ_I64(XTableView_rowSpan(tv, 2, 1), 2);    /* 平移到行 2..3 */
    XQ_EQ_I64(XTableView_columnSpan(tv, 2, 1), 2); /* 列轴不受行插入影响 */

    /* ② 插在区间内部（底边 >= 插入位）⇒ 底边推进，区间 2..3 拉长为 2..5。 */
    XQ_REQUIRE(XAbstractItemModel_insertRows(m1, 3, 2));
    XQ_EQ_I64(XTableView_rowSpan(tv, 2, 1), 4);

    /* ③ 删行（rowsRemoved 后置）→ 区间收缩：2..5 删行 4..5 ⇒ 2..3。 */
    XQ_REQUIRE(XAbstractItemModel_removeRows(m1, 4, 2));
    XQ_EQ_I64(XTableView_rowSpan(tv, 2, 1), 2);

    /* ④ 列轴对称：插列 0 ⇒ 列 1..2 → 2..3；删列 2 ⇒ 收缩为列 2..2
     *    （行轴仍 2 跨、非 1×1 ⇒ 区间存活）。 */
    XQ_REQUIRE(XAbstractItemModel_insertColumns(m1, 0, 1));
    XQ_EQ_I64(XTableView_columnSpan(tv, 2, 2), 2);
    XQ_REQUIRE(XAbstractItemModel_removeColumns(m1, 2, 1));
    XQ_EQ_I64(XTableView_columnSpan(tv, 2, 2), 1);
    XQ_EQ_I64(XTableView_rowSpan(tv, 2, 2), 2);

    /* ⑤ 换模型 ⇒ 旧模型接线必须断开：再对 m1 插行不得再动 span 表
     *    （残留接线旧行为：区间被再次平移到行 3..4——本断言杀死）。 */
    XAbstractItemModel_setDimension(m2, 4, 3);
    XAbstractItemView_setModel_base(&tv->m_base, m2);
    XQ_REQUIRE(XAbstractItemModel_insertRows(m1, 0, 1));
    XQ_EQ_I64(XTableView_rowSpan(tv, 2, 2), 2); /* 未动（行 2..3） */
    /* (3,2) 是存活区间的**被覆盖格**：rowSpan 按包含查询回报同一区间高
     * （xtv_spanFind 原点/覆盖格均命中，对标 Qt spanAt；与本用例 ⑦ 的
     * rowSpan(4,1)==2 同一语义）——若区间真被残留接线平移到行 3..4，
     * 上一条 rowSpan(2,2) 已变 1（杀死点在那里）。 */
    XQ_EQ_I64(XTableView_rowSpan(tv, 3, 2), 2);

    /* ⑥ 新模型接线生效：对 m2 插行 ⇒ 区间平移到行 3..4。 */
    XQ_REQUIRE(XAbstractItemModel_insertRows(m2, 0, 1));
    XQ_EQ_I64(XTableView_rowSpan(tv, 3, 2), 2);
    XQ_EQ_I64(XTableView_rowSpan(tv, 2, 2), 1);

    /* ⑦ [双路维护闸] 派生宿主（XTableWidget）在自己插删入口已直接迁移
     *    span（P0-32，XTableWidget.c:2630/2659/2691/2736），信号路只挂
     *    裸视图——若误挂宿主，setDimension 发射的 rowsInserted(末位区间)
     *    会把覆盖末行的区间底边再推一格（双重平移，本断言杀死）。 */
    {
        XTableWidget* tw =
            XTableWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
        XQ_REQUIRE(tw != NULL);
        XTableWidget_setRowCount(tw, 4);
        XTableWidget_setColumnCount(tw, 3);
        XTableView_setSpan(&tw->m_base, 2, 1, 2, 1); /* 行 2..3（含末行） */
        XTableWidget_insertRow(tw, 0);
        /* 仅宿主直接迁移一次 → 行 3..4；双重平移会变行 3..5（跨度 3）。 */
        XQ_EQ_I64(XTableView_rowSpan(&tw->m_base, 3, 1), 2);
        XQ_EQ_I64(XTableView_rowSpan(&tw->m_base, 4, 1), 2);
        XQ_EQ_I64(XTableView_rowSpan(&tw->m_base, 5, 1), 1);
        XTableWidget_removeRow(tw, 0);
        XQ_EQ_I64(XTableView_rowSpan(&tw->m_base, 2, 1), 2);
        XClassDelete((XClass*)tw);
    }

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m1);
    XClassDelete((XClass*)m2);
}

/* ==================== 排序（P0-33 / P0-73） ==================== */

/** @brief sortingEnabled 四步 + sortByColumn 落指示器并排模型。
 *
 *  [P0-73] Qt setSortingEnabled（qtableview.cpp:2738-2758）：① 指示器显隐；
 *  ② 断旧动态接线；③ enable 时先按当前指示段 sortByColumn 再接
 *  sortIndicatorChanged；④ disable 时接 sectionPressed/Entered →
 *  selectColumn。
 *  [P0-33] Qt sortByColumn（:3375-3384）：header->setSortIndicator + 未使能或
 *  同段同序时立即 model->sort。 */
XQ_TEST(XTableView, sorting)
{
    XTableView* tv = XTableView_create(NULL, 0);
    /* [GAP-06] 标准模型承载排序（基类 sort 缺省 = 空操作，Qt 口径）。 */
    XAbstractItemModel* m = (XAbstractItemModel*)XStandardItemModel_create();
    XHeaderView* hh;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "b");
    XAbstractItemModel_setData_2(m, 1, 0, "c");
    XAbstractItemModel_setData_2(m, 2, 0, "a");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    hh = XTableView_horizontalHeader(tv);
    XQ_REQUIRE(hh != NULL);

    /* 缺省关闭：指示器不显示、无排序。 */
    XQ_CHECK(!XTableView_isSortingEnabled(tv));
    XQ_CHECK(!XHeaderView_isSortIndicatorShown(hh));

    /* 开启：第一步就点亮指示器；④ 排序开关状态可读。 */
    XTableView_setSortingEnabled(tv, true);
    XQ_CHECK(XTableView_isSortingEnabled(tv));
    XQ_CHECK(XHeaderView_isSortIndicatorShown(hh));

    /* sortByColumn：落表头指示器 + 立即排序（指示段变化后同段同序强制排）。 */
    XTableView_sortByColumn(tv, 0, 0);
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(hh), 0);
    XQ_EQ_I64(XHeaderView_sortIndicatorOrder(hh), 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "a");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "b");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "c");

    /* 真实信号链：setSortIndicator 是 sortIndicatorChanged 的发射点，
     * 开排序后接到排序虚槽 ⇒ 改序即排（降序）。 */
    XHeaderView_setSortIndicator(hh, 0, 1);
    XQ_EQ_I64(XHeaderView_sortIndicatorOrder(hh), 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "c");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "a");

    /* 关闭：指示器不显示；④ sectionPressed → selectColumn（当前列跟随）。 */
    XTableView_setSortingEnabled(tv, false);
    XQ_CHECK(!XTableView_isSortingEnabled(tv));
    XQ_CHECK(!XHeaderView_isSortIndicatorShown(hh));
    XHeaderView_sectionPressed_signal(hh, 1);
    XQ_EQ_I64(XAbstractItemView_currentColumn(&tv->m_base), 1);

    /* 反复开关不叠加槽：再开再关仍可观察同一状态（连接先断后接）。 */
    XTableView_setSortingEnabled(tv, true);
    XTableView_setSortingEnabled(tv, true);
    XTableView_setSortingEnabled(tv, false);
    XQ_CHECK(!XTableView_isSortingEnabled(tv));

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/** @brief 替换表头按 Qt 尾段重建排序接线（P0-73 剩余差异收口）。
 *
 *  Qt 6.8 `QTableView::setHorizontalHeader`（qtableview.cpp:1397-1398）
 *  在挂上新表头后调 `setSortingEnabled(d->sortingEnabled)`：新表头重新
 *  点亮指示器、按当前指示段立即排一次模型、接 sortIndicatorChanged；
 *  旧外部表头的动态接线必须已被断开（否则被解挂的表头仍能驱动排序）。
 *  关闭态替换则把 sectionPressed → selectColumn 接到新表头。 */
XQ_TEST(XTableView, headerSortingReconnect)
{
    XTableView* tv = XTableView_create(NULL, 0);
    /* [GAP-06] 标准模型承载排序（基类 sort 缺省 = 空操作）。 */
    XAbstractItemModel* m = (XAbstractItemModel*)XStandardItemModel_create();
    XHeaderView* ext;
    XHeaderView* fresh;
    XHeaderView* fresh2;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "b");
    XAbstractItemModel_setData_2(m, 1, 0, "c");
    XAbstractItemModel_setData_2(m, 2, 0, "a");
    XAbstractItemView_setModel_base(&tv->m_base, m);

    /* 先挂外部表头（内建表头随替换删除）；Qt 当前指示段 -1 ⇒ 开排序
     * 只点亮指示器、不重排。 */
    ext = XHeaderView_create(NULL, 0, 0);
    fresh = XHeaderView_create(NULL, 0, 0);
    fresh2 = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(ext != NULL && fresh != NULL && fresh2 != NULL);
    XTableView_setHorizontalHeader(tv, ext);
    XQ_CHECK(XTableView_horizontalHeader(tv) == ext);
    XTableView_setSortingEnabled(tv, true);
    XQ_CHECK(XHeaderView_isSortIndicatorShown(ext));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "b");

    /* NULL 解挂（本库扩展：不析构旧表头，ext 仍是视图子控件）：旧表头
     * 的动态接线必须已断开，之后在 ext 上发信号不得驱动排序。 */
    XTableView_setHorizontalHeader(tv, NULL);
    XQ_CHECK(XTableView_horizontalHeader(tv) == NULL);
    XHeaderView_setSortIndicator(ext, 0, 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "b");

    /* 挂新表头：尾段重建开启态（点亮指示器 + 按新表头当前指示段 -1
     * 立即排模型 ⇒ 自然序不变 + 接 sortIndicatorChanged）。 */
    XTableView_setHorizontalHeader(tv, fresh);
    XQ_CHECK(XTableView_horizontalHeader(tv) == fresh);
    XQ_CHECK(XTableView_isSortingEnabled(tv));
    XQ_CHECK(XHeaderView_isSortIndicatorShown(fresh));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "b");
    /* 新表头改序 ⇒ 经 sortIndicatorChanged 排模型（降序 c,b,a）。 */
    XHeaderView_setSortIndicator(fresh, 0, 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "c");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "a");

    /* 关闭态也替换表头：尾段按 Qt 把 sectionPressed → selectColumn
     * 接到新表头（fresh 被替换时随视图所有权删除，不再触碰）。 */
    XTableView_setSortingEnabled(tv, false);
    XTableView_setHorizontalHeader(tv, fresh2);
    XQ_CHECK(!XHeaderView_isSortIndicatorShown(fresh2));
    XHeaderView_sectionPressed_signal(fresh2, 1);
    XQ_EQ_I64(XAbstractItemView_currentColumn(&tv->m_base), 1);

    /* ext / fresh2 都是视图子控件，随视图析构；不可再手工 XClassDelete。 */
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== 排序监听（B5：sortByColumn 真排模型取证） ==================== */

static int g_tvLayoutAboutToBeChanged; /**< 模型 layoutAboutToBeChanged 计数。 */
static int g_tvLayoutChanged;          /**< 模型 layoutChanged 计数。 */
static int g_tvLayoutChangedHint;      /**< 最近一次 layoutChanged 的 hint。 */

/** @brief 模型 layoutAboutToBeChanged 监听槽（只计数）。 */
static void xqTv_layoutAboutSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_tvLayoutAboutToBeChanged;
}

/** @brief 模型 layoutChanged 监听槽（计数 + 记录 hint 载荷）。 */
static void xqTv_layoutChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_tvLayoutChanged;
    if (args) {
        int hint = 0;
        XVarList_args_1(args, int, hint_);
        hint = hint_;
        g_tvLayoutChangedHint = hint;
    }
}

/** @brief sortByColumn 缺省排序本体确实调了模型 sort（B5 取证）。
 *
 *  对齐依据：Qt sortByColumn 尾段 `d->model->sort(column, order)`
 *  （qtableview.cpp:3379-3384）；本库缺省虚槽 VXTableView_sortByColumn →
 *  XAbstractItemModel_sort（虚槽分派入口）→ 标准模型的排序覆写
 *  [GAP-06 2026-11-24：基类缺省已改空操作，模型挂 XStandardItemModel
 *  承载排序] 发射 layoutAboutToBeChanged + layoutChanged
 *  （VerticalSortHint）——计数即「模型 sort 被调」的直接观测。 */
XQ_TEST(XTableView, sortModelInvoked)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = (XAbstractItemModel*)XStandardItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "b");
    XAbstractItemModel_setData_2(m, 1, 0, "c");
    XAbstractItemModel_setData_2(m, 2, 0, "a");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XObject_connect((XObject*)m,
                      XSignal(XAbstractItemModel_layoutAboutToBeChanged_signal),
                      (XObject*)m, xqTv_layoutAboutSlot, XConnectionType_Direct);
    XObject_connect((XObject*)m,
                      XSignal(XAbstractItemModel_layoutChanged_signal),
                      (XObject*)m, xqTv_layoutChangedSlot, XConnectionType_Direct);

    /* 关排序（缺省）：sortByColumn 走「未使能 ⇒ 立即排序」分支。 */
    g_tvLayoutAboutToBeChanged = 0;
    g_tvLayoutChanged = 0;
    g_tvLayoutChangedHint = -1;
    XTableView_sortByColumn(tv, 0, 0);
    XQ_EQ_I64(g_tvLayoutAboutToBeChanged, 1); /* 模型 sort 前置信号 */
    XQ_EQ_I64(g_tvLayoutChanged, 1);          /* 模型 sort 被调 */
    XQ_EQ_I64(g_tvLayoutChangedHint, XLayoutChangeHint_VerticalSortHint);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "a");

    /* 无效列：模型 sort 早退（column >= m_cols），零信号。 */
    g_tvLayoutAboutToBeChanged = 0;
    g_tvLayoutChanged = 0;
    XTableView_sortByColumn(tv, 5, 0);
    XQ_EQ_I64(g_tvLayoutAboutToBeChanged, 0);
    XQ_EQ_I64(g_tvLayoutChanged, 0);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/** @brief setSortingEnabled(true) 启用即按**当前指示列**立即排序（B5）。
 *
 *  对齐 Qt setSortingEnabled 第三步（qtableview.cpp:2742-2749）：先按
 *  当前指示段 sortByColumn 再接线/置位（源注释原文「sortByColumn has
 *  to be called before we connect or set the sortingEnabled flag」）。
 *  此前指示器只点亮不排序。 */
XQ_TEST(XTableView, sortingEnableSortsImmediately)
{
    XTableView* tv = XTableView_create(NULL, 0);
    /* [GAP-06] 标准模型承载排序（基类 sort 缺省 = 空操作）。 */
    XAbstractItemModel* m = (XAbstractItemModel*)XStandardItemModel_create();
    XHeaderView* hh;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "b");
    XAbstractItemModel_setData_2(m, 1, 0, "c");
    XAbstractItemModel_setData_2(m, 2, 0, "a");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    hh = XTableView_horizontalHeader(tv);
    XQ_REQUIRE(hh != NULL);

    /* 关排序时先落指示器（indicator 变化不触发排序——未接线）。 */
    XHeaderView_setSortIndicator(hh, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "b"); /* 未排序 */

    /* 启用：立即按当前指示列（0，升序）排模型。 */
    XTableView_setSortingEnabled(tv, true);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "a");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "b");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 2, 0), "c");
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(hh), 0);

    /* 关闭：指示器仍随开关熄灭，但模型保持已排序态（Qt 同）。 */
    XTableView_setSortingEnabled(tv, false);
    XQ_CHECK(!XHeaderView_isSortIndicatorShown(hh));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "a");

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== 整行/整列选择（P0-74 / P0-75） ==================== */

/** @brief selectRow/selectColumn 以 Rows/Columns 命令展开整行/整列。
 *
 *  [P0-74/75 2026-11-12] 此前只写「当前格」；Qt 是
 *  `selectionModel->select(..., command | Rows/Columns)`
 *  （qtableview.cpp:3247-3263 → QTableViewPrivate::selectRow/selectColumn
 *  的 `selectionModel->select(QItemSelection(upper, lower), command | Rows)`）。 */
XQ_TEST(XTableView, selectRowColumn)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemSelectionModel* sm;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 3);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    sm = XAbstractItemView_selectionModel(&tv->m_base);
    XQ_REQUIRE(sm != NULL);

    /* selectRow(1)：当前格定到行 1，选区展开整行（3 格）。 */
    XTableView_selectRow(tv, 1);
    XQ_EQ_I64(XAbstractItemView_currentRow(&tv->m_base), 1);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 3);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 1));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 2));
    /* 其它行未受影响（整行展开不越界选；qtableview.cpp:3247-3251 的
     * QItemSelection(upper,lower) 只覆盖该行）。 */
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 2));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 2, 1));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 2, 2));
    /* selectedRows 视角：整行命令展开 ⇒ 该行可经 selectedRows 列举。 */
    XQ_EQ_I64(XItemSelectionModel_selectedRows(sm, 1, NULL, 0), 1);

    /* selectColumn(2)：整列选择清先再选（ClearAndSelect），仍是 3 格。 */
    XTableView_selectColumn(tv, 2);
    XQ_EQ_I64(XAbstractItemView_currentColumn(&tv->m_base), 2);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 3);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 2));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 2));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 2));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 1, 0)); /* 旧的整行已清 */

    /* 越界：早退不改变当前格/选区。 */
    XTableView_selectRow(tv, -1);
    XTableView_selectColumn(tv, -1);
    XQ_EQ_I64(XAbstractItemView_currentColumn(&tv->m_base), 2);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== 0 高行（B5：setRowHeight(row,0) 真出 0 高行） ==================== */

/** @brief setRowHeight(row,0) 全路径生效：查询/几何/命中/绘制。
 *
 *  对齐依据：Qt setRowHeight = verticalHeader->resizeSection
 *  （qtableview.cpp:2600-2604），只拒负值，0 高行合法（resizeSection 对
 *  0 原样存储，XHeaderView.c gap 155）。此前本库以 0 作"未覆写"哨兵，
 *  0 高行被吞成缺省高；哨兵已改 -1（xtv_ensureRowHeights 填 0xFF）。 */
XQ_TEST(XTableView, rowHeightZero)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XImage* img;
    XRect r;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);

    /* 查询层：0 是真覆写（0 高行），未覆写行回落缺省，负值拒收。 */
    XTableView_setRowHeight(tv, 0, 0);
    XQ_EQ_I64(XTableView_rowHeight(tv, 0), 0);
    XQ_EQ_I64(XTableView_rowHeight(tv, 1), 24);
    XQ_EQ_I64(XTableView_rowHeight(tv, 2), 24);
    XTableView_setRowHeight(tv, 2, -5);
    XQ_EQ_I64(XTableView_rowHeight(tv, 2), 24);

    /* 几何同源：0 高行 visualRect 为空高、后续行顶上（rowViewportPosition
     * 逐行累计，表头带 20px + 行 0 高 0 ⇒ 行 1 起点 20）。 */
    r = XTableView_visualRect(tv, 0, 0);
    XQ_CHECK(r.height == 0);
    XQ_EQ_I64(XTableView_rowViewportPosition(tv, 1), 20);
    XQ_EQ_I64(XTableView_rowViewportPosition(tv, 2), 44);

    /* 命中同源：0 高行不占命中空间（rowAt 互逆）——表头带下沿即行 1。 */
    XQ_EQ_I64(XTableView_rowAt(tv, 19), -1); /* 表头带内 */
    XQ_EQ_I64(XTableView_rowAt(tv, 20), 1);
    XQ_EQ_I64(XTableView_rowAt(tv, 44), 2);

    /* 绘制同源：整行选择行 1，高亮填充顶到表头带下沿（行 0 画 0 高）。 */
    XWidget_resize((XWidget*)tv, 300, 200);
    XTableView_selectRow(tv, 1);
    img = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(img != NULL);
    XQ_EQ_I64(XImage_pixel(img, 5, 30), 0xFF308CC6u); /* 行 1 [20,44) 高亮 */
    XQ_CHECK(XImage_pixel(img, 5, 60) != 0xFF308CC6u); /* 行 2 未选中 */
    XClassDelete((XClass*)img);

    /* 恢复非 0 高：行 0 回到 h（h 取表头 min + 9，避开字体派生的
     * minimumSectionSize 钳制）⇒ 行 1 起点 = 20 + h。 */
    {
        int h = XHeaderView_minimumSectionSize(
                    XTableView_verticalHeader(tv)) + 9;
        XTableView_setRowHeight(tv, 0, h);
        XQ_EQ_I64(XTableView_rowHeight(tv, 0), h);
        XQ_EQ_I64(XTableView_rowViewportPosition(tv, 1), 20 + h);
        img = XWidget_grab((XWidget*)tv);
        XQ_REQUIRE(img != NULL);
        XQ_CHECK(XImage_pixel(img, 5, 30) != 0xFF308CC6u); /* 行 0 回填占位 */
        XQ_CHECK(XImage_pixel(img, 5, 30 + h) == 0xFF308CC6u); /* 行 1 */
        XClassDelete((XClass*)img);
    }

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== 滚动内容高随逐行行高（B5） ==================== */

/** @brief 垂直滚动条 maximum 随逐行行高/0 高行重算（内容高同源锁）。
 *
 *  背景：[Qt 对齐 2026-11-18] xtv_updateScrollRanges 由「全局 m_rowHeight
 *  累加」改为逐行 XTableView_rowHeight（XTableView.c:1268-1272），否则
 *  setRowHeight 覆写与 0 高行的内容高与 rowAt/visualRect 几何两套口径。
 *  Qt 侧同源：QTableView 的内容高 = verticalHeader->length()
 *  （各段尺寸累计，隐藏段 0；qtableview.cpp:1597/1642 的 rowh 逐行取
 *  rowHeight）。本用例用小视口把 vMax 顶出 0，逐档验证该公式。 */
XQ_TEST(XTableView, scrollRangeFollowsRowHeight)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XScrollBar* vsb;
    XImage* img;
    int h;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    vsb = XAbstractScrollArea_verticalScrollBar(
        (const XAbstractScrollArea*)&tv->m_base);
    XQ_REQUIRE(vsb != NULL);
    /* 视口 40px：内容 20(表头带) + 3×24 = 92 ⇒ vMax = 52。 */
    XWidget_resize((XWidget*)tv, 300, 40);
    img = XWidget_grab((XWidget*)tv); /* 绘制入口即重算范围 */
    XQ_REQUIRE(img != NULL);
    XClassDelete((XClass*)img);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 92 - 40);

    /* 0 高行：内容 20 + 0 + 24 + 24 = 68 ⇒ vMax = 28。 */
    XTableView_setRowHeight(tv, 0, 0);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 68 - 40);

    /* 逐行覆写（高于表头 min，避开字体派生钳制）：
     * 内容 = 20 + 0 + h + 24 ⇒ vMax = (20 + h + 24) - 40。 */
    h = XHeaderView_minimumSectionSize(XTableView_verticalHeader(tv)) + 9;
    XTableView_setRowHeight(tv, 1, h);
    XQ_EQ_I64(XScrollBar_maximum(vsb), (20 + h + 24) - 40);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== gridStyle 全 7 值（B5：Qt::PenStyle 值域） ==================== */

/** @brief gridStyle 七值往返、越界拒收、showGrid 联动与按笔型绘制。
 *
 *  对齐依据：Qt QTableView::gridStyle 值域 = Qt::PenStyle 全 7 值
 *  （NoPen/Solid/Dash/Dot/DashDot/DashDotDot/CustomDash，qtableview.h
 *  Q_PROPERTY gridStyle）；绘制端按笔型画线（XPainterPenStyle 数值逐一
 *  相同，节距表见 XPainter.c painterDashPattern：Dash{4,2}/Dot{1,2}）。
 *  showGrid 与 gridStyle 的联动是本库既有登记差异（Qt 两者独立）。 */
XQ_TEST(XTableView, gridStylePenStyles)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XImage* imgSolid;
    XImage* imgDash;
    XImage* imgDot;
    int style;
    int solidInk = 0;
    int dashInk = 0;
    int dotInk = 0;
    int y;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 2, 2); /* 空格：只有网格墨迹 */
    XAbstractItemView_setModel_base(&tv->m_base, m);

    /* 七值往返 + 联动镜像位（showGrid == gridStyle != NoPen）。 */
    for (style = XTABLEVIEW_GRID_NO; style <= XTABLEVIEW_GRID_CUSTOMDASH;
         ++style) {
        XTableView_setGridStyle(tv, style);
        XQ_EQ_I64(XTableView_gridStyle(tv), style);
        XQ_EQ_I64(XTableView_showGrid(tv), style != XTABLEVIEW_GRID_NO);
    }
    /* 越界拒收（7 与 -1 均在 Qt::PenStyle 值域外）。 */
    XTableView_setGridStyle(tv, 7);
    XQ_EQ_I64(XTableView_gridStyle(tv), XTABLEVIEW_GRID_CUSTOMDASH);
    XTableView_setGridStyle(tv, -1);
    XQ_EQ_I64(XTableView_gridStyle(tv), XTABLEVIEW_GRID_CUSTOMDASH);
    /* showGrid 开关联动（既有口径）：关→NoPen，开→无风格回落实线。 */
    XTableView_setShowGrid(tv, false);
    XQ_EQ_I64(XTableView_gridStyle(tv), XTABLEVIEW_GRID_NO);
    XTableView_setShowGrid(tv, true);
    XQ_EQ_I64(XTableView_gridStyle(tv), XTABLEVIEW_GRID_SOLID);

    /* 按笔型画线：同一列网格线在 Solid/Dash/Dot 三态下墨迹数**严格递减**。
     * 节距表在 XPainter.c:5843-5858（Dash {4,2}、Dot {1,2}，单位=笔宽 1px）；
     * 实际计数还含横向网格线端点（y=43/67 与竖线末端同位）等边角像素，
     * 故**不等于**「每行 span × 4/6、1/3」的解析值。本机实测（gdb 于下方
     * XQ_EQ_I64(solidInk,48) 行取值）：solid=48、dash=42、dot=32，三个数都
     * 远高于解析值 32/16——说明横竖两种网格线在该列上的墨迹有重叠，
     * 断言因此只锁序关系与实线上界，不锁虚线节距的绝对值。
     * [复核修正 2026-11-18] 原注释写「每行 16/8」（实测不符）且 Solid 只设
     * 风格不 grab（对照未兑现），现补 Solid 对照 grab 与精确上界断言。 */
    XWidget_resize((XWidget*)tv, 300, 120);
    XTableView_setGridStyle(tv, XTABLEVIEW_GRID_SOLID);
    imgSolid = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(imgSolid != NULL);
    XTableView_setGridStyle(tv, XTABLEVIEW_GRID_DASH);
    imgDash = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(imgDash != NULL);
    XTableView_setGridStyle(tv, XTABLEVIEW_GRID_DOT);
    imgDot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(imgDot != NULL);
    /* 列 0 竖线 x=99（缺省列宽 100），数据区 y=[20,68)。 */
    for (y = 20; y < 68; ++y) {
        if (XImage_pixel(imgSolid, 99, y) == 0xFFDDDDDDu) ++solidInk;
        if (XImage_pixel(imgDash, 99, y) == 0xFFDDDDDDu) ++dashInk;
        if (XImage_pixel(imgDot, 99, y) == 0xFFDDDDDDu) ++dotInk;
    }
    XQ_EQ_I64(solidInk, 48);   /* 实线=竖线全长（2 行 × 24px）＝上界 */
    XQ_CHECK(solidInk > dashInk); /* Dash 非实线 */
    XQ_CHECK(dashInk > dotInk);   /* Dash 墨迹多于 Dot（4/2 节距 vs 1/2） */
    XQ_CHECK(dotInk > 0);         /* Dot 非空线（点线真的有点） */
    XClassDelete((XClass*)imgSolid);
    XClassDelete((XClass*)imgDash);
    XClassDelete((XClass*)imgDot);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== Tab 键导航缺省（[B23 2026-11-20]） ==================== */

/** @brief 键事件注入（同 XAbstractItemViewAlignTest.c 的
 *         xqAiv_pressKeyAccept 口径；返回事件接受态）。 */
static bool xqTv_pressKeyAccept(XAbstractItemView* v, int key,
                                XKeyboardModifiers mods)
{
    XKeyEvent ke;
    if (!v) return false;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, key, mods);
    XWidget_keyPressEvent_base((XWidget*)v, (XEvent*)&ke);
    return XEvent_isAccepted((XEvent*)&ke);
}

/** @brief 缺省 tabKeyNavigation=**true** 与表格内逐格导航（B23）。
 *  @details 真值依据（Qt 6.8.3 原文 + 本机 Qt 6.8.0 offscreen 探针）：
 *           - QTableViewPrivate::init 构造置 `tabKeyNavigation = true;`
 *             （qtableview.cpp:591）；基类缺省 false
 *             （qabstractitemview.cpp:64）⇒ 表格类构造必须显式置真；
 *           - 探针（g++ + pkg-config Qt6Widgets）：QTableView=1、
 *             QTableWidget=1、QTreeView=0、QTreeWidget=0、QListView=0
 *             —— 只有表格族（含派生 QTableWidget）为 true，树/列表
 *             保持基类缺省（qtreeview.cpp/qtreewidget.cpp/qlistview.cpp
 *             全文无该键）；
 *           - 逐格口径复用 B22 探针真值（XAbstractItemViewAlignTest.c
 *             tabKeyNavigationReachableInDerivedViews）：3×2 表 Tab 沿
 *             行主序前进 (0,0)→(0,1)→(1,0)…，末格 (2,1) 回绕首格 (0,0)，
 *             首格 Backtab 回绕末格 (2,1)。
 *           本框架对齐：XTableView_init 置真；派生 XTableWidget 经
 *           init 链同缺省（Qt 同构：QTableWidget 继承 QTableView）。
 *           显式 setTabKeyNavigation(false) 回落基类口径：Tab **不改
 *           当前格**（事件接受态不锁——基类对该键不 ignore，事件保持
 *           缺省接受态，XAbstractItemView.c:3988-4003 注释有据）。 */
XQ_TEST(XTableView, tabKeyNavigationDefaults)
{
    XWidget* window = XWidget_create(NULL, 0);
    XTableView* tv;
    XTableWidget* tw;
    XAbstractItemModel* m;
    XQ_REQUIRE(window != NULL);

    /* ---- ① 裸 XTableView：构造即 true（qtableview.cpp:591）。 ---- */
    tv = XTableView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);
    XQ_CHECK(XAbstractItemView_tabKeyNavigation(&tv->m_base));
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_show(window);
    XWidget_show((XWidget*)tv);

    /* ---- ② 缺省（true）下 Tab/Backtab 逐格导航（B22 探针真值）。 ---- */
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 0);
    XQ_CHECK(xqTv_pressKeyAccept(&tv->m_base, XKey_Tab,
                                 XKeyboardModifier_NoModifier));
    XQ_EQ_I64(XAbstractItemView_currentRow(&tv->m_base), 0);
    XQ_EQ_I64(XAbstractItemView_currentColumn(&tv->m_base), 1);
    xqTv_pressKeyAccept(&tv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XAbstractItemView_currentRow(&tv->m_base), 1);
    XQ_EQ_I64(XAbstractItemView_currentColumn(&tv->m_base), 0);
    xqTv_pressKeyAccept(&tv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XAbstractItemView_currentRow(&tv->m_base), 1);
    XQ_EQ_I64(XAbstractItemView_currentColumn(&tv->m_base), 1);
    xqTv_pressKeyAccept(&tv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XAbstractItemView_currentRow(&tv->m_base), 2);
    XQ_EQ_I64(XAbstractItemView_currentColumn(&tv->m_base), 0);
    xqTv_pressKeyAccept(&tv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XAbstractItemView_currentRow(&tv->m_base), 2);
    XQ_EQ_I64(XAbstractItemView_currentColumn(&tv->m_base), 1);
    /* 末格回绕首格（B22 探针真值）。 */
    xqTv_pressKeyAccept(&tv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XAbstractItemView_currentRow(&tv->m_base), 0);
    XQ_EQ_I64(XAbstractItemView_currentColumn(&tv->m_base), 0);
    /* 首格 Backtab 回绕末格（B22 探针真值）。 */
    XQ_CHECK(xqTv_pressKeyAccept(&tv->m_base, XKey_Backtab,
                                 XKeyboardModifier_NoModifier));
    XQ_EQ_I64(XAbstractItemView_currentRow(&tv->m_base), 2);
    XQ_EQ_I64(XAbstractItemView_currentColumn(&tv->m_base), 1);

    /* ---- ③ 显式回落 false：Tab 不改当前格。 ---- */
    XAbstractItemView_setTabKeyNavigation(&tv->m_base, false);
    XQ_CHECK(!XAbstractItemView_tabKeyNavigation(&tv->m_base));
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 0);
    xqTv_pressKeyAccept(&tv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XAbstractItemView_currentRow(&tv->m_base), 0);
    XQ_EQ_I64(XAbstractItemView_currentColumn(&tv->m_base), 0);
    xqTv_pressKeyAccept(&tv->m_base, XKey_Backtab,
                        XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XAbstractItemView_currentRow(&tv->m_base), 0);
    XQ_EQ_I64(XAbstractItemView_currentColumn(&tv->m_base), 0);

    XClassDelete((XClass*)window);
    XClassDelete((XClass*)m);

    /* ---- ④ 派生 XTableWidget 经 init 链继承缺省 true（Qt 同构：
     *         QTableWidget 继承 QTableView；qtablewidget.cpp 全文无该
     *         键；探针 QTableWidget=1）。 ---- */
    window = XWidget_create(NULL, 0);
    XQ_REQUIRE(window != NULL);
    tw = XTableWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    XQ_REQUIRE(tw != NULL);
    XQ_CHECK(XAbstractItemView_tabKeyNavigation(&tw->m_base.m_base));
    XClassDelete((XClass*)window);
}

/* ==================== resizeColumnToContents 表头文本参与取最大（K-61 / 2026-11-22） ==================== */

/**
 * @brief resizeColumnToContents 必须把表头文本宽纳入每列取最大（对齐 Qt
 *        6.8 qtableview.cpp:3344-3350）。
 * @details Qt 原文：`int content = sizeHintForColumn(column); int header =
 *          horizontalHeader->sectionSizeHint(column); resizeSection(column,
 *          qMax(content, header))`。本机 Qt 6.8.3 offscreen 探针实测：单元格
 *        文本 "A"⇒sizeHintForColumn=16，而表头长文本⇒sectionSizeHint=273，
 *        resizeColumnToContents 后 columnWidth=273（=qMax，不再是 16+边距）。
 *        本框架 XHeaderView_sectionSizeHint（XHeaderView.c:3478-3513，对标
 *        qheaderview.cpp:527-541）已把表头文本经样式 CT_HeaderSection 测算
 *        （含排序指示器/边距/[min,max] 钳制）。本例构造「短单元格文本 +
 *        长表头文本」，断言列宽跟随表头 hint 而非单元格文本宽。
 * @note   X 侧 CT_HeaderSection 测宽对含换行符的表头文本曾是「全串按码点
 *        计一行宽」（登记为表头测算层的既有差异）；〔L5071 2026-12-01〕
 *        已对齐 Qt「取最大行宽」口径（XCommonStyle.c 按 \n 分行取最宽行），
 *        本例仍用单行长表头专注验证「表头参与取最大」；\n 语义另见
 *        resizeColumnMultilineHeaderTakesMaxLine 用例。
 */
XQ_TEST(XTableView, resizeColumnIncludesHeaderText)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XHeaderView* hh;
    XFont font;
    int cellOnly;
    int headerHint;
    int finalWidth;
    XQ_REQUIRE(tv != NULL && model != NULL);

    XWidget_resize((XWidget*)tv, 480, 240);
    XAbstractItemModel_setDimension(model, 3, 2);
    /* 单元格文本极短（"A"/"B"/"C"），委托 SizeHint 为 0=无意见 ⇒
     * content 侧只剩文本宽，远小于表头文本宽。 */
    XAbstractItemModel_setData_2(model, 0, 0, "A");
    XAbstractItemModel_setData_2(model, 1, 0, "B");
    XAbstractItemModel_setData_2(model, 2, 0, "C");
    /* 表头文本极长（对标探针的 "This is a very long header label..."）。 */
    XAbstractItemModel_setHeaderData_2(
        model, 0, 0,
        "This is a very long header label for column zero");
    XAbstractItemModel_setHeaderData_2(model, 1, 0, "H1");

    /* 走 XTableView_setModel 覆写：模型下发双表头 + 段数同步，使
     * XHeaderView_sectionSizeHint 有数据源（无模型时返回 -1）。 */
    XAbstractItemView_setModel_base(&tv->m_base, model);
    hh = XTableView_horizontalHeader(tv);
    XQ_REQUIRE(hh != NULL);
    XQ_EQ_I64(XHeaderView_count(hh), 2);

    /* 单元格文本宽 + 两侧边距（XTV_CONTENT_HMARGIN=4）作为 content 侧基线，
     * 用于对照：表头宽必须明显大于它。 */
    font = XWidget_font((const XWidget*)tv);
    cellOnly = XPainter_textWidth(&font, "A") + 2 * 4;
    XClassDeinit((XClass*)&font);
    headerHint = XHeaderView_sectionSizeHint(hh, 0);
    XQ_CHECK_MSG(headerHint > cellOnly,
                 "表头 hint(%d) 应明显大于单元格文本宽+边距(%d)，否则本例失去区分力",
                 headerHint, cellOnly);

    XTableView_resizeColumnToContents(tv, 0);
    finalWidth = XTableView_columnWidth(tv, 0);
    /* Qt qMax(content, header)：结果须等于/超过表头 hint；表头 hint 更大
     * 时列宽由它决定（探针里 finalWidth==headerHint==273）。 */
    XQ_CHECK_MSG(finalWidth >= headerHint,
                 "finalWidth(%d) 必须 >= 表头 sectionSizeHint(%d)",
                 finalWidth, headerHint);
    XQ_CHECK_MSG(finalWidth > cellOnly,
                 "finalWidth(%d) 应跟随长表头而非短单元格内容(%d)",
                 finalWidth, cellOnly);

    /* 对照列 1：表头 "H1" 很短、该列无单元格文本 ⇒ 列宽取表头短 hint
     * （经最小段尺寸钳制），不受列 0 长表头污染（逐列独立取最大）。 */
    XTableView_resizeColumnToContents(tv, 1);
    XQ_CHECK_MSG(XTableView_columnWidth(tv, 1) < headerHint,
                 "短表头列宽(%d) 应远小于长表头列(%d) 的 hint(%d)",
                 XTableView_columnWidth(tv, 1), headerHint, headerHint);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== [TABLESPAN 2026-12-10] 表头手柄双击 → resize*ToContents ==================== */

/**
 * @brief sectionHandleDoubleClicked 必须落到 resize*ToContents（双侧接线）。
 * @details Qt 依据：setHorizontalHeader 的 horHeaderConnections 里
 *          `sectionHandleDoubleClicked → QTableView::resizeColumnToContents`
 *          （qtableview.cpp:1392-1393），setVerticalHeader 的
 *          verHeaderConnections 里 `sectionHandleDoubleClicked →
 *          resizeRowToContents`（:1434-1435）——双击分隔手柄即按内容
 *          自适应该列/该行。旧行为：信号有发射源（XHeaderView.c:980）
 *          但视图无消费端，双击无效果（各断言均杀死旧行为）。
 * @note 解挂侧：setHorizontalHeader(NULL) 后旧表头再发信号不得驱动视图
 *       （Qt horHeaderConnections 整体 disconnect，qtableview.cpp:1369-1371；
 *       传 NULL 解挂是本库扩展、登记为有意分歧，见 XTableView.h）。
 */
XQ_TEST(XTableView, headerHandleDoubleClickResizesToContents)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XHeaderView* hh;
    XHeaderView* vh;
    XFont font;
    int textW;
    int w0;
    XQ_REQUIRE(tv != NULL && model != NULL);
    XWidget_resize((XWidget*)tv, 480, 240);
    XAbstractItemModel_setDimension(model, 2, 2);
    XAbstractItemModel_setData_2(model, 0, 0, "AAAAAAAAAAAAAAAAAAAA");
    XAbstractItemModel_setData_2(model, 1, 0, "BBBBBBBBBBBBBBBBBBBB");
    XAbstractItemView_setModel_base(&tv->m_base, model);
    hh = XTableView_horizontalHeader(tv);
    vh = XTableView_verticalHeader(tv);
    XQ_REQUIRE(hh != NULL && vh != NULL);

    /* ① 水平：压窄列 0 后双击列 0 手柄 ⇒ resizeColumnToContents。
     *    旧行为无消费端 ⇒ 列宽保持压窄值（本断言杀死旧行为）。 */
    XTableView_setColumnWidth(tv, 0, 40);
    w0 = XTableView_columnWidth(tv, 0); /* resizeSection 钳制后的实宽 */
    font = XWidget_font((const XWidget*)tv);
    textW = XPainter_textWidth(&font, "AAAAAAAAAAAAAAAAAAAA");
    XClassDeinit((XClass*)&font);
    XQ_REQUIRE(textW + 8 > w0); /* 内容宽必须大于压窄列，否则失去区分力 */
    XHeaderView_sectionHandleDoubleClicked_signal(hh, 0);
    XQ_CHECK_MSG(XTableView_columnWidth(tv, 0) >= textW,
                 "双击列 0 手柄后列宽(%d) 应 >= 单元格文本宽(%d)",
                 XTableView_columnWidth(tv, 0), textW);

    /* ② 垂直：窄列 + 长文本（wordWrap 缺省 true）；双击行 0 手柄 ⇒
     *    resizeRowToContents。
     *    [TABLEVIEW2 2026-12-10 前提订正] rowHeight 查询路径现恒返回段
     *    缺省高（Qt qtableview.cpp:2611-2615），换行文本被裁剪、不自动
     *    长高；未覆写行直接读 h0 恒为 24。先压一档手工行高（setRowHeight
     *    写覆写表；24 经 resizeSection 钳到表头最小段宽，读回 h0 为实值），
     *    双击后 resizeRowToContents 必须把手工覆写顶回换行内容高（与表头
     *    sectionSizeHint 取最大、恒写覆写）——信号无消费端（旧行为）时
     *    覆写原值不动，断言照红。 */
    XTableView_setColumnWidth(tv, 0, 60);
    {
        int h0;
        XTableView_setRowHeight(tv, 0, 24);
        h0 = XTableView_rowHeight(tv, 0);
        XHeaderView_sectionHandleDoubleClicked_signal(vh, 0);
        XQ_CHECK_MSG(XTableView_rowHeight(tv, 0) > h0,
                     "双击行 0 手柄后行高(%d) 应大于压窄前(%d)",
                     XTableView_rowHeight(tv, 0), h0);
    }

    /* ③ 解挂后旧表头再发信号 ⇒ 不再驱动视图（断开侧锁）。 */
    XTableView_setHorizontalHeader(tv, NULL);
    XTableView_setColumnWidth(tv, 0, 40);
    w0 = XTableView_columnWidth(tv, 0);
    XHeaderView_sectionHandleDoubleClicked_signal(hh, 0);
    XQ_EQ_I64(XTableView_columnWidth(tv, 0), w0);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== cornerButtonEnabled 读子件生效态（L5055 / 2026-12-01） ==================== */

/**
 * @brief isCornerButtonEnabled 必须回读角按钮子件的生效态（对齐 Qt 6.8.3
 *        qtableview.cpp:2858-2861 `return d->cornerWidget->isEnabled()`）。
 * @details Qt 的 getter 不读存储位：QWidget::isEnabled() 只观察 WA_Disabled，
 *          而 setEnabled 在视图上置位后经 setEnabled_helper 沿父子树把
 *          WA_Disabled 传播给全部子件 ⇒ 视图禁用时 cornerWidget 也禁用，
 *          读子件即得 false。X 侧同构：XTableView_setEnabled →
 *          XWidget_propagateEnabled（XWidget.c:1962-2010）把
 *          XWidgetAttribute_Disabled 写进 m_cornerBtn ⇒
 *          XWidget_isEnabled(m_cornerBtn)==false。旧实现回读存储位
 *          m_cornerButton，视图整体禁用时仍返回 true（与 Qt 偏差）。
 *          缺省值矩阵断言（XTableView.defaults 与
 *          xgui_demo_apitest_views.c:3037/:3087）不受影响：setter 本就
 *          同步子件（XTableView.c:2483-2484），两处值不变。
 */
XQ_TEST(XTableView, cornerButtonEnabledFollowsViewEnabled)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XQ_REQUIRE(tv != NULL);

    XQ_CHECK(XTableView_isCornerButtonEnabled(tv));
    /* 视图整树禁用 ⇒ 角按钮子件被传播禁用 ⇒ getter 必须跟落 false。 */
    XWidget_setEnabled((XWidget*)tv, false);
    XQ_CHECK_MSG(!XTableView_isCornerButtonEnabled(tv),
                 "视图禁用后 isCornerButtonEnabled 应为 false（Qt 读子件"
                 " isEnabled，沿父链并入视图启用态）");
    /* 恢复视图 ⇒ 传播重新启用 ⇒ getter 回 true。 */
    XWidget_setEnabled((XWidget*)tv, true);
    XQ_CHECK_MSG(XTableView_isCornerButtonEnabled(tv),
                 "视图恢复启用后 isCornerButtonEnabled 应回 true");

    /* 开关位口径不变：setCornerButtonEnabled 往返仍生效（子件同步）。 */
    XTableView_setCornerButtonEnabled(tv, false);
    XQ_CHECK(!XTableView_isCornerButtonEnabled(tv));
    XTableView_setCornerButtonEnabled(tv, true);
    XQ_CHECK(XTableView_isCornerButtonEnabled(tv));

    XClassDelete((XClass*)tv);
}

/* ==================== resizeColumnToContents 表头含 \n 取最大行宽（L5071 / 2026-12-01） ==================== */

/**
 * @brief 表头文本含 \n 时列宽取「最宽行」而非全串累加（对齐 Qt 6.8.3
 *        qcommonstyle.cpp:4995 `headerOpt->fontMetrics.size(0, text)`）。
 * @details QFontMetrics::size(0, text)（TextFlags=0）按文档明写把换行符
 *          当换行处理（qfontmetrics.cpp:744/:791 "Newline characters are
 *          processed as linebreaks"）⇒ 返回宽度 = 最大行宽。X 侧
 *          CT_HeaderSection 测算（XCommonStyle.c）旧口径整串按码点累加
 *          （\n 计 1 单位、两行相加）⇒ 含 \n 的表头比 Qt 显著偏宽。
 *          判据用差分构造：hint("AAA") 对 hint("AAA\nA")——
 *          · 最大行宽口径：max(3,1)=3 单位 == hint("AAA")（相等）；
 *          · 全串累加口径：3+1=4 单位 > hint("AAA")（偏宽 ⇒ 红）。
 *          两值同字体同边距同钳制，差异只来自 \n 语义，A/B 干净。
 */
XQ_TEST(XTableView, resizeColumnMultilineHeaderTakesMaxLine)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XHeaderView* hh;
    int hintSingle;
    int hintMultiline;
    int finalWidth;
    XQ_REQUIRE(tv != NULL && model != NULL);

    XWidget_resize((XWidget*)tv, 480, 240);
    XAbstractItemModel_setDimension(model, 2, 1);
    /* 单元格文本极短，content 侧必然小于表头侧（同 K-61 例的前提）。 */
    XAbstractItemModel_setData_2(model, 0, 0, "A");
    XAbstractItemModel_setData_2(model, 1, 0, "A");

    XAbstractItemView_setModel_base(&tv->m_base, model);
    hh = XTableView_horizontalHeader(tv);
    XQ_REQUIRE(hh != NULL);

    XAbstractItemModel_setHeaderData_2(model, 0, 0, "AAA");
    hintSingle = XHeaderView_sectionSizeHint(hh, 0);
    XQ_REQUIRE(hintSingle > 0);
    XAbstractItemModel_setHeaderData_2(model, 0, 0, "AAA\nA");
    hintMultiline = XHeaderView_sectionSizeHint(hh, 0);
    XQ_REQUIRE(hintMultiline > 0);

    /* 最大行宽口径：宽侧不得因换行符变大（height 侧维持单行行高口径，
     * 两例同字体 ⇒ 全值相等）。 */
    XQ_CHECK_MSG(hintMultiline == hintSingle,
                 "含 \\n 表头 hint(%d) 必须等于最宽行单行 hint(%d)"
                 "（Qt size(0,text) 换行=取最大行宽）",
                 hintMultiline, hintSingle);

    /* resizeColumnToContents 入口实测：表头侧主导时列宽 = 表头 hint，
     * 不得把第二行 "A" 累加进宽。 */
    XTableView_resizeColumnToContents(tv, 0);
    finalWidth = XTableView_columnWidth(tv, 0);
    XQ_CHECK_MSG(finalWidth <= hintMultiline,
                 "入口列宽(%d) 不得超过含 \\n 表头最宽行 hint(%d)",
                 finalWidth, hintMultiline);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== QTableView::doItemsLayout 覆写（2026-11-22） ==================== */

/**
 * @brief doItemsLayout 后滚动范围与内容尺寸同步（对齐 QTableView::doItemsLayout
 *        + 本库「几何即时维护」落点）。
 * @details Qt 原文（qtableview.cpp:1307-1313）：
 *          `void QTableView::doItemsLayout() { Q_D(QTableView);
 *           QAbstractItemView::doItemsLayout();
 *           if (!d->verticalHeader->updatesEnabled())
 *               d->verticalHeader->setUpdatesEnabled(true); }`
 *          基类 doItemsLayout（qabstractitemview.cpp:1258-1264）先执行
 *          `updateGeometries()`——QTableView::updateGeometries
 *          （qtableview.cpp:2276-2340）按表头段长重算滚动条范围。本库
 *          表头是隐藏子件（不自绘、无 updatesEnabled 位），派生视图的
 *          等价几何事实 = 滚动条最大值按当前逐行行高/逐列列宽重算
 *          （XTableView.c 的 VXTableView_doItemsLayout →
 *          xtv_updateScrollRanges）。旧实现无覆写 ⇒ 基类只做一次全量
 *          update，模型维度变化后滚动范围滞留旧值。
 * @note   夹具：2 行 4 列、视口 120×50。列宽取表头缺省段宽 100、行高
 *         缺省 24 ⇒ 内容 400×68，hMax=280、vMax=18；维度改为 4 行 5 列
 *         （第 5 列无表头段，回落视图缺省列宽）后只断言「范围 == 逐列
 *         列宽和 / 逐行行高和 − 视口」，避免把段数同步策略写死进本锁。
 */
XQ_TEST(XTableView, doItemsLayoutSyncsScrollRanges)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XScrollBar* hsb;
    XScrollBar* vsb;
    int i;
    int contentW;
    int contentH;
    XQ_REQUIRE(tv != NULL && model != NULL);

    XAbstractItemModel_setDimension(model, 2, 4);
    XAbstractItemView_setModel_base(&tv->m_base, model);
    XWidget_resize((XWidget*)tv, 120, 50);
    hsb = XAbstractScrollArea_horizontalScrollBar(
        (XAbstractScrollArea*)tv);
    vsb = XAbstractScrollArea_verticalScrollBar(
        (XAbstractScrollArea*)tv);
    XQ_REQUIRE(hsb != NULL && vsb != NULL);

    /* 布局入口建立基线：内容 4×100 × (20 + 2×24) ⇒ 范围 280 / 18。 */
    XAbstractItemView_doItemsLayout(&tv->m_base);
    XQ_EQ_I64(XScrollBar_maximum(hsb), 400 - 120);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 68 - 50);

    /* 只改模型维度（结构信号只置脏自动行高，不重算滚动范围）⇒ 范围保持
     * 旧值，证明下方断言确实由 doItemsLayout 覆写驱动。 */
    XAbstractItemModel_setDimension(model, 4, 5);
    XQ_EQ_I64(XScrollBar_maximum(hsb), 400 - 120);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 68 - 50);

    /* doItemsLayout ⇒ 滚动范围与内容尺寸同步。期望值按公共几何查询
     * 逐列/逐行累加（本锁只锁「范围 == 内容 − 视口」这条关系）。 */
    XAbstractItemView_doItemsLayout(&tv->m_base);
    contentW = XTableView_verticalHeaderWidth(tv);
    for (i = 0; i < 5; ++i)
        contentW += XTableView_columnWidth(tv, i);
    contentH = 20; /* 顶部内嵌表头带（与 geometry 用例同口径）。 */
    for (i = 0; i < 4; ++i)
        contentH += XTableView_rowHeight(tv, i);
    XQ_EQ_I64(XScrollBar_maximum(hsb), contentW - 120);
    XQ_EQ_I64(XScrollBar_maximum(vsb), contentH - 50);
    /* 两轴都必须真的变化（防止「范围未重算但恰好等于旧值」的假绿）。 */
    XQ_CHECK(XScrollBar_maximum(hsb) > 400 - 120);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 116 - 50);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== QTableView::visualRect 网格内缩（2026-11-22） ==================== */

/**
 * @brief showGrid=true 时 visualRect 宽高各少 1；false 时等于整格。
 * @details Qt 原文（qtableview.cpp:2872-2895 尾段）：
 *          `const int i = showGrid() ? 1 : 0;
 *           return QRect(colp, rowp, colw - i, rowh - i);`
 *          ——网格线独占 1px。0 尺寸格本库下限钳 0（Qt QRect 原式为 -1，
 *          属空矩形表达差异；登记为有界差异）。
 */
XQ_TEST(XTableView, visualRectGridInset)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XRect r;
    XQ_REQUIRE(tv != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 2, 2);
    XAbstractItemView_setModel_base(&tv->m_base, model);
    XQ_CHECK(XTableView_showGrid(tv));

    /* 缺省 showGrid=true：宽高各 −1（列宽取表头缺省 100、行高 24）。 */
    r = XTableView_visualRect(tv, 0, 0);
    XQ_EQ_I64(r.width, XTableView_columnWidth(tv, 0) - 1);
    XQ_EQ_I64(r.height, XTableView_rowHeight(tv, 0) - 1);
    XQ_CHECK(XTableView_columnWidth(tv, 0) > 1);
    XQ_CHECK(XTableView_rowHeight(tv, 0) > 1);

    /* showGrid=false：整格宽高原样返回（Qt 的 i=0 分支）。 */
    XTableView_setShowGrid(tv, false);
    XQ_CHECK(!XTableView_showGrid(tv));
    r = XTableView_visualRect(tv, 0, 0);
    XQ_EQ_I64(r.width, XTableView_columnWidth(tv, 0));
    XQ_EQ_I64(r.height, XTableView_rowHeight(tv, 0));

    /* 0 尺寸格：下限钳 0（不返回负宽高）。 */
    XTableView_setShowGrid(tv, true);
    XTableView_setColumnWidth(tv, 0, 0);
    XTableView_setRowHeight(tv, 0, 0);
    XQ_EQ_I64(XTableView_columnWidth(tv, 0), 0);
    XQ_EQ_I64(XTableView_rowHeight(tv, 0), 0);
    r = XTableView_visualRect(tv, 0, 0);
    XQ_EQ_I64(r.width, 0);
    XQ_EQ_I64(r.height, 0);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== QTableView::indexAt 越界无效（2026-11-22） ==================== */

/**
 * @brief indexAt 在 rowAt/columnAt 任一为 -1 时返回 false（不再吸附首/末列）。
 * @details Qt 原文（qtableview.cpp:1695-1707）：
 *          `int r = rowAt(pos.y()); int c = columnAt(pos.x());
 *           if (r >= 0 && c >= 0) { ... return model->index(r, c); }
 *           return QModelIndex();`
 *          旧实现 `if (col < 0) col = (x < 0) ? 0 : cols - 1;` 把负 x
 *          吸附首列、超右缘吸附末列，与 Qt 无效索引口径不符。
 * @note   夹具：2 列、列宽表头缺省 100×2=200；行高 24、表头带 20。
 */
XQ_TEST(XTableView, indexAtOutsideContentReturnsFalse)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    int row = 7;
    int col = 7;
    XQ_REQUIRE(tv != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 2, 2);
    XAbstractItemView_setModel_base(&tv->m_base, model);
    XWidget_resize((XWidget*)tv, 400, 200);
    XQ_EQ_I64(XTableView_columnWidth(tv, 0), 100);
    XQ_EQ_I64(XTableView_rowHeight(tv, 0), 24);

    /* 有效边界仍命中（列 0 起点 / 列 1 右缘前一像素 / 行 0 底缘前一像素）。 */
    XQ_CHECK(XTableView_indexAt(tv, 0, 20, &row, &col));
    XQ_EQ_I64(row, 0);
    XQ_EQ_I64(col, 0);
    XQ_CHECK(XTableView_indexAt(tv, 199, 20 + 24 - 1, &row, &col));
    XQ_EQ_I64(row, 0);
    XQ_EQ_I64(col, 1);

    /* 超右缘（x == 内容宽 200）：columnAt=-1 ⇒ 无效索引（旧实现 ⇒ 末列）。 */
    XQ_CHECK(!XTableView_indexAt(tv, 200, 25, &row, &col));
    XQ_EQ_I64(row, -1);
    XQ_EQ_I64(col, -1);

    /* 负 x：columnAt=-1 ⇒ 无效索引（旧实现 ⇒ 首列）。 */
    XQ_CHECK(!XTableView_indexAt(tv, -1, 25, &row, &col));
    XQ_EQ_I64(row, -1);
    XQ_EQ_I64(col, -1);

    /* 表头带与超下缘仍无效（既有口径回归）。 */
    XQ_CHECK(!XTableView_indexAt(tv, 10, 19, &row, &col));
    XQ_CHECK(!XTableView_indexAt(tv, 10, 20 + 2 * 24, &row, &col));

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== 横向滚动推水平表头 offset（2026-11-22） ==================== */

/**
 * @brief 横向滚动后水平表头 offset() 等于滚动值（对齐 QTableView::scrollContentsBy
 *        经 setScrollOffset 写表头 offset）。
 * @details Qt 原文（qtableview.cpp:1448-1469）：`if (dx) { ...
 *          d->horizontalHeader->d_func()->setScrollOffset(
 *              horizontalScrollBar(), horizontalScrollMode()); ... }`
 *          ——滚动条值即表头 offset。本库 XTableView 此前全文件无
 *          XHeaderView_setOffset 调用（XTableWidget 由宿主
 *          xtw_syncHeaderOffset 代推）⇒ 裸视图表头 offset 恒 0。
 * @note   夹具：3 列缺省段宽 100 ⇒ 内容宽 300、视口 100 ⇒ hMax=200。
 */
XQ_TEST(XTableView, scrollPushesHorizontalHeaderOffset)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XHeaderView* hh;
    XScrollBar* hsb;
    XQ_REQUIRE(tv != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 2, 3);
    XAbstractItemView_setModel_base(&tv->m_base, model);
    XWidget_resize((XWidget*)tv, 100, 100);
    hh = XTableView_horizontalHeader(tv);
    hsb = XAbstractScrollArea_horizontalScrollBar(
        (XAbstractScrollArea*)tv);
    XQ_REQUIRE(hh != NULL && hsb != NULL);

    /* 布局入口建立滚动范围（内容 3×100=300 − 视口 100 ⇒ hMax=200）。 */
    XAbstractItemView_doItemsLayout(&tv->m_base);
    XQ_CHECK(XScrollBar_maximum(hsb) >= 60);
    XQ_EQ_I64(XHeaderView_offset(hh), 0);
    XQ_EQ_I64(XTableView_horizontalOffset(tv), 0);

    /* 横向滚动 ⇒ scrollContentsBy 覆写把滚动值推给水平表头。 */
    XScrollBar_setValue(hsb, 60);
    XQ_EQ_I64(XScrollBar_value(hsb), 60);
    XQ_EQ_I64(XTableView_horizontalOffset(tv), 60);
    XQ_EQ_I64(XHeaderView_offset(hh), 60);

    /* 回滚到 0 ⇒ offset 跟随回落（同值闸不阻真实变化）。 */
    XScrollBar_setValue(hsb, 0);
    XQ_EQ_I64(XHeaderView_offset(hh), 0);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== B26：表头高亮（2026-11-23） ==================== */

/**
 * @brief 自绘表头带/行号列消费选择模型；选择模型换挂下发双表头。
 * @details 对齐 Qt 6.8：
 *          - `QTableView::setSelectionModel`（qtableview.cpp:1318-1329）
 *            把选择模型同步下发 verticalHeader/horizontalHeader；
 *          - `QHeaderView::initStyleOptionForIndex`（qheaderview.cpp:
 *            2860-2878）：`highlightSections` 开启时列内相交 ⇒ State_On、
 *            整列选中再补 State_Sunken（垂直取 rowIntersectsSelection /
 *            isRowSelected，qheaderview_p.h:115-117 /
 *            qheaderview.cpp:3439-3442）。
 *          修复前裸 XTableView 的表头带与行号列都是纯底色手绘、完全不读
 *          选择模型 ⇒ 选中列/行时表头无任何反馈（XTableWidget 两条带
 *          已有同款消费，本用例补的是裸视图两条自绘路径）。
 */
XQ_TEST(XTableView, headerHighlightFollowsSelection)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XHeaderView* hh;
    XHeaderView* vh;
    XItemSelectionModel* baseSm;
    XItemSelectionModel* newSm;
    XImage* img;
    XQ_REQUIRE(tv != NULL && m != NULL);

    XAbstractItemModel_setDimension(m, 3, 3);
    XAbstractItemModel_setHeaderData_2(m, 0, 0, "A");
    XAbstractItemModel_setHeaderData_2(m, 0, 1, "B");
    XAbstractItemModel_setHeaderData_2(m, 0, 2, "C");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_resize((XWidget*)tv, 320, 200);
    /* 行号列可见 + 固定 50 宽（自动宽与字体相关，取样位置不定）。 */
    XTableView_setVerticalHeaderVisible(tv, true);
    XTableView_setVerticalHeaderWidth(tv, 50);
    hh = XTableView_horizontalHeader(tv);
    vh = XTableView_verticalHeader(tv);
    XQ_REQUIRE(hh != NULL && vh != NULL);
    baseSm = XAbstractItemView_selectionModel(&tv->m_base);
    XQ_REQUIRE(baseSm != NULL);

    /* ① init 即把同一选择模型借用登记到双表头（qtableview.cpp:577-589
     *    自建表头 + :1318-1329 下发）。 */
    XQ_CHECK(XHeaderView_selectionModel(hh) == baseSm);
    XQ_CHECK(XHeaderView_selectionModel(vh) == baseSm);

    /* ② 选整列 1 ⇒ 水平表头段 1 Highlight 底（列 0 保持底色）。
     *    行号列各段与该列相交（每条行各 1/3 格选中）⇒ 同样带 On
     *    （Qt 垂直方向 sectionIntersectsSelection = rowIntersectsSelection）。 */
    XTableView_selectColumn(tv, 1);
    img = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(img != NULL);
    XQ_EQ_I64(XImage_pixel(img, 200, 8), 0xFF308CC6u); /* 段 1 [130,210) */
    XQ_EQ_I64(XImage_pixel(img, 90, 8), 0xFFF0F0F0u);  /* 段 0 未选 */
    XQ_EQ_I64(XImage_pixel(img, 25, 56), 0xFF308CC6u); /* 行 1 相交 ⇒ On */
    XClassDelete((XClass*)img);

    /* ③ 选整行 1 ⇒ 行号列行 1 Highlight 底（行 0 不相交 ⇒ 按钮底）。
     *    水平表头三段各与行 1 相交 ⇒ 段 0 也开始带 On。 */
    XTableView_selectRow(tv, 1);
    img = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(img != NULL);
    XQ_EQ_I64(XImage_pixel(img, 25, 56), 0xFF308CC6u); /* 行 1 [44,68) */
    XQ_CHECK(XImage_pixel(img, 25, 32) != 0xFF308CC6u); /* 行 0 未选 */
    /* 整行选中同拍列相交 ⇒ 水平表头三段都带 On（Qt 列语义）。 */
    XQ_EQ_I64(XImage_pixel(img, 90, 8), 0xFF308CC6u);
    XClassDelete((XClass*)img);

    /* ④ 换挂选择模型 ⇒ 双表头借用指针跟随（qtableview.cpp:1327-1328）。
     *    〔2026-12-03 Qt 6.8 对齐〕入参须已绑定视图模型（未绑定模型被基类
     *    模型门拒收，Qt :796-801）；旧的自建模型换挂后不删、随视图析构。 */
    newSm = XItemSelectionModel_create();
    XQ_REQUIRE(newSm != NULL);
    XItemSelectionModel_setModel(newSm, m);
    XAbstractItemView_setSelectionModel(&tv->m_base, newSm);
    XQ_CHECK(XHeaderView_selectionModel(hh) == newSm);
    XQ_CHECK(XHeaderView_selectionModel(vh) == newSm);

    /* ⑤ 新模型上重选列 1（Highlight 底恢复）⇒ 关 highlightSections
     *    （水平）后不再上高亮底（Qt :2872 else-if 门）。 */
    XTableView_selectColumn(tv, 1);
    img = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(img != NULL);
    XQ_EQ_I64(XImage_pixel(img, 200, 8), 0xFF308CC6u);
    XClassDelete((XClass*)img);
    XHeaderView_setHighlightSections(hh, false);
    img = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(img != NULL);
    XQ_CHECK(XImage_pixel(img, 200, 8) != 0xFF308CC6u);
    XClassDelete((XClass*)img);

    XClassDelete((XClass*)tv);
    /* 〔2026-11-27 view-base 所有权〕newSm 经 setSelectionModel 传入 =
     * **借用**（Qt qabstractitemview.cpp:782-786 由应用删除）⇒ 视图析构
     * 不删，用例自删；否则每跑一遍漏一个 XItemSelectionModel（该用例
     * 实测堆增 +2688 字节，含视图为它登记的信号连接）。 */
    XClassDelete((XClass*)newSm);
    XClassDelete((XClass*)m);
}

/* ==================== C3：默认绘制按 decorationSize 缩放图标 ==================== */

#if XSTYLE_ON
/**
 * @brief 缺省条目绘制消费 iconSize（Qt QStyledItemDelegate 口径）。
 * @details Qt 缺省委托按 `initViewItemOption` 的 `decorationSize`
 *          （= iconSize，无效回落 PM_SmallIconSize）取 `QIcon::pixmap`，
 *          即把图标**缩放**进该盒（qstyleditemdelegate.cpp paint →
 *          decorationSize）。修复前 X 默认绘制按源 XImage 原尺寸画 ⇒
 *          `setIconSize` 对缺省绘制是死开关（矩阵 XAbstractItemView 的
 *          唯一残差）。本用例用 8×8 纯红图标 + 像素取样锁两端：
 *          缺省盒（PM）内该红、`setIconSize(4,4)` 后盒外恢复底色。
 */
XQ_TEST(XTableView, iconSizeScalesDefaultDecoration)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XImage deco;
    XImage* img;
    int pm;
    int cellY;
    int sampleX;
    XQ_REQUIRE(tv != NULL && m != NULL);

    XAbstractItemModel_setDimension(m, 1, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "x");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_resize((XWidget*)tv, 200, 80);

    XImage_init_ex(&deco, 8, 8, XImageFormat_ARGB32);
    XQ_REQUIRE(!XImage_isNull(&deco));
    XImage_fillRect(&deco, NULL, 0xFFFF0000u);
    XAbstractItemView_setItemDecoration(&tv->m_base, 0, 0, &deco);
    XAbstractItemView_setItemCheckState(&tv->m_base, 0, 0, -1);

    pm = XStyle_pixelMetric_base(XWidget_style((const XWidget*)tv),
                                 XStylePM_SmallIconSize, NULL);
    XQ_CHECK(pm > 1);
    cellY = 20;                       /* 表头带 20px。 */
    sampleX = 2 + pm - 2;             /* 缺省盒内（盒 x∈[2,2+pm)）。 */

    /* ① 缺省 iconSize（-1,-1）⇒ 盒 = PM；8×8 源图被放大覆盖整个盒宽。 */
    img = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(img != NULL);
    XQ_EQ_I64(XImage_pixel(img, sampleX, cellY + 12), 0xFFFF0000u);
    XClassDelete((XClass*)img);

    /* ② setIconSize(4,4) ⇒ 盒缩到 4×4：同一取样点回到非红底色。 */
    XAbstractItemView_setIconSize(&tv->m_base, 4, 4);
    img = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(img != NULL);
    XQ_CHECK_MSG(XImage_pixel(img, sampleX, cellY + 12) != 0xFFFF0000u,
                 "iconSize(4,4) 后图标不得仍按原盒/原尺寸绘制");
    XQ_EQ_I64(XImage_pixel(img, 3, cellY + 12), 0xFFFF0000u); /* 4×4 盒内 */
    XClassDelete((XClass*)img);

    /* ③ 显式 0 轴（Qt QSize(0,0) 有效但 QIcon::pixmap 为空）⇒ 不绘制。 */
    XAbstractItemView_setIconSize(&tv->m_base, 0, 0);
    img = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(img != NULL);
    XQ_CHECK_MSG(XImage_pixel(img, 3, cellY + 12) != 0xFFFF0000u,
                 "iconSize(0,0) 应按空 pixmap 不绘制图标");
    XClassDelete((XClass*)img);

    XAbstractItemView_setItemDecoration(&tv->m_base, 0, 0, NULL);
    XClassDeinit((XClass*)&deco);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}
#endif /* XSTYLE_ON */

/* ==================== G4：initViewItemOption（装饰随选中高亮） ==================== */

#if XSTYLE_ON
/* 探针委托的虚表枚举块（XVTABLE_INIT_DEFAULT(XQDecoProbeDelegate) 需要
 * EXQDecoProbeDelegate_* 符号；不新增槽位 ⇒ EXTEND_END）。 */
XCLASS_DEFINE_BEGING(XQDecoProbeDelegate)
XCLASS_DEFINE_EXTEND_END(XQDecoProbeDelegate, XItemDelegate)

/**
 * @brief 探针委托：记录绘制面收到的 `XStyleOptionViewItem` 关键位。
 * @details 覆写 `EXItemDelegate_Paint` ⇒ 与缺省槽不同址，视图绘制面按
 *          `XItemDelegate_paintOverridden` 判定「接管内容绘制」并调用它
 *          （XTableView.c 的委托分支）⇒ 能直接观测视图经
 *          `XAbstractItemView_initViewItemOption_base` 交给委托的选项值
 *          （即 Qt `QStyledItemDelegate::paint` 拿到的 `option`）。
 *          `m_stylePanel` 非 0 时按 Qt 委托的**标准路径**落墨：先铺
 *          palette Base（等价 Qt 里条目背后没有别的预填选中底），再
 *          `XStyle_drawControl_base(CE_ItemViewItem)` —— 样式面板对
 *          showDecorationSelected 的消费（PE_PanelItemViewItem）由此可被
 *          打成像素。
 */
typedef struct XQDecoProbeDelegate
{
    XItemDelegate m_base;   /**< 基类；必须是第一个成员。 */
    int m_paintCalls;       /**< Paint 覆写命中次数。 */
    int m_lastShowDeco;     /**< 最近一次 option->m_showDecorationSelected。 */
    int m_selCalls;         /**< 选中态条目的绘制次数。 */
    int m_selShowDeco;      /**< 选中态条目收到的 showDecorationSelected。 */
    int m_stylePanel;       /**< 非 0 ⇒ 铺 Base + 走 CE_ItemViewItem。 */
} XQDecoProbeDelegate;

/** @brief 探针 Paint：记选项位（可选：按 Qt 委托路径铺底 + 样式面板）。 */
static void xqDeco_probePaint(XItemDelegate* self, XPainter* painter,
                              XStyleOptionViewItem* option,
                              XAbstractItemView* view, int row, int col)
{
    XQDecoProbeDelegate* probe = (XQDecoProbeDelegate*)self;
    XStyle* style;
    (void)row;
    (void)col;
    if (!probe || !painter || !option) return;
    ++probe->m_paintCalls;
    probe->m_lastShowDeco = option->m_showDecorationSelected ? 1 : 0;
    if (option->m_base.m_state & XStyleState_Selected) {
        ++probe->m_selCalls;
        probe->m_selShowDeco = probe->m_lastShowDeco;
    }
    if (!probe->m_stylePanel) return;
    if (view) {
        /* 条目背后先铺 Base（Qt 里视口底色由视图/窗体给，条目选中底由
         * 样式面板画；本库视图缺省会预填整格选中底，这里铺掉它才能观测
         * 面板自己的填充范围）。 */
        XPalette palette = XWidget_palette((XWidget*)view);
        XColor c = XPalette_color(&palette, XPaletteColorGroup_Current,
                                  XPaletteColorRole_Base);
        XPainter_fillRect(painter, &option->m_base.m_rect, XColor_rgba(&c));
    }
    style = view ? XWidget_style((const XWidget*)view) : NULL;
    if (style)
        XStyle_drawControl_base(style, XStyleCE_ItemViewItem,
                                (const XStyleOption*)option, painter,
                                (const XWidget*)view);
}

static XVtable* XQDecoProbeDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQDecoProbeDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_Paint, xqDeco_probePaint);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化栈上探针委托（析构用 XClassDeinit）。 */
static void xqDeco_probeInit(XQDecoProbeDelegate* self, bool stylePanel)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XItemDelegate_init(&self->m_base);
    XClassSetVtable(self, XQDecoProbeDelegate);
    self->m_stylePanel = stylePanel ? 1 : 0;
}

/**
 * @brief      QTableView::initViewItemOption 覆写注册且把
 *             `showDecorationSelected` 恒置真（qtableview.cpp:1489-1493）。
 * @details    Qt 原文只有一句 `option->showDecorationSelected = true`；
 *             缺省 `QStyleOptionViewItem` 该位为 false
 *             （qstyleoption.cpp:2993），Qt 基类也只按样式 hint 取
 *             （QCommonStyle 返回 false，qcommonstyle.cpp:5278-5280）。
 *             本库同理：基类按 `XStyleSH_ItemView_ShowDecorationSelected`
 *             取值、XCommonStyle 返回 0（XCommonStyle.c:4656-4658）⇒
 *             覆写前委托拿到的恒 false。本用例锁三件事：
 *             ① 槽在 XTableView 上注册（与基类缺省不同址）；
 *             ② 公开入口（虚分派）产出 true；
 *             ③ **真实绘制路径**把 true 交给委托（选中/未选中条目均真）。
 * @note      ③ 是「覆写是否真接线」的端到端证据；A/B：撤掉 vtable 挂表
 *             该断言立刻变红（option 保持 init 的缺省 false）。
 */
XQ_TEST(XTableView, initViewItemOptionForcesDecorationSelected)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQDecoProbeDelegate probe;
    XStyleOptionViewItem opt;
    XImage* img;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 2, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "a");
    XAbstractItemModel_setData_2(m, 1, 0, "b");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_resize((XWidget*)tv, 200, 100);

    /* ① 槽已注册，且与基类缺省不同址（`bool` 强转只取低字节，按真实
     *    函数指针类型比较）。 */
    {
        void (*mine)(const XAbstractItemView*, XStyleOptionViewItem*) =
            XClassGetVirtualFunc(
                tv, EXAbstractItemView_InitViewItemOption,
                void (*)(const XAbstractItemView*, XStyleOptionViewItem*));
        void (*base)(const XAbstractItemView*, XStyleOptionViewItem*) =
            XClass_Parent(
                XAbstractItemView, EXAbstractItemView_InitViewItemOption,
                void (*)(const XAbstractItemView*, XStyleOptionViewItem*));
        XQ_CHECK_MSG(mine != base,
                     "XTableView 未注册 initViewItemOption 覆写（与基类同址）");
    }

    /* ② 公开入口经虚槽分派后该位为真；init 缺省是 false（Qt 同款）。 */
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    XQ_CHECK_MSG(!opt.m_showDecorationSelected,
                 "XStyleOptionViewItem_init 缺省应为 false（qstyleoption.cpp:2993）");
    XAbstractItemView_initViewItemOption_base(&tv->m_base, &opt);
    XQ_CHECK_MSG(opt.m_showDecorationSelected,
                 "initViewItemOption 未把 showDecorationSelected 置真"
                 "（qtableview.cpp:1492）");

    /* ③ 绘制面把 true 交给委托（端到端）：选中/未选中两态都要真。 */
    xqDeco_probeInit(&probe, false);
    XAbstractItemView_setItemDelegate(&tv->m_base, &probe);
    XTableView_selectRow(tv, 0);
    img = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(img != NULL);
    XClassDelete((XClass*)img);
    XQ_CHECK_MSG(probe.m_paintCalls > 0,
                 "探针委托未被绘制面调用（委托分支未接线）");
    XQ_EQ_I64(probe.m_lastShowDeco, 1);
    XQ_CHECK_MSG(probe.m_selCalls > 0, "未观测到选中态条目绘制");
    XQ_EQ_I64(probe.m_selShowDeco, 1);

    XAbstractItemView_setItemDelegate(&tv->m_base, NULL);
    XClassDeinit((XClass*)&probe);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/**
 * @brief      选中行含图标条目：装饰（图标）底板色 = 高亮色；未选中行对照。
 * @details    Qt 语义：`PE_PanelItemViewItem` 在「选中 ∧
 *             showDecorationSelected」时铺满 `option->rect`（含装饰/勾选
 *             区），否则只铺 `SE_ItemViewItemText` 子矩形
 *             （qcommonstyle.cpp:723-733；X 侧消费点 =
 *             XCommonStyle.c:1333-1352，文本子矩形自 `x + 13 + 16 + 4`
 *             起：XCommonStyle.c:4925-4930）⇒ showDecorationSelected 为真
 *             时图标所在左侧列带也应是 Highlight 底。
 *             本用例两段：
 *             ① **缺省自绘**：XTableView 的选中底色本就铺满整格
 *                （VXTableView_paintEvent 的 `if (sel) fill(cell)`）⇒ 图标
 *                列带 = Highlight；未选中行 = Base（对照）。
 *             ② **Qt 委托路径**：装上按 `CE_ItemViewItem` 绘制的探针委托
 *                （等价 QStyledItemDelegate::paint → style->drawControl），
 *                同一取样点仍必须是 Highlight（覆写前样式面板只铺文本区，
 *                该点为 Base ⇒ 红）。
 * @note       取样点 = 单元格 `(x+5, y+3)`：落在装饰列带
 *             （x∈[x+2, x+2+iconSize)）内、8×8 图标字形之上
 *             （字形 y∈[y+8, y+16)）⇒ 纯「图标底板」像素，不碰图标墨迹。
 */
XQ_TEST(XTableView, selectedRowDecorationAreaUsesHighlight)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XImage deco;
    XImage* img;
    XQDecoProbeDelegate probe;
    XRect r0;
    XRect r1;
    uint32_t highlight;
    uint32_t base;
    XQ_REQUIRE(tv != NULL && m != NULL);

    XAbstractItemModel_setDimension(m, 2, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "a");
    XAbstractItemModel_setData_2(m, 1, 0, "b");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_resize((XWidget*)tv, 200, 100);

    XImage_init_ex(&deco, 8, 8, XImageFormat_ARGB32);
    XQ_REQUIRE(!XImage_isNull(&deco));
    XImage_fillRect(&deco, NULL, 0xFFFF0000u);
    /* 8×8 盒 + 行高 24 ⇒ 字形 y∈[y+8,y+16)；取样 y+3 在其上方（纯底板）。 */
    XAbstractItemView_setIconSize(&tv->m_base, 8, 8);
    XAbstractItemView_setItemDecoration(&tv->m_base, 0, 0, &deco);
    XAbstractItemView_setItemDecoration(&tv->m_base, 1, 0, &deco);
    XTableView_selectRow(tv, 0);

    {
        XPalette palette = XWidget_palette((XWidget*)tv);
        XColor hc = XPalette_color(&palette, XPaletteColorGroup_Current,
                                   XPaletteColorRole_Highlight);
        XColor bc = XPalette_color(&palette, XPaletteColorGroup_Current,
                                   XPaletteColorRole_Base);
        highlight = XColor_rgba(&hc);
        base = XColor_rgba(&bc);
    }
    XQ_CHECK_MSG(highlight != base, "高亮色与底色不得相同（判色前提）");

    r0 = XTableView_visualRect(tv, 0, 0);
    r1 = XTableView_visualRect(tv, 1, 0);
    XQ_REQUIRE(r0.width > 0 && r1.width > 0 && r1.y > r0.y);

    /* ① 缺省自绘：选中行图标列带 = Highlight；未选中行 = Base。 */
    img = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(img != NULL);
    XQ_EQ_I64(XImage_pixel(img, r0.x + 5, r0.y + 3), highlight);
    XQ_EQ_I64(XImage_pixel(img, r1.x + 5, r1.y + 3), base);
    XClassDelete((XClass*)img);

    /* ② Qt 委托路径（样式面板自己画选中底）：同一取样点仍须 Highlight
     *    —— 这是本次 initViewItemOption 覆写（showDecorationSelected=true）
     *    的可观测差异：覆写缺失时面板只铺 SE_ItemViewItemText（x+33 起），
     *    该点保持 Base。 */
    xqDeco_probeInit(&probe, true);
    XAbstractItemView_setItemDelegate(&tv->m_base, &probe);
    img = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(img != NULL);
    XQ_CHECK_MSG(probe.m_paintCalls > 0, "探针委托未被绘制面调用");
    XQ_EQ_I64(probe.m_selShowDeco, 1);
    XQ_EQ_I64(XImage_pixel(img, r0.x + 5, r0.y + 3), highlight);
    XQ_EQ_I64(XImage_pixel(img, r1.x + 5, r1.y + 3), base);
    XClassDelete((XClass*)img);
    XAbstractItemView_setItemDelegate(&tv->m_base, NULL);
    XClassDeinit((XClass*)&probe);

    XAbstractItemView_setItemDecoration(&tv->m_base, 0, 0, NULL);
    XAbstractItemView_setItemDecoration(&tv->m_base, 1, 0, NULL);
    XClassDeinit((XClass*)&deco);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}
#endif /* XSTYLE_ON */

/* ==================== [GAP-07 2026-11-23] setRootIndex 按根过滤 ==================== */
/**
 * @brief 设根后视图只显示该根子树、双表头段数同步、复位回全量。
 * @details Qt 依据：QTableView::setRootIndex（qtableview.cpp:1292-1302）先
 *          竖/横表头 setRootIndex 再基类；表头段数取 model->rowCount(root)
 *          （qheaderview_p.h:205-209）；视图只显示 root 子树（:1529/:1615）。
 *          本库模型平面存储（子节点 m_row 定位平面 m_cells），设根效果是
 *          **可见行数 = 该根子节点数**（与 XComboBox 同款口径）；取数行号
 *          不变属平面模型固有限制，登记为有界差异。
 */
XQ_TEST(XTableView, setRootIndexFiltersToSubtree)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XHeaderView* vh;
    XHeaderView* hh;
    XModelIndex rootIdx;
    int rr = -1;
    int rc = -1;
    int row0, row1, row2;
    XQ_REQUIRE(tv != NULL && m != NULL);

    /* 全量模型 4 行 × 2 列；设一个可见高度足以覆盖全部行的窗口。 */
    XAbstractItemModel_setDimension(m, 4, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_resize((XWidget*)tv, 400, 600);
    vh = XTableView_verticalHeader(tv);
    hh = XTableView_horizontalHeader(tv);
    XQ_REQUIRE(vh != NULL && hh != NULL);

    /* 缺省全量根：双表头 4 行 / 2 列，四行都可命中。 */
    XQ_EQ_I64(XHeaderView_count(vh), 4);
    XQ_EQ_I64(XHeaderView_count(hh), 2);
    XQ_CHECK(XAbstractItemView_rootIndex((XAbstractItemView*)tv, &rr, &rc));
    XQ_CHECK(rr == -1 && rc == -1);
    row0 = XTableView_rowAt(tv, XTableView_rowViewportPosition(tv, 0) + 10);
    XQ_CHECK(row0 == 0);

    /* 构造根 (3,0) 下挂 2 个子节点 → setRootIndex(3,0)：可见行数 2、
     * 行头段数 2、列头仍 2；rootIndex 读回 (3,0)。 */
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, NULL, 3, 0) >= 0);
    rootIdx = XAbstractItemModel_indexTree(m, 3, 0, NULL);
    XQ_REQUIRE(XModelIndex_isValid(&rootIdx));
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 0, 0) >= 0);
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 1, 0) >= 0);
    XAbstractItemView_setRootIndex((XAbstractItemView*)tv, 3, 0);
    XQ_EQ_I64(XHeaderView_count(vh), 2);    /* rowCount(root)=2 */
    XQ_EQ_I64(XHeaderView_count(hh), 2);    /* columnCount 不随根变 */
    XQ_CHECK(XAbstractItemView_rootIndex((XAbstractItemView*)tv, &rr, &rc));
    XQ_CHECK(rr == 3 && rc == 0);
    /* 第 0/1 行可命中，第 2 行不可见（rowAt 返回 false 或越界行）。 */
    row1 = XTableView_rowAt(tv, XTableView_rowViewportPosition(tv, 0) + 10);
    XQ_CHECK(row1 == 0);
    {
        int rh = XTableView_rowHeight(tv, 0);
        row2 = XTableView_rowAt(tv,
                                XTableView_rowViewportPosition(tv, 0) + rh * 2 + 10);
        XQ_CHECK(row2 < 0 || row2 >= 2);
    }

    /* 叶子根 (0,0) 无子 ⇒ 可见行数 0、行头段数 0（QModelIndex 有效叶子
     * rowCount==0 口径）。(0,0) 与全量根哨兵冲突：改用非零坐标叶子节点的
     * 子节点 (0,0) 由上面的 rootIdx 体系验证；这里用一个未登记但合法的
     * 模型坐标 (1,1)（扁平模型有效叶子）作根。 */
    XAbstractItemView_setRootIndex((XAbstractItemView*)tv, 1, 1);
    XQ_EQ_I64(XHeaderView_count(vh), 0);

    /* 复位全量根 (-1,-1)：双表头回到 4/2，rootIndex 读回 (-1,-1)。 */
    XAbstractItemView_setRootIndex((XAbstractItemView*)tv, -1, -1);
    XQ_EQ_I64(XHeaderView_count(vh), 4);
    XQ_EQ_I64(XHeaderView_count(hh), 2);
    XQ_CHECK(XAbstractItemView_rootIndex((XAbstractItemView*)tv, &rr, &rc));
    XQ_CHECK(rr == -1 && rc == -1);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ============ B1①：currentChanged 覆写（2026-11-25） ============ */

/* 〔2026-11-25 B1①〕探针派生视图：在 XTableView 上再覆写 currentChanged，
 * 记命中/四参并回落一次 —— 锁两件事：① XTableView 自己注册了该槽覆写
 * （不是基类缺省）；② 派生（含 XTableWidget 这类二级派生）能继续覆写，
 * 且 `XClass_Parent(XTableView, ...)` 落到 XTableView 的覆写。 */

XCLASS_DEFINE_BEGING(XQCurrentProbeView)
XCLASS_DEFINE_EXTEND_END(XQCurrentProbeView, XTableView)

typedef struct XQCurrentProbeView
{
    XTableView m_base;  /**< 基类成员；必须是第一个。 */
    int m_hits;         /**< currentChanged 覆写命中次数。 */
    int m_curRow;       /**< 最近一次新当前行（-9=无）。 */
    int m_curCol;       /**< 最近一次新当前列（-9=无）。 */
    int m_prevRow;      /**< 最近一次旧当前行（-9=无）。 */
    int m_prevCol;      /**< 最近一次旧当前列（-9=无）。 */
} XQCurrentProbeView;

/** @brief currentChanged 覆写：记命中/四参 + 回落 XTableView 的覆写。 */
static void xqCurrentProbe_currentChanged(XQCurrentProbeView* self, int curRow,
                                          int curCol, int prevRow, int prevCol)
{
    if (!self) return;
    ++self->m_hits;
    self->m_curRow = curRow;
    self->m_curCol = curCol;
    self->m_prevRow = prevRow;
    self->m_prevCol = prevCol;
    XClass_Parent(XTableView, EXAbstractItemView_CurrentChanged,
                  void (*)(XAbstractItemView*, int, int, int, int))(
        &self->m_base.m_base, curRow, curCol, prevRow, prevCol);
}

static XVtable* XQCurrentProbeView_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQCurrentProbeView)
    XVTABLE_INHERIT_XCLASS(XTableView);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_CurrentChanged,
                             xqCurrentProbe_currentChanged);
    return XVTABLE_DEFAULT;
}

/** @brief 创建探针视图（堆对象；派生字段在基类 init 之后逐个点名赋值）。 */
static XQCurrentProbeView* XQCurrentProbeView_create(void)
{
    XQCurrentProbeView* v = (XQCurrentProbeView*)XMemory_malloc(
        sizeof(XQCurrentProbeView), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!v) return NULL;
    XTableView_init(&v->m_base, NULL, 0);
    XClassSetVtable(v, XQCurrentProbeView);
    v->m_hits = 0;
    v->m_curRow = -9;
    v->m_curCol = -9;
    v->m_prevRow = -9;
    v->m_prevCol = -9;
    Set_Class_Memory(v, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(v, true);
    return v;
}

/**
 * @brief      XTableView 的 currentChanged 覆写已注册、可被二级派生覆写、
 *             且覆写链最终回到基类缺省（编辑器提交/关闭）。
 * @details    Qt 依据：`QTableView::currentChanged`（qtableview.cpp:
 *             3578-3592）= 无障碍 Focus 通知 + 链 `QAbstractItemView::
 *             currentChanged`；**表头选中态同步**在 Qt 走「表头与视图共享
 *             同一 QItemSelectionModel」（qtableview.cpp:1327-1328）+
 *             QHeaderView 自绘读它（qheaderview.cpp:2872-2878），不在该
 *             覆写里——本库表头未接选择模型信号（XHeaderView.c:2702-2703），
 *             故 XTableView 的覆写额外把双表头失效（高亮随当前项刷新）。
 *             本用例锁：① 槽在 XTableView 上注册且与基类槽不同址；
 *             ② 二级派生覆写被调到 + 四参正确；③ 回落链落到基类缺省
 *             （编辑中的上一格被提交并关闭，qabstractitemview.cpp:
 *             3822-3828）；④ 双表头仍绑定视图同一选择模型（高亮数据源）。
 */
/* 〔2026-12-08 泄漏归因 / 2026-12-10 根修〕过滤档（--filter=XTableView
   或单跑本用例）下首遍 +7.79MB 是字体子系统**首次触达**的进程级懒初始化，
   不是本用例泄漏：setModel→表头 sectionSizeFromContents→XPainter_textHeight
   与 edit→编辑器文本布局→XPainter_textWidthRange 各经 XFontFt_ensureFamily
   首读 XFontOutlineCommon-Bold.otf(3602376B)/XFontOutlineCommon.otf(3511584B)
   进进程期字族缓存（XFontFt.c 家族槽节注释明记「进程期持有」）。全量档与
   --filter=iew 下该首读由更早的 XAbstractItemView.derivedOverridesVirtualSlots /
   derivedViewsKeepOwnKeyPaths 以 [INIT] 承担，本用例 [OK] 0 增长。
   〔2026-12-10 复核遍 +2656B 根修〕2026-12-08 记录的「复核遍 +2656B、
   第 3~5 遍 +0」已随根修消失（复核遍 +0，判 [INIT]）：+2656B 是 Bold
   家族槽 face 的**首次字形装载**残留在 face 上的 FT 常驻 scratch
   （CFF 解释器实例 CF2_FontRec 656B + FT_GlyphLoader 点阵扩容 640/1280B，
   FreeType 契约「CF2 data is saved here across glyphs」，随 face 进程期
   持有，与 XFontFt.c 临时态节注「已知例外：TTF bytecode 上下文随 face
   常驻」同类——CFF 亦有此例外）。它原先落在**复核遍**的根因是
   XFont_face 的 FT 分支：fileInfo 经 ensureFamilyWeighted 开出
   「XFontOutlineCommon-Bold」变体槽后，XFontFt_fileFace 仍按**基础家族
   名**精确查槽 ⇒ 首遍返回 NULL ⇒ painterBitmapFontBuild 拿全 0 度量表
   且 Bold face 首装被推迟到复核遍。根修＝XFontFt_fileFace 补与
   ensureFamilyWeighted 同序的变体名探测（只查不装载，XFontFt.c
   XFontFt_findFamilyWeighted），首遍即解析到 Bold 槽 face，首装残留在
   首遍一次付清，复核遍归零。 */
XQ_TEST(XTableView, currentChangedOverrideRegistered)
{
    XQCurrentProbeView* v = XQCurrentProbeView_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XHeaderView* hh;
    XHeaderView* vh;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 3);
    XAbstractItemModel_setData_2(m, 1, 1, "m11");
    XAbstractItemView_setModel_base(&v->m_base.m_base, m);
    XAbstractItemView_setItemsEditable(&v->m_base.m_base, true);
    XWidget_resize((XWidget*)v, 320, 200);
    hh = XTableView_horizontalHeader(&v->m_base);
    vh = XTableView_verticalHeader(&v->m_base);
    XQ_REQUIRE(hh != NULL && vh != NULL);
    /* 〔2026-12-03 Qt 6.8 对齐〕setModel 新建并换挂选择模型 ⇒ 换挂本身回调
     * 一次 currentChanged（qabstractitemview.cpp:824-826）；本用例从操作
     * 触发处开始计数，先清零。 */
    v->m_hits = 0;

    /* ① XTableView 注册了自己的 currentChanged（与基类槽不同址）。
       注：按**真实函数指针类型**比较（`bool` 强转只取低字节，两个不同函数
       可能同值 ⇒ 旧写法在"与基类比较"这类断言上会假绿/假红）。 */
    {
        void (*mine)(XAbstractItemView*, int, int, int, int) =
            XClassGetVirtualFunc(
                v, EXAbstractItemView_CurrentChanged,
                void (*)(XAbstractItemView*, int, int, int, int));
        void (*base)(XAbstractItemView*, int, int, int, int) =
            XClass_Parent(XAbstractItemView,
                          EXAbstractItemView_CurrentChanged,
                          void (*)(XAbstractItemView*, int, int, int, int));
        XQ_CHECK_MSG(mine != base,
                     "XTableView 未注册 currentChanged 覆写（与基类缺省同址）");
    }
    /* 高亮数据源：双表头绑定视图同一选择模型（Qt qtableview.cpp:1327-1328）。 */
    XQ_CHECK(XHeaderView_selectionModel(hh) ==
             XAbstractItemView_selectionModel(&v->m_base.m_base));
    XQ_CHECK(XHeaderView_selectionModel(vh) ==
             XAbstractItemView_selectionModel(&v->m_base.m_base));
    /* 高亮开关在表格族构造即为真（qtableview.cpp:577-589；XTableView.c:1177/1187）
       ⇒ 覆写里的表头失效分支是**活路径**。 */
    XQ_CHECK(XHeaderView_highlightSections(hh));
    XQ_CHECK(XHeaderView_highlightSections(vh));

    /* ② 二级派生覆写被调到 + 四参正确（真信号链：setCurrentIndex）。 */
    XAbstractItemView_setCurrentIndex(&v->m_base.m_base, 0, 0);
    XQ_EQ_I64(v->m_hits, 1);
    XQ_EQ_I64(v->m_curRow, 0);
    XQ_EQ_I64(v->m_curCol, 0);
    XQ_EQ_I64(v->m_prevRow, -1);
    XQ_EQ_I64(v->m_prevCol, -1);
    XAbstractItemView_setCurrentIndex(&v->m_base.m_base, 0, 0); /* 同值不调。 */
    XQ_EQ_I64(v->m_hits, 1);
    XAbstractItemView_setCurrentIndex(&v->m_base.m_base, 1, 1);
    XQ_EQ_I64(v->m_hits, 2);
    XQ_EQ_I64(v->m_curRow, 1);
    XQ_EQ_I64(v->m_curCol, 1);
    XQ_EQ_I64(v->m_prevRow, 0);
    XQ_EQ_I64(v->m_prevCol, 0);

    /* ③ 回落链落到基类缺省：编辑 (1,1) ⇒ 换到 (2,1) ⇒ 提交并关闭。 */
    XQ_CHECK(XAbstractItemView_edit(&v->m_base.m_base, 1, 1));
    XQ_REQUIRE(v->m_base.m_base.m_editor != NULL);
    {
        XWidget* editor = v->m_base.m_base.m_editor;
        XLineEdit_setText((XLineEdit*)editor, "edited");
        XAbstractItemView_setCurrentIndex(&v->m_base.m_base, 2, 1);
        XQ_EQ_I64(v->m_hits, 3);
        XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 1), "edited");
        XQ_CHECK(v->m_base.m_base.m_editor == NULL);
        XQ_CHECK(XWidget_isHidden(editor));
    }

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m); /* 模型为借用（setModel 不接管），测试自删。 */
}

/* ==================== B2⑤：updateGeometries 覆写（2026-11-25） ==================== */

/**
 * @brief      XTableView 注册 updateGeometries 覆写，且该入口就是滚动范围
 *             的几何收口（原散在 doItemsLayout 里的调用已迁入）。
 * @details    Qt 依据：`QAbstractItemView::doItemsLayout`（qabstractitemview.cpp:
 *             1258-1264）→ `updateGeometries()` 虚分派；`QTableView::
 *             updateGeometries`（qtableview.cpp:2276-2340）按段长/行高重算
 *             滚动条范围，并给出 contentSize。本库等价收口 = 
 *             `xtv_updateScrollRanges`（逐行行高/逐列列宽累计，含表头带与
 *             隐藏行列）。
 *             本用例锁三件事：① 槽在 XTableView 上注册且与基类不同址
 *             （真实函数指针类型比较）；② 直接调**新入口**即完成范围重算
 *             （先手工把范围清零造陈旧态，排除「恰好等于旧值」的假绿）；
 *             ③ doItemsLayout 路径仍到达同一收口（迁移后回归）。
 */
XQ_TEST(XTableView, updateGeometriesRecomputesRanges)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XScrollBar* vsb;
    int expectH;
    int i;
    XQ_REQUIRE(tv != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 2, 3);
    XAbstractItemView_setModel_base(&tv->m_base, model);
    XWidget_resize((XWidget*)tv, 120, 50);
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)tv);
    XQ_REQUIRE(vsb != NULL);

    /* ① 覆写已注册（与基类槽不同址）。 */
    {
        void (*mine)(XAbstractItemView*) =
            XClassGetVirtualFunc(tv, EXAbstractItemView_UpdateGeometries,
                                 void (*)(XAbstractItemView*));
        void (*base)(XAbstractItemView*) =
            XClass_Parent(XAbstractItemView,
                          EXAbstractItemView_UpdateGeometries,
                          void (*)(XAbstractItemView*));
        XQ_CHECK_MSG(mine != NULL && mine != base,
                     "XTableView 未注册 updateGeometries 覆写");
    }

    /* ② 新入口即几何收口：先把范围清零造陈旧态，再调入口。 */
    XScrollBar_setRange(vsb, 0, 0);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 0);
    expectH = 20; /* 顶部内嵌表头带（与 doItemsLayout 用例同口径）。 */
    for (i = 0; i < 2; ++i) expectH += XTableView_rowHeight(tv, i);
    XAbstractItemView_updateGeometries_base(&tv->m_base);
    XQ_CHECK_MSG(XScrollBar_maximum(vsb) > 0,
                 "updateGeometries 未重算滚动范围（max=%d）",
                 XScrollBar_maximum(vsb));
    XQ_EQ_I64(XScrollBar_maximum(vsb), expectH - 50);

    /* ③ doItemsLayout 仍到达同一收口（迁移后的回归锁）。 */
    XScrollBar_setRange(vsb, 0, 0);
    XQ_EQ_I64(XScrollBar_maximum(vsb), 0);
    XAbstractItemView_doItemsLayout(&tv->m_base);
    XQ_EQ_I64(XScrollBar_maximum(vsb), expectH - 50);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== C1/C2：几何族覆写（2026-11-25） ==================== */

/**
 * @brief      XTableView 的六个几何族覆写（offset 两槽 / isIndexHidden /
 *             selectedIndexes / setSelection / visualRegionForSelection）
 *             在 **6×3 + 隐藏一行一列** 的模型上逐条对齐 Qt 语义。
 * @details    Qt 依据：
 *             - `horizontalOffset/verticalOffset`（qtableview.h:121/122；
 *               qtableview.cpp:1720-1724/1734-1738 = 表头 offset）；
 *             - `isIndexHidden`（qtableview.h:139；:3407-3419 = 行/列隐藏 ∨
 *               span 非原点）；
 *             - `selectedIndexes`（qtableview.h:127；:2226-2239 = 选中集
 *               过滤隐藏）；
 *             - `setSelection(rect, flags)`（qtableview.h:125；:2002-2115 =
 *               两角 indexAt → 有效性/可用位门 → select(矩形, flags)）；
 *             - `visualRegionForSelection`（qtableview.h:126；:2132-2220 =
 *               选区矩形的可视区域，裁到视口）。
 *             锁「正常值 + 边界值」：越界索引不隐藏；空选择/出内容区的
 *             矩形不改选区、可视区域返回空；容量语义（maxCount 截断但
 *             返回总数）。
 */
XQ_TEST(XTableView, geometryPrimitiveOverrides)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemSelectionModel* sm;
    XScrollBar* vbar;
    XScrollBar* hbar;
    XRect region;
    XRect r00;
    XRect r02;
    XRect r20;
    XRect r22;
    int rows[32];
    int cols[32];
    int n;
    int i;
    int gridAdjust;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 6, 3);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_resize((XWidget*)tv, 400, 300);
    sm = tv->m_base.m_selectionModel;
    XQ_REQUIRE(sm != NULL);
    vbar = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)tv);
    hbar = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)tv);
    XQ_REQUIRE(vbar != NULL && hbar != NULL);
    XTableView_setRowHidden(tv, 1, true);
    XTableView_setColumnHidden(tv, 1, true);
    gridAdjust = XTableView_showGrid(tv) ? 1 : 0;

    /* ⓪ 六槽在 XTableView 上注册且与基类不同址（真实函数指针类型比较）。 */
    {
        void* mine;
        void* base;
        mine = (void*)XClassGetVirtualFunc(
            tv, EXAbstractItemView_IsIndexHidden,
            bool (*)(const XAbstractItemView*, int, int));
        base = (void*)XClass_Parent(XAbstractItemView,
                                    EXAbstractItemView_IsIndexHidden,
                                    bool (*)(const XAbstractItemView*, int,
                                             int));
        XQ_CHECK_MSG(mine != NULL && mine != base,
                     "XTableView 未注册 isIndexHidden 覆写");
        mine = (void*)XClassGetVirtualFunc(
            tv, EXAbstractItemView_SelectedIndexes,
            int (*)(const XAbstractItemView*, int*, int*, int));
        base = (void*)XClass_Parent(
            XAbstractItemView, EXAbstractItemView_SelectedIndexes,
            int (*)(const XAbstractItemView*, int*, int*, int));
        XQ_CHECK_MSG(mine != NULL && mine != base,
                     "XTableView 未注册 selectedIndexes 覆写");
        mine = (void*)XClassGetVirtualFunc(
            tv, EXAbstractItemView_SetSelection,
            void (*)(XAbstractItemView*, int, int, int, int, int));
        base = (void*)XClass_Parent(
            XAbstractItemView, EXAbstractItemView_SetSelection,
            void (*)(XAbstractItemView*, int, int, int, int, int));
        XQ_CHECK_MSG(mine != NULL && mine != base,
                     "XTableView 未注册 setSelection 覆写");
        mine = (void*)XClassGetVirtualFunc(
            tv, EXAbstractItemView_VisualRegionForSelection,
            bool (*)(const XAbstractItemView*, XRect*));
        base = (void*)XClass_Parent(
            XAbstractItemView, EXAbstractItemView_VisualRegionForSelection,
            bool (*)(const XAbstractItemView*, XRect*));
        XQ_CHECK_MSG(mine != NULL && mine != base,
                     "XTableView 未注册 visualRegionForSelection 覆写");
        mine = (void*)XClassGetVirtualFunc(
            tv, EXAbstractItemView_HorizontalOffset,
            int (*)(const XAbstractItemView*));
        base = (void*)XClass_Parent(XAbstractItemView,
                                    EXAbstractItemView_HorizontalOffset,
                                    int (*)(const XAbstractItemView*));
        XQ_CHECK_MSG(mine != NULL && mine != base,
                     "XTableView 未注册 horizontalOffset 覆写");
        mine = (void*)XClassGetVirtualFunc(
            tv, EXAbstractItemView_VerticalOffset,
            int (*)(const XAbstractItemView*));
        base = (void*)XClass_Parent(XAbstractItemView,
                                    EXAbstractItemView_VerticalOffset,
                                    int (*)(const XAbstractItemView*));
        XQ_CHECK_MSG(mine != NULL && mine != base,
                     "XTableView 未注册 verticalOffset 覆写");
    }

    /* ① 偏移：未滚动 = 0；滚动条值 = 偏移（C1：Qt 表头 offset 同源）。 */
    XQ_EQ_I64(XAbstractItemView_horizontalOffset_base(&tv->m_base), 0);
    XQ_EQ_I64(XAbstractItemView_verticalOffset_base(&tv->m_base), 0);
    XScrollBar_setRange(hbar, 0, 500);
    XScrollBar_setValue(hbar, 37);
    XScrollBar_setRange(vbar, 0, 500);
    XScrollBar_setValue(vbar, 53);
    XQ_EQ_I64(XAbstractItemView_horizontalOffset_base(&tv->m_base), 37);
    XQ_EQ_I64(XAbstractItemView_verticalOffset_base(&tv->m_base), 53);
    XScrollBar_setValue(hbar, 0);
    XScrollBar_setValue(vbar, 0);

    /* ② isIndexHidden：行隐藏/列隐藏/span 非原点；越界安全 false。 */
    XQ_CHECK(!XAbstractItemView_isIndexHidden_base(&tv->m_base, 0, 0));
    XQ_CHECK(XAbstractItemView_isIndexHidden_base(&tv->m_base, 1, 0));
    XQ_CHECK(XAbstractItemView_isIndexHidden_base(&tv->m_base, 0, 1));
    XQ_CHECK(!XAbstractItemView_isIndexHidden_base(&tv->m_base, 99, 0));
    XQ_CHECK(!XAbstractItemView_isIndexHidden_base(&tv->m_base, -1, 0));
    /* span (3,0)-(4,2)：原点不隐藏、覆盖格隐藏（qtableview.cpp:3413-3418）。 */
    XTableView_setSpan(tv, 3, 0, 2, 3);
    XQ_CHECK(!XAbstractItemView_isIndexHidden_base(&tv->m_base, 3, 0));
    XQ_CHECK(XAbstractItemView_isIndexHidden_base(&tv->m_base, 3, 2));
    XQ_CHECK(XAbstractItemView_isIndexHidden_base(&tv->m_base, 4, 0));
    XTableView_clearSpans(tv);

    /* ③ selectedIndexes：6×3 全选 = 18；隐藏行 1（3 格）+ 隐藏列 1（6 格）
       − 重叠 (1,1) 1 格 ⇒ 可见 10（Qt :2232-2236 的过滤同口径）。 */
    XQ_REQUIRE(XItemSelectionModel_selectSelection(
        sm, 0, 0, 5, 2, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 18);
    n = XAbstractItemView_selectedIndexes_base(&tv->m_base, rows, cols, 32);
    XQ_EQ_I64(n, 10);
    for (i = 0; i < n; ++i) {
        XQ_CHECK_MSG(rows[i] != 1, "隐藏行 1 的格未被过滤（第 %d 项）", i);
        XQ_CHECK_MSG(cols[i] != 1, "隐藏列 1 的格未被过滤（第 %d 项）", i);
    }
    /* 容量语义：maxCount=4 ⇒ 只写 4 项，返回总数 10。 */
    XQ_EQ_I64(XAbstractItemView_selectedIndexes_base(&tv->m_base, rows, cols,
                                                     4),
              10);
    XQ_EQ_I64(XAbstractItemView_selectedIndexes_base(&tv->m_base, NULL, NULL,
                                                     0),
              10);
    /* 空选择 ⇒ 0（dest 数组可为 NULL）。 */
    XQ_CHECK(XItemSelectionModel_clearSelection(sm));
    XQ_EQ_I64(XAbstractItemView_selectedIndexes_base(&tv->m_base, NULL, NULL,
                                                     0),
              0);

    /* ④ setSelection(rect, flags)：rect 覆盖第 0 行三段（含隐藏列 1 的位置）
       ⇒ 选区范围 (0,0)-(0,2) 共 3 格（Qt 不跳过隐藏格，只按矩形施选），
       再经 selectedIndexes 过滤后 2 格。 */
    r00 = XTableView_visualRect(tv, 0, 0);
    r02 = XTableView_visualRect(tv, 0, 2);
    XAbstractItemView_setSelection_base(
        &tv->m_base, r00.x, r00.y, r02.x + r02.width - r00.x, r00.height,
        XItemSelectionModelSelectionFlag_ClearAndSelect);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 3);
    XQ_EQ_I64(XAbstractItemView_selectedIndexes_base(&tv->m_base, NULL, NULL,
                                                     0),
              2);
    /* 出内容区的矩形（dest 越界）⇒ 两角 indexAt 失败 ⇒ 选区不变。 */
    XAbstractItemView_setSelection_base(
        &tv->m_base, 10000, 10000, 10, 10,
        XItemSelectionModelSelectionFlag_ClearAndSelect);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 3);
    /* 负坐标（行头区外）同理不改。 */
    XAbstractItemView_setSelection_base(
        &tv->m_base, -20, -20, 5, 5,
        XItemSelectionModelSelectionFlag_ClearAndSelect);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 3);
    /* 宽高 0 的退化矩形 = 单格（Qt QRect 端点口径 ⇒ 只选 (0,0)）。 */
    XAbstractItemView_setSelection_base(
        &tv->m_base, r00.x, r00.y, 0, 0,
        XItemSelectionModelSelectionFlag_ClearAndSelect);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));

    /* ⑤ visualRegionForSelection：单格选区 = 该格可视矩形（网格线 1px 口径）；
       跨隐藏行/列的范围 ⇒ 包络仍覆盖整段（包络语义，头注已登记）。 */
    XQ_CHECK(XAbstractItemView_visualRegionForSelection_base(&tv->m_base,
                                                             &region));
    XQ_EQ_I64(region.x, XTableView_columnViewportPosition(tv, 0));
    XQ_EQ_I64(region.y, XTableView_rowViewportPosition(tv, 0));
    XQ_EQ_I64(region.width, XTableView_columnWidth(tv, 0) - gridAdjust);
    XQ_EQ_I64(region.height, XTableView_rowHeight(tv, 0) - gridAdjust);
    /* 选中 (0,0)-(2,2)（含隐藏行 1 / 隐藏列 1）⇒ 包络从 (0,0) 到 (2,2) 右下。 */
    XQ_REQUIRE(XItemSelectionModel_selectSelection(
        sm, 0, 0, 2, 2, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_CHECK(XAbstractItemView_visualRegionForSelection_base(&tv->m_base,
                                                             &region));
    r20 = XTableView_visualRect(tv, 2, 0);
    r22 = XTableView_visualRect(tv, 2, 2);
    XQ_EQ_I64(region.x, XTableView_columnViewportPosition(tv, 0));
    XQ_EQ_I64(region.y, XTableView_rowViewportPosition(tv, 0));
    XQ_CHECK_MSG(region.width >= r22.x + r22.width - r00.x - gridAdjust,
                 "包络宽未覆盖末列（w=%d）", region.width);
    XQ_CHECK_MSG(region.height >= r20.y + r20.height - r00.y - gridAdjust,
                 "包络高未覆盖末行（h=%d）", region.height);
    /* 空选择 ⇒ false（空区域）。 */
    XQ_CHECK(XItemSelectionModel_clearSelection(sm));
    XQ_CHECK(!XAbstractItemView_visualRegionForSelection_base(&tv->m_base,
                                                              &region));

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== ⑩ H1/H2：大行号的隐藏/行高/绘制（2026-11-25） ======== */

/** @brief 40000 行视图的隐藏表/行高表不得因 int16 计数而堆破坏：
 *         两次 indexAt、两次 grab、末行 setRowHidden/setRowHeight 全部安全
 *         且生效（终审 high：旧 int16 计数回绕 ⇒ 负偏移 XMemset 堆损坏）。 */
XQ_TEST(XTableView, hugeRowCountHiddenAndHeights)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XImage* img;
    int row = -1;
    int col = -1;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 40000, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_resize((XWidget*)tv, 200, 120);

    /* ① 两次绘制 + 两次命中：旧实现第二次即 free(): invalid pointer。 */
    img = XWidget_grab((XWidget*)tv);
    XQ_CHECK(img != NULL);
    if (img) XClassDelete((XClass*)img);
    img = XWidget_grab((XWidget*)tv);
    XQ_CHECK(img != NULL);
    if (img) XClassDelete((XClass*)img);
    (void)XAbstractItemView_indexAt_base(&tv->m_base, 5, 5, &row, &col);
    (void)XAbstractItemView_indexAt_base(&tv->m_base, 5, 5, &row, &col);

    /* ② 末行隐藏：计数不再回绕，状态回读正确。 */
    XTableView_setRowHidden(tv, 39999, true);
    XQ_CHECK(XTableView_isRowHidden(tv, 39999));
    XTableView_setRowHidden(tv, 39999, false);
    XQ_CHECK(!XTableView_isRowHidden(tv, 39999));

    /* ③ 末行行高覆写：写入生效（旧实现越界写堆且回读恒为缺省）。 */
    XTableView_setRowHeight(tv, 39999, 50);
    XQ_EQ_I64(XTableView_rowHeight(tv, 39999), 50);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ==================== G3a~G3d：终审对齐（2026-11-25） ==================== */

/* ---- G3a 夹具：setSelectionModel 两虚槽探针 ---- */

XCLASS_DEFINE_BEGING(XQSelModelProbeView)
XCLASS_DEFINE_EXTEND_END(XQSelModelProbeView, XTableView)

/** @brief setSelectionModel 回调探针（selectionChanged / currentChanged）。 */
typedef struct XQSelModelProbeView
{
    XTableView m_base;   /**< 基类成员；必须是第一个。 */
    int m_selHits;       /**< selectionChanged 覆写命中次数。 */
    int m_curHits;       /**< currentChanged 覆写命中次数。 */
    int m_curRow;        /**< 最近一次新当前行（-9=无）。 */
    int m_curCol;        /**< 最近一次新当前列（-9=无）。 */
    int m_prevRow;       /**< 最近一次旧当前行（-9=无）。 */
    int m_prevCol;       /**< 最近一次旧当前列（-9=无）。 */
} XQSelModelProbeView;

static void xqSelModelProbe_selectionChanged(XQSelModelProbeView* self)
{
    if (!self) return;
    ++self->m_selHits;
    XClass_Parent(XTableView, EXAbstractItemView_SelectionChanged,
                  void (*)(XAbstractItemView*))(&self->m_base.m_base);
}

static void xqSelModelProbe_currentChanged(XQSelModelProbeView* self,
                                           int curRow, int curCol,
                                           int prevRow, int prevCol)
{
    if (!self) return;
    ++self->m_curHits;
    self->m_curRow = curRow;
    self->m_curCol = curCol;
    self->m_prevRow = prevRow;
    self->m_prevCol = prevCol;
    XClass_Parent(XTableView, EXAbstractItemView_CurrentChanged,
                  void (*)(XAbstractItemView*, int, int, int, int))(
        &self->m_base.m_base, curRow, curCol, prevRow, prevCol);
}

static XVtable* XQSelModelProbeView_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQSelModelProbeView)
    XVTABLE_INHERIT_XCLASS(XTableView);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SelectionChanged,
                             xqSelModelProbe_selectionChanged);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_CurrentChanged,
                             xqSelModelProbe_currentChanged);
    return XVTABLE_DEFAULT;
}

static XQSelModelProbeView* XQSelModelProbeView_create(void)
{
    XQSelModelProbeView* v = (XQSelModelProbeView*)XMemory_malloc(
        sizeof(XQSelModelProbeView), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!v) return NULL;
    XTableView_init(&v->m_base, NULL, 0);
    XClassSetVtable(v, XQSelModelProbeView);
    v->m_selHits = 0;
    v->m_curHits = 0;
    v->m_curRow = -9;
    v->m_curCol = -9;
    v->m_prevRow = -9;
    v->m_prevCol = -9;
    Set_Class_Memory(v, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(v, true);
    return v;
}

/**
 * @brief G3a：setSelectionModel 换挂**预置非空选择/当前项**的外部选择模型
 *        后，视图当前项与双表头高亮同步，且按 Qt 回调两虚槽。
 * @details Qt 依据：`QAbstractItemView::setSelectionModel`
 *          （qabstractitemview.cpp:790-828）：换模型前取旧当前
 *          （:803-808），换连信号（:813-823），末尾
 *          `selectionChanged(新选择, 旧选择)`（:825）与
 *          `currentChanged(新当前, 旧当前)`（:826）。
 *          本库选择信号**无载荷** ⇒ selectionChanged 走无参虚槽；
 *          currentChanged 用既有四 int 载荷；视图自存当前项，故先把新模型
 *          的 currentIndex 同步回 m_currentRow/Col（表头高亮数据源随
 *          双表头换挂 + currentChanged 覆写失效刷新）。
 */
XQ_TEST(XTableView, setSelectionModelSyncsCurrentAndHeader)
{
    XQSelModelProbeView* v = XQSelModelProbeView_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemSelectionModel* ext;
    XHeaderView* hh;
    XHeaderView* vh;
    XImage* img;
    int row = -9;
    int col = -9;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 3);
    XAbstractItemView_setModel_base(&v->m_base.m_base, m);
    XWidget_resize((XWidget*)v, 320, 200);
    XTableView_setVerticalHeaderVisible(&v->m_base, true);
    XTableView_setVerticalHeaderWidth(&v->m_base, 50);
    hh = XTableView_horizontalHeader(&v->m_base);
    vh = XTableView_verticalHeader(&v->m_base);
    XQ_REQUIRE(hh != NULL && vh != NULL);

    /* 旧当前 (0,0) 由视图自身选择模型持有（换挂时作为「旧当前」）。 */
    XAbstractItemView_setCurrentIndex(&v->m_base.m_base, 0, 0);

    /* 预置外部选择模型：选中并当前 (1,1)。 */
    ext = XItemSelectionModel_create();
    XQ_REQUIRE(ext != NULL);
    XItemSelectionModel_setModel(ext, m);
    XQ_CHECK(XItemSelectionModel_selectSelection(
        ext, 1, 1, 1, 1, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XItemSelectionModel_setCurrentIndex(ext, 1, 1,
                                        XItemSelectionModelSelectionFlag_NoUpdate);
    v->m_selHits = 0;
    v->m_curHits = 0;

    XAbstractItemView_setSelectionModel(&v->m_base.m_base, ext);

    /* ① 视图当前项同步新模型的当前索引。 */
    XQ_CHECK(XAbstractItemView_currentIndex(&v->m_base.m_base, &row, &col));
    XQ_EQ_I64(row, 1);
    XQ_EQ_I64(col, 1);
    /* ② 两虚槽各回调一次；currentChanged 实参 = (新当前, 旧当前)。 */
    XQ_EQ_I64(v->m_selHits, 1);
    XQ_EQ_I64(v->m_curHits, 1);
    XQ_EQ_I64(v->m_curRow, 1);
    XQ_EQ_I64(v->m_curCol, 1);
    XQ_EQ_I64(v->m_prevRow, 0);
    XQ_EQ_I64(v->m_prevCol, 0);
    /* ③ 双表头换挂同一借用指针 + 高亮像素（预置选区换挂即呈现）。 */
    XQ_CHECK(XHeaderView_selectionModel(hh) == ext);
    XQ_CHECK(XHeaderView_selectionModel(vh) == ext);
    img = XWidget_grab((XWidget*)v);
    XQ_REQUIRE(img != NULL);
    XQ_EQ_I64(XImage_pixel(img, 200, 8), 0xFF308CC6u); /* 水平段 1 相交。 */
    XQ_CHECK(XImage_pixel(img, 90, 8) != 0xFF308CC6u); /* 段 0 未选。 */
    XQ_EQ_I64(XImage_pixel(img, 25, 56), 0xFF308CC6u); /* 行号列行 1。 */
    XQ_CHECK(XImage_pixel(img, 25, 32) != 0xFF308CC6u); /* 行 0 未选。 */
    XClassDelete((XClass*)img);

    /* ④ NULL 入参 = **无效入参**（〔2026-11-27 view-base〕对齐 Qt
     *    qabstractitemview.cpp:792-793：`Q_ASSERT(selectionModel)`，且 :792
     *    的 `###` 注释写明意图「保持原选择模型」）⇒ **状态零变化**：模型仍
     *    是 ext、当前项仍是 (1,1)、两虚槽不再回调。旧「NULL ⇒ 懒创建空
     *    模型」不是 Qt 语义，已作废（锁见
     *    XAbstractItemViewAlignTest.setSelectionModelOwnership）。 */
    XAbstractItemView_setSelectionModel(&v->m_base.m_base, NULL);
    XQ_CHECK(XAbstractItemView_selectionModel(&v->m_base.m_base) == ext);
    XQ_CHECK(XAbstractItemView_currentIndex(&v->m_base.m_base, &row, &col));
    XQ_EQ_I64(row, 1);
    XQ_EQ_I64(col, 1);
    XQ_EQ_I64(v->m_selHits, 1);
    XQ_EQ_I64(v->m_curHits, 1);
    XQ_CHECK(v->m_curRow == 1 && v->m_curCol == 1);
    /* 双表头仍登记同一借用指针（NULL 不换模型）。 */
    XQ_CHECK(XHeaderView_selectionModel(hh) == ext);
    XQ_CHECK(XHeaderView_selectionModel(vh) == ext);

    XClassDelete((XClass*)v);
    /* 〔2026-11-27 view-base 所有权〕外部选择模型为**借用**（Qt
     * qabstractitemview.cpp:782-786：由应用负责删除）⇒ 视图析构不删，
     * 用例必须自删；否则每跑一遍漏一个 XItemSelectionModel（该用例实测
     * 堆增 +2688 字节，含视图为它登记的信号连接）。 */
    XClassDelete((XClass*)ext);
    XClassDelete((XClass*)m);
}

/**
 * @brief      〔2026-12-03 Qt 6.8 对齐〕模型 destroyed ⇒ 视图自建选择模型
 *             deleteLater（投递执行后销毁、视图指针清空），双表头裸借用
 *             指针同步清空（Qt 表头 QPointer 语义，qabstractitemview_p.h:333）。
 * @details    对齐依据 qabstractitemview.cpp:759-768：
 *             `new QItemSelectionModel(d->model, this)` +
 *             `connect(model, &QAbstractItemModel::destroyed,
 *                      selection_model, &QItemSelectionModel::deleteLater)`。
 *             本库表头存裸指针 ⇒ 由 setSelectionModel 覆写挂 destroyed 槽
 *             清空，否则模型销毁后 paintSection 读悬垂选择模型。
 */
XQ_TEST(XTableView, modelDestroyReleasesSelectionModel)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemSelectionModel* sm;
    XHeaderView* hh;
    XHeaderView* vh;
    XObject* probe;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    hh = XTableView_horizontalHeader(tv);
    vh = XTableView_verticalHeader(tv);
    XQ_REQUIRE(hh != NULL && vh != NULL);
    sm = XAbstractItemView_selectionModel(&tv->m_base);
    XQ_REQUIRE(sm != NULL);
    XQ_CHECK(XHeaderView_selectionModel(hh) == sm);
    XQ_CHECK(XHeaderView_selectionModel(vh) == sm);
    probe = XObject_create();
    XQ_REQUIRE(probe != NULL);
    g_tvOldHeaderDestroyed = 0;
    XObject_connect((XObject*)sm, XSignal(XObject_destroyed_signal), probe,
                    xqTv_destroyedSlot, XConnectionType_Direct);

    /* 外部模型析构 ⇒ 自建选择模型 deleteLater（尚未执行）。 */
    XClassDelete((XClass*)m);
    m = NULL;
    XQ_EQ_I64(g_tvOldHeaderDestroyed, 0);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(g_tvOldHeaderDestroyed, 1);
    XQ_CHECK_MSG(XAbstractItemView_selectionModel(&tv->m_base) == NULL,
                 "模型销毁后视图选择模型指针清空（deleteLater 收口）");
    XQ_CHECK_MSG(XHeaderView_selectionModel(hh) == NULL,
                 "模型销毁后水平表头不持悬垂选择模型");
    XQ_CHECK_MSG(XHeaderView_selectionModel(vh) == NULL,
                 "模型销毁后垂直表头不持悬垂选择模型");

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)probe);
}

/* ---- G3b 夹具：IsIndexHidden / IndexAt 覆写探针 ---- */

XCLASS_DEFINE_BEGING(XQSelEntryProbeView)
XCLASS_DEFINE_EXTEND_END(XQSelEntryProbeView, XTableView)

typedef struct XQSelEntryProbeView
{
    XTableView m_base; /**< 基类成员；必须是第一个。 */
    int m_hideRow;     /**< >=0：该行在 isIndexHidden 覆写里恒隐藏。 */
    int m_hiddenHits;  /**< isIndexHidden 覆写命中次数。 */
    int m_fixedAt;     /**< 1=indexAt 覆写恒返回 (2,2)。 */
    int m_indexAtHits; /**< indexAt 覆写命中次数。 */
} XQSelEntryProbeView;

static bool xqSelEntryProbe_isIndexHidden(const XQSelEntryProbeView* self,
                                          int row, int col)
{
    XQSelEntryProbeView* probe = (XQSelEntryProbeView*)self;
    if (!probe) return false;
    ++probe->m_hiddenHits;
    if (self->m_hideRow >= 0 && row == self->m_hideRow) return true;
    return XClass_Parent(XTableView, EXAbstractItemView_IsIndexHidden,
                         bool (*)(const XAbstractItemView*, int, int))(
        &self->m_base.m_base, row, col);
}

static bool xqSelEntryProbe_indexAt(const XQSelEntryProbeView* self, int x,
                                    int y, int* outRow, int* outCol)
{
    XQSelEntryProbeView* probe = (XQSelEntryProbeView*)self;
    if (!probe) return false;
    ++probe->m_indexAtHits;
    if (probe->m_fixedAt) {
        if (outRow) *outRow = 2;
        if (outCol) *outCol = 2;
        return true;
    }
    return XClass_Parent(XTableView, EXAbstractItemView_IndexAt,
                         bool (*)(const XAbstractItemView*, int, int, int*,
                                  int*))(&self->m_base.m_base, x, y, outRow,
                                         outCol);
}

static XVtable* XQSelEntryProbeView_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQSelEntryProbeView)
    XVTABLE_INHERIT_XCLASS(XTableView);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_IsIndexHidden,
                             xqSelEntryProbe_isIndexHidden);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_IndexAt,
                             xqSelEntryProbe_indexAt);
    return XVTABLE_DEFAULT;
}

static XQSelEntryProbeView* XQSelEntryProbeView_create(void)
{
    XQSelEntryProbeView* v = (XQSelEntryProbeView*)XMemory_malloc(
        sizeof(XQSelEntryProbeView), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!v) return NULL;
    XTableView_init(&v->m_base, NULL, 0);
    XClassSetVtable(v, XQSelEntryProbeView);
    v->m_hideRow = -1;
    v->m_hiddenHits = 0;
    v->m_fixedAt = 0;
    v->m_indexAtHits = 0;
    Set_Class_Memory(v, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(v, true);
    return v;
}

/**
 * @brief G3b：XTableView 的 selectedIndexes / setSelection 改走公开虚入口后，
 *        派生视图覆写 IsIndexHidden / IndexAt 即被使用。
 * @details Qt 依据：`QTableView::selectedIndexes`（qtableview.cpp:
 *          2226-2239）逐项 `!isIndexHidden(index) && index.parent()==root`；
 *          `QTableView::setSelection`（:2002-2115）两角用虚函数
 *          `indexAt()`（:2005-2010）。
 *          〔2026-11-25 H0c〕「根过滤」已撤回（原判据恒真=空过滤，见
 *          XTableView.c 的 VXTableView_selectedIndexes 头注与台账 G3b 行）；
 *          该口径的回归锁在 `XTableView.selectedIndexesIgnoresTreeParent`。
 */
XQ_TEST(XTableView, selectionPrimitivesUseVirtualEntries)
{
    XQSelEntryProbeView* v = XQSelEntryProbeView_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemSelectionModel* sm;
    XRect r00;
    int rows[16];
    int cols[16];
    int n;
    int i;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 6, 3);
    XAbstractItemView_setModel_base(&v->m_base.m_base, m);
    XWidget_resize((XWidget*)v, 400, 300);
    sm = XAbstractItemView_selectionModel(&v->m_base.m_base);
    XQ_REQUIRE(sm != NULL);

    /* ① selectedIndexes 使用 IsIndexHidden 覆写：覆写隐藏行 1 ⇒ 4 选中
       只留 3（缺省口径会给 4）。 */
    XQ_REQUIRE(XItemSelectionModel_selectSelection(
        sm, 0, 0, 3, 0, XItemSelectionModelSelectionFlag_ClearAndSelect));
    v->m_hideRow = 1;
    v->m_hiddenHits = 0;
    n = XAbstractItemView_selectedIndexes_base(&v->m_base.m_base, rows, cols,
                                               16);
    XQ_EQ_I64(n, 3);
    for (i = 0; i < n; ++i)
        XQ_CHECK_MSG(rows[i] != 1, "覆写的 isIndexHidden 未生效（第 %d 项）", i);
    XQ_CHECK_MSG(v->m_hiddenHits >= 4,
                 "selectedIndexes 应经 IsIndexHidden 虚入口逐项判定（hits=%d）",
                 v->m_hiddenHits);
    /* 撤销覆写 ⇒ 缺省口径 4 项（回归）。 */
    v->m_hideRow = -1;
    XQ_EQ_I64(XAbstractItemView_selectedIndexes_base(&v->m_base.m_base, rows,
                                                     cols, 16),
              4);

    /* ② setSelection 两角使用 IndexAt 覆写：恒返回 (2,2) ⇒ 只选 (2,2)。 */
    v->m_fixedAt = 1;
    v->m_indexAtHits = 0;
    XQ_CHECK(XItemSelectionModel_clearSelection(sm));
    XAbstractItemView_setSelection_base(
        &v->m_base.m_base, 5, 5, 10, 10,
        XItemSelectionModelSelectionFlag_ClearAndSelect);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 2));
    XQ_CHECK_MSG(v->m_indexAtHits >= 2,
                 "setSelection 两角应经 IndexAt 虚入口（hits=%d）",
                 v->m_indexAtHits);

    /* ③ 撤销覆写 ⇒ 缺省命中路径零回归：单格矩形只选该格。 */
    v->m_fixedAt = 0;
    XQ_CHECK(XItemSelectionModel_clearSelection(sm));
    r00 = XTableView_visualRect(&v->m_base, 0, 0);
    XAbstractItemView_setSelection_base(
        &v->m_base.m_base, r00.x, r00.y, r00.width, r00.height,
        XItemSelectionModelSelectionFlag_ClearAndSelect);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/**
 * @brief      〔2026-11-25 G 批终审 H0c〕selectedIndexes **不做**树形父级
 *             过滤（坐标型选择模型承载不了父级身份），并锁住「G3b 旧过滤
 *             判据恒真」的证据。
 * @details    G3b 曾宣称「视图根为模型根 (-1,-1) 时滤掉非根级项」。实读：
 *             `XAbstractItemModel_parent` 只在**根级节点**（parentId==-1）里
 *             按 (row,col) 查（实现 `xaim_findNode(self, -1, row, col)`，
 *             XAbstractItemModel.c:989-1001；头注 XAbstractItemModel.h:
 *             701-712）⇒ 任何非根级坐标都返回 -1 ⇒ 「父为根」恒真，过滤是
 *             空的（已删，见 XTableView.c 的 VXTableView_selectedIndexes 头注）。
 *             选择模型只存 `(row<<32)|col` 坐标键（XItemSelectionModel.h:150）
 *             ⇒ 选区里没有父级身份；树节点 (row,col) 是相对父的坐标，同一
 *             (row,col) 可同时是根级行与某父下的子节点 ⇒ `parentIndex`
 *             （.c:936-969）无从为选中坐标解出真父。
 *             本库口径：selectedIndexes 返回全部选中坐标（仅 IsIndexHidden
 *             过滤）。本用例：
 *             ① 真树（根级行 0 下挂子节点 (0,0)）下 `parentIndex` 给出有效
 *                父 ⇒ 树是真的（若将来能过滤，这里有可滤对象）；
 *             ② 同一 (row,col) 的根级坐标 `parent()` 仍 -1（旧判据恒真）；
 *             ③ 选中 (0,0) ⇒ selectedIndexes 仍返回它（**不**被父级过滤）；
 *             ④ 设根 (0,0) 后选中 (0,0) 仍返回（Qt 侧 parent==root 恒真）。
 */
XQ_TEST(XTableView, selectedIndexesIgnoresTreeParent)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemSelectionModel* sm;
    XModelIndex rootIdx;
    XModelIndex childIdx;
    XModelIndex parentIdx;
    int rows[16];
    int cols[16];
    int n;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 2, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_resize((XWidget*)tv, 200, 120);

    /* 树：根级 (0,0) 下挂子节点 (0,0)（坐标相同、父不同 ⇒ 坐标不可区分）。 */
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, NULL, 0, 0) >= 0);
    rootIdx = XAbstractItemModel_indexTree(m, 0, 0, NULL);
    XQ_REQUIRE(XModelIndex_isValid(&rootIdx));
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 0, 0) >= 0);
    childIdx = XAbstractItemModel_indexTree(m, 0, 0, &rootIdx);
    XQ_REQUIRE(XModelIndex_isValid(&childIdx));

    /* ① 子节点有真父（树是真的）。 */
    parentIdx = XAbstractItemModel_parentIndex(m, &childIdx);
    XQ_CHECK_MSG(XModelIndex_isValid(&parentIdx),
                 "子节点 parentIndex 应为有效父（树模型前提）");
    XQ_EQ_I64(XModelIndex_row(&parentIdx), 0);
    XQ_EQ_I64(XModelIndex_column(&parentIdx), 0);

    /* ② 旧判据 `parent()` 对根级坐标恒 -1（正是「过滤恒真」的来源）。 */
    XQ_EQ_I64(XAbstractItemModel_parent(m, 0, 0), -1);

    /* ③ 选中 (0,0) ⇒ 不被父级过滤掉（本库口径：无树形过滤）。 */
    sm = XAbstractItemView_selectionModel(&tv->m_base);
    XQ_REQUIRE(sm != NULL);
    XQ_REQUIRE(XItemSelectionModel_selectSelection(
        sm, 0, 0, 0, 0, XItemSelectionModelSelectionFlag_ClearAndSelect));
    n = XAbstractItemView_selectedIndexes_base(&tv->m_base, rows, cols, 16);
    XQ_EQ_I64(n, 1);
    XQ_CHECK(rows[0] == 0 && cols[0] == 0);

    /* ④ 设根 (0,0)：选中该根子项仍返回（Qt 侧 parent==root 恒真）。 */
    XAbstractItemView_setRootIndex(&tv->m_base, 0, 0);
    n = XAbstractItemView_selectedIndexes_base(&tv->m_base, rows, cols, 16);
    XQ_EQ_I64(n, 1);
    XQ_CHECK(rows[0] == 0 && cols[0] == 0);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/**
 * @brief G3c：visualRegionForSelection 对**选区包含原点的合并区间**追整个
 *        span 的可视矩形（Qt visualSpanRect），被覆盖格单独选中不扩张。
 * @details Qt 依据：`QTableView::visualRegionForSelection`
 *          （qtableview.cpp:2206-2214）`range.contains(s->top(), s->left())`
 *          ⇒ `selectionRegion += d->visualSpanRect(*s)`；visualSpanRect 见
 *          qtableview.cpp:863-881（原点位置 + 跨距累计，隐藏段 0 宽高）。
 */
XQ_TEST(XTableView, visualRegionIncludesSpan)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemSelectionModel* sm;
    XRect region;
    int gridAdjust;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 4, 4);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_resize((XWidget*)tv, 400, 300);
    sm = tv->m_base.m_selectionModel;
    XQ_REQUIRE(sm != NULL);
    gridAdjust = XTableView_showGrid(tv) ? 1 : 0;

    /* 2×2 合并区间，原点 (1,1)。 */
    XTableView_setSpan(tv, 1, 1, 2, 2);
    XQ_REQUIRE(XItemSelectionModel_selectSelection(
        sm, 1, 1, 1, 1, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_CHECK(XAbstractItemView_visualRegionForSelection_base(&tv->m_base,
                                                             &region));
    /* 选中原点 ⇒ 区域覆盖整段 2×2（不是单格）。 */
    XQ_EQ_I64(region.x, XTableView_columnViewportPosition(tv, 1));
    XQ_EQ_I64(region.y, XTableView_rowViewportPosition(tv, 1));
    XQ_EQ_I64(region.width,
              XTableView_columnWidth(tv, 1) + XTableView_columnWidth(tv, 2) -
                  gridAdjust);
    XQ_EQ_I64(region.height,
              XTableView_rowHeight(tv, 1) + XTableView_rowHeight(tv, 2) -
                  gridAdjust);

    /* 选中被覆盖格 (2,2) ⇒ 不扩张（Qt 的原点门）。 */
    XQ_REQUIRE(XItemSelectionModel_selectSelection(
        sm, 2, 2, 2, 2, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_CHECK(XAbstractItemView_visualRegionForSelection_base(&tv->m_base,
                                                             &region));
    XQ_EQ_I64(region.x, XTableView_columnViewportPosition(tv, 2));
    XQ_EQ_I64(region.y, XTableView_rowViewportPosition(tv, 2));
    XQ_EQ_I64(region.width, XTableView_columnWidth(tv, 2) - gridAdjust);
    XQ_EQ_I64(region.height, XTableView_rowHeight(tv, 2) - gridAdjust);

    /* 清除合并 + 选原点 ⇒ 回到单格口径（回归）。 */
    XTableView_clearSpans(tv);
    XQ_REQUIRE(XItemSelectionModel_selectSelection(
        sm, 1, 1, 1, 1, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_CHECK(XAbstractItemView_visualRegionForSelection_base(&tv->m_base,
                                                             &region));
    XQ_EQ_I64(region.width, XTableView_columnWidth(tv, 1) - gridAdjust);
    XQ_EQ_I64(region.height, XTableView_rowHeight(tv, 1) - gridAdjust);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

/* ---- G3d 夹具：updateGeometries 覆写探针 ---- */

XCLASS_DEFINE_BEGING(XQGeomProbeView)
XCLASS_DEFINE_EXTEND_END(XQGeomProbeView, XTableView)

typedef struct XQGeomProbeView
{
    XTableView m_base; /**< 基类成员；必须是第一个。 */
    int m_geomHits;    /**< updateGeometries 覆写命中次数。 */
} XQGeomProbeView;

static void xqGeomProbe_updateGeometries(XQGeomProbeView* self)
{
    if (!self) return;
    ++self->m_geomHits;
    XClass_Parent(XTableView, EXAbstractItemView_UpdateGeometries,
                  void (*)(XAbstractItemView*))(&self->m_base.m_base);
}

static XVtable* XQGeomProbeView_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQGeomProbeView)
    XVTABLE_INHERIT_XCLASS(XTableView);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_UpdateGeometries,
                             xqGeomProbe_updateGeometries);
    return XVTABLE_DEFAULT;
}

static XQGeomProbeView* XQGeomProbeView_create(void)
{
    XQGeomProbeView* v = (XQGeomProbeView*)XMemory_malloc(
        sizeof(XQGeomProbeView), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!v) return NULL;
    XTableView_init(&v->m_base, NULL, 0);
    XClassSetVtable(v, XQGeomProbeView);
    v->m_geomHits = 0;
    Set_Class_Memory(v, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(v, true);
    return v;
}

/**
 * @brief G3d：表头 geometriesChanged/sectionCountChanged 的几何重算路由
 *        **updateGeometries 虚槽**——派生覆写后段数变化能调到它。
 * @details Qt 依据：QTableView 把表头 geometriesChanged 直接接到
 *          `QTableView::updateGeometries`（qtableview.cpp:1394-1395 /
 *          :1436-1437），sectionMoved/sectionCountChanged 则落
 *          columnMoved/rowMoved 与 columnCountChanged/rowCountChanged
 *          （:1386-1392 / :1426-1432）；本库把三条信号合并到同一个几何槽，
 *          统一经 updateGeometries 虚入口收口，收口本体是
 *          `QTableView::updateGeometries`（:2276-2340）；
 *          XTableView 覆写内已含 xtv_updateScrollRanges。
 */
XQ_TEST(XTableView, headerGeometryRoutesThroughUpdateGeometries)
{
    XQGeomProbeView* v = XQGeomProbeView_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XHeaderView* hh;
    int before;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 2, 3);
    XAbstractItemView_setModel_base(&v->m_base.m_base, m);
    XWidget_resize((XWidget*)v, 320, 200);
    hh = XTableView_horizontalHeader(&v->m_base);
    XQ_REQUIRE(hh != NULL);

    /* 覆写已注册且与 XTableView 槽不同址（真实函数指针比较）。 */
    {
        void (*mine)(XAbstractItemView*) = XClassGetVirtualFunc(
            v, EXAbstractItemView_UpdateGeometries,
            void (*)(XAbstractItemView*));
        void (*base)(XAbstractItemView*) = XClass_Parent(
            XTableView, EXAbstractItemView_UpdateGeometries,
            void (*)(XAbstractItemView*));
        XQ_CHECK_MSG(mine != NULL && (void*)mine != (void*)base,
                     "updateGeometries 覆写探针未挂上");
    }

    before = v->m_geomHits;
    /* 段数变化 ⇒ sectionCountChanged + geometriesChanged（XHeaderView.c:
     * 1904-1907）⇒ 两条表头信号都落 xtv_headerGeometrySlot。 */
    XHeaderView_setCount(hh, 5);
    XQ_CHECK_MSG(v->m_geomHits > before,
                 "表头段数变化应经 updateGeometries 虚槽（hits %d→%d）",
                 before, v->m_geomHits);

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/* ==================== 〔SP-03 2026-12-05〕根下子节点数据通道 ====================
 * Qt 依据：QTableView 的行列取数以 `model->index(row, column, d->root)`
 * 为父（qtableview.cpp:1292-1302 根转发 + 基类枚举）；子节点 row 是父内
 * 行号。本用例用「根下子行从 (5,0) 起」的子树锁 resizeColumnToContents
 * 的文本测量：顶层 20 个 'W'（宽），根下子节点 "a"/"b"（窄）⇒ 按根取数
 * 时列宽必须显著小于顶层宽文本；平面回退会量到顶层长文本而变宽。
 */
XQ_TEST(XTableView, setRootIndexChildDataFollowsRoot)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XModelIndex rootIdx;
    XModelIndex c5;
    XModelIndex c6;
    XString* s;
    XFont font;
    int wide;
    int narrow;
    int colW;
    XQ_REQUIRE(tv != NULL && m != NULL);
    XWidget_resize((XWidget*)tv, 480, 240);
    XAbstractItemModel_setDimension(m, 4, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "WWWWWWWWWWWWWWWWWWWW");
    XAbstractItemModel_setData_2(m, 1, 0, "WWWWWWWWWWWWWWWWWWWW");
    XAbstractItemModel_setData_2(m, 2, 0, "WWWWWWWWWWWWWWWWWWWW");
    XAbstractItemModel_setData_2(m, 3, 0, "WWWWWWWWWWWWWWWWWWWW");
    XAbstractItemView_setModel_base(&tv->m_base, m);

    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, NULL, 2, 0) >= 0);
    rootIdx = XAbstractItemModel_indexTree(m, 2, 0, NULL);
    XQ_REQUIRE(XModelIndex_isValid(&rootIdx));
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 5, 0) >= 0);
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 6, 0) >= 0);
    c5 = XAbstractItemModel_indexTree(m, 5, 0, &rootIdx);
    c6 = XAbstractItemModel_indexTree(m, 6, 0, &rootIdx);
    XQ_REQUIRE(XModelIndex_isValid(&c5) && XModelIndex_isValid(&c6));
    s = XString_create_utf8("a");
    XQ_REQUIRE(s != NULL);
    XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
        m, &c5, XItemDataRole_DisplayRole, s));
    XClassDelete((XClass*)s);
    s = XString_create_utf8("b");
    XQ_REQUIRE(s != NULL);
    XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
        m, &c6, XItemDataRole_DisplayRole, s));
    XClassDelete((XClass*)s);

    font = XWidget_font((const XWidget*)tv);
    wide = XPainter_textWidth(&font, "WWWWWWWWWWWWWWWWWWWW");
    narrow = XPainter_textWidth(&font, "a");
    XClassDeinit((XClass*)&font);
    XQ_REQUIRE(wide > narrow + 40); /* 两文本有区分力。 */

    XAbstractItemView_setRootIndex(&tv->m_base, 2, 0);
    XQ_EQ_I64(XAbstractItemView_rootRowCount(&tv->m_base), 2);
    XQ_EQ_STR(XAbstractItemView_itemText(
                  &tv->m_base, 0, 0, XItemDataRole_DisplayRole), "a");
    XQ_EQ_STR(XAbstractItemView_itemText(
                  &tv->m_base, 1, 0, XItemDataRole_DisplayRole), "b");
    XTableView_resizeColumnToContents(tv, 0);
    colW = XTableView_columnWidth(tv, 0);
    XQ_CHECK_MSG(colW < wide,
                 "根下窄文本列宽(%d) 应小于顶层宽文本宽(%d)（平面回退会变宽）",
                 colW, wide);
    XQ_CHECK_MSG(colW >= narrow, "列宽(%d) 至少容纳子节点文本宽(%d)",
                 colW, narrow);

    /* 复位全量根：回到顶层宽文本（测量恢复）。 */
    XAbstractItemView_reset(&tv->m_base);
    XQ_EQ_STR(XAbstractItemView_itemText(
                  &tv->m_base, 0, 0, XItemDataRole_DisplayRole),
              "WWWWWWWWWWWWWWWWWWWW");
    XTableView_resizeColumnToContents(tv, 0);
    XQ_CHECK_MSG(XTableView_columnWidth(tv, 0) >= wide,
                 "复位后列宽(%d) 应跟随顶层宽文本(%d)",
                 XTableView_columnWidth(tv, 0), wide);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)m);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
