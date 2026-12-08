/**
 * @file       XItemDelegateAlignTest.c
 * @brief      XItemDelegate × Qt 6.8 QAbstractItemDelegate 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/
 *               qabstractitemdelegate.h：虚函数 createEditor/destroyEditor/
 *               setEditorData/setModelData/updateEditorGeometry 与信号
 *               commitData/closeEditor/sizeHintChanged、枚举 EndEditHint；
 *             - Qt 源码 qabstractitemdelegate.cpp:237-241 —— 缺省
 *               destroyEditor 即 `editor->deleteLater();`（本库对应
 *               XObject_deleteLater，见 XItemDelegate.c 的缺省虚槽）；
 *             - 本库口头契约（XItemDelegate.h）：编辑器以视图为父控件、
 *               所有权移交视图；委托为借用承载（视图不析构用户委托）。
 *
 *             覆盖：缺省/空参安全性、编辑器全生命周期（create →
 *             setEditorData → updateEditorGeometry → setModelData →
 *             destroyEditor）、commitData/closeEditor/sizeHintChanged
 *             三信号、编辑器随视图父析构的所有权关系，以及 **B25 批**
 *             缺省 sizeHint 的 Qt 口径（真实尺寸而非 0×0 哨兵：非零/量级、
 *             SizeHintRole **模型 role 13 真消费**、文本变化刷新、装饰计入）。
 *             **[A 批 2026-12-03]** 新增非行编辑工厂编辑器（XSpinBox/
 *             XCheckBox/XDateEdit）的 setEditorData 初值装载 + setModelData
 *             回写锁（对齐 qitemdelegate.cpp:498-533 的 userProperty 反射，
 *             本机 Qt6.8.0 QVariant::toString 探针定格式串）。
 * @note       C99；委托/视图/条目全部释放，漏删即运行器判 `[LEAK]`。
 *             destroyEditor 走延迟销毁：用例内先 processEvents 排空
 *             延迟删除事件，再删视图，避免悬垂投递。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include <stdio.h>   /* snprintf：构造 Qt QVariant::toString 口径的期望文本。 */

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XItemDelegate.h"
#include "XTableWidget.h"
#include "XTableView.h"
#include "XAbstractItemModel.h"
#include "XAbstractItemView.h"
#include "XLineEdit.h"
#include "XWidget.h"
#include "XItemEditorFactory.h"
#include "XSpinBox.h"
#include "XCheckBox.h"
#include "XDateEdit.h"
#include "XTimeEdit.h"
#include "XDateTimeEdit.h"
#include "XDate.h"
#include "XTime.h"
#include "XDateTime.h"
#include "XCoreApplication.h"
#include "XEventLoop.h"
#include "XFont.h"
#include "XPainter.h"
#include "XPixmap.h"
#include "XIcon.h"
#include "XStyleOption.h"

/* ==================== 信号探针 ==================== */

static int g_idCommitHits;   /**< commitData 命中次数。 */
static int g_idCloseHits;    /**< closeEditor 命中次数。 */
static int g_idCloseHint;    /**< closeEditor 的 EndEditHint 载荷。 */
static int g_idHintHits;     /**< sizeHintChanged 命中次数。 */
static int g_idHintRow;      /**< sizeHintChanged 的行载荷。 */
static int g_idHintCol;      /**< sizeHintChanged 的列载荷。 */

/** @brief commitData(editor) 槽。 */
static void xqId_commitSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_idCommitHits;
}

/** @brief closeEditor(editor,hint) 槽。 */
static void xqId_closeSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_idCloseHits;
    if (!args) return;
    XVarList_args_2(args, XWidget*, editor, int, hint);
    (void)editor;
    g_idCloseHint = hint;
}

/** @brief sizeHintChanged(row,col) 槽。 */
static void xqId_hintSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_idHintHits;
    if (!args) return;
    XVarList_args_2(args, int, row, int, col);
    g_idHintRow = row;
    g_idHintCol = col;
}

/* ==================== 缺省/空参安全 ==================== */

/** @brief 给 (row,col) 写一条角色数据（GAP-05 角色通道；V1 SizeHintRole 用）。 */
static bool xqId_writeRole(XAbstractItemModel* m, int row, int col, int role,
                           const char* utf8)
{
    XMap* map = XMap_create(sizeof(int), sizeof(const XString*), Xint_compare);
    XString* v = utf8 ? XString_create_utf8(utf8) : NULL;
    bool ok;
    if (!map) {
        if (v) XClassDelete((XClass*)v);
        return false;
    }
    XMap_insert_base((XMapBase*)map, &role, &v);
    ok = XAbstractItemModel_setItemData(m, row, col, map);
    if (v) XClassDelete((XClass*)v);
    XClassDelete((XClass*)map);
    return ok;
}

/** @brief 缺省构造与空参调用安全（Qt：基类 createEditor 返回 nullptr）。 */
XQ_TEST(XItemDelegate, defaults)
{
    XItemDelegate* d = XItemDelegate_create();
    XQ_REQUIRE(d != NULL);

    /* 无视图 ⇒ 无法承载编辑器父控件，缺省虚槽返回 NULL（Qt 基类
     * QAbstractItemDelegate::createEditor 亦返回 nullptr）。 */
    XQ_CHECK(XItemDelegate_createEditor_base(d, NULL, 0, 0) == NULL);
    /* 空参不崩溃（setEditorData/setModelData/updateEditorGeometry/
     * destroyEditor 均按空操作收口；入口一律 _base，2026-11-14 定案）。 */
    XItemDelegate_setEditorData_base(d, NULL, NULL, 0, 0);
    XItemDelegate_setModelData_base(d, NULL, NULL, 0, 0);
    XItemDelegate_updateEditorGeometry_base(d, NULL, NULL);
    XItemDelegate_destroyEditor_base(d, NULL);
    XQ_CHECK(true);

    XClassDelete((XClass*)d);
}

/* ==================== 编辑器全生命周期（集成关系） ==================== */

/** @brief create→setEditorData→updateEditorGeometry→setModelData→destroy。 */
XQ_TEST(XItemDelegate, editorLifecycle)
{
    XTableWidget* view = XTableWidget_create(NULL, 0);
    XItemDelegate* d = XItemDelegate_create();
    XWidget* editor;
    XRect rect;
    XRect got;
    XQ_REQUIRE(view != NULL && d != NULL);

    XTableWidget_setRowCount(view, 2);
    XTableWidget_setColumnCount(view, 2);
    XTableWidget_setItem(view, 0, 0,
        XTableWidgetItem_create_utf8("hello", XTableWidgetItem_Type));
    XQ_REQUIRE(XTableWidget_item(view, 0, 0) != NULL);

    /* 创建：缺省路径造内嵌行编辑器，父控件 = 视图（Qt createEditor 的
     * parent 约定；编辑器生命周期归视图）。 */
    editor = XItemDelegate_createEditor_base(d, (XAbstractItemView*)view, 0, 0);
    XQ_CHECK_PTR(editor);
    XQ_REQUIRE(editor != NULL);
    XQ_CHECK(XWidget_parentWidget(editor) == (XWidget*)view);

    /* 装载初值：EditRole 文本 + 全选（对标 QExpandingLineEdit）。 */
    XItemDelegate_setEditorData_base(d, editor, (XAbstractItemView*)view, 0, 0);
    XQ_EQ_STR(XLineEdit_text((XLineEdit*)editor), "hello");
    XQ_CHECK(XLineEdit_hasSelectedText((XLineEdit*)editor));

    /* 几何：整格摆放（对标 option.rect）。 */
    rect.x = 5;
    rect.y = 7;
    rect.width = 60;
    rect.height = 22;
    XItemDelegate_updateEditorGeometry_base(d, editor, &rect);
    got = XWidget_geometry(editor);
    XQ_CHECK(got.x == 5 && got.y == 7 && got.width == 60 && got.height == 22);

    /* 回写：编辑器文本经 EditRole 通路进模型（视图 itemText 读回）。 */
    XLineEdit_setText((XLineEdit*)editor, "world");
    XItemDelegate_setModelData_base(d, editor, (XAbstractItemView*)view, 0, 0);
    XQ_EQ_STR(XTableWidgetItem_text_toUtf8(XTableWidget_item(view, 0, 0)),
              "world");

    /* 销毁：缺省 destroyEditor 延迟销毁（Qt deleteLater 同款）；
     * 先排空延迟事件再删视图，避免悬垂投递。 */
    XItemDelegate_destroyEditor_base(d, editor);
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);

    XClassDelete((XClass*)d);
    XClassDelete((XClass*)view);
}

/* ==================== 三信号 ==================== */

/** @brief commitData / closeEditor / sizeHintChanged 发射与载荷。 */
XQ_TEST(XItemDelegate, signals)
{
    XTableWidget* view = XTableWidget_create(NULL, 0);
    XItemDelegate* d = XItemDelegate_create();
    XWidget* editor;
    XQ_REQUIRE(view != NULL && d != NULL);
    XTableWidget_setRowCount(view, 1);
    XTableWidget_setColumnCount(view, 1);
    XTableWidget_setItem(view, 0, 0,
        XTableWidgetItem_create_utf8("abc", XTableWidgetItem_Type));
    editor = XItemDelegate_createEditor_base(d, (XAbstractItemView*)view, 0, 0);
    XQ_REQUIRE(editor != NULL);

    g_idCommitHits = 0;
    g_idCloseHits = 0;
    g_idCloseHint = -9;
    g_idHintHits = 0;
    g_idHintRow = -9;
    g_idHintCol = -9;
    XObject_connect((XObject*)d, XSignal(XItemDelegate_commitData_signal),
                      (XObject*)d, xqId_commitSlot, XConnectionType_Direct);
    XObject_connect((XObject*)d, XSignal(XItemDelegate_closeEditor_signal),
                      (XObject*)d, xqId_closeSlot, XConnectionType_Direct);
    XObject_connect((XObject*)d,
                      XSignal(XItemDelegate_sizeHintChanged_signal),
                      (XObject*)d, xqId_hintSlot, XConnectionType_Direct);

    /* 提交链：commitData → closeEditor(RevertModelCache 分支的放弃提示)；
     * 这里按框架既有口径手动发射两信号验证载荷（真实发射点在编辑器
     * 键/失焦处理器里，见 XItemDelegate.c 的 VXItemLineEditor_*）。 */
    (void)XItemDelegate_commitData_signal(d, editor);
    XQ_EQ_I64(g_idCommitHits, 1);
    (void)XItemDelegate_closeEditor_signal(
        d, editor, XItemDelegateEndEditHint_RevertModelCache);
    XQ_EQ_I64(g_idCloseHits, 1);
    XQ_EQ_I64(g_idCloseHint, (int)XItemDelegateEndEditHint_RevertModelCache);

    /* sizeHintChanged：缺省 setModelData 完成回写后发射（行/列载荷 = 目标格）。 */
    (void)XItemDelegate_setModelData_base(d, editor, (XAbstractItemView*)view, 0, 0);
    XQ_EQ_I64(g_idHintHits, 1);
    XQ_EQ_I64(g_idHintRow, 0);
    XQ_EQ_I64(g_idHintCol, 0);

    XItemDelegate_destroyEditor_base(d, editor);
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    XClassDelete((XClass*)d);
    XClassDelete((XClass*)view);
}

/* ==================== 父子所有权 ==================== */

/** @brief 编辑器是视图子控件：不显式 destroy 也随视图析构。 */
XQ_TEST(XItemDelegate, parentOwnership)
{
    XTableWidget* view = XTableWidget_create(NULL, 0);
    XItemDelegate* d = XItemDelegate_create();
    XWidget* editor;
    XQ_REQUIRE(view != NULL && d != NULL);
    XTableWidget_setRowCount(view, 1);
    XTableWidget_setColumnCount(view, 1);
    XTableWidget_setItem(view, 0, 0,
        XTableWidgetItem_create_utf8("x", XTableWidgetItem_Type));

    editor = XItemDelegate_createEditor_base(d, (XAbstractItemView*)view, 0, 0);
    XQ_REQUIRE(editor != NULL);
    XQ_CHECK(XWidget_isAncestorOf((XWidget*)view, editor));
    /* 委托为借用承载、编辑器归视图：先删委托（不影响编辑器），再删视图
     * 带走编辑器；漏删即判 [LEAK]。 */
    XClassDelete((XClass*)d);
    XClassDelete((XClass*)view);
}

/* ==================== B25 批：缺省 sizeHint 对齐 Qt 6.8 QItemDelegate ==================== */

/*
 * 探针委托：只覆写 SizeHint（验证「用户自定义委托的覆写槽」不受缺省
 * 实现影响——既有 0×0 覆写用例零回归）。结构体尾部追加字段（初值铁律），
 * m_base 必为首成员。
 */
XCLASS_DEFINE_BEGING(XQIdSizeProbeDelegate)
XCLASS_DEFINE_EXTEND_END(XQIdSizeProbeDelegate, XItemDelegate)

typedef struct XQIdSizeProbeDelegate
{
    XItemDelegate m_base;    /**< 基类；必须是第一个。 */
    XSize m_hint;            /**< 覆写槽返回的尺寸。 */
    int m_calls;             /**< 覆写槽被调次数。 */
} XQIdSizeProbeDelegate;

/** @brief 探针 SizeHint：记录调用并返回预设尺寸。 */
static XSize xqId_sizeProbeSizeHint(XItemDelegate* self,
                                    XStyleOptionViewItem* option,
                                    XAbstractItemView* view, int row, int col)
{
    XQIdSizeProbeDelegate* probe = (XQIdSizeProbeDelegate*)self;
    (void)option;
    (void)view;
    (void)row;
    (void)col;
    if (probe) ++probe->m_calls;
    return probe ? probe->m_hint : (XSize){ 0, 0 };
}

static XVtable* XQIdSizeProbeDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQIdSizeProbeDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_SizeHint, xqId_sizeProbeSizeHint);
    return XVTABLE_DEFAULT;
}

/**
 * @brief 缺省 sizeHint：对有文本项返回**非零真实尺寸**，量级 = 文本尺寸。
 *
 * **Qt 6.8 依据**（qitemdelegate.cpp:448-462）：
 * ```cpp
 * QSize QItemDelegate::sizeHint(const QStyleOptionViewItem &option,
 *                               const QModelIndex &index) const
 * {
 *     QVariant value = index.data(Qt::SizeHintRole);
 *     if (value.isValid())
 *         return qvariant_cast<QSize>(value);
 *     QRect decorationRect = rect(option, index, Qt::DecorationRole);
 *     QRect checkRect = rect(option, index, Qt::CheckStateRole);
 *     QRect displayRect = d->displayRect(index, option, decorationRect, checkRect);
 *     doLayout(option, &checkRect, &decorationRect, &displayRect, true);
 *     return (decorationRect|displayRect|checkRect).size();
 * }
 * ```
 * 即「① SizeHintRole 优先 → ② 否则布局三矩形后返回并集尺寸」，**不是
 * 0×0**。本机 Qt 6.8.0 探针真值（offscreen；探针为一次性临时源码，用完
 * 即删，复现命令：`g++ -fPIC probe.cpp -o probe $(pkg-config --cflags
 * --libs Qt6Widgets)` + `QT_QPA_PLATFORM=offscreen ./probe`，探针内容：
 * QItemDelegate/QStyledItemDelegate 对 QStandardItemModel 的 DisplayRole
 * 文本取 sizeHint，并分别测带 SizeHintRole / 带 16×16 图标两项）：
 *   样式 fusion、PM_FocusFrameHMargin=2（⇒ Qt 的 textMargin=3）、
 *   QFontMetrics::height()=17（ascent 14 + descent 3）、
 *   horizontalAdvance("Hello")=29；Qt 内部 QTextLayout 的行高/自然宽为
 *   18/30 ⇒
 *   QItemDelegate::sizeHint("Hello")      = 30 + 4×textMargin = **42×18**
 *   QStyledItemDelegate::sizeHint("Hello") = 30 + 2×textMargin = **36×18**
 *   带 SizeHintRole(123,45)                = **123×45**（直接返回该尺寸）
 *   带 16×16 图标                          = **64×18**
 * ⇒ 缺省槽必须返回**非零**尺寸；框架口径是**内容**尺寸（宽 = 文本自然宽，
 *    样式边距由视图侧叠加——见 XItemDelegate.h 的 sizeHint_base @note ②）。
 */
XQ_TEST(XItemDelegate, defaultSizeHintIsRealSize)
{
    XItemDelegate* d = XItemDelegate_create();
    XFont font;
    XStyleOptionViewItem opt;
    XSize sh;
    int textW;
    int lineH;

    XQ_REQUIRE(d != NULL);
    XFont_init(&font);
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    opt.m_base.m_rect = (XRect){ 0, 0, 200, 24 };
    opt.m_base.m_text = "Hello";
    opt.m_font = &font;

    textW = XPainter_textWidth(&font, "Hello");
    lineH = XPainter_textAscent(&font) + XPainter_textDescent(&font);
    XQ_CHECK_MSG(textW > 0 && lineH > 0,
                 "测试前提：字体度量应非零（w=%d h=%d）", textW, lineH);

    sh = XItemDelegate_sizeHint_base(d, &opt, NULL, 0, 0);
    /* ① 非零（Qt 恒返回真值，不是 0×0 哨兵）。 */
    XQ_CHECK_MSG(sh.width > 0 && sh.height > 0,
                 "缺省 sizeHint 应为非零真实尺寸（w=%d h=%d）",
                 sh.width, sh.height);
    /* ② 宽 = 文本自然宽（内容尺寸；Qt 侧另含 4×textMargin 的样式边距，
     *    本框架由视图侧叠加单元格内边距，见 sizeHint_base @note ②）。 */
    XQ_EQ_I64(sh.width, textW);
    /* ③ 高 = 字体行高（ascent+descent，与 XTableView/XTreeView 的行高
     *    口径同源，见 XTableView.c 的 xtv_measureRowContentHeight）。 */
    XQ_EQ_I64(sh.height, lineH);
    /* ④ 量级 = 文本尺寸（不是 0，也不是天文数字）：宽度落在
     *    [文本宽, 文本宽 + 2×文本内边距] 区间内。 */
    XQ_CHECK_MSG(sh.width >= textW &&
                 sh.width <= textW + 2 * XITEMDELEGATE_TEXT_HMARGIN,
                 "sizeHint 宽应与文本尺寸同量级（sh=%d text=%d）",
                 sh.width, textW);

    XClassDeinit((XClass*)&font);
    XClassDelete((XClass*)d);
}

/**
 * @brief SizeHintRole **真消费**（视图消费端接线锁，2026-11-24 V1）。
 *
 * 依据：Qt 6.8 `QItemDelegate::sizeHint`（qitemdelegate.cpp:448-462）首段
 * `QVariant value = index.data(Qt::SizeHintRole); if (value.isValid())
 * return qvariant_cast<QSize>(value);` ⇒ 「模型声明的尺寸**直接返回**」，
 * 不再做文本/装饰布局。本库模型 role 通道只承载 XString ⇒ 尺寸以文本
 * `"宽x高"` 编码（委托 `xiid_parseSizeHintText` 解析）。
 *
 * 本用例锁四件事：① 未写 role 13 ⇒ 布局分支（文本自然宽）；② 写
 * `"123x45"` ⇒ 委托**直接**返回 123×45（且经视图
 * `sizeHintForRow/sizeHintForColumn` 同值可见 ⇒ 行高/列宽测算路径真消费）；
 * ③ 畸形文本（"abc"/"12"/"-3x4"）回落布局分支，不冒充尺寸；④ 无视图
 * （模型不可达）⇒ 回落布局分支。
 */
XQ_TEST(XItemDelegate, sizeHintConsumesModelSizeHintRole)
{
    XAbstractItemView* view = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XItemDelegate* d = XItemDelegate_create();
    XFont font;
    XStyleOptionViewItem opt;
    XSize sh;
    int textW;

    XQ_REQUIRE(view != NULL && model != NULL && d != NULL);
    XAbstractItemModel_setDimension(model, 2, 2);
    XAbstractItemModel_setData_2(model, 0, 0, "Hello");
    XAbstractItemView_setModel_base(view, model);
    XFont_init(&font);
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    opt.m_base.m_rect = (XRect){ 0, 0, 200, 24 };
    opt.m_base.m_text = "Hello";
    opt.m_font = &font;
    textW = XPainter_textWidth(&font, "Hello");
    XQ_CHECK_MSG(textW > 0, "测试前提：字体度量应非零（w=%d）", textW);

    /* ① 未写 role 13 ⇒ 布局分支（宽 = 文本自然宽）。 */
    XQ_CHECK(XAbstractItemModel_dataRole(model, 0, 0,
                                         XItemDataRole_SizeHintRole) == NULL);
    sh = XItemDelegate_sizeHint_base(d, &opt, view, 0, 0);
    XQ_EQ_I64(sh.width, textW);

    /* ② 写 role 13 "123x45" ⇒ 直接返回模型声明尺寸（不经文本布局）。 */
    XQ_CHECK(xqId_writeRole(model, 0, 0, XItemDataRole_SizeHintRole,
                            "123x45"));
    sh = XItemDelegate_sizeHint_base(d, &opt, view, 0, 0);
    XQ_EQ_I64(sh.width, 123);
    XQ_EQ_I64(sh.height, 45);
    /* 视图行高/列宽测算路径同源消费（sizeHintForRow/Column 逐格问委托）。 */
    XQ_EQ_I64(XAbstractItemView_sizeHintForRow(view, 0), 45);
    XQ_EQ_I64(XAbstractItemView_sizeHintForColumn(view, 0), 123);
    /* 空白容错：两侧空白与 'X' 分隔同样识别。 */
    XQ_CHECK(xqId_writeRole(model, 0, 0, XItemDataRole_SizeHintRole,
                            " 7 X 9 "));
    sh = XItemDelegate_sizeHint_base(d, &opt, view, 0, 0);
    XQ_CHECK(sh.width == 7 && sh.height == 9);
    /* (0,0) 是有效尺寸（Qt QSize::isValid() 的 w>=0 && h>=0）。 */
    XQ_CHECK(xqId_writeRole(model, 0, 0, XItemDataRole_SizeHintRole, "0x0"));
    sh = XItemDelegate_sizeHint_base(d, &opt, view, 0, 0);
    XQ_CHECK(sh.width == 0 && sh.height == 0);

    /* ③ 畸形文本：回落布局分支（不冒充尺寸、不返回 0×0）。 */
    XQ_CHECK(xqId_writeRole(model, 0, 0, XItemDataRole_SizeHintRole, "abc"));
    sh = XItemDelegate_sizeHint_base(d, &opt, view, 0, 0);
    XQ_EQ_I64(sh.width, textW);
    XQ_CHECK(xqId_writeRole(model, 0, 0, XItemDataRole_SizeHintRole, "12"));
    sh = XItemDelegate_sizeHint_base(d, &opt, view, 0, 0);
    XQ_EQ_I64(sh.width, textW);
    XQ_CHECK(xqId_writeRole(model, 0, 0, XItemDataRole_SizeHintRole, "-3x4"));
    sh = XItemDelegate_sizeHint_base(d, &opt, view, 0, 0);
    XQ_EQ_I64(sh.width, textW);
    XQ_CHECK(xqId_writeRole(model, 0, 0, XItemDataRole_SizeHintRole,
                            "12x34x56"));
    sh = XItemDelegate_sizeHint_base(d, &opt, view, 0, 0);
    XQ_EQ_I64(sh.width, textW);

    /* ④ 无视图 ⇒ 模型 role 不可达 ⇒ 布局分支（与旧口径一致）。 */
    XQ_CHECK(xqId_writeRole(model, 0, 0, XItemDataRole_SizeHintRole,
                            "123x45"));
    sh = XItemDelegate_sizeHint_base(d, &opt, NULL, 0, 0);
    XQ_EQ_I64(sh.width, textW);

    XClassDeinit((XClass*)&font);
    XClassDelete((XClass*)view);
    XClassDelete((XClass*)model);
    XClassDelete((XClass*)d);
}

/**
 * @brief 文本变化后尺寸刷新（sizeHint 随条目文本变化）。
 *
 * 依据：Qt 的 sizeHint 是 index 数据的**纯函数**——每次调用都重新取
 * `index.data(Qt::DisplayRole)` 并重排文本（qitemdelegate.cpp:416-421 的
 * displayRect 取数 + :448-462 的 sizeHint）⇒ 文本变 ⇒ 尺寸变。框架等价
 * 物：option 未带文本时，委托经**视图**取模型 DisplayRole 文本（Qt 走
 * index，框架走 (view,row,col)）。
 */
XQ_TEST(XItemDelegate, defaultSizeHintFollowsTextChange)
{
    XTableView* view = XTableView_create(NULL, 0);
    XAbstractItemModel* model = XAbstractItemModel_create();
    XItemDelegate* d = XItemDelegate_create();
    XFont font;
    XStyleOptionViewItem opt;
    XSize sh1;
    XSize sh2;

    XQ_REQUIRE(view != NULL && model != NULL && d != NULL);
    XWidget_setGeometry((XWidget*)view, 0, 0, 300, 100);
    XAbstractItemModel_setDimension(model, 1, 1);
    XAbstractItemModel_setData_2(model, 0, 0, "Hi");
    XAbstractItemView_setModel_base(&view->m_base, model);
    XFont_init(&font);

    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    opt.m_base.m_rect = (XRect){ 0, 0, 300, 24 };
    opt.m_font = &font;   /* option 不带文本 ⇒ 走视图取模型文本。 */

    sh1 = XItemDelegate_sizeHint_base(d, &opt, &view->m_base, 0, 0);
    XQ_CHECK_MSG(sh1.width > 0, "首测 sizeHint 宽应为正（w=%d）", sh1.width);

    /* 文本变长 ⇒ 尺寸变大（Qt：sizeHint 每次重取 index 数据）。 */
    XAbstractItemModel_setData_2(model, 0, 0, "Hello World");
    sh2 = XItemDelegate_sizeHint_base(d, &opt, &view->m_base, 0, 0);
    XQ_CHECK_MSG(sh2.width > sh1.width,
                 "文本变长后 sizeHint 宽应变大（sh1=%d sh2=%d）",
                 sh1.width, sh2.width);
    XQ_EQ_I64(sh2.width, XPainter_textWidth(&font, "Hello World"));

    XClassDeinit((XClass*)&font);
    XClassDelete((XClass*)d);      /* 委托是堆对象：必须释放（漏删即 [LEAK]）。 */
    XClassDelete((XClass*)model);
    XClassDelete((XClass*)view);
}

/**
 * @brief 装饰计入尺寸（与缺省 Paint 的装饰占位同源）+ 空文本口径。
 *
 * 依据：Qt 的 sizeHint 把 DecorationRole 的矩形计入并集
 * （qitemdelegate.cpp:454-462：`rect(option,index,DecorationRole)` +
 * `doLayout` 后 `(decorationRect|displayRect|checkRect).size()`）；本机
 * Qt 6.8.0 探针：16×16 图标 + "Hello" ⇒ **64×18**（比纯文本 42×18 宽
 * 22 = 图标宽 16 + 两侧 textMargin）。
 * 框架口径：装饰占位宽 = 图标宽 + 间隙（4px，与缺省 Paint 的
 * `contentX += dw + 4` 同源同参，见 XItemDelegate.c 的 XIID_DECO_GAP），
 * 高度取图标高与字体行高的较大者。
 * 空文本：宽 0、高仍为字体行高（Qt 的 doLayout 同样给无文本项字体行高：
 * `if (textRect->height() == 0 && (!hasPixmap || !hint)) textRect->setHeight(
 * option.fontMetrics.height());`，qitemdelegate.cpp:817-819）。
 */
XQ_TEST(XItemDelegate, defaultSizeHintCountsDecoration)
{
    XItemDelegate* d = XItemDelegate_create();
    XFont font;
    XStyleOptionViewItem opt;
    XPixmap pixmap;
    XIcon icon;
    XSize plain;
    XSize deco;
    int textW;

    XQ_REQUIRE(d != NULL);
    XFont_init(&font);
    XPixmap_init_ex(&pixmap, 16, 16);
    XPixmap_fill(&pixmap, 0xFF0000FFu);
    XIcon_init(&icon);
    XIcon_addPixmap(&icon, &pixmap, XIconMode_Normal, XIconState_Off);
    XQ_CHECK(!XIcon_isNull(&icon));

    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    opt.m_base.m_rect = (XRect){ 0, 0, 200, 24 };
    opt.m_base.m_text = "Hello";
    opt.m_font = &font;
    textW = XPainter_textWidth(&font, "Hello");

    /* 纯文本：无装饰占位。 */
    plain = XItemDelegate_sizeHint_base(d, &opt, NULL, 0, 0);
    XQ_EQ_I64(plain.width, textW);

    /* 带装饰：占位宽 = 图标宽 16 + 间隙 4（与绘制同源）。 */
    opt.m_icon = &icon;
    opt.m_decorationSize = (XSize){ 16, 16 };
    deco = XItemDelegate_sizeHint_base(d, &opt, NULL, 0, 0);
    XQ_EQ_I64(deco.width, textW + 16 + 4);
    XQ_EQ_I64(deco.height, plain.height);

    /* 空文本：宽 0、高仍为字体行高（Qt 口径：doLayout 给无文本项字体行高）。 */
    opt.m_icon = NULL;
    opt.m_base.m_text = "";
    {
        XSize empty = XItemDelegate_sizeHint_base(d, &opt, NULL, 0, 0);
        XQ_EQ_I64(empty.width, 0);
        XQ_EQ_I64(empty.height, plain.height);
    }

    XClassDeinit((XClass*)&icon);
    XClassDeinit((XClass*)&pixmap);
    XClassDeinit((XClass*)&font);
    XClassDelete((XClass*)d);
}

/**
 * @brief 覆写槽优先：用户自定义委托的 SizeHint 覆写不被缺省实现顶掉。
 *
 * 依据：Qt 的 sizeHint 是**虚函数**（qitemdelegate.h:36-37），派生类覆写
 * 后视图只问派生实现（qitemdelegate.cpp:448-462 是基类实现）。框架等价
 * 物：`XItemDelegate_sizeHint_base` 走虚表分派（XItemDelegate.c 的
 * sizeHint_base），覆写槽返回什么就是什么——既有 0×0 覆写用例零回归。
 */
XQ_TEST(XItemDelegate, overriddenSizeHintStillWins)
{
    XQIdSizeProbeDelegate probe;
    XFont font;
    XStyleOptionViewItem opt;
    XSize sh;

    XQ_REQUIRE(true);
    XItemDelegate_init(&probe.m_base);
    XClassSetVtable(&probe, XQIdSizeProbeDelegate);
    probe.m_hint = (XSize){ 137, 11 };
    probe.m_calls = 0;
    XFont_init(&font);
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    opt.m_base.m_rect = (XRect){ 0, 0, 200, 24 };
    opt.m_base.m_text = "Hello";
    opt.m_font = &font;

    sh = XItemDelegate_sizeHint_base(&probe.m_base, &opt, NULL, 0, 0);
    XQ_EQ_I64(probe.m_calls, 1);
    XQ_EQ_I64(sh.width, 137);
    XQ_EQ_I64(sh.height, 11);

    /* 覆写槽返回 0×0 ⇒ 仍返回 0×0（视图侧 `if (sh.width > content)` 不
     * 干预，与 Qt 的「派生实现说什么就是什么」一致）。 */
    probe.m_hint = (XSize){ 0, 0 };
    sh = XItemDelegate_sizeHint_base(&probe.m_base, &opt, NULL, 0, 0);
    XQ_EQ_I64(probe.m_calls, 2);
    XQ_EQ_I64(sh.width, 0);
    XQ_EQ_I64(sh.height, 0);

    XClassDeinit((XClass*)&font);
    XClassDeinit((XClass*)&probe);
}

/* ==================== [A 批 2026-12-03] 非行编辑工厂编辑器初值/回写 ==================== */

/*
 * 依据（Qt 6.8 本机源码 /home/xinyue/Qt-src/6.8.3/...）：
 *   qitemdelegate.cpp:498-509 setEditorData 用 editor->metaObject()->
 *   userProperty().name() → editor->setProperty(n, v)；:521-533 setModelData
 *   从 editor property 取 → model->setData(index, ..., EditRole)。
 *   Qt 6.8.0 offscreen QVariant::toString 探针：Int→十进制、Bool→
 *   "true"/"false"、QDate→"2024-03-15" (ISODate)。本框架 EditRole 只有
 *   XString 文本通道，委托用 vtable 族判别 + 类型化入口替代反射，按上述
 *   格式串无损往返（有界差异，见 XItemDelegate.c 的格式串注）。
 *
 * 下面三族用例统一走「工厂创建编辑器 → setEditorData 装初值 → 断言控件
 * 类型值 → 改控件值 → setModelData 回写 → 断言模型 EditRole 文本」，并
 * 覆盖 sizeHintChanged 发射（回写路径同 Qt 的 sizeHintChanged 语义）。
 */

static XWidget* xqIdMakeSpin(void* user, XWidget* parent)
{
    (void)user;
    return (XWidget*)XSpinBox_create(parent, 0);
}

static XWidget* xqIdMakeCheck(void* user, XWidget* parent)
{
    (void)user;
    return (XWidget*)XCheckBox_create(parent, 0);
}

static XWidget* xqIdMakeDate(void* user, XWidget* parent)
{
    (void)user;
    return (XWidget*)XDateEdit_create(parent, 0);
}

static XWidget* xqIdMakeTime(void* user, XWidget* parent)
{
    (void)user;
    return (XWidget*)XTimeEdit_create(parent, 0);
}

static XWidget* xqIdMakeDateTime(void* user, XWidget* parent)
{
    (void)user;
    return (XWidget*)XDateTimeEdit_create(parent, 0);
}

/** @brief 工厂装配公共件：模型(1×1) + 裸视图 + 委托 + 工厂注册 userType。 */
static void xqIdFactorySetup(int userType, XItemEditorCreateWidgetFn create,
                             XAbstractItemView** outView,
                             XAbstractItemModel** outModel,
                             XItemDelegate** outDel, XItemEditorFactory** outFac)
{
    *outView = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    *outModel = XAbstractItemModel_create();
    *outDel = XItemDelegate_create();
    *outFac = XItemEditorFactory_create();
    if (*outFac) {
        XItemEditorCreator* c = XItemEditorCreator_create(create, "value", NULL);
        /* 委托 createEditor 恒以 userType=10(QString) 问工厂（模型 EditRole
         * 只有 XString 文本通道，见 XItemDelegate.c 的 createEditor 注）⇒
         * 测试工厂无论逻辑类型为何都注册到 10（对齐既有 F2 用例口径）。 */
        if (c) XItemEditorFactory_registerEditor(*outFac, 10,
                                                 (XItemEditorCreatorBase*)c);
        (void)userType;
    }
    XAbstractItemModel_setDimension(*outModel, 1, 1);
    XAbstractItemView_setModel_base(*outView, *outModel);
    XAbstractItemView_setItemsEditable(*outView, true);
    XAbstractItemView_setItemDelegate(*outView, *outDel);
    XItemDelegate_setItemEditorFactory(*outDel, *outFac);
}

/** @brief 收尾：编辑器先从视图摘除，再逐个释放（委托仍借用工厂）。 */
static void xqIdFactoryTeardown(XAbstractItemView* view,
                                XAbstractItemModel* model,
                                XItemDelegate* del, XItemEditorFactory* fac,
                                XWidget* editor)
{
    if (editor) {
        XWidget_setParent_2(editor, NULL);
        XClassDelete((XClass*)editor);
    }
    XItemDelegate_setItemEditorFactory(del, NULL);
    XClassDelete((XClass*)del);
    XClassDelete((XClass*)view);
    XClassDelete((XClass*)model);
    XClassDelete((XClass*)fac);
}

/* ---- XSpinBox：数值初值 + 回写 ---- */
XQ_TEST(XItemDelegate, spinBoxEditorInitAndWriteBack)
{
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XItemDelegate* d;
    XItemEditorFactory* f;
    XWidget* ed;
    XSpinBox* spin;
    char buf[32];

    xqIdFactorySetup(2, xqIdMakeSpin, &v, &m, &d, &f);
    XQ_REQUIRE(v && m && d && f);
    XAbstractItemModel_setData_2(m, 0, 0, "42");  /* Qt Int(42).toString(). */
    ed = XItemDelegate_createEditor_base(d, v, 0, 0);
    XQ_REQUIRE(ed != NULL);
    XQ_CHECK(XObject_isA_class((XObject*)ed, XSpinBox_class_init()));
    spin = (XSpinBox*)ed;

    /* 初值：EditRole "42" → XSpinBox.value()==42。 */
    XItemDelegate_setEditorData_base(d, ed, v, 0, 0);
    XQ_EQ_I64(XSpinBox_value(spin), 42);

    /* 回写：改控件值 → EditRole 文本 "7"（Qt Int(7).toString()）。 */
    XSpinBox_setValue(spin, 7);
    XItemDelegate_setModelData_base(d, ed, v, 0, 0);
    (void)snprintf(buf, sizeof(buf), "%d", XSpinBox_value(spin));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), buf);

    xqIdFactoryTeardown(v, m, d, f, ed);
}

/* ---- XCheckBox：bool 初值 + 回写 ---- */
XQ_TEST(XItemDelegate, checkBoxEditorInitAndWriteBack)
{
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XItemDelegate* d;
    XItemEditorFactory* f;
    XWidget* ed;
    XCheckBox* cb;

    xqIdFactorySetup(1, xqIdMakeCheck, &v, &m, &d, &f);
    XQ_REQUIRE(v && m && d && f);
    XAbstractItemModel_setData_2(m, 0, 0, "true");  /* Qt Bool(true).toString(). */
    ed = XItemDelegate_createEditor_base(d, v, 0, 0);
    XQ_REQUIRE(ed != NULL);
    XQ_CHECK(XObject_isA_class((XObject*)ed, XCheckBox_class_init()));
    cb = (XCheckBox*)ed;

    XItemDelegate_setEditorData_base(d, ed, v, 0, 0);
    XQ_CHECK(XCheckBox_checkState(cb) == XCheckState_Checked);

    /* 改控件为未勾选 → 回写 "false"。 */
    XCheckBox_setCheckState(cb, XCheckState_Unchecked);
    XItemDelegate_setModelData_base(d, ed, v, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "false");

    /* 再装 "false" 初值 → 未勾选；改回勾选 → 回写 "true"。 */
    XAbstractItemModel_setData_2(m, 0, 0, "false");
    XItemDelegate_setEditorData_base(d, ed, v, 0, 0);
    XQ_CHECK(XCheckBox_checkState(cb) == XCheckState_Unchecked);
    XCheckBox_setCheckState(cb, XCheckState_Checked);
    XItemDelegate_setModelData_base(d, ed, v, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "true");

    xqIdFactoryTeardown(v, m, d, f, ed);
}

/* ---- XDateEdit：ISO 日期初值 + 回写 ---- */
XQ_TEST(XItemDelegate, dateEditEditorInitAndWriteBack)
{
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XItemDelegate* d;
    XItemEditorFactory* f;
    XWidget* ed;
    XDate date;
    char buf[32];

    xqIdFactorySetup(14, xqIdMakeDate, &v, &m, &d, &f);
    XQ_REQUIRE(v && m && d && f);
    XAbstractItemModel_setData_2(m, 0, 0, "2024-03-15");  /* Qt QDate ISODate. */
    ed = XItemDelegate_createEditor_base(d, v, 0, 0);
    XQ_REQUIRE(ed != NULL);
    XQ_CHECK(XObject_isA_class((XObject*)ed, XDateEdit_class_init()));
    XQ_CHECK(XObject_isA_class((XObject*)ed, XDateTimeEdit_class_init()));

    XItemDelegate_setEditorData_base(d, ed, v, 0, 0);
    date = XDateTimeEdit_date((XDateTimeEdit*)ed);
    XQ_REQUIRE(XDate_isValid(&date));
    XQ_EQ_I64(XDate_year(&date), 2024);
    XQ_EQ_I64(XDate_month(&date), 3);
    XQ_EQ_I64(XDate_day(&date), 15);

    /* 改控件日期 → 回写 ISO 文本。 */
    date = XDate_create_date(2025, 12, 1);
    XDateTimeEdit_setDate((XDateTimeEdit*)ed, &date);
    XItemDelegate_setModelData_base(d, ed, v, 0, 0);
    (void)snprintf(buf, sizeof(buf), "%04d-%02d-%02d", 2025, 12, 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), buf);

    xqIdFactoryTeardown(v, m, d, f, ed);
}

/* ---- XTimeEdit：ISO 时间初值 + 回写（无毫秒是 Qt 默认，钉住 frac 未初始化修复） ---- */
XQ_TEST(XItemDelegate, timeEditEditorInitAndWriteBack)
{
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XItemDelegate* d;
    XItemEditorFactory* f;
    XWidget* ed;
    XTime time;
    char buf[32];

    xqIdFactorySetup(15, xqIdMakeTime, &v, &m, &d, &f);
    XQ_REQUIRE(v && m && d && f);
    /* Qt 6.8 默认 QTime::toString() 不带毫秒（qdatetime.cpp:2135-2148）⇒
     * "13:45:30" 必须解析成 ms=0，不得读栈上 frac 垃圾。 */
    XAbstractItemModel_setData_2(m, 0, 0, "13:45:30");
    ed = XItemDelegate_createEditor_base(d, v, 0, 0);
    XQ_REQUIRE(ed != NULL);
    XQ_CHECK(XObject_isA_class((XObject*)ed, XTimeEdit_class_init()));

    XItemDelegate_setEditorData_base(d, ed, v, 0, 0);
    time = XDateTimeEdit_time((XDateTimeEdit*)ed);
    XQ_EQ_I64(XTime_hour(&time), 13);
    XQ_EQ_I64(XTime_minute(&time), 45);
    XQ_EQ_I64(XTime_second(&time), 30);
    XQ_EQ_I64(XTime_msec(&time), 0);

    /* 带毫秒形式同样可解析。 */
    XAbstractItemModel_setData_2(m, 0, 0, "01:02:03.250");
    XItemDelegate_setEditorData_base(d, ed, v, 0, 0);
    time = XDateTimeEdit_time((XDateTimeEdit*)ed);
    XQ_EQ_I64(XTime_msec(&time), 250);

    /* 改控件时间 -> 回写 ISO 文本（Qt QVariant::toString 对 QTime 用
     * ISODateWithMs，恒带 .zzz 毫秒段）。 */
    time = XTime_create_time(9, 8, 7, 0);
    XDateTimeEdit_setTime((XDateTimeEdit*)ed, &time);
    XItemDelegate_setModelData_base(d, ed, v, 0, 0);
    (void)snprintf(buf, sizeof(buf), "%02d:%02d:%02d.000", 9, 8, 7);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), buf);

    xqIdFactoryTeardown(v, m, d, f, ed);
}

/* ---- XDateTimeEdit：ISO 日期时间初值 + 回写（空格分隔无毫秒形式） ---- */
XQ_TEST(XItemDelegate, dateTimeEditEditorInitAndWriteBack)
{
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XItemDelegate* d;
    XItemEditorFactory* f;
    XWidget* ed;
    XDateTime dt;
    char buf[48];

    xqIdFactorySetup(16, xqIdMakeDateTime, &v, &m, &d, &f);
    XQ_REQUIRE(v && m && d && f);
    /* Qt QDateTime ISODate 允许空格分隔且无毫秒（xide_textToDateTime
     * :264 口径），此路径同样经过 xide_textToTime 的无毫秒分支。 */
    XAbstractItemModel_setData_2(m, 0, 0, "2024-03-15 13:45:30");
    ed = XItemDelegate_createEditor_base(d, v, 0, 0);
    XQ_REQUIRE(ed != NULL);
    XQ_CHECK(XObject_isA_class((XObject*)ed, XDateTimeEdit_class_init()));

    XItemDelegate_setEditorData_base(d, ed, v, 0, 0);
    {
        const XDateTime* dtp = XDateTimeEdit_dateTime((XDateTimeEdit*)ed);
        XQ_REQUIRE(dtp != NULL);
        dt = *dtp;
    }
    XQ_REQUIRE(XDate_isValid(&dt.m_date));
    XQ_EQ_I64(XDate_year(&dt.m_date), 2024);
    XQ_EQ_I64(XDate_month(&dt.m_date), 3);
    XQ_EQ_I64(XDate_day(&dt.m_date), 15);
    XQ_EQ_I64(XTime_hour(&dt.m_time), 13);
    XQ_EQ_I64(XTime_msec(&dt.m_time), 0);

    XItemDelegate_setModelData_base(d, ed, v, 0, 0);
    (void)snprintf(buf, sizeof(buf), "2024-03-15T13:45:30.000");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), buf);

    xqIdFactoryTeardown(v, m, d, f, ed);
}

/* ==================== [B7 2026-12-08] createEditor 的 factory 回落链 ==========
 *
 * Qt 事实源（本机 Qt 源树）：
 *   - qitemdelegate.cpp:472-487：`const QItemEditorFactory *factory = d->f;
 *     if (factory == nullptr) factory = QItemEditorFactory::defaultFactory();
 *     QWidget *w = factory->createEditor(index.data(Qt::EditRole).userType(),
 *     parent); if (w) w->setFocusPolicy(Qt::WheelFocus);`
 *   - qstyleditemdelegate.cpp:59-62（`factory ? factory : defaultFactory()`）
 *     与 :412-421；
 *   - qitemeditorfactory.cpp:138-146（工厂内 creatorMap 未命中 ⇒ 非自身
 *     回落 defaultFactory）。
 * 本用例锁回落链的三档优先级与两条既有有界差异（矩阵行不翻）：
 *   ① 未设委托工厂 + 内建缺省 ⇒ 内嵌 XItemLineEditor（非裸 XLineEdit；
 *      X 的内建缺省等价物，登记的形状差异）；
 *   ② 未设委托工厂 + 应用 setDefaultFactory(自定义) ⇒ 用自定义工厂
 *      （本批补齐的缺失回落路径——旧实现 setDefaultFactory 对委托零效果）；
 *   ③ 显式委托工厂优先于进程缺省工厂；
 *   ④ 自定义缺省工厂无 userType=10 产出 ⇒ 回落内嵌编辑器
 *      （Qt 此处返回 nullptr 的 fail-open 有界差异：保证编辑可用）。
 */

/** @brief 测试用创建回调：自旋框（缺省工厂标记控件；非行编辑族）。 */
static XWidget* xqIdMakeSpinForFallback(void* user, XWidget* parent)
{
    (void)user;
    return (XWidget*)XSpinBox_create(parent, 0);
}

/** @brief 测试用创建回调：勾选框（显式工厂标记控件）。 */
static XWidget* xqIdMakeCheckForFallback(void* user, XWidget* parent)
{
    (void)user;
    return (XWidget*)XCheckBox_create(parent, 0);
}

XQ_TEST(XItemDelegate, createEditorFactoryFallbackChain)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemDelegate* del = XItemDelegate_create();
    XItemEditorFactory* def;
    XItemEditorFactory* exp;
    XItemEditorCreator* c1;
    XItemEditorCreator* c2;
    XWidget* ed;
    XQ_REQUIRE(v != NULL && m != NULL && del != NULL);
    XAbstractItemModel_setDimension(m, 1, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "abc");
    XAbstractItemView_setModel_base(v, m);
    XAbstractItemView_setItemsEditable(v, true);
    XAbstractItemView_setItemDelegate(v, del);
    /* 基线：进程缺省工厂为内建（本用例结束时必须回到该状态）。 */
    XQ_CHECK(XItemEditorFactory_defaultFactoryIsBuiltin());

    /* ① 内建缺省 + 未设委托工厂 ⇒ 内嵌 XItemLineEditor。 */
    ed = XItemDelegate_createEditor_base(del, v, 0, 0);
    XQ_REQUIRE(ed != NULL);
    XQ_CHECK(XClassGetVtable((XClass*)ed) != XLineEdit_class_init());
    XQ_CHECK(XObject_isA_class((XObject*)ed, XLineEdit_class_init()));
    XWidget_setParent_2(ed, NULL);
    XClassDelete((XClass*)ed);

    /* ② 应用换装缺省工厂 ⇒ 未设自身工厂的委托按 Qt 链消费它。 */
    def = XItemEditorFactory_create();
    c1 = XItemEditorCreator_create(xqIdMakeSpinForFallback, "value", NULL);
    XQ_REQUIRE(def != NULL && c1 != NULL);
    XItemEditorFactory_registerEditor(def, 10, (XItemEditorCreatorBase*)c1);
    XItemEditorFactory_setDefaultFactory(def);   /* 接管所有权。 */
    XQ_CHECK(!XItemEditorFactory_defaultFactoryIsBuiltin());
    ed = XItemDelegate_createEditor_base(del, v, 0, 0);
    XQ_CHECK(ed != NULL);
    if (ed) {
        XQ_CHECK(XObject_isA_class((XObject*)ed, XSpinBox_class_init()));
        /* Qt :484-487：工厂产出的编辑器统一 WheelFocus。 */
        XQ_CHECK(XWidget_focusPolicy(ed) == XWidgetFocusPolicy_WheelFocus);
        XWidget_setParent_2(ed, NULL);
        XClassDelete((XClass*)ed);
    }

    /* ③ 显式委托工厂优先于进程缺省工厂。 */
    exp = XItemEditorFactory_create();
    c2 = XItemEditorCreator_create(xqIdMakeCheckForFallback, "currentIndex",
                                   NULL);
    XQ_REQUIRE(exp != NULL && c2 != NULL);
    XItemEditorFactory_registerEditor(exp, 10, (XItemEditorCreatorBase*)c2);
    XItemDelegate_setItemEditorFactory(del, exp);
    ed = XItemDelegate_createEditor_base(del, v, 0, 0);
    XQ_CHECK(ed != NULL);
    if (ed) {
        XQ_CHECK(XObject_isA_class((XObject*)ed, XCheckBox_class_init()));
        XWidget_setParent_2(ed, NULL);
        XClassDelete((XClass*)ed);
    }
    XItemDelegate_setItemEditorFactory(del, NULL);
    XClassDelete((XClass*)exp);

    /* ④ 自定义缺省工厂无 userType=10 产出 ⇒ 回落内嵌编辑器
       （Qt 返回 nullptr 的有界差异；fail-open 保证编辑可用）。 */
    {
        XItemEditorFactory* empty = XItemEditorFactory_create();
        XQ_CHECK(empty != NULL);
        if (empty) {
            XItemEditorFactory_setDefaultFactory(empty); /* 接管所有权。 */
            ed = XItemDelegate_createEditor_base(del, v, 0, 0);
            XQ_CHECK(ed != NULL);
            if (ed) {
                XQ_CHECK(XClassGetVtable((XClass*)ed) !=
                         XLineEdit_class_init());
                XQ_CHECK(!XObject_isA_class((XObject*)ed,
                                            XSpinBox_class_init()));
                XWidget_setParent_2(ed, NULL);
                XClassDelete((XClass*)ed);
            }
            XItemEditorFactory_setDefaultFactory(NULL);
        }
    }
    /* 复位后基线恢复（影响同进程后续用例）。 */
    XQ_CHECK(XItemEditorFactory_defaultFactoryIsBuiltin());
    ed = XItemDelegate_createEditor_base(del, v, 0, 0);
    XQ_CHECK(ed != NULL);
    if (ed) {
        XQ_CHECK(XClassGetVtable((XClass*)ed) != XLineEdit_class_init());
        XWidget_setParent_2(ed, NULL);
        XClassDelete((XClass*)ed);
    }

    XClassDelete((XClass*)del);
    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
