/**
 * @file       XHeaderViewAlignTest.c
 * @brief      XHeaderView × Qt 6.8 QHeaderView 对齐契约测试。
 * @details    对齐依据：
 *             - Qt 6.8.0 源码（cdn.jsdelivr.net/gh/qt/qtbase@v6.8.0/
 *               src/widgets/itemviews/qheaderview.cpp）：
 *               ① sectionSize 对隐藏段与越界段返回 0（:600-614）；
 *               ② sectionPosition 对无效段返回 -1，位置按视觉序累加
 *                 （:625-643）；
 *               ③ resizeSection 拒绝 <0 与 >1048575，>0 才钳制到
 *                 [min,max]，**size==0 原样存储**（:822-830）；
 *               ④ moveSection/swapSections 的参数是**视觉序号**，尺寸
 *                 按逻辑段存放、移动只改映射（:699-807）；
 *               ⑤ visualIndex/visualIndexAt/logicalIndex/logicalIndexAt
 *                 的映射语义（:551-591、:1024-1060）；
 *               ⑥ sectionsMoved = 发生移动后恒真（:1677-1681）。
 *             - 本机 Qt 6.8.0 实测（QT_QPA_PLATFORM=offscreen）：
 *               独立表头缺省 defaultSectionSize 水平 100 / 垂直 30、
 *               minimumSectionSize 水平 40 / 垂直 21、
 *               sectionsClickable=false、highlightSections=false、
 *               isFirstSectionMovable=true；QTableView/QTableWidget 自建
 *               表头 clickable/highlight=true（qtableview.cpp:577-589）；
 *               resizeSection(0,0) ⇒ sectionSize 0、position(1)=0；
 *               moveSection(0,2) 载荷 (0,0,2) 且尺寸随逻辑段不变；
 *               映射 [1,2,0] 上 swapSections(0,1) 载荷 (1,0,1)/(2,1,0)。
 *
 *             覆盖：缺省矩阵、段尺寸/位置与隐藏段口径、越界调整模式、
 *             视觉序映射与段移动、越界段尺寸、0 尺寸段、状态持久化、
 *             父子所有权。
 * @note       C99；表头全部释放，漏删即运行器判 `[LEAK]`。
 * @author     XinYueC 团队
 */
#include "xq_align.h"
#include "XMemory.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XHeaderView.h"
#include "XHeaderView_Protected.h" /* K-68/73 合成事件经保护入口注入
                                    * （forwardMove/setStretchViewportLength）。 */
#include "XEvent.h"            /* XMouseEvent / XPoint 构造（双击事件注入）。 */
#include "XEventType.h"        /* XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK。 */
#include "XObject_Protected.h" /* XObject_event_base（事件注入路径）。 */
#include "XWidget_Protected.h" /* XWidget_setSizeHint（headerDataChanged 作废尺寸提示缓存的陈旧值注入）。 */
#include "XVarList.h"          /* XVarList_args_1（信号载荷读取）。 */
#include "XTableView.h"        /* K-73b 裸视图视口长推送回归。 */
#include "XAbstractScrollArea.h" /* K-73b：视口宽事实源读取。 */
#include "XPainter.h"          /* 度量口径重算（XPainter_maxCharAdvance/textWidth/Height）。 */
#include "XFontFt.h"           /* FT 家族槽 face 度量直读（minimumSectionSize 真值通道交叉核对；XFONT_FT_ON 门内）。 */
#include "XStyle.h"            /* XStylePM_HeaderMargin（度量 margin 重算）。 */
#include "XStyleOption.h"      /* PM 枚举定义点。 */
#include "XImage.h"            /* B26：paintSection 捕获画布（离屏 ARGB32）。 */
#include "XItemSelectionModel.h" /* B26：highlightSections 选择模型借用 API。 */
#include "XDateTime.h"         /* 双击兼容窗口让位（currentMSecsSinceEpoch）。 */
#include "XThread.h"           /* XThread_msleep（跨越 400ms 双击兼容窗口）。 */
#include "XAbstractItemModel.h" /* RTC 内容测算用例的模型表头文本。 */

/* ==================== 信号探针 ==================== */

static int g_hvMovedHits;   /**< sectionMoved 命中次数。 */
static int g_hvMovedLogical; /**< sectionMoved 的逻辑段号载荷。 */
static int g_hvGeomHits;    /**< geometriesChanged 命中次数。 */
static int g_hvHandleDblHits;    /**< sectionHandleDoubleClicked 命中次数。 */
static int g_hvHandleDblSection; /**< sectionHandleDoubleClicked 的段号载荷。 */
static int g_hvSectionDblHits;   /**< sectionDoubleClicked 命中次数。 */
static int g_hvSortHits;     /**< sortIndicatorChanged 命中次数。 */
static int g_hvSortSection;  /**< sortIndicatorChanged 的段号载荷。 */
static int g_hvSortOrder;    /**< sortIndicatorChanged 的方向载荷。 */
static int g_hvClearableHits; /**< sortIndicatorClearableChanged 命中次数。 */
static int g_hvResizeHits;   /**< sectionResized 命中次数。 */
static int g_hvResizeLogical; /**< sectionResized 的逻辑段号载荷。 */
static int g_hvResizeOld;    /**< sectionResized 的旧尺寸载荷。 */
static int g_hvResizeNew;    /**< sectionResized 的新尺寸载荷。 */
static int g_hvCountHits;    /**< sectionCountChanged 命中次数。 */
static int g_hvCountOld;     /**< sectionCountChanged 的旧段数载荷。 */
static int g_hvCountNew;     /**< sectionCountChanged 的新段数载荷。 */
static int g_hvHdrDataHits;  /**< headerDataChanged 命中次数。 */
static int g_hvHdrDataSection; /**< headerDataChanged 的段号载荷（first）。 */

/** @brief sortIndicatorChanged(section, order) 槽（记录最后一拍载荷）。 */
static void xqHv_sortSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_hvSortHits;
    if (!args) return;
    XVarList_args_2(args, int, section, int, order);
    g_hvSortSection = section;
    g_hvSortOrder = order;
}

/** @brief sortIndicatorClearableChanged(bool) 槽（只计命中次数）。 */
static void xqHv_clearableSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_hvClearableHits;
}

/** @brief sectionResized(logical, oldSize, newSize) 槽。 */
static void xqHv_resizedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_hvResizeHits;
    if (!args) return;
    XVarList_args_3(args, int, logical, int, oldSize, int, newSize);
    g_hvResizeLogical = logical;
    g_hvResizeOld = oldSize;
    g_hvResizeNew = newSize;
}

/** @brief headerDataChanged(section) 槽（记录单 int 载荷：first）。 */
static void xqHv_headerDataSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_hvHdrDataHits;
    if (!args) return;
    XVarList_args_1(args, int, section);
    g_hvHdrDataSection = section;
}

/** @brief 按 Qt 6.8 minimumSectionSize 的度量口径**独立重算**期望值
 *         （qheaderview.cpp:1549-1559）：
 *         `margin = 2 × pixelMetric(PM_HeaderMargin)`；
 *         水平 = `fontMetrics().maxWidth() + margin`、
 *         垂直 = `fontMetrics().height() + margin`。
 *
 *         水平支的 maxWidth 走**引擎通道** `XPainter_maxCharAdvance`
 *         （Qt：`QFontMetrics::maxWidth()` = `qRound(engine->maxCharWidth())`
 *         qfontmetrics.cpp:366-371；FT 引擎 = `face->size->metrics.
 *         max_advance`，qfontengine_ft.cpp:2269-2275）——本仓库**没有**
 *         「全字形扫描」的替代通道：捆绑缺省字体 hhea.advanceWidthMax=3em
 *         而所有 Unicode 码点最多 1em（无码点映射到该宽字形）⇒ 逐字符
 *         采样永远取不到真值（旧样本口径在本字体上小 3 倍，2026-11-26
 *         根修）。故本条与实现同源只验证**绑定**；真值的独立证据见
 *         `XHeaderView/minimumSectionSizeFromPainterMetric`（直接比对
 *         XFontFt 家族槽 face 度量与 3em 全角关系）。 */
static int xqHv_metricsMinimum(const XHeaderView* header)
{
    XFont font;
    XStyle* style;
    int margin;
    int metric;
    if (!header) return 0;
    style = XWidget_style((const XWidget*)header);
    /* 样式缺失时 CommonStyle 的 PM_HeaderMargin 缺省 4（XCommonStyle.c:3810）。 */
    margin = 2 * (style ? XStyle_pixelMetric_base(style, XStylePM_HeaderMargin,
                                                  NULL)
                        : 4);
    font = XWidget_fontMetrics((const XWidget*)header);
    if (XHeaderView_orientation(header) == 0)
        metric = XPainter_maxCharAdvance(&font);
    else
        metric = XPainter_textHeight(&font);
    XClassDeinit(&font);
    return metric + margin;
}

/** @brief sectionMoved(logical,oldVisual,newVisual) 槽。 */
static void xqHv_movedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_hvMovedHits;
    if (!args) return;
    XVarList_args_3(args, int, logical, int, oldVisual, int, newVisual);
    (void)oldVisual;
    (void)newVisual;
    g_hvMovedLogical = logical;
}

/** @brief geometriesChanged() 槽。 */
static void xqHv_geomSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_hvGeomHits;
}

/** @brief sectionCountChanged(oldCount,newCount) 槽（记录最后一拍载荷）。 */
static void xqHv_countSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_hvCountHits;
    if (!args) return;
    XVarList_args_2(args, int, oldCount, int, newCount);
    g_hvCountOld = oldCount;
    g_hvCountNew = newCount;
}

/** @brief sectionHandleDoubleClicked(int) 槽（单值载荷）。 */
static void xqHv_handleDblSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_hvHandleDblHits;
    if (!args) return;
    XVarList_args_1(args, int, section);
    g_hvHandleDblSection = section;
}

/** @brief sectionDoubleClicked(int) 槽（只计命中次数）。 */
static void xqHv_sectionDblSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_hvSectionDblHits;
}

/** @brief 向表头直发一次鼠标事件（坐标=表头本地坐标；与真实事件同一虚槽）。 */
static void xqHv_mouse(XHeaderView* header, XEventType type, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!header) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, XMouseButton_LeftButton, 0, pos);
    XObject_event_base((XObject*)header, (XEvent*)&me);
}

/** @brief 经保护入口向表头转发一次移动事件（K-68 拖拽手势的移动段；
 *         宿主视图表头带转发走的就是这条 XHeaderView_forwardMove 路径）。 */
static void xqHv_move(XHeaderView* header, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!header) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_MOVE,
                     XMouseButton_LeftButton, 0, pos);
    XHeaderView_forwardMove(header, (XEvent*)&me);
}

/* ==================== 缺省值矩阵 ==================== */

/** @brief 缺省属性（Qt 6.8.0 实测逐项；固定近似项注明）。 */
XQ_TEST(XHeaderView, defaults)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XHeaderView* vh = XHeaderView_create(NULL, 0, 1);
    XQ_REQUIRE(hh != NULL && vh != NULL);

    XQ_EQ_I64(XHeaderView_orientation(hh), 0);
    XQ_EQ_I64(XHeaderView_orientation(vh), 1);
    XQ_EQ_I64(XHeaderView_count(hh), 0);
    /* Qt 6.8.0 实测：独立表头 defaultSectionSize 水平 100 / 垂直 30。
     * minimumSectionSize 缺省按**当前字体度量**（qheaderview.cpp:1549-1559；
     * Qt 6.8.0 offscreen 缺省字体下实测 40/21 = maxWidth/height + 2×4，
     * 旧「按方向取实测常量」口径 2026-11-18 起作废——字体变化必须跟随，
     * 故断言为度量口径等式的独立重算，不写死 40/21）。水平支的 maxWidth
     * 自 2026-11-26 起走 XPainter_maxCharAdvance（FT face max_advance
     * 真值），捆绑 3em 字体下该值远大于样本口径（见该用例组末尾）。 */
    XQ_EQ_I64(XHeaderView_defaultSectionSize(hh), 100);
    XQ_EQ_I64(XHeaderView_minimumSectionSize(hh), xqHv_metricsMinimum(hh));
    XQ_EQ_I64(XHeaderView_defaultSectionSize(vh), 30);
    XQ_EQ_I64(XHeaderView_minimumSectionSize(vh), xqHv_metricsMinimum(vh));
    XQ_EQ_I64(XHeaderView_maximumSectionSize(hh), 1048575);
    /* resetDefaultSectionSize 按方向复位（Qt 6.8.0 实测 100/30）。 */
    XHeaderView_setDefaultSectionSize(hh, 33);
    XHeaderView_resetDefaultSectionSize(hh);
    XQ_EQ_I64(XHeaderView_defaultSectionSize(hh), 100);
    XHeaderView_setDefaultSectionSize(vh, 33);
    XHeaderView_resetDefaultSectionSize(vh);
    XQ_EQ_I64(XHeaderView_defaultSectionSize(vh), 30);
    /* Qt 6.8.0 实测：**独立** QHeaderView 的 highlightSections/
     * sectionsClickable 缺省均为 false（QHeaderViewPrivate::
     * setDefaultValues 的 highlightSelected/clickableSections 初值；
     * 表格自建表头的 true 由 XTableView_init 显式设置）。 */
    XQ_CHECK(!XHeaderView_highlightSections(hh));
    XQ_CHECK(!XHeaderView_sectionsClickable(hh));
    XQ_CHECK(!XHeaderView_sectionsMovable(hh));
    /* Qt 6.8.0 实测 isFirstSectionMovable 缺省 true（存储标志本身）。 */
    XQ_CHECK(XHeaderView_isFirstSectionMovable(hh));
    XQ_CHECK(!XHeaderView_stretchLastSection(hh));
    XQ_EQ_I64(XHeaderView_stretchSectionCount(hh), 0);
    XQ_EQ_I64(XHeaderView_sectionResizeMode(hh),
              XHeaderViewResizeMode_Interactive);
    XQ_EQ_I64(XHeaderView_defaultAlignment(hh), (int)XAlignment_Center);
    XQ_EQ_I64(XHeaderView_defaultAlignment(vh),
              (int)XAlignment_Left | (int)XAlignment_VCenter);
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(hh), -1);
    XQ_CHECK(!XHeaderView_isSortIndicatorShown(hh));
    XQ_CHECK(!XHeaderView_sectionsMoved(hh));
    XQ_CHECK(!XHeaderView_sectionsHidden(hh));
    XQ_EQ_I64(XHeaderView_length(hh), 0);

    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)vh);
}

/* ==================== 段尺寸/位置与隐藏段口径 ==================== */

/** @brief setCount/resizeSection 钳制；隐藏段 size=0、position=累加起始位、
 *         位置反查跳过（position 口径 2026-12-10 订正，见
 *         sectionPositionHiddenAccumulates）。 */
XQ_TEST(XHeaderView, sectionGeometryAndHidden)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);

    XHeaderView_setDefaultSectionSize(hh, 50);
    XHeaderView_setCount(hh, 3);
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 50);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 50);
    XQ_EQ_I64(XHeaderView_length(hh), 150);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 1), 50);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 2), 100);
    /* sectionViewportPosition：offset 恒 0 时与 sectionPosition 同值。 */
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 2),
              XHeaderView_sectionPosition(hh, 2));

    /* resizeSection 先钳制到 [min,max]（Qt qheaderview.cpp:822-830）。
     * 水平头缺省 min **按当前字体度量**（qheaderview.cpp:1549-1559：
     * maxWidth + 2×PM_HeaderMargin）；maxWidth 走 FT face max_advance 真值
     * （2026-11-26 起；Qt 6.8.0 offscreen 缺省字体实测 40 只是那台机器字体
     * 的值，捆绑 XFontOutlineCommon 为 3em 字体 ⇒ 12pt 下 48+8=56）——
     * 故断言取 getter，不写死任何数字。 */
    XHeaderView_resizeSection(hh, 0, 10);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0),
              XHeaderView_minimumSectionSize(hh));
    XHeaderView_setMaximumSectionSize(hh, 100);
    XHeaderView_resizeSection(hh, 2, 500);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 100);

    /* 越界段尺寸为 0（gap 156；Qt :600-614，实测 sectionSize(9)=0）。 */
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 9), 0);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, -1), 0);

    /* resizeSection(0) 原样存储（gap 155；Qt 实测 s=0、下一段位置=0）。 */
    XHeaderView_resizeSection(hh, 0, 0);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 0);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 1), 0);

    /* 隐藏段：size 0（长度按 0 计）、position=累加起始位（2026-12-10
     * 订正：旧口径 -1 源自 Qt 文档注释，实现是累加起始位，见
     * sectionPositionHiddenAccumulates 的对齐依据）、位置反查跳过。
     * 当前尺寸：段0=0（上面 resizeSection(0,0)）、段1=50、段2=100。 */
    XHeaderView_hideSection(hh, 1);
    XQ_CHECK(XHeaderView_isSectionHidden(hh, 1));
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 0);
    /* 隐藏段 1 的起点 = 段0 的累加和 = 0（旧口径锁 -1，按 Qt 实现订正）。 */
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 1), 0);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 2), 0); /* 0（段0）+ 0（隐藏段1） */
    XQ_EQ_I64(XHeaderView_length(hh), 100);           /* 0 + 0 + 100 */
    XQ_EQ_I64(XHeaderView_logicalIndexAt(hh, 15), 2); /* 跳过隐藏段 1 */
    XQ_EQ_I64(XHeaderView_logicalIndexAt(hh, 39), 2);

    /* 显示后尺寸恢复（隐藏期尺寸表项保留）。 */
    XHeaderView_showSection(hh, 1);
    XQ_CHECK(!XHeaderView_isSectionHidden(hh, 1));
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 50);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 2), 50);

    XClassDelete((XClass*)hh);
}

/* [HV7 2026-12-10] sectionPosition 对隐藏段返回**累加起始位**（非零累加
 * 基场景；-1 旧口径在此订正）。对齐依据：Qt 6.8 实现链
 * qheaderview.cpp:625-635（仅 visualIndex==-1 才 -1；隐藏段不影响
 * visualIndex，:1045）→ headerSectionPosition :3915-3923
 * （= calculated_startpos）← recalcSectionStartPos :3890-3898
 * （逐段累加 size，隐藏段 size=0 计入累加基）。Qt 自家用例
 * task248050_hideRow（tst_qheaderview.cpp:2288-2309）：缺省 17、
 * hideSection(1) 后 sectionPosition(2)==17——隐藏段之后的段仍按
 * 「前面的可见宽 + 0」累加，而非 -1。旧实现把文档注释（:616-617
 * 「or -1 if the section is hidden」）当实现依据返回 -1，本用例
 * position(1)==40 与 viewportPosition(1)==40/10 两条都能杀死它。 */
XQ_TEST(XHeaderView, sectionPositionHiddenAccumulates)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    /* setSectionSize 不做 [min,max] 钳制 ⇒ 尺寸完全确定（resizeSection
     * 会钳到字体度量下限，本用例需要确定的非零累加基）。 */
    XHeaderView_setSectionSize(hh, 0, 40);
    XHeaderView_setSectionSize(hh, 1, 50);
    XHeaderView_setSectionSize(hh, 2, 60);
    XHeaderView_setSectionSize(hh, 3, 70);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 2), 90);

    /* 隐藏段 1：位置 = 段0 累加和 = 40（旧口径返回 -1 ⇒ 本断言红）。 */
    XHeaderView_hideSection(hh, 1);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 1), 40);
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 1), 40); /* offset=0 */
    /* 后续段累加基含隐藏段（计 0）：段2 起点 40、段3 起点 100。 */
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 2), 40);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 3), 100);
    XQ_EQ_I64(XHeaderView_length(hh), 170);      /* 40 + 0 + 60 + 70 */

    /* 带滚动偏移：隐藏段视口位置 = 累加起始位 − offset（Qt
     * sectionViewportPosition :645-657 对 position>=0 照减 offset）。 */
    XHeaderView_setOffset(hh, 30);
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 1), 10);
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 3), 70);
    XHeaderView_setOffset(hh, 0);

    /* 无效段号仍 -1（Qt visualIndex==-1 分支，:631-632）。 */
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, -1), -1);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 4), -1);
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 4), -1);

    /* showSection 恢复尺寸表项：段1 起点 40 不变、段2 起点 = 40+50=90。 */
    XHeaderView_showSection(hh, 1);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 1), 40);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 2), 90);

    XClassDelete((XClass*)hh);
}

/* ==================== 越界调整模式（Qt 返回 Fixed） ==================== */

/** @brief sectionResizeMode 越界返回 Fixed（qheaderview.cpp:1230-1237）。 */
XQ_TEST(XHeaderView, resizeModeOutOfRange)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 3);

    /* 有效段无覆写 ⇒ 回落全局模式 Interactive。 */
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 0),
              XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 1, XHeaderViewResizeMode_Fixed);
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 1),
              XHeaderViewResizeMode_Fixed);
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 2),
              XHeaderViewResizeMode_Interactive);
    /* 越界与负段：Qt 返回 Fixed（实测 mode5=2、mode-1=2）。 */
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 5),
              XHeaderViewResizeMode_Fixed);
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, -1),
              XHeaderViewResizeMode_Fixed);
    /* -1 哨兵清除覆写（本库扩展口径）。 */
    XHeaderView_setSectionResizeModeAt(hh, 1, -1);
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 1),
              XHeaderViewResizeMode_Interactive);

    XClassDelete((XClass*)hh);
}

/* ==================== 0 段表：调整模式恒 Fixed ==================== */

/** @brief count==0 时 sectionResizeMode 恒返回 Fixed，且不影响有段表的
 *         正常模式回落。
 *  @details Qt 6.8.3（qheaderview.cpp:1230-1237）：
 *           `int visual = visualIndex(logicalIndex);
 *            if (visual == -1) return Fixed; //the default value`
 *           count==0 时 visualIndex 的恒等分支要求
 *           `logicalIndex < d->sectionCount()`（:1024-1039）⇒ 任何入参都
 *           得 -1 ⇒ 返回 Fixed（全局模式缺省 Interactive 亦无关）。
 *           有段后仍按「单段覆写 > 全局模式」回落（不得把有效段号也
 *           一律改 Fixed）。 */
XQ_TEST(XHeaderView, resizeModeEmptyHeaderIsFixed)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    /* 缺省全局 Interactive、0 段 ⇒ Fixed（**不是**全局回落）。 */
    XQ_EQ_I64(XHeaderView_count(hh), 0);
    XQ_EQ_I64(XHeaderView_sectionResizeMode(hh),
              XHeaderViewResizeMode_Interactive);
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 0),
              XHeaderViewResizeMode_Fixed);
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, -1),
              XHeaderViewResizeMode_Fixed);
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 5),
              XHeaderViewResizeMode_Fixed);
    /* 全局改 Stretch 后 0 段仍 Fixed（Qt count==0 与全局模式无关）。 */
    XHeaderView_setSectionResizeMode(hh, XHeaderViewResizeMode_Stretch);
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 0),
              XHeaderViewResizeMode_Fixed);
    /* 有 1 段：n==1 生效模式不受 n==0 分支影响（先按全局 Stretch）。 */
    XHeaderView_setCount(hh, 1);
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 0),
              XHeaderViewResizeMode_Stretch);
    /* 单段覆写照常生效。 */
    XHeaderView_setSectionResizeModeAt(hh, 0,
                                       XHeaderViewResizeMode_ResizeToContents);
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 0),
              XHeaderViewResizeMode_ResizeToContents);
    /* 1 段表越界仍是 Fixed（与全局 Stretch 相区别）。 */
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 1),
              XHeaderViewResizeMode_Fixed);

    XClassDelete((XClass*)hh);
}

/* ==================== 段移动与 sectionsMoved（视觉序映射） ==================== */

/** @brief moveSection/swapSections 走视觉序映射：尺寸随逻辑段、载荷为
 *         (逻辑号, 原视觉序, 新视觉序)。 */
XQ_TEST(XHeaderView, moveSectionsAndFlag)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setDefaultSectionSize(hh, 40);
    XHeaderView_setCount(hh, 3);
    XHeaderView_resizeSection(hh, 2, 80);
    XQ_CHECK(!XHeaderView_sectionsMoved(hh));

    g_hvMovedHits = 0;
    g_hvMovedLogical = -9;
    g_hvGeomHits = 0;
    XObject_connect((XObject*)hh, XSignal(XHeaderView_sectionMoved_signal),
                      (XObject*)hh, xqHv_movedSlot, XConnectionType_Direct);
    XObject_connect((XObject*)hh,
                      XSignal(XHeaderView_geometriesChanged_signal),
                      (XObject*)hh, xqHv_geomSlot, XConnectionType_Direct);

    /* 对齐 Qt 6.8（qheaderview.cpp:699-759）：参数是视觉序号；尺寸按
     * 逻辑段存放不变（实测 moveSection(0,2) 后 sectionSize 三值不变），
     * 载荷 (logical, from, to)=(0,0,2)，视觉序变为 [1,2,0]。 */
    XHeaderView_moveSection(hh, 0, 2);
    XQ_CHECK(XHeaderView_sectionsMoved(hh));
    XQ_EQ_I64(g_hvMovedHits, 1);
    XQ_EQ_I64(g_hvMovedLogical, 0); /* 载荷逻辑号 = 被移动段的逻辑号 */
    /* 对标 Qt 6.8.3（2026-12-10 订正）：moveSection 不发
     * geometriesChanged——该信号全文件唯一发射点在 event()（
     * qheaderview.cpp:2817-2828），moveSection 函数体（699-752）只有
     * sectionMoved + 末段随动。旧断言 g_hvGeomHits >= 1 锁的是旧（错）
     * 行为，按 Qt 订正为 ==0（==0 能杀死旧实现：旧实现此处为 1）。 */
    XQ_EQ_I64(g_hvGeomHits, 0);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 40); /* 尺寸随逻辑段不变 */
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 40);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 80);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 2);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 1), 0);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 2), 1);
    XQ_EQ_I64(XHeaderView_logicalIndex(hh, 0), 1);
    XQ_EQ_I64(XHeaderView_logicalIndex(hh, 1), 2);
    XQ_EQ_I64(XHeaderView_logicalIndex(hh, 2), 0);
    /* 视觉序 [1,2,0] ⇒ 位置：段1=0、段2=40、段0=120。 */
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 1), 0);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 2), 40);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 0), 120);
    XQ_EQ_I64(XHeaderView_logicalIndexAt(hh, 50), 2);

    /* 对齐 Qt 6.8（qheaderview.cpp:761-807）：swapSections 也吃视觉序号；
     * 映射 [1,2,0] 上 swap(0,1) 实测载荷 (1,0,1)/(2,1,0)，交换后
     * 视觉序 [2,1,0]。 */
    XHeaderView_swapSections(hh, 0, 1);
    XQ_CHECK(XHeaderView_sectionsMoved(hh));
    XQ_EQ_I64(g_hvMovedHits, 3); /* 交换发两次（双向各一） */
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 2);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 1), 1);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 2), 0);

    /* 段数增减后映射仍是 0..count-1 的排列（追加恒等/缩容保留相对序）。 */
    XHeaderView_setCount(hh, 4);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 3), 3);
    XQ_EQ_I64(XHeaderView_logicalIndex(hh, 3), 3);
    XHeaderView_setCount(hh, 2);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 1);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 1), 0);

    XClassDelete((XClass*)hh);
}

/** @brief swapSections 不发 geometriesChanged（2026-12-10 对齐 Qt）。
 *
 *  Qt 6.8.3 swapSections（qheaderview.cpp:761-807）全程只有
 *  viewport->update() + 两条 sectionMoved + 末段随动，**无**
 *  geometriesChanged——该信号全文件唯一发射点在 event() 的
 *  Resize/FontChange/StyleChange/Hide/Show 分支（qheaderview.cpp:
 *  2816-2828）。视觉序互换不改变段长分布 ⇒ 段几何事实上未变；旧行为
 *  每次 swap 多发一次，宿主会在无几何变化时白做一轮摆位（矩阵 5232）。
 *  断言 g_hvGeomHits==0 能杀死旧实现（旧实现 = 1）。
 */
XQ_TEST(XHeaderView, swapSectionsDoesNotEmitGeometriesChanged)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setDefaultSectionSize(hh, 40);
    XHeaderView_setCount(hh, 3);
    XHeaderView_resizeSection(hh, 2, 80);
    /* 探针在装配完成后连接并清零 ⇒ 计数只含 swap 一拍（缺省 Interactive
     * 模式下末段随动 xhv_stretchMaybe 早退，不产生几何信号）。 */
    g_hvGeomHits = 0;
    g_hvMovedHits = 0;
    XObject_connect((XObject*)hh,
                      XSignal(XHeaderView_geometriesChanged_signal),
                      (XObject*)hh, xqHv_geomSlot, XConnectionType_Direct);
    XObject_connect((XObject*)hh, XSignal(XHeaderView_sectionMoved_signal),
                      (XObject*)hh, xqHv_movedSlot, XConnectionType_Direct);
    XHeaderView_swapSections(hh, 0, 1);
    /* 核心断言：swap 不发 geometriesChanged（旧行为发 1 次 ⇒ 杀）。 */
    XQ_EQ_I64(g_hvGeomHits, 0);
    /* sectionMoved 契约保持：双向两条（载荷口径见 moveSectionsAndFlag）。 */
    XQ_EQ_I64(g_hvMovedHits, 2);
    /* 交换本体仍生效（防「删信号误删交换」）。 */
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 1);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 1), 0);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 80); /* 尺寸随逻辑段不变 */
    XClassDelete((XClass*)hh);
}

/* ==================== 状态持久化：视觉序映射 ==================== */

#if XByteArray_ON
/** @brief [HV5 2026-12-08] saveState → 改小视图宽 → 改回原宽 →
 *         restoreState ⇒ 各段宽与保存时逐一相等；restore 期间
 *         sectionResized 不误发；restore 完成后正常钳制恢复。
 *
 *  对齐依据（Qt 6.8.3 qheaderview.cpp）：
 *  - saveState 落逐段**原始宽**（QHeaderViewPrivate::write，
 *    :4026-4054），read 全程**直写**字段与 sectionItems、中途不做任何
 *    resizeSections（:4150-4176）⇒ 保存/恢复是精确往返。本机 Qt 探针
 *    （B2C hv5 取证）：src min=40 size0=10 → restore 后 size0=10，
 *    **未被抬到 40**。
 *  - 快照下限是哨兵 -1 时不得落字体度量下限：旧代码在 restore 逐段
 *    应用里按 xhv_clampSize 用「恢复后的下限」再钳一次（55 被抬到度量
 *    56），即 B2C 登记的偏差；修复后直写快照值。
 *  - 「第二钳」的发生地是 restore 应用期经 setter 间接触发的几何引擎
 *    （setCount 尾钩 xhv_stretchMaybe / setMinimumSectionSize 的抬升与
 *    自动重排链，按**当前**视口宽改写段宽并逐段发 sectionResized）——
 *    修复后 restoreState 应用期置静默闸（m_stateRestoring，对标
 *    XItemSelectionModel 的 m_quiet），闸内一律早退。
 *  - restore 尾部对标 Qt read 尾部（:4204-4209）重立末段快照 + 补一次
 *    重排（Qt 延迟一拍、本库同步收敛）⇒ restore 完成后正常钳制恢复。 */
XQ_TEST(XHeaderView, stateRestoreExactAfterViewResize)
{
    XHeaderView* src = XHeaderView_create(NULL, 0, 0);
    XHeaderView* dst = XHeaderView_create(NULL, 0, 0);
    XByteArray* state;
    int saved[3];
    int i;
    XQ_REQUIRE(src != NULL && dst != NULL);
    /* B2C hv5 原形：min=0 时经 resizeSection 落 55px（低于哨兵 -1 的
     * 字体度量下限），再把下限复位为哨兵（Qt setMinimumSectionSize
     * 允许 -1，qheaderview.cpp:1561-1585）⇒ 快照里就是
     * 「55/120/180 + min=-1」。 */
    XHeaderView_setMinimumSectionSize(src, 0);
    XHeaderView_setCount(src, 3);
    XHeaderView_resizeSection(src, 0, 55);
    XHeaderView_resizeSection(src, 1, 120);
    XHeaderView_resizeSection(src, 2, 180);
    XHeaderView_setMinimumSectionSize(src, -1);
    state = XHeaderView_saveState(src);
    XQ_REQUIRE(state != NULL);
    for (i = 0; i < 3; ++i)
        saved[i] = XHeaderView_sectionSize(src, i);
    XQ_EQ_I64(saved[0], 55);
    /* 改小视图宽 → 改回原宽：独立表头 resize 事件以自身宽作池可用长
     * （Qt QHeaderView 自持视口、Resize→resizeSections 同款）。目标表头
     * 先开 stretchLast ⇒ restore 应用期（段数 0→3）setCount 尾钩会按
     * 当前视口宽重排新段——修复前这里按宽改写并发 sectionResized
     * （「第二钳」实测 [HV5-B]），修复后静默闸内早退。 */
    XHeaderView_setStretchLastSection(dst, true);
    XWidget_resize((XWidget*)dst, 300, 24); /* 改小视图宽 */
    XWidget_resize((XWidget*)dst, 700, 24); /* 改回原宽 */
    g_hvResizeHits = 0;
    XObject_connect((XObject*)dst,
                      XSignal(XHeaderView_sectionResized_signal),
                      (XObject*)dst, xqHv_resizedSlot,
                      XConnectionType_Direct);
    XQ_CHECK(XHeaderView_restoreState(dst, state));
    XQ_CHECK_MSG(g_hvResizeHits == 0,
                 "restore 期间 sectionResized 不误发（hits=%d）",
                 g_hvResizeHits);
    XObject_disconnect((XObject*)dst,
                         XSignal(XHeaderView_sectionResized_signal),
                         (XObject*)dst, xqHv_resizedSlot);
    /* 各段宽与保存时逐一相等（55 不得被度量下限抬起）。 */
    for (i = 0; i < 3; ++i)
        XQ_EQ_I64(XHeaderView_sectionSize(dst, i), saved[i]);
    /* restore 完成后恢复正常钳制：重开 stretchLast（快照里
     * stretchLast=0 ⇒ 恢复写回 false）+ 推新视口宽 ⇒ 末段吃满余量；
     * 非池段被 [min,max] 正常钳制（55 → 度量下限，正常路径语义）。 */
    XHeaderView_setStretchLastSection(dst, true);
    XHeaderView_setStretchViewportLength(dst, 760);
    XQ_EQ_I64(XHeaderView_sectionSize(dst, 2),
              760 - XHeaderView_sectionSize(dst, 0) -
                  XHeaderView_sectionSize(dst, 1));
    XClassDelete((XClass*)state);
    XClassDelete((XClass*)src);
    XClassDelete((XClass*)dst);
}
#endif /* XByteArray_ON */

#if XByteArray_ON
/** @brief [第六波 HEADER lane] restoreState 的**信号面**对齐 Qt 6.8：
 *         Qt qheaderview.cpp:1747-1750 在 d->read() 成功后无条件
 *         `emit sortIndicatorChanged(section, order)`——同值也发；而 d->read
 *         全程直写字段、不发其它信号（:4061-4224）。旧实现经
 *         XHeaderView_setSortIndicator 恢复（同值早退 ⇒ 零发射），并经
 *         setCount / setSortIndicatorClearable 多发 sectionCountChanged /
 *         sortIndicatorClearableChanged ⇒ 本用例把三者一起钉死。
 *  杀旧行为的三处判据：① 恢复前后**同值**仍须 sortIndicatorChanged=1；
 *  ② 段数 5→3 不得发 sectionCountChanged；③ clearable false→true 不得发
 *  sortIndicatorClearableChanged。三者旧版任一都会红。 */
XQ_TEST(XHeaderView, restoreStateSignalSurfaceUnconditionalSortOnly)
{
    XHeaderView* src = XHeaderView_create(NULL, 0, 0);
    XHeaderView* dst = XHeaderView_create(NULL, 0, 0);
    XByteArray* state;
    XQ_REQUIRE(src != NULL && dst != NULL);
    /* 快照源：3 段、段号 2 降序、clearable=true。 */
    XHeaderView_setDefaultSectionSize(src, 40);
    XHeaderView_setCount(src, 3);
    XHeaderView_setSortIndicator(src, 2, XHeaderViewSortOrder_Descending);
    XHeaderView_setSortIndicatorShown(src, true);
    XHeaderView_setSortIndicatorClearable(src, true);
    state = XHeaderView_saveState(src);
    XQ_REQUIRE(state != NULL);
    /* 目标：5 段（恢复时 5→3）、排序指示器**已同值**（2/降序）、
     * clearable=false（恢复时 false→true）。 */
    XHeaderView_setCount(dst, 5);
    XHeaderView_setSortIndicator(dst, 2, XHeaderViewSortOrder_Descending);
    XHeaderView_setSortIndicatorClearable(dst, false);
    XObject_connect((XObject*)dst,
                    XSignal(XHeaderView_sortIndicatorChanged_signal),
                    (XObject*)dst, xqHv_sortSlot, XConnectionType_Direct);
    XObject_connect((XObject*)dst,
                    XSignal(XHeaderView_sectionCountChanged_signal),
                    (XObject*)dst, xqHv_countSlot, XConnectionType_Direct);
    XObject_connect((XObject*)dst,
                    XSignal(XHeaderView_sortIndicatorClearableChanged_signal),
                    (XObject*)dst, xqHv_clearableSlot, XConnectionType_Direct);
    g_hvSortHits = 0;
    g_hvCountHits = 0;
    g_hvClearableHits = 0;
    XQ_CHECK(XHeaderView_restoreState(dst, state));
    /* ① 无条件一次（旧版同值零发射 ⇒ g_hvSortHits==0，红）。 */
    XQ_EQ_I64(g_hvSortHits, 1);
    XQ_EQ_I64(g_hvSortSection, 2);
    XQ_EQ_I64(g_hvSortOrder, XHeaderViewSortOrder_Descending);
    /* ② 段数变化不报（旧版 setCount ⇒ 1 次，红）。 */
    XQ_EQ_I64(g_hvCountHits, 0);
    /* ③ clearable 变化不报（旧版 setter ⇒ 1 次，红）。 */
    XQ_EQ_I64(g_hvClearableHits, 0);
    /* 值确实恢复（不是靠"不发信号"偷懒不落字段）。 */
    XQ_EQ_I64(XHeaderView_count(dst), 3);
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(dst), 2);
    XQ_EQ_I64(XHeaderView_sortIndicatorOrder(dst),
              XHeaderViewSortOrder_Descending);
    XQ_CHECK(XHeaderView_isSortIndicatorClearable(dst));
    XObject_disconnect((XObject*)dst,
                        XSignal(XHeaderView_sortIndicatorChanged_signal),
                        (XObject*)dst, xqHv_sortSlot);
    XObject_disconnect((XObject*)dst,
                        XSignal(XHeaderView_sectionCountChanged_signal),
                        (XObject*)dst, xqHv_countSlot);
    XObject_disconnect((XObject*)dst,
                        XSignal(XHeaderView_sortIndicatorClearableChanged_signal),
                        (XObject*)dst, xqHv_clearableSlot);
    XClassDelete((XClass*)state);
    XClassDelete((XClass*)src);
    XClassDelete((XClass*)dst);
}

/** @brief saveState/restoreState 往返视觉序（v2 格式），并兼容 v1。 */
XQ_TEST(XHeaderView, stateRoundTripVisualOrder)
{
    XHeaderView* src = XHeaderView_create(NULL, 0, 0);
    XHeaderView* dst = XHeaderView_create(NULL, 0, 0);
    XByteArray* state;
    XQ_REQUIRE(src != NULL && dst != NULL);
    XHeaderView_setDefaultSectionSize(src, 40);
    XHeaderView_setCount(src, 3);
    XHeaderView_resizeSection(src, 2, 80);
    XHeaderView_moveSection(src, 0, 2); /* 视觉序 [1,2,0] */

    state = XHeaderView_saveState(src);
    XQ_REQUIRE(state != NULL);
    /* 魔数/版本为 v2（追加视觉序映射）。 */
    XQ_CHECK(strncmp((const char*)XByteArray_constData(state), "XHV002", 6) == 0);
    XQ_CHECK(XHeaderView_restoreState(dst, state));
    XQ_EQ_I64(XHeaderView_count(dst), 3);
    XQ_EQ_I64(XHeaderView_sectionSize(dst, 2), 80);
    XQ_EQ_I64(XHeaderView_visualIndex(dst, 0), 2);
    XQ_EQ_I64(XHeaderView_visualIndex(dst, 1), 0);
    XQ_EQ_I64(XHeaderView_visualIndex(dst, 2), 1);
    XQ_CHECK(XHeaderView_sectionsMoved(dst));
    XClassDelete((XClass*)state);
    XClassDelete((XClass*)src);
    XClassDelete((XClass*)dst);
}
#endif /* XByteArray_ON */

/* ==================== 状态持久化：尾部字段（HV6 2026-12-08） ==================== */

#if XByteArray_ON
/** @brief [HV6] 按快照格式解析 7 位定宽整数字段（含负号；测试侧独立
 *         解析器，与产品 xhv_stateReadInt 互为佐证）。 */
static bool xqHv_parseStateInt7(const char* p, int* out)
{
    int sign = 1;
    int value = 0;
    int consumed = 0;
    if (p[0] == '-') {
        sign = -1;
        ++p;
        ++consumed;
    }
    for (; consumed < 7; ++consumed, ++p) {
        if (*p < '0' || *p > '9') return false;
        value = value * 10 + (*p - '0');
    }
    *out = sign * value;
    return true;
}
#endif /* XByteArray_ON */

#if XByteArray_ON
/** @brief [HV6 2026-12-08] saveState 后按 Qt 布局解析出尾字段
 *         lastSectionSize / viewportLength。
 *
 *  对齐依据（Qt 6.8.3 qheaderview.cpp）：QHeaderViewPrivate::write 尾部
 *  `out << lastSectionSize`（:4057；任务书引 6.8.0 :4053 同字段）；read
 *  尾部容忍读取 `in >> inLastSectionSize; if (in.status()==Ok)`
 *  （:4199-4203，**无版本闸**）⇒ 本库同样不递增版本，v2 主体后追加
 *  两个 7 位整数字段。视口长对应本库 K-73 引擎态 m_stretchViewportLen
 *  （Qt 自持 QAbstractScrollArea 视口不序列化；宿主推送口径）。 */
XQ_TEST(XHeaderView, stateTailFieldsPerQtLayout)
{
    XHeaderView* src = XHeaderView_create(NULL, 0, 0);
    XByteArray* state;
    const char* p;
    const char* end;
    int n;
    int tailLast;
    int tailViewport;
    XQ_REQUIRE(src != NULL);
    /* 非哨兵组合：视口长推 360；stretchLast 不开（且无单段 Stretch）
     * ⇒ 引擎不跑、末段快照宽保持哨兵 -1（不依赖缺省段宽/字体度量，
     * 两字段期望值全确定）。 */
    XHeaderView_setCount(src, 3);
    XHeaderView_resizeSection(src, 0, 55);
    XHeaderView_setStretchViewportLength(src, 360);
    state = XHeaderView_saveState(src);
    XQ_REQUIRE(state != NULL);
    p = (const char*)XByteArray_constData(state);
    end = p + (int)XByteArray_size_base((const XContainer*)state);
    /* 版本仍是 v2：尾部追加不递增版本 ⇒ 前段字节不变、旧档可读。 */
    XQ_CHECK(strncmp(p, "XHV002", 6) == 0);
    /* Qt 布局逐字段定位（7 位定宽十进制 + 1 位布尔，全 ASCII）：
     * 6 魔数 | orientation(7) n(7) default(7) min(7) max(7) |
     * 布尔 10 字节（stretchLast/sortShown/sortSection(7)/sortOrder/
     * sortClearable/clickable/movable/firstMovable/highlight/cascading）
     * | precision(7) alignment(7) | 每段 9 字节 x n | 视觉映射 7 x n |
     * 尾：lastSectionSize(7) viewportLen(7)。主体字节数 = 71 + 16n。 */
    XQ_CHECK(xqHv_parseStateInt7(p + 13, &n));
    XQ_EQ_I64(n, 3);
    {
        int bodyEnd = 71 + 16 * n;
        XQ_CHECK(xqHv_parseStateInt7(p + bodyEnd, &tailLast));
        XQ_CHECK(xqHv_parseStateInt7(p + bodyEnd + 7, &tailViewport));
        /* 恰好读尽：尾字段之外无多余字节。 */
        XQ_CHECK(p + bodyEnd + 14 == end);
        /* 末段快照宽 = 哨兵 -1；视口长 = 推送值 360。 */
        XQ_EQ_I64(tailLast, -1);
        XQ_EQ_I64(tailViewport, 360);
    }
    XClassDelete((XClass*)state);
    XClassDelete((XClass*)src);
}
#endif /* XByteArray_ON */

#if XByteArray_ON
/** @brief [HV6 2026-12-08] 恢复旧格式快照（截去尾部两字段）仍成功且
 *         段宽合理——旧档兼容：缺尾字段不报错、按旧路径回落。
 *
 *  旧路径口径（Qt read 尾部 :4205-4207 的「重立」分支）：末段快照宽
 *  快照里没有 ⇒ 以恢复后的末段**当前段宽**重立（本例 185），区别于
 *  带尾精确恢复的保存值 180（下一用例）。 */
XQ_TEST(XHeaderView, stateRestoreLegacyTruncatedTail)
{
    XHeaderView* src = XHeaderView_create(NULL, 0, 0);
    XHeaderView* dst = XHeaderView_create(NULL, 0, 0);
    XByteArray* state;
    XByteArray* legacy;
    char buf[256];
    int legacyLen;
    int snapLogical;
    int snapSize;
    XQ_REQUIRE(src != NULL && dst != NULL);
    /* 源表头带完整尾字段场景：stretchLast + 视口长 360 ⇒ 末段吃满
     * 余量 360-55-120=185；快照尾 lastSectionSize=180（该段成为末段
     * 时的段宽，Qt setNewLastSection :3490-3496 口径）。
     * 先落 min=0 再 resizeSection（同 stateRestoreExactAfterViewResize
     * 的口径）：哨兵 -1 的度量下限（实测 56）会把 55 抬成 56。 */
    XHeaderView_setMinimumSectionSize(src, 0);
    XHeaderView_setCount(src, 3);
    XHeaderView_resizeSection(src, 0, 55);
    XHeaderView_resizeSection(src, 1, 120);
    XHeaderView_resizeSection(src, 2, 180);
    XHeaderView_setStretchLastSection(src, true);
    XHeaderView_setStretchViewportLength(src, 360);
    state = XHeaderView_saveState(src);
    XQ_REQUIRE(state != NULL);
    /* 截去尾部 14 字节（两个 7 位整数字段）= 无尾 v2 旧档（前段字节
     * 逐字节一致；快照为纯 ASCII 无 NUL，可按 C 串拼装）。 */
    legacyLen = (int)XByteArray_size_base((const XContainer*)state) - 14;
    XQ_REQUIRE(legacyLen > 0 && legacyLen < (int)sizeof(buf));
    XMemcpy(buf, (const char*)XByteArray_constData(state), (size_t)legacyLen);
    buf[legacyLen] = '\0';
    legacy = XByteArray_create();
    XQ_REQUIRE(legacy != NULL);
    XQ_CHECK(XByteArray_append_utf8(legacy, buf));
    /* 旧档恢复成功（缺尾不报错），段宽与保存时逐段一致（直写路径）。 */
    XQ_CHECK(XHeaderView_restoreState(dst, legacy));
    XQ_EQ_I64(XHeaderView_sectionSize(dst, 0), 55);
    XQ_EQ_I64(XHeaderView_sectionSize(dst, 1), 120);
    XQ_EQ_I64(XHeaderView_sectionSize(dst, 2), 185);
    /* 旧路径回落：末段身份按「重立」推导（当前段宽 185）。 */
    XQ_CHECK(XHeaderView_lastSectionSnapshot(dst, &snapLogical, &snapSize));
    XQ_EQ_I64(snapLogical, 2);
    XQ_EQ_I64(snapSize, 185);
    /* 残尾（只带一个尾字段）＝非法数据，维持整体拒绝（接受集只增
     * 不减：旧代码对「主体+多余字节」本就拒绝）。 */
    {
        XByteArray* half;
        XHeaderView* probe = XHeaderView_create(NULL, 0, 0);
        char halfBuf[256];
        XQ_REQUIRE(probe != NULL);
        XMemcpy(halfBuf, (const char*)XByteArray_constData(state),
               (size_t)(legacyLen + 7));
        halfBuf[legacyLen + 7] = '\0';
        half = XByteArray_create();
        XQ_REQUIRE(half != NULL);
        XQ_CHECK(XByteArray_append_utf8(half, halfBuf));
        XQ_CHECK(!XHeaderView_restoreState(probe, half));
        XClassDelete((XClass*)half);
        XClassDelete((XClass*)probe);
    }
    XClassDelete((XClass*)legacy);
    XClassDelete((XClass*)state);
    XClassDelete((XClass*)src);
    XClassDelete((XClass*)dst);
}
#endif /* XByteArray_ON */

#if XByteArray_ON
/** @brief [HV6 2026-12-08] 带尾快照恢复 ⇒ 末段快照宽与视口长按保存值
 *         精确落地（残余根修的正面锁）。
 *
 *  对标 Qt read 尾部（qheaderview.cpp:4199-4209）：lastSectionSize 直接
 *  落账（:4199-4203，不经 setNewLastSection 以当前段宽重立）、只重立
 *  末段逻辑号（:4205-4207），补一次重排（:4208 doDelayedResizeSections，
 *  本库同步一次）——重排按**恢复后的视口长**（保存值 360）计算。 */
XQ_TEST(XHeaderView, stateTailFieldsAppliedOnRestore)
{
    XHeaderView* src = XHeaderView_create(NULL, 0, 0);
    XHeaderView* dst = XHeaderView_create(NULL, 0, 0);
    XByteArray* state;
    int snapLogical;
    int snapSize;
    XQ_REQUIRE(src != NULL && dst != NULL);
    /* 先落 min=0 再 resizeSection（同 stateRestoreExactAfterViewResize
     * 的口径）：哨兵 -1 的度量下限（实测 56）会把 55 抬成 56。 */
    XHeaderView_setMinimumSectionSize(src, 0);
    XHeaderView_setCount(src, 3);
    XHeaderView_resizeSection(src, 0, 55);
    XHeaderView_resizeSection(src, 1, 120);
    XHeaderView_resizeSection(src, 2, 180);
    XHeaderView_setStretchLastSection(src, true);
    XHeaderView_setStretchViewportLength(src, 360);
    state = XHeaderView_saveState(src);
    XQ_REQUIRE(state != NULL);
    /* 恢复前把 dst 推一个**不同**的视口长 500：若恢复未落保存值 360，
     * 重排会把末段顶到 500-175=325（可观测判据）。 */
    XHeaderView_setStretchViewportLength(dst, 500);
    XQ_CHECK(XHeaderView_restoreState(dst, state));
    /* 段宽与保存时逐段一致：重排按保存视口 360 计算，末段 =
     * max(360-175, 快照宽 180) = 185（而非 500 视口下的 325）。 */
    XQ_EQ_I64(XHeaderView_sectionSize(dst, 0), 55);
    XQ_EQ_I64(XHeaderView_sectionSize(dst, 1), 120);
    XQ_EQ_I64(XHeaderView_sectionSize(dst, 2), 185);
    /* 末段快照宽 = 保存值 180：只重立逻辑号、快照宽不被当前段宽 185
     * 覆写（对标 Qt read 尾部只重立 lastSectionLogicalIdx）。 */
    XQ_CHECK(XHeaderView_lastSectionSnapshot(dst, &snapLogical, &snapSize));
    XQ_EQ_I64(snapLogical, 2);
    XQ_EQ_I64(snapSize, 180);
    XClassDelete((XClass*)state);
    XClassDelete((XClass*)src);
    XClassDelete((XClass*)dst);
}
#endif /* XByteArray_ON */

/* ==================== 父子所有权 ==================== */

/** @brief 表头随父控件析构。 */
XQ_TEST(XHeaderView, parentOwnership)
{
    XWidget* host = XWidget_create(NULL, 0);
    XHeaderView* hh;
    XQ_REQUIRE(host != NULL);

    hh = XHeaderView_create(host, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 2);
    XQ_CHECK(XWidget_parentWidget((XWidget*)hh) == host);
    XQ_CHECK(XWidget_isAncestorOf(host, (XWidget*)hh));
    /* 表头随 host 析构，漏删即判 [LEAK]。 */
    XClassDelete((XClass*)host);
}

/* ==================== stretchSectionCount 口径（P0-77） ==================== */

/** @brief stretchSectionCount 统计「生效模式为 Stretch 的段数」，不含
 *         stretchLastSection。
 *
 *  Qt（qheaderview.cpp:1291-1295）直接返回 `d->stretchSections`：
 *  全局 Stretch 时为 count()（:1178），单段设置按新旧生效模式增减
 *  （:1209/:1213），段数变化时跟随（:1899/:2304）。此前本库返回
 *  `stretchLastSection ? 1 : 0`（把 Qt 口径写反）。 */
XQ_TEST(XHeaderView, stretchSectionCount)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);

    /* 无段：0（无论 stretchLastSection）。 */
    XQ_EQ_I64(XHeaderView_stretchSectionCount(hh), 0);
    XHeaderView_setStretchLastSection(hh, true);
    XQ_EQ_I64(XHeaderView_stretchSectionCount(hh), 0);
    XHeaderView_setStretchLastSection(hh, false);

    XHeaderView_setCount(hh, 3);
    XQ_EQ_I64(XHeaderView_stretchSectionCount(hh), 0); /* Interactive */

    /* 全局 Stretch ⇒ count()。 */
    XHeaderView_setSectionResizeMode(hh, XHeaderViewResizeMode_Stretch);
    XQ_EQ_I64(XHeaderView_stretchSectionCount(hh), 3);

    /* 逐段改回 Interactive ⇒ 减一（生效模式由 Stretch 变非 Stretch）。 */
    XHeaderView_setSectionResizeModeAt(hh, 1,
                                       XHeaderViewResizeMode_Interactive);
    XQ_EQ_I64(XHeaderView_stretchSectionCount(hh), 2);

    /* stretchLastSection 不计入 Stretch 段数（Qt 只返回 stretchSections）。 */
    XHeaderView_setStretchLastSection(hh, true);
    XQ_EQ_I64(XHeaderView_stretchSectionCount(hh), 2);
    XHeaderView_setStretchLastSection(hh, false);

    /* 段数变化跟随（新增段跟随全局 Stretch ⇒ 2 + 2）。 */
    XHeaderView_setCount(hh, 5);
    XQ_EQ_I64(XHeaderView_stretchSectionCount(hh), 4);

    /* 全局回 Interactive ⇒ 单段覆写被清（setSectionResizeMode 的覆写
     * 语义）⇒ 0。 */
    XHeaderView_setSectionResizeMode(hh, XHeaderViewResizeMode_Interactive);
    XQ_EQ_I64(XHeaderView_stretchSectionCount(hh), 0);

    XClassDelete((XClass*)hh);
}

/* ============ sectionHandleDoubleClicked 发射点（Qt 6.8 口径） ============ */

/** @brief 双击 Interactive 模式的分隔线手柄 ⇒ 发射
 *         sectionHandleDoubleClicked(handle)（qheaderview.cpp:2745-2747）；
 *         双击段内（非手柄）⇒ 发射 sectionDoubleClicked（:2759）。
 *
 *  本用例锁的是「句柄实现真的发射」：VXHeaderView_mouseDoubleClickEvent
 *  的手柄分支早已命中手柄并调用
 *  XHeaderView_sectionHandleDoubleClicked_signal，但该 _signal 此前只
 *  (void)section 空转（无 xhv_emitInt）⇒ 连接方一直接不到。补齐后
 *  xhv_emitInt 走 XObject_emitSignal，载荷为手柄所在段的逻辑号。 */
XQ_TEST(XHeaderView, sectionHandleDoubleClickedEmit)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);

    XHeaderView_setDefaultSectionSize(hh, 50);
    XHeaderView_setCount(hh, 3);
    /* 三段各 50：段0 尾分隔线在 pos-1=49（命中热区 [46,52]）。 */

    g_hvHandleDblHits = 0;
    g_hvHandleDblSection = -9;
    g_hvSectionDblHits = 0;
    XObject_connect((XObject*)hh,
                      XSignal(XHeaderView_sectionHandleDoubleClicked_signal),
                      (XObject*)hh, xqHv_handleDblSlot, XConnectionType_Direct);
    XObject_connect((XObject*)hh,
                      XSignal(XHeaderView_sectionDoubleClicked_signal),
                      (XObject*)hh, xqHv_sectionDblSlot, XConnectionType_Direct);

    /* ① 手柄双击（x=49，段0 尾分隔线）：Qt 发 sectionHandleDoubleClicked(0)、
     *    不发 sectionDoubleClicked。独立表头缺省 sectionsClickable=false，
     *    Qt 双击口径不受 clickable 门控（qheaderview.cpp:2741-2760）。 */
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK, 49, 0);
    XQ_EQ_I64(g_hvHandleDblHits, 1);
    XQ_EQ_I64(g_hvHandleDblSection, 0);
    XQ_EQ_I64(g_hvSectionDblHits, 0);

    /* ② 段内双击（x=20，远离任何分隔线）：Qt 走 else 分支发
     *    sectionDoubleClicked(logicalIndexAt)，不发手柄双击。 */
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK, 20, 0);
    XQ_EQ_I64(g_hvHandleDblHits, 1);    /* 不追加 */
    XQ_EQ_I64(g_hvSectionDblHits, 1);

    /* ③ 手柄非 Interactive（Fixed）：Qt :2746 条件不满足 ⇒ 回落
     *    sectionDoubleClicked（本库 VXHeaderView_mouseDoubleClickEvent
     *    :506-508 补判模式，同口径）。段0 设为 Fixed 后 x=49 不再算手柄语义。 */
    XHeaderView_setSectionResizeModeAt(hh, 0, XHeaderViewResizeMode_Fixed);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK, 49, 0);
    XQ_EQ_I64(g_hvHandleDblHits, 1);    /* 仍不追加 */
    XQ_EQ_I64(g_hvSectionDblHits, 2);   /* 回落段双击 +1 */

    XClassDelete((XClass*)hh);
}

/* ==================== K-68 段拖拽换位（2026-11-14） ==================== */

/* 对齐依据（Qt 6.8.3 qheaderview.cpp，下机实测 6.8.3 源码）：
 *  - :2518-2528 mousePressEvent 建 MoveSection 手势——门控
 *    sectionsMovable && 非隐藏段 &&（firstSectionMovable || 非首段）；
 *  - :2580-2617 mouseMoveEvent 过 startDragDistance 后按「目标视觉段
 *    中点界」机算 target（visual==0 且逻辑 0 居首且首段不可动不成交）；
 *  - :2673-2682 mouseReleaseEvent 提交 moveSection(visualIndex(section),
 *    visualIndex(target))；已拖动 ⇒ 不走单击链（不发 sectionClicked、
 *    不翻指示器），未拖动 ⇒ 落单击链；
 *  - :699-759 程序化 moveSection **无开关门控**。 */

/** @brief sectionsMovable 拖拽换位与门控口径。 */
XQ_TEST(XHeaderView, sectionsMovableDragMove)
{
    XHeaderView* hh;

    /* ① movable=true（firstSectionMovable 缺省 true）：拖首段 → 次段。 */
    hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 3);            /* 三段各 100（水平缺省） */
    XHeaderView_setSectionsMovable(hh, true);
    XQ_CHECK(XHeaderView_isFirstSectionMovable(hh));
    g_hvMovedHits = 0;
    g_hvMovedLogical = -9;
    XObject_connect((XObject*)hh, XSignal(XHeaderView_sectionMoved_signal),
                    (XObject*)hh, xqHv_movedSlot, XConnectionType_Direct);
    /* 按下段 0（x=50 非手柄）→ 拖过阈值 → 段 1 中点右（x=180）→ 松手：
     * target=段 1 ⇒ 提交 moveSection(0,1)，载荷 (0,0,1)。 */
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 50, 0);
    xqHv_move(hh, 180, 0);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 180, 0);
    XQ_EQ_I64(g_hvMovedHits, 1);
    XQ_EQ_I64(g_hvMovedLogical, 0);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 1);
    XQ_EQ_I64(XHeaderView_logicalIndex(hh, 1), 0);
    XObject_disconnect((XObject*)hh,
                       XSignal(XHeaderView_sectionMoved_signal),
                       (XObject*)hh, xqHv_movedSlot);
    XClassDelete((XClass*)hh);

    /* ② movable=false（缺省）：同序列不动。 */
    hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 3);
    XQ_CHECK(!XHeaderView_sectionsMovable(hh));
    g_hvMovedHits = 0;
    XObject_connect((XObject*)hh, XSignal(XHeaderView_sectionMoved_signal),
                    (XObject*)hh, xqHv_movedSlot, XConnectionType_Direct);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 50, 0);
    xqHv_move(hh, 180, 0);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 180, 0);
    XQ_EQ_I64(g_hvMovedHits, 0);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 0);
    /* 程序化 moveSection 不受开关门控（qheaderview.cpp:699-759 无闸）。 */
    XHeaderView_moveSection(hh, 0, 2);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 2);
    XObject_disconnect((XObject*)hh,
                       XSignal(XHeaderView_sectionMoved_signal),
                       (XObject*)hh, xqHv_movedSlot);
    XClassDelete((XClass*)hh);

    /* ③ firstSectionMovable=false：首段不成手势；次段照常可拖。 */
    hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 3);
    XHeaderView_setSectionsMovable(hh, true);
    XHeaderView_setFirstSectionMovable(hh, false);
    g_hvMovedHits = 0;
    XObject_connect((XObject*)hh, XSignal(XHeaderView_sectionMoved_signal),
                    (XObject*)hh, xqHv_movedSlot, XConnectionType_Direct);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 50, 0);
    xqHv_move(hh, 180, 0);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 180, 0);
    XQ_EQ_I64(g_hvMovedHits, 0);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 0);
    /* 拖次段（x=150 → 280）：target=段 2 ⇒ 提交 moveSection(1,2)。 */
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 150, 0);
    xqHv_move(hh, 280, 0);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 280, 0);
    XQ_EQ_I64(g_hvMovedHits, 1);
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 1), 2);
    XObject_disconnect((XObject*)hh,
                       XSignal(XHeaderView_sectionMoved_signal),
                       (XObject*)hh, xqHv_movedSlot);
    XClassDelete((XClass*)hh);
}

/* ==================== K-73 stretchLastSection 引擎（2026-11-14） ==================== */

/* 对齐依据：Qt 6.8.3 qheaderview.cpp:1459-1467（setter 即 setNewLastSection
 * + resizeSections / restoreSizeOnPrevLastSection）、:3468-3516（末段快照
 * 与复原）、:3619-3623（末段 = qMax(stretchSectionLength, lastSectionSize)）。
 * 本机 Qt 6.8.3 offscreen 探针（/tmp/qsprobe，2026-11-14）逐值核对：
 * Interactive 100/150/200/缺省 + stretchLast ⇒ 638 视口末段 188、798 ⇒ 348、
 * 498 ⇒ 夹到快照 100；程序化末段 222 后改宽 col0 ⇒ 回吃余量 238；
 * hide 末列 ⇒ 次末列立即吃满余量。全局 Stretch ⇒ 末段随池等分不特判
 * （引擎跳过，池分配在视图侧 xtw_stretchColumnsToViewport）。 */
XQ_TEST(XHeaderView, stretchLastSectionEngine)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    int minS;
    int col0;
    XQ_REQUIRE(hh != NULL);
    minS = XHeaderView_minimumSectionSize(hh);
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 200);
    /* 段 3 维持缺省 100。视口长未推送 ⇒ 引擎不跑（setter 只立快照）。 */
    XHeaderView_setStretchLastSection(hh, true);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 100);

    /* 推送可用长 638 ⇒ 末段 = 638 − 450 = 188。 */
    XHeaderView_setStretchViewportLength(hh, 638);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 188);
    /* 798 ⇒ 348；498 ⇒ qMax(48, 快照 100) = 100（快照托底）。 */
    XHeaderView_setStretchViewportLength(hh, 798);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 348);
    XHeaderView_setStretchViewportLength(hh, 498);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 100);
    /* 程序化把末段抬到 222 ⇒ 快照 222；再推 638 ⇒ qMax(188, 222) = 222。 */
    XHeaderView_resizeSection(hh, 3, 222);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 222);
    XHeaderView_setStretchViewportLength(hh, 638);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 222);
    /* 改宽 col0 到 50 ⇒ resizeSection 先钳到度量下限（>0 才钳，
     * qheaderview.cpp:822-830；本条旧写死 50 是 Qt 探针那台机器字体的
     * 口径，本仓库 FT 真值下限更高）⇒ 余量 638 − col0 − 350 ≥ 快照 ⇒
     * 末段回吃余量。col0 取实际落库值，兼容「下限低于 50」的字体档。 */
    XHeaderView_resizeSection(hh, 0, 50);
    col0 = XHeaderView_sectionSize(hh, 0);
    XQ_CHECK(col0 == (50 > minS ? 50 : minS)); /* [min,max] 钳制 */
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 638 - col0 - 150 - 200);
    /* 关闭 ⇒ 旧末段按快照复原 222（restoreSizeOnPrevLastSection）。 */
    XHeaderView_setStretchLastSection(hh, false);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 222);

    /* 隐藏末段 ⇒ 末段身份切换：旧末段按快照复原、新末段（段 2）吃满
     * 余量 638 − col0 − 150（对标探针 D）。隐藏段尺寸表项仍保留
     * （sectionSize 对隐藏段返回 0，见头文件 @note，故不直接断言段 3）。 */
    XHeaderView_setStretchLastSection(hh, true);
    XHeaderView_setStretchViewportLength(hh, 638);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 638 - col0 - 150 - 200);
    XHeaderView_hideSection(hh, 3);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 638 - col0 - 150);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 0);
    /* 再显示 ⇒ 末段回到段 3：段 2 复原到成为末段前的快照 200（证明
     * 身份切换时的双向复原都发生了）、段 3 回吃余量。 */
    XHeaderView_showSection(hh, 3);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 200);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 638 - col0 - 150 - 200);

    /* 全局 Stretch：末段进拉伸池随其它段均分、引擎不特判（对标探针 A；
     * 表头级 Stretch 以当前可见总长均分：可见 4 段共 638 ⇒ 638/4 = 159
     * 余 2，余数按视觉序前置分摊给首两段（Qt qheaderview.cpp:3624-3626）
     * ⇒ 视觉序 0/1 各 160、2/3 各 159。旧口径把余数整份丢弃、断言「各
     * 159」，§B3/2026-11-15 池口径重写后按 Qt 原文改锁（不改框架）。 */
    XHeaderView_setSectionResizeMode(hh, XHeaderViewResizeMode_Stretch);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 160);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 159);
    XHeaderView_setStretchViewportLength(hh, 638);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 159);
    XClassDelete((XClass*)hh);
}

/* ==================== K-73 per-section Stretch 池口径（复核 P1 承接） ==================== */

/* 对齐依据（Qt 6.8.3 qheaderview.cpp:3553-3640 延迟重排路径 + 本机探针
 * P1-1/2/4/5）：末段**强制**视为 Stretch 进池（:3555-3560），其它生效模式
 * 为 Stretch 的可见段同池均分（P1-2：池 {1,3} 各 194）；余数按视觉序逐池
 * 成员 +1（P1-5：池 {1,3} 余量 385 ⇒ 193/192）；余量 <= 0 ⇒ 整体跳过、
 * 池成员保现宽（:3591 `lengthToStretch > 0` 门，P1-4b：视口 298 末段保
 * 448）。全局 Stretch（m_resizeMode==Stretch）的池分配在视图侧分发器，
 * 引擎跳过（stretchLastSectionEngine 末块已锁）。 */
XQ_TEST(XHeaderView, stretchLastSectionPerSectionPool)
{
    XHeaderView* hh;

    /* ① 末段 per-section Stretch ⇒ 池 {末段} 吃满余量（探针 P1-1：
     *    638 − 370 = 268）。 */
    hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 120);
    XHeaderView_setSectionResizeModeAt(hh, 3,
                                       XHeaderViewResizeMode_Stretch);
    XHeaderView_setStretchLastSection(hh, true);
    XHeaderView_setStretchViewportLength(hh, 638);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 268);
    /* ② 余量 <= 0（298 − 370 < 0）⇒ 整体跳过、末段保现宽（探针 P1-4b）。
     *    旧实现此处会托底到 qMax(最小段宽, 快照)——与 Qt 不符，已修。 */
    XHeaderView_setStretchViewportLength(hh, 298);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 268);
    XClassDelete((XClass*)hh);

    /* ③ 中段 per-section Stretch + Interactive 末段 ⇒ 池 {1,3} 均分
     *    （探针 P1-2：余量 638 − 250 = 388 ⇒ 各 194）。 */
    hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 2, 150);
    XHeaderView_setSectionResizeModeAt(hh, 1,
                                       XHeaderViewResizeMode_Stretch);
    XHeaderView_setStretchLastSection(hh, true);
    XHeaderView_setStretchViewportLength(hh, 638);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 194);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 194);

    /* ④ 余数按视觉序逐池成员 +1（探针 P1-5：余量 635 − 250 = 385 ⇒
     *    192 余 1 ⇒ 池前者 +1：col1=193、col3=192）。 */
    XHeaderView_setStretchViewportLength(hh, 635);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 193);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 192);
    XClassDelete((XClass*)hh);
}

/** @brief 单段 Stretch 在 stretchLastSection **关闭**时也进池（Qt
 *         resizeSections 的 per-section 口径，qheaderview.cpp:3553-3640）。
 *  @details 原实现引擎以 `stretchLastSection` 为硬门 ⇒ 未开末段拉伸时
 *           单段 Stretch 是死开关（矩阵 XHeaderView 偏差之一）。
 *           2026-11-23 C6 起：只要存在可见单段 Stretch 即重排；同时补上
 *           非池段现宽的 [min,max] 钳制回写（Qt createSectionItems 同口径）。
 */
XQ_TEST(XHeaderView, perSectionStretchWithoutStretchLast)
{
    XHeaderView* hh;
    int minS;
    int colS;

    /* ① 无 stretchLast：三列 50/50/50，列 1 Stretch ⇒ 非池段先按
     *    [min,max] 钳制回写（下限 = 当前字体度量），池段吃满剩余。
     *    下限随字体变化（2026-11-26 起为 FT face max_advance + margin），
     *    故期望值按下限现算，不写死 50/200。 */
    hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    minS = XHeaderView_minimumSectionSize(hh);
    colS = 50 > minS ? 50 : minS; /* 非池段钳制后的实际宽 */
    XHeaderView_setCount(hh, 3);
    XHeaderView_setSectionSize(hh, 0, 50);
    XHeaderView_setSectionSize(hh, 1, 50);
    XHeaderView_setSectionSize(hh, 2, 50);
    XHeaderView_setSectionResizeModeAt(hh, 1,
                                       XHeaderViewResizeMode_Stretch);
    XHeaderView_setStretchViewportLength(hh, 300);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), colS);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 300 - 2 * colS);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), colS);

    /* ② 打开 stretchLast：池 {1,2} 均分余量 300 − colS（余数按视觉序
     *    前置 +1，qheaderview.cpp:3624-3626）。 */
    XHeaderView_setStretchLastSection(hh, true);
    XHeaderView_setStretchViewportLength(hh, 300); /* 同值闸：重推一次 */
    {
        int rest = 300 - colS;
        XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), rest / 2 + rest % 2);
        XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), rest / 2);
    }

    /* ③ 关闭 stretchLast：旧末段按快照复原，再回到单段 Stretch 池
     *    ⇒ 列 1 重新吃满余量。 */
    XHeaderView_setStretchLastSection(hh, false);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 300 - 2 * colS);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), colS);

    /* ④ 非池段正宽按 [min,max] 钳制回写（10 → minimumSectionSize；
     *    0 宽保留 resizeSection(0,0) 的存储语义，不抬到 min）。
     *    期望值按**各自钳制后的落库宽**算：10 → minS，50 → max(50,minS)
     *    （FT 真值下限 56 时两者都落 minS；点阵回退下限更小时 50 保持）。 */
    minS = XHeaderView_minimumSectionSize(hh);
    colS = 50 > minS ? 50 : minS;
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 10);
    XHeaderView_setSectionSize(hh, 2, 50);
    XHeaderView_setSectionSize(hh, 3, 0);
    XHeaderView_setSectionResizeModeAt(hh, 1,
                                       XHeaderViewResizeMode_Stretch);
    XHeaderView_setStretchViewportLength(hh, 300);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), minS);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 0);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 300 - minS - colS);

    XClassDelete((XClass*)hh);

    /* ⑤ 独立表头 resize ⇒ 自身宽自动作为池可用长（Qt QHeaderView 自持
     *    视口、Resize→resizeSections；无需宿主推送）。 */
    hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    minS = XHeaderView_minimumSectionSize(hh);
    colS = 40 > minS ? 40 : minS; /* 非池段钳制后的实际宽 */
    XHeaderView_setCount(hh, 3);
    XHeaderView_setSectionSize(hh, 0, 40);
    XHeaderView_setSectionSize(hh, 1, 40);
    XHeaderView_setSectionSize(hh, 2, 40);
    XHeaderView_setSectionResizeModeAt(hh, 1,
                                       XHeaderViewResizeMode_Stretch);
    XWidget_resize((XWidget*)hh, 300, 24);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 300 - 2 * colS);
    XClassDelete((XClass*)hh);
}

/* ==================== K-73b 裸 XTableView 视口长推送（2026-11-14） ==================== */

/* 对齐依据：Qt 6.8.3 QTableView::updateGeometries 以**视口几何**为事实源
 * 摆水平表头（`d->horizontalHeader->setGeometry(vg.left(), horizontalTop,
 * vg.width(), height)`，vg=视口几何，qtableview.cpp:2301,2309）；触发点
 * 是 QAbstractItemView::resizeEvent（qabstractitemview.cpp:2588-2592）。
 * 本库裸 XTableView（无 XTableWidget 宿主）此前无人推视口长 ⇒ 引擎因
 * <0 永不跑；现在视图自己的 resizeEvent 与视口事件覆写（滚动条显隐等
 * 无 resize 的视口几何变化）走 syncViewportLength 同值闸推送。列宽路径
 * （setColumnWidth）**没有**推送点：内容宽变化只翻横条、不改视口宽
 * （XTableView_setColumnWidth 注），其引擎触发由表头侧 resizeSection
 * 尾钩承载——下方「程序化抬末段」步断言的正是该尾钩+快照托底口径。 */
XQ_TEST(XHeaderView, bareTableViewViewportPush)
{
    XTableView* tv = XTableView_create(NULL, 0);
    XHeaderView* hh;
    int avail;
    XQ_REQUIRE(tv != NULL);
    XTableView_setColumnWidth(tv, 0, 100);
    XTableView_setColumnWidth(tv, 1, 150);
    XTableView_setColumnWidth(tv, 2, 200);
    hh = XTableView_horizontalHeader(tv);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setStretchLastSection(hh, true);
    /* 视口长未推送 ⇒ 引擎不跑（末段维持 setColumnWidth 的 200）。 */
    XQ_EQ_I64(XTableView_columnWidth(tv, 2), 200);

    /* resize ⇒ resizeEvent 先落父链几何（视口矩形/滚动条显隐收敛），
     * 再推视口宽 ⇒ 末段 = 视口宽 − 其余两列合计 250。 */
    XWidget_resize((XWidget*)tv, 638, 120);
    avail = XWidget_width(XAbstractScrollArea_viewport(
              (XAbstractScrollArea*)tv));
    XQ_CHECK(avail > 250 + 200); /* 场景前提：余量足、不触快照托底。 */
    XQ_EQ_I64(XTableView_columnWidth(tv, 2), avail - 250);

    /* 再加宽 ⇒ resizeEvent 路径重推（快照 200 不抬下限，余量回吃）。 */
    XWidget_resize((XWidget*)tv, 800, 120);
    avail = XWidget_width(XAbstractScrollArea_viewport(
              (XAbstractScrollArea*)tv));
    XQ_EQ_I64(XTableView_columnWidth(tv, 2), avail - 250);

    /* 列宽变化路径：末段程序化抬到 700（> 当前余量 avail−250 ≈ 546）
     * ⇒ resizeSection 尾钩引擎按快照托底 ⇒ 700（setColumnWidth 的
     * sync 推送在此为同值闸 no-op，不得干扰快照口径）。 */
    XTableView_setColumnWidth(tv, 2, 700);
    XQ_EQ_I64(XTableView_columnWidth(tv, 2), 700);
    /* 再加宽窗口 ⇒ 余量反超快照 ⇒ 末段回吃余量（resizeEvent 重推口径：
     * target = qMax(余量, 快照 700)，余量 = avail − 250 > 700）。 */
    XWidget_resize((XWidget*)tv, 1000, 120);
    avail = XWidget_width(XAbstractScrollArea_viewport(
              (XAbstractScrollArea*)tv));
    XQ_CHECK(avail - 250 > 700);
    XQ_EQ_I64(XTableView_columnWidth(tv, 2), avail - 250);
    XClassDelete((XClass*)tv);
}

/* ==================== minimumSectionSize 字体度量口径（2026-11-18） ==================== */

/* 对齐依据：Qt 6.8 QHeaderView::minimumSectionSize
 * （qheaderview.cpp:1549-1559）
 *   if (d->minimumSectionSize == -1) {
 *       int margin = 2 * style()->pixelMetric(PM_HeaderMargin, ...);
 *       if (horizontal) return fontMetrics().maxWidth() + margin;
 *       return fontMetrics().height() + margin;
 *   }
 * 私有构造初值 minimumSectionSize(-1)（qheaderview_p.h:68）——未显式
 * 设置时永远按当前字体度量，字体变化结果跟随。X 旧口径按方向取
 * offscreen 实测常量 40/21（只在 Qt 缺省字体下成立）已作废。 */
XQ_TEST(XHeaderView, minimumSectionSizeMetrics)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XHeaderView* vh = XHeaderView_create(NULL, 0, 1);
    XFont font;
    int baseH;
    int baseV;
    int bigH;
    int bigV;
    XQ_REQUIRE(hh != NULL && vh != NULL);

    /* 未显式设置 ⇒ 度量口径（与独立重算值一致，非写死常量）。 */
    baseH = XHeaderView_minimumSectionSize(hh);
    baseV = XHeaderView_minimumSectionSize(vh);
    XQ_CHECK(baseH > 0);
    XQ_CHECK(baseV > 0);
    XQ_EQ_I64(baseH, xqHv_metricsMinimum(hh));
    XQ_EQ_I64(baseV, xqHv_metricsMinimum(vh));

    /* 改字号（像素大小翻倍）⇒ 度量值严格变大（getter 跟随当前字体）。 */
    XFont_init(&font);
    XFont_setPixelSize(&font, 32);
    XWidget_setFont((XWidget*)hh, &font);
    XWidget_setFont((XWidget*)vh, &font);
    XClassDeinit(&font);
    bigH = XHeaderView_minimumSectionSize(hh);
    bigV = XHeaderView_minimumSectionSize(vh);
    XQ_CHECK(bigH > baseH);
    XQ_CHECK(bigV > baseV);
    XQ_EQ_I64(bigH, xqHv_metricsMinimum(hh));
    XQ_EQ_I64(bigV, xqHv_metricsMinimum(vh));

    /* 显式设置后不再跟随字体；setMinimumSectionSize(-1) 回到度量口径
     * （此时基准是**新字体**的度量值）。 */
    XHeaderView_setMinimumSectionSize(hh, 50);
    XHeaderView_setMinimumSectionSize(vh, 50);
    XQ_EQ_I64(XHeaderView_minimumSectionSize(hh), 50);
    XQ_EQ_I64(XHeaderView_minimumSectionSize(vh), 50);
    XHeaderView_setMinimumSectionSize(hh, -1);
    XHeaderView_setMinimumSectionSize(vh, -1);
    XQ_EQ_I64(XHeaderView_minimumSectionSize(hh), bigH);
    XQ_EQ_I64(XHeaderView_minimumSectionSize(vh), bigV);

    /* 小于 -1 仍拒绝（Qt `if (size < -1 || size > maxSizeSection) return;`，
     * qheaderview.cpp:1564-1565）：值保持度量口径不变。 */
    XHeaderView_setMinimumSectionSize(hh, -2);
    XQ_EQ_I64(XHeaderView_minimumSectionSize(hh), bigH);

    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)vh);
}

/* ==================== 度量入口 = FT face max_advance 真值（2026-11-26） ==================== */

/* 对齐依据三层，逐层可证：
 * ① Qt 6.8 缺省 minimumSectionSize = fontMetrics().maxWidth() + 2×margin
 *    （qheaderview.cpp:1549-1559）；
 * ② QFontMetrics::maxWidth() = qRound(engine->maxCharWidth())
 *    （qfontmetrics.cpp:366-371），FT 引擎的 maxCharWidth =
 *    QFixed::fromFixed(face->size->metrics.max_advance)
 *    （qfontengine_ft.cpp:2269-2275）；该 max_advance 由捆绑 FreeType 按
 *    FT_PIX_ROUND(face->max_advance_width × x_scale) 算出
 *    （Library/freetype/src/base/ftobjs.c:3193），face->max_advance_width
 *    即 hhea.advanceWidthMax（Library/freetype/src/sfnt/sfobjs.c:1412-1413）；
 * ③ 仓库捆绑缺省字体 XFontOutlineCommon（Noto Sans CJK SC，upem=1000）
 *    实测 hhea.advanceWidthMax=3000（=3em），且**没有任何 Unicode 码点**
 *    映射到该宽字形（GSUB 专用）⇒ 12pt/96dpi（16px）下 maxWidth=48、
 *    缺省下限 56；旧的「ASCII/CJK 逐字符采样」口径只能取到 1em=16
 *    ⇒ 下限 24（小 2.3 倍）。这就是本条锁的回归靶子。 */
XQ_TEST(XHeaderView, minimumSectionSizeFromPainterMetric)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XHeaderView* vh = XHeaderView_create(NULL, 0, 1);
    XFont font;
    XStyle* style;
    int margin;
    int entry;
    int entryBig;
    int em;
    int px;
    XQ_REQUIRE(hh != NULL && vh != NULL);

    style = XWidget_style((const XWidget*)hh);
    /* 样式缺失时 CommonStyle 的 PM_HeaderMargin 缺省 4（XCommonStyle.c:3810）。 */
    margin = 2 * (style ? XStyle_pixelMetric_base(style, XStylePM_HeaderMargin,
                                                  NULL)
                        : 4);
    font = XWidget_fontMetrics((const XWidget*)hh);
    px = XFont_pixelSize(&font);
    if (px <= 0)
        px = XPainter_fontPixelSize(XFont_pointSizeF(&font));

    /* ① 锁：缺省值 == 度量入口值 + 2×PM_HeaderMargin（水平）；
     *    垂直支仍走 fontMetrics().height()。 */
    entry = XPainter_maxCharAdvance(&font);
    XQ_CHECK(entry > 0); /* 场景前提：有可解析字库（FT 或点阵回退） */
    XQ_EQ_I64(XHeaderView_minimumSectionSize(hh), entry + margin);
    XQ_EQ_I64(XHeaderView_minimumSectionSize(vh),
              XPainter_textHeight(&font) + margin);

    /* ② 锁：入口 == XFontFt 家族槽 face 的 max_advance（Qt 的 maxWidth
     *    真值通道），且 == 3×全角步进（捆绑字体 hhea 3em 实测口径）。
     *    样本口径回潮（只取 1em）时本条即红。 */
    em = XPainter_textWidth(&font, "\xE6\xB1\x89"); /* 汉（全角 = 1em） */
    XQ_CHECK(em > 0);
#if XFONT_FT_ON
    {
        int ftPx = 0;
        if (XFontFt_fileMaxAdvance(&font, px, &ftPx)) {
            XQ_EQ_I64(entry, ftPx);
            XQ_EQ_I64(ftPx, em * 3);
        } else {
            /* 字体文件缺席 ⇒ 家族槽落位图回退（本环境不走 3em 口径）：
             * 采样回退的步进仍不得小于全角步进。 */
            XQ_CHECK(entry >= em);
        }
    }
#else  /* !XFONT_FT_ON：无 FT 引擎通道，入口即采样回退 */
    XQ_CHECK(entry >= em);
#endif /* XFONT_FT_ON */

    /* ③ 锁：显式 setMinimumSectionSize 优先；-1 回度量口径。 */
    XHeaderView_setMinimumSectionSize(hh, 77);
    XQ_EQ_I64(XHeaderView_minimumSectionSize(hh), 77);
    XHeaderView_setMinimumSectionSize(hh, -1);
    XQ_EQ_I64(XHeaderView_minimumSectionSize(hh), entry + margin);

    /* ④ 锁：字号变化 ⇒ 缺省值随之变化（家族槽 face 经 FT_Set_Char_Size
     *    切到新字号后 max_advance 同比缩放，入口与缺省值同步跟随）。 */
    XFont_init(&font);
    XFont_setPixelSize(&font, 32);
    XWidget_setFont((XWidget*)hh, &font);
    XClassDeinit(&font);
    font = XWidget_fontMetrics((const XWidget*)hh);
    entryBig = XPainter_maxCharAdvance(&font);
    XQ_CHECK(entryBig > entry);
    XQ_EQ_I64(XHeaderView_minimumSectionSize(hh), entryBig + margin);
    XClassDeinit(&font);

    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)vh);
}

/* ==================== setMinimumSectionSize(-1) 与既有段抬升 ==================== */

/* 对齐依据：Qt 6.8 setMinimumSectionSize（qheaderview.cpp:1561-1585）：
 * -1 合法（文档「If the minimum section size is set to -1, QHeaderView
 * will use the font metrics size」）；仅当**抬高**下限时检查既有段，
 * 非 auto 模式逐**可见**段（跳过隐藏段，:1577-1578）经 resizeSection
 * 抬到新下限（逐段发 sectionResized）。 */
XQ_TEST(XHeaderView, minimumSectionSizeSentinelAndRaise)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    int metrics;
    int raise;
    XQ_REQUIRE(hh != NULL);
    metrics = XHeaderView_minimumSectionSize(hh);
    XHeaderView_setCount(hh, 3);
    XQ_REQUIRE(metrics > 10); /* 场景前提：默认段尺寸 100 高于度量下限。 */
    /* 段落到度量下限之下：>0 的 resizeSection 一律钳到 min
     * （qheaderview.cpp:822-830）⇒ 三段落库值 == metrics。旧写死 30 的
     * 口径只在「下限 < 30」的字体下成立；2026-11-26 起下限是 FT face
     * max_advance + margin（捆绑 3em 字体 12pt ⇒ 56），故按下限相对取值。 */
    XHeaderView_resizeSection(hh, 0, metrics - 1);
    XHeaderView_resizeSection(hh, 1, metrics - 1);
    XHeaderView_resizeSection(hh, 2, metrics - 1);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), metrics);
    XHeaderView_hideSection(hh, 2);

    g_hvResizeHits = 0;
    XObject_connect((XObject*)hh, XSignal(XHeaderView_sectionResized_signal),
                    (XObject*)hh, xqHv_resizedSlot, XConnectionType_Direct);

    /* 抬高下限 ⇒ 可见段抬到新下限（逐段发 sectionResized），隐藏段跳过。 */
    raise = metrics * 2;
    XHeaderView_setMinimumSectionSize(hh, raise);
    XQ_EQ_I64(XHeaderView_minimumSectionSize(hh), raise);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), raise);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), raise);
    XQ_EQ_I64(g_hvResizeHits, 2);
    XQ_EQ_I64(g_hvResizeOld, metrics);
    XQ_EQ_I64(g_hvResizeNew, raise);
    /* 隐藏段尺寸表项未被改写（Qt 隐藏段跳过；show 后恢复原尺寸）。 */
    XHeaderView_showSection(hh, 2);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), metrics);

    /* 降低/复位不收缩既有段（Qt 只在 needSizeCheck 时动既有段）。 */
    g_hvResizeHits = 0;
    XHeaderView_setMinimumSectionSize(hh, -1);
    XQ_EQ_I64(XHeaderView_minimumSectionSize(hh), metrics);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), raise);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), raise);
    XQ_EQ_I64(g_hvResizeHits, 0);

    XClassDelete((XClass*)hh);
}

/* ==================== sizeHint：Qt 段内容口径（qheaderview.cpp:475-505） ====== */

/** @brief sizeHint = 前 100 / 后 100 **可见段** sectionSizeFromContents 的
 *         expandedTo；**不是**段尺寸求和，也不把段尺寸当交叉轴。
 *  @details 权威：Qt 6.8.3 qheaderview.cpp:475-505。
 *           无模型纯几何表头的段内容回落 defaultSectionSize（本库
 *           VXHeaderView_sectionSizeFromContents 的防御性分支）⇒
 *           3 段默认宽 100 的水平表头 sizeHint 是 100×100，旧口径
 *           300×100 已作废；隐藏段跳过（全隐藏 ⇒ 空内容 ⇒ 0×0）；
 *           程序化 resizeSection 不改内容型 sizeHint。 */
XQ_TEST(XHeaderView, sizeHintContentExpandedNotSectionSum)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XHeaderView* vh = XHeaderView_create(NULL, 0, 1);
    XSize hint;
    int defH;
    int defV;
    XQ_REQUIRE(hh != NULL && vh != NULL);
    defH = XHeaderView_defaultSectionSize(hh);
    defV = XHeaderView_defaultSectionSize(vh);

    XHeaderView_setCount(hh, 3);
    XQ_EQ_I64(XHeaderView_length(hh), defH * 3);
    hint = XWidget_sizeHint_base((XWidget*)hh);
    XQ_CHECK_MSG(hint.width == defH && hint.height == defH,
                 "hint=%dx%d expect 内容口径 %dx%d（不是段尺寸和 %d）",
                 hint.width, hint.height, defH, defH, defH * 3);
    /* 段尺寸变化不参与 sizeHint（内容没变）。 */
    XHeaderView_resizeSection(hh, 0, 250);
    hint = XWidget_sizeHint_base((XWidget*)hh);
    XQ_EQ_I64(hint.width, defH);
    XQ_EQ_I64(hint.height, defH);
    /* 隐藏段跳过：隐藏一个不影响（剩余内容仍同尺寸），全隐藏 ⇒ 0×0。 */
    XHeaderView_hideSection(hh, 1);
    hint = XWidget_sizeHint_base((XWidget*)hh);
    XQ_EQ_I64(hint.width, defH);
    XHeaderView_hideSection(hh, 0);
    XHeaderView_hideSection(hh, 2);
    hint = XWidget_sizeHint_base((XWidget*)hh);
    XQ_EQ_I64(hint.width, 0);
    XQ_EQ_I64(hint.height, 0);
    /* 全部恢复 ⇒ 内容采样回来。 */
    XHeaderView_showSection(hh, 0);
    XHeaderView_showSection(hh, 1);
    XHeaderView_showSection(hh, 2);
    hint = XWidget_sizeHint_base((XWidget*)hh);
    XQ_EQ_I64(hint.width, defH);
    XQ_EQ_I64(hint.height, defH);

    /* 垂直表头同一算法（水平=0/垂直=1，方向约定见 XHeaderView.h:95）。 */
    XHeaderView_setCount(vh, 3);
    hint = XWidget_sizeHint_base((XWidget*)vh);
    XQ_CHECK_MSG(hint.width == defV && hint.height == defV,
                 "vh hint=%dx%d expect %dx%d", hint.width, hint.height, defV,
                 defV);

    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)vh);
}

#if XSTYLE_ON
/** @brief 首/末各 100 个**可见**段的采样窗口（qheaderview.cpp:483-501）：
 *         250 段时第 0..99 与 150..249 参与 sizeHint，100..149 被跳过。 */
XQ_TEST(XHeaderView, sizeHintScansFirstLast100Visible)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    char longText[201];
    int i;
    int widthEmpty;
    int widthLongFirst;
    int widthLongMiddle;
    int widthLongLast;
    XQ_REQUIRE(hh != NULL && model != NULL);
    for (i = 0; i < 200; ++i) longText[i] = 'W';
    longText[200] = '\0';
    XAbstractItemModel_setDimension(model, 1, 250);
    XHeaderView_setModel(hh, model);
    XQ_EQ_I64(XHeaderView_count(hh), 250);
    widthEmpty = XWidget_sizeHint_base((XWidget*)hh).width;

    /* 首窗口（0..99）内的段 ⇒ 参与。 */
    XQ_CHECK(XAbstractItemModel_setHeaderData_2(model, 50, 0, longText));
    widthLongFirst = XWidget_sizeHint_base((XWidget*)hh).width;
    XQ_CHECK_MSG(widthLongFirst > widthEmpty,
                 "首窗口段 50 的长文本应撑大 sizeHint（%d vs %d）",
                 widthLongFirst, widthEmpty);
    XQ_CHECK(XAbstractItemModel_setHeaderData_2(model, 50, 0, ""));
    XQ_EQ_I64(XWidget_sizeHint_base((XWidget*)hh).width, widthEmpty);

    /* 中段（100..149）不在采样窗口 ⇒ 不参与。 */
    XQ_CHECK(XAbstractItemModel_setHeaderData_2(model, 120, 0, longText));
    widthLongMiddle = XWidget_sizeHint_base((XWidget*)hh).width;
    XQ_EQ_I64(widthLongMiddle, widthEmpty);
    XQ_CHECK(XAbstractItemModel_setHeaderData_2(model, 120, 0, ""));

    /* 末窗口（150..249）内的段 ⇒ 参与。 */
    XQ_CHECK(XAbstractItemModel_setHeaderData_2(model, 160, 0, longText));
    widthLongLast = XWidget_sizeHint_base((XWidget*)hh).width;
    XQ_EQ_I64(widthLongLast, widthLongFirst);
    XQ_CHECK(XAbstractItemModel_setHeaderData_2(model, 160, 0, ""));

    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}
#endif /* XSTYLE_ON */

/* ==================== setMinimumSectionSize 的 hasAutoResizeSections 门 ====== */

/** @brief 记录 sectionResized 的**发射顺序**（视觉序抬升证据）。 */
static int g_hvResizeOrder[8];
static int g_hvResizeOrderCount;

static void xqHv_resizeOrderSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    if (!args || g_hvResizeOrderCount >= 8) return;
    {
        XVarList_args_3(args, int, logical, int, oldSize, int, newSize);
        (void)oldSize;
        (void)newSize;
        g_hvResizeOrder[g_hvResizeOrderCount++] = logical;
    }
}

/** @brief 自动模式段（单段 Stretch / stretchLastSection）下抬高下限**不走**
 *         逐段抬升，而是按自动模式重排（Qt :1573-1574
 *         doDelayedResizeSections）。
 *  @details 可观测差异（宿主尚未推送视口长时引擎不跑）：旧实现只看全局
 *           模式 ⇒ 单段 Stretch/stretchLast 下会把低于新下限的段逐个抬到
 *           新下限；新实现走自动分支 ⇒ 不抬，等重排引擎（本库要求宿主
 *           推送可用长，XHeaderView_Protected.h 的 setStretchViewportLength）。
 *           推送后引擎按自动模式收敛，证明自动分支确实接上了引擎。
 *           非自动模式的逐段抬升按**视觉序**遍历逻辑段（:1575-1582，
 *           隐藏段跳过）。 */
XQ_TEST(XHeaderView, minimumSectionSizeAutoGate)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    int i;
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 3);
    /* 段宽用 setSectionSize（**不做 min/max 钳制**，XHeaderView.h 契约）——
     * 要造出「低于当前度量下限」的既有段：resizeSection 的 >0 钳制会把
     * 30 直接抬到 min（2026-11-26 起 FT 真值 56），本条锁的是「抬高下限
     * 时自动模式分支不逐段抬升」，与「段是否已低于下限」无关。 */
    for (i = 0; i < 3; ++i) XHeaderView_setSectionSize(hh, i, 30);
    /* ① 单段 Stretch（未推送视口长 ⇒ 重排引擎不跑）。 */
    XHeaderView_setSectionResizeModeAt(hh, 1,
                                       XHeaderViewResizeMode_Stretch);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 30);
    /* 抬高下限：hasAutoResizeSections 为真 ⇒ 走自动重排、不做逐段抬升
     *（旧实现把 3 段全抬到 80）。 */
    XHeaderView_setMinimumSectionSize(hh, 80);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 30);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 30);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 30);
    /* 宿主推送可用长后引擎接管：240 减去两个非池段（各钳到新下限 80）
     * ⇒ 池段 80，三段收敛到 80。 */
    XHeaderView_setStretchViewportLength(hh, 240);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 80);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 80);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 80);

    /* ② stretchLastSection（同样未推送视口长）：抬高下限走自动分支 ⇒
     * 不逐段抬升（旧实现把段 0/1 抬到 80）。 */
    {
        XHeaderView* th = XHeaderView_create(NULL, 0, 0);
        XQ_REQUIRE(th != NULL);
        XHeaderView_setCount(th, 3);
        XHeaderView_setStretchLastSection(th, true);
        /* 同 ①：setSectionSize 不钳制，保证段宽 30 低于度量下限。 */
        for (i = 0; i < 2; ++i) XHeaderView_setSectionSize(th, i, 30);
        XQ_EQ_I64(XHeaderView_sectionSize(th, 0), 30);
        XQ_EQ_I64(XHeaderView_sectionSize(th, 2), 100);
        XHeaderView_setMinimumSectionSize(th, 80);
        XQ_EQ_I64(XHeaderView_sectionSize(th, 0), 30);
        XQ_EQ_I64(XHeaderView_sectionSize(th, 1), 30);
        XQ_EQ_I64(XHeaderView_sectionSize(th, 2), 100);
        /* 推送后末段吃余量（240−80−80=80，但末段快照下限 100 生效）。 */
        XHeaderView_setStretchViewportLength(th, 240);
        XQ_EQ_I64(XHeaderView_sectionSize(th, 0), 80);
        XQ_EQ_I64(XHeaderView_sectionSize(th, 1), 80);
        XQ_EQ_I64(XHeaderView_sectionSize(th, 2), 100);
        XClassDelete((XClass*)th);
    }

    /* ③ 非自动模式：逐可见段抬升按**视觉序**遍历逻辑段。 */
    {
        XHeaderView* vh = XHeaderView_create(NULL, 0, 0);
        int order[3];
        XQ_REQUIRE(vh != NULL);
        XHeaderView_setCount(vh, 3);
        /* 同 ①：段宽走 setSectionSize（不钳制），10 落到度量下限之下。 */
        for (i = 0; i < 3; ++i) XHeaderView_setSectionSize(vh, i, 10);
        XHeaderView_moveSection(vh, 0, 2); /* 视觉序 [1,2,0]。 */
        XQ_EQ_I64(XHeaderView_logicalIndex(vh, 0), 1);
        XQ_EQ_I64(XHeaderView_logicalIndex(vh, 1), 2);
        XQ_EQ_I64(XHeaderView_logicalIndex(vh, 2), 0);
        g_hvResizeOrderCount = 0;
        XObject_connect((XObject*)vh,
                        XSignal(XHeaderView_sectionResized_signal),
                        (XObject*)vh, xqHv_resizeOrderSlot,
                        XConnectionType_Direct);
        XHeaderView_setMinimumSectionSize(vh, 50);
        order[0] = g_hvResizeOrder[0];
        order[1] = g_hvResizeOrder[1];
        order[2] = g_hvResizeOrder[2];
        XQ_EQ_I64(g_hvResizeOrderCount, 3);
        XQ_EQ_I64(order[0], 1);
        XQ_EQ_I64(order[1], 2);
        XQ_EQ_I64(order[2], 0);
        XQ_EQ_I64(XHeaderView_sectionSize(vh, 0), 50);
        XQ_EQ_I64(XHeaderView_sectionSize(vh, 1), 50);
        XQ_EQ_I64(XHeaderView_sectionSize(vh, 2), 50);

        /* 隐藏视觉首段后：跳过隐藏段，只抬剩余的视觉 1→2（逻辑 2→0）。 */
        XHeaderView_hideSection(vh, 1);
        g_hvResizeOrderCount = 0;
        XHeaderView_setMinimumSectionSize(vh, 80);
        XQ_EQ_I64(g_hvResizeOrderCount, 2);
        XQ_EQ_I64(g_hvResizeOrder[0], 2);
        XQ_EQ_I64(g_hvResizeOrder[1], 0);
        XClassDelete((XClass*)vh);
    }

    XClassDelete((XClass*)hh);
}

/* ==================== resizeSections(ResizeToContents) ==================== */

/* 对齐依据：Qt 6.8 QHeaderViewPrivate::resizeSections 的
 * ResizeToContents 分支（qheaderview.cpp:3575-3583）：逐可见段取内容
 * 尺寸（qMax(viewSectionSizeHint, sectionSizeHint)，:3576-3578）并按
 * [min,max] 钳制（:3580-3582）；实际变化逐段发 sectionResized
 * （:3642-3643）。
 * 本库 viewSectionSizeHint 收敛为 sectionSizeHint 同值（表头可独立于
 * 视图使用），内容测算走 sectionSizeFromContents 虚槽。 */
XQ_TEST(XHeaderView, resizeSectionsResizeToContents)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    int i;
    int hint[3];
    XQ_REQUIRE(hh != NULL && model != NULL);
    /* 模型维度（行数, 列数）——表头文本按**列**取（orientation 0）。 */
    XAbstractItemModel_setDimension(model, 1, 3);
    XAbstractItemModel_setHeaderData_2(model, 0, 0, "A");
    XAbstractItemModel_setHeaderData_2(model, 1, 0, "Medium-column");
    XAbstractItemModel_setHeaderData_2(model, 2, 0,
                                       "\xE6\xB1\x89\xE5\xAD\x97\xE6\xA0\x87"
                                       "\xE9\xA2\x98");
    XHeaderView_setCount(hh, 3);
    XHeaderView_setModel(hh, model);
    /* 先给三段一个显式尺寸，确保内容测算后确实变化。 */
    for (i = 0; i < 3; ++i)
        XHeaderView_resizeSection(hh, i, 60);
    g_hvResizeHits = 0;
    XObject_connect((XObject*)hh, XSignal(XHeaderView_sectionResized_signal),
                    (XObject*)hh, xqHv_resizedSlot, XConnectionType_Direct);

    for (i = 0; i < 3; ++i)
        hint[i] = XHeaderView_sectionSizeHint(hh, i);
    XHeaderView_resizeSections(hh, XHeaderViewResizeMode_ResizeToContents);

    /* 段宽 = 内容测算尺寸（含 [min,max] 钳制）；逐段发 sectionResized。 */
    for (i = 0; i < 3; ++i)
        XQ_EQ_I64(XHeaderView_sectionSize(hh, i), hint[i]);
    XQ_CHECK_MSG(hint[0] < hint[1],
                 "hint=[%d,%d,%d] modelText=%s", hint[0], hint[1], hint[2],
                 XAbstractItemModel_headerData_2(model, 1, 0));
    XQ_CHECK(hint[0] < 60 || hint[1] > 60 || hint[2] > 60);
    XQ_CHECK(g_hvResizeHits >= 1);
    XQ_EQ_I64(g_hvResizeOld, 60);
    XQ_EQ_I64(g_hvResizeNew, hint[g_hvResizeLogical]);

    /* 重复调用同值不再发信号（Qt 只在长度真变时发射）。 */
    g_hvResizeHits = 0;
    XHeaderView_resizeSections(hh, XHeaderViewResizeMode_ResizeToContents);
    XQ_EQ_I64(g_hvResizeHits, 0);

    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/* [HV6 2026-12-10] setSectionResizeModeAt(i, ResizeToContents) 触发内容
 * 重测并写回段宽（旧行为：只落模式字段、段宽原地不动也无信号——本用例
 * 的 sectionSize(1)==hint[1] 与 ResizeHits>=1 两条都能杀死它）。对齐依据：
 * Qt setSectionResizeMode(int,int) qheaderview.cpp:1210-1211（mode 改成
 * RTC 时 contentsSections++）+ :1217-1218（hasAutoResizeSections ⇒
 * doDelayedResizeSections）→ 池路径 contents 分支 :3575-3583（内容测算
 * qMax(viewSectionSizeHint, sectionSizeHint) 后 qBound [min,max]）+
 * :3642-3643（尺寸真变逐段发 sectionResized）。 */
XQ_TEST(XHeaderView, setSectionResizeModeAtContentsResizes)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    int i;
    int hint[3];
    XQ_REQUIRE(hh != NULL && model != NULL);

    /* ① 无模型先测（setModel(NULL) 会清段，故放在挂模型之前）：
     * setCount 造段但 sectionSizeHint 无模型恒 -1 ⇒ 重测早退、保现
     * 尺寸、不发信号（xhv_resizeContentsSections 的 hint<0 门，与全局
     * RTC 池路径「无模型 count==0 循环不跑」同款收口）。 */
    XHeaderView_setCount(hh, 3);
    XHeaderView_resizeSection(hh, 1, 60);
    g_hvResizeHits = 0;
    XObject_connect((XObject*)hh, XSignal(XHeaderView_sectionResized_signal),
                    (XObject*)hh, xqHv_resizedSlot, XConnectionType_Direct);
    XHeaderView_setSectionResizeModeAt(
        hh, 1, XHeaderViewResizeMode_ResizeToContents);
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 1),
              XHeaderViewResizeMode_ResizeToContents);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 60);
    XQ_EQ_I64(g_hvResizeHits, 0);

    /* ② 挂模型（重建段），铺三段显式尺寸：段1 是宽文本，内容宽 ≠ 60。 */
    XAbstractItemModel_setDimension(model, 1, 3);
    XAbstractItemModel_setHeaderData_2(model, 0, 0, "A");
    XAbstractItemModel_setHeaderData_2(model, 1, 0,
                                       "\xE6\xB1\x89\xE5\xAD\x97\xE6\xA0\x87"
                                       "\xE9\xA2\x98");
    XAbstractItemModel_setHeaderData_2(model, 2, 0, "B");
    XHeaderView_setModel(hh, model);
    for (i = 0; i < 3; ++i)
        XHeaderView_resizeSection(hh, i, 60);
    for (i = 0; i < 3; ++i)
        hint[i] = XHeaderView_sectionSizeHint(hh, i);
    XQ_CHECK_MSG(hint[1] != 60, "hint=[%d,%d,%d]", hint[0], hint[1], hint[2]);

    /* 单段 RTC：段1 按内容重测写回（旧实现段宽保持 60 ⇒ 本断言红），
     * 段0/2（Interactive）不动。 */
    g_hvResizeHits = 0;
    XHeaderView_setSectionResizeModeAt(
        hh, 1, XHeaderViewResizeMode_ResizeToContents);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), hint[1]);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 60);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 60);
    /* 尺寸真变经 resizeSection 发 sectionResized(1, 60, hint[1])
     * （Qt :3642-3643；旧实现零信号 ⇒ 本断言红）。 */
    XQ_CHECK_MSG(g_hvResizeHits >= 1, "hits=%d", g_hvResizeHits);
    XQ_EQ_I64(g_hvResizeLogical, 1);
    XQ_EQ_I64(g_hvResizeOld, 60);
    XQ_EQ_I64(g_hvResizeNew, hint[1]);

    /* RTC ⇒ RTC 重设：段宽已是测算值，不再发信号（同值门）。 */
    g_hvResizeHits = 0;
    XHeaderView_setSectionResizeModeAt(
        hh, 1, XHeaderViewResizeMode_ResizeToContents);
    XQ_EQ_I64(g_hvResizeHits, 0);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), hint[1]);

    /* 改成非 RTC 不触发内容重测（Qt 只有改成 RTC 才 contentsSections++
     * ⇒ doDelayedResizeSections）：段2 置 Fixed，无信号、段1 不动。 */
    XHeaderView_resizeSection(hh, 2, 60);
    g_hvResizeHits = 0;
    XHeaderView_setSectionResizeModeAt(hh, 2, XHeaderViewResizeMode_Fixed);
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 2),
              XHeaderViewResizeMode_Fixed);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), hint[1]);
    XQ_EQ_I64(g_hvResizeHits, 0);

    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/* ============ sectionSizeHint 无模型分支对齐 Qt（2026-11-20 B18） ============ */

/* 对齐依据：Qt 6.8 QHeaderView::sectionSizeHint（qheaderview.cpp:527-541）
 * 先 `isSectionHidden → 0`、再 `logicalIndex<0 || logicalIndex>=count()
 * → -1`；段数由模型驱动（QHeaderViewPrivate::sectionCount，
 * qheaderview_p.h:135；QHeaderView::count，qheaderview.cpp:1006-1012）
 * ⇒ 无模型时 count()==0，任意段都走越界分支返回 -1——Qt **没有**「无
 * 模型回落 defaultSectionSize」分支。
 * 本机 Qt 6.8.0 offscreen 探针（2026-11-20，/tmp/qhvprobe_b18）实测：
 * 无模型 `QHeaderView(Qt::Horizontal)`：count()==0、
 * sectionSizeHint(0)==sectionSizeHint(2)==sectionSizeHint(-1)==-1、
 * defaultSectionSize()==100（缺省值没有被 sectionSizeHint 消费）。
 * 本库 XHeaderView_setCount 允许纯几何表头在没有模型时持有段（Qt 无此
 * 状态），B18 起该状态同样返回 -1：调用方要缺省尺寸请直接取
 * defaultSectionSize（XTableWidget 内建表头 / XTreeView 状态表头即以
 * 显式尺寸驱动），列内容宽由宿主视图自行测算。 */
XQ_TEST(XHeaderView, sectionSizeHintNoModelReturnsMinusOne)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setDefaultSectionSize(hh, 88);
    XHeaderView_setCount(hh, 3);
    /* 无模型：任意段（含隐藏段、越界、负段）一律 -1，不再回落 88。 */
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 0), -1);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 2), -1);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 3), -1);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, -1), -1);
    XHeaderView_hideSection(hh, 1);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 1), -1);
    /* 无模型不影响几何事实源：缺省段尺寸与段尺寸表项原样保留。 */
    XQ_EQ_I64(XHeaderView_defaultSectionSize(hh), 88);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 88);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 88);
    XClassDelete((XClass*)hh);
}

/* 有模型路径不回归：内容测算真实参与、隐藏段 0、越界 -1、
 * [min,max] 钳制（Qt :541 末尾 qBound；本机 6.8.0 探针：
 * 3 列文本段 hint 40/85/40、隐藏段 0、越界 -1、min=300 → 300、
 * max=50（min 同步降 50）→ 50）。 */
XQ_TEST(XHeaderView, sectionSizeHintWithModelQtContract)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    int h0, h1, h2;
    XQ_REQUIRE(hh != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 1, 3);
    XAbstractItemModel_setHeaderData_2(model, 0, 0, "AAAA");
    XAbstractItemModel_setHeaderData_2(model, 1, 0, "BBBBBBBBBB");
    /* 段 2 不设文本 ⇒ 只剩样式 margin，最终由 min 钳制托底。 */
    XHeaderView_setCount(hh, 3);
    XHeaderView_setModel(hh, model);

    h0 = XHeaderView_sectionSizeHint(hh, 0);
    h1 = XHeaderView_sectionSizeHint(hh, 1);
    h2 = XHeaderView_sectionSizeHint(hh, 2);
    XQ_CHECK_MSG(h0 >= XHeaderView_minimumSectionSize(hh),
                 "hint(0)=%d 低于 minimumSectionSize", h0);
    XQ_CHECK_MSG(h1 > h0, "长文本段必须更宽（h0=%d h1=%d）", h0, h1);
    XQ_CHECK_MSG(h2 >= XHeaderView_minimumSectionSize(hh) && h2 <= h0,
                 "空文本段必须落 [min,h0]（h2=%d h0=%d）", h2, h0);
    /* 隐藏段 0（Qt 首条分支，qheaderview.cpp:530-531）。 */
    XHeaderView_hideSection(hh, 1);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 1), 0);
    /* 越界 -1（Qt :532-533）。 */
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 3), -1);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, -1), -1);
    /* [min,max] 钳制（Qt :541；探针 min=300 ⇒ 300）。 */
    XHeaderView_setMinimumSectionSize(hh, 200);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 0), 200);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 2), 200);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 1), 0); /* 隐藏段仍 0。 */
    /* max=50 把 min 同步降到 50（qheaderview.cpp:1618 同款）⇒ 钳到 50。 */
    XHeaderView_setMaximumSectionSize(hh, 50);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 0), 50);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 2), 50);
    /* 摘掉模型回到无模型口径：任一（含隐藏）段一律 -1。 */
    XHeaderView_setModel(hh, NULL);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 0), -1);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 1), -1);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 2), -1);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/* 无模型 RTC：Qt 无模型 count()==0 ⇒ 池循环不执行（保现尺寸、零信号）。
 * 本库 setCount 造段的纯几何表头同语义——绝不能把 sectionSizeHint 的
 * -1 钳成 minimumSectionSize 写回（旧回落路径的 latent 风险）。 */
XQ_TEST(XHeaderView, resizeToContentsNoModelIsNoop)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    int i;
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 3);
    for (i = 0; i < 3; ++i)
        XHeaderView_resizeSection(hh, i, 60);
    g_hvResizeHits = 0;
    XObject_connect((XObject*)hh, XSignal(XHeaderView_sectionResized_signal),
                    (XObject*)hh, xqHv_resizedSlot, XConnectionType_Direct);
    /* setSectionResizeMode 内部即调度一轮 resizeSections(RTC)。 */
    XHeaderView_setSectionResizeMode(hh, XHeaderViewResizeMode_ResizeToContents);
    for (i = 0; i < 3; ++i)
        XQ_EQ_I64(XHeaderView_sectionSize(hh, i), 60);
    XQ_EQ_I64(g_hvResizeHits, 0);
    XHeaderView_resizeSections(hh, XHeaderViewResizeMode_ResizeToContents);
    for (i = 0; i < 3; ++i)
        XQ_EQ_I64(XHeaderView_sectionSize(hh, i), 60);
    XQ_EQ_I64(g_hvResizeHits, 0);
    /* auto 模式下抬高下限：无模型仍不重排（Qt 无段可排），段宽不动。 */
    XHeaderView_setMinimumSectionSize(hh, 200);
    for (i = 0; i < 3; ++i)
        XQ_EQ_I64(XHeaderView_sectionSize(hh, i), 60);
    for (i = 0; i < 3; ++i)
        XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, i), -1);
    XClassDelete((XClass*)hh);
}

/* ==================== offset 与视口宽（setOffsetToLastSection） ==================== */

/* 对齐依据：Qt 6.8 setOffsetToLastSection（qheaderview.cpp:446-452）
 *   int size = horizontal ? viewport()->width() : viewport()->height();
 *   setOffset(length() - size);
 * 视口宽由宿主经 XHeaderView_setStretchViewportLength 推送（本表头为
 * 隐藏子件，见 XHeaderView_Protected.h）；sectionViewportPosition =
 * sectionPosition − offset（qheaderview.cpp:645-656）。 */
XQ_TEST(XHeaderView, offsetViewport)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 3);
    XHeaderView_resizeSection(hh, 0, 100);
    XHeaderView_resizeSection(hh, 1, 150);
    XHeaderView_resizeSection(hh, 2, 200);
    XQ_EQ_I64(XHeaderView_length(hh), 450);

    /* 未推送视口（<0）⇒ 退化为 length（旧口径保持可用）。 */
    XHeaderView_setOffsetToLastSection(hh);
    XQ_EQ_I64(XHeaderView_offset(hh), 450);

    /* 推送视口宽 300 ⇒ offset = 450 − 300 = 150（Qt 口径）。 */
    XHeaderView_setStretchViewportLength(hh, 300);
    XHeaderView_setOffsetToLastSection(hh);
    XQ_EQ_I64(XHeaderView_offset(hh), 150);
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 0), -150);
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 1), -50);
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 2), 100);
    /* 位置反查把 offset 加回（Qt :563-571）：视口 x=50 ⇒ 内容 x=200 ⇒ 段 1。 */
    XQ_EQ_I64(XHeaderView_logicalIndexAt(hh, 50), 1);

    /* 视口宽大于总长 ⇒ 偏移为负（Qt 不钳制 >=0）。 */
    XHeaderView_setStretchViewportLength(hh, 500);
    XHeaderView_setOffsetToLastSection(hh);
    XQ_EQ_I64(XHeaderView_offset(hh), -50);

    /* setOffsetToSectionPosition：偏移 = 该段起始位置。 */
    XHeaderView_setOffsetToSectionPosition(hh, 2);
    XQ_EQ_I64(XHeaderView_offset(hh), 250);
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 2), 0);

    XClassDelete((XClass*)hh);
}

/* ==================== setOffsetToSectionPosition：可见序定位 ==================== */

/* 对齐依据：Qt 6.8.3 QHeaderView::setOffsetToSectionPosition
 * （qheaderview.cpp:431-438）：
 *   void QHeaderView::setOffsetToSectionPosition(int visualSectionNumber)
 *   {
 *       Q_D(QHeaderView);
 *       if (visualSectionNumber > -1 && visualSectionNumber < d->sectionCount()) {
 *           int position = d->headerSectionPosition(
 *                              d->adjustedVisualIndex(visualSectionNumber));
 *           setOffset(position);
 *       }
 *   }
 * 参数是「不计隐藏段的视觉序号」（:423-427 原文 doc），内部先经
 * adjustedVisualIndex（:3975-3991）跳过隐藏段折成实际视觉序，再取
 * headerSectionPosition（:3915-3923）。索引门只看 count()（含隐藏段）。 */
XQ_TEST(XHeaderView, offsetToSectionPositionUsesVisibleOrdinal)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    XHeaderView_resizeSection(hh, 0, 100);
    XHeaderView_resizeSection(hh, 1, 100);
    XHeaderView_resizeSection(hh, 2, 100);
    XHeaderView_resizeSection(hh, 3, 100);
    /* 隐藏中间段（逻辑 1 = 视觉 1）：可见段按视觉序为 0,2,3。 */
    XHeaderView_hideSection(hh, 1);
    XQ_CHECK(XHeaderView_isSectionHidden(hh, 1));
    /* 可见序 1 = 第二个可见段（逻辑 2，起点 100）。旧实现把 1 当逻辑号
     * ⇒ sectionPosition(1)==-1 被吞掉；Qt 口径落逻辑 2。 */
    XHeaderView_setOffset(hh, 999);
    XHeaderView_setOffsetToSectionPosition(hh, 1);
    XQ_EQ_I64(XHeaderView_offset(hh), 100);
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 2), 0);
    /* 可见序 2 = 逻辑 3，起点 200。 */
    XHeaderView_setOffsetToSectionPosition(hh, 2);
    XQ_EQ_I64(XHeaderView_offset(hh), 200);
    /* 可见序 0 = 逻辑 0，起点 0。 */
    XHeaderView_setOffsetToSectionPosition(hh, 0);
    XQ_EQ_I64(XHeaderView_offset(hh), 0);
    /* 入参门（Qt :434）：index >= count() 或负数 ⇒ 整体忽略（offset 保持）。 */
    XHeaderView_setOffset(hh, 123);
    XHeaderView_setOffsetToSectionPosition(hh, 4);
    XQ_EQ_I64(XHeaderView_offset(hh), 123);
    XHeaderView_setOffsetToSectionPosition(hh, -1);
    XQ_EQ_I64(XHeaderView_offset(hh), 123);
    /* 全隐藏（count=4）：Qt adjustedVisualIndex(0)=1、各段尺寸 0 ⇒
     * headerSectionPosition(1)=0 ⇒ offset 置 0（不是 no-op）。 */
    XHeaderView_hideSection(hh, 0);
    XHeaderView_hideSection(hh, 2);
    XHeaderView_hideSection(hh, 3);
    XQ_EQ_I64(XHeaderView_hiddenSectionCount(hh), 4);
    XHeaderView_setOffset(hh, 123);
    XHeaderView_setOffsetToSectionPosition(hh, 0);
    XQ_EQ_I64(XHeaderView_offset(hh), 0);

    XClassDelete((XClass*)hh);
}

/* ==================== 排序指示器：再点同段清除（clearable） ==================== */

/* 对齐依据：Qt 6.8 QHeaderViewPrivate::flipSortIndicator
 * （qheaderview.cpp:3707-3727）：
 *   if (sortIndicatorSection == section) {
 *       if (sortIndicatorClearable) {
 *           defaultSortOrder = defaultSortOrderForSection(section);
 *           if (sortIndicatorOrder == defaultSortOrder) flip;
 *           else { section = -1; sortOrder = AscendingOrder; }
 *       } else flip;
 *   } else sortOrder = defaultSortOrderForSection(section);
 * 本库模型无 InitialSortOrderRole ⇒ 缺省序回落 AscendingOrder
 * （defaultSortOrderForSection 尾分支）。 */
XQ_TEST(XHeaderView, sortIndicatorClearableClick)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 3);
    XHeaderView_setSectionsClickable(hh, true);
    XHeaderView_resizeSection(hh, 0, 100);
    XHeaderView_resizeSection(hh, 1, 100);
    XHeaderView_resizeSection(hh, 2, 100);
    XObject_connect((XObject*)hh,
                    XSignal(XHeaderView_sortIndicatorChanged_signal),
                    (XObject*)hh, xqHv_sortSlot, XConnectionType_Direct);

    /* ① 首点段 0：切到该段缺省序（升序）。 */
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 50, 5);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 50, 5);
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(hh), 0);
    XQ_EQ_I64(XHeaderView_sortIndicatorOrder(hh),
              XHeaderViewSortOrder_Ascending);

    /* ② 非 clearable 再点同段 ⇒ 翻转（降序）。两次点击间隔须越过
     *    双击兼容窗口（400ms，见 VXHeaderView_mousePressEvent 末段）。 */
    XThread_msleep(450);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 50, 5);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 50, 5);
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(hh), 0);
    XQ_EQ_I64(XHeaderView_sortIndicatorOrder(hh),
              XHeaderViewSortOrder_Descending);

    /* ③ 开启 clearable 后再点同段：当前序（降序）≠ 缺省序（升序）⇒
     *    清除指示器（段号 -1、回升序），并经 setSortIndicator 发
     *    sortIndicatorChanged(-1, AscendingOrder)。 */
    XHeaderView_setSortIndicatorClearable(hh, true);
    g_hvSortHits = 0;
    XThread_msleep(450);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 50, 5);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 50, 5);
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(hh), -1);
    XQ_EQ_I64(XHeaderView_sortIndicatorOrder(hh),
              XHeaderViewSortOrder_Ascending);
    XQ_CHECK(g_hvSortHits >= 1);
    XQ_EQ_I64(g_hvSortSection, -1);
    XQ_EQ_I64(g_hvSortOrder, XHeaderViewSortOrder_Ascending);

    /* ④ 清除后再点该段：指示器回到该段升序（缺省序）。 */
    XThread_msleep(450);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 50, 5);
    xqHv_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 50, 5);
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(hh), 0);
    XQ_EQ_I64(XHeaderView_sortIndicatorOrder(hh),
              XHeaderViewSortOrder_Ascending);

    XClassDelete((XClass*)hh);
}

/* ==================== resizeContentsPrecision 采样上限（B10 headprec，2026-11-18） ==================== */

/* 对齐依据：
 * - Qt 6.8.3 qheaderview.cpp:1261-1265：setResizeContentsPrecision 原样存取 int；
 * - QTableView::sizeHintForColumn（qtableview.cpp:2505-2565）：
 *   `maximumProcessRows = d->horizontalHeader->resizeContentsPrecision()`，
 *   逐行测算 `hint = widthHintForIndex(...)` 到
 *   `rowsProcessed == maximumProcessRows` 即 break（:2527/:2538）；
 *   -1=全部、0=仅可见区、>0=最多 N 项；
 * - QTreeView::sizeHintForColumn（qtreeview.cpp:2946-2986）同款：
 *   :2953-2963 对 -1/0/>0 三档分别处理；
 * - 本机 Qt 6.8.0 offscreen 探针（/tmp/hsf_probe，precision=0/1/2/5/31/1000/-1）：
 *   宽内容（60×'W'）置于第 30 行、视口仅可见约 5 行，
 *   precision<=5 ⇒ 列宽=40（可见区窄值），precision>=31 / 1000 / -1 ⇒ 639
 *   （纳入宽内容）——证明 precision 是「纳入测算的项数上限」，小值只采前几项。
 *
 * 本库内容测算走 sectionSizeFromContents（表头文本 + 排序指示器 + 样式
 * sizeFromContents），无「逐单元格列宽贡献」通道；precision 据任务书落地为
 * 单次 resizeSections(ResizeToContents) 的**可见段采样上限**，测算公式
 * （sectionSizeHint / sectionSizeFromContents）一字不改。对拍的是采样开关
 * 行为（宽内容段纳入与否），绝对像素值因字体/QSS 引擎不同不作逐值相等断言。 */
static void xqHv_fillText(char* buf, int n, char c)
{
    int i;
    for (i = 0; i < n; ++i) buf[i] = c;
    buf[n] = '\0';
}

XQ_TEST(XHeaderView, resizeContentsPrecisionSampling)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    char t0[64], t1[64], t2[64], t3[64];
    int i;
    XQ_REQUIRE(hh != NULL && model != NULL);
    xqHv_fillText(t0, 20, 'A');
    xqHv_fillText(t1, 30, 'B');
    xqHv_fillText(t2, 40, 'C');
    xqHv_fillText(t3, 60, 'W'); /* 宽内容段（对拍探针第 30 行的 60×'W'）。 */
    XAbstractItemModel_setDimension(model, 1, 4);
    XAbstractItemModel_setHeaderData_2(model, 0, 0, t0);
    XAbstractItemModel_setHeaderData_2(model, 1, 0, t1);
    XAbstractItemModel_setHeaderData_2(model, 2, 0, t2);
    XAbstractItemModel_setHeaderData_2(model, 3, 0, t3);
    XHeaderView_setCount(hh, 4);
    XHeaderView_setModel(hh, model);

    /* 缺省 precision==1000（>段数）⇒ 全部可见段测算，既有用例零漂移。 */
    XQ_EQ_I64(XHeaderView_resizeContentsPrecision(hh), 1000);

    /* --- precision=1：只测前 1 个可见段，其余保现尺寸 60 --- */
    for (i = 0; i < 4; ++i) XHeaderView_resizeSection(hh, i, 60);
    XHeaderView_setResizeContentsPrecision(hh, 1);
    XQ_EQ_I64(XHeaderView_resizeContentsPrecision(hh), 1);
    XHeaderView_resizeSections(hh, XHeaderViewResizeMode_ResizeToContents);
    XQ_CHECK_MSG(XHeaderView_sectionSize(hh, 0) > 60,
                 "precision=1: sec0 measured -> >60, got %d",
                 XHeaderView_sectionSize(hh, 0));
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 60);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 60);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 60);

    /* --- precision=2：测前 2 段 --- */
    for (i = 0; i < 4; ++i) XHeaderView_resizeSection(hh, i, 60);
    XHeaderView_setResizeContentsPrecision(hh, 2);
    XHeaderView_resizeSections(hh, XHeaderViewResizeMode_ResizeToContents);
    XQ_CHECK(XHeaderView_sectionSize(hh, 0) > 60);
    XQ_CHECK(XHeaderView_sectionSize(hh, 1) > 60);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 60);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 60);

    /* --- precision=-1：全部可见段（对拍探针 -1 纳入宽内容段）；
     *     同时锁 getter 不再把 -1 截成 65535（B10 由 uint16_t 拓宽 int32_t）--- */
    for (i = 0; i < 4; ++i) XHeaderView_resizeSection(hh, i, 60);
    XHeaderView_setResizeContentsPrecision(hh, -1);
    XQ_EQ_I64(XHeaderView_resizeContentsPrecision(hh), -1);
    XHeaderView_resizeSections(hh, XHeaderViewResizeMode_ResizeToContents);
    for (i = 0; i < 4; ++i)
        XQ_CHECK_MSG(XHeaderView_sectionSize(hh, i) > 60,
                     "precision=-1: sec%d measured -> >60, got %d", i,
                     XHeaderView_sectionSize(hh, i));
    /* 宽内容段 3 纳入后明显宽于短内容段 0（采样开关生效的行为证据）。 */
    XQ_CHECK(XHeaderView_sectionSize(hh, 3) > XHeaderView_sectionSize(hh, 0));

    /* --- precision=0：仅可见区；独立表头无非隐藏段的视口裁剪 ⇒ 全部可见段 --- */
    for (i = 0; i < 4; ++i) XHeaderView_resizeSection(hh, i, 60);
    XHeaderView_setResizeContentsPrecision(hh, 0);
    XHeaderView_resizeSections(hh, XHeaderViewResizeMode_ResizeToContents);
    for (i = 0; i < 4; ++i)
        XQ_CHECK(XHeaderView_sectionSize(hh, i) > 60);

    /* 恢复缺省后再次全采，验证 precision 可反复切换、无残留态。 */
    for (i = 0; i < 4; ++i) XHeaderView_resizeSection(hh, i, 60);
    XHeaderView_setResizeContentsPrecision(hh, 1000);
    XHeaderView_resizeSections(hh, XHeaderViewResizeMode_ResizeToContents);
    for (i = 0; i < 4; ++i)
        XQ_CHECK(XHeaderView_sectionSize(hh, i) > 60);

    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/* ==================== reset：按模型重建段（2026-11-21 B25 对齐） ==================== */

/* 对齐依据：
 * ① Qt 6.8.3 原文 QHeaderView::reset（qheaderview.cpp:1761-1770）：
 *      QAbstractItemView::reset();
 *      // it would be correct to call clear, but some apps rely
 *      // on the header keeping the sections, even after calling reset
 *      //d->clear();
 *      initializeSections();
 *      d->invalidateCachedSizeHint();
 *    ⇒ **保留段数**（注释在案）+ **段数据按模型重建** + **作废尺寸提示缓存**。
 * ② initializeSections（qheaderview.cpp:2224-2245）：模型段数 <= 0 ⇒
 *    d->clear()（段/视觉序/隐藏簿记全清）+ sectionCountChanged(old,0)；
 *    模型段数 != 表头段数 ⇒ 增删段（新增段 defaultSectionSize + 全局模式）；
 *    模型段数 == 表头段数 ⇒ **不动**（Qt 早退）。
 * ③ 本机 Qt 6.8.0 offscreen 探针（QT_QPA_PLATFORM=offscreen，g++ +
 *    pkg-config Qt6Widgets）逐项实测 reset() 的**不做**清单：
 *    resizeSection(0,123) → reset → sectionSize(0)==123（不恢复缺省）；
 *    setSectionHidden(1,true) → reset → 仍隐藏（不取消隐藏）；
 *    setSectionResizeMode(2,Stretch) → reset → 仍 Stretch（不复位单段模式）；
 *    setSortIndicator(0,Descending) → reset → 指示器三项全不变（不清指示器）；
 *    moveSection(0,2) → reset → visualIndex(0)==2（不复位视觉序）；
 *    模型 modelReset（列数 3→5）→ 表头 count 变 5（按模型重建段）。
 * ④ [2026-12-10 翻正] 无模型 reset 清空段：Qt 的 view model 恒为
 *    staticEmptyModel 而非空指针（qabstractitemview.cpp:45，setModel
 *    (nullptr) 也回落 staticEmptyModel，:724）⇒ 无模型时
 *    modelSectionCount()==0 ⇒ initializeSections 走 newCount<=0 ⇒
 *    d->clear()（qheaderview.cpp:2224-2234）；探针实证 3 列模型
 *    count=3、reset 后 count=3（段状态保留）、setModel(nullptr) 后
 *    count=0。旧「纯几何表头无模型保持段数」扩展与该口径冲突，已收口。
 */

/** @brief reset 保留段数、段文本取模型最新值（Qt：initializeSections 语义）。 */
XQ_TEST(XHeaderView, resetKeepsSectionsAndRefreshesFromModel)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    int hintBefore;
    int hintAfter;
    XQ_REQUIRE(hh != NULL && model != NULL);
    /* 模型 3 列（水平表头取列数，见 xhv_modelSectionCount）。 */
    XAbstractItemModel_setDimension(model, 1, 3);
    XAbstractItemModel_setHeaderData_2(model, 0, 0, "A");
    XHeaderView_setCount(hh, 3);
    XHeaderView_setModel(hh, model);
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    /* 段文本按需现取模型 headerData（xhv_sectionText → headerData_2）：
     * 改模型文本 ⇒ 内容测算（sectionSizeHint）随之变化。 */
    hintBefore = XHeaderView_sectionSizeHint(hh, 0);
    XAbstractItemModel_setHeaderData_2(model, 0, 0,
                                       "A-very-long-header-text-0123456789");
    hintAfter = XHeaderView_sectionSizeHint(hh, 0);
    XQ_CHECK_MSG(hintAfter > hintBefore, "hint %d -> %d", hintBefore,
                 hintAfter);
    /* reset：段数保留（Qt 原文注释 keeping the sections）。 */
    XHeaderView_reset(hh);
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    /* 段文本仍是模型的最新值（内容测算口径）。 */
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 0), hintAfter);
    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/** @brief reset **不**就地恢复缺省：尺寸/隐藏/单段模式/排序指示器/视觉序全保持。
 *  @details 对标 Qt 6.8.0 探针的「不做」清单（见本节头部取证 ③）。
 *           [2026-12-10 翻正]「保留段数」的前提是表头有模型（Qt 的 model
 *           恒为 staticEmptyModel，无模型时 modelSectionCount()==0 ⇒ 段
 *           清零，见本节头部取证 ④）⇒ 本用例挂一个 3 列模型（与表头段数
 *           一致 ⇒ initializeSections 同段数早退，段状态不受影响）。 */
XQ_TEST(XHeaderView, resetKeepsSectionStatePerQt)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XQ_REQUIRE(hh != NULL && model != NULL);
    XHeaderView_setCount(hh, 3);
    XAbstractItemModel_setDimension(model, 1, 3);
    XHeaderView_setModel(hh, model);
    /* 单段模式覆写（Stretch）；视觉序移动（moveSection(0,2)）。 */
    XHeaderView_setSectionResizeModeAt(hh, 2, XHeaderViewResizeMode_Stretch);
    XHeaderView_moveSection(hh, 0, 2);
    XHeaderView_resizeSection(hh, 0, 123);
    XHeaderView_hideSection(hh, 1);
    XHeaderView_setSortIndicator(hh, 0, XHeaderViewSortOrder_Descending);
    /* [2026-11-24 合并口径] setSortIndicator **不再**自动置 visible——
     * 对齐 Qt：sortIndicatorShown 只由 setSortIndicatorShown 打开
     * （QTableView/QTreeView 的 setSortingEnabled(true) 才点它）。
     * 本用例锁的是「reset() 不清指示器」，故按新语义先显式置可见。 */
    XHeaderView_setSortIndicatorShown(hh, true);
    XHeaderView_reset(hh);
    /* 段数保留。 */
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    /* 不恢复缺省尺寸（用户设定值保持）。 */
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 123);
    /* 不取消隐藏。 */
    XQ_CHECK(XHeaderView_isSectionHidden(hh, 1));
    XQ_EQ_I64(XHeaderView_hiddenSectionCount(hh), 1);
    /* 不复位单段调整模式。 */
    XQ_EQ_I64(XHeaderView_sectionResizeModeAt(hh, 2),
              XHeaderViewResizeMode_Stretch);
    /* 不清排序指示器。 */
    XQ_EQ_I64(XHeaderView_sortIndicatorSection(hh), 0);
    XQ_EQ_I64(XHeaderView_sortIndicatorOrder(hh),
              XHeaderViewSortOrder_Descending);
    XQ_CHECK(XHeaderView_isSortIndicatorShown(hh));
    /* 不复位视觉序（moveSection 后的映射保持）。 */
    XQ_EQ_I64(XHeaderView_visualIndex(hh, 0), 2);
    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/** @brief [2026-12-10 翻正] 无模型 reset 清空段；随后挂 3 列模型 reset ⇒ count 3。
 *  @details Qt 口径：view model 恒为 staticEmptyModel（qabstractitemview.cpp:
 *           45，setModel(nullptr) 也回落 staticEmptyModel，:724）⇒ 无模型时
 *           modelSectionCount()==0 ⇒ initializeSections 的 newCount<=0 分支
 *           d->clear()（qheaderview.cpp:2224-2234）⇒ 段/隐藏簿记/视觉序全清
 *           （本机 Qt 6.8.0 offscreen 探针：3 列模型 count=3 → reset 后
 *           count=3 → setModel(nullptr) 后 count=0）。旧「纯几何表头无模型
 *           保持段数」的扩展行为已被本用例杀死。 */
XQ_TEST(XHeaderView, resetClearsSectionsWithoutModel)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XQ_REQUIRE(hh != NULL && model != NULL);
    XHeaderView_setCount(hh, 3);
    XHeaderView_resizeSection(hh, 0, 123);
    XHeaderView_hideSection(hh, 1);
    XHeaderView_moveSection(hh, 0, 2);
    /* 无模型 reset：段清零（不再保持段数），簿记随 d->clear() 收口。 */
    XHeaderView_reset(hh);
    XQ_EQ_I64(XHeaderView_count(hh), 0);
    XQ_EQ_I64(XHeaderView_hiddenSectionCount(hh), 0);
    XQ_CHECK(!XHeaderView_sectionsMoved(hh));
    /* 挂 3 列模型再 reset：段数随模型回到 3。 */
    XAbstractItemModel_setDimension(model, 1, 3);
    XHeaderView_setModel(hh, model);
    XHeaderView_reset(hh);
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/** @brief reset 按模型重建段：模型段数变多/变少/为空三条路径。 */
XQ_TEST(XHeaderView, resetRebuildsSectionCountFromModel)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XQ_REQUIRE(hh != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 1, 3);
    XHeaderView_setCount(hh, 3);
    XHeaderView_setModel(hh, model);
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    /* 模型列数 3→5：未 reset 时表头段数不变（本库无 sectionsInserted
     * 原语，段数由视图层 setCount 承担）；reset 后按模型重建。 */
    XAbstractItemModel_setDimension(model, 1, 5);
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    XHeaderView_reset(hh);
    XQ_EQ_I64(XHeaderView_count(hh), 5);
    /* 新增段按缺省尺寸 + 不隐藏（Qt createSectionItems：
     * defaultSectionSize + 全局调整模式）。 */
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3),
              XHeaderView_defaultSectionSize(hh));
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 4),
              XHeaderView_defaultSectionSize(hh));
    XQ_CHECK(!XHeaderView_isSectionHidden(hh, 4));
    /* 模型列数 5→2：reset 后段数跟随模型缩减。 */
    XAbstractItemModel_setDimension(model, 1, 2);
    XHeaderView_reset(hh);
    XQ_EQ_I64(XHeaderView_count(hh), 2);
    /* 模型为空（0 列）：reset 走 Qt d->clear() ⇒ 段全清。 */
    XAbstractItemModel_setDimension(model, 1, 0);
    XHeaderView_reset(hh);
    XQ_EQ_I64(XHeaderView_count(hh), 0);
    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/** @brief doItemsLayout 先 initializeSections 再基类布局
 *         （qheaderview.cpp:1665-1669）：模型段数变化而未发 modelReset 时，
 *         本入口把段数/新段尺寸同步到模型。
 *  @details Qt 原文：
 *           `void QHeaderView::doItemsLayout()
 *            { initializeSections(); QAbstractItemView::doItemsLayout(); }`
 *           本库基类布局 = 整控件全量重绘；可观测行为取段数重建（新增段
 *           defaultSectionSize + 不隐藏、缩容/清空跟随模型）。 */
/* ==================== 派生表头可覆写 setModel / doItemsLayout（第六波 HEADER lane） ====================
 * Qt 中两者是 QAbstractItemView 虚函数、QHeaderView override
 * （qabstractitemview.h:97/:207，qheaderview.h:51/:134；实现
 * qheaderview.cpp:321/:1665），派生类可再覆写。旧版 X 侧是普通 C 函数、
 * vtable 无槽 ⇒ 派生类无从介入。现登记 EXHeaderView_SetModel /
 * EXHeaderView_DoItemsLayout 两个**尾部追加**槽，缺省 VX_* 复用原函数体。
 * 本派生类覆写两槽，用「命中计数 + 不改模型/不改段数」证明公开入口确实
 * 走了虚分派：若仍直调旧函数体，两个命中计数都为 0（旧行为被杀）。 */
XCLASS_DEFINE_BEGING(XQHvVirtHeader)
XCLASS_DEFINE_EXTEND_END(XQHvVirtHeader, XHeaderView)

typedef struct XQHvVirtHeader
{
    XHeaderView m_base;   /**< 基类；必须是第一个。 */
    int setModelHits;     /**< 派生 setModel 槽命中次数。 */
    int layoutHits;       /**< 派生 doItemsLayout 槽命中次数。 */
    void* lastModel;      /**< 最近一次派生槽收到的模型指针（借用）。 */
} XQHvVirtHeader;

static void xqHvVirt_setModel(XHeaderView* self, void* model)
{
    XQHvVirtHeader* d = (XQHvVirtHeader*)self;
    if (!d) return;
    ++d->setModelHits;
    d->lastModel = model;
    /* 刻意不落 m_model、不建段：命中即证明走了派生槽而非默认槽。 */
}

static void xqHvVirt_doItemsLayout(XHeaderView* self)
{
    XQHvVirtHeader* d = (XQHvVirtHeader*)self;
    if (d) ++d->layoutHits;
}

XVtable* XQHvVirtHeader_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQHvVirtHeader)
    XVTABLE_INHERIT_XCLASS(XHeaderView);
    XVTABLE_OVERLOAD_DEFAULT(EXHeaderView_SetModel, xqHvVirt_setModel);
    XVTABLE_OVERLOAD_DEFAULT(EXHeaderView_DoItemsLayout,
                             xqHvVirt_doItemsLayout);
    return XVTABLE_DEFAULT;
}

static void xqHvVirt_init(XQHvVirtHeader* self)
{
    XMemset(self, 0, sizeof(*self));
    XHeaderView_init(&self->m_base, NULL, 0, 0);
    XClassSetVtable(self, XQHvVirtHeader);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
}

XQ_TEST(XHeaderView, setModelAndDoItemsLayoutAreOverridableSlots)
{
    XQHvVirtHeader derived;
    XHeaderView* plain = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XQ_REQUIRE(plain != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 1, 3);
    xqHvVirt_init(&derived);

    /* ① setModel：公开入口（_base 薄封装）与 _base 都分派到派生槽。 */
    XHeaderView_setModel((XHeaderView*)&derived, model);
    XQ_EQ_I64(derived.setModelHits, 1);
    XQ_CHECK(derived.lastModel == model);
    XQ_CHECK(XHeaderView_model((XHeaderView*)&derived) == NULL);
    XQ_EQ_I64(XHeaderView_count((XHeaderView*)&derived), 0);
    XHeaderView_setModel_base((XHeaderView*)&derived, NULL);
    XQ_EQ_I64(derived.setModelHits, 2);
    XQ_CHECK(derived.lastModel == NULL);

    /* ② doItemsLayout：派生覆写拦截，段数不动；_base 同样分派。 */
    XHeaderView_setCount((XHeaderView*)&derived, 3);
    XHeaderView_doItemsLayout((XHeaderView*)&derived);
    XQ_EQ_I64(derived.layoutHits, 1);
    XQ_EQ_I64(XHeaderView_count((XHeaderView*)&derived), 3);
    XHeaderView_doItemsLayout_base((XHeaderView*)&derived);
    XQ_EQ_I64(derived.layoutHits, 2);

    /* ③ 默认槽仍复用原函数体（XVTABLE_OVERLOAD_DEFAULT 挂表）：
     * 普通表头 setModel 建段、doItemsLayout 随模型 3→5 重建。 */
    XHeaderView_setModel_base(plain, model);
    XQ_EQ_I64(XHeaderView_count(plain), 3);
    XAbstractItemModel_setDimension(model, 1, 5);
    XHeaderView_doItemsLayout_base(plain);
    XQ_EQ_I64(XHeaderView_count(plain), 5);

    XHeaderView_setModel(plain, NULL);
    XClassDeinit((XClass*)&derived);
    XClassDelete((XClass*)plain);
    XClassDelete((XClass*)model);
}

XQ_TEST(XHeaderView, doItemsLayoutInitializesSections)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    int def;
    XQ_REQUIRE(hh != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 1, 3);
    XHeaderView_setModel(hh, model);
    XQ_EQ_I64(XHeaderView_count(hh), 3); /* setModel 尾部按模型建段 */
    def = XHeaderView_defaultSectionSize(hh);
    /* 模型 3→5 列但不发 modelReset：本库无 sectionsInserted 原语，段数
     * 暂不变（reset 用例的同一前提）。 */
    XAbstractItemModel_setDimension(model, 1, 5);
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    /* doItemsLayout = initializeSections + 布局 ⇒ 段数随模型重建。 */
    XHeaderView_doItemsLayout(hh);
    XQ_EQ_I64(XHeaderView_count(hh), 5);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), def);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 4), def);
    XQ_CHECK(!XHeaderView_isSectionHidden(hh, 4));
    /* 模型 5→2：同一入口缩容。 */
    XAbstractItemModel_setDimension(model, 1, 2);
    XHeaderView_doItemsLayout(hh);
    XQ_EQ_I64(XHeaderView_count(hh), 2);
    /* 段数一致 ⇒ initializeSections 早退，不重置既有段状态。 */
    XHeaderView_resizeSection(hh, 1, 77);
    XHeaderView_doItemsLayout(hh);
    XQ_EQ_I64(XHeaderView_count(hh), 2);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 77);
    /* 模型为空 ⇒ doItemsLayout 走 initializeSections 的 clear 分支清段。 */
    XAbstractItemModel_setDimension(model, 1, 0);
    XHeaderView_doItemsLayout(hh);
    XQ_EQ_I64(XHeaderView_count(hh), 0);
    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/** @brief 模型 modelReset ⇒ 表头按模型重建段（Qt：modelReset 连到
 *         QAbstractItemView::reset（qabstractitemview.cpp:752），reset 为
 *         虚函数 ⇒ 虚分派到 QHeaderView::reset）。 */
XQ_TEST(XHeaderView, modelResetTriggersHeaderRebuild)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XQ_REQUIRE(hh != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 1, 3);
    XHeaderView_setCount(hh, 3);
    XHeaderView_setModel(hh, model);
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    /* 模型 3→4 列后发 modelReset ⇒ 表头段数随模型重建为 4。 */
    XAbstractItemModel_setDimension(model, 1, 4);
    XAbstractItemModel_beginResetModel(model);
    XAbstractItemModel_endResetModel(model);
    XQ_EQ_I64(XHeaderView_count(hh), 4);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3),
              XHeaderView_defaultSectionSize(hh));
    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/** @brief reset 后尺寸提示按 Qt QHeaderView::sizeHint 从**段内容**重算
 *         （qheaderview.cpp:475-505），与段几何（resizeSection）解耦。
 *  @note  [2026-12-10 翻正] 无模型 reset 现按 Qt staticEmptyModel 口径
 *         清空段（count=0 ⇒ updateSizeHint 的段扫描不执行 ⇒ hint={0,0}），
 *         旧「3 段纯几何表头 reset 后 hint==default 方阵」断言失去前提。
 *         改挂 3 列模型锁同一语义：① reset 重算内容 hint（注入的陈旧值
 *         不得滞留，Qt :1785 invalidateCachedSizeHint 的等价可观测面）；
 *         ② 段尺寸再拉宽不影响 hint（Qt 只对段内容 expandedTo，不累加
 *         段尺寸——旧「主轴 Σ 段尺寸」口径已作废）。 */
XQ_TEST(XHeaderView, resetRefreshesSizeHint)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XSize hint;
    XSize stale;
    int hintW;
    int hintH;
    XQ_REQUIRE(hh != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 1, 3);
    /* 段 0 给长文本：内容 hint 有非零下限（样式开/关两档构建都成立）。 */
    XAbstractItemModel_setHeaderData_2(model, 0, 0,
                                       "A-very-long-header-text-0123456789");
    XHeaderView_setCount(hh, 3);
    XHeaderView_setModel(hh, model);
    XHeaderView_resizeSection(hh, 0, 200);
    /* 第一次 reset 建立内容基准（reset 即重算，同条件确定性同值）。 */
    XHeaderView_reset(hh);
    hint = XWidget_sizeHint_base((XWidget*)hh);
    XQ_CHECK_MSG(hint.width > 0 && hint.height > 0,
                 "基准 hint=%dx%d 必须 >0（挂 3 列模型，段 0 有文本）",
                 hint.width, hint.height);
    hintW = hint.width;
    hintH = hint.height;
    /* 注入陈旧提示：reset 必须按内容重算（作废缓存，Qt :1785），不得
     * 滞留陈旧值、也不得漂离基准。 */
    XSize_init(&stale, 9999, 9999);
    XWidget_setSizeHint((XWidget*)hh, &stale);
    XHeaderView_reset(hh);
    hint = XWidget_sizeHint_base((XWidget*)hh);
    XQ_CHECK_MSG(hint.width == hintW && hint.height == hintH,
                 "hint=%dx%d 必须重算回基准 %dx%d（陈旧值作废）",
                 hint.width, hint.height, hintW, hintH);
    /* 段尺寸再变：内容型 sizeHint 不跟随（Qt 只 expandedTo 内容，
     * 不累加段尺寸）。 */
    XHeaderView_resizeSection(hh, 1, 240);
    XHeaderView_reset(hh);
    hint = XWidget_sizeHint_base((XWidget*)hh);
    XQ_EQ_I64(hint.width, hintW);
    XQ_EQ_I64(hint.height, hintH);
    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/** @brief reset 的信号纪律：段数未变 ⇒ 无信号；段数随模型变 ⇒ 只发
 *         sectionCountChanged（**不发** geometriesChanged）。
 *  @details Qt 6.8.3：geometriesChanged 仅在事件处理里发
 *           （qheaderview.cpp:2827 的 Resize/FontChange/StyleChange/
 *           Hide/Show 分支）；initializeSections（:2249-2310）与
 *           sectionsInserted（:1933）只发 sectionCountChanged。
 *           本机 Qt 6.8.0 offscreen 探针实测：同段数 reset ⇒
 *           geometriesChanged=0 / sectionCountChanged=0；模型 3→5 列的
 *           reset ⇒ geometriesChanged=0 / sectionCountChanged=1；
 *           模型清空的 reset ⇒ geometriesChanged=0（sectionCountChanged
 *           含 clear 分支的 oldCount→0，qheaderview.cpp:2231）。 */
XQ_TEST(XHeaderView, resetSignalDiscipline)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XQ_REQUIRE(hh != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 1, 3);
    XHeaderView_setCount(hh, 3);
    XHeaderView_setModel(hh, model);
    XObject_connect((XObject*)hh, XSignal(XHeaderView_sectionCountChanged_signal),
                    (XObject*)hh, xqHv_countSlot, XConnectionType_Direct);
    XObject_connect((XObject*)hh, XSignal(XHeaderView_geometriesChanged_signal),
                    (XObject*)hh, xqHv_geomSlot, XConnectionType_Direct);
    g_hvCountHits = 0;
    g_hvGeomHits = 0;
    /* 段数未变 ⇒ 无信号（Qt 探针 geometriesChanged=0/sectionCountChanged=0）。 */
    XHeaderView_reset(hh);
    XQ_EQ_I64(g_hvCountHits, 0);
    XQ_EQ_I64(g_hvGeomHits, 0);
    /* 段数随模型 3→5 ⇒ 只发 sectionCountChanged(3,5)，不发 geometriesChanged。 */
    XAbstractItemModel_setDimension(model, 1, 5);
    g_hvCountHits = 0;
    g_hvGeomHits = 0;
    XHeaderView_reset(hh);
    XQ_EQ_I64(XHeaderView_count(hh), 5);
    XQ_EQ_I64(g_hvCountHits, 1);
    XQ_EQ_I64(g_hvCountOld, 3);
    XQ_EQ_I64(g_hvCountNew, 5);
    XQ_EQ_I64(g_hvGeomHits, 0);
    /* 模型清空（0 列）⇒ 段全清，仍不发 geometriesChanged。 */
    XAbstractItemModel_setDimension(model, 1, 0);
    g_hvCountHits = 0;
    g_hvGeomHits = 0;
    XHeaderView_reset(hh);
    XQ_EQ_I64(XHeaderView_count(hh), 0);
    XQ_CHECK_MSG(g_hvCountHits >= 1, "清空路径应发 sectionCountChanged，hits=%d",
                 g_hvCountHits);
    XQ_EQ_I64(g_hvGeomHits, 0);
    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/** @brief 模型 headerDataChanged 转发槽的方向/区间门（Qt
 *         qheaderview.cpp:1779-1783）：方向不符或任一端越界 ⇒ 整段忽略
 *         （不发射表头信号、不作废尺寸提示缓存）。 */
XQ_TEST(XHeaderView, headerDataChangedDirectionAndRangeGate)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0); /* 水平表头 */
    XAbstractItemModel* model = XAbstractItemModel_create();
    XSize stale;
    XQ_REQUIRE(hh != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 1, 3);
    XHeaderView_setModel(hh, model);
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    XObject_connect((XObject*)hh, XSignal(XHeaderView_headerDataChanged_signal),
                    (XObject*)hh, xqHv_headerDataSlot, XConnectionType_Direct);
    g_hvHdrDataHits = 0;
    g_hvHdrDataSection = -1;
    /* 注入陈旧尺寸提示（9999）：下面是各早退路径，应原样保留。 */
    XSize_init(&stale, 9999, 9999);
    XWidget_setSizeHint((XWidget*)hh, &stale);

    /* 方向门：垂直方向信号打到水平表头 ⇒ 忽略（Qt :1779-1780）。 */
    XAbstractItemModel_headerDataChanged_signal(model, 1, 0, 2);
    XQ_EQ_I64(g_hvHdrDataHits, 0);
    {
        XSize hint = XWidget_sizeHint_base((XWidget*)hh);
        XQ_EQ_I64(hint.width, 9999);
        XQ_EQ_I64(hint.height, 9999);
    }
    /* 区间门：first < 0 ⇒ 忽略（Qt :1782）。 */
    XAbstractItemModel_headerDataChanged_signal(model, 0, -1, 2);
    XQ_EQ_I64(g_hvHdrDataHits, 0);
    /* 区间门：last >= count ⇒ 忽略（Qt :1782）。 */
    XAbstractItemModel_headerDataChanged_signal(model, 0, 0, 3);
    XQ_EQ_I64(g_hvHdrDataHits, 0);
    /* 区间门：first > count 亦忽略。 */
    XAbstractItemModel_headerDataChanged_signal(model, 0, 5, 9);
    XQ_EQ_I64(g_hvHdrDataHits, 0);

    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/** @brief 模型 headerDataChanged 有效区间 [first,last]（last>first 区间，
 *         非空非单段）⇒ ① 公共句柄发射且载荷取 first（API 面不变）
 *         ② 作废尺寸提示缓存并按 Qt QHeaderView::sizeHint 的**段内容**
 *         口径重算（Qt :1785 invalidateCachedSizeHint + :475-505）。 */
XQ_TEST(XHeaderView, headerDataChangedRangeInvalidatesSizeHint)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0); /* 水平表头 */
    XAbstractItemModel* model = XAbstractItemModel_create();
    XSize stale;
    XSize hint;
    XSize expect;
    int expectedSum = 0;
    int i;
    XQ_REQUIRE(hh != NULL && model != NULL);
    XAbstractItemModel_setDimension(model, 1, 3);
    XHeaderView_setModel(hh, model);
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    XObject_connect((XObject*)hh, XSignal(XHeaderView_headerDataChanged_signal),
                    (XObject*)hh, xqHv_headerDataSlot, XConnectionType_Direct);
    g_hvHdrDataHits = 0;
    g_hvHdrDataSection = -1;
    /* 注入陈旧尺寸提示。 */
    XSize_init(&stale, 9999, 9999);
    XWidget_setSizeHint((XWidget*)hh, &stale);

    /* [first,last]=[1,2]（last>first，区间口径）：水平方向 ⇒ 处理。 */
    XAbstractItemModel_headerDataChanged_signal(model, 0, 1, 2);
    XQ_EQ_I64(g_hvHdrDataHits, 1);
    XQ_EQ_I64(g_hvHdrDataSection, 1); /* 单 int 句柄载荷取 first */

    /* 作废尺寸提示缓存 ⇒ 按 Qt 段内容口径重算：逐个可见段
     * sectionSizeFromContents 的 expandedTo（不累加段尺寸）。 */
    hint = XWidget_sizeHint_base((XWidget*)hh);
    XSize_init(&expect, 0, 0);
    for (i = 0; i < XHeaderView_count(hh); ++i) {
        XSize content = XHeaderView_sectionSizeFromContents_base(hh, i);
        expectedSum += XHeaderView_sectionSize(hh, i);
        expect = XSize_expandedTo(&expect, &content);
    }
    XQ_CHECK_MSG(hint.width == expect.width && hint.height == expect.height,
                 "hint=%dx%d expect=%dx%d（stale 9999 应已作废）",
                 hint.width, hint.height, expect.width, expect.height);
    XQ_CHECK_MSG(hint.width != expectedSum || expectedSum <= 0,
                 "hint.width=%d 不应是段尺寸和 %d（Qt 只对内容 expandedTo）",
                 hint.width, expectedSum);

    /* 再发一次不同区间：首次命中累加，载荷仍取新 first。 */
    XAbstractItemModel_headerDataChanged_signal(model, 0, 0, 0);
    XQ_EQ_I64(g_hvHdrDataHits, 2);
    XQ_EQ_I64(g_hvHdrDataSection, 0);

    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/* ==================== B26：highlightSections 真消费（2026-11-23） ==================== */

#if XSTYLE_ON

/** @brief 捕获表头段选项 state 的样式（按方向/段号记录，不绘制）。 */
XCLASS_DEFINE_BEGING(XHeaderViewAlign_HlStyle)
XCLASS_DEFINE_EXTEND_END(XHeaderViewAlign_HlStyle, XStyle)

typedef struct XHeaderViewAlign_HlStyle
{
    XStyle m_base; /**< 基类；必须第一个。 */
} XHeaderViewAlign_HlStyle;

static int g_hvHlStateH[4];  /**< 水平段最近一次捕获的 state。 */
static bool g_hvHlSeenH[4];  /**< 水平段是否被捕获。 */
static int g_hvHlStateV[4];  /**< 垂直段最近一次捕获的 state。 */
static bool g_hvHlSeenV[4];  /**< 垂直段是否被捕获。 */

static void xhvHl_drawControl(XStyle* self, int ce,
                              const XStyleOption* option, XPainter* painter,
                              const XWidget* widget)
{
    (void)self;
    (void)painter;
    (void)widget;
    if (ce == XStyleCE_Header && option &&
        option->m_optionType == XStyleOptionType_Header) {
        const XStyleOptionHeader* hdr = (const XStyleOptionHeader*)option;
        if (hdr->m_section >= 0 && hdr->m_section < 4) {
            if (hdr->m_orientation == 0) {
                g_hvHlStateH[hdr->m_section] = (int)hdr->m_base.m_state;
                g_hvHlSeenH[hdr->m_section] = true;
            } else if (hdr->m_orientation == 1) {
                g_hvHlStateV[hdr->m_section] = (int)hdr->m_base.m_state;
                g_hvHlSeenV[hdr->m_section] = true;
            }
        }
    }
}

static XVtable* XHeaderViewAlign_HlStyle_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XHeaderViewAlign_HlStyle)
    XVTABLE_INHERIT_XCLASS(XStyle);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawControl, xhvHl_drawControl);
    return XVTABLE_DEFAULT;
}

static XHeaderViewAlign_HlStyle* xhvHlStyle_create(void)
{
    XHeaderViewAlign_HlStyle* style = (XHeaderViewAlign_HlStyle*)
        XMemory_malloc(sizeof(XHeaderViewAlign_HlStyle),
                       XCLASS_DEFAULT_MEMORY_TYPE);
    if (!style) return NULL;
    XStyle_init(&style->m_base);
    XClassSetVtable(style, XHeaderViewAlign_HlStyle);
    Set_Class_Memory(style, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(style, true);
    return style;
}

static void xhvHl_reset(void)
{
    XMemset(g_hvHlStateH, 0, sizeof(g_hvHlStateH));
    XMemset(g_hvHlSeenH, 0, sizeof(g_hvHlSeenH));
    XMemset(g_hvHlStateV, 0, sizeof(g_hvHlStateV));
    XMemset(g_hvHlSeenV, 0, sizeof(g_hvHlSeenV));
}

/** @brief 逐段调用 paintSection，让捕获样式记录水平/垂直段的 state。 */
static void xhvHl_paintAll(XHeaderView* hh, XHeaderView* vh)
{
    XImage* img;
    XPainter painter;
    XRect rect;
    int i;
    img = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(img != NULL);
    XQ_REQUIRE(XImage_reinit_ex(img, 200, 120,
                                XImageFormat_ARGB32_Premultiplied));
    XPainter_init(&painter, NULL);
    XQ_REQUIRE(XPainter_begin_image(&painter, img));
    if (hh) {
        for (i = 0; i < XHeaderView_count(hh); ++i) {
            XRect_init(&rect, i * 40, 0, 40, 24);
            XHeaderView_paintSection_base(hh, &painter, &rect, i);
        }
    }
    if (vh) {
        for (i = 0; i < XHeaderView_count(vh); ++i) {
            XRect_init(&rect, 0, 30 + i * 24, 60, 24);
            XHeaderView_paintSection_base(vh, &painter, &rect, i);
        }
    }
    XPainter_end(&painter);
    XPainter_deinit(&painter);
    XClassDelete((XClass*)img);
}

/**
 * @brief 独立表头 paintSection 消费选择模型（对齐 qheaderview.cpp:2860-2878）。
 * @details Qt 状态口径：`sectionsClickable` 门控；`highlightSections`
 *          开启且选择模型非空时——段内**相交** ⇒ State_On、**整段选中**
 *          再补 State_Sunken；水平取列语义、垂直取行语义
 *          （qheaderview_p.h:115-117 / qheaderview.cpp:3439-3442）。
 *          修复前 XHeaderView 的 paintSection 只补按压态 ⇒ 独立表头
 *          highlightSections 是死开关（矩阵 39 偏差之一）。
 */
XQ_TEST(XHeaderViewPaint, selectionModelDrivesHighlightState)
{
    XHeaderView* hh;
    XHeaderView* vh;
    XAbstractItemModel* model;
    XItemSelectionModel* sm;
    XHeaderViewAlign_HlStyle* style;

    hh = XHeaderView_create(NULL, 0, 0);
    vh = XHeaderView_create(NULL, 0, 1);
    model = XAbstractItemModel_create();
    sm = XItemSelectionModel_create();
    style = xhvHlStyle_create();
    XQ_REQUIRE(hh && vh && model && sm && style);

    XAbstractItemModel_setDimension(model, 3, 3);
    /* 选择模型必须绑定同一模型（Qt 里 QTableView::setSelectionModel 前
     * 也要求 selectionModel->model() == view model；X 端直写绑定）。 */
    XItemSelectionModel_setModel(sm, model);
    XHeaderView_setModel(hh, model);
    XHeaderView_setModel(vh, model);
    XQ_EQ_I64(XHeaderView_count(hh), 3);
    XQ_EQ_I64(XHeaderView_count(vh), 3);
    XHeaderView_setSectionsClickable(hh, true);
    XHeaderView_setSectionsClickable(vh, true);
    XHeaderView_setHighlightSections(hh, true);
    XHeaderView_setHighlightSections(vh, true);
    XHeaderView_setSelectionModel(hh, sm);
    XHeaderView_setSelectionModel(vh, sm);
    XQ_CHECK(XHeaderView_selectionModel(hh) == sm);
    XQ_CHECK(XHeaderView_selectionModel(vh) == sm);
    XWidget_setStyle((XWidget*)hh, (XStyle*)style);
    XWidget_setStyle((XWidget*)vh, (XStyle*)style);

    /* ① 只选 (1,0)：列 0 相交（未整列）⇒ On 无 Sunken；
     *    行 1 相交（未整行）⇒ On 无 Sunken。 */
    XQ_CHECK(XItemSelectionModel_select(
        sm, 1, 0,
        XItemSelectionModelSelectionFlag_ClearAndSelect));
    xhvHl_reset();
    xhvHl_paintAll(hh, vh);
    XQ_CHECK_MSG(g_hvHlSeenH[0] && g_hvHlSeenV[1],
                 "段 0/行 1 应被绘制捕获");
    XQ_CHECK_MSG((g_hvHlStateH[0] & XStyleState_On) != 0,
                 "列内相交应补 State_On（state=%d）", g_hvHlStateH[0]);
    XQ_CHECK_MSG((g_hvHlStateH[0] & XStyleState_Sunken) == 0,
                 "非整列选中不应补 Sunken（state=%d）", g_hvHlStateH[0]);
    XQ_CHECK_MSG((g_hvHlStateV[1] & XStyleState_On) != 0,
                 "行内相交应补 State_On（state=%d）", g_hvHlStateV[1]);
    XQ_CHECK_MSG((g_hvHlStateV[1] & XStyleState_Sunken) == 0,
                 "非整行选中不应补 Sunken（state=%d）", g_hvHlStateV[1]);

    /* ② 整列选中（ClearAndSelect|Columns 展开列 2）⇒ 列 2 On+Sunken。 */
    XQ_CHECK(XItemSelectionModel_select(
        sm, 0, 2,
        XItemSelectionModelSelectionFlag_ClearAndSelect |
            XItemSelectionModelSelectionFlag_Columns));
    xhvHl_reset();
    xhvHl_paintAll(hh, vh);
    XQ_CHECK_MSG((g_hvHlStateH[2] & XStyleState_On) != 0,
                 "整列选中仍应带 On（state=%d）", g_hvHlStateH[2]);
    XQ_CHECK_MSG((g_hvHlStateH[2] & XStyleState_Sunken) != 0,
                 "整列选中应补 Sunken（state=%d）", g_hvHlStateH[2]);
    XQ_CHECK_MSG(!g_hvHlSeenH[0] || (g_hvHlStateH[0] & XStyleState_On) == 0,
                 "未选列不应补 On（state=%d）", g_hvHlStateH[0]);

    /* ③ 整行选中（Rows 展开）⇒ 行 1 On+Sunken。 */
    XQ_CHECK(XItemSelectionModel_select(
        sm, 1, 0,
        XItemSelectionModelSelectionFlag_Clear |
            XItemSelectionModelSelectionFlag_Select |
            XItemSelectionModelSelectionFlag_Rows));
    xhvHl_reset();
    xhvHl_paintAll(hh, vh);
    XQ_CHECK_MSG((g_hvHlStateV[1] & XStyleState_On) != 0,
                 "整行选中仍应带 On（state=%d）", g_hvHlStateV[1]);
    XQ_CHECK_MSG((g_hvHlStateV[1] & XStyleState_Sunken) != 0,
                 "整行选中应补 Sunken（state=%d）", g_hvHlStateV[1]);

    /* ④ 关 highlightSections ⇒ 不再补位（Qt :2872 else-if 门）。 */
    XHeaderView_setHighlightSections(hh, false);
    XHeaderView_setHighlightSections(vh, false);
    xhvHl_reset();
    xhvHl_paintAll(hh, vh);
    XQ_CHECK_MSG(!g_hvHlSeenV[1] || (g_hvHlStateV[1] & XStyleState_On) == 0,
                 "关 highlight 后不应补 On（state=%d）", g_hvHlStateV[1]);
    XQ_CHECK_MSG(!g_hvHlSeenH[2] || (g_hvHlStateH[2] & XStyleState_On) == 0,
                 "关 highlight 后列也不应补 On（state=%d）",
                 g_hvHlStateH[2]);

    /* ⑤ 选择模型为 NULL（独立表头缺省）⇒ 同样不补位（Qt 无模型口径）。 */
    XHeaderView_setHighlightSections(hh, true);
    XHeaderView_setHighlightSections(vh, true);
    XHeaderView_setSelectionModel(hh, NULL);
    XHeaderView_setSelectionModel(vh, NULL);
    xhvHl_reset();
    xhvHl_paintAll(hh, vh);
    XQ_CHECK_MSG(!g_hvHlSeenV[1] || (g_hvHlStateV[1] & XStyleState_On) == 0,
                 "无选择模型不应补 On（state=%d）", g_hvHlStateV[1]);

    /* ⑥ [2026-12-10 对齐 clickable 门] clickable=false + highlight=true
     *    ⇒ 不补 On/Sunken（Qt qheaderview.cpp:2864 整条 pressed/
     *    highlightSelected 链都在 `if (d->clickableSections)` 门内；
     *    旧实现 else-if 游离门外，此处会错误补位 ⇒ 断言杀死旧行为）。 */
    XHeaderView_setSelectionModel(hh, sm);
    XHeaderView_setSelectionModel(vh, sm);
    XHeaderView_setSectionsClickable(hh, false);
    XHeaderView_setSectionsClickable(vh, false);
    XHeaderView_setHighlightSections(hh, true);
    XHeaderView_setHighlightSections(vh, true);
    XQ_CHECK(XItemSelectionModel_select(
        sm, 0, 1,
        XItemSelectionModelSelectionFlag_ClearAndSelect |
            XItemSelectionModelSelectionFlag_Columns));
    xhvHl_reset();
    xhvHl_paintAll(hh, vh);
    XQ_CHECK_MSG(g_hvHlSeenH[1] && g_hvHlSeenV[0],
                 "clickable=false 时段仍应被绘制捕获");
    XQ_CHECK_MSG((g_hvHlStateH[1] & (XStyleState_On | XStyleState_Sunken)) == 0,
                 "clickable=false 时列选中不得补 On/Sunken（state=%d）",
                 g_hvHlStateH[1]);
    XQ_CHECK_MSG((g_hvHlStateV[0] & (XStyleState_On | XStyleState_Sunken)) == 0,
                 "clickable=false 时行选中不得补 On/Sunken（state=%d）",
                 g_hvHlStateV[0]);

    XWidget_setStyle((XWidget*)hh, NULL);
    XWidget_setStyle((XWidget*)vh, NULL);
    XClassDelete((XClass*)style);
    XHeaderView_setModel(hh, NULL);
    XHeaderView_setModel(vh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)vh);
    XClassDelete((XClass*)sm);
    XClassDelete((XClass*)model);
}

#endif /* XSTYLE_ON */

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
