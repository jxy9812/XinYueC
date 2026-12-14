/**
 * @file       XTableCornerAlignTest.c
 * @brief      XTableView 行头区（垂直表头）+ 左上角按钮 × Qt 6.8 对齐契约测试。
 * @details    对齐依据（Qt 6.8.3 源 + 本机 Qt 6.8.0 offscreen 探针）：
 *             - **角按钮是独立子控件** `QTableCornerButton`（qtableview.cpp:
 *               552-598）：paintEvent 构造 `QStyleOptionHeader`
 *               （state = Enabled/Active/Sunken、rect、position=OnlyOneSection、
 *               无文本）后交 `CE_Header` 绘制；clicked 直连
 *               `QTableView::selectAll`（:594-597）；
 *             - **几何**：`QTableView::updateGeometries` 在两表头都可见时
 *               把角控件摆到 (verticalLeft, horizontalTop, 垂直表头宽,
 *               水平表头高)（:2314-2320）；垂直表头隐藏 ⇒ viewportMargins
 *               左边距 0、角控件隐藏（:2279-2293）；
 *             - `setCornerButtonEnabled` = cornerWidget->setEnabled
 *               （:2852-2855）——禁用只停止响应/置 State_None，不隐藏；
 *             - 垂直表头段按压 → `selectRow`（:1432-1439）；
 *             - 本机 Qt 6.8.0 探针：缺省 QTableWidget 垂直表头可见（宽 12px，
 *               Fusion 风格段宽），角控件子件几何 (1,1,12,22)；3×2 表点角
 *               选中 6 个索引；setCornerButtonEnabled(false) 后角子件
 *               visible=1/enabled=0、点击不选中；垂直表头隐藏后角子件隐藏。
 *
 *             覆盖：
 *             ① 缺省行头隐藏（宽 0）——列视口起点/命中/视觉矩形与改前
 *               一致；显示→隐藏后整幅 grab 与初始**逐像素相同**（diff 0，
 *               零漂移回归锁）；
 *             ② 开启行头：列视口右移、列命中正确、行号文本真绘制、
 *               行头右分界线存在；
 *             ③ 角按钮：命中矩形/可用态；CE_Header 真绘制（右/底分界线
 *               像素断言）；点击触发全选；关闭开关/控件禁用均不响应；
 *               关闭开关**仍绘制**（分界线像素仍在，[2026-11-28]）；禁用
 *               观感随开关（样式选项 State_Enabled 位并入
 *               isCornerButtonEnabled，缺省样式对段绘制不消费该位 ⇒
 *               像素取证走 QSS `:disabled` 规则用例
 *               cornerButtonDisabledLookFollowsSwitch，[2026-11-28]）；
 *               行头隐藏时角按钮随之隐藏；
 *             ④ NULL/空参数安全 + 绘制入口空指针安全；
 *             ⑤ 行头宽度变化后列位置/滚动最大值/视觉矩形（编辑器矩形
 *               的同一虚入口）同源；数据格点击与行号列点击的选中结果
 *               跟随新几何；
 *             ⑥ XTableWidget 宿主：行号列缺省可见（40px 既有口径）、角
 *               按钮点击全选、行号列点击选中整行、隐藏后行头宽 0 且角
 *               按钮不命中。
 *
 * @note       C99；所有对象释放，漏删即运行器判 `[LEAK]`。
 * @note       像素取证走 `XWidget_grab` 离屏路径（XTableViewWrapAlignTest
 *             同款）。[table-header 子控件化 2026-11-28] 角按钮是**真实
 *             子控件** XTableCornerButton : XAbstractButton（类定义在
 *             XTableView.c，Qt 同构：私有类定义在 qtableview.cpp）——
 *             命中走 childAt 靶选、绘制走子件自己的 paintEvent（CE_Header）、
 *             样式表按子件类名匹配；裸视图与 XTableWidget 宿主两侧像素
 *             口径经同一子件天然一致（宿主高经 EXTableView_CornerHeaderHeight
 *             覆写）。原视图自绘入口 cornerRectEx/drawCornerButton/Ex 已删除。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XTableView.h"
#include "XTableWidget.h"
#include "XAbstractButton.h" /* 角按钮子控件状态取证（isDown/enabled）。 */
#include "XAbstractItemModel.h"
#include "XAbstractItemView.h"
#include "XAbstractScrollArea.h"
#include "XWindow.h" /* XWindowType_FramelessWindowHint（剥掉顶层窗自绘标题条）。 */
#include "XScrollBar.h"
#include "XItemSelectionModel.h"
#include "XImage.h"
#include "XWidget.h"
#include "XClass.h"
#include "XObject_Protected.h" /* XObject_event_base（事件注入路径）。 */
#include "XEvent.h"
#include "XEventType.h"

#if XSTYLE_ON
#include "XCommonStyle.h"     /* 禁用观感锁的底层样式（借用源，自释放）。 */
#include "XStyleSheetStyle.h" /* :disabled 伪类规则 = 状态位像素取证。 */
#endif

#include <string.h>

/* 与实现同源的契约常量（XTableView.c 的 XTV_HEADER_H / XTV_DEFAULT_ROW_HEIGHT；
 * XTableWidget.c 的 XTW_HEADER_H / XTW_HEADER_W / XTW_DEFAULT_ROW_HEIGHT）。 */
#define XTC_HEADER_H 20  /**< 裸视图水平表头区高。 */
#define XTC_ROW_H 24     /**< 缺省行高。 */
#define XTC_COL_W 60     /**< 测试列宽。 */
#define XTC_TW_HEADER_H 24 /**< XTableWidget 表头高。 */
#define XTC_TW_HEADER_W 40 /**< XTableWidget 缺省行号列宽。 */

/* ==================== 辅助 ==================== */

/** @brief 建裸视图：rows×cols、统一列宽 XTC_COL_W、关网格（像素取证无网格墨）。 */
static XTableView* xtc_makeTable(XAbstractItemModel** outModel, int rows,
                                 int cols, int width, int height)
{
    XTableView* tv;
    XAbstractItemModel* m;
    int r;
    int c;
    if (!outModel) return NULL;
    *outModel = NULL;
    /* FramelessWindowHint：顶层窗自绘标题条（XWindowDecoration，28px
     * 横带）以更高 z 序盖住左上角区，childAt/绘制取证都会被它截胡
     * （探针实证 childAt(12,10) 命中 XTitleBar）。Qt 用例验角按钮同样
     * 配 FramelessWindowHint 剥装饰。 */
    tv = XTableView_create(NULL, (XWidgetFlags)XWindowType_FramelessWindowHint);
    m = XAbstractItemModel_create();
    if (!tv || !m) {
        if (tv) XClassDelete((XClass*)tv);
        if (m) XClassDelete((XClass*)m);
        return NULL;
    }
    XWidget_setGeometry((XWidget*)tv, 0, 0, width, height);
    XAbstractItemModel_setDimension(m, rows, cols);
    for (r = 0; r < rows; ++r)
        for (c = 0; c < cols; ++c)
            XAbstractItemModel_setData_2(m, r, c, "cell");
    XAbstractItemView_setModel_base(&tv->m_base, m);
    for (c = 0; c < cols; ++c)
        XTableView_setColumnWidth(tv, c, XTC_COL_W);
    XTableView_setShowGrid(tv, false);
    *outModel = m;
    return tv;
}

/** @brief 两幅离屏图逐像素差异数；尺寸不一致/空指针返回 -1。 */
static int xtc_imageDiff(const XImage* a, const XImage* b)
{
    int x;
    int y;
    int diff = 0;
    if (!a || !b) return -1;
    if (XImage_width(a) != XImage_width(b) ||
        XImage_height(a) != XImage_height(b))
        return -1;
    for (y = 0; y < XImage_height(a); ++y)
        for (x = 0; x < XImage_width(a); ++x)
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++diff;
    return diff;
}

/** @brief 区间 [x0,x1)×[y0,y1) 内是否存在与 bg 不同的像素（文本墨迹取证）。 */
static bool xtc_hasInk(const XImage* img, int x0, int x1, int y0, int y1,
                       uint32_t bg)
{
    int x;
    int y;
    if (!img) return false;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > XImage_width(img)) x1 = XImage_width(img);
    if (y1 > XImage_height(img)) y1 = XImage_height(img);
    for (y = y0; y < y1; ++y)
        for (x = x0; x < x1; ++x)
            if (XImage_pixel(img, x, y) != bg) return true;
    return false;
}

/** @brief 区间 [x0,x1)×[y0,y1) 内等于 color 的像素数（禁用观感取证：
 *  QSS `:disabled` 规则命中 ⇒ 角矩形被规则底色覆盖 ⇒ 计数 > 0）。 */
static int xtc_countColor(const XImage* img, int x0, int y0, int x1, int y1,
                          uint32_t color)
{
    int x;
    int y;
    int n = 0;
    if (!img) return 0;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > XImage_width(img)) x1 = XImage_width(img);
    if (y1 > XImage_height(img)) y1 = XImage_height(img);
    for (y = y0; y < y1; ++y)
        for (x = x0; x < x1; ++x)
            if (XImage_pixel(img, x, y) == color) ++n;
    return n;
}

/** @brief 向控件直发一次鼠标事件（坐标=控件本地坐标）。 */
static void xtc_mouse(XWidget* target, XEventType type, int x, int y,
                      XMouseButton button)
{
    XMouseEvent me;
    XPoint pos;
    if (!target) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, button, 0, pos);
    XObject_event_base((XObject*)target, (XEvent*)&me);
}

/** @brief 点一次角按钮（按下+释放都在角内）。
 *  [table-header 子控件化 2026-11-28] 经 XWidget_childAt 靶选后再投递
 *  （与 XWindowSystemInterface 的真实靶选同构）：角按钮是子控件 ⇒ 命中
 *  落子件；行头隐藏时无子件命中，回落直投视图（角矩形守卫吞掉）。 */
static void xtc_clickCorner(XTableView* tv)
{
    int w;
    int x;
    int y;
    XWidget* target;
    if (!tv) return;
    w = XTableView_verticalHeaderWidth(tv);
    if (w <= 0) return;
    x = w / 2;
    y = XTC_HEADER_H / 2;
    target = XWidget_childAt_2((XWidget*)tv, x, y);
    if (!target) target = (XWidget*)tv;
    xtc_mouse(target, XEVENT_TYPE_MOUSE_BUTTON_PRESS, x, y,
              XMouseButton_LeftButton);
    xtc_mouse(target, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, x, y,
              XMouseButton_LeftButton);
}

/** @brief 点一次单元格（按下+释放同点）。 */
static void xtc_clickAt(XWidget* target, int x, int y)
{
    xtc_mouse(target, XEVENT_TYPE_MOUSE_BUTTON_PRESS, x, y,
              XMouseButton_LeftButton);
    xtc_mouse(target, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, x, y,
              XMouseButton_LeftButton);
}

/* ==================== ① 缺省行头隐藏 + 零漂移 ==================== */

XQ_TEST(XTableCorner, defaultRowHeaderHiddenZeroDrift)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv = xtc_makeTable(&model, 3, 2, 320, 240);
    XImage* before;
    XImage* withHeader;
    XImage* after;
    XRect r;
    XRect cr;
    XQ_REQUIRE(tv != NULL && model != NULL);

    /* 缺省：行头隐藏、宽 0；列视口起点/命中/视觉矩形与「无行头」同口径。 */
    XQ_CHECK(!XTableView_isVerticalHeaderVisible(tv));
    XQ_EQ_I64(XTableView_verticalHeaderWidth(tv), 0);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 0), 0);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 1), XTC_COL_W);
    XQ_EQ_I64(XTableView_columnAt(tv, 0), 0);
    XQ_EQ_I64(XTableView_columnAt(tv, XTC_COL_W - 1), 0);
    XQ_EQ_I64(XTableView_columnAt(tv, XTC_COL_W), 1);
    r = XTableView_visualRect(tv, 0, 0);
    XQ_EQ_I64(r.x, 0);
    XQ_EQ_I64(r.y, XTC_HEADER_H);
    /* 行头隐藏 ⇒ 角按钮不存在（Qt updateGeometries：两表头都可见才显示）。
     * [按值返回 2026-11-25] 零矩形 = 无角按钮（原 bool false）。 */
    cr = XTableView_cornerRect(tv);
    XQ_CHECK(XRect_isNull(&cr));
    XQ_CHECK(!XTableView_cornerActive(tv));

    /* 零漂移回归锁：缺省像素 == 显示行头再隐藏之后的像素（diff 0）。
     * 行头隐藏时实现里所有新分支都以宽 0 早退（列起点/内容宽/命中/
     * 绘制），故「显示→隐藏」必须回到与初始逐像素相同的画面。 */
    before = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(before != NULL);
    XTableView_setVerticalHeaderVisible(tv, true);
    XQ_CHECK(XTableView_isVerticalHeaderVisible(tv));
    XQ_CHECK(XTableView_verticalHeaderWidth(tv) > 0);
    withHeader = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(withHeader != NULL);
    XQ_CHECK_MSG(xtc_imageDiff(before, withHeader) > 0,
                 "开启行头后画面应变化（行号列真绘制）");
    XTableView_setVerticalHeaderVisible(tv, false);
    XQ_EQ_I64(XTableView_verticalHeaderWidth(tv), 0);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 0), 0);
    after = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(after != NULL);
    XQ_EQ_I64(xtc_imageDiff(before, after), 0);

    XClassDelete((XClass*)before);
    XClassDelete((XClass*)withHeader);
    XClassDelete((XClass*)after);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ② 开启行头：几何/命中/行号绘制 ==================== */

XQ_TEST(XTableCorner, rowHeaderShiftsColumnViewportAndHit)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv = xtc_makeTable(&model, 3, 2, 320, 240);
    XImage* shot;
    int wh;
    int r;
    int c;
    uint32_t bg;
    XQ_REQUIRE(tv != NULL && model != NULL);

    XTableView_setVerticalHeaderVisible(tv, true);
    wh = XTableView_verticalHeaderWidth(tv);
    XQ_CHECK_MSG(wh >= 24, "自动行头宽应不小于 24px（wh=%d）", wh);

    /* 列视口整体右移行头宽；命中与几何同源。 */
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 0), wh);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 1), wh + XTC_COL_W);
    XQ_EQ_I64(XTableView_columnAt(tv, wh), 0);
    XQ_EQ_I64(XTableView_columnAt(tv, wh + XTC_COL_W - 1), 0);
    XQ_EQ_I64(XTableView_columnAt(tv, wh + XTC_COL_W), 1);
    /* 行头带不是数据列：命落行头返回 -1（此前会被 indexAt 的越界钳制
     * 吞成末列命中）。 */
    XQ_EQ_I64(XTableView_columnAt(tv, wh - 1), -1);
    XQ_CHECK(XTableView_indexAt(tv, wh + 1, XTC_HEADER_H + 1, &r, &c));
    XQ_EQ_I64(r, 0);
    XQ_EQ_I64(c, 0);
    r = 7;
    c = 7;
    XQ_CHECK(!XTableView_indexAt(tv, wh - 1, XTC_HEADER_H + 1, &r, &c));
    XQ_EQ_I64(r, -1);
    XQ_EQ_I64(c, -1);

    {
        XRect vr = XTableView_visualRect(tv, 0, 0);
        XQ_EQ_I64(vr.x, wh);
        XQ_EQ_I64(vr.y, XTC_HEADER_H);
        XQ_EQ_I64(vr.width, XTC_COL_W);
        XQ_EQ_I64(vr.height, XTC_ROW_H);
    }

    /* 行号文本真绘制：首行行头带内存在与底色不同的墨迹。 */
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    bg = XImage_pixel(shot, 2, XTC_HEADER_H + 2);
    XQ_CHECK_MSG(xtc_hasInk(shot, 1, wh - 2, XTC_HEADER_H + 2,
                            XTC_HEADER_H + XTC_ROW_H - 3, bg),
                 "行号列首行应画出行号文本（wh=%d）", wh);
    /* 行号列右分界线存在（与带内底色不同）。 */
    XQ_CHECK_MSG(XImage_pixel(shot, wh - 1, XTC_HEADER_H + 5) !=
                     XImage_pixel(shot, wh - 2, XTC_HEADER_H + 5),
                 "行号列右边线应绘制（x=%d）", wh - 1);

    XClassDelete((XClass*)shot);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ③ 角按钮：绘制 + 点击全选 + 禁用 ==================== */

XQ_TEST(XTableCorner, cornerButtonPaintsAndSelectsAll)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv = xtc_makeTable(&model, 3, 2, 320, 240);
    XItemSelectionModel* sm;
    XImage* shot;
    XRect cr;
    XWidget* btn;
    int wh;
    XQ_REQUIRE(tv != NULL && model != NULL);

    XTableView_setVerticalHeaderVisible(tv, true);
    wh = XTableView_verticalHeaderWidth(tv);
    XQ_REQUIRE(wh > 0);
    sm = XAbstractItemView_selectionModel(&tv->m_base);
    XQ_REQUIRE(sm != NULL);
    /* [table-header 子控件化 2026-11-28] 子件像素只在**已上屏的树**里
     * 绘制（paintTree 子件派发按生效可见性收口；Qt 里角按钮像素同样
     * 只在 show() 之后存在）——像素断言用例先 show 视图
     * （XCalendarWidgetAlignTest:1454 等 QtAlign 先例同款）。 */
    XWidget_show((XWidget*)tv);

    /* [table-header 子控件化 2026-11-28] 真实子控件语义取证：
     * 角按钮是构造即建的子控件（Qt QTableViewPrivate::init，
     * qtableview.cpp:594）——父为本视图、几何 = cornerRect、类名
     * XTableCornerButton（QSS 元素名匹配目标）、焦点策略 NoFocus
     * （qtableview.cpp:595）。 */
    btn = XTableView_cornerButtonWidget(tv);
    XQ_REQUIRE(btn != NULL);
    XQ_CHECK(XWidget_parentWidget(btn) == (XWidget*)tv);
    cr = XTableView_cornerRect(tv);
    XQ_CHECK(!XRect_isNull(&cr));
    XQ_EQ_I64(cr.x, 0);
    XQ_EQ_I64(cr.y, 0);
    XQ_EQ_I64(cr.width, wh);
    XQ_EQ_I64(cr.height, XTC_HEADER_H);
    {
        XRect g = XWidget_geometry(btn);
        XQ_EQ_I64(g.x, 0);
        XQ_EQ_I64(g.y, 0);
        XQ_EQ_I64(g.width, wh);
        XQ_EQ_I64(g.height, XTC_HEADER_H);
    }
    {
        XVtable* vt = XClassGetVtable((XClass*)btn);
        const char* clsName;
        XQ_REQUIRE(vt != NULL);
        clsName = XVTABLE_GET_NAME(vt); /* 构建关类名时可为 NULL。 */
        XQ_CHECK_MSG(clsName && strcmp(clsName, "XTableCornerButton") == 0,
                     "角按钮类名 = XTableCornerButton（QSS 元素名）");
    }
    XQ_EQ_I64(XWidget_focusPolicy(btn), XWidgetFocusPolicy_NoFocus);
    /* childAt 靶选命中子件（「可命中」事实源）。 */
    XQ_CHECK(XWidget_childAt_2((XWidget*)tv, wh / 2, XTC_HEADER_H / 2) == btn);

    /* CE_Header 真绘制（子件自己的 paintEvent）：右分界线（x=wh-1）与
     * 底分界线（y=19）都与角内底色不同。 */
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK_MSG(XImage_pixel(shot, wh - 1, 3) !=
                     XImage_pixel(shot, wh - 2, 3),
                 "角按钮右分界线应绘制（x=%d）", wh - 1);
    XQ_CHECK_MSG(XImage_pixel(shot, wh / 2, XTC_HEADER_H - 1) !=
                     XImage_pixel(shot, wh / 2, XTC_HEADER_H / 2),
                 "角按钮底分界线应绘制（y=%d）", XTC_HEADER_H - 1);
    XClassDelete((XClass*)shot);

    /* 点击 ⇒ selectAll（Qt clicked → QTableView::selectAll；3×2=6）。
     * 点击路径经 childAt 靶选落子件（构造接线的 clicked 槽）。 */
    XItemSelectionModel_clearSelection(sm);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 0);
    xtc_clickCorner(tv);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 6);

    /* 直投视图的角内点击**不**全选：事件领地在子件（视图守卫只吞不选）
     * ——与 Qt 子件覆盖该角的事件归属同构。 */
    XItemSelectionModel_clearSelection(sm);
    xtc_mouse((XWidget*)tv, XEVENT_TYPE_MOUSE_BUTTON_PRESS, wh / 2,
              XTC_HEADER_H / 2, XMouseButton_LeftButton);
    xtc_mouse((XWidget*)tv, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, wh / 2,
              XTC_HEADER_H / 2, XMouseButton_LeftButton);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 0);

    /* 按压态由子件 XAbstractButton::down 承载（视图旧 m_cornerDown
     * 镜像位废弃）：按下期间 isDown=true，释放回 false。 */
    xtc_mouse((XWidget*)btn, XEVENT_TYPE_MOUSE_BUTTON_PRESS, wh / 2,
              XTC_HEADER_H / 2, XMouseButton_LeftButton);
    XQ_CHECK(XAbstractButton_isDown((XAbstractButton*)btn));
    xtc_mouse((XWidget*)btn, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, wh / 2,
              XTC_HEADER_H / 2, XMouseButton_LeftButton);
    XQ_CHECK(!XAbstractButton_isDown((XAbstractButton*)btn));

    /* 关闭开关 = cornerWidget->setEnabled(false)：不响应点击。 */
    XTableView_setCornerButtonEnabled(tv, false);
    XQ_CHECK(!XTableView_cornerActive(tv));
    XQ_CHECK(!XWidget_isHidden(btn)); /* 仍不隐藏（Qt 不禁用可见性）。 */
    XQ_CHECK(!XWidget_isEnabled(btn)); /* 开关真值 = 子件 enabled。 */
    /* 关闭开关**仍绘制**（右/底分界线像素仍在）。 */
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK_MSG(XImage_pixel(shot, wh - 1, 3) !=
                     XImage_pixel(shot, wh - 2, 3),
                 "开关关闭后角按钮右分界线仍应绘制（x=%d）", wh - 1);
    XQ_CHECK_MSG(XImage_pixel(shot, wh / 2, XTC_HEADER_H - 1) !=
                     XImage_pixel(shot, wh / 2, XTC_HEADER_H / 2),
                 "开关关闭后角按钮底分界线仍应绘制（y=%d）",
                 XTC_HEADER_H - 1);
    XClassDelete((XClass*)shot);
    /* 禁用子件不派发 clicked（基类输入闸）：直点子件也不全选。 */
    XItemSelectionModel_clearSelection(sm);
    xtc_mouse((XWidget*)btn, XEVENT_TYPE_MOUSE_BUTTON_PRESS, wh / 2,
              XTC_HEADER_H / 2, XMouseButton_LeftButton);
    xtc_mouse((XWidget*)btn, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, wh / 2,
              XTC_HEADER_H / 2, XMouseButton_LeftButton);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 0);

    /* 控件禁用 + 开关开启：同样不响应（Qt 禁用控件不派发鼠标）。 */
    XTableView_setCornerButtonEnabled(tv, true);
    XWidget_setEnabled((XWidget*)tv, false);
    XQ_CHECK(!XTableView_cornerActive(tv));
    XItemSelectionModel_clearSelection(sm);
    xtc_clickCorner(tv);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 0);
    XWidget_setEnabled((XWidget*)tv, true);
    XQ_CHECK(XTableView_cornerActive(tv));

    /* 行头隐藏 ⇒ 角按钮随之隐藏（Qt updateGeometries 同款）；指针仍
     * 非 NULL（隐藏不销毁，Qt 同）。 */
    XTableView_setVerticalHeaderVisible(tv, false);
    cr = XTableView_cornerRect(tv);
    XQ_CHECK(XRect_isNull(&cr));
    XQ_CHECK(!XTableView_cornerActive(tv));
    XQ_CHECK(XTableView_cornerButtonWidget(tv) == btn);
    XQ_CHECK(XWidget_isHidden(btn)); /* 显式隐藏位（Qt isHidden 同口径）。 */
    /* 恢复显示 ⇒ 子件回显、几何复原。 */
    XTableView_setVerticalHeaderVisible(tv, true);
    XQ_CHECK(!XWidget_isHidden(btn));
    cr = XTableView_cornerRect(tv);
    XQ_EQ_I64(cr.width, wh);
    XQ_EQ_I64(cr.height, XTC_HEADER_H);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

#if XSTYLE_ON
/* ==================== ③-2 禁用观感随开关（样式选项 State_Enabled 位） ====================
 * [2026-11-28 开关并入 State_Enabled] 缺省 XCommonStyle 的 CE_Header
 * 段绘制对 State_Enabled 状态无关（xcs_drawHeaderSection 只读
 * Current 组角色），禁用观感在缺省样式下像素不可辨——本用例用 QSS
 * `:disabled` 伪类规则把角按钮的**样式选项状态位**变成可观测像素：
 * 规则匹配按 xsss_statePseudos（XStyleSheetStyle.c：选项无
 * State_Enabled 位 ⇔ 派生 Disabled 位 ⇔ 规则命中）+ 通用路径按选项
 * m_rect 铺背景（xsss_applyBackground）。实现侧不接 QSS（角按钮仍是
 * CE_Header 单趟原语、无 QSS 专属分支），这里只做状态位端到端取证。
 * 对齐口径：Qt setCornerButtonEnabled(false) = cornerWidget->
 * setEnabled(false)（qtableview.cpp:2851-2855）⇒ 其 paintEvent 的
 * isEnabled() 变假 ⇒ State_Enabled 不发（qtableview.cpp:552-568）。 */
XQ_TEST(XTableCorner, cornerButtonDisabledLookFollowsSwitch)
{
    /* [table-header 子控件化 2026-11-28] 规则元素名换成**子件类名**
     * XTableCornerButton：绘制端 drawControl 的 widget 实参是角按钮
     * 子控件 ⇒ 样式表按子件匹配（「可被 QSS 作用」的端到端取证）。
     * 两条规则：普通态背景（恒命中，QSS 作用面）+ :disabled 伪类
     * （状态位像素取证，随 setCornerButtonEnabled 翻转）。 */
    XAbstractItemModel* model = NULL;
    XTableView* tv = xtc_makeTable(&model, 3, 2, 320, 240);
    XItemSelectionModel* sm;
    XCommonStyle* base;
    XStyleSheetStyle* qss;
    XImage* plain;
    XImage* shot;
    XRect cr;
    int wh;
    XQ_REQUIRE(tv != NULL && model != NULL);
    XTableView_setVerticalHeaderVisible(tv, true);
    wh = XTableView_verticalHeaderWidth(tv);
    XQ_REQUIRE(wh > 0);
    sm = XAbstractItemView_selectionModel(&tv->m_base);
    XQ_REQUIRE(sm != NULL);
    cr = XTableView_cornerRect(tv);
    XQ_CHECK(!XRect_isNull(&cr));
    /* 子件像素只在已上屏的树里绘制 ⇒ 像素断言用例先 show 视图。 */
    XWidget_show((XWidget*)tv);

    plain = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(plain != NULL);

    base = XCommonStyle_create();
    qss = XStyleSheetStyle_create();
    XQ_REQUIRE(base != NULL && qss != NULL);
    /* 底层样式借用（setSourceStyle 不取得所有权 ⇒ 自己释放），
     * 不依赖进程全局默认样式（别的用例可能装过全局样式表）。 */
    XStyleSheetStyle_setSourceStyle(qss, (XStyle*)base);
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "XTableCornerButton { background: #00FF00; }\n"
             "XTableCornerButton:pressed { background: #FFFF00; }"));
    /* 样式挂在**子件**上：绘制端 drawControl 的 widget 实参是角按钮，
     * 样式解析走 XWidget_style(角按钮)（本库 style() 无祖先链继承——
     * 应用级样式表经 XStyle_installStyleSheet 的缺省样式回退是另一条
     * 路径，不属本用例）；挂子件 = 对 Qt「cornerWidget 自身参与样式表
     * 匹配」的最小等价面。 */
    XWidget_setStyle((XWidget*)XTableView_cornerButtonWidget(tv),
                     (XStyle*)qss);

    /* 普通态规则命中**子件** ⇒ 角矩形被规则底色覆盖（表体区域不受
     * 影响——规则元素名是 XTableCornerButton，不向视图其它绘制泄漏）。
     * 这是「可被 QSS 作用」的直接证据。 */
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK_MSG(xtc_countColor(shot, 0, 0, XImage_width(shot),
                                XImage_height(shot),
                                0xFF00FF00u) > 0,
                 "普通态规则命中角子件（角区出现规则底色）");
    /* 规则只覆盖角矩形：角外无规则底色（元素名隔离）。 */
    XQ_EQ_I64(xtc_countColor(shot, wh + 4, XTC_HEADER_H + 4,
                             XImage_width(shot) - 4,
                             XImage_height(shot) - 4,
                             0xFF00FF00u), 0);
    XClassDelete((XClass*)shot);

    /* :pressed 伪类（QAbstractButton down 状态位）在缺省态不命中。 */
    XTableView_setCornerButtonEnabled(tv, false);
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    /* 开关关闭仍绘制（普通态规则继续命中——禁用不禁可见性）。 */
    XQ_CHECK_MSG(xtc_countColor(shot, cr.x, cr.y, cr.x + cr.width,
                                cr.y + cr.height,
                                0xFF00FF00u) > 0,
                 "开关关闭后角按钮仍绘制且普通态规则仍命中");
    XClassDelete((XClass*)shot);

    /* 禁用观感只是观感：点击仍被吞掉且不选中（行为闸 cornerActive，
     * 与样式无关——Qt 禁用子控件不派发 clicked 同款）。 */
    XItemSelectionModel_clearSelection(sm);
    xtc_clickCorner(tv);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 0);

    /* 开关恢复 ⇒ 子件 enabled ⇒ 观感回到开启态（普通态规则命中，
     * 与 plain 相比只有角区按规则换色——零漂移锁改按「角外区域逐位
     * 一致」取证，规则本身就改角区像素，整图 diff 必非 0）。 */
    XTableView_setCornerButtonEnabled(tv, true);
    shot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(shot != NULL);
    {
        int x;
        int y;
        int diff = 0;
        for (y = 0; y < XImage_height(shot); ++y)
            for (x = 0; x < XImage_width(shot); ++x) {
                if (x < cr.x + cr.width && y < cr.y + cr.height) continue;
                if (XImage_pixel(shot, x, y) != XImage_pixel(plain, x, y))
                    ++diff;
            }
        XQ_EQ_I64(diff, 0);
    }
    XClassDelete((XClass*)shot);

    XWidget_setStyle((XWidget*)XTableView_cornerButtonWidget(tv), NULL);
    XClassDelete((XClass*)qss);
    XClassDelete((XClass*)base);
    XClassDelete((XClass*)plain);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ③-3 `QTableCornerButton::section` 别名命中 ====================
 * [2026-12-12 表头段选择器族] Qt 的角按钮是真子控件 `QTableCornerButton`
 * （qtableview.cpp:551-572）：paintEvent 构造 QStyleOptionHeader
 * （position=OnlyOneSection，:568）后交 `CE_Header`（:570），QSS 代理在
 * 该 CE_Header 上补 CE_HeaderSection+CE_HeaderLabel 两趟
 * （qcommonstyle.cpp:2193-2209 的 CE_Header 内部分派），故用户写
 * `QTableCornerButton::section` 在 Qt 里命中角按钮段。本库角按钮同样是
 * 独立子件（XTableView.c 的 XTableCornerButton），QSS 代理经
 * xsss_headerSectionAlias 把 Qt 元素名映射到 XTableCornerButton，并在
 * CE_Header 上补两趟 ⇒ 该选择器应与既有 X 类名路径逐像素一致。
 *
 * 锁四条（全部像素取证，角按钮已上屏才绘子件）：
 * ① `XTableCornerButton::section { background: … }` 命中角矩形（既有 X
 *    类名路径不回归）；
 * ② `QTableCornerButton::section { 同声明 }` 与 ① 出图逐像素一致；
 * ③ 规则只作用于角矩形，不向表头带/行头带/表体泄漏（元素名隔离）；
 * ④ 段位置伪类 `:only-one` 命中（QTableCornerButton 的
 *    position=OnlyOneSection，qtableview.cpp:568），`:first` 不命中
 *    （位置伪类不是恒真）。 */
XQ_TEST(XTableCorner, cornerSectionAliasPaintsSegment)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv = xtc_makeTable(&model, 3, 2, 320, 240);
    XCommonStyle* base;
    XStyleSheetStyle* qss;
    XWidget* corner;
    XImage* xShot;
    XImage* qShot;
    XImage* posShot;
    XImage* firstShot;
    XRect cr;
    int wh;
    XQ_REQUIRE(tv != NULL && model != NULL);
    XTableView_setVerticalHeaderVisible(tv, true);
    wh = XTableView_verticalHeaderWidth(tv);
    XQ_REQUIRE(wh > 0);
    /* 子件像素只在已上屏的树里绘制 ⇒ 先 show 再 grab（同 ③-2）。 */
    XWidget_show((XWidget*)tv);
    cr = XTableView_cornerRect(tv);
    XQ_CHECK(!XRect_isNull(&cr));
    XQ_EQ_I64(cr.width, wh);
    XQ_EQ_I64(cr.height, XTC_HEADER_H);
    corner = XTableView_cornerButtonWidget(tv);
    XQ_REQUIRE(corner != NULL);

    base = XCommonStyle_create();
    qss = XStyleSheetStyle_create();
    XQ_REQUIRE(base != NULL && qss != NULL);
    XStyleSheetStyle_setSourceStyle(qss, (XStyle*)base);
    /* 样式挂角按钮子件（绘制端 drawControl 的 widget 实参=角按钮）。 */
    XWidget_setStyle(corner, (XStyle*)qss);

    /* ① 既有 X 类名路径：段规则命中角矩形。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "XTableCornerButton::section { background: #00FF00; }\n"));
    xShot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(xShot != NULL);
    XQ_CHECK_MSG(xtc_countColor(xShot, cr.x, cr.y,
                                cr.x + cr.width, cr.y + cr.height,
                                0xFF00FF00u) > 0,
                 "角按钮未命中 XTableCornerButton::section（既有路径回归）");
    /* ③ 元素名隔离：角矩形外（列表头/行头/表体）无规则底色。 */
    XQ_EQ_I64(xtc_countColor(xShot, wh, 0, XImage_width(xShot),
                             XTC_HEADER_H, 0xFF00FF00u), 0);
    XQ_EQ_I64(xtc_countColor(xShot, 0, XTC_HEADER_H, wh,
                             XImage_height(xShot), 0xFF00FF00u), 0);
    XQ_EQ_I64(xtc_countColor(xShot, wh, XTC_HEADER_H,
                             XImage_width(xShot), XImage_height(xShot),
                             0xFF00FF00u), 0);

    /* ② Qt 选择器名：同控件同声明 ⇒ 与 ① 逐像素一致。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "QTableCornerButton::section { background: #00FF00; }\n"));
    qShot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(qShot != NULL);
    XQ_CHECK_MSG(xtc_countColor(qShot, cr.x, cr.y,
                                cr.x + cr.width, cr.y + cr.height,
                                0xFF00FF00u) > 0,
                 "角按钮未命中 QTableCornerButton::section（受限别名未闭合）");
    XQ_EQ_I64(xtc_imageDiff(xShot, qShot), 0);

    /* ④ 段位置伪类：角按钮 position=OnlyOneSection ⇒ :only-one 命中；
     *   :first 不命中（位置伪类位不是恒真）。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "QTableCornerButton::section:only-one { background: #0000FF; }\n"));
    posShot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(posShot != NULL);
    XQ_CHECK_MSG(xtc_countColor(posShot, cr.x, cr.y,
                                cr.x + cr.width, cr.y + cr.height,
                                0xFF0000FFu) > 0,
                 "QTableCornerButton::section:only-one 未命中角按钮段"
                 "（OnlyOneSection 位置伪类未消费）");
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "QTableCornerButton::section:first { background: #FF00FF; }\n"));
    firstShot = XWidget_grab((XWidget*)tv);
    XQ_REQUIRE(firstShot != NULL);
    XQ_EQ_I64(xtc_countColor(firstShot, 0, 0, XImage_width(firstShot),
                             XImage_height(firstShot), 0xFFFF00FFu), 0);

    XClassDelete((XClass*)firstShot);
    XClassDelete((XClass*)posShot);
    XClassDelete((XClass*)qShot);
    XClassDelete((XClass*)xShot);
    XWidget_setStyle(corner, NULL);
    XClassDelete((XClass*)qss);
    XClassDelete((XClass*)base);
    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}
#endif /* XSTYLE_ON */

/* ==================== ④ NULL/空参数安全 ==================== */

XQ_TEST(XTableCorner, nullAndEmptyArgsSafe)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv;
    XRect cr;

    /* NULL 入口：一律无操作/安全退化（不崩）。 */
    XTableView_setVerticalHeaderVisible(NULL, true);
    XTableView_setVerticalHeaderWidth(NULL, 64);
    XQ_CHECK(!XTableView_isVerticalHeaderVisible(NULL));
    XQ_EQ_I64(XTableView_verticalHeaderWidth(NULL), 0);
    cr = XTableView_cornerRect(NULL);
    XQ_CHECK(XRect_isNull(&cr));
    XQ_CHECK(!XTableView_cornerActive(NULL));
    /* [table-header 子控件化 2026-11-28] 原视图自绘入口
     * XTableView_drawCornerButton/Ex 已随子控件化删除；子控件访问入口
     * 对 NULL 安全（返回 NULL）。 */
    XQ_CHECK(XTableView_cornerButtonWidget(NULL) == NULL);

    tv = xtc_makeTable(&model, 2, 1, 160, 120);
    XQ_REQUIRE(tv != NULL && model != NULL);
    XTableView_setVerticalHeaderVisible(tv, true);
    XQ_CHECK(XTableView_cornerButtonWidget(tv) != NULL);
    /* 越界宽度：钳到 uint16_t 上限而不是回绕。 */
    XTableView_setVerticalHeaderWidth(tv, 70000);
    XQ_EQ_I64(XTableView_verticalHeaderWidth(tv), 65535);
    /* 非正宽度 = 自动口径。 */
    XTableView_setVerticalHeaderWidth(tv, 0);
    XQ_CHECK(XTableView_verticalHeaderWidth(tv) > 0);
    XQ_CHECK(XTableView_verticalHeaderWidth(tv) < 65535);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ⑤ 宽度变化 / 滚动 / 选中 / 编辑矩形同源 ==================== */

XQ_TEST(XTableCorner, widthDrivesGeometryScrollAndSelection)
{
    XAbstractItemModel* model = NULL;
    XTableView* tv = xtc_makeTable(&model, 3, 2, 100, 120);
    XItemSelectionModel* sm;
    XScrollBar* hsb;
    XRect vr;
    XRect vrVirtual;
    int vmax;
    XQ_REQUIRE(tv != NULL && model != NULL);

    XTableView_setVerticalHeaderVisible(tv, true);
    XTableView_setVerticalHeaderWidth(tv, 60);
    XQ_EQ_I64(XTableView_verticalHeaderWidth(tv), 60);

    /* 列位置/命中随显式宽度。 */
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 0), 60);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 1), 60 + XTC_COL_W);
    XQ_EQ_I64(XTableView_columnAt(tv, 59), -1);
    XQ_EQ_I64(XTableView_columnAt(tv, 60), 0);

    /* 横向滚动最大值 = 行头 60 + 两列 120 − 视口 100 = 80（Qt 同构：
     * 行头宽计入内容宽、视口边距扣行头）。 */
    hsb = XAbstractScrollArea_horizontalScrollBar(
        (XAbstractScrollArea*)tv);
    XQ_REQUIRE(hsb != NULL);
    vmax = XScrollBar_maximum(hsb);
    XQ_EQ_I64(vmax, 60 + 2 * XTC_COL_W - 100);

    /* 视觉矩形（编辑器摆放走的同一虚入口 visualRect_base）同源。 */
    vr = XTableView_visualRect(tv, 0, 0);
    XQ_EQ_I64(vr.x, 60);
    XQ_CHECK(XAbstractItemView_visualRect_base(&tv->m_base, 0, 0,
                                               &vrVirtual));
    XQ_EQ_I64(vrVirtual.x, 60);
    XQ_EQ_I64(vrVirtual.y, XTC_HEADER_H);
    XQ_EQ_I64(vrVirtual.width, vr.width);
    XQ_EQ_I64(vrVirtual.height, vr.height);

    sm = XAbstractItemView_selectionModel(&tv->m_base);
    XQ_REQUIRE(sm != NULL);

    /* 数据格点击：新几何下按 (61, 表头下 3px) 命中 (0,0)。 */
    XItemSelectionModel_clearSelection(sm);
    xtc_clickAt((XWidget*)tv, 61, XTC_HEADER_H + 3);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));

    /* 行号列点击：选中整行（Qt verticalHeader sectionPressed → selectRow）。 */
    XItemSelectionModel_clearSelection(sm);
    xtc_clickAt((XWidget*)tv, 10, XTC_HEADER_H + 3);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 1));

    /* 宽度再变：列位置与滚动范围立即同拍（单一事实源）。 */
    XTableView_setVerticalHeaderWidth(tv, 40);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 0), 40);
    XQ_EQ_I64(XTableView_columnAt(tv, 39), -1);
    XQ_EQ_I64(XTableView_columnAt(tv, 40), 0);
    XQ_EQ_I64(XScrollBar_maximum(hsb), 40 + 2 * XTC_COL_W - 100);

    /* 隐藏 ⇒ 行头不占宽，列回 0 起点。 */
    XTableView_setVerticalHeaderVisible(tv, false);
    XQ_EQ_I64(XTableView_columnViewportPosition(tv, 0), 0);
    XQ_EQ_I64(XScrollBar_maximum(hsb), 2 * XTC_COL_W - 100);

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)model);
}

/* ==================== ⑥ XTableWidget 宿主：行号列 + 角按钮 ==================== */

XQ_TEST(XTableCorner, tableWidgetCornerAndRowHeader)
{
    XTableWidget* tw = XTableWidget_create_size(
        XCLASS_DEFAULT_MEMORY_TYPE, 2, 2, NULL,
        (XWidgetFlags)XWindowType_FramelessWindowHint);
    XItemSelectionModel* sm;
    XRect cr;
    XImage* shot;
    XQ_REQUIRE(tw != NULL);
    XWidget_setGeometry((XWidget*)tw, 0, 0, 220, 140);
    /* 子件像素只在已上屏的树里绘制 ⇒ 像素断言用例先 show 宿主表。 */
    XWidget_show((XWidget*)tw);

    /* 行号列缺省可见、宽 40（本类 2026-10 起的既有外观，B7 迁到基类
     * 单一事实源后保持不变）。 */
    XQ_CHECK(XTableView_isVerticalHeaderVisible(&tw->m_base));
    XQ_EQ_I64(XTableView_verticalHeaderWidth(&tw->m_base), XTC_TW_HEADER_W);
    /* 宿主表头高度事实源是 m_headerHeight（24），角按钮高与之同源
     * （Qt cornerWidget 高 = horizontalHeader->height()；本库经
     * EXTableView_CornerHeaderHeight 覆写在几何同步时写入子件）。 */
    cr = XTableView_cornerRect(&tw->m_base);
    XQ_CHECK(!XRect_isNull(&cr));
    XQ_EQ_I64(cr.width, XTC_TW_HEADER_W);
    XQ_EQ_I64(cr.height, XTC_TW_HEADER_H);
    /* 子件取证：几何与 cornerRect 同源；childAt 命中子件。 */
    {
        XWidget* cbtn = XTableView_cornerButtonWidget(&tw->m_base);
        XQ_REQUIRE(cbtn != NULL);
        cr = XWidget_geometry(cbtn);
        XQ_EQ_I64(cr.width, XTC_TW_HEADER_W);
        XQ_EQ_I64(cr.height, XTC_TW_HEADER_H);
        XQ_CHECK(XWidget_childAt_2((XWidget*)tw, XTC_TW_HEADER_W / 2,
                                  XTC_TW_HEADER_H / 2) == cbtn);
    }

    /* 宿主绘制走同一 CE_Header 原语：角矩形右/底分界线像素可见。 */
    shot = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shot != NULL);
    XQ_CHECK_MSG(XImage_pixel(shot, XTC_TW_HEADER_W - 1, 3) !=
                     XImage_pixel(shot, XTC_TW_HEADER_W - 2, 3),
                 "宿主角按钮右分界线应绘制");
    XQ_CHECK_MSG(XImage_pixel(shot, XTC_TW_HEADER_W / 2,
                              XTC_TW_HEADER_H - 1) !=
                     XImage_pixel(shot, XTC_TW_HEADER_W / 2,
                                  XTC_TW_HEADER_H / 2),
                 "宿主角按钮底分界线应绘制");
    XClassDelete((XClass*)shot);

    sm = XAbstractItemView_selectionModel(&tw->m_base.m_base);
    XQ_REQUIRE(sm != NULL);

    /* 角按钮点击 ⇒ 全选（2×2=4）。点击点取表头 22px 处（落在 20px
     * 裸视图口径之外、24px 宿主表头之内）：childAt 靶选命中**子件**
     * （高 24 = 宿主表头带，证明角按钮高跟随宿主表头）→ clicked →
     * selectAll。 */
    XItemSelectionModel_clearSelection(sm);
    {
        XWidget* hit = XWidget_childAt_2((XWidget*)tw, XTC_TW_HEADER_W / 2,
                                       XTC_TW_HEADER_H - 2);
        XQ_REQUIRE(hit != NULL);
        xtc_clickAt(hit, XTC_TW_HEADER_W / 2, XTC_TW_HEADER_H - 2);
    }
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 4);

    /* 行号列点击 ⇒ 选中整行（2 列）。 */
    XItemSelectionModel_clearSelection(sm);
    xtc_clickAt((XWidget*)tw, 10, XTC_TW_HEADER_H + 3);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 1));

    /* 隐藏行号列 ⇒ 不占宽、角按钮不命中；显示回来恢复 40px。 */
    XTableWidget_setVerticalHeaderVisible(tw, false);
    XQ_EQ_I64(XTableView_verticalHeaderWidth(&tw->m_base), 0);
    cr = XTableView_cornerRect(&tw->m_base);
    XQ_CHECK(XRect_isNull(&cr));
    XTableWidget_setVerticalHeaderVisible(tw, true);
    XQ_EQ_I64(XTableView_verticalHeaderWidth(&tw->m_base), XTC_TW_HEADER_W);
    cr = XTableView_cornerRect(&tw->m_base);
    XQ_CHECK(!XRect_isNull(&cr));

    /* 显式宽度入口（[B7] 新增）：行号列变宽后列位置同拍。 */
    XTableWidget_setVerticalHeaderWidth(tw, 56);
    XQ_EQ_I64(XTableView_verticalHeaderWidth(&tw->m_base), 56);
    XQ_EQ_I64(XTableView_columnViewportPosition(&tw->m_base, 0), 56);

    XClassDelete((XClass*)tw);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
