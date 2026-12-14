/**
 * @file       XHeaderViewPaintAlignTest.c
 * @brief      XHeaderView §B3 自绘虚槽 + K-64 offset 联动 + K-74 级联 + 批量余数池 对齐契约测试。
 * @details    对齐依据：
 *             - Qt 6.8.3 源码（/home/xinyue/Qt-src/6.8.3/Src/qtbase/src/
 *               widgets/itemviews/qheaderview.cpp）：
 *               ① paintSection（:2958-2982）/ sectionSizeFromContents
 *                  （:2995-3020）：两 protected 虚函数，子类可覆写自绘/
 *                  自测内容；sectionSizeFromContents 交 CT_HeaderSection 的
 *                  sizeFromContents；
 *               ② sectionViewportPosition = sectionPosition − headerOffset
 *                  （:645-656）；
 *               ③ setOffsetToLastSection：offset = length − 视口宽（可为负，
 *                  :446-452）；visualIndexAt 先加 headerOffset 再反查
 *                  （:563-571）；
 *               ④ cascadingSectionResizes（cascadingResize，:3737-3842）：
 *                  交互拖拽触底时向后续 Interactive 段级联收缩（每段压到
 *                  minimumSectionSize），delta<0 优先归还旧段、触底向前借；
 *               ⑤ resizeSections 全局 Stretch 池（:3588-3632）：余数按视觉序
 *                  前置分摊、末段 qMax(stretchLen, 末段快照宽)、余量<=0 保现宽、
 *                  下限 minimumSectionSize。
 *             - 本机 Qt 6.8.3 offscreen 探针（/tmp/qsprobe，2026-11-15）逐项核对：
 *               段宽 100/150/200/缺省 100 ⇒ 638 视口末段 188；resizeSections
 *               (Stretch) 可见 4 段 638 ⇒ 各 159（余数 2 前置给首两段：
 *               160/160/159/159）；cascading 拖拽把段 0 由 100 拉到 150 ⇒
 *               段 1 由 150 收缩到 100（触底）。
 * @note       C99；表头与模型全部释放，漏删即运行器判 [LEAK]。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XHeaderView.h"
#include "XHeaderView_Protected.h" /* setStretchViewportLength（K-64 视口宽复用）。 */
#include "XTableWidget.h"      /* [L5257] 列头带消费宿主表头缺省对齐（等价自绘）。 */
#include "XTableView.h"        /* XTableView_setColumnWidth / horizontalHeader。 */
#include "XEvent.h"            /* XMouseEvent / XPoint 构造（拖拽事件注入）。 */
#include "XEventType.h"        /* XEVENT_TYPE_MOUSE_BUTTON_PRESS/RELEASE/MOVE。 */
#include "XWindowEvent.h"       /* XPaintEvent_create（独立摆放 PaintEvent 注入）。 */
#include "XImage.h"             /* XWidget_grab 出图 + XImage_pixel 像素断言。 */
#include "XObject_Protected.h" /* XObject_event_base（事件注入路径）。 */
#include "XAbstractItemModel.h"/* 模型：headerData_2 / setHeaderData_2 供内容测算。 */
#include "XVarList.h"          /* XVarList_args_3（sectionResized 载荷读取）。 */
#include "XStyle.h"            /* [QSS ::section 别名锁] 样式挂/换（XWidget_setStyle）。 */
#include "XCommonStyle.h"      /* [QSS ::section 别名锁] 底层样式（像素基线对照帧）。 */
#include "XStyleSheetStyle.h"  /* [QSS ::section 别名锁] QSS 代理 + setStyleSheet。 */

/* ==================== 信号探针 ==================== */

static int    g_prHits;       /**< sectionResized 命中次数（resizeSections 池）。 */
static int    g_prLogical;     /**< sectionResized 的逻辑段号载荷。 */
static int    g_prOld;         /**< sectionResized 的旧宽载荷。 */
static int    g_prNew;         /**< sectionResized 的新宽载荷。 */
static int    g_geomHits;      /**< geometriesChanged 命中次数。 */

/** @brief sectionResized(logical,old,new) 槽。 */
static void xqp_sectionResized(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_prHits;
    if (!args) return;
    XVarList_args_3(args, int, logical, int, oldSz, int, newSz);
    g_prLogical = logical;
    g_prOld = oldSz;
    g_prNew = newSz;
}

/** @brief geometriesChanged() 槽。 */
static void xqp_geomSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_geomHits;
}

/** @brief 向表头直发一次鼠标事件（坐标=表头本地坐标）。 */
static void xqp_mouse(XHeaderView* header, XEventType type, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!header) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, XMouseButton_LeftButton, 0, pos);
    XObject_event_base((XObject*)header, (XEvent*)&me);
}

/* ==================== §B3 内容测算：无模型一律 -1（Qt count()==0） ==================== */

XQ_TEST(XHeaderViewPaint, sectionSizeHintNoModelReturnsMinusOne)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 3);
    XHeaderView_setDefaultSectionSize(hh, 88);
    /* 对齐 Qt 6.8 QHeaderView::sectionSizeHint（qheaderview.cpp:527-540）
     * + count()（:1006-1012、qheaderview_p.h:135）：段数由模型驱动，
     * 无模型 count()==0 ⇒ 任意段越界返回 -1；Qt 没有「无模型回落
     * defaultSectionSize」（本机 Qt 6.8.0 offscreen 探针：无模型
     * sectionSizeHint(0)==-1、defaultSectionSize()==100）。 */
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 0), -1);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 2), -1);
    /* 越界 ⇒ -1。 */
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 3), -1);
    /* 缺省段尺寸只是几何事实源，不再被 sectionSizeHint 消费。 */
    XQ_EQ_I64(XHeaderView_defaultSectionSize(hh), 88);
    XClassDelete((XClass*)hh);
}

XQ_TEST(XHeaderViewPaint, sectionSizeHintHiddenIsZero)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XQ_REQUIRE(hh != NULL && model != NULL);
    /* 隐藏段语义以「段存在」为前提（Qt 段数由模型驱动）；无模型时
     * sectionSizeHint 一律 -1（见上一条用例），故此处挂真模型。 */
    XAbstractItemModel_setDimension(model, 1, 3);
    XHeaderView_setCount(hh, 3);
    XHeaderView_setModel(hh, model);
    XHeaderView_hideSection(hh, 1);
    XQ_EQ_I64(XHeaderView_sectionSizeHint(hh, 1), 0);
    XHeaderView_setModel(hh, NULL);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/* ==================== §B3 内容测算：有模型走内容 ==================== */

XQ_TEST(XHeaderViewPaint, sectionSizeFromContentsHasModel)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model;
    XSize cjk;
    XSize ascii;
    XSize empty;
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 3);
    model = XAbstractItemModel_create();
    XQ_REQUIRE(model != NULL);
    XAbstractItemModel_setDimension(model, 1, 3);
    XAbstractItemModel_setHeaderData_2(model, 0, 0, "名称");
    XAbstractItemModel_setHeaderData_2(model, 1, 0, "M");
    /* 〔2026-12-11 第五波复核修复订正〕Qt 基类 headerData 的 DisplayRole
     * 在**未设置**时回 section+1（qabstractitemmodel.cpp:2697-2702），X 已
     * 按此补缺省 ⇒ 「不设文本」的段 2 会显示 "3" 而非空。要测纯 margin
     * 空段，必须**显式写入空串**（有效值不再走 section+1 回落）。 */
    XAbstractItemModel_setHeaderData_2(model, 2, 0, "");
    XHeaderView_setModel(hh, model);
    cjk = XHeaderView_sectionSizeFromContents_base(hh, 0);
    ascii = XHeaderView_sectionSizeFromContents_base(hh, 1);
    empty = XHeaderView_sectionSizeFromContents_base(hh, 2);
    /* ① 文本必须**真进入测算**：只画 margin 的空段宽（8px 级）必须严格小于
     *    有文本的段——这条锁掉「基类 m_text 未赋值 ⇒ textW 恒 0」的缺陷
     *    （XStyleOptionHeader::m_text 与 XStyleOption::m_text 是两个成员，
     *    样式侧只读基类那个，见 XHeaderView.c xhv_initSectionOption @note）。 */
    XQ_CHECK_MSG(cjk.width > empty.width,
                 "CJK 段宽必须大于空段（%d vs %d）", cjk.width, empty.width);
    XQ_CHECK_MSG(ascii.width > empty.width,
                 "ASCII 段宽必须大于空段（%d vs %d）", ascii.width, empty.width);
    /* ② CJK「名称」= 2 码点 × 2 单位；「M」= 1 单位 ⇒ CJK 更宽（按 UTF-8
     *    码点计权，不是旧「字节数×8」——旧口径下 6 字节会把 CJK 估成 48px、
     *    单字节 ASCII 估成 8px，比值 6:1；新口径约 4:1 且都随字体缩放）。 */
    XQ_CHECK_MSG(cjk.width > ascii.width,
                 "CJK 段宽应大于单字符 ASCII 段（%d vs %d）",
                 cjk.width, ascii.width);
    /* ③ 高度取字体度量（非 0）。 */
    XQ_CHECK(cjk.height > 0);
    /* ④ sectionSizeHint 走同一内容口径，且被钳到 >= minimumSectionSize。 */
    XQ_CHECK(XHeaderView_sectionSizeHint(hh, 0) >=
             XHeaderView_minimumSectionSize(hh));
    /* ⑤ 文本宽度变化必须**反映到测算值**（复核 2026-11-15「真断言」口径：
     *    只锁「有 vs 无」不够——文本内容变了测算值必须跟着变，否则测算
     *    与文本脱钩）。段 0 换更长文本后重测，宽必须严格变大。 */
    XAbstractItemModel_setHeaderData_2(model, 0, 0,
                                       "名称加长后更宽的表头文本");
    {
        XSize longer = XHeaderView_sectionSizeFromContents_base(hh, 0);
        XQ_CHECK_MSG(longer.width > cjk.width,
                     "文本加长后测算宽必须变大（%d vs %d）",
                     longer.width, cjk.width);
    }
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

/* ==================== §B3 自绘路径：独立摆放可见 ==================== */

/** @brief 统计矩形内 alpha 非零（已着色）的像素数。 */
static int xqp_opaqueCount(const XImage* img, int x0, int y0, int x1, int y1)
{
    int n = 0;
    int x;
    int y;
    int w;
    int h;
    if (!img) return -1;
    w = XImage_width(img);
    h = XImage_height(img);
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    for (y = y0; y < y1; ++y)
        for (x = x0; x < x1; ++x)
            if ((XImage_pixel(img, x, y) >> 24) != 0) ++n;
    return n;
}

/** @brief 统计两图逐像素不同的点数（尺寸取两图较小者，防越界）。 */
static int xqp_diffPixels(const XImage* a, const XImage* b)
{
    int n = 0;
    int x;
    int y;
    int w;
    int h;
    if (!a || !b) return -1;
    w = XImage_width(a);
    if (XImage_width(b) < w) w = XImage_width(b);
    h = XImage_height(a);
    if (XImage_height(b) < h) h = XImage_height(b);
    for (y = 0; y < h; ++y)
        for (x = 0; x < w; ++x)
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++n;
    return n;
}

XQ_TEST(XHeaderViewPaint, paintSectionActuallyDrawsUnderGrab)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XAbstractItemModel* model;
    XImage* shot;
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 200);
    XHeaderView_setSectionSize(hh, 3, 100);
    XWidget_setGeometry((XWidget*)hh, 0, 0, 550, 30);
    model = XAbstractItemModel_create();
    if (model) {
        XAbstractItemModel_setDimension(model, 1, 4);
        XAbstractItemModel_setHeaderData_2(model, 0, 0, "列一");
        XAbstractItemModel_setHeaderData_2(model, 1, 0, "列二");
        XAbstractItemModel_setHeaderData_2(model, 2, 0, "列三");
        XAbstractItemModel_setHeaderData_2(model, 3, 0, "列四");
        XHeaderView_setModel(hh, model);
    }
    /* **真驱动自绘**：XWidget_grab 路径 2（XWidget.c:14586-14592）对任何
     * 控件走 xwidget_renderSubtree ⇒ 离屏重定向 ⇒ XWidget_paintImage 返回
     * 重定向画布（XWidget.c:12569-12573）⇒ VXHeaderView_paintEvent 不会在
     * 「无后备存储」处早退（早期版本的用例直接注入 PAINT 事件即止步于此，
     * 属空壳验收——表头段文本一字不画也照样"通过"）。 */
    shot = XWidget_grab((XWidget*)hh);
    XQ_REQUIRE(shot != NULL);
    XQ_EQ_I64(XImage_width(shot), 550);
    XQ_EQ_I64(XImage_height(shot), 30);
    /* ① 段带必须**被画出来**：4 段合计 550×30 面积里，应有成片已着色像素
     *    （只画底色不画字也算；本断言锁"paintSection 真被执行"）。 */
    XQ_CHECK_MSG(xqp_opaqueCount(shot, 0, 0, 550, 30) > 550 * 30 / 2,
                 "段带未被绘制（着色像素 %d）",
                 xqp_opaqueCount(shot, 0, 0, 550, 30));
    /* ② 段 0 与段 1 之间应有分隔线差异：分隔线画在段矩形右缘
     *    x+w-1 = 99（xcs_drawHeaderSection / 自绘回落两路同口径），
     *    故取分隔列 99 与其左侧底色列 98 对比（98/100 两列都是
     *    Button 底色，跨线采样采不到线——复核 2026-11-15）。 */
    {
        uint32_t lhs = XImage_pixel(shot, 98, 15);
        uint32_t rhs = XImage_pixel(shot, 99, 15);
        XQ_CHECK_MSG(lhs != rhs,
                     "段 0/1 交界处无分隔线差异（%08x vs %08x）", lhs, rhs);
    }
    /* ②′ 段文本必须**真上屏**（复核 2026-11-15 假绿订正——上一版只锁
     *    「底色画了」：把 xhv_initSectionOption 的基类 m_text 写入注释掉
     *    精确复现「base/derived 文本字段分置」缺陷后，本用例 4 项断言
     *    全数通过、实测字一个没画（2026-11-15 缺陷注入实验）。现补孪生
     *    对比：同 count/同段宽/同几何、**无模型**（无文本）的孪生表头
     *    grab 一张，与主图逐像素对比——底色/分隔线两图同源，唯一差异
     *    来源就是段文本 ⇒ 差异像素必须 > 0。锁样式侧
     *    xcs_drawHeaderLabel 只读 XStyleOption::m_text 基类字段
     *    （XCommonStyle.c:3092）的读取链。 */
    {
        XHeaderView* bare = XHeaderView_create(NULL, 0, 0);
        XImage* bareShot;
        int diffs;
        XQ_REQUIRE(bare != NULL);
        XHeaderView_setCount(bare, 4);
        XHeaderView_setSectionSize(bare, 0, 100);
        XHeaderView_setSectionSize(bare, 1, 150);
        XHeaderView_setSectionSize(bare, 2, 200);
        XHeaderView_setSectionSize(bare, 3, 100);
        XWidget_setGeometry((XWidget*)bare, 0, 0, 550, 30);
        bareShot = XWidget_grab((XWidget*)bare);
        XQ_REQUIRE(bareShot != NULL);
        diffs = xqp_diffPixels(shot, bareShot);
        XQ_CHECK_MSG(diffs > 0,
                     "段文本未上屏：有文本/无文本孪生图零差异（%d 像素）",
                     diffs);
        XClassDelete((XClass*)bareShot);
        XClassDelete((XClass*)bare);
    }
    XClassDelete((XClass*)shot);
    /* ③ 附加：直接注入 PAINT 事件也必须不崩（无后备存储时早退，不算验收
     *    主证，但锁住"事件进来不越界"）。 */
    {
        XRegion reg;
        XRect full;
        XEvent* pe;
        XRect_init(&full, 0, 0, 550, 30);
        XRegion_init(&reg);
        XRegion_addRect(&reg, &full);
        pe = (XEvent*)XPaintEvent_create(XEVENT_TYPE_PAINT, &reg);
        if (pe) {
            XObject_event_base((XObject*)hh, pe);
            XClassDelete((XClass*)pe);
        }
        /* 局部 region 的矩形数组是堆分配，用毕必须 XRegion_deinit
         * （普通函数、非 XClass 虚入口；漏拆即复核遍 +64，运行器判 [LEAK]）。 */
        XRegion_deinit(&reg);
    }
    XClassDelete((XClass*)hh);
    if (model) XClassDelete((XClass*)model);
}

/* ==================== [QSS `::section` 别名] 独立表头命中 ====================
 * 矩阵 L5140「选择器名」残差在独立表头一侧的闭合锁（2026-12-12）：
 *  - Qt 用户写 `QHeaderView::section`；本库独立表头控件是 XHeaderView，
 *    其 paintSection 只发单趟 CE_Header（XHeaderView.c
 *    VXHeaderView_paintSection 实读）；
 *  - Qt 的 QCommonStyle CE_Header 经 proxy() 分派为 CE_HeaderSection +
 *    CE_HeaderLabel 两趟（qcommonstyle.cpp:2192-2208），QSS 代理由此才
 *    能看到 `::section`；X 的 QSS 代理（XStyleSheetStyle.c
 *    VXStyleSheetStyle_drawControl）按同一代理语义在 CE_Header 上补两趟
 *    ⇒ 独立表头从此吃得到 `::section`；
 *  - 元素名按受限别名表放行 `QHeaderView`→XHeaderView（只对 `::section`
 *    查询生效，控件级规则不扩面；见 xsss_headerSectionAlias）。
 *
 *  锁三条：① `XHeaderView::section { background: … }` 命中段带（元素名
 *  走**精确类名**、别名不介入——X 名称路径不回归；段带命中由本轮
 *  CE_Header 补两趟通道开启，改前单趟 CE_Header 吃不到）；②
 *  `QHeaderView::section { 同声明 }` 与 ① 出图**逐像素一致**（命中
 *  一致）；③ 两条规则相对无 QSS 对照帧确有像素变化（规则真上屏，非
 *  空壳）。 */
#if XSTYLE_ON
/** @brief 区间内等于指定 ARGB 的像素数（段带规则底色取证）。 */
static int xqp_countColor(const XImage* img, int x0, int y0, int x1, int y1,
                          uint32_t color)
{
    int n = 0;
    int x;
    int y;
    int w;
    int h;
    if (!img) return 0;
    w = XImage_width(img);
    h = XImage_height(img);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    for (y = y0; y < y1; ++y)
        for (x = x0; x < x1; ++x)
            if (XImage_pixel(img, x, y) == color) ++n;
    return n;
}

XQ_TEST(XHeaderViewPaint, qHeaderViewSectionAliasPaintsBand)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XCommonStyle* base;
    XStyleSheetStyle* qss;
    XImage* plainImg;
    XImage* xShot;
    XImage* qShot;
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 200);
    XHeaderView_setSectionSize(hh, 3, 100);
    XWidget_setGeometry((XWidget*)hh, 0, 0, 550, 30);
    base = XCommonStyle_create();
    qss = XStyleSheetStyle_create();
    XQ_REQUIRE(base != NULL && qss != NULL);
    /* 底层样式借用（setSourceStyle 不取得所有权 ⇒ 自己释放）。 */
    XStyleSheetStyle_setSourceStyle(qss, (XStyle*)base);

    /* 对照帧：普通底样式（无 QSS）。 */
    XWidget_setStyle((XWidget*)hh, (XStyle*)base);
    plainImg = XWidget_grab((XWidget*)hh);
    XQ_REQUIRE(plainImg != NULL);
    XWidget_setStyle((XWidget*)hh, (XStyle*)qss);

    /* ① 既有 X 类名路径：`XHeaderView::section` 命中段带。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "XHeaderView::section { background: #00FF00; }\n"));
    xShot = XWidget_grab((XWidget*)hh);
    XQ_REQUIRE(xShot != NULL);
    XQ_CHECK_MSG(xqp_countColor(xShot, 0, 0, 550, 30, 0xFF00FF00u) > 0,
                 "独立表头未命中 XHeaderView::section（既有路径回归）");
    XQ_CHECK_MSG(xqp_diffPixels(plainImg, xShot) > 0,
                 "::section 规则未改变独立表头像素（段带未上规则底色）");

    /* ② Qt 选择器名：同一控件、同一声明 ⇒ 与 ① 逐像素一致。 */
    XQ_REQUIRE(XStyleSheetStyle_setStyleSheet(
        qss, "QHeaderView::section { background: #00FF00; }\n"));
    qShot = XWidget_grab((XWidget*)hh);
    XQ_REQUIRE(qShot != NULL);
    XQ_CHECK_MSG(xqp_countColor(qShot, 0, 0, 550, 30, 0xFF00FF00u) > 0,
                 "独立表头未命中 QHeaderView::section（受限别名未闭合）");
    XQ_EQ_I64(xqp_diffPixels(xShot, qShot), 0);

    XClassDelete((XClass*)qShot);
    XClassDelete((XClass*)xShot);
    XClassDelete((XClass*)plainImg);
    XWidget_setStyle((XWidget*)hh, NULL);
    XClassDelete((XClass*)qss);
    XClassDelete((XClass*)base);
    XClassDelete((XClass*)hh);
}
#endif /* XSTYLE_ON */

/* ==================== [L5257 2026-11-30] defaultAlignment 绘制消费 ====================
 * 对齐依据（Qt 6.8.3 实证，/home/xinyue/Qt-src/6.8.3）：
 *  - QHeaderViewPrivate::setDefaultValues 缺省对齐按方向取值
 *    （qheaderview_p.h:151-153）：水平=AlignCenter、垂直=Left|VCenter；
 *  - QHeaderView::initStyleOption 把对齐下发进样式选项
 *    （qheaderview.cpp:2887-2891）：opt.textAlignment = 模型
 *    TextAlignmentRole 有效 ? 模型值 : d->defaultAlignment；
 *  - QCommonStyle CE_HeaderLabel 用 drawItemText 按 textAlignment 排版
 *    （qcommonstyle.cpp:1699）⇒ 对齐位真实改变文本起笔位置；
 *  - QStyleSheetStyle CE_HeaderLabel 转发底层样式（qstylesheetstyle.cpp:
 *    4122-4152）⇒ 消费永远落在文本排版这一层。
 * 本组锁的是「绘制真消费」：改 defaultAlignment 后 grab 出图必须变
 * （对标 paintSectionActuallyDrawsUnderGrab 的孪生图对比法），并按
 * HeaderMargin=4（XCommonStyle.c:4432）给出贴左/贴右的几何阈值。 */

/** @brief 两图在矩形 [x0,x1)×[y0,y1) 内差异像素的最小 x（无差异 -1）。 */
static int xqp_diffMinXInRect(const XImage* a, const XImage* b, int x0, int x1,
                              int y0, int y1)
{
    int n = -1;
    int x;
    int y;
    int w;
    int h;
    if (!a || !b) return -1;
    w = XImage_width(a);
    if (XImage_width(b) < w) w = XImage_width(b);
    h = XImage_height(a);
    if (XImage_height(b) < h) h = XImage_height(b);
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    for (y = y0; y < y1; ++y)
        for (x = x0; x < x1; ++x)
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y) &&
                (n < 0 || x < n))
                n = x;
    return n;
}

/** @brief 两图在列区间 [x0,x1) 内差异像素的最小 x（无差异返回 -1）。 */
static int xqp_diffMinXInRange(const XImage* a, const XImage* b, int x0, int x1)
{
    return xqp_diffMinXInRect(a, b, x0, x1, 0, (1 << 30) / 2);
}

/** @brief 两图在列区间 [x0,x1) 内差异像素的右缘（最大 x+1；无差异 -1）。 */
static int xqp_diffMaxXInRange(const XImage* a, const XImage* b, int x0, int x1)
{
    int n = -1;
    int x;
    int y;
    int w;
    int h;
    if (!a || !b) return -1;
    w = XImage_width(a);
    if (XImage_width(b) < w) w = XImage_width(b);
    h = XImage_height(a);
    if (XImage_height(b) < h) h = XImage_height(b);
    if (x1 > w) x1 = w;
    for (y = 0; y < h; ++y)
        for (x = x0; x < x1; ++x)
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y) && x + 1 > n)
                n = x + 1;
    return n;
}

/** @brief 两图在列区间 [x0,x1) 内差异像素的最小 y（无差异返回 -1）。 */
static int xqp_diffMinYInRange(const XImage* a, const XImage* b, int x0, int x1)
{
    int n = -1;
    int x;
    int y;
    int w;
    int h;
    if (!a || !b) return -1;
    w = XImage_width(a);
    if (XImage_width(b) < w) w = XImage_width(b);
    h = XImage_height(a);
    if (XImage_height(b) < h) h = XImage_height(b);
    if (x1 > w) x1 = w;
    for (y = 0; y < h; ++y)
        for (x = x0; x < x1; ++x)
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) return y;
    return n;
}

XQ_TEST(XHeaderViewPaint, defaultAlignmentDrivesSectionTextLayout)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XHeaderView* bare;
    XAbstractItemModel* model;
    XImage* bareShot;
    XImage* shotCenter;
    XImage* shotLeft;
    XImage* shotRight;
    XImage* shotTop;
    XImage* shotBack;
    int centerMinX;
    int leftMinX;
    int rightMinX;
    int rightMaxX;
    int vcenterMinY;
    int topMinY;
    int diff;
    XQ_REQUIRE(hh != NULL);
    /* 段 0 宽 100 / 总高 40：居中与顶对齐的垂直落差放大到可判读
     * （labelRect 高 = 40 − HeaderMargin×2 = 32，垂直居中起笔 ≈ 4 +
     * (32 − textH)/2，顶对齐起笔 = 4）。 */
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 200);
    XHeaderView_setSectionSize(hh, 3, 100);
    XWidget_setGeometry((XWidget*)hh, 0, 0, 550, 40);
    model = XAbstractItemModel_create();
    XQ_REQUIRE(model != NULL);
    XAbstractItemModel_setDimension(model, 1, 4);
    XAbstractItemModel_setHeaderData_2(model, 0, 0, "列一");
    XAbstractItemModel_setHeaderData_2(model, 1, 0, "列二");
    XAbstractItemModel_setHeaderData_2(model, 2, 0, "列三");
    XAbstractItemModel_setHeaderData_2(model, 3, 0, "列四");
    XHeaderView_setModel(hh, model);
    /* 无文本孪生（同几何/同段宽/无模型）：与主图逐像素差异 = 段文本
     * 字形本身（同 paintSectionActuallyDrawsUnderGrab ②′ 口径）。 */
    bare = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(bare != NULL);
    XHeaderView_setCount(bare, 4);
    XHeaderView_setSectionSize(bare, 0, 100);
    XHeaderView_setSectionSize(bare, 1, 150);
    XHeaderView_setSectionSize(bare, 2, 200);
    XHeaderView_setSectionSize(bare, 3, 100);
    XWidget_setGeometry((XWidget*)bare, 0, 0, 550, 40);
    bareShot = XWidget_grab((XWidget*)bare);
    XQ_REQUIRE(bareShot != NULL);

    /* ① 缺省（水平头=AlignCenter，XHeaderView.c init 对标
     *    qheaderview_p.h:151-153）：段 0 文本起笔在右半。 */
    shotCenter = XWidget_grab((XWidget*)hh);
    XQ_REQUIRE(shotCenter != NULL);
    centerMinX = xqp_diffMinXInRange(shotCenter, bareShot, 0, 99);
    XQ_CHECK_MSG(centerMinX > 20,
                 "缺省居中：段 0 文本起笔应在右半（minX=%d）", centerMinX);

    /* ② Left|VCenter：文本移到左缘（HeaderMargin=4 ⇒ 起笔 ≤12）。
     *    未消费 defaultAlignment 时出图与居中完全相同 ⇒ 两条同时红。 */
    XHeaderView_setDefaultAlignment(hh, (int)XAlignment_Left |
                                        (int)XAlignment_VCenter);
    shotLeft = XWidget_grab((XWidget*)hh);
    XQ_REQUIRE(shotLeft != NULL);
    diff = xqp_diffPixels(shotCenter, shotLeft);
    XQ_CHECK_MSG(diff > 0,
                 "Left 对齐未改变段文本排版（0 像素差异）⇒ "
                 "defaultAlignment 绘制零消费");
    leftMinX = xqp_diffMinXInRange(shotLeft, bareShot, 0, 99);
    XQ_CHECK_MSG(leftMinX >= 0 && leftMinX < centerMinX,
                 "左对齐起笔必须比居中更靠左（%d vs %d）", leftMinX,
                 centerMinX);
    XQ_CHECK_MSG(leftMinX <= 12,
                 "左对齐起笔应贴段左缘（HeaderMargin=4，minX=%d）", leftMinX);

    /* ③ Right|VCenter：文本贴右缘（段宽 100 − HeaderMargin ⇒ 右缘 ≈96）。 */
    XHeaderView_setDefaultAlignment(hh, (int)XAlignment_Right |
                                        (int)XAlignment_VCenter);
    shotRight = XWidget_grab((XWidget*)hh);
    XQ_REQUIRE(shotRight != NULL);
    rightMinX = xqp_diffMinXInRange(shotRight, bareShot, 0, 99);
    rightMaxX = xqp_diffMaxXInRange(shotRight, bareShot, 0, 99);
    XQ_CHECK_MSG(rightMinX > centerMinX,
                 "右对齐起笔必须比居中更靠右（%d vs %d）", rightMinX,
                 centerMinX);
    XQ_CHECK_MSG(rightMaxX >= 88,
                 "右对齐文本应贴段右缘（≈96，maxX=%d）", rightMaxX);

    /* ④ Top：垂直位消费——顶对齐起笔必须比垂直居中更靠上。 */
    XHeaderView_setDefaultAlignment(hh, (int)XAlignment_Left |
                                        (int)XAlignment_Top);
    shotTop = XWidget_grab((XWidget*)hh);
    XQ_REQUIRE(shotTop != NULL);
    vcenterMinY = xqp_diffMinYInRange(shotLeft, bareShot, 0, 99);
    topMinY = xqp_diffMinYInRange(shotTop, bareShot, 0, 99);
    XQ_CHECK_MSG(vcenterMinY >= 0 && topMinY >= 0 && topMinY < vcenterMinY,
                 "顶对齐文本必须比垂直居中更靠上（%d vs %d）", topMinY,
                 vcenterMinY);

    /* ⑤ setter 回 Center 后与最初缺省图逐像素一致（同值往返不变，
     *    对标 Qt setDefaultAlignment 的 update 语义：状态真变才重绘）。 */
    XHeaderView_setDefaultAlignment(hh, (int)XAlignment_Center);
    shotBack = XWidget_grab((XWidget*)hh);
    XQ_REQUIRE(shotBack != NULL);
    diff = xqp_diffPixels(shotCenter, shotBack);
    XQ_CHECK_MSG(diff == 0,
                 "复位缺省对齐后应回到原排版（%d 像素差异）", diff);

    XClassDelete((XClass*)shotCenter);
    XClassDelete((XClass*)shotLeft);
    XClassDelete((XClass*)shotRight);
    XClassDelete((XClass*)shotTop);
    XClassDelete((XClass*)shotBack);
    XClassDelete((XClass*)bareShot);
    XClassDelete((XClass*)bare);
    XClassDelete((XClass*)hh);
    XClassDelete((XClass*)model);
}

XQ_TEST(XHeaderViewPaint, verticalHeaderDefaultAlignmentPaintsLeft)
{
    XHeaderView* vh = XHeaderView_create(NULL, 0, 1);
    XHeaderView* bare;
    XAbstractItemModel* model;
    XImage* bareShot;
    XImage* shotDefault;
    XImage* shotCenter;
    XImage* shotBack;
    int leftMinX;
    int centerMinX;
    int diff;
    XQ_REQUIRE(vh != NULL);
    /* 垂直头：3 段（每段高 30，缺省口径），视图加宽到 80 让 Left 与
     * Center 的水平落差可判读（labelRect 宽 = 80 − HeaderMargin×2 = 72）。 */
    XHeaderView_setCount(vh, 3);
    XWidget_setGeometry((XWidget*)vh, 0, 0, 80, 90);
    model = XAbstractItemModel_create();
    XQ_REQUIRE(model != NULL);
    XAbstractItemModel_setDimension(model, 3, 1);
    XAbstractItemModel_setHeaderData_2(model, 0, 1, "行一");
    XAbstractItemModel_setHeaderData_2(model, 1, 1, "行二");
    XAbstractItemModel_setHeaderData_2(model, 2, 1, "行三");
    XHeaderView_setModel(vh, model);
    bare = XHeaderView_create(NULL, 0, 1);
    XQ_REQUIRE(bare != NULL);
    XHeaderView_setCount(bare, 3);
    XWidget_setGeometry((XWidget*)bare, 0, 0, 80, 90);
    bareShot = XWidget_grab((XWidget*)bare);
    XQ_REQUIRE(bareShot != NULL);

    /* ① 垂直头缺省 = Left|VCenter（qheaderview_p.h:151-153）⇒ 文本贴左。
     *    旧绘制路径硬编码居中 ⇒ 缺省值完全不体现 ⇒ 本断言红。 */
    shotDefault = XWidget_grab((XWidget*)vh);
    XQ_REQUIRE(shotDefault != NULL);
    leftMinX = xqp_diffMinXInRange(shotDefault, bareShot, 0, 79);
    XQ_CHECK_MSG(leftMinX >= 0 && leftMinX <= 12,
                 "垂直头缺省左对齐：文本起笔应贴左（minX=%d）", leftMinX);

    /* ② 改 Center：文本明显右移（消费 defaultAlignment 的正证）。 */
    XHeaderView_setDefaultAlignment(vh, (int)XAlignment_Center);
    shotCenter = XWidget_grab((XWidget*)vh);
    XQ_REQUIRE(shotCenter != NULL);
    diff = xqp_diffPixels(shotDefault, shotCenter);
    XQ_CHECK_MSG(diff > 0,
                 "垂直头改 Center 未改变排版（0 像素差异）⇒ 零消费");
    centerMinX = xqp_diffMinXInRange(shotCenter, bareShot, 0, 79);
    XQ_CHECK_MSG(centerMinX > leftMinX + 8,
                 "居中起笔必须明显比贴左靠右（%d vs %d）", centerMinX,
                 leftMinX);

    /* ③ 改回缺省：与最初出图一致（往返不变）。 */
    XHeaderView_setDefaultAlignment(vh, (int)XAlignment_Left |
                                        (int)XAlignment_VCenter);
    shotBack = XWidget_grab((XWidget*)vh);
    XQ_REQUIRE(shotBack != NULL);
    diff = xqp_diffPixels(shotDefault, shotBack);
    XQ_CHECK_MSG(diff == 0,
                 "垂直头改回缺省后应回到原排版（%d 像素差异）", diff);

    XClassDelete((XClass*)shotDefault);
    XClassDelete((XClass*)shotCenter);
    XClassDelete((XClass*)shotBack);
    XClassDelete((XClass*)bareShot);
    XClassDelete((XClass*)bare);
    XClassDelete((XClass*)vh);
    XClassDelete((XClass*)model);
}

/* ==================== [L5257] XTableWidget 列头带消费宿主表头缺省对齐 ====================
 * XTableWidget 的列头带是 paintSection 的**等价自绘**（不走 XHeaderView
 * 控件 paintEvent，直调 CE_HeaderSection + CE_HeaderLabel，
 * XTableWidget.c）——Qt 的 QTableView 列头段全部由子 QHeaderView::
 * paintSection 绘制（读 d->defaultAlignment，qheaderview.cpp:2887-2982）
 * ⇒ 带文本对齐必须取宿主表头的 defaultAlignment，否则 setter 对应用
 * 主表格视觉无效。 */

XQ_TEST(XHeaderViewPaint, tableBandConsumesDefaultAlignment)
{
    static const char* labels[4] = { "列一", "", "", "" };
    XTableWidget* tw = XTableWidget_create(NULL, 0);
    XTableWidget* bare;
    XHeaderView* hh;
    XImage* bareShot;
    XImage* shotCenter;
    XImage* shotLeft;
    XImage* shotBack;
    int centerMinX;
    int leftMinX;
    int diff;
    XQ_REQUIRE(tw != NULL);
    XTableWidget_setColumnCount(tw, 4);
    XTableView_setColumnWidth(&tw->m_base, 0, 100);
    XTableWidget_setHorizontalHeaderLabels(tw, labels, 4);
    XWidget_resize((XWidget*)tw, 400, 120);
    hh = XTableView_horizontalHeader(&tw->m_base);
    XQ_REQUIRE(hh != NULL);
    /* 无标签孪生表（同列数/同列宽/同几何）：两图差异 = 列头带文本。 */
    bare = XTableWidget_create(NULL, 0);
    XQ_REQUIRE(bare != NULL);
    XTableWidget_setColumnCount(bare, 4);
    XTableView_setColumnWidth(&bare->m_base, 0, 100);
    XWidget_resize((XWidget*)bare, 400, 120);
    bareShot = XWidget_grab((XWidget*)bare);
    XQ_REQUIRE(bareShot != NULL);

    /* ① 缺省（表头缺省 Center，qheaderview_p.h:152）：列 0 文本起笔在
     *    右半。扫描限列头带（y<30，缺省带高 ~22）。 */
    shotCenter = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shotCenter != NULL);
    centerMinX = xqp_diffMinXInRect(shotCenter, bareShot, 0, 99, 0, 30);
    XQ_CHECK_MSG(centerMinX > 20,
                 "列头带缺省居中：列 0 文本起笔应在右半（minX=%d）",
                 centerMinX);

    /* ② 改宿主表头 defaultAlignment=Left：带文本必须明显左移。
     *    @note 表左侧有行头带（列区起点非 0，实测 ~40px）⇒ 不用「贴列
     *    左缘 ≤12」的绝对阈值，改用相对位移：红态（零消费）位移=0，
     *    绿态（真消费）位移 ≥ 文本宽的一半量级。 */
    XHeaderView_setDefaultAlignment(hh, (int)XAlignment_Left |
                                        (int)XAlignment_VCenter);
    shotLeft = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shotLeft != NULL);
    diff = xqp_diffPixels(shotCenter, shotLeft);
    XQ_CHECK_MSG(diff > 0,
                 "改宿主表头对齐未改变列头带排版（0 像素差异）⇒ 带零消费");
    leftMinX = xqp_diffMinXInRect(shotLeft, bareShot, 0, 99, 0, 30);
    XQ_CHECK_MSG(leftMinX >= 0 && leftMinX < centerMinX,
                 "列头带左对齐起笔必须比居中靠左（%d vs %d）", leftMinX,
                 centerMinX);
    XQ_CHECK_MSG(centerMinX - leftMinX >= 15,
                 "左对齐位移必须显著（红态=0）：≥15px（实测 %d）",
                 centerMinX - leftMinX);

    /* ③ 改回缺省：与最初出图一致（往返不变）。 */
    XHeaderView_setDefaultAlignment(hh, (int)XAlignment_Center);
    shotBack = XWidget_grab((XWidget*)tw);
    XQ_REQUIRE(shotBack != NULL);
    diff = xqp_diffPixels(shotCenter, shotBack);
    XQ_CHECK_MSG(diff == 0,
                 "列头带改回缺省后应回到原排版（%d 像素差异）", diff);

    XClassDelete((XClass*)shotCenter);
    XClassDelete((XClass*)shotLeft);
    XClassDelete((XClass*)shotBack);
    XClassDelete((XClass*)bareShot);
    XClassDelete((XClass*)bare);
    XClassDelete((XClass*)tw);
}

/* ==================== K-64 offset 联动 ==================== */

XQ_TEST(XHeaderViewPaint, sectionViewportPositionMinusOffset)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 3);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 200);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 0), 0);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 1), 100);
    XQ_EQ_I64(XHeaderView_sectionPosition(hh, 2), 250);
    /* offset==0 时视口坐标与段坐标恒等（旧口径）。 */
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 0), 0);
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 2), 250);
    /* 设 offset=60 ⇒ 视口坐标 = position − offset。 */
    XHeaderView_setOffset(hh, 60);
    XQ_EQ_I64(XHeaderView_offset(hh), 60);
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 0), -60);
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 2), 190);
    XClassDelete((XClass*)hh);
}

XQ_TEST(XHeaderViewPaint, offsetToLastSectionUsesViewportWidth)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 200);
    XHeaderView_setSectionSize(hh, 3, 100);
    /* 未推送视口宽：视口宽按 0 参与 ⇒ offset 退化为 length（550）。 */
    XHeaderView_setOffsetToLastSection(hh);
    XQ_EQ_I64(XHeaderView_offset(hh), 550);
    /* 推送视口宽 300：offset = length − 视口宽 = 250（Qt 6.8 原文
     * qheaderview.cpp:446-452 `position = length() - viewportSize`，
     * 无末段加项、可为负）。 */
    XHeaderView_setStretchViewportLength(hh, 300);
    XHeaderView_setOffsetToLastSection(hh);
    XQ_EQ_I64(XHeaderView_offset(hh), 250);
    XQ_EQ_I64(XHeaderView_sectionViewportPosition(hh, 3),
              XHeaderView_sectionPosition(hh, 3) - 250);
    XClassDelete((XClass*)hh);
}

XQ_TEST(XHeaderViewPaint, visualIndexAtAddsOffset)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 3);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 100);
    XHeaderView_setSectionSize(hh, 2, 100);
    /* 无 offset：位置 150 命中视觉序 1。 */
    XQ_EQ_I64(XHeaderView_visualIndexAt(hh, 150), 1);
    /* 设 offset=50：position+offset = 200 ⇒ 视觉序 2。 */
    XHeaderView_setOffset(hh, 50);
    XQ_EQ_I64(XHeaderView_visualIndexAt(hh, 150), 2);
    XQ_EQ_I64(XHeaderView_visualIndexAt(hh, 250), -1); /* >length ⇒ -1。 */
    XClassDelete((XClass*)hh);
}

/* ==================== K-74 级联收缩 ==================== */

XQ_TEST(XHeaderViewPaint, cascadingResizeShrinksNeighbors)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 200);
    XHeaderView_setSectionSize(hh, 3, 100);
    XHeaderView_setMinimumSectionSize(hh, 40);
    XHeaderView_setSectionResizeModeAt(hh, 0, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 1, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 2, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 3, XHeaderViewResizeMode_Interactive);
    XHeaderView_setCascadingSectionResizes(hh, true);
    XQ_CHECK(XHeaderView_cascadingSectionResizes(hh));
    /* 拖拽段 0 手柄由 100 拉到 150（+50）⇒ 段 1 由 150 收缩到 100（触底不
     * 再压，delta 余 0）；关闭级联时只会改段 0、段 1 不动。 */
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 100, 0); /* 段 0 尾线命中。 */
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_MOVE, 150, 0);          /* 拉 +50。 */
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 150, 0);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 150);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 100);
    XClassDelete((XClass*)hh);
}

XQ_TEST(XHeaderViewPaint, nonCascadingResizeKeepsNeighbor)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 200);
    XHeaderView_setSectionSize(hh, 3, 100);
    XHeaderView_setSectionResizeModeAt(hh, 0, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 1, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 2, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 3, XHeaderViewResizeMode_Interactive);
    XHeaderView_setCascadingSectionResizes(hh, false);
    XQ_CHECK(!XHeaderView_cascadingSectionResizes(hh));
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 100, 0);
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_MOVE, 150, 0);
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 150, 0);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 150);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 150); /* 邻居不动（旧口径）。 */
    XClassDelete((XClass*)hh);
}

/* ==================== K-74 级联钳制口径（2026-12-10 对齐 Qt） ====================
 * Qt 6.8.3 依据（qheaderview.cpp）：
 *  - cascadingResize（:3737-3845）全函数**无 maximumSectionSize 引用**：
 *    本段目标只有 qMax(newSize, minimumSize) 下限（:3768-3772/:3820）；
 *    归还目标 = currentSectionSize ± delta **不钳快照原宽**——「到量移除」
 *    被显式写成 `&& false` 死代码（:3761-3762/:3819-3822）⇒ 归还可越过
 *    原宽、段一直留在快照表里。
 *  - mouseMoveEvent 级联分支（:2569-2573）把**原始**目标
 *    headerSectionSize+delta 直接交给 cascadingResize，调用点零钳制；
 *    qBound(min, originalSize+delta, max) 只在**非级联**分支（:2575）。
 *  - resizeSectionItem（:3900-3906）直写 sectionItems + 发
 *    sectionResized，无二次钳制。
 *  - clearCascadingSections 在每次 mousePress 收尾（:2543）⇒ 快照不跨
 *    手势：归还类用例必须**同一手势内多拍 MOVE** 完成。 */

XQ_TEST(XHeaderViewPaint, cascadeRestoreOvershootsSnapshot)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 200);
    XHeaderView_setSectionSize(hh, 3, 100);
    XHeaderView_setMinimumSectionSize(hh, 40);
    XHeaderView_setSectionResizeModeAt(hh, 0, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 1, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 2, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 3, XHeaderViewResizeMode_Interactive);
    XHeaderView_setCascadingSectionResizes(hh, true);
    /* 同一手势两拍：先拉大段 0（+100）⇒ 段 1 被级联收缩 150→50 并记
     * 快照 150；再向左拖 130（目标 70）⇒ 归还目标 = 50+130 = 180，
     * **越过快照原宽 150**（Qt 不钳 orig；旧行为钳到 150 ⇒ 断言杀）。 */
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 100, 0);
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_MOVE, 200, 0); /* 段0→200，段1→50(快照150)。 */
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_MOVE, 70, 0);  /* delta=-130：归还 180。 */
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 70, 0);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 70);  /* 自身落下限无关钳。 */
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 180); /* 越过快照 150（旧=150 ⇒ 杀）。 */
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 200); /* 后段未被波及。 */
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 100);
    XClassDelete((XClass*)hh);
}

XQ_TEST(XHeaderViewPaint, cascadeRestoreBelowSnapshotLandsAtDelta)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 200);
    XHeaderView_setSectionSize(hh, 3, 100);
    XHeaderView_setMinimumSectionSize(hh, 40);
    XHeaderView_setSectionResizeModeAt(hh, 0, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 1, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 2, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 3, XHeaderViewResizeMode_Interactive);
    XHeaderView_setCascadingSectionResizes(hh, true);
    /* 对照组（钳不生效区间）：归还目标 = 70+30 = 100 < 快照 150 ⇒ 与
     * 快照原宽无关、恰好落在 current+delta（防「删钳误删归还」）。 */
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 100, 0);
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_MOVE, 180, 0); /* 段0→180，段1→70(快照150)。 */
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_MOVE, 150, 0); /* delta=-30：归还 100。 */
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 150, 0);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 150);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 100);
    XClassDelete((XClass*)hh);
}

XQ_TEST(XHeaderViewPaint, cascadeSelfTargetIgnoresMaximumSectionSize)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    /* 上限必须先落（setter 会把既有段宽钳到新上限），再设超出上限的
     * 段宽——与 Qt resizeSection 不同，setSectionSize 直写无钳。 */
    XHeaderView_setMinimumSectionSize(hh, 40);
    XHeaderView_setMaximumSectionSize(hh, 120);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 200);
    XHeaderView_setSectionSize(hh, 3, 100);
    XHeaderView_setSectionResizeModeAt(hh, 0, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 1, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 2, XHeaderViewResizeMode_Interactive);
    XHeaderView_setSectionResizeModeAt(hh, 3, XHeaderViewResizeMode_Interactive);
    XHeaderView_setCascadingSectionResizes(hh, true);
    /* 拖段 0 由 100 到 200（目标越过 maximumSectionSize=120）⇒ 级联本段
     * 无 max 钳：段 0 落 200、段 1 吸走全部 delta（150→50）。旧行为把
     * 目标钳到 120（段0=120、段1=130）⇒ 断言杀。 */
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 100, 0);
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_MOVE, 200, 0);
    xqp_mouse(hh, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 200, 0);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 200); /* 无 max 钳（旧=120 ⇒ 杀）。 */
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 50);  /* delta 全额级联（旧=130）。 */
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 200);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 100);
    XClassDelete((XClass*)hh);
}

/* ==================== 批量池余数分摊 + 逐段 sectionResized ==================== */

XQ_TEST(XHeaderViewPaint, resizeSectionsPoolRemainderAndPerSectionSignal)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XObject* obj;
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 200);
    XHeaderView_setSectionSize(hh, 3, 100);
    /* 探针**先**连（setSectionResizeMode 内部即调度 resizeSections，
     * 那才是本用例要观测的切模式重排）；计数器在连接后清零。 */
    obj = (XObject*)hh;
    XObject_connect(obj, XSignal(XHeaderView_sectionResized_signal), NULL,
                    xqp_sectionResized, XConnectionType_Direct);
    XObject_connect(obj, XSignal(XHeaderView_geometriesChanged_signal), NULL,
                    xqp_geomSlot, XConnectionType_Direct);
    g_prHits = 0; g_geomHits = 0;
    XHeaderView_setSectionResizeMode(hh, XHeaderViewResizeMode_Stretch);
    /* 可见 4 段共 550 ⇒ 各 137、余数 2 前置给视觉序首两段：
     * 138/138/137/137（Qt :3592-3594 + :3624-3626）。 */
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 138);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 138);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 137);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 137);
    /* 池应用逐段发 sectionResized（切模式后视图侧 m_colWidths 即时镜像，
     * 对标 Qt :3642-3643 的逐段发射）；几何真变只补发一次
     * geometriesChanged（AGENTS 重绘纪律：不做逐段信号风暴）。 */
    XQ_CHECK(g_prHits == 4);
    XQ_CHECK(g_geomHits == 1);
    XClassDelete((XClass*)hh);
}

XQ_TEST(XHeaderViewPaint, resizeSectionsPoolNoChangeNoSignal)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XObject* obj;
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 2);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 100);
    /* setSectionResizeMode 内部已跑过一轮池分配：2 段共 200 ⇒ 各 100 无变化。 */
    XHeaderView_setSectionResizeMode(hh, XHeaderViewResizeMode_Stretch);
    obj = (XObject*)hh;
    XObject_connect(obj, XSignal(XHeaderView_sectionResized_signal), NULL,
                    xqp_sectionResized, XConnectionType_Direct);
    XObject_connect(obj, XSignal(XHeaderView_geometriesChanged_signal), NULL,
                    xqp_geomSlot, XConnectionType_Direct);
    g_prHits = 0; g_geomHits = 0;
    /* 同参再跑一次：段宽不变 ⇒ 逐段 sectionResized 早退、geometriesChanged
     * 也不发（对标 Qt :3642-3643 的 `newSectionLength != oldSectionLength`
     * 门 ⇒ 零发射；AGENTS 重绘纪律禁逐段信号风暴）。 */
    XHeaderView_resizeSections(hh, XHeaderViewResizeMode_Stretch);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 100);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 100);
    XQ_CHECK(g_prHits == 0);
    XQ_CHECK(g_geomHits == 0);
    XClassDelete((XClass*)hh);
}

/* ==================== 末段快照 qMax 下限（与 K-73 一致） ==================== */

XQ_TEST(XHeaderViewPaint, resizeSectionsHonorsLastSectionSnapshot)
{
    XHeaderView* hh = XHeaderView_create(NULL, 0, 0);
    XObject* obj;
    XQ_REQUIRE(hh != NULL);
    XHeaderView_setCount(hh, 4);
    XHeaderView_setSectionSize(hh, 0, 100);
    XHeaderView_setSectionSize(hh, 1, 150);
    XHeaderView_setSectionSize(hh, 2, 200);
    XHeaderView_setSectionSize(hh, 3, 300);   /* 末段快照托底 300。 */
    XHeaderView_setStretchLastSection(hh, true); /* 快照 = 末段现宽 300。 */
    obj = (XObject*)hh;
    XObject_connect(obj, XSignal(XHeaderView_sectionResized_signal), NULL,
                    xqp_sectionResized, XConnectionType_Direct);
    XObject_connect(obj, XSignal(XHeaderView_geometriesChanged_signal), NULL,
                    xqp_geomSlot, XConnectionType_Direct);
    g_prHits = 0; g_geomHits = 0;
    /* 全局 Stretch 批量重排：本例的**可用长**是可见段现宽和
     * 100+150+200+300 = 750（本库批量路径沿用既有简化——Qt 用
     * viewport->width()，见 XHeaderView.c resizeSections 块头注 ①）⇒
     * 750/4 = 187 余 2 ⇒ 视觉序前三段吃余数 188/188/187（余数落完即止），
     * 末段走 qMax(187, 快照 300) = 300（Qt :3619-3623 末段下限）。 */
    XHeaderView_setSectionResizeMode(hh, XHeaderViewResizeMode_Stretch);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 0), 188);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 1), 188);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 2), 187);
    XQ_EQ_I64(XHeaderView_sectionSize(hh, 3), 300);
    /* sectionResized 只为**真变**的段发射（Qt 6.8 原文 qheaderview.cpp
     * :3643 `if (newSectionLength != oldSectionLength) emit`）；末段
     * qMax(187, 快照 300) = 300 与现宽相同 ⇒ 不发。100→188 / 150→188 /
     * 200→187 共 3 次。 */
    XQ_CHECK(g_prHits == 3);
    XClassDelete((XClass*)hh);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
