/**
 * @file       XTableViewWrapAlignTest.c
 * @brief      XTableView::setWordWrap × Qt 6.8 QTableView 换行/行高契约测试。
 * @details    对齐依据（Qt 6.8.3 源 + 本机 Qt 6.8.0 offscreen 探针）：
 *             - `QTableView::rowHeight`（qtableview.cpp:2611-2615）恒返回
 *               `verticalHeader->sectionSize(row)`：**查询路径不按内容测高**，
 *               未覆写行返回段缺省尺寸（换行文本被裁剪/省略、行高不变）；
 *             - `QTableView::resizeRowToContents`（qtableview.cpp:3316-3320）
 *               = `resizeSection(row, qMax(sizeHintForRow(row),
 *               verticalHeader->sectionSizeHint(row)))`，下限含表头段 hint
 *               且**恒写覆写**；
 *             - `QTableView::setWordWrap`（qtableview.cpp:2824-2832）只置
 *               wrapItemText 并请求 headers `resizeSections()`，**不**直接改
 *               行高（探针：缺省模式下行高不变，需 resizeRowsToContents 才
 *               按换行内容长高/回落）；`QAbstractItemView::initViewItemOption`
 *               在 wrapItemText 为真时给 option 置 WrapText
 *               （qabstractitemview.cpp:3926-3927）；
 *             - `QItemDelegate::drawDisplay` 按 WrapText 选 WordWrap
 *               （qitemdelegate.cpp:609-651），`QCommonStylePrivate::viewItemSize`
 *               用 option.rect.width() 作换行宽测算高（qcommonstyle.cpp:
 *               973-1043）。
 *
 *             [TABLEVIEW2 2026-12-10 重锚] 本文件原先按「任务书旧口径」把
 *             换行自动测高并入 rowHeight、并让 wrap=false 自动回落 24px，
 *             钉死的是与 Qt 相反的行为。现按上面 Qt 原文重锚：行高只由
 *             rowHeight 的段尺寸（缺省/逐行覆写）决定；内容测高只由显式
 *             resizeRowToContents 驱动；setWordWrap 不自行改行高。
 *
 *             覆盖：① wrap 缺省下 rowHeight 不增长（短/长文本同样缺省高），
 *             显式 resize 后按换行内容长高且真画出 2 行以上像素；
 *             ② wrap=false 置位不改已有覆写，再 resize 才回落到单行 +
 *             省略（列右缘外无溢出墨迹）；③ 列宽变化不自动改行高，需显式
 *             resize 才重算；④ 逐行手设行高优先、列宽变化不覆盖；
 *             ⑤ resizeRow(s)ToContents 恒写覆写、与表头 sectionSizeHint
 *             取最大（短文本行 Qt 仍顶到 >= minimumSectionSize）；
 *             ⑥ 逐行测高缓存（重复 resize 不再问委托 SizeHint，列宽变化
 *             才重测）；⑦ 缺省委托 Paint/文本测高 helper 的 WrapText 分支；
 *             ⑧ 行高对「换行文本 / 委托 SizeHint / 装饰」取最大不叠加；
 *             ⑨ wrap=false 的显式 resize 仍询问委托 SizeHint（Qt
 *             resizeRowToContents 与 wordWrap 无关）。
 *
 * @note       C99；所有对象释放，漏删即运行器判 `[LEAK]`。绘制取证走
 *             `XWidget_grab`（既有 XTableViewAlignTest 同款离屏路径）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XTableView.h"
#include "XTableWidget.h"
#include "XItemDelegate.h"
#include "XAbstractItemModel.h"
#include "XAbstractItemView.h"
#include "XHeaderView.h"
#include "XStyleOption.h"
#include "XImage.h"
#include "XPainter.h"
#include "XFont.h"
#include "XWidget.h"
#include "XClass.h"
#include "XMemory.h"
#include "XCommonStyle.h"

#include <string.h>

/* 与实现同源的常量（XTableView.c 的 XTV_HEADER_H / XTV_DEFAULT_ROW_HEIGHT；
 * 测试只锁契约数值，命名独立避免误用内部宏）。 */
#define XQW_HEADER_H 20       /**< 水平表头区高（像素）。 */
#define XQW_SINGLE_LINE_H 24  /**< 单行缺省行高（像素）。 */

/** @brief 换行可用宽的每侧内缩（与实现同源）＝ PM_FocusFrameHMargin + 1。
 *  @details [L4717 2026-12-01] 对标 qitemdelegate.cpp:619-620 的
 *           textMargin 算式；X 框架该度量缺省 dpiScaled(2)
 *           （XCommonStyle.c:4520-4521，+1 先例 :4609）⇒ 每侧 3px、
 *           换行可用宽 = rect − 6。单行路径仍为
 *           XITEMDELEGATE_TEXT_HMARGIN（常量未改，像素零漂移）。 */
static int xqw_wrapHMargin(void)
{
    XStyle* style = XStyle_defaultStyle();
    int pm = style ? XStyle_pixelMetric_base(style,
                                            XStylePM_FocusFrameHMargin, NULL)
                   : 0;
    return (pm > 0 ? pm : 2) + 1;
}

/** @brief 会被列宽 80px 换行的长中文文本（24 字；缺省字体下 ≥3 行）。 */
static const char* const kXqwLongText =
    "这是一段很长的中文文本需要换行显示共三行以上才对";

/**
 * @brief 统计矩形区域内「有墨行带」的条数（文本行数取证）。
 * @details 逐扫描行判断是否存在与背景色不同的像素；连续有墨行算一带、
 *           空行闭合一带。关闭网格/选中/交替行后，格子内除文本外无其他
 *           墨源，故条数 = 画出的文本行数。
 * @param img 离屏图（非 NULL）。
 * @param x0/x1 横向扫描区间 [x0,x1)。
 * @param y0/y1 纵向扫描区间 [y0,y1)。
 * @param bg 背景色（ARGB32；取格子内无墨处像素）。
 * @return 行带数；参数非法返回 0。
 */
static int xqw_inkBands(const XImage* img, int x0, int x1, int y0, int y1,
                        uint32_t bg)
{
    int bands = 0;
    bool inBand = false;
    int x;
    int y;
    if (!img) return 0;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > XImage_width(img)) x1 = XImage_width(img);
    if (y1 > XImage_height(img)) y1 = XImage_height(img);
    for (y = y0; y < y1; ++y) {
        bool ink = false;
        for (x = x0; x < x1; ++x) {
            if (XImage_pixel(img, x, y) != bg) {
                ink = true;
                break;
            }
        }
        if (ink && !inBand) {
            ++bands;
            inBand = true;
        } else if (!ink) {
            inBand = false;
        }
    }
    return bands;
}

/** @brief 建表：1 列 + 指定行数，行 0 放长文本，按 columnWidth 设列宽、关网格。 */
static XTableView* xqw_makeTable(XAbstractItemModel** outModel, int rows,
                                 int columnWidth, bool putLongFirst)
{
    XTableView* tv;
    XAbstractItemModel* m;
    if (!outModel) return NULL;
    *outModel = NULL;
    tv = XTableView_create(NULL, 0);
    m = XAbstractItemModel_create();
    if (!tv || !m) {
        if (tv) XClassDelete((XClass*)tv);
        if (m) XClassDelete((XClass*)m);
        return NULL;
    }
    XWidget_setGeometry((XWidget*)tv, 0, 0, 320, 240);
    XAbstractItemModel_setDimension(m, rows, 1);
    if (putLongFirst && rows > 0)
        XAbstractItemModel_setData_2(m, 0, 0, kXqwLongText);
    if (rows > 1)
        XAbstractItemModel_setData_2(m, 1, 0, "短文本");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XTableView_setColumnWidth(tv, 0, columnWidth);
    /* 关网格：格子内墨源只剩文本，行带统计才等价文本行数。 */
    XTableView_setShowGrid(tv, false);
    *outModel = m;
    return tv;
}

/* ==================== ① 长文本 wrap：查询不测高，显式 resize 才长高 + 真画多行 ==================== */

/** @brief 长文本 wrap 缺省下 rowHeight 仍是段缺省高（短/长同样），显式 resize
 *         后按换行内容长高且像素上画出多行。
 *  @details [TABLEVIEW2] Qt qtableview.cpp:2611-2615 的 rowHeight 恒返回
 *           verticalHeader->sectionSize；wrap 只影响绘制换行与 sizeHintForRow，
 *           不自行改行高。旧用例断言「建表即 h>24」，锁的是已推翻的隐式测高，
 *           现改为先断言查询路径恒 24，再显式 resize 才增长。
 */
XQ_TEST(XTableViewWrap, longTextWrapsAndGrowsRow)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv = xqw_makeTable(&model, 1, 80, true);
    XImage* shot;
    int hQuery;
    int h;
    int bands;
    uint32_t bg;
    XQ_REQUIRE(tv != NULL && model != NULL);
    XQ_CHECK(XTableView_wordWrap(tv));

    /* 查询路径不按内容测高：未覆写行恒缺省段高（Qt sectionSize 缺省）。 */
    hQuery = XTableView_rowHeight(tv, 0);
    XQ_EQ_I64(hQuery, XQW_SINGLE_LINE_H);

    /* 只有显式 resizeRowToContents 才量换行内容并写覆写。 */
    XTableView_resizeRowToContents(tv, 0);
    h = XTableView_rowHeight(tv, 0);
    XQ_CHECK_MSG(h > XQW_SINGLE_LINE_H,
                 "显式 resize 后长文本行高应高于单行基线（h=%d）", h);

    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    bg = XImage_pixel(shot, 1, XQW_HEADER_H + 1);
    bands = xqw_inkBands(shot, 1, XTableView_columnWidth(tv, 0) - 1,
                         XQW_HEADER_H, XQW_HEADER_H + h, bg);
    XQ_CHECK_MSG(bands >= 2,
                 "wrap=true 时文本应画出 2 行以上（bands=%d, h=%d）",
                 bands, h);
    XClassDelete((XClass*)shot);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ② wrap=false：置位不改行高，显式 resize 才回落单行 + 省略号 ==================== */

/** @brief setWordWrap(false) 只置标志位、不改已有覆写；再显式 resize 才回落
 *         单行并画一行 + 省略号。
 *  @details [TABLEVIEW2] Qt qtableview.cpp:2824-2832 的 setWordWrap 不直接
 *           改行高（探针：关 wrap 后仍是 73，需 resizeRowsToContents 才回
 *           22）。旧用例断言「关 wrap 立即回落 24」，锁的是已推翻的口径。
 */
XQ_TEST(XTableViewWrap, wrapOffRestoresSingleLine)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv = xqw_makeTable(&model, 1, 80, true);
    XImage* shot;
    int hGrown;
    int hKept;
    int hSingle;
    int bands;
    uint32_t bg;
    XQ_REQUIRE(tv != NULL && model != NULL);

    /* 先显式按换行内容测高（wrap=true）得长行。 */
    XTableView_resizeRowToContents(tv, 0);
    hGrown = XTableView_rowHeight(tv, 0);
    XQ_CHECK(hGrown > XQW_SINGLE_LINE_H);

    XTableView_setWordWrap(tv, false);
    XQ_CHECK(!XTableView_wordWrap(tv));
    /* 关 wrap 不自动回落：覆写仍在，行高保持（Qt 同款）。 */
    hKept = XTableView_rowHeight(tv, 0);
    XQ_EQ_I64(hKept, hGrown);

    /* 再次显式 resize（wrap=false 只量单行）才回落。 */
    XTableView_resizeRowToContents(tv, 0);
    hSingle = XTableView_rowHeight(tv, 0);
    XQ_CHECK_MSG(hSingle < hGrown,
                 "wrap=false 再 resize 行高应回落（hSingle=%d, hGrown=%d）",
                 hSingle, hGrown);

    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    bg = XImage_pixel(shot, 1, XQW_HEADER_H + 1);
    bands = xqw_inkBands(shot, 1, XTableView_columnWidth(tv, 0) - 1,
                         XQW_HEADER_H, XQW_HEADER_H + hSingle, bg);
    XQ_CHECK_MSG(bands == 1, "wrap=false 时文本应只画一行（bands=%d）",
                 bands);
    /* 单行省略/裁剪：列右缘之外（只有 1 列，故格右缘 = 列宽）不得有文本
     * 墨迹——长文本溢出到相邻列是「未省略」的典型症状。 */
    XQ_EQ_I64(xqw_inkBands(shot, XTableView_columnWidth(tv, 0) + 1, 319,
                           XQW_HEADER_H, XQW_HEADER_H + hSingle, bg),
              0);
    XClassDelete((XClass*)shot);

    /* 单行省略号：缺省委托/视图单行路径共用 XCommonStyle_elideText
     * （与 XItemDelegate_drawText 的 non-wrap 分支同一原语）。演示宽度取
     * 换行可用宽口径（列宽 − 2×wrapHMargin；[L4717] 每侧 3px）——单行
     * 绘制宽本身未动（TEXT_HMARGIN 口径，像素零漂移）。 */
#if XSTYLE_ON
    {
        XFont font = XWidget_font((XWidget*)tv);
        char buf[256];
        const char* shown = XCommonStyle_elideText(
            buf, (int)sizeof(buf), kXqwLongText,
            (int)XAbstractItemViewTextElideMode_ElideRight,
            XTableView_columnWidth(tv, 0) - 2 * xqw_wrapHMargin(),
            &font);
        XQ_CHECK_MSG(strstr(shown, "\xe2\x80\xa6") != NULL ||
                         strstr(shown, "...") != NULL,
                     "单行长文本应按 ElideRight 追加省略号（shown=%s）",
                     shown ? shown : "(null)");
        XQ_CHECK(shown != NULL && strcmp(shown, kXqwLongText) != 0);
        XClassDeinit((XClass*)&font);
    }
#endif /* XSTYLE_ON */

    /* 再开回 wrap 并显式 resize：缓存置脏后长行恢复（不是一次性状态）。 */
    XTableView_setWordWrap(tv, true);
    XTableView_resizeRowToContents(tv, 0);
    XQ_EQ_I64(XTableView_rowHeight(tv, 0), hGrown);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ③ 列宽变化不自动改行高，显式 resize 才重算 ==================== */

/** @brief 列宽变化不改动已有覆写/缺省段高；显式 resize 后按新列宽换行重测。
 *  @details [TABLEVIEW2] 旧用例断言「列宽变窄后 rowHeight 自动增长」，锁的是
 *           已推翻的隐式测高；现拆成「查询不变 + 显式 resize 才增长」两段。
 */
XQ_TEST(XTableViewWrap, rowHeightFollowsColumnWidth)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv = xqw_makeTable(&model, 2, 160, true);
    int hQuery;
    int hWide;
    int hKept;
    int hNarrow;
    int hRow1;
    XQ_REQUIRE(tv != NULL && model != NULL);

    /* 查询路径：未覆写行恒缺省段高，与列宽/内容无关。 */
    hQuery = XTableView_rowHeight(tv, 0);
    XQ_EQ_I64(hQuery, XQW_SINGLE_LINE_H);

    /* 显式 resize（宽列）得长行；行 1 短文本未覆写仍是缺省。 */
    XTableView_resizeRowToContents(tv, 0);
    hWide = XTableView_rowHeight(tv, 0);
    XQ_CHECK(hWide > XQW_SINGLE_LINE_H);
    hRow1 = XTableView_rowHeight(tv, 1);
    XQ_EQ_I64(hRow1, XQW_SINGLE_LINE_H);

    /* 列宽变窄：已有覆写不被列宽变化改写（Qt 语义，缓存置脏但查询不测）。 */
    XTableView_setColumnWidth(tv, 0, 60);
    hKept = XTableView_rowHeight(tv, 0);
    XQ_EQ_I64(hKept, hWide);

    /* 再次显式 resize：按新列宽换行更多、行高增长。 */
    XTableView_resizeRowToContents(tv, 0);
    hNarrow = XTableView_rowHeight(tv, 0);
    XQ_CHECK_MSG(hNarrow > hWide,
                 "列宽 160->60 再 resize 后换行应更多（hWide=%d, hNarrow=%d）",
                 hWide, hNarrow);

    /* 列宽本身/行 1 不受影响（表头高度/列宽契约）。 */
    XQ_EQ_I64(XTableView_columnWidth(tv, 0), 60);
    XQ_EQ_I64(XTableView_rowHeight(tv, 1), XQW_SINGLE_LINE_H);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ④ 逐行覆写优先于缺省段高 ==================== */

/** @brief setRowHeight 的逐行覆写优先于缺省段高，且不被列宽变化覆盖
 *         （Qt sectionSize 口径）。 */
XQ_TEST(XTableViewWrap, manualRowHeightWinsOverAuto)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv = xqw_makeTable(&model, 2, 80, true);
    int defaultH;
    int manualH;
    int vhMin;
    XQ_REQUIRE(tv != NULL && model != NULL);

    /* 未覆写行恒缺省段高（不再按内容自动测高）。 */
    defaultH = XTableView_rowHeight(tv, 0);
    XQ_EQ_I64(defaultH, XQW_SINGLE_LINE_H);

    vhMin = XHeaderView_minimumSectionSize(XTableView_verticalHeader(tv));
    manualH = vhMin + 9; /* 高于表头最小区间尺寸，保证真覆写（既有夹具口径）。 */
    XQ_CHECK(manualH != defaultH);
    XTableView_setRowHeight(tv, 0, manualH);
    XQ_EQ_I64(XTableView_rowHeight(tv, 0), manualH);
    XQ_EQ_I64(XTableView_rowViewportPosition(tv, 1),
              XQW_HEADER_H + manualH);

    /* 列宽再变窄也不得覆盖逐行覆写（查询路径不按内容重算）。 */
    XTableView_setColumnWidth(tv, 0, 60);
    XQ_EQ_I64(XTableView_rowHeight(tv, 0), manualH);
    XQ_EQ_I64(XTableView_rowViewportPosition(tv, 1),
              XQW_HEADER_H + manualH);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ⑤ resizeRow(s)ToContents：表头 hint 取最大 + 恒写覆写 ==================== */

/**
 * @brief resizeRow(s)ToContents 写回的高 = qMax(内容高, 垂直表头 sectionSizeHint)，
 *        且**恒写逐行覆写**（含短内容行）。
 * @details [TABLEVIEW2] Qt qtableview.cpp:3316-3320 原文：
 *          `resizeSection(row, qMax(sizeHintForRow(row),
 *          verticalHeader->sectionSizeHint(row)))`。旧用例「写回高 = 自动测高高、
 *          短行早退不写」锁的是两处已推翻的偏差：
 *          ① 短文本行旧实现早退保留未覆写 ⇒ rowHeight 仍 24；Qt 由表头 hint
 *             顶到 >= minimumSectionSize（本锁显式比对 sectionSizeHint）。
 *          ② 长/短内容未覆写时 rowHeight 同为缺省段高（查询不测内容）。
 */
XQ_TEST(XTableViewWrap, resizeToContentsMatchesAuto)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv = xqw_makeTable(&model, 2, 80, true);
    XHeaderView* vh;
    int defaultH0;
    int defaultH1;
    int grown0;
    int grown1;
    int headerHint1;
    XQ_REQUIRE(tv != NULL && model != NULL);
    vh = XTableView_verticalHeader(tv);
    XQ_REQUIRE(vh != NULL);

    /* 补锁：短内容 / 长内容未覆写时同样行高（查询路径恒缺省段高）。 */
    defaultH0 = XTableView_rowHeight(tv, 0);
    defaultH1 = XTableView_rowHeight(tv, 1);
    XQ_EQ_I64(defaultH0, XQW_SINGLE_LINE_H);
    XQ_EQ_I64(defaultH1, XQW_SINGLE_LINE_H);
    XQ_EQ_I64(defaultH0, defaultH1);

    /* 长文本行：显式 resize 后按换行内容增长（覆写优先）。 */
    XTableView_resizeRowToContents(tv, 0);
    grown0 = XTableView_rowHeight(tv, 0);
    XQ_CHECK_MSG(grown0 > XQW_SINGLE_LINE_H,
                 "长文本行显式 resize 后应增长（h=%d）", grown0);

    /* 短文本行：内容只有单行，Qt 仍由表头 sectionSizeHint 顶到下限，且
     * 恒写覆写。旧行为早退不写 ⇒ rowHeight 仍 24，与本断言相杀。 */
    XTableView_resizeRowToContents(tv, 1);
    headerHint1 = XHeaderView_sectionSizeHint(vh, 1);
    XQ_REQUIRE(headerHint1 > 0);
    grown1 = XTableView_rowHeight(tv, 1);
    XQ_EQ_I64(grown1, headerHint1);
    XQ_CHECK_MSG(grown1 < grown0,
                 "短文本行高(%d) 应小于长文本行高(%d)", grown1, grown0);

    /* resizeRowsToContents 逐行同口径，重复调用稳定（覆写已固化）。 */
    XTableView_resizeRowsToContents(tv);
    XQ_EQ_I64(XTableView_rowHeight(tv, 0), grown0);
    XQ_EQ_I64(XTableView_rowHeight(tv, 1), grown1);

    /* 逐行覆写已在：关 wrap 不改变行高（Qt 探针同口径：关 wrap 后仍 73，
     * 需 resizeRowsToContents 才回落；覆写存在的必然结果）。 */
    XTableView_setWordWrap(tv, false);
    XQ_EQ_I64(XTableView_rowHeight(tv, 0), grown0);
    XQ_EQ_I64(XTableView_rowHeight(tv, 1), grown1);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ⑥ 测高缓存：重复显式 resize 不重复问委托 ==================== */

/** @brief 只覆写 SizeHint 的探针委托（统计自动测高的咨询次数）。 */
XCLASS_DEFINE_BEGING(XQWrapHintDelegate)
XCLASS_DEFINE_EXTEND_END(XQWrapHintDelegate, XItemDelegate)

typedef struct XQWrapHintDelegate
{
    XItemDelegate m_base; /**< 基类；必须是第一个。 */
} XQWrapHintDelegate;

static int g_xqwHintCalls = 0;
static XSize g_xqwHintToReturn = { 0, 0 }; /**< SizeHint 返回值（默认 0×0 不干预）。 */
static bool g_xqwHintSawWrap = false; /**< 最近一次 SizeHint 的 option 带 WrapText。 */
static int g_xqwHintWidth = -1;       /**< 最近一次 SizeHint 的 option 矩形宽。 */

/** @brief SizeHint 探针槽：计数并回填测试预设尺寸。
 *  @note 口径取证：XTableView 的换行测高按 Qt heightHintForIndex 同源把
 *        option.rect.width 置为**列宽**并置 WrapText（委托按该宽换行）。 */
static XSize xqw_probeSizeHint(XItemDelegate* self,
                               XStyleOptionViewItem* option,
                               XAbstractItemView* view, int row, int col)
{
    (void)self;
    (void)view;
    (void)row;
    (void)col;
    g_xqwHintSawWrap = option &&
        (option->m_features & XStyleOptionViewItemFeature_WrapText) != 0;
    g_xqwHintWidth = option ? option->m_base.m_rect.width : -1;
    ++g_xqwHintCalls;
    return g_xqwHintToReturn;
}

static XVtable* XQWrapHintDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQWrapHintDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_SizeHint, xqw_probeSizeHint);
    return XVTABLE_DEFAULT;
}

/** @brief 显式测高按行缓存：重复 resizeRowToContents 不复测；列宽变化才失效
 *         重测；wrap=false 的显式 resize 仍问委托（Qt sizeHintForRow 与 wrap 无关）。
 *  @details [TABLEVIEW2] 旧用例靠「绘制经 rowHeight 隐式测高」驱动咨询次数，
 *           查询路径现不测内容、绘制不再问委托，故改由显式 resize 驱动。
 *           Qt heightHintForIndex 同源：option 带 WrapText + 宽度 = 列宽。 */
XQ_TEST(XTableViewWrap, autoHeightCacheSkipsRemeasure)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv = xqw_makeTable(&model, 2, 80, true);
    XQWrapHintDelegate probe;
    int callsFirst;
    int callsSecond;
    int callsAfterWidth;
    int callsWrapOff;

    XQ_REQUIRE(tv != NULL && model != NULL);
    XMemset(&probe, 0, sizeof(probe));
    XItemDelegate_init(&probe.m_base);
    XClassSetVtable(&probe, XQWrapHintDelegate);
    g_xqwHintToReturn = (XSize){ 0, 0 };
    g_xqwHintCalls = 0;
    XAbstractItemView_setItemDelegate(&tv->m_base, &probe.m_base);

    /* 首次显式 resize：按行问委托 SizeHint。 */
    g_xqwHintCalls = 0;
    XTableView_resizeRowToContents(tv, 0);
    callsFirst = g_xqwHintCalls;
    XQ_CHECK_MSG(callsFirst > 0, "首次 resize 应按行问委托 SizeHint（calls=%d）",
                 callsFirst);
    XQ_CHECK_MSG(g_xqwHintSawWrap,
                 "测高委托 sizeHint 的 option 未带 WrapText 特征位");
    XQ_EQ_I64(g_xqwHintWidth, XTableView_columnWidth(tv, 0));

    /* 同一几何/文本再次 resize：缓存命中，不得再问委托（性能条款）。 */
    g_xqwHintCalls = 0;
    XTableView_resizeRowToContents(tv, 0);
    callsSecond = g_xqwHintCalls;
    XQ_EQ_I64(callsSecond, 0);

    /* 列宽变化 ⇒ 生成号变化 ⇒ 必须重测。 */
    XTableView_setColumnWidth(tv, 0, 60);
    g_xqwHintCalls = 0;
    XTableView_resizeRowToContents(tv, 0);
    callsAfterWidth = g_xqwHintCalls;
    XQ_CHECK_MSG(callsAfterWidth > 0,
                 "列宽变化后应失效重测（calls=%d）", callsAfterWidth);

    /* wrap=false 的显式 resize 仍按 Qt sizeHintForRow 问委托（与 wrap 无关）。 */
    XTableView_setWordWrap(tv, false);
    g_xqwHintCalls = 0;
    XTableView_resizeRowToContents(tv, 0);
    callsWrapOff = g_xqwHintCalls;
    XQ_CHECK_MSG(callsWrapOff > 0,
                 "wrap=false 的显式 resize 仍应问委托（calls=%d）", callsWrapOff);

    XAbstractItemView_setItemDelegate(&tv->m_base, NULL);
    XClassDeinit((XClass*)&probe);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ⑧ 行高取最大（文本 / 委托 SizeHint / 装饰不叠加） ==================== */

/**
 * @brief 行高逐格**取最大**：委托 SizeHint 与换行文本高不得相加。
 *
 * 反证（复核）：旧实现先 base=max(单行/勾选/装饰/SizeHint)、再
 * return base + 2×VMARGIN + (行数−1)×lineH ⇒ 委托 hint=91 + 5 行长文本
 * 被算成 91+4+4×24=191；正确口径 = max(换行文本总高+边距, hint)=124。
 * [TABLEVIEW2] 现只锁显式 resizeRowToContents 一条路径（查询路径不测内容）。
 */
XQ_TEST(XTableViewWrap, rowHeightTakesMaxOfTextAndHint)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv = xqw_makeTable(&model, 1, 80, true);
    XQWrapHintDelegate probe;
    XFont font;
    XStyleOptionViewItem opt;
    int defaultH;
    int textH;
    int expected;
    int headerHint;
    int h;

    XQ_REQUIRE(tv != NULL && model != NULL);
    XMemset(&probe, 0, sizeof(probe));
    XItemDelegate_init(&probe.m_base);
    XClassSetVtable(&probe, XQWrapHintDelegate);
    g_xqwHintToReturn = (XSize){ 0, 91 };
    g_xqwHintCalls = 0;
    XAbstractItemView_setItemDelegate(&tv->m_base, &probe.m_base);

    /* 用与实现同一入口（XItemDelegate_textHeight）量文本换行总高，
     * 宽度与实现一致：列宽 − 2×wrapHMargin（[L4717] 换行每侧
     * PM_FocusFrameHMargin+1，与绘制换行分支同源同参）。 */
    font = XWidget_font((XWidget*)tv);
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    opt.m_base.m_rect = (XRect){ 0, 0, XTableView_columnWidth(tv, 0),
                                 XQW_SINGLE_LINE_H };
    opt.m_base.m_text = kXqwLongText;
    opt.m_font = &font;
    opt.m_features = XStyleOptionViewItemFeature_WrapText;
    textH = XItemDelegate_textHeight(
        &opt,
        XTableView_columnWidth(tv, 0) - 2 * xqw_wrapHMargin(),
        &font);
    XQ_CHECK_MSG(textH > XQW_SINGLE_LINE_H,
                 "前提：长文本应换行（textH=%d）", textH);
    /* 换行文本贡献 = 布局总高 + 2×VMARGIN(2)；行高 = max(该值, hint,
     * 表头 sectionSizeHint)，三者互不叠加。 */
    expected = textH > XQW_SINGLE_LINE_H ? textH + 4 : XQW_SINGLE_LINE_H;
    if (expected < 91) expected = 91;
    headerHint = XHeaderView_sectionSizeHint(XTableView_verticalHeader(tv), 0);
    if (expected < headerHint) expected = headerHint;

    /* 查询路径不测内容：未覆写行恒缺省段高（不再等于 expected）。 */
    defaultH = XTableView_rowHeight(tv, 0);
    XQ_EQ_I64(defaultH, XQW_SINGLE_LINE_H);

    /* 显式 resize 才写覆写，行高取三者最大不叠加。 */
    XTableView_resizeRowToContents(tv, 0);
    h = XTableView_rowHeight(tv, 0);
    XQ_EQ_I64(h, expected);
    XQ_CHECK_MSG(h < textH + 91,
                 "行高把 SizeHint(91) 与换行文本高(%d)相加了（h=%d）",
                 textH, h);
    XQ_CHECK(g_xqwHintCalls > 0);

    /* 高装饰同样取最大（不叠加）：400px 装饰 + 多行文本 + hint=91 ⇒
     * 行高 400（不是 400+文本高）。同时锁「视图 role 存储无
     * dataChanged」的缓存失效（setItemDecoration 后必须重测）。
     * 注：写入任一 role 会建 role 条目（其 checkState 缺省 0=未勾选），
     * 这里显式置 -1 清掉勾选框，使可用宽只扣装饰占位。 */
    {
        XImage deco;
        XImage_init_ex(&deco, 10, 400, XImageFormat_ARGB32);
        XQ_REQUIRE(!XImage_isNull(&deco));
        XAbstractItemView_setItemDecoration(&tv->m_base, 0, 0, &deco);
        XAbstractItemView_setItemCheckState(&tv->m_base, 0, 0, -1);
        XTableView_resizeRowToContents(tv, 0);
        h = XTableView_rowHeight(tv, 0);
        XQ_EQ_I64(h, 400);
        XQ_CHECK_MSG(h < 400 + textH,
                     "行高把 400px 装饰与换行文本高(%d)相加了（h=%d）",
                     textH, h);
        XAbstractItemView_setItemDecoration(&tv->m_base, 0, 0, NULL);
        XClassDeinit((XClass*)&deco);
    }

    XClassDeinit((XClass*)&font);
    XAbstractItemView_setItemDelegate(&tv->m_base, NULL);
    XClassDeinit((XClass*)&probe);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ⑨ wrap=false 的显式 resize 仍问委托 SizeHint ==================== */

/**
 * @brief wordWrap=false 时 resizeRowToContents 仍按 Qt sizeHintForRow 询问
 *        委托（Qt qtableview.cpp:2408/3315-3320 无条件走 sizeHintForRow，
 *        与 wordWrap 无关）；rowHeight 查询路径恒缺省段高、从不问委托。
 *        [TABLEVIEW2] 显式 resize 结果另与垂直表头 sectionSizeHint 取最大。
 */
XQ_TEST(XTableViewWrap, wrapOffResizeHonorsDelegateHint)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv = xqw_makeTable(&model, 1, 80, true);
    XQWrapHintDelegate probe;

    XQ_REQUIRE(tv != NULL && model != NULL);
    XMemset(&probe, 0, sizeof(probe));
    XItemDelegate_init(&probe.m_base);
    XClassSetVtable(&probe, XQWrapHintDelegate);
    g_xqwHintToReturn = (XSize){ 0, 91 };
    g_xqwHintCalls = 0;
    XAbstractItemView_setItemDelegate(&tv->m_base, &probe.m_base);
    XTableView_setWordWrap(tv, false);

    /* 查询路径恒缺省段高（wrap 无关、不回委托）。 */
    XQ_EQ_I64(XTableView_rowHeight(tv, 0), XQW_SINGLE_LINE_H);
    XQ_EQ_I64(g_xqwHintCalls, 0);

    /* 显式 resize：仍询问委托并采用 SizeHint 高（91 > 单行 24），
     * 且与垂直表头 sectionSizeHint 取最大（TABLEVIEW2 新口径）。 */
    XTableView_resizeRowToContents(tv, 0);
    XQ_CHECK_MSG(g_xqwHintCalls > 0,
                 "wrap=false 的 resizeRowToContents 未询问委托 SizeHint");
    {
        int headerHint = XHeaderView_sectionSizeHint(
            XTableView_verticalHeader(tv), 0);
        int want = 91 > headerHint ? 91 : headerHint;
        XQ_EQ_I64(XTableView_rowHeight(tv, 0), want);
    }

    XAbstractItemView_setItemDelegate(&tv->m_base, NULL);
    XClassDeinit((XClass*)&probe);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ⑦ 委托缺省 Paint/测高的 WrapText 分支 ==================== */

/** @brief XItemDelegate_drawText/textHeight 的 WrapText 分支真换行。 */
XQ_TEST(XTableViewWrap, delegateWrapPaintAndMeasure)
{
    XItemDelegate* d = XItemDelegate_create();
    XImage wrapImg;
    XImage singleImg;
    XPainter painter;
    XStyleOptionViewItem opt;
    XFont font;
    int wrapH;
    int singleH;
    int wrapBands;
    int singleBands;
    int availW;

    XQ_REQUIRE(d != NULL);
    XFont_init(&font);
    XImage_init_ex(&wrapImg, 96, 120, XImageFormat_ARGB32);
    XImage_init_ex(&singleImg, 96, 120, XImageFormat_ARGB32);
    XQ_REQUIRE(!XImage_isNull(&wrapImg) && !XImage_isNull(&singleImg));
    /* [L4717] 换行测高宽 = rect − 2×wrapHMargin（与 paint_base 起笔
     * + drawText availW 的换行口径同源：88−2×3 = 82）。 */
    availW = 88 - 2 * xqw_wrapHMargin();

    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    opt.m_base.m_rect = (XRect){ 0, 0, 88, 120 };
    opt.m_base.m_text = kXqwLongText;
    opt.m_font = &font;
    /* 先量单行（不带 WrapText），再量换行：同一 option/宽度只差特征位。 */
    opt.m_features = XStyleOptionViewItemFeature_None;
    singleH = XItemDelegate_textHeight(&opt, availW, NULL);
    opt.m_features = XStyleOptionViewItemFeature_WrapText;
    wrapH = XItemDelegate_textHeight(&opt, availW, &font);
    XQ_CHECK_MSG(wrapH > singleH,
                 "WrapText 测高应高于单行（wrapH=%d, singleH=%d）",
                 wrapH, singleH);
    XQ_EQ_I64(singleH, XPainter_textHeight(&font));

    /* 换行绘制：离屏图上出现 ≥2 条文本行带。 */
    XImage_fill(&wrapImg, 0u);
    XPainter_init(&painter, NULL);
    XQ_REQUIRE(XPainter_begin_image(&painter, &wrapImg));
    XItemDelegate_paint_base(d, &painter, &opt, NULL, 0, 0);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
    wrapBands = xqw_inkBands(&wrapImg, 0, 88, 0, 120, 0u);
    XQ_CHECK_MSG(wrapBands >= 2,
                 "缺省 Paint 的 WrapText 分支应画出 2 行以上（bands=%d）",
                 wrapBands);

    /* 同一文本去 WrapText：单行（省略号）只画一行。 */
    opt.m_features = XStyleOptionViewItemFeature_None;
    XImage_fill(&singleImg, 0u);
    XPainter_init(&painter, NULL);
    XQ_REQUIRE(XPainter_begin_image(&painter, &singleImg));
    XItemDelegate_paint_base(d, &painter, &opt, NULL, 0, 0);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
    singleBands = xqw_inkBands(&singleImg, 0, 88, 0, 120, 0u);
    XQ_CHECK_MSG(singleBands == 1,
                 "非 WrapText 应只画一行（bands=%d）", singleBands);

    /* [B25 改判 2026-11-21] 缺省 SizeHint **不再是 0×0「无意见」哨兵**：
     * 按 Qt 6.8 `QItemDelegate::sizeHint`（qitemdelegate.cpp:448-462）返回
     * 真实尺寸——① SizeHintRole 优先（框架通用通道无该 role 承载 ⇒ 该分支
     * 不可达，见 XItemDelegate.h 的 sizeHint_base @note ①）；② 否则按装饰/
     * 勾选/显示三矩形布局后返回并集尺寸。
     * 本断言锁的是**框架口径**：宽 = 文本自然宽（**内容**尺寸，不含样式
     * 边距——边距由视图侧叠加，见 XItemDelegate.h 的 sizeHint_base @note ②
     * 的边距归属；本机 Qt 6.8.0 offscreen 探针：QFontMetrics::height()=17
     * （ascent 14+descent 3）、horizontalAdvance("Hello")=29，Qt 内部
     * QTextLayout 行高/自然宽 18/30 ⇒ QItemDelegate::sizeHint("Hello")
     * = 42×18、QStyledItemDelegate = 36×18，**都非 0×0**）；
     * 高 = 字体行高（ascent+descent，与本文件的行高口径同源）。
     * 旧断言「sh.width==0 && sh.height==0」锁的是「恒 0×0 哨兵」的有意
     * 偏离（Qt 侧恒返回真值），按 Qt 原文推翻。 */
    {
        XSize sh = XItemDelegate_sizeHint_base(d, &opt, NULL, 0, 0);
        XQ_EQ_I64(sh.width, XPainter_textWidth(&font, kXqwLongText));
        XQ_EQ_I64(sh.height,
                  XPainter_textAscent(&font) + XPainter_textDescent(&font));
        XQ_CHECK_MSG(sh.width > 0 && sh.height > 0,
                     "缺省 SizeHint 应为非零真实尺寸（w=%d h=%d）",
                     sh.width, sh.height);
    }

    XClassDeinit((XClass*)&singleImg);
    XClassDeinit((XClass*)&wrapImg);
    XClassDeinit((XClass*)&font);
    XClassDelete((XClass*)d);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
