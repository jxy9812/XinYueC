/**
 * @file       XItemDelegatePaintAlignTest.c
 * @brief      XItemDelegate §B5 绘制面（paint / sizeHint / clipping /
 *             itemEditorFactory / 绘制面查委托 P3-46）× Qt 6.8 对齐契约测试。
 * @details    对齐依据（Qt 6.8.3 源码
 *             /home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/itemviews/）：
 *             - qitemdelegate.cpp:45 `QItemDelegatePrivate() : f(nullptr),
 *               clipPainting(true) {}` 与 :69 `bool clipPainting;`——裁剪
 *               缺省开启、编辑器工厂缺省空；
 *             - qitemdelegate.cpp:325-334 `hasClipping()` 返回
 *               `d->clipPainting`、`setClipping(clip)` 仅写该位；
 *             - qitemdelegate.cpp:366-434 `paint(painter, option, index)`：
 *               `painter->save(); if (d->clipPainting)
 *               painter->setClipRect(opt.rect); … drawBackground/drawCheck/
 *               drawDecoration/drawDisplay/drawFocus … painter->restore();`
 *               ——裁剪作用域严格限定在本次绘制内；
 *             - qitemdelegate.cpp:565-581 `itemEditorFactory()` 返回 `d->f`、
 *               `setItemEditorFactory(f)` 仅写指针（借用，不销毁）；
 *             - qstyleditemdelegate.cpp:391-403 `sizeHint` 无 SizeHintRole
 *               时回落 `style->sizeFromContents(CT_ItemViewItem, …)`（恒返回
 *               真值；本框架缺省返回 0×0 作「无意见」哨兵，见
 *               XItemDelegate.h 的有意偏离说明）。
 *
 *             P3-46（台账 :554「委托绘制面仍不查委托，本行不承诺绘制改变」）
 *             的兑现口径在本文件锁三件事：
 *             ① `XItemDelegate_paintOverridden` 精确判定「是否覆写 Paint」
 *                （缺省委托 false；仅覆写 createEditor 的子类仍 false；
 *                覆写 Paint 的子类 true）——[delegate-gate 2026-11-28]
 *                起判定保留为信息性查询，不再是视图的消费闸；
 *             ② 视图绘制面经 `XAbstractItemView_resolveDelegate` 解析生效
 *                委托并**一律**走 `XItemDelegate_paint_base`（[delegate-gate
 *                2026-11-28] 打开缺省委托 paint 消费闸，对标 Qt「视图只画
 *                行底/网格/分支，条目内容一律 itemDelegateForIndex->
 *                paint」的统一调用，qtableview.cpp:1054 / qlistview.cpp:1078
 *                / qtreeview.cpp:1852）：XTableView 覆写者与**缺省者**都由
 *                委托绘制条目内容（选中/交替行底色与网格线仍由视图画），
 *                XTableWidget 的叠加路径改统一——item role（bg/fg/勾选/
 *                装饰/文本）桥接进 option 由生效委托绘制，视图不再自绘
 *                条目内容（无双画）；
 *             ③ `paint_base` 的裁剪确实按 `hasClipping()` 生效，且
 *                restore 后不留残影（Qt 的 save/restore 语义）；
 *             ④（2026-11-18 §B4 viewmime 域新增）**缺省 Paint 槽本身是
 *                「最小真实绘制」**——Qt 6.8 `QItemDelegate::paint`
 *                （qitemdelegate.cpp:366-436）真绘制 drawBackground/
 *                drawDecoration/drawDisplay，**不是**空操作；本框架基类
 *                槽按 option 落墨（背景/选中态 + 图标 + 文本），
 *                离屏取证「真出墨」（defaultDelegatePaintsMinimum）。
 *                [delegate-gate 2026-11-28] 起该缺省实现**被四视图消费**
 *                （视图条目内容自绘已拆除，缺省槽 = 裸视图的统一渲染器）。
 *             ⑤（2026-11-28 drawCheck/drawFocus 接线 + delegate-gate 消费）
 *                **缺省 Paint 补齐 Qt 序列的勾选框与焦点框两段**
 *                （qitemdelegate.cpp:730-767 drawCheck / :703-722 drawFocus，
 *                顺序 = 背景 → 勾选 → 装饰 → 文本 → 焦点）：派生委托链
 *                （Paint 槽继承缺省）与**缺省委托**经 paint_base 分派时
 *                drawCheck/drawFocus **真出墨**
 *                （defaultPaintDerivedChainDrawsCheckAndFocus）；四视图
 *                的 option 构造点按 Qt 口径转发——XTableView/XTableWidget
 *                转发 CheckStateRole（特征位 + m_checkState）与
 *                State_HasFocus（tableViewCheckStateFlowsIntoDelegateOption /
 *                tableWidgetUnifiedPathForwardsFocusAndCheckState），
 *                XListView 同款（自身 option 构造段）；缺省委托路径的
 *                勾选框签名色取证翻转：视图自绘的 0xFF207F20 绿勾线
 *                **不再出现**（自绘已拆除，勾选框统一由生效委托经样式
 *                PE_IndicatorItemViewItemCheck 绘制）。
 *
 * @note       C99；所有对象释放，漏删即运行器判 `[LEAK]`。绘制一律走
 *             `XImage_init_ex` + `XPainter_begin_image` 离屏路径，不依赖
 *             任何窗口平台。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XItemDelegate.h"
#include "XTableView.h"
#include "XTableWidget.h"
#include "XTreeView.h"   /* [L5342] treeViewPaintConsultsDelegate。 */
#include "XAbstractItemModel.h"
#include "XAbstractItemView.h"
#include "XStyleOption.h"
#include "XStyle.h"      /* ⑪ 与缺省 Paint 同源取勾选框矩形
                          * （XStyle_defaultStyle/subElementRect_base）。 */
#include "XFont.h"       /* ⑪ 文本绘制选项的字体（XFont_init 缺省字体）。 */
#include "XImage.h"
#include "XPainter.h"
#include "XClass.h"
#include "XWidget.h"

/* ==================== 绘制探针：记录 Paint/SizeHint 的调用事实 ==================== */

/** @brief Paint 虚槽调用记录（跨用例清零）。 */
typedef struct XQIdPaintProbe
{
    int paintCalls;          /**< Paint 被调用次数。 */
    int lastRow;             /**< 最近一次行号。 */
    int lastCol;             /**< 最近一次列号。 */
    XRect lastRect;          /**< 最近一次的条目矩形。 */
    int32_t lastState;       /**< 最近一次的状态位。 */
    const char* lastText;    /**< 最近一次收到的显示文本（借用，不释放）。 */
    bool clipAtEntry;        /**< 进入 Paint 时绘制器已有裁剪。 */
    XRect clipAtEntryRect;   /**< 进入 Paint 时的裁剪包围盒。 */
    int sizeHintCalls;       /**< SizeHint 被调用次数。 */
    XSize hintToReturn;      /**< SizeHint 的返回值（用量宽试验）。 */
    bool fillPixel;          /**< 是否在条目矩形内填一个像素（验证裁剪）。 */
    XRect firstRect;         /**< 第一次 Paint 的条目矩形（左上格；⑦ 像素
                                  取证定位 (0,0) 格用）。尾部追加。 */
    bool hasFirstRect;       /**< firstRect 是否有效（paintCalls≥1 且 option
                                  非 NULL 后置位；XMemset 清零即复位）。 */
    uint32_t lastFeatures;   /**< [⑪⑫⑬ 尾部追加] 最近一次的 option
                                  m_features（HasCheckIndicator/WrapText
                                  转发取证）。 */
    int lastCheckState;      /**< [⑪⑫⑬ 尾部追加] 最近一次的 option
                                  m_checkState（0/1/2 原样字节）。 */
    bool lastHasFocus;       /**< [⑪⑬ 尾部追加] 最近一次的 state 是否带
                                  XStyleState_HasFocus。 */
} XQIdPaintProbe;

static XQIdPaintProbe g_idProbe;

/**
 * @brief 探针委托：派生自 XItemDelegate，同时覆写 Paint 与 SizeHint。
 *
 * 结构体尾部追加字段（结构体初值铁律），m_base 必为首成员。
 */
XCLASS_DEFINE_BEGING(XQIdProbeDelegate)
XCLASS_DEFINE_EXTEND_END(XQIdProbeDelegate, XItemDelegate)

/* 第二套虚表（只覆写 SizeHint）需要自己的枚举块，否则
 * XVTABLE_INIT_DEFAULT(XQIdHintOnlyDelegate) 展开的 EXQIdHintOnlyDelegate_*
 * 符号不存在。 */
XCLASS_DEFINE_BEGING(XQIdHintOnlyDelegate)
XCLASS_DEFINE_EXTEND_END(XQIdHintOnlyDelegate, XItemDelegate)

typedef struct XQIdProbeDelegate
{
    XItemDelegate m_base;    /**< 基类；必须是第一个。 */
    bool m_paint;            /**< 是否覆写 Paint（false 时回落缺省槽）。 */
    bool m_sizeHint;         /**< 是否覆写 SizeHint。 */
} XQIdProbeDelegate;

/** @brief 探针 Paint：记录调用事实并（可选）在条目矩形内画一点。 */
static void xqId_probePaint(XItemDelegate* self, XPainter* painter,
                            XStyleOptionViewItem* option,
                            XAbstractItemView* view, int row, int col)
{
    XQIdProbeDelegate* probe = (XQIdProbeDelegate*)self;

    (void)view;
    ++g_idProbe.paintCalls;
    g_idProbe.lastRow = row;
    g_idProbe.lastCol = col;
    g_idProbe.lastText = option ? option->m_base.m_text : NULL;
    if (option) {
        g_idProbe.lastRect = option->m_base.m_rect;
        g_idProbe.lastState = option->m_base.m_state;
        /* [⑪⑫⑬] 特征位/勾选态/焦点位原样记录（尾部追加字段）。 */
        g_idProbe.lastFeatures = option->m_features;
        g_idProbe.lastCheckState = option->m_checkState;
        g_idProbe.lastHasFocus =
            (option->m_base.m_state & XStyleState_HasFocus) ? true : false;
        /* 第一格（左上，通常即 (0,0)）的条目矩形：⑦ 叠加像素取证要按格
         * 坐标取像素，lastRect 是最后一格不可用。 */
        if (g_idProbe.paintCalls == 1) {
            g_idProbe.firstRect = g_idProbe.lastRect;
            g_idProbe.hasFirstRect = true;
        }
    }
    /* 进入时是否已有裁剪（paint_base 按 hasClipping 施加，Qt
     * qitemdelegate.cpp:376-377 的 save + setClipRect 语义）。 */
    if (painter) {
        g_idProbe.clipAtEntry = XPainter_hasClipping(painter);
        if (g_idProbe.clipAtEntry)
            g_idProbe.clipAtEntryRect = XPainter_clipBoundingRect(painter);
        if (probe && probe->m_paint && g_idProbe.fillPixel && option) {
            /* 条目矩形**左半**填黑（不盖满整格）：⑥ 用它验证落笔必在
             * 条目矩形内（裁剪生效则必然落在图内）；⑦ 用它做「叠加」像素
             * 取证——委托只画左半，右半仍露出视图画的 item 背景 ⇒ 一次
             * grab 同时证明「委托绘制执行」与「视图自绘未被替换」两件事。 */
            XRect half = option->m_base.m_rect;
            half.width /= 2;
            XPainter_fillRect(painter, &half, 0xFF000000u);
        }
    }
}

/** @brief 探针 SizeHint：记录调用并返回预设尺寸。 */
static XSize xqId_probeSizeHint(XItemDelegate* self,
                                XStyleOptionViewItem* option,
                                XAbstractItemView* view, int row, int col)
{
    (void)self;
    (void)option;
    (void)view;
    (void)row;
    (void)col;
    ++g_idProbe.sizeHintCalls;
    return g_idProbe.hintToReturn;
}

/* 两套虚表：只覆写 SizeHint（Paint 留缺省）与同时覆写 Paint+SizeHint，
 * 用于区分「覆写别的槽不算接管绘制」的精确判定。这两个 class_init 的
 * 名字必须与 XClassSetVtable 展开的符号逐字一致。 */
static XVtable* XQIdHintOnlyDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQIdHintOnlyDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_SizeHint, xqId_probeSizeHint);
    return XVTABLE_DEFAULT;
}

static XVtable* XQIdProbeDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQIdProbeDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_Paint, xqId_probePaint);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_SizeHint, xqId_probeSizeHint);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化探针委托（栈对象；析构用 XClassDeinit）。 */
static void xqId_probeInit(XQIdProbeDelegate* self, bool paint, bool hint)
{
    if (!self) return;
    XItemDelegate_init(&self->m_base);
    XClassSetVtable(self, XQIdProbeDelegate);
    self->m_paint = paint;
    self->m_sizeHint = hint;
}

/** @brief 把探针的 SizeHint 槽换成「只覆写 SizeHint」的虚表。 */
static void xqId_probeHintOnly(XQIdProbeDelegate* self)
{
    if (!self) return;
    XClassSetVtable(self, XQIdHintOnlyDelegate);
}

/** @brief 清零探针记录。 */
static void xqId_probeReset(void)
{
    XMemset(&g_idProbe, 0, sizeof(g_idProbe));
}

/** @brief 建一个离屏绘制器（调用方负责 XPainter_end/deinit + 删图）。 */
static bool xqId_beginImage(XPainter* painter, XImage* image,
                            int w, int h)
{
    if (!painter || !image) return false;
    XImage_init_ex(image, w, h, XImageFormat_ARGB32);
    if (XImage_isNull(image)) return false;
    XImage_fill(image, 0u);
    XPainter_init(painter, NULL);
    if (!XPainter_begin_image(painter, image)) {
        XPainter_deinit(painter);
        return false;
    }
    return true;
}

/* ==================== 像素取证助手（⑥⑦⑪⑫⑬ 共用；定义提前到首个
   消费用例之前） ==================== */

/** @brief 数图内某精确 ARGB 颜色的像素数（视图自绘勾选框的
 *         0xFF207F20 勾线是「旧视图自绘路径」的独有签名色——
 *         [delegate-gate 2026-11-28] 起该色**不得再出现**：勾选框统一
 *         由生效委托经样式 PE_IndicatorItemViewItemCheck 绘制）。 */
static int xqId_countColor(const XImage* img, uint32_t color)
{
    int x;
    int y;
    int n = 0;
    if (!img) return 0;
    for (y = 0; y < XImage_height(img); ++y)
        for (x = 0; x < XImage_width(img); ++x)
            if (XImage_pixel(img, x, y) == color) ++n;
    return n;
}

/** @brief 数矩形内与给定底色不同的像素数（条目内容出墨取证：白底上
 *         「有字/有勾选框」⇔ 非底色像素 > 0）。 */
static int xqId_countInkInRect(const XImage* img, XRect r, uint32_t bg)
{
    int x;
    int y;
    int n = 0;
    if (!img) return 0;
    if (r.x < 0) { r.width += r.x; r.x = 0; }
    if (r.y < 0) { r.height += r.y; r.y = 0; }
    if (r.x + r.width > XImage_width(img))
        r.width = XImage_width(img) - r.x;
    if (r.y + r.height > XImage_height(img))
        r.height = XImage_height(img) - r.y;
    for (y = r.y; y < r.y + r.height; ++y)
        for (x = r.x; x < r.x + r.width; ++x)
            if (XImage_pixel(img, x, y) != bg) ++n;
    return n;
}

/* ==================== ① hasClipping / setClipping（qitemdelegate.cpp:325-334） ==================== */

/** @brief 裁剪开关缺省 true、可写回、空参安全。 */
XQ_TEST(XItemDelegatePaint, clippingDefaultsAndSetter)
{
    XItemDelegate* d = XItemDelegate_create();
    XQ_REQUIRE(d != NULL);

    /* Qt QItemDelegatePrivate() : f(nullptr), clipPainting(true) {}。 */
    XQ_CHECK(XItemDelegate_hasClipping(d));
    XItemDelegate_setClipping(d, false);
    XQ_CHECK(!XItemDelegate_hasClipping(d));
    XItemDelegate_setClipping(d, true);
    XQ_CHECK(XItemDelegate_hasClipping(d));

    /* 空参安全：查询 NULL 返回 false（不是 true），设置 NULL 无影响——
     * 后一件事用**真实委托的状态未变**来证明（而不是 XQ_CHECK(true)）。 */
    XQ_CHECK(!XItemDelegate_hasClipping(NULL));
    XItemDelegate_setClipping(NULL, true);   /* 只可能崩或误改别的对象。 */
    XQ_CHECK(!XItemDelegate_hasClipping(NULL));
    XQ_CHECK(XItemDelegate_hasClipping(d));  /* 上面的 NULL 调用没写坏 d。 */

    XClassDelete((XClass*)d);
}

/* ==================== ② itemEditorFactory / setItemEditorFactory
   （qitemdelegate.cpp:565-581；仅承载借用） ==================== */

/** @brief 工厂指针缺省 NULL、原样往返、空参安全、借用不析构。 */
XQ_TEST(XItemDelegatePaint, itemEditorFactoryRoundTrip)
{
    XItemDelegate* d = XItemDelegate_create();
    /* 堆哨兵块：委托若误「接管并析构」工厂，这里的内容/可读性会被破坏
     * 或被释放（用内容不变 + 可回读来证明只是借用）。 */
    static const int kSentinel[4] = { 0x5A5A1234, -7, 0x00C0FFEE, 42 };
    int* factory = (int*)XMemory_malloc(sizeof(kSentinel),
                                        XCLASS_DEFAULT_MEMORY_TYPE);
    void* got;

    XQ_REQUIRE(d != NULL);
    XQ_REQUIRE(factory != NULL);
    XMemcpy(factory, kSentinel, sizeof(kSentinel));
    /* 缺省 NULL（Qt :45 `f(nullptr)`）。 */
    XQ_CHECK(XItemDelegate_itemEditorFactory(d) == NULL);

    XItemDelegate_setItemEditorFactory(d, factory);
    got = XItemDelegate_itemEditorFactory(d);
    XQ_CHECK(got == (void*)factory);

    /* NULL 清除 ⇒ 回落内嵌行编辑器缺省路径。 */
    XItemDelegate_setItemEditorFactory(d, NULL);
    XQ_CHECK(XItemDelegate_itemEditorFactory(d) == NULL);

    /* 空参安全：查询 NULL 返回 NULL；设置 NULL 不得改动其它委托。 */
    XQ_CHECK(XItemDelegate_itemEditorFactory(NULL) == NULL);
    XItemDelegate_setItemEditorFactory(d, factory);
    XItemDelegate_setItemEditorFactory(NULL, NULL);
    XQ_CHECK(XItemDelegate_itemEditorFactory(d) == (void*)factory);

    /* 真正证明「借用」：委托析构后哨兵块内容逐字节未变（仍可安全读）。 */
    XClassDelete((XClass*)d);
    XQ_EQ_I64(factory[0], kSentinel[0]);
    XQ_EQ_I64(factory[1], kSentinel[1]);
    XQ_EQ_I64(factory[2], kSentinel[2]);
    XQ_EQ_I64(factory[3], kSentinel[3]);
    XMemory_free(factory, XCLASS_DEFAULT_MEMORY_TYPE);
}

/* ==================== ③ 缺省 Paint 是「最小真实绘制」/ 缺省 SizeHint 的口径 ==================== */

/** @brief 缺省委托：paintOverridden=false（绘制归属仍归视图）、
 *        paint_base = **最小真实绘制**（真出墨）、sizeHint 在**无字体**
 *        时 0×0（有字体时按 Qt 口径返回真实尺寸，见 B25 改判与
 *        XItemDelegateAlignTest.c 的 defaultSizeHintIsRealSize）。 */
XQ_TEST(XItemDelegatePaint, defaultDelegatePaintsMinimum)
{
    XItemDelegate* d = XItemDelegate_create();
    XImage image;
    XPainter painter;
    XStyleOptionViewItem opt;
    XSize sh;
    bool began;
    int ink;

    XQ_REQUIRE(d != NULL);
    /* 缺省委托未覆写 Paint ⇒ 绘制归属仍归视图（P3-46 的零漂移前提：
     * 两视图仍自绘条目内容，委托不接管）。 */
    XQ_CHECK(!XItemDelegate_paintOverridden(d));

    xqId_probeReset();
    began = xqId_beginImage(&painter, &image, 32, 16);
    XQ_CHECK(began);   /* 失败不早退：后续仍要走到末尾的 XClassDeinit(&image)。 */
    if (began) {
        XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
        opt.m_base.m_rect = (XRect){ 2, 3, 20, 10 };
        opt.m_base.m_state = XStyleState_Enabled | XStyleState_Item;
        /* 缺省 Paint = **最小真实绘制**（Qt 6.8 qitemdelegate.cpp:366-436：
         * 基类 paint 真绘制 drawBackground/drawDecoration/drawDisplay，
         * 不是空操作）：BackgroundRole 纯色通道 ⇒ 条目矩形被铺底。 */
        opt.m_backgroundColor = 0xFF102030u;
        XItemDelegate_paint_base(d, &painter, &opt, NULL, 0, 0);
        /* 绘制结束不留裁剪（Qt 的 save/restore 语义）。 */
        XQ_CHECK(!XPainter_hasClipping(&painter));
        XPainter_end(&painter);
        XPainter_deinit(&painter);
    } else {
        XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    }
    /* 真出墨：条目矩形内的像素非零（背景通道落墨）。 */
    ink = 0;
    {
        int x;
        int y;
        for (y = 3; y < 13; ++y)
            for (x = 2; x < 22; ++x)
                if (XImage_pixel(&image, x, y) != 0u) ++ink;
    }
    XQ_CHECK_MSG(ink > 0, "缺省 Paint 未落墨（非零像素数=%d）", ink);
    /* XImage 是本类对象（XImage_init_ex 分配 XImageData + 像素缓冲），
     * XPainter_end/deinit 只收绘制器自身状态、不释放目标图 ⇒ 必须
     * XClassDeinit（同 XLabelAlignTest.c:363 写法）。 */
    XClassDeinit((XClass*)&image);

    /* [B25 2026-11-21] 缺省 SizeHint 的口径已改：不再是「恒 0×0 无意见
     * 哨兵」，按 Qt 6.8 `QItemDelegate::sizeHint`（qitemdelegate.cpp:448-462）
     * 返回真实尺寸。本用例的 option **未带字体**（m_font 为空）⇒ 度量
     * 接口无从测尺寸（XPainter 的度量不接受空字体：无字体对象时量的是
     * 字体单位而非像素）⇒ 仍返回 0×0「无意见」，视图侧
     * `if (sh.width > content)` 不干预。带字体的真实尺寸由
     * Test/QtAlign/XItemDelegateAlignTest.c 的 defaultSizeHintIsRealSize
     * 锁定（Qt 依据同 qitemdelegate.cpp:448-462；本机 Qt 6.8.0 探针：
     * QItemDelegate 对 "Hello" 返回 42×18、QStyledItemDelegate 36×18，
     * 都非 0×0）。 */
    sh = XItemDelegate_sizeHint_base(d, &opt, NULL, 0, 0);
    XQ_EQ_I64(sh.width, 0);
    XQ_EQ_I64(sh.height, 0);

    /* 空参：paint_base 不崩、sizeHint_base 返回 0×0。 */
    XItemDelegate_paint_base(NULL, NULL, NULL, NULL, 0, 0);
    sh = XItemDelegate_sizeHint_base(NULL, NULL, NULL, 0, 0);
    XQ_EQ_I64(sh.width, 0);
    XQ_EQ_I64(sh.height, 0);

    XClassDelete((XClass*)d);
}

/* ==================== ④ paintOverridden 的精确判定（不误判别的槽） ==================== */

/** @brief 只覆写 SizeHint 的子类不得被判为「接管绘制」。 */
XQ_TEST(XItemDelegatePaint, overriddenDetectsPaintSlotOnly)
{
    XQIdProbeDelegate hintOnly;
    XQIdProbeDelegate both;
    XImage image;
    XPainter painter;
    XStyleOptionViewItem opt;
    bool began;

    xqId_probeReset();

    /* 子类 A：只覆写 SizeHint。 */
    xqId_probeInit(&hintOnly, false, true);
    xqId_probeHintOnly(&hintOnly);
    XQ_CHECK(!XItemDelegate_paintOverridden(&hintOnly.m_base));

    /* 子类 B：同时覆写 Paint + SizeHint。 */
    xqId_probeInit(&both, true, true);
    XQ_CHECK(XItemDelegate_paintOverridden(&both.m_base));

    began = xqId_beginImage(&painter, &image, 40, 20);
    XQ_CHECK(began);   /* 失败不早退：末尾仍要 XClassDeinit(&image)。 */
    if (began) {
        XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
        opt.m_base.m_rect = (XRect){ 4, 4, 24, 10 };
        opt.m_base.m_text = "格";
        /* 子类 B 的 Paint 实际被分派到（调用事实）。 */
        XItemDelegate_paint_base(&both.m_base, &painter, &opt, NULL, 2, 3);
        XQ_EQ_I64(g_idProbe.paintCalls, 1);
        XQ_EQ_I64(g_idProbe.lastRow, 2);
        XQ_EQ_I64(g_idProbe.lastCol, 3);
        XQ_EQ_STR(g_idProbe.lastText, "格");
        XQ_EQ_I64(g_idProbe.lastRect.x, 4);
        XQ_EQ_I64(g_idProbe.lastRect.width, 24);

        /* 子类 A 的 paint_base 落到缺省槽（无调用、无裁剪）。 */
        XItemDelegate_paint_base(&hintOnly.m_base, &painter, &opt, NULL, 2, 3);
        XQ_EQ_I64(g_idProbe.paintCalls, 1);
        XQ_CHECK(!XPainter_hasClipping(&painter));

        XPainter_end(&painter);
        XPainter_deinit(&painter);
    }
    /* XImage 须显式析构（XPainter_end 不释放目标图）。 */
    XClassDeinit((XClass*)&image);

    XClassDeinit((XClass*)&hintOnly);
    XClassDeinit((XClass*)&both);
}

/* ==================== ⑤ paint_base 的裁剪作用域（qitemdelegate.cpp:375-377/434） ==================== */

/** @brief hasClipping=true 时进入 Paint 已有条目矩形裁剪；false 时没有。 */
XQ_TEST(XItemDelegatePaint, paintBaseAppliesClippingScope)
{
    XQIdProbeDelegate probe;
    XImage image;
    XPainter painter;
    XStyleOptionViewItem opt;
    bool began;

    xqId_probeReset();
    xqId_probeInit(&probe, true, false);
    began = xqId_beginImage(&painter, &image, 64, 32);
    XQ_CHECK(began);   /* 失败不早退：末尾仍要 XClassDeinit(&image)。 */
    if (began) {
        XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
        opt.m_base.m_rect = (XRect){ 8, 6, 20, 12 };

        /* 开启裁剪：Paint 进入时已有裁剪，包围盒 = 条目矩形。 */
        XItemDelegate_setClipping(&probe.m_base, true);
        XItemDelegate_paint_base(&probe.m_base, &painter, &opt, NULL, 0, 0);
        XQ_CHECK(g_idProbe.clipAtEntry);
        XQ_EQ_I64(g_idProbe.clipAtEntryRect.x, 8);
        XQ_EQ_I64(g_idProbe.clipAtEntryRect.y, 6);
        XQ_EQ_I64(g_idProbe.clipAtEntryRect.width, 20);
        XQ_EQ_I64(g_idProbe.clipAtEntryRect.height, 12);
        /* save/restore 成对：返回后裁剪已撤销，不泄漏给后续格/网格线。 */
        XQ_CHECK(!XPainter_hasClipping(&painter));

        /* 关闭裁剪：Paint 进入时无裁剪。 */
        g_idProbe.clipAtEntry = true;
        XItemDelegate_setClipping(&probe.m_base, false);
        XItemDelegate_paint_base(&probe.m_base, &painter, &opt, NULL, 0, 0);
        XQ_CHECK(!g_idProbe.clipAtEntry);
        XQ_CHECK(!XPainter_hasClipping(&painter));

        /* 调用次数累计两次（两档都真调了 Paint）。 */
        XQ_EQ_I64(g_idProbe.paintCalls, 2);

        XPainter_end(&painter);
        XPainter_deinit(&painter);
    }
    /* XImage 须显式析构（XPainter_end 不释放目标图）。 */
    XClassDeinit((XClass*)&image);
    XClassDeinit((XClass*)&probe);
}

/* ==================== ⑥ delegate-gate：视图绘制面一律走委托（XTableView） ==================== */

/**
 * @brief XTableView 的条目内容**一律**由生效委托绘制（[delegate-gate
 *        2026-11-28] 打开缺省委托 paint 消费闸；选中/交替行底色与网格线
 *        仍由视图画，对标 Qt QTableViewPrivate::drawCell 的
 *        itemDelegateForIndex->paint 统一调用）。
 *
 * 取证方式：离屏 `XWidget_grab` 触发一次真实 paintEvent，断言覆写 Paint
 * 的委托被实际调用（次数 > 0）、收到的条目矩形非空、显示文本来自模型
 * （模型 → 视图 → 委托三段贯通）；随后把视图委托置 NULL（内建缺省委托）
 * 再渲染一次——**缺省委托同样被消费**：探针 Paint 归零（未被解析到），
 * 但 (0,0) 格显式勾选后，旧视图自绘勾选框的 0xFF207F20 绿勾线签名色
 * **不再出现**（自绘已拆除），且格内有内容墨迹（缺省 Paint 绘制的样式
 * 勾选框 + 文本）⇒ 条目内容唯一渲染器就是生效委托。
 */
XQ_TEST(XItemDelegatePaint, tableViewPaintConsultsDelegate)
{
    /* 视图挂在宿主控件下 ⇒ m_isWindow=0 ⇒ XWidget_grab 必走「同步重绘」
     * 路径（子控件场景），绘制面真的被派发，不依赖后备存储是否已存在。 */
    XWidget* host = XWidget_create(NULL, 0);
    XTableView* view;
    XAbstractItemModel* model = NULL;
    XQIdProbeDelegate probe;
    XImage* shot = NULL;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 200, 100);
    view = XTableView_create(host, 0);
    XQ_REQUIRE(view != NULL);
    XWidget_setGeometry((XWidget*)view, 0, 0, 160, 60);
    model = XAbstractItemModel_create();
    if (model) {
        XAbstractItemModel_setDimension(model, 2, 2);
        XAbstractItemModel_setData_2(model, 0, 0, "A");
        XAbstractItemModel_setData_2(model, 0, 1, "B");
        XAbstractItemModel_setData_2(model, 1, 0, "C");
        XAbstractItemModel_setData_2(model, 1, 1, "D");
        XAbstractItemView_setModel_base(&view->m_base, model);
    }

    xqId_probeReset();
    xqId_probeInit(&probe, true, false);
    g_idProbe.fillPixel = true;
    XAbstractItemView_setItemDelegate(&view->m_base, &probe.m_base);

    /* 视图绘制面必须解析到这个委托（行级/列级都未设 ⇒ 回落视图默认）。 */
    XQ_CHECK(XAbstractItemView_resolveDelegate(&view->m_base, 0, 0) ==
             &probe.m_base);
    XQ_CHECK(XItemDelegate_paintOverridden(
        XAbstractItemView_resolveDelegate(&view->m_base, 0, 0)));

    /* 第一轮：带接管委托渲染 → 委托 Paint 被调用。 */
    g_idProbe.lastText = NULL;
    shot = XWidget_grab((const XWidget*)view);
    XQ_CHECK(g_idProbe.paintCalls > 0);
    XQ_CHECK(g_idProbe.lastRect.width > 0);
    XQ_CHECK(g_idProbe.lastRect.height > 0);
    /* 选项确实带上了该格的显示文本（模型 → 视图 → 委托三段贯通）。
     * 模型 2x2 四格全为 A/B/C/D，均在可见区内 ⇒ 最后收到的文本必落在这
     * 4 个值上（不是空串，也不是视图凭空造的文本）。 */
    XQ_CHECK(g_idProbe.lastText != NULL);
    if (g_idProbe.lastText) {
        const char* t = g_idProbe.lastText;
        XQ_CHECK_MSG((t[0] == 'A' && t[1] == 0) ||
                     (t[0] == 'B' && t[1] == 0) ||
                     (t[0] == 'C' && t[1] == 0) ||
                     (t[0] == 'D' && t[1] == 0),
                     "委托收到的显示文本 = \"%s\"（应为 A/B/C/D 之一）", t);
    }
    if (shot) XClassDelete((XClass*)shot);

    /* 第二轮：换回缺省委托（无覆写）渲染 → 探针 Paint 不再被调用，
     * 但**缺省委托同样被消费**（[delegate-gate 2026-11-28] 像素锁升级）：
     * (0,0) 显式勾选后 grab——旧视图自绘勾选框的 0xFF207F20 绿勾线签名
     * 色归零（视图自绘已拆除，无双画），且 (0,0) 格内有内容墨迹（缺省
     * Paint 画的样式勾选框 + 文本；视图不再自绘 ⇒ 墨迹唯一来源就是缺省
     * 委托）。 */
    XAbstractItemView_setItemDelegate(&view->m_base, NULL);
    {
        XItemDelegate* dflt = XAbstractItemView_resolveDelegate(&view->m_base,
                                                                0, 0);
        /* 解析结果必非 NULL（懒创建内建默认委托，对标 Qt 视图恒持有
         * 缺省 QStyledItemDelegate）且未覆写 Paint。 */
        XQ_CHECK_PTR(dflt);
        if (dflt) XQ_CHECK(!XItemDelegate_paintOverridden(dflt));
    }
    XAbstractItemView_setItemCheckState(&view->m_base, 0, 0,
                                        (int)XItemCheckState_Checked);
    g_idProbe.paintCalls = 0;
    shot = XWidget_grab((const XWidget*)view);
    XQ_EQ_I64(g_idProbe.paintCalls, 0);
    XQ_CHECK(shot != NULL);
    if (shot) {
        /* 表头带 20px（XTV_HEADER_H）+ 缺省行高 24（XTV_DEFAULT_ROW_
         * HEIGHT）+ 缺省列宽 80 ⇒ (0,0) 格 = [0,80)x[20,44)；网格线在
         * x=79/y=43（m_gridVisible 缺省开），墨迹盒再内缩 2px 避开——
         * 盒内墨迹只能来自内容（样式勾选框/文本），网格与底色都不算。 */
        XRect cell00 = { 2, 22, 75, 19 };
        int green = xqId_countColor(shot, 0xFF207F20u);
        int cellInk = xqId_countInkInRect(shot, cell00, 0xFFFFFFFFu);
        XQ_CHECK_MSG(green == 0,
                     "缺省路径仍见视图自绘绿勾线（像素=%d）——自绘未拆除",
                     green);
        XQ_CHECK_MSG(cellInk > 0,
                     "缺省委托未渲染 (0,0) 格内容（格内墨迹=%d）", cellInk);
    }
    if (shot) XClassDelete((XClass*)shot);

    XClassDeinit((XClass*)&probe);
    if (model) XClassDelete((XClass*)model);
    XClassDelete((XClass*)host);   /* 级联释放 view。 */
}

/* ==================== ⑦ delegate-gate：XTableWidget 叠加改统一 ==================== */

/**
 * @brief XTableWidget 的条目内容**一律**由生效委托绘制（[delegate-gate
 *        2026-11-28] 叠加改统一，对标 Qt QTableViewPrivate::drawCell 的
 *        itemDelegateForIndex->paint）：item 级 role（bg/fg/勾选/装饰/
 *        文本）桥接进 option 交给生效委托，视图不再自绘条目内容——
 *        不存在「自绘 + 委托」双画。
 *
 * 像素取证（三段）：
 * ① 覆写 Paint 的探针（fillPixel 只画左半黑）= 该格唯一渲染器：左半 =
 *    委托黑；**右下不再是红背景**（视图自绘已拆除、探针没画右半）——
 *    覆写者完全接管（Qt 语义：覆写 Paint 的委托对整格内容负责）；
 * ② 换缺省委托（未覆写）渲染：右下 = 红背景——item BackgroundRole 经
 *    option（m_backgroundColor）由**缺省 Paint** 真消费（默认路径统一）；
 * ③ 只覆写 SizeHint 的派生委托（Paint 槽继承缺省）渲染：右下仍 = 红背景
 *    ——未覆写 Paint 的委托同样被消费（缺省槽渲染；[delegate-gate] 闸
 *    拆除后不再有「只付 SizeHint 不进 paint_base」的短路，选项构造与
 *    Qt QStyledItemDelegate::initStyleOption 的逐条目成本同口径）。
 */
XQ_TEST(XItemDelegatePaint, tableWidgetPaintConsultsDelegate)
{
    /* 同 tableViewPaintConsultsDelegate：挂宿主下强制走同步重绘路径。 */
    XWidget* host = XWidget_create(NULL, 0);
    XTableWidget* view;
    XQIdProbeDelegate probe;
    XImage* shot = NULL;
    XTableWidgetItem* cell00 = NULL;
    uint32_t bgPixel = 0u;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 200, 100);
    view = XTableWidget_create(host, 0);
    XQ_REQUIRE(view != NULL);
    XWidget_setGeometry((XWidget*)view, 0, 0, 160, 60);
    XTableWidget_setColumnCount(view, 2);
    XTableWidget_setRowCount(view, 2);
    {
        XTableWidgetItem* it = XTableWidgetItem_create_utf8("格一", 0);
        if (it) {
            /* (0,0) 红背景：叠加取证里「视图自绘仍执行」的那一半证据。 */
            XColor bg = XColor_create_rgb(255, 0, 0, 255);
            XTableWidgetItem_setBackground(it, &bg);
            bgPixel = XColor_rgba(&bg);
            cell00 = it;
            XTableWidget_setItem(view, 0, 0, it);
        }
        it = XTableWidgetItem_create_utf8("格二", 0);
        if (it) XTableWidget_setItem(view, 0, 1, it);
    }

    xqId_probeReset();
    xqId_probeInit(&probe, true, false);
    g_idProbe.fillPixel = true;   /* 委托画条目矩形左半（接管取证）。 */
    /* XTableWidget.m_base 是 XTableView，再取其 m_base 才是 XAbstractItemView。 */
    XAbstractItemView_setItemDelegate(&view->m_base.m_base, &probe.m_base);

    XQ_CHECK(XAbstractItemView_resolveDelegate(&view->m_base.m_base, 0, 0) ==
             &probe.m_base);

    shot = XWidget_grab((const XWidget*)view);
    /* 绘制面查委托：Paint 至少被调用一次，且行/列号落在视图内。 */
    XQ_CHECK(g_idProbe.paintCalls > 0);
    XQ_CHECK(g_idProbe.lastRow >= 0);
    XQ_CHECK(g_idProbe.lastCol >= 0);
    XQ_CHECK(g_idProbe.lastRect.width > 0);
    /* ① 统一路径取证（见 doc）：(0,0) 格左半 = 委托黑；右下**不再是**
     * 红背景（视图自绘已拆除 + 探针没画右半 ⇒ 覆写者完全接管条目内容，
     * 无双画）。取点在格底部 2px、距格边 2px（避开网格线）。 */
    XQ_CHECK(shot != NULL);
    XQ_CHECK(g_idProbe.hasFirstRect);
    if (shot && g_idProbe.hasFirstRect && cell00) {
        XRect r = g_idProbe.firstRect;
        XQ_EQ_I64(XImage_pixel(shot, r.x + r.width / 4,
                               r.y + r.height - 2), (long long)0xFF000000u);
        XQ_CHECK_MSG(XImage_pixel(shot, r.x + r.width - 2,
                                  r.y + r.height - 2) != (uint32_t)bgPixel,
                     "右下像素仍为 item 红背景（0x%llx）——视图自绘未拆除",
                     (unsigned long long)XImage_pixel(
                         shot, r.x + r.width - 2, r.y + r.height - 2));
    }
    if (shot) XClassDelete((XClass*)shot);

    /* ② 缺省委托（未覆写）渲染：item BackgroundRole 经 option 由缺省
     * Paint 真消费 ⇒ 右下回到红背景（默认路径统一的像素锁）。 */
    XAbstractItemView_setItemDelegate(&view->m_base.m_base, NULL);
    g_idProbe.paintCalls = 0;
    shot = XWidget_grab((const XWidget*)view);
    XQ_EQ_I64(g_idProbe.paintCalls, 0);
    XQ_CHECK(shot != NULL);
    XQ_CHECK(g_idProbe.hasFirstRect);
    if (shot && g_idProbe.hasFirstRect && cell00) {
        XRect r = g_idProbe.firstRect;
        XQ_CHECK_MSG(XImage_pixel(shot, r.x + r.width - 2,
                                  r.y + r.height - 2) == (uint32_t)bgPixel,
                     "缺省委托未消费 item 背景角色（右下=0x%llx）",
                     (unsigned long long)XImage_pixel(
                         shot, r.x + r.width - 2, r.y + r.height - 2));
    }
    if (shot) XClassDelete((XClass*)shot);

    /* ③ 只覆写 SizeHint 的派生委托（Paint 槽继承缺省）：同样被消费——
     * 缺省槽渲染 item 背景（右下红背景保持）。探针 Paint 记录为 0
     * （它没覆写 Paint，记录器在 Paint 覆写里）。 */
    {
        XQIdProbeDelegate hintOnly;
        xqId_probeInit(&hintOnly, false, true);
        xqId_probeHintOnly(&hintOnly);
        XAbstractItemView_setItemDelegate(&view->m_base.m_base,
                                          &hintOnly.m_base);
        g_idProbe.paintCalls = 0;
        shot = XWidget_grab((const XWidget*)view);
        XQ_EQ_I64(g_idProbe.paintCalls, 0);
        XQ_CHECK(shot != NULL);
        XQ_CHECK(g_idProbe.hasFirstRect);
        if (shot && g_idProbe.hasFirstRect && cell00) {
            XRect r = g_idProbe.firstRect;
            XQ_CHECK_MSG(XImage_pixel(shot, r.x + r.width - 2,
                                      r.y + r.height - 2) ==
                             (uint32_t)bgPixel,
                         "派生链（继承缺省 Paint）未渲染 item 背景（0x%llx）",
                         (unsigned long long)XImage_pixel(
                             shot, r.x + r.width - 2, r.y + r.height - 2));
        }
        if (shot) XClassDelete((XClass*)shot);
        XAbstractItemView_setItemDelegate(&view->m_base.m_base, NULL);
        XClassDeinit((XClass*)&hintOnly);
    }

    XClassDeinit((XClass*)&probe);
    XClassDelete((XClass*)host);   /* 级联释放 view。 */
}

/* ==================== ⑧ sizeHint 参与列宽测算（resizeColumnToContents） ==================== */

/**
 * @brief 自定义委托的 SizeHint 真参与 resizeColumnToContents 的列宽。
 *
 * 口径（XTableView.c 的 sizeHint 消费段）：
 * `if (sh.width > content) content = sh.width;` ⇒ 委托返回比文本更宽的
 * 尺寸时列宽必须变宽；返回 0 时列宽与「无委托」完全一致（零漂移）。
 */
XQ_TEST(XItemDelegatePaint, sizeHintDrivesColumnResize)
{
    XTableView* view = XTableView_create(NULL, 0);
    XAbstractItemModel* model = NULL;
    XQIdProbeDelegate probe;
    int widthNoDelegate;
    int widthWithHint;
    int widthZeroHint;

    XQ_REQUIRE(view != NULL);
    XWidget_setGeometry((XWidget*)view, 0, 0, 400, 80);
    model = XAbstractItemModel_create();
    XQ_REQUIRE(model != NULL);
    XAbstractItemModel_setDimension(model, 3, 1);
    XAbstractItemModel_setData_2(model, 0, 0, "x");
    XAbstractItemModel_setData_2(model, 1, 0, "y");
    XAbstractItemModel_setData_2(model, 2, 0, "z");
    XAbstractItemView_setModel_base(&view->m_base, model);

    /* 基线：无自定义委托，纯文本测算。 */
    XTableView_resizeColumnToContents(view, 0);
    widthNoDelegate = XTableView_columnWidth(view, 0);
    XQ_CHECK(widthNoDelegate > 0);

    /* 委托返回一个远大于文本的宽（137）⇒ 列宽必须被测到。 */
    xqId_probeReset();
    xqId_probeInit(&probe, false, true);
    xqId_probeHintOnly(&probe);
    g_idProbe.hintToReturn = (XSize){ 137, 11 };
    XAbstractItemView_setItemDelegate(&view->m_base, &probe.m_base);
    XTableView_resizeColumnToContents(view, 0);
    widthWithHint = XTableView_columnWidth(view, 0);
    /* 3 个可见行各问一次。 */
    XQ_EQ_I64(g_idProbe.sizeHintCalls, 3);
    XQ_CHECK(widthWithHint > widthNoDelegate);
    XQ_CHECK(widthWithHint >= 137);

    /* 委托返回 0×0 ⇒ 与无委托完全一致（缺省哨兵零漂移）。 */
    g_idProbe.hintToReturn = (XSize){ 0, 0 };
    g_idProbe.sizeHintCalls = 0;
    XTableView_resizeColumnToContents(view, 0);
    widthZeroHint = XTableView_columnWidth(view, 0);
    XQ_EQ_I64(g_idProbe.sizeHintCalls, 3);
    XQ_EQ_I64(widthZeroHint, widthNoDelegate);

    XClassDeinit((XClass*)&probe);
    XClassDelete((XClass*)model);
    XClassDelete((XClass*)view);
}

/* ==================== ⑨ sizeHint 参与行高测算（resizeRowToContents） ==================== */

/** @brief 自定义委托的 SizeHint 高度真参与 resizeRowToContents 的行高。 */
XQ_TEST(XItemDelegatePaint, sizeHintDrivesRowResize)
{
    XTableView* view = XTableView_create(NULL, 0);
    XAbstractItemModel* model = NULL;
    XQIdProbeDelegate probe;
    int heightNoDelegate;
    int heightWithHint;

    XQ_REQUIRE(view != NULL);
    XWidget_setGeometry((XWidget*)view, 0, 0, 300, 200);
    model = XAbstractItemModel_create();
    XQ_REQUIRE(model != NULL);
    XAbstractItemModel_setDimension(model, 2, 2);
    XAbstractItemModel_setData_2(model, 0, 0, "a");
    XAbstractItemModel_setData_2(model, 0, 1, "b");
    XAbstractItemView_setModel_base(&view->m_base, model);

    XTableView_resizeRowToContents(view, 0);
    heightNoDelegate = XTableView_rowHeight(view, 0);
    XQ_CHECK(heightNoDelegate > 0);

    xqId_probeReset();
    xqId_probeInit(&probe, false, true);
    xqId_probeHintOnly(&probe);
    g_idProbe.hintToReturn = (XSize){ 0, 91 };
    XAbstractItemView_setItemDelegate(&view->m_base, &probe.m_base);
    XTableView_resizeRowToContents(view, 0);
    heightWithHint = XTableView_rowHeight(view, 0);
    XQ_CHECK(g_idProbe.sizeHintCalls >= 1);
    XQ_CHECK(heightWithHint > heightNoDelegate);

    XClassDeinit((XClass*)&probe);
    XClassDelete((XClass*)model);
    XClassDelete((XClass*)view);
}

/* ==================== ⑩ 解析优先级：行级 → 列级 → 默认（对标 Qt itemDelegate(index)） ==================== */

/** @brief paint 面与编辑面共用同一解析入口（行级优先于列级、再回落默认）。 */
XQ_TEST(XItemDelegatePaint, resolveDelegatePrecedence)
{
    XTableView* view = XTableView_create(NULL, 0);
    XQIdProbeDelegate rowDelegate;
    XQIdProbeDelegate colDelegate;
    XQIdProbeDelegate defaultDelegate;

    XQ_REQUIRE(view != NULL);
    XWidget_setGeometry((XWidget*)view, 0, 0, 200, 80);
    xqId_probeReset();
    xqId_probeInit(&rowDelegate, true, false);
    xqId_probeInit(&colDelegate, false, true);
    xqId_probeInit(&defaultDelegate, false, true);

    XAbstractItemView_setItemDelegate(&view->m_base, &defaultDelegate.m_base);
    XAbstractItemView_setItemDelegateForColumn(&view->m_base, 1,
                                               &colDelegate.m_base);
    XAbstractItemView_setItemDelegateForRow(&view->m_base, 0,
                                            &rowDelegate.m_base);

    /* 行级命中（0,0）与（0,1）都先行级。 */
    XQ_CHECK(XAbstractItemView_resolveDelegate(&view->m_base, 0, 0) ==
             &rowDelegate.m_base);
    XQ_CHECK(XAbstractItemView_resolveDelegate(&view->m_base, 0, 1) ==
             &rowDelegate.m_base);
    /* 行级未设的第 1 行：列级优先于默认。 */
    XQ_CHECK(XAbstractItemView_resolveDelegate(&view->m_base, 1, 1) ==
             &colDelegate.m_base);
    /* 行列都没设：回落视图默认委托。 */
    XQ_CHECK(XAbstractItemView_resolveDelegate(&view->m_base, 1, 0) ==
             &defaultDelegate.m_base);
    /* NULL 视图安全。 */
    XQ_CHECK(XAbstractItemView_resolveDelegate(NULL, 0, 0) == NULL);

    XClassDeinit((XClass*)&rowDelegate);
    XClassDeinit((XClass*)&colDelegate);
    XClassDeinit((XClass*)&defaultDelegate);
    XClassDelete((XClass*)view);
}

/* ==================== ⑪ 缺省 Paint 补段：drawCheck / drawFocus 真出墨
   （qitemdelegate.cpp:730-767 drawCheck / :703-722 drawFocus；
   派生委托链经 paint_base 分派到继承的缺省 Paint 槽） ==================== */

/** @brief [⑪] 离屏执行一次 paint_base 并把结果留在 out（全零底图，
 *         任何非零像素都是本次落墨）。
 *  @return false = 初始化失败（out 已回收，调用方跳过即可）。 */
static bool xqId_paintDelegateTo(XImage* out, XItemDelegate* d,
                                 XStyleOptionViewItem* opt,
                                 XAbstractItemView* view,
                                 int row, int col, int w, int h)
{
    XPainter painter;
    bool began;
    if (!out || !d || !opt) return false;
    XImage_init_ex(out, w, h, XImageFormat_ARGB32);
    if (XImage_isNull(out)) return false;
    XImage_fill(out, 0u);
    XPainter_init(&painter, NULL);
    began = XPainter_begin_image(&painter, out);
    if (began) {
        XItemDelegate_paint_base(d, &painter, opt, view, row, col);
        XPainter_end(&painter);
    }
    XPainter_deinit(&painter);
    if (!began) XClassDeinit((XClass*)out);
    return began;
}

/** @brief [⑪⑫⑬] 数图内非零像素数（任何落墨）。 */
static int xqId_countInk(const XImage* img)
{
    int x;
    int y;
    int n = 0;
    if (!img) return 0;
    for (y = 0; y < XImage_height(img); ++y)
        for (x = 0; x < XImage_width(img); ++x)
            if (XImage_pixel(img, x, y) != 0u) ++n;
    return n;
}

/** @brief [⑪] 数矩形**内部**（排除 1px 外框）黑色像素数——勾选框
 *         取证：白底填充与灰色不算，黑 = 勾线/半选线（m_checkState
 *         2→State_On / 1→State_NoChange 的可见后果）；外框黑像素被
 *         1px 收缩排除。 */
static int xqId_countBlackInRect(const XImage* img, XRect r)
{
    int x;
    int y;
    int n = 0;
    if (!img || r.width < 3 || r.height < 3) return 0;
    for (y = r.y + 1; y < r.y + r.height - 1; ++y)
        for (x = r.x + 1; x < r.x + r.width - 1; ++x)
            if (XImage_pixel(img, x, y) == 0xFF000000u) ++n;
    return n;
}

/**
 * @brief 只覆写 SizeHint 的派生委托（Paint 槽**继承缺省**）经 paint_base
 *        分派到缺省 Paint 时，drawCheck 与 drawFocus 真出墨；特征位/状态
 *        门与 Qt 一致。
 *
 * 像素取证（全零底图）：
 * ① HasCheckIndicator + Checked：勾选框矩形（与缺省 Paint **同源**取
 *    SE_ItemViewItemCheckIndicator）内出墨（白底 + 外框），**内部**有黑
 *    （勾线 = m_checkState 2→State_On 映射生效）；
 * ② 同框 Unchecked：矩形仍出墨（框常画），内部**无黑**（0→State_Off
 *    不画勾线）；
 * ③ 特征位去掉（m_checkState 保留 2）：全图零墨——**特征位是唯一闸**，
 *    不是 m_checkState 单独生效（Qt `features & HasCheckIndicator`
 *    同款，qcommonstyle.cpp CE_ItemViewItem 同构）；
 * ④ HasFocus + 文本：墨量**严格大于**同选项无 HasFocus 的文本（焦点框
 *    PE_FrameFocusRect 虚线框出墨），且显示矩形右缘顶点有墨（短文本
 *    起笔在最左列，碰不到右缘竖列 i=0 段）；
 * ⑤ HasFocus + 无文本：全图零墨——显示矩形无效（Qt `!rect.isValid()`
 *    早退的同款门禁；本实现无文本 ⇒ displayRect 全零）。
 */
XQ_TEST(XItemDelegatePaint, defaultPaintDerivedChainDrawsCheckAndFocus)
{
    XQIdProbeDelegate probe;
    XFont font;
    XStyle* style;
    /* 视图路径同款调色板（XWidget_palette(NULL) = Fusion 缺省：Base 白、
     * Text 黑）——零值调色板的全部角色经 XBrush_color 落成不透明黑
     * （XBrush.c xbrush_valid(NULL)→XColor_create_argb(0xFF000000)），
     * 会让勾选框内部整块变黑、勾线取证失效，故必须给真调色板。 */
    XPalette palette = XWidget_palette(NULL);

    xqId_probeReset();
    /* m_paint=false ⇒ 虚表 Paint 槽继承 XItemDelegate 的缺省槽——
     * paint_base 查虚表分派到的就是缺省 Paint（派生委托链）。 */
    xqId_probeInit(&probe, false, true);
    xqId_probeHintOnly(&probe);
    XFont_init(&font);
    style = XStyle_defaultStyle();
    XQ_REQUIRE(style != NULL);

    /* ---- ①②③ drawCheck（勾选框段）---- */
    {
        XStyleOptionViewItem opt;
        XImage image;
        XRect checkRect;
        int inkBox;
        int blackInterior;

        XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
        opt.m_base.m_rect = (XRect){ 4, 4, 24, 12 };
        opt.m_base.m_state = XStyleState_Enabled | XStyleState_Item;
        opt.m_base.m_palette = palette;
        opt.m_features = XStyleOptionViewItemFeature_HasCheckIndicator;
        opt.m_checkState = (uint8_t)XItemCheckState_Checked;
        /* 与缺省 Paint 同源取矩形（缺省 Paint 传同一份 &option->m_base）。 */
        checkRect = XStyle_subElementRect_base(
            style, XStyleSE_ItemViewItemCheckIndicator, &opt.m_base, NULL);
        XQ_REQUIRE(checkRect.width >= 4 && checkRect.height >= 4);

        /* ① Checked：框出墨 + 内部勾线黑墨（2→On）。 */
        if (xqId_paintDelegateTo(&image, &probe.m_base, &opt, NULL, 0, 0,
                                 40, 20)) {
            inkBox = xqId_countInk(&image);
            XQ_CHECK_MSG(inkBox > 0, "① drawCheck 未出墨（非零像素=%d）",
                         inkBox);
            blackInterior = xqId_countBlackInRect(&image, checkRect);
            XQ_CHECK_MSG(blackInterior > 0,
                         "① Checked 内部无勾线黑墨（黑像素=%d）",
                         blackInterior);
            XClassDeinit((XClass*)&image);
        }

        /* ② Unchecked：框仍出墨（框常画），内部无黑（0→Off）。 */
        opt.m_checkState = (uint8_t)XItemCheckState_Unchecked;
        if (xqId_paintDelegateTo(&image, &probe.m_base, &opt, NULL, 0, 0,
                                 40, 20)) {
            inkBox = xqId_countInk(&image);
            XQ_CHECK_MSG(inkBox > 0, "② Unchecked 框未出墨（非零像素=%d）",
                         inkBox);
            XQ_EQ_I64(xqId_countBlackInRect(&image, checkRect), 0);
            XClassDeinit((XClass*)&image);
        }

        /* ③ 特征位去掉（m_checkState 保留 2）：全图零墨。 */
        opt.m_checkState = (uint8_t)XItemCheckState_Checked;
        opt.m_features = XStyleOptionViewItemFeature_None;
        if (xqId_paintDelegateTo(&image, &probe.m_base, &opt, NULL, 0, 0,
                                 40, 20)) {
            XQ_EQ_I64(xqId_countInk(&image), 0);
            XClassDeinit((XClass*)&image);
        }
    }

    /* ---- ④⑤ drawFocus（焦点框段）---- */
    {
        XStyleOptionViewItem opt;
        XImage withFocus;
        XImage noFocus;
        int inkWith;
        int inkNo;
        int dispW;
        int dxRight;
        int dyTop;

        XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
        opt.m_base.m_rect = (XRect){ 4, 4, 56, 16 };
        opt.m_base.m_state = XStyleState_Enabled | XStyleState_Item |
                             XStyleState_HasFocus;
        opt.m_base.m_palette = palette;
        opt.m_base.m_text = "A";
        opt.m_font = &font;
        /* 单行路径显示矩形与缺省 Paint 同参（contentX=rect.x——无装饰
         * 无勾选；右缘内缩 XITEMDELEGATE_TEXT_HMARGIN）。右缘顶点：
         * (rect.x + dispW - 1, rect.y)，短文本起笔在 contentX=rect.x，
         * 碰不到右缘竖列。 */
        XQ_REQUIRE(XITEMDELEGATE_TEXT_HMARGIN == 4);
        dispW = 4 + 56 - 4 - 4;               /* rect.x + w - contentX - margin */
        dxRight = 4 + dispW - 1;
        dyTop = 4;

        /* ④ 有 HasFocus：文本墨 + 焦点框墨 ⇒ 墨量严格大于无 HasFocus。 */
        if (xqId_paintDelegateTo(&withFocus, &probe.m_base, &opt, NULL,
                                 0, 0, 64, 24)) {
            opt.m_base.m_state = XStyleState_Enabled | XStyleState_Item;
            if (xqId_paintDelegateTo(&noFocus, &probe.m_base, &opt, NULL,
                                     0, 0, 64, 24)) {
                inkWith = xqId_countInk(&withFocus);
                inkNo = xqId_countInk(&noFocus);
                XQ_CHECK_MSG(inkNo > 0, "④ 前提：文本应出墨（非零像素=%d）",
                             inkNo);
                XQ_CHECK_MSG(inkWith > inkNo,
                             "④ 焦点框未出墨（带焦点=%d 无焦点=%d）",
                             inkWith, inkNo);
                XQ_CHECK_MSG(XImage_pixel(&withFocus, dxRight, dyTop) != 0u,
                             "④ 显示矩形右缘顶点 (%d,%d) 无墨",
                             dxRight, dyTop);
                XClassDeinit((XClass*)&noFocus);
            }
            XClassDeinit((XClass*)&withFocus);
        }

        /* ⑤ HasFocus 但无文本：全图零墨（显示矩形无效早退）。 */
        opt.m_base.m_state = XStyleState_Enabled | XStyleState_Item |
                             XStyleState_HasFocus;
        opt.m_base.m_text = NULL;
        if (xqId_paintDelegateTo(&withFocus, &probe.m_base, &opt, NULL,
                                 0, 0, 64, 24)) {
            XQ_EQ_I64(xqId_countInk(&withFocus), 0);
            XClassDeinit((XClass*)&withFocus);
        }
    }

    XClassDeinit((XClass*)&probe);
}

/* ==================== ⑫ XTableView 统一路径转发 CheckStateRole（缺省委托亦消费） ==================== */

/**
 * @brief XTableView 的委托 option 构造点把**显式设置的 CheckStateRole**
 *        转发给生效委托（特征位 HasCheckIndicator + m_checkState）；
 *        清除后不再转发；缺省委托路径同样经过构造点并被消费
 *        （[delegate-gate 2026-11-28] 拆闸后的统一口径）——勾选框统一由
 *        生效委托经样式绘制，旧视图自绘的 0xFF207F20 绿勾线签名色不再
 *        出现。
 *
 * 对标 Qt：QTableViewPrivate::drawCell 传给委托的 option 携带
 * CheckStateRole 数据（qstyleditemdelegate.cpp:280-282 转成
 * HasCheckIndicator + checkState；qtableview.cpp:1054 委托 paint）。
 */
XQ_TEST(XItemDelegatePaint, tableViewCheckStateFlowsIntoDelegateOption)
{
    XWidget* host = XWidget_create(NULL, 0);
    XTableView* view;
    XAbstractItemModel* model;
    XQIdProbeDelegate probe;
    XImage* shot = NULL;
    int green;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 200, 100);
    view = XTableView_create(host, 0);
    XQ_REQUIRE(view != NULL);
    XWidget_setGeometry((XWidget*)view, 0, 0, 160, 60);
    model = XAbstractItemModel_create();
    XQ_REQUIRE(model != NULL);
    XAbstractItemModel_setDimension(model, 1, 1);
    XAbstractItemModel_setData_2(model, 0, 0, "A");
    XAbstractItemView_setModel_base(&view->m_base, model);
    /* 1x1 单格显式勾选（role 叠加存储；-1=未设置）。 */
    XAbstractItemView_setItemCheckState(&view->m_base, 0, 0,
                                        (int)XItemCheckState_Checked);

    /* 第一轮：覆写 Paint 的探针接管 → option 必须携带勾选态。 */
    xqId_probeReset();
    xqId_probeInit(&probe, true, false);
    XAbstractItemView_setItemDelegate(&view->m_base, &probe.m_base);
    shot = XWidget_grab((const XWidget*)view);
    XQ_CHECK(g_idProbe.paintCalls > 0);
    XQ_CHECK_MSG((g_idProbe.lastFeatures &
                  XStyleOptionViewItemFeature_HasCheckIndicator) != 0,
                 "接管委托未收到 HasCheckIndicator 特征位（features=0x%x）",
                 (unsigned)g_idProbe.lastFeatures);
    XQ_EQ_I64(g_idProbe.lastCheckState, (int)XItemCheckState_Checked);
    /* 接管路径跳过视图自绘 ⇒ 无绿勾线（内容确实归委托）。 */
    XQ_CHECK(shot != NULL);
    green = xqId_countColor(shot, 0xFF207F20u);
    XQ_EQ_I64(green, 0);
    if (shot) XClassDelete((XClass*)shot);

    /* 清除勾选（-1）⇒ 不再转发特征位。 */
    XAbstractItemView_setItemCheckState(&view->m_base, 0, 0, -1);
    g_idProbe.paintCalls = 0;
    shot = XWidget_grab((const XWidget*)view);
    XQ_CHECK(g_idProbe.paintCalls > 0);
    XQ_EQ_I64((long long)(g_idProbe.lastFeatures &
                          XStyleOptionViewItemFeature_HasCheckIndicator), 0);
    if (shot) XClassDelete((XClass*)shot);

    /* 第二轮：缺省委托（不覆写）→ 探针 paintCalls==0（未被解析到），
     * 但缺省委托**同样消费**该 option 构造点（[delegate-gate 2026-11-28]
     * 像素锁翻转）：显式勾选 ⇒ 勾选框由缺省 Paint 经样式
     * PE_IndicatorItemViewItemCheck 绘制——旧视图自绘的 0xFF207F20 绿勾
     * 线签名色**归零**（自绘已拆除，无双画），且格内出墨（样式勾选框 +
     * 文本；视图不再自绘 ⇒ 墨迹唯一来源是缺省委托）。 */
    XAbstractItemView_setItemDelegate(&view->m_base, NULL);
    XAbstractItemView_setItemCheckState(&view->m_base, 0, 0,
                                        (int)XItemCheckState_Checked);
    g_idProbe.paintCalls = 0;
    shot = XWidget_grab((const XWidget*)view);
    XQ_EQ_I64(g_idProbe.paintCalls, 0);
    XQ_CHECK(shot != NULL);
    {
        /* 表头 20 + 行高 24 + 列宽 80；墨迹盒内缩 2px 避开网格线
         * （x=79/y=43，m_gridVisible 缺省开）。 */
        XRect cell00 = { 2, 22, 75, 19 };
        green = xqId_countColor(shot, 0xFF207F20u);
        XQ_CHECK_MSG(green == 0,
                     "缺省路径仍见视图自绘绿勾线（像素=%d）——自绘未拆除",
                     green);
        XQ_CHECK_MSG(xqId_countInkInRect(shot, cell00, 0xFFFFFFFFu) > 0,
                     "缺省委托未渲染勾选格内容");
    }
    if (shot) XClassDelete((XClass*)shot);

    XClassDeinit((XClass*)&probe);
    XClassDelete((XClass*)model);
    XClassDelete((XClass*)host);   /* 级联释放 view。 */
}

/* ==================== ⑬ XTableWidget 统一路径转发 HasFocus + CheckStateRole ==================== */

/**
 * @brief XTableWidget 的统一委托路径（[delegate-gate 2026-11-28] 叠加改
 *        统一）把 State_HasFocus（当前格 + 视图持焦点，对标
 *        QTableViewPrivate::drawCell qtableview.cpp:1047-1052）与
 *        CheckStateRole（item 显式设置 ⇒ HasCheckIndicator + m_checkState，
 *        qstyleditemdelegate.cpp:280-282）**都**转发给生效委托——item
 *        勾选框由委托绘制（缺省 Paint 经样式 PE_IndicatorItemViewItemCheck），
 *        视图自绘已拆除 ⇒ 转发是唯一画勾选的通道，无双画。
 *
 * 取证：item(0,0) 显式勾选 + 当前格 + 视图聚焦 ⇒ 探针收到 HasFocus 位 +
 * HasCheckIndicator 特征位 + m_checkState == Checked；旧视图自绘勾选框
 * 的 0xFF207F20 绿勾线签名色**归零**（自绘拆除的像素锁）。
 */
XQ_TEST(XItemDelegatePaint, tableWidgetUnifiedPathForwardsFocusAndCheckState)
{
    XWidget* host = XWidget_create(NULL, 0);
    XTableWidget* view;
    XQIdProbeDelegate probe;
    XImage* shot = NULL;
    XTableWidgetItem* cell = NULL;
    int green;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 200, 100);
    view = XTableWidget_create(host, 0);
    XQ_REQUIRE(view != NULL);
    XWidget_setGeometry((XWidget*)view, 0, 0, 160, 60);
    XTableWidget_setColumnCount(view, 1);
    XTableWidget_setRowCount(view, 1);
    cell = XTableWidgetItem_create_utf8("格", 0);
    XQ_REQUIRE(cell != NULL);
    XTableWidget_setItem(view, 0, 0, cell);
    /* item 显式勾选（仅显式设置才转发特征位，同 Qt CheckStateRole 口径）。 */
    XTableWidgetItem_setCheckState(cell, (int)XItemCheckState_Checked);

    xqId_probeReset();
    xqId_probeInit(&probe, true, false);
    XAbstractItemView_setItemDelegate(&view->m_base.m_base, &probe.m_base);
    /* 当前格 = (0,0)；聚焦视图（离屏 show 后焦点可落，同
     * XAbstractItemViewAlignTest tabKeyNavigationFocusChain 的前提）。 */
    XTableWidget_setCurrentCell(view, 0, 0);
    XWidget_show(host);
    XWidget_show((XWidget*)view);
    XWidget_setFocus((XWidget*)view);
    XQ_REQUIRE(XWidget_hasFocus((XWidget*)view));

    shot = XWidget_grab((const XWidget*)view);
    XQ_CHECK(g_idProbe.paintCalls > 0);
    /* HasFocus 转发（Qt drawCell 的当前格口径）。 */
    XQ_CHECK_MSG(g_idProbe.lastHasFocus,
                 "统一路径委托未收到 State_HasFocus（state=0x%x）",
                 (unsigned)g_idProbe.lastState);
    /* CheckStateRole 转发（委托是勾选框的唯一绘制者）。 */
    XQ_CHECK_MSG((g_idProbe.lastFeatures &
                  XStyleOptionViewItemFeature_HasCheckIndicator) != 0,
                 "统一路径委托未收到 HasCheckIndicator（features=0x%x）",
                 (unsigned)g_idProbe.lastFeatures);
    XQ_EQ_I64(g_idProbe.lastCheckState, (int)XItemCheckState_Checked);
    /* 视图自绘勾选框签名色归零（自绘拆除 ⇒ 无双画的像素锁）。 */
    XQ_CHECK(shot != NULL);
    green = xqId_countColor(shot, 0xFF207F20u);
    XQ_CHECK_MSG(green == 0,
                 "统一路径仍见视图自绘绿勾线（像素=%d）——自绘未拆除",
                 green);
    if (shot) XClassDelete((XClass*)shot);

    XClassDeinit((XClass*)&probe);
    XClassDelete((XClass*)host);   /* 级联释放 view；cell 归 item 表管。 */
}

/* ==================== [L5342] delegate-gate：XTreeView 条目内容经委托 ==================== */

/**
 * @brief XTreeView 的条目内容（列 0 文本/勾选）**一律**由生效委托绘制
 *        （[L5342 2026-12-01] 消费端接线，对标 Qt QTreeView::drawRow 的
 *        逐格 `itemDelegateForIndex(modelIndex)->paint`，qtreeview.cpp:1852
 *        ——四视图同形状的最后一格）。
 *
 * 像素/调用取证（三段）：
 * ① 覆写 Paint 的探针 = 该行内容唯一渲染器：paintCalls>0、lastText 落在
 *    模型列 0 的取值（树只画列 0）、lastCol==0、option 矩形 = 行带内
 *    文本格（y = 表头带 20、高 = 行高、x = 缩进 + 12 的树列文本缘）；
 * ② 选中态走 option（State_Selected）：选中行 1（绘制序最后一行）后
 *    lastState 带 Selected——反色取色归缺省 Paint 的调色板段；
 * ③ 缺省委托（未覆写 Paint）同样被消费（paintOverridden 闸拆除）：
 *    probe 不再被调，且 (0,0) 显式勾选前后行带像素**发生变化**（勾选框
 *    由缺省 Paint 经样式 PE_IndicatorItemViewItemCheck 绘制；接线前视图
 *    忽略勾选态 ⇒ 两帧逐位相同 = 红）。
 */
XQ_TEST(XItemDelegatePaint, treeViewPaintConsultsDelegate)
{
    /* 同 tableViewPaintConsultsDelegate：挂宿主下强制走同步重绘路径。 */
    XWidget* host = XWidget_create(NULL, 0);
    XTreeView* view;
    XAbstractItemModel* model = NULL;
    XQIdProbeDelegate probe;
    XImage* shot = NULL;
    int indent;
    int rowH;

    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 200, 100);
    view = XTreeView_create(host, 0);
    XQ_REQUIRE(view != NULL);
    XWidget_setGeometry((XWidget*)view, 0, 0, 160, 80);
    indent = XTreeView_indentation(&view->m_base);
    rowH = XTreeView_rowHeight(&view->m_base);
    XQ_CHECK(indent >= 0);
    XQ_CHECK(rowH > 0);
    model = XAbstractItemModel_create();
    if (model) {
        XAbstractItemModel_setDimension(model, 2, 2);
        XAbstractItemModel_setData_2(model, 0, 0, "A");
        XAbstractItemModel_setData_2(model, 0, 1, "B");
        XAbstractItemModel_setData_2(model, 1, 0, "C");
        XAbstractItemModel_setData_2(model, 1, 1, "D");
        XAbstractItemView_setModel_base(&view->m_base, model);
    }

    /* ① 覆写探针 = 内容唯一渲染器。 */
    xqId_probeReset();
    xqId_probeInit(&probe, true, false);
    g_idProbe.fillPixel = true;
    XAbstractItemView_setItemDelegate(&view->m_base, &probe.m_base);
    XQ_CHECK(XAbstractItemView_resolveDelegate(&view->m_base, 0, 0) ==
             &probe.m_base);
    shot = XWidget_grab((const XWidget*)view);
    XQ_CHECK_MSG(g_idProbe.paintCalls > 0,
                 "XTreeView 绘制面未咨询委托（paintCalls=%d）",
                 g_idProbe.paintCalls);
    /* 树只画列 0 ⇒ lastCol==0、文本 ∈ {A, C}。 */
    XQ_EQ_I64(g_idProbe.lastCol, 0);
    XQ_CHECK(g_idProbe.lastText != NULL);
    if (g_idProbe.lastText) {
        const char* t = g_idProbe.lastText;
        XQ_CHECK_MSG((t[0] == 'A' && t[1] == 0) || (t[0] == 'C' && t[1] == 0),
                     "委托收到的显示文本 = \"%s\"（应为 A/C 之一）", t);
    }
    /* option 矩形 = 行带内文本格：首格 y = 表头带（20）、高 = 行高、
     * x = 缩进 + 12（树列文本缘，paintEvent 的 textX 同式）。 */
    if (g_idProbe.hasFirstRect) {
        XQ_EQ_I64(g_idProbe.firstRect.y, 20);
        XQ_EQ_I64(g_idProbe.firstRect.height, rowH);
        XQ_EQ_I64(g_idProbe.firstRect.x, indent + 12);
    }
    if (shot) XClassDelete((XClass*)shot);

    /* ② 选中态经 option：选中最后一行（绘制序末格 (1,0)）⇒ lastState
     *    带 State_Selected（视图侧行带填充仍在，反色归缺省 Paint）。 */
    XItemSelectionModel_select(
        XAbstractItemView_selectionModel(&view->m_base), 1, 0,
        XItemSelectionModelSelectionFlag_ClearAndSelect);
    shot = XWidget_grab((const XWidget*)view);
    XQ_CHECK_MSG((g_idProbe.lastState &
                  (int32_t)XStyleState_Selected) != 0,
                 "选中行未走 option State_Selected（state=0x%x）",
                 (unsigned)g_idProbe.lastState);
    if (shot) XClassDelete((XClass*)shot);
    XItemSelectionModel_select(
        XAbstractItemView_selectionModel(&view->m_base), 1, 0,
        XItemSelectionModelSelectionFlag_Clear);

    /* ③ 缺省委托（未覆写）同样被消费 + 勾选态像素翻转。 */
    XAbstractItemView_setItemDelegate(&view->m_base, NULL);
    {
        XItemDelegate* dflt = XAbstractItemView_resolveDelegate(&view->m_base,
                                                                0, 0);
        XQ_CHECK_PTR(dflt);
        if (dflt) XQ_CHECK(!XItemDelegate_paintOverridden(dflt));
    }
    g_idProbe.paintCalls = 0;
    shot = XWidget_grab((const XWidget*)view); /* 未勾选基线帧。 */
    XQ_EQ_I64(g_idProbe.paintCalls, 0);
    XAbstractItemView_setItemCheckState(&view->m_base, 0, 0,
                                        (int)XItemCheckState_Checked);
    {
        XImage* shot2 = XWidget_grab((const XWidget*)view);
        int x;
        int y;
        int diff = 0;
        /* (0,0) 行带（表头 20 + 行高 24）内逐像素比对：勾选框由缺省
         * Paint 绘制 ⇒ 两帧必有差异；接线前视图忽略勾选态 ⇒ 恒等 = 红。 */
        XQ_CHECK(shot != NULL && shot2 != NULL);
        for (y = 21; y < 20 + rowH - 1 && shot && shot2; ++y) {
            for (x = 2; x < 150; ++x) {
                if (XImage_pixel(shot, x, y) != XImage_pixel(shot2, x, y)) {
                    ++diff;
                }
            }
        }
        XQ_CHECK_MSG(diff > 0,
                     "缺省委托未消费勾选态（两帧逐位相同，diff=0）"
                     "——视图未接委托 paint 分派");
        if (shot2) XClassDelete((XClass*)shot2);
    }
    if (shot) XClassDelete((XClass*)shot);

    XClassDeinit((XClass*)&probe);
    if (model) XClassDelete((XClass*)model);
    XClassDelete((XClass*)host);   /* 级联释放 view。 */
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
