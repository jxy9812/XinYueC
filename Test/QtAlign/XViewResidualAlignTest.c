/**
 * @file       XViewResidualAlignTest.c
 * @brief      视图族残余（§B4 viewmime 域）Qt 6.8 对齐契约测试。
 * @details    覆盖任务书五条残余：
 *             ① `XListWidget::items(const XMimeData*)` /
 *                `XTableWidget::items(const XMimeData*)`
 *                （Qt：qlistwidget.h:219 / qtablewidget.h:216）——
 *                **恒空语义**（= Qt 6.8 真语义）：载荷用
 *                `XAbstractItemModel_mimeData` 编出**真** datalist 载荷
 *                （rows={0,1}, cols={0,1}），入口仍必须返回 0 且把
 *                out[0..maxCount) 预清零；异源/NULL 载荷同样 0；
 *             ② `XAbstractItemView::inputMethodQuery` 转发**当前编辑器**
 *                （Qt 6.8 qabstractitemview.cpp:890-911：编辑中转发
 *                currentEditor，其余按 visualRect / 基类缺省）；
 *             ③ `XAbstractSpinBox::inputMethodQuery` 取**内嵌行编辑**
 *                （Qt 6.8 qabstractspinbox.cpp:732-745：转发 d->edit，
 *                ImHints 按位或自身 hints）；
 *             ④ `XItemDelegate::paint` 基类槽**最小真实绘制**（Qt 6.8
 *                qitemdelegate.cpp:366-436：基类 paint 真绘制
 *                drawBackground/drawDecoration/drawDisplay，**不是**空操作）
 *                + 视图绘制路径**真的消费委托**。
 *
 *             **① 的语义依据**：Qt 6.8 的 `items(data)` 走内部私有子类的
 *             qobject_cast（qlistwidget.cpp:1871-1877 /
 *             qtablewidget.cpp:2674-2680），而 `QListWidgetMimeData`
 *             （qlistwidget.cpp:14-20）/ `QTableWidgetMimeData`
 *             （qtablewidget_p.h:31-37）在 qtbase 6.8.3 全树**从不被实例化**
 *             （grep 仅命中声明与那两处 qobject_cast）⇒ qobject_cast 恒失败
 *             ⇒ **`items(任何载荷)` 恒返回空列表**。X 侧按此真语义收敛为
 *             「无条件 return 0」，因此下面的用例锁的是「恒空 + 预清零」，
 *             不再锁旧的「往返解码」行为。
 *
 * @note       C99；所有对象/文本副本全部释放，漏删即运行器判 `[LEAK]`。
 *             离屏绘制一律走 `XImage_init_ex` + `XPainter_begin_image`，
 *             不依赖任何窗口平台。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XAbstractItemModel.h"
#include "XAbstractItemView.h"
#include "XAbstractSpinBox.h"
#include "XClass.h"
#include "XImage.h"
#include "XItemDelegate.h"
#include "XLineEdit.h"
#include "XListWidget.h"
#include "XMemory.h"
#include "XPainter.h"
#include "XString.h"
#include "XStyleOption.h"
#include "XTableWidget.h"
#include "XTableView.h"
#include "XVariant.h"
#include "XWidget.h"

#if XMIMEDATA_ON
#include "XMimeData.h"
#include "XByteArray.h"   /* 取证载荷里确有非空 datalist 字段。 */
#endif

/* ==================== 通用助手 ==================== */

/** @brief 统计离屏图里的非零像素数（取证「真的落墨」）。 */
static int xqVr_inkPixels(const XImage* image, int w, int h)
{
    int x;
    int y;
    int n = 0;
    if (!image) return 0;
    for (y = 0; y < h; ++y) {
        for (x = 0; x < w; ++x) {
            if (XImage_pixel(image, x, y) != 0u) ++n;
        }
    }
    return n;
}

/** @brief 读输入法查询结果里的 XRectF 载荷（User 变体）。 */
static bool xqVr_readRect(const XVariant* v, XRectF* out)
{
    if (!v || !out) return false;
    if (XVariant_type((XVariant*)v) != XVariantType_User) return false;
    if (XVariant_dataSize((XVariant*)v) != sizeof(XRectF)) return false;
    XMemcpy(out, XVariant_data((XVariant*)v), sizeof(*out));
    return true;
}

/* ==================== ① items(QMimeData*)：恒空语义 ==================== */

/**
 * @brief XListWidget::items **恒空**（Qt 6.8 真语义）：载荷即便由
 *        `XAbstractItemModel_mimeData` 编成**真** datalist（同进程、同格式、
 *        2 条条目、rows={0,1}），也必须返回 0 且 out 全部预清零
 *        （Qt 6.8 qlistwidget.cpp:1871-1877：`qobject_cast<
 *        QListWidgetMimeData*>` 必败——该私有子类全树从不实例化）。
 */
XQ_TEST(XViewResidual, listItemsAlwaysEmpty)
{
#if XMIMEDATA_ON
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XAbstractItemModel* model;
    XMimeData* data;
    XByteArray* wire;
    XMimeItemEntry entries[4];
    XString* stale;
    int rows[2];
    int cols[2];
    int n;
    int i;
    XQ_REQUIRE(lw != NULL);

    XQ_CHECK(XListWidget_addItem_2(lw, "alpha") == 0);
    XQ_CHECK(XListWidget_addItem_2(lw, "beta") == 1);
    model = XAbstractItemView_model(&lw->m_base.m_base);
    XQ_CHECK_PTR(model);

    /* 载荷：经模型侧编码（与拖出路径同一编码，§B2 契约）。 */
    rows[0] = 0; rows[1] = 1;
    cols[0] = 0; cols[1] = 0;
    data = XAbstractItemModel_mimeData(model, rows, cols, 2);
    XQ_CHECK_PTR(data);

    /* 前提：这是**真**的 datalist 载荷（不是空载荷冒充「恒空」）。 */
    wire = XMimeData_data_bytes(data, "application/x-qabstractitemmodeldatalist");
    XQ_CHECK_PTR(wire);
    if (wire) {
        XQ_CHECK(XByteArray_size_base((const XContainer*)wire) > 0);
        XClassDelete((XClass*)wire);
    }

    /* 恒空 + 预清零契约：槽位先塞旧值（m_text 塞可辨认副本），入口必须
     * 返回 0 并把每个槽位清成 (0, 0, NULL)。 */
    XMemset(entries, 0, sizeof(entries));
    stale = XString_fromUtf8("stale");
    for (i = 0; i < 4; ++i) {
        entries[i].m_row = 7;
        entries[i].m_column = 9;
    }
    entries[0].m_text = stale;
    n = XListWidget_items(lw, data, entries, 4);
    XQ_EQ_I64(n, 0);
    for (i = 0; i < 4; ++i) {
        XQ_EQ_I64(entries[i].m_row, 0);
        XQ_EQ_I64(entries[i].m_column, 0);
        XQ_CHECK(entries[i].m_text == NULL);
    }
    if (stale) XClassDelete((XClass*)stale);

    /* 容量/只计数路径同为空：恒 0、pre-clear 仍生效、不崩。 */
    XMemset(entries, 0, sizeof(entries));
    entries[0].m_row = 5;
    entries[0].m_column = 6;
    XQ_EQ_I64(XListWidget_items(lw, data, entries, 1), 0);
    XQ_EQ_I64(entries[0].m_row, 0);
    XQ_EQ_I64(entries[0].m_column, 0);
    XQ_CHECK(entries[0].m_text == NULL);
    XQ_EQ_I64(XListWidget_items(lw, data, NULL, 0), 0);
    XQ_EQ_I64(XListWidget_items(lw, data, NULL, 4), 0);

    if (data) XClassDelete((XClass*)data);
    XClassDelete((XClass*)lw);
#else
    /* XMIMEDATA_ON=0 裁剪档：本族入口不存在（与 .h 的裁剪一致）。 */
    XQ_CHECK(true);
#endif /* XMIMEDATA_ON */
}

/**
 * @brief XTableWidget::items **恒空**（Qt 6.8 真语义）：载荷即便由
 *        `XAbstractItemModel_mimeData` 编成**真** datalist（2×2 表格、
 *        rows={0,1}, cols={0,1}），也必须返回 0 且 out 全部预清零
 *        （Qt 6.8 qtablewidget.cpp:2674-2680：`qobject_cast<
 *        QTableWidgetMimeData*>` 必败——该私有子类全树从不实例化）。
 */
XQ_TEST(XViewResidual, tableItemsAlwaysEmpty)
{
#if XMIMEDATA_ON
    XTableWidget* tw = XTableWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                              NULL, 0);
    XAbstractItemModel* model;
    XMimeData* data;
    XByteArray* wire;
    XMimeItemEntry entries[4];
    XString* stale;
    int rows[2];
    int cols[2];
    int n;
    int i;
    XQ_REQUIRE(tw != NULL);

    XTableWidget_setRowCount(tw, 2);
    XTableWidget_setColumnCount(tw, 2);
    XTableWidget_setItem(tw, 0, 0,
                         XTableWidgetItem_create_utf8("r0c0", 0));
    XTableWidget_setItem(tw, 1, 1,
                         XTableWidgetItem_create_utf8("r1c1", 0));
    model = XTableWidget_model(tw);
    XQ_CHECK_PTR(model);

    rows[0] = 0; rows[1] = 1;
    cols[0] = 0; cols[1] = 1;
    data = XAbstractItemModel_mimeData(model, rows, cols, 2);
    XQ_CHECK_PTR(data);

    /* 前提：载荷里确有非空 datalist 字段（真载荷，不是空壳）。 */
    wire = XMimeData_data_bytes(data, "application/x-qabstractitemmodeldatalist");
    XQ_CHECK_PTR(wire);
    if (wire) {
        XQ_CHECK(XByteArray_size_base((const XContainer*)wire) > 0);
        XClassDelete((XClass*)wire);
    }

    XMemset(entries, 0, sizeof(entries));
    stale = XString_fromUtf8("stale");
    for (i = 0; i < 4; ++i) {
        entries[i].m_row = 7;
        entries[i].m_column = 9;
    }
    entries[0].m_text = stale;
    n = XTableWidget_items(tw, data, entries, 4);
    XQ_EQ_I64(n, 0);
    for (i = 0; i < 4; ++i) {
        XQ_EQ_I64(entries[i].m_row, 0);
        XQ_EQ_I64(entries[i].m_column, 0);
        XQ_CHECK(entries[i].m_text == NULL);
    }
    if (stale) XClassDelete((XClass*)stale);

    XQ_EQ_I64(XTableWidget_items(tw, data, NULL, 0), 0);
    XQ_EQ_I64(XTableWidget_items(tw, data, NULL, 4), 0);

    if (data) XClassDelete((XClass*)data);
    XClassDelete((XClass*)tw);
#else
    XQ_CHECK(true);
#endif /* XMIMEDATA_ON */
}

/**
 * @brief 异源/空载荷同样零候选：普通 XMimeData（无模型 datalist 字段）、
 *        NULL 载荷/空视图 ⇒ 0 条且不崩。
 *
 *        在 Qt 6.8 里这不是「特例」而是**唯一口径**——`items()` 只认内部
 *        私有 MIME 子类（全树从不实例化），任何外来 QMimeData 都取不到条目
 *        （qlistwidget.cpp:1871-1877 / qtablewidget.cpp:2674-2680）；本用例
 *        锁 X 侧对「非框架 datalist 载荷」与 NULL 的形状安全。
 */
XQ_TEST(XViewResidual, itemsRejectForeignMime)
{
#if XMIMEDATA_ON
    XListWidget* lw = XListWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            NULL, 0);
    XTableWidget* tw = XTableWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                              NULL, 0);
    XMimeData* plain = XMimeData_create();
    XMimeItemEntry entries[2];
    XString* plainText;
    XQ_REQUIRE(lw != NULL && tw != NULL && plain != NULL);

    XQ_CHECK(XListWidget_addItem_2(lw, "x") == 0);
    plainText = XString_fromUtf8("plain text");
    if (plainText) {
        XMimeData_setText(plain, plainText);
        XClassDelete((XClass*)plainText);
    }

    XMemset(entries, 0, sizeof(entries));
    /* 载荷里没有模型 datalist 字段 ⇒ 0 条。 */
    XQ_EQ_I64(XListWidget_items(lw, plain, entries, 2), 0);
    XQ_EQ_I64(XTableWidget_items(tw, plain, entries, 2), 0);
    /* 预清零契约对异源载荷同样生效。 */
    XQ_EQ_I64(entries[0].m_row, 0);
    XQ_EQ_I64(entries[0].m_column, 0);
    XQ_CHECK(entries[0].m_text == NULL);
    XQ_CHECK(entries[1].m_text == NULL);
    /* 空载荷 / NULL 载荷 / NULL 视图 ⇒ 0 条且不崩。 */
    XQ_EQ_I64(XListWidget_items(lw, NULL, entries, 2), 0);
    XQ_EQ_I64(XTableWidget_items(tw, NULL, entries, 2), 0);
    XQ_EQ_I64(XListWidget_items(NULL, plain, entries, 2), 0);
    XQ_EQ_I64(XTableWidget_items(NULL, plain, entries, 2), 0);
    XQ_EQ_I64(XListWidget_items(NULL, NULL, NULL, 0), 0);
    XQ_EQ_I64(XTableWidget_items(NULL, NULL, NULL, 0), 0);

    XClassDelete((XClass*)plain);
    XClassDelete((XClass*)lw);
    XClassDelete((XClass*)tw);
#else
    XQ_CHECK(true);
#endif /* XMIMEDATA_ON */
}

/* ==================== ② 视图 inputMethodQuery 转发当前编辑器 ==================== */

/**
 * @brief 编辑中：视图的 inputMethodQuery 转发当前临时编辑器（Qt 6.8
 *        qabstractitemview.cpp:890-911 的 currentEditor 分支）——周边文本
 *        取自编辑器（装载的是条目 EditRole 文本），非视图基类缺省。
 */
XQ_TEST(XViewResidual, viewInputMethodQueryForwardsEditor)
{
#if XINPUTMETHOD_ON
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XVariant* var;
    XRectF rectF;
    XQ_REQUIRE(v != NULL && m != NULL);

    XAbstractItemModel_setDimension(m, 3, 2);
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 0, "cell"));
    XAbstractItemView_setModel_base(v, m);
    XWidget_setGeometry((XWidget*)v, 0, 0, 240, 120);
    XAbstractItemView_setItemsEditable(v, true);
    /* 〔2026-12-11 第五波复核修复订正〕Qt 只在 `d->waitForIMCommit` 为真时
     * 才把查询转发当前编辑器（qabstractitemview.cpp:890-908）；该位缺省
     * false。旧用例没打开它却断言转发 ⇒ 锁的是「有编辑器就无条件转发」的
     * 旧行为。按 Qt 先置位，再验证转发。 */
    XAbstractItemView_setWaitForIMCommit(v, true);

    /* 未编辑：周边文本无承载（基类缺省 = 无效变体 NULL）。 */
    XQ_CHECK(XWidget_inputMethodQuery_base((const XWidget*)v,
                                           XInputMethodQuery_ImSurroundingText)
             == NULL);

    /* 编辑中：转发编辑器 ⇒ 周边文本 = 条目文本。
     * 〔2026-12-11 第五波复核修复订正〕Qt 的编辑器转发门是
     * `editorForIndex(currentIndex())`（qabstractitemview.cpp:893-898）——
     * 当前索引必须就是编辑格；旧用例没设当前索引（current=-1）就 edit，
     * 在 Qt 下也转不出去。先置当前索引再编辑。 */
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    XQ_CHECK(XAbstractItemView_edit(v, 0, 0));
    XQ_CHECK(XAbstractItemView_isEditing(v));
    var = XWidget_inputMethodQuery_base((const XWidget*)v,
                                        XInputMethodQuery_ImSurroundingText);
    XQ_CHECK_PTR(var);
    if (var) {
        const XString* text = XString_fromVariant_const(var);
        XQ_CHECK_PTR(text);
        if (text) XQ_EQ_STR(XString_toUtf8(text), "cell");
        XClassDelete((XClass*)var);
    }
    /* 光标矩形来自编辑器（正宽高），不是视图基类缺省的 (w/2,0,1,h)。 */
    var = XWidget_inputMethodQuery_base((const XWidget*)v,
                                        XInputMethodQuery_ImCursorRectangle);
    XQ_CHECK_PTR(var);
    if (var) {
        XQ_CHECK(xqVr_readRect(var, &rectF));
        XQ_CHECK(rectF.height > 0.0f);
        XClassDelete((XClass*)var);
    }

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
#else
    XQ_CHECK(true);
#endif /* XINPUTMETHOD_ON */
}

/* ==================== ③ SpinBox inputMethodQuery 取内嵌行编辑 ==================== */

/**
 * @brief XAbstractSpinBox 的 inputMethodQuery 取**内嵌行编辑**（Qt 6.8
 *        qabstractspinbox.cpp:732-745：先转发 d->edit，再按 ImHints 合并）。
 */
XQ_TEST(XViewResidual, spinBoxInputMethodQueryForwardsLineEdit)
{
#if XINPUTMETHOD_ON
    XAbstractSpinBox* spin = XAbstractSpinBox_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XLineEdit* edit;
    XVariant* boxValue;
    XVariant* editValue;
    XQ_REQUIRE(spin != NULL);

    XWidget_setGeometry((XWidget*)spin, 0, 0, 120, 24);
    edit = (XLineEdit*)XAbstractSpinBox_lineEdit(spin);
    XQ_CHECK_PTR(edit);
    if (!edit) {
        XClassDelete((XClass*)spin);
        return;
    }
    XLineEdit_setText(edit, "42");

    /* 周边文本：壳与内嵌行编辑给的是同一份（转发而非壳自身缺省）。 */
    boxValue = XWidget_inputMethodQuery_base((const XWidget*)spin,
                                             XInputMethodQuery_ImSurroundingText);
    editValue = XWidget_inputMethodQuery_base((const XWidget*)edit,
                                              XInputMethodQuery_ImSurroundingText);
    XQ_CHECK_PTR(boxValue);
    XQ_CHECK_PTR(editValue);
    if (boxValue && editValue) {
        const XString* a = XString_fromVariant_const(boxValue);
        const XString* b = XString_fromVariant_const(editValue);
        XQ_CHECK_PTR(a);
        XQ_CHECK_PTR(b);
        if (a) XQ_EQ_STR(XString_toUtf8(a), "42");
        if (a && b) XQ_EQ_STR(XString_toUtf8(a), XString_toUtf8(b));
    }
    if (boxValue) XClassDelete((XClass*)boxValue);
    if (editValue) XClassDelete((XClass*)editValue);

    XClassDelete((XClass*)spin);
#else
    XQ_CHECK(true);
#endif /* XINPUTMETHOD_ON */
}

/* ==================== ④ 委托基类 paint 真出墨 + 视图消费委托 ==================== */

/* 探针委托：派生自 XItemDelegate，覆写 Paint（记录调用事实）。
 * 结构体尾部追加字段（结构体初值铁律），m_base 必为首成员。 */
XCLASS_DEFINE_BEGING(XQVrProbeDelegate)
XCLASS_DEFINE_EXTEND_END(XQVrProbeDelegate, XItemDelegate)

typedef struct XQVrProbeDelegate
{
    XItemDelegate m_base;   /**< 基类；必须是第一个。 */
    int m_paintCalls;       /**< Paint 被调用次数。 */
    int m_lastRow;          /**< 最近一次行号。 */
    int m_lastCol;          /**< 最近一次列号。 */
} XQVrProbeDelegate;

/** @brief 探针 Paint：记录调用事实（不落墨，避免干扰像素取证）。 */
static void xqVr_probePaint(XItemDelegate* self, XPainter* painter,
                             XStyleOptionViewItem* option,
                             XAbstractItemView* view, int row, int col)
{
    XQVrProbeDelegate* probe = (XQVrProbeDelegate*)self;
    (void)painter;
    (void)option;
    (void)view;
    if (!probe) return;
    ++probe->m_paintCalls;
    probe->m_lastRow = row;
    probe->m_lastCol = col;
}

static XVtable* XQVrProbeDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQVrProbeDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_Paint, xqVr_probePaint);
    return XVTABLE_DEFAULT;
}

/**
 * @brief XItemDelegate 基类 paint 是**最小真实绘制**（Qt 6.8
 *        qitemdelegate.cpp:366-436 的 drawBackground/drawDisplay 子集）：
 *        离屏图上真的落墨（像素非零），不是空操作。
 */
XQ_TEST(XViewResidual, itemDelegateBasePaintPutsInk)
{
    XItemDelegate* d = XItemDelegate_create();
    XImage image;
    XPainter painter;
    XStyleOptionViewItem opt;
    bool began;
    int ink;
    XQ_REQUIRE(d != NULL);

    /* 缺省委托未覆写 Paint ⇒ 仍由视图自绘（判定口径不变）。 */
    XQ_CHECK(!XItemDelegate_paintOverridden(d));

    XImage_init_ex(&image, 64, 24, XImageFormat_ARGB32);
    XQ_CHECK(!XImage_isNull(&image));
    XImage_fill(&image, 0u);
    XPainter_init(&painter, NULL);
    began = XPainter_begin_image(&painter, &image);
    XQ_CHECK(began);
    if (began) {
        XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
        opt.m_base.m_rect = (XRect){ 2, 2, 60, 20 };
        opt.m_base.m_state = XStyleState_Enabled | XStyleState_Item;
        opt.m_base.m_text = "Ag";
        /* 背景色通道（BackgroundRole 纯色，option.m_backgroundColor）：
           缺省基类 paint 的第一子项（drawBackground）。 */
        opt.m_backgroundColor = 0xFF203040u;
        XItemDelegate_paint_base(d, &painter, &opt, NULL, 0, 0);
        /* 绘制结束不留裁剪（Qt 的 save/restore 语义）。 */
        XQ_CHECK(!XPainter_hasClipping(&painter));
        XPainter_end(&painter);
        XPainter_deinit(&painter);
    }
    /* 背景落墨 ⇒ 条目矩形内有非零像素。 */
    ink = xqVr_inkPixels(&image, 64, 24);
    XQ_CHECK(ink > 0);
    XQ_CHECK(XImage_pixel(&image, 4, 4) != 0u);
    XClassDeinit((XClass*)&image);

    XClassDelete((XClass*)d);
}

/**
 * @brief 基类 paint 的**文本**子项也落墨（option.m_text → 省略/对齐绘制）：
 *        与上一用例的「背景色通道」分开取证——背景通道证明 fillRect
 *        通路，文本通道证明 drawDisplay 通路。
 */
XQ_TEST(XViewResidual, itemDelegateBasePaintDrawsText)
{
    XItemDelegate* d = XItemDelegate_create();
    XImage image;
    XPainter painter;
    XStyleOptionViewItem opt;
    bool began;
    int ink;
    XQ_REQUIRE(d != NULL);

    XImage_init_ex(&image, 64, 24, XImageFormat_ARGB32);
    XQ_CHECK(!XImage_isNull(&image));
    XImage_fill(&image, 0u);
    XPainter_init(&painter, NULL);
    began = XPainter_begin_image(&painter, &image);
    XQ_CHECK(began);
    if (began) {
        XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
        opt.m_base.m_rect = (XRect){ 2, 2, 60, 20 };
        opt.m_base.m_state = XStyleState_Enabled | XStyleState_Item;
        opt.m_base.m_text = "Ag";
        XItemDelegate_paint_base(d, &painter, &opt, NULL, 0, 0);
        XPainter_end(&painter);
        XPainter_deinit(&painter);
    }
    ink = xqVr_inkPixels(&image, 64, 24);
    XQ_CHECK_MSG(ink > 0,
                 "基类 paint 的文本通道未落墨（非零像素数=%d）", ink);
    XClassDeinit((XClass*)&image);
    XClassDelete((XClass*)d);
}

/**
 * @brief 缺省 Paint 的**状态作用域**（Qt 6.8 qitemdelegate.cpp:376-378/435
 *        的 `painter->save()` … `painter->restore()`）：调用方的字体在
 *        绘制后**原样保留**——不得被 `XPainter_setFont(painter, NULL)`
 *        复位成默认字体（那是「默认字体」而非调用方原字体）。
 */
XQ_TEST(XViewResidual, itemDelegateBasePaintRestoresCallerFont)
{
    XItemDelegate* d = XItemDelegate_create();
    XImage image;
    XPainter painter;
    XStyleOptionViewItem opt;
    XFont callerFont;
    XFont otherFont;
    int beforeSize = 0;
    int afterSize = 0;
    bool began;
    XQ_REQUIRE(d != NULL);

    XFont_init(&callerFont);
    XFont_init(&otherFont);
    XFont_setFamily(&callerFont, "XFontCaller");
    XFont_setPointSize(&callerFont, 21);
    XFont_setFamily(&otherFont, "XFontOther");
    XFont_setPointSize(&otherFont, 33);

    XImage_init_ex(&image, 64, 24, XImageFormat_ARGB32);
    XQ_CHECK(!XImage_isNull(&image));
    XImage_fill(&image, 0u);
    XPainter_init(&painter, NULL);
    began = XPainter_begin_image(&painter, &image);
    XQ_CHECK(began);
    if (began) {
        /* 调用方先把自己的字体装到绘制器上。 */
        XPainter_setFont(&painter, &callerFont);
        if (XPainter_font(&painter))
            beforeSize = XFont_pointSize(XPainter_font(&painter));
        XQ_EQ_I64(beforeSize, 21);
        XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
        opt.m_base.m_rect = (XRect){ 2, 2, 60, 20 };
        opt.m_base.m_state = XStyleState_Enabled | XStyleState_Item;
        opt.m_base.m_text = "Ag";
        /* option 带**另一种**字号/字体的字体：若缺省 Paint 用
         * setFont(NULL) 复位，绘制器字体会变成默认字体（字号变掉）⇒
         * 本断言抓得到（Qt 的 save/restore 会复原调用方字体）。 */
        opt.m_font = &otherFont;
        XItemDelegate_paint_base(d, &painter, &opt, NULL, 0, 0);
        if (XPainter_font(&painter))
            afterSize = XFont_pointSize(XPainter_font(&painter));
        XQ_EQ_I64(afterSize, 21);   /* 调用方原字号仍在（未被复位/替换）。 */
        XQ_CHECK(afterSize != 33);  /* 未残留 option 字体。 */
        XPainter_end(&painter);
        XPainter_deinit(&painter);
    }
    XClassDeinit((XClass*)&image);
    XClassDeinit((XClass*)&callerFont);
    XClassDeinit((XClass*)&otherFont);
    XClassDelete((XClass*)d);
}

/**
 * @brief 视图绘制路径**真的消费委托**：XTableView 装上覆写 Paint 的派生
 *        委托 ⇒ 离屏 grab 时该委托的 Paint 必被调用（Qt 6.8
 *        qabstractitemview.cpp:4452-4460 的 delegate 参与路径）；换回
 *        缺省委托 ⇒ 委托不再被调用（视图自绘接管，像素零漂移口径）。
 */
XQ_TEST(XViewResidual, viewPaintPathConsumesDelegate)
{
    XWidget* host = XWidget_create(NULL, 0);
    XTableView* view;
    XAbstractItemModel* model = NULL;
    XQVrProbeDelegate probe;
    XImage* shot;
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
        XAbstractItemView_setModel_base(&view->m_base, model);
    }

    /* ① 装上覆写 Paint 的探针委托 ⇒ 视图绘制路径真的调用它。 */
    XItemDelegate_init(&probe.m_base);
    XClassSetVtable(&probe, XQVrProbeDelegate);
    probe.m_paintCalls = 0;
    XAbstractItemView_setItemDelegate(&view->m_base, &probe.m_base);
    XQ_CHECK(XAbstractItemView_resolveDelegate(&view->m_base, 0, 0) ==
             &probe.m_base);
    XQ_CHECK(XItemDelegate_paintOverridden(&probe.m_base));
    shot = XWidget_grab((const XWidget*)view);
    XQ_CHECK_PTR(shot);
    if (shot) XClassDelete((XClass*)shot);
    XQ_CHECK_MSG(probe.m_paintCalls > 0,
                 "视图绘制路径未消费委托（Paint 调用数=%d）",
                 probe.m_paintCalls);
    XQ_CHECK(probe.m_lastRow >= 0);
    XQ_CHECK(probe.m_lastCol >= 0);

    /* ② 换回缺省委托 ⇒ 未覆写 Paint ⇒ 委托不再被调用（视图自绘接管）。 */
    XAbstractItemView_setItemDelegate(&view->m_base, NULL);
    {
        XItemDelegate* dflt = XAbstractItemView_resolveDelegate(&view->m_base,
                                                               0, 0);
        XQ_CHECK_PTR(dflt);
        if (dflt) XQ_CHECK(!XItemDelegate_paintOverridden(dflt));
    }
    probe.m_paintCalls = 0;
    shot = XWidget_grab((const XWidget*)view);
    if (shot) XClassDelete((XClass*)shot);
    XQ_EQ_I64(probe.m_paintCalls, 0);

    XClassDeinit((XClass*)&probe);
    if (model) XClassDelete((XClass*)model);
    XClassDelete((XClass*)host);   /* 级联释放 view。 */
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
