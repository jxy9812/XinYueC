/**
 * @file       XCompleterAlignTest.c
 * @brief      XCompleter 与 Qt 6.8 QCompleter 的对齐契约测试。
 * @details    覆盖：
 *             - 构造默认值（Qt 6.8 探针：completionMode PopupCompletion、
 *               modelSorting UnsortedModel、completionColumn 0、
 *               maxVisibleItems 7、wrapAround true、caseSensitivity
 *               CaseSensitive、completionRole EditRole=2、filterMode
 *               MatchStartsWith=2、popup() 懒建默认弹层非空）；
 *             - **带模型构造即完成**（本轮对齐：Qt `QCompleter(model)` 经
 *               setModel 立即把代理当前行置 0，空前缀命中全部行——
 *               本机 Qt 6.8 探针：构造后 completionCount=模型行数、
 *               currentRow=0、currentCompletion 为第 0 行文本）；
 *             - 前缀过滤（StartsWith/Contains/EndsWith）+ 大小写敏感性；
 *             - currentCompletion/currentRow/currentIndex/路径族；
 *             - setCurrentRow 的越界返回 false（QCompletionModel::
 *               setCurrentRow 不环绕，qcompleter.cpp:256-269）；
 *             - complete(const QRect&) 的弹层定位与 completionRole 参与读取；
 *             - highlighted 信号在命中首项变化时发射；
 *             - setWidget 的借用挂接；setPopup 的 **Qt 接管所有权**语义
 *               （替换/析构时删除弹层，2026-11-23 C8 对齐）；
 *             - **模型信号联动**（2026-11-22 Qt 对齐）：setModel 接
 *               modelReset/layoutChanged/rowsInserted/rowsRemoved/
 *               columnsInserted/columnsRemoved/dataChanged + destroyed
 *               （Qt QCompletionModel::setSourceModel，qcompleter.cpp:146-168）
 *               ⇒ 模型变化即重建候选；换模型断开旧模型、模型销毁清借用指针；
 *             - **同模型重设 = 完全空操作**（2026-12-01 Qt 对齐）：Qt
 *               QCompleter::setModel 首句同模型早退
 *               （qcompleter.cpp:1063-1068）⇒ 不动状态、不发完成类信号。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XCompleter.h"
#include "XLineEdit.h"
#include "XAbstractItemModel.h"
#include "XStandardItemModel.h"
#include "XObject.h"
#include "XClass.h"
#include "XString.h"
#include "XStringUtils.h"
#include "XVarList.h"
#include "XWidget.h"
#include "XMemory.h"

#include <stdio.h>
#include <string.h>

#if XWIDGET_ON && XTABLEWIDGET_ON

/* ==================== 信号计数槽 ==================== */

static int s_highlighted;   /**< highlighted/textHighlighted 次数。 */
static int s_lastRow;       /**< highlightedRow 载荷。 */
static int s_popupDestroyed;/**< setPopup 接管删除弹层的 destroyed 探针。 */
static int s_activated;     /**< activated(text) 次数。 */
static int s_activatedRow;  /**< activatedIndex(row) 载荷。 */

static void xc_slotActivated(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++s_activated;
}

static void xc_slotActivatedIndex(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++s_activated;
    if (args) s_activatedRow = XVarList_arg(args, int);
}

static void xc_slotPopupDestroyed(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++s_popupDestroyed;
}

static void xc_slotHighlighted(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++s_highlighted;
}

static void xc_slotHighlightedRow(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++s_highlighted;
    if (args) s_lastRow = XVarList_arg(args, int);
}

/** @brief 建 3 行 2 列模型（列 0 词条、列 1 类别）。
 *  @note GAP-06（2026-11-24）：挂标准模型而非裸基类——本文件有两处
 *        用 sort 触发 layoutChanged 驱动候选重建的用例（③ layoutChanged
 *        与 role 文本跟随段），裸基类 sort 已是空操作（Qt 口径），只有
 *        XStandardItemModel 实现排序。 */
static XAbstractItemModel* xc_makeModel(void)
{
    static const char* const kWords[3] = {"alpha", "beta", "gamma"};
    static const char* const kKinds[3] = {"one", "two", "three"};
    XAbstractItemModel* m = (XAbstractItemModel*)XStandardItemModel_create();
    int i;
    if (!m) return NULL;
    XAbstractItemModel_setDimension(m, 3, 2);
    for (i = 0; i < 3; ++i) {
        XAbstractItemModel_setData_2(m, i, 0, kWords[i]);
        XAbstractItemModel_setData_2(m, i, 1, kKinds[i]);
    }
    return m;
}

/** @brief 建 n 行 1 列模型（列 0 取 words[i]）。
 *  @note GAP-06（2026-11-24）：同 xc_makeModel——completionRolePerRoleData
 *        的 sort 跟随段需要「模型实现 sort」，挂标准模型（裸基类 sort
 *        已是空操作）。 */
static XAbstractItemModel* xc_makeWords(const char* const* words, int n)
{
    XAbstractItemModel* m = (XAbstractItemModel*)XStandardItemModel_create();
    int i;
    if (!m) return NULL;
    XAbstractItemModel_setDimension(m, n, 1);
    for (i = 0; i < n; ++i)
        XAbstractItemModel_setData_2(m, i, 0, words[i]);
    return m;
}

/** @brief XString → UTF-8 借用视图；空串归一为 ""（XString_toUtf8 对空串
 *         返回 NULL，断言比较语义而不是底层指针约定）。 */
static const char* xc_u8(const XString* s)
{
    const char* u8;
    if (!s) return "";
    u8 = XString_toUtf8(s);
    return u8 ? u8 : "";
}

/** @brief 取 currentCompletion 文本的借用视图（调用方 XFree_System）。 */
static char* xc_current(const XCompleter* c)
{
    XString* s = XCompleter_currentCompletion(c);
    const char* u8;
    char* out;
    size_t n;
    if (!s) return NULL;
    u8 = XString_toUtf8(s);
    if (!u8) u8 = "";
    n = XStrlen(u8);
    out = (char*)XMalloc_System(n + 1);
    if (out) {
        if (n) XMemcpy(out, u8, n);
        out[n] = '\0';
    }
    XClassDelete((XClass*)s);
    return out;
}

XQ_TEST(XCompleter, defaultsAndConstructionWithModel)
{
    XAbstractItemModel* model = xc_makeModel();
    XCompleter* c;
    char* text;
    XQ_REQUIRE(model != NULL);

    c = XCompleter_create(NULL);
    XQ_REQUIRE(c != NULL);
    /* Qt 6.8 探针默认值。 */
    XQ_CHECK(XCompleter_model(c) == NULL);
    XQ_CHECK(XCompleter_widget(c) == NULL);
    /* Qt 的 popup() 首次查询即懒建默认 QListView（qcompleter.cpp:
       1264-1279；本机探针 `QCompleter c; c.popup()` 非空）。 */
    XQ_CHECK(XCompleter_popup(c) != NULL);
    XQ_EQ_I64(XCompleter_completionMode(c),
              XCompleterCompletionMode_PopupCompletion);
    XQ_EQ_I64(XCompleter_modelSorting(c),
              XCompleterModelSorting_UnsortedModel);
    XQ_EQ_I64(XCompleter_completionColumn(c), 0);
    XQ_EQ_I64(XCompleter_maxVisibleItems(c), 7);
    XQ_CHECK(XCompleter_wrapAround(c));
    XQ_EQ_I64(XCompleter_caseSensitivity(c), XChar_CaseSensitive);
    /* Qt::MatchStartsWith == 2（qcompleter.h:71-73；本机探针 filterMode==2）。 */
    XQ_EQ_I64(XCompleter_filterMode(c), XCompleterFilterMode_StartsWith);
    XQ_EQ_I64((int)XCompleter_filterMode(c), 2);
    /* Qt::EditRole == 2（qcompleter.cpp:794；本机探针 role==2）。 */
    XQ_EQ_I64(XCompleter_completionRole(c), 2);
    XQ_EQ_I64(XCompleter_completionCount(c), 0);
    XQ_EQ_I64(XCompleter_currentRow(c), -1);
    XQ_CHECK(XCompleter_currentCompletion(c) == NULL);
    XQ_CHECK(XCompleter_completionPrefix(c) == NULL);
    XClassDelete((XClass*)c);

    /* 带模型构造：Qt 经 setModel 立即完成（空前缀命中全部）。 */
    c = XCompleter_create_2(model, NULL);
    XQ_REQUIRE(c != NULL);
    XQ_CHECK(XCompleter_model(c) == model);
    XQ_EQ_I64(XCompleter_completionCount(c), 3);
    XQ_EQ_I64(XCompleter_currentRow(c), 0);
    XQ_EQ_I64(XCompleter_currentIndex(c), 0);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "alpha");
    XFree_System(text);
    XClassDelete((XClass*)c);

    XClassDelete((XClass*)model);
}

XQ_TEST(XCompleter, prefixFiltering)
{
    XAbstractItemModel* model = xc_makeModel();
    XCompleter* c;
    char* text;
    XQ_REQUIRE(model != NULL);
    c = XCompleter_create_2(model, NULL);
    XQ_REQUIRE(c != NULL);

    s_highlighted = 0;
    s_lastRow = -1;
    XObject_connect((XObject*)c,
                      (size_t)XCompleter_highlighted_signal(NULL, NULL),
                      (XObject*)c, xc_slotHighlighted,
                      XConnectionType_Direct);
    XObject_connect((XObject*)c,
                      (size_t)XCompleter_highlightedRow_signal(NULL, 0),
                      (XObject*)c, xc_slotHighlightedRow,
                      XConnectionType_Direct);

    XCompleter_setCompletionPrefix_2(c, "b");
    XQ_EQ_I64(XCompleter_completionCount(c), 1);
    XQ_EQ_I64(XCompleter_currentRow(c), 0);
    XQ_EQ_I64(XCompleter_currentIndex(c), 1); /* 源模型第 1 行。 */
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "beta");
    XFree_System(text);
    /* 命中首项由 alpha 变 beta ⇒ highlighted 系列发射。 */
    XQ_CHECK(s_highlighted > 0);

    /* 无命中：完成列表空、当前行 -1、当前补全为空。 */
    XCompleter_setCompletionPrefix_2(c, "zz");
    XQ_EQ_I64(XCompleter_completionCount(c), 0);
    XQ_EQ_I64(XCompleter_currentRow(c), -1);
    XQ_CHECK(XCompleter_currentCompletion(c) == NULL);

    /* 过滤模式：StartsWith 不命中、Contains/EndsWith 命中。 */
    XCompleter_setCompletionPrefix_2(c, "ta");
    XQ_EQ_I64(XCompleter_completionCount(c), 0);
    XCompleter_setFilterMode(c, XCompleterFilterMode_Contains);
    XQ_EQ_I64(XCompleter_completionCount(c), 1);
    XCompleter_setFilterMode(c, XCompleterFilterMode_EndsWith);
    XQ_EQ_I64(XCompleter_completionCount(c), 1);
    XCompleter_setFilterMode(c, XCompleterFilterMode_StartsWith);
    XQ_EQ_I64(XCompleter_completionCount(c), 0);
    /* Qt 6.8 qcompleter.cpp:1166-1183：同值早退（不重建，当前行不复位）；
       非法值告警且原样保留。旧实现两路都重建并写入非法模式。 */
    XCompleter_setCompletionPrefix_2(c, "");
    XQ_EQ_I64(XCompleter_completionCount(c), 3);
    XQ_CHECK(XCompleter_setCurrentRow(c, 1));
    XCompleter_setFilterMode(c, XCompleterFilterMode_StartsWith); /* 同值。 */
    XQ_EQ_I64(XCompleter_currentRow(c), 1);
    XQ_EQ_I64(XCompleter_filterMode(c), XCompleterFilterMode_StartsWith);
    XCompleter_setFilterMode(c, (XCompleterFilterMode)99);       /* 非法值。 */
    XQ_EQ_I64(XCompleter_filterMode(c), XCompleterFilterMode_StartsWith);
    XQ_EQ_I64(XCompleter_currentRow(c), 1);

    /* 大小写：默认敏感（未命中），切不敏感后命中。 */
    XCompleter_setCompletionPrefix_2(c, "Al");
    XQ_EQ_I64(XCompleter_completionCount(c), 0);
    XCompleter_setCaseSensitivity(c, XChar_CaseInsensitive);
    XQ_EQ_I64(XCompleter_completionCount(c), 1);

    /* 补全列：第 1 列类别名（one/two/three）同样参与前缀过滤。 */
    XCompleter_setCompletionColumn(c, 1);
    XCompleter_setCompletionPrefix_2(c, "tw");
    XQ_EQ_I64(XCompleter_completionCount(c), 1);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "two");
    XFree_System(text);

    XCompleter_setCompletionPrefix_2(c, "t");
    {
        XString* prefix = XCompleter_completionPrefix(c);
        XQ_REQUIRE(prefix != NULL);
        XQ_EQ_STR(xc_u8(prefix), "t");
        XClassDelete((XClass*)prefix);
    }

    XClassDelete((XClass*)c);
    XClassDelete((XClass*)model);
}

XQ_TEST(XCompleter, currentRowAndPath)
{
    XAbstractItemModel* model = xc_makeModel();
    XCompleter* c;
    XString* dir;
    XString* file;
    XQ_REQUIRE(model != NULL);
    c = XCompleter_create_2(model, NULL);
    XQ_REQUIRE(c != NULL);

    /* setCurrentRow：越界一律 false（QCompletionModel 不环绕）。 */
    XQ_CHECK(XCompleter_setCurrentRow(c, 0));
    XQ_EQ_I64(XCompleter_currentRow(c), 0);
    XQ_CHECK(XCompleter_setCurrentRow(c, 2));
    XQ_EQ_I64(XCompleter_currentRow(c), 2);
    XQ_CHECK(!XCompleter_setCurrentRow(c, 3));
    XQ_CHECK(!XCompleter_setCurrentRow(c, -1));
    XQ_EQ_I64(XCompleter_currentRow(c), 2);

    /* pathFromIndex：取该行补全列文本。 */
    {
        XString* p = XCompleter_pathFromIndex(c, 1);
        XQ_REQUIRE(p != NULL);
        XQ_EQ_STR(xc_u8(p), "beta");
        XClassDelete((XClass*)p);
    }

    /* splitPath：目录/文件名拆分（Qt 子集：按最后一个 '/'）。 */
    XCompleter_splitPath_2(c, "dir/file.txt", &dir, &file);
    XQ_REQUIRE(dir != NULL && file != NULL);
    XQ_EQ_STR(xc_u8(dir), "dir");
    XQ_EQ_STR(xc_u8(file), "file.txt");
    XClassDelete((XClass*)dir);
    XClassDelete((XClass*)file);
    XCompleter_splitPath_2(c, "plain.txt", &dir, &file);
    XQ_REQUIRE(dir != NULL && file != NULL);
    XQ_EQ_STR(xc_u8(dir), "");
    XQ_EQ_STR(xc_u8(file), "plain.txt");
    XClassDelete((XClass*)dir);
    XClassDelete((XClass*)file);

    /* 借用挂接（widget 只存指针）；setPopup 为 **Qt 接管所有权**语义
       （qcompleter.cpp:1206-1222）：替换时删除旧弹层，补全器析构时删除
       当前弹层；setPopup(NULL) 是 X 的显式清理扩展（同样删除后回落
       默认弹层）。2026-11-23 C8 起撤销旧「借用不删」口径。 */
    XCompleter_setWidget(c, (XWidget*)c);
    XQ_CHECK(XCompleter_widget(c) == (XWidget*)c);
    XCompleter_setWidget(c, NULL);
    XQ_CHECK(XCompleter_widget(c) == NULL);
    {
        XWidget* fake = XWidget_create(NULL, 0);
        XWidget* fake2 = XWidget_create(NULL, 0);
        XObject* probe = XObject_create();
        XQ_REQUIRE(fake != NULL && fake2 != NULL && probe != NULL);
        XCompleter_setPopup(c, fake);
        XQ_CHECK(XCompleter_popup(c) == fake);
        /* 替换 ⇒ 旧弹层被删除（destroyed 探针；地址可能复用，不比较指针）。 */
        s_popupDestroyed = 0;
        XObject_connect((XObject*)fake, XSignal(XObject_destroyed_signal),
                        probe, xc_slotPopupDestroyed, XConnectionType_Direct);
        XCompleter_setPopup(c, fake2);
        XQ_EQ_I64(s_popupDestroyed, 1);
        XQ_CHECK(XCompleter_popup(c) == fake2);
        /* setPopup(NULL)：删除当前被接管弹层，popup() 回落懒建默认弹层。 */
        XCompleter_setPopup(c, NULL);
        XQ_CHECK(XCompleter_popup(c) != NULL);
        XQ_CHECK(XCompleter_popup(c) != fake2);
        XClassDelete((XClass*)probe);
    }

    XClassDelete((XClass*)c);
    XClassDelete((XClass*)model);
}

XQ_TEST(XCompleter, completeWithRectAndRole)
{
    XAbstractItemModel* model = xc_makeModel();
    XCompleter* c;
    XLineEdit* editor;
    XWidget* popup;
    XRect rect;
    XQ_REQUIRE(model != NULL);
    c = XCompleter_create_2(model, NULL);
    editor = XLineEdit_create(NULL, 0);
    XQ_REQUIRE(c != NULL && editor != NULL);

    XCompleter_setWidget(c, (XWidget*)editor);
    /* 弹层可见性按「有效可见」计算（祖先链含顶层），顶层未 show 时恒假
       （同 xgui_demo_apitest_input 的补全用例注释）。 */
    XWidget_show((XWidget*)editor);
    /* complete(const QRect&)：rect 有效时用其宽并把弹层锚到 bottomLeft
       （qcompleter.cpp:886-905）；本库坐标为编辑框局部。编辑框是顶层控件
       时编辑器原点偏移 0 ⇒ 弹层 x=rect.x、y=rect.y+rect.height。 */
    rect.x = 5;
    rect.y = 3;
    rect.width = 200;
    rect.height = 20;
    XCompleter_complete_2(c, &rect);
    popup = XCompleter_popup(c);
    XQ_REQUIRE(popup != NULL);
    XQ_EQ_I64(XWidget_x(popup), 5);
    XQ_EQ_I64(XWidget_y(popup), 23);
    XQ_EQ_I64(XWidget_width(popup), 200);
    XQ_CHECK(XWidget_isVisible(popup));

    /* 无矩形：退回编辑框几何（Qt 的无效 QRect 分支）。 */
    XWidget_setGeometry((XWidget*)editor, 10, 20, 120, 30);
    XCompleter_complete(c);
    /* 弹层位置 = 编辑器在顶层中的偏移 + 编辑器高度。 */
    XQ_EQ_I64(XWidget_x(popup), 0);
    XQ_EQ_I64(XWidget_y(popup), 30);
    XQ_EQ_I64(XWidget_width(popup), 160);

    XCompleter_hidePopup(c);
    XQ_CHECK(!XWidget_isVisible(popup));

    /* completionRole 参与读取：**未写** role5 数据 ⇒ 无候选（稀疏表无该
       格条目，等价 Qt 取到无效 QVariant；写过即可读 ⇒ 见
       completionRolePerRoleData 用例）。 */
    XCompleter_setCompletionRole(c, 5);
    XQ_EQ_I64(XCompleter_completionCount(c), 0);
    XCompleter_setCompletionRole(c, 0);
    XQ_EQ_I64(XCompleter_completionCount(c), 3);

    XClassDelete((XClass*)editor);
    XClassDelete((XClass*)c);
    XClassDelete((XClass*)model);
}

XQ_TEST(XCompleter, parentChild)
{
    XObject* parent = XObject_create();
    XCompleter* c;
    XQ_REQUIRE(parent != NULL);
    c = XCompleter_create(parent);
    XQ_REQUIRE(c != NULL);
    XQ_CHECK(XObject_parent((XObject*)c) == parent);
    XQ_EQ_I64(XCompleter_completionCount(c), 0);
    XClassDelete((XClass*)parent);
}

/* ==================== 虚槽：pathFromIndex / splitPath（2026-11-21 开放） ==================== */

/**
 * @brief 派生补全器：**只覆写 pathFromIndex 虚槽**（记录调用次数、改写
 *        返回值）。splitPath 保持未覆写 ⇒ 用例可同时验证「未覆写的槽
 *        仍走基类缺省」。
 */
XCLASS_DEFINE_BEGING(XQSlotCompleter)
XCLASS_DEFINE_EXTEND_END(XQSlotCompleter, XCompleter)

typedef struct XQSlotCompleter
{
    XCompleter m_base;   /**< 基类成员；必须是第一个。 */
    int m_pathCalls;      /**< pathFromIndex 覆写被调次数。 */
} XQSlotCompleter;

/** @brief pathFromIndex 虚槽覆写：计数 + 回落父类口径 + 改写返回值。 */
static XString* xqSlotCompleter_pathFromIndex(const XCompleter* self,
                                              int row)
{
    XQSlotCompleter* derived = (XQSlotCompleter*)self;
    XString* base;
    XString* out;
    if (!derived) return NULL;
    ++derived->m_pathCalls;
    /* 槽内回落父类口径：查基类虚表槽（不经派生重载）。 */
    base = XClass_Parent(XCompleter, EXCompleter_PathFromIndex,
                         XString* (*)(const XCompleter*, int))(self, row);
    if (!base) return NULL;
    /* 派生口径：返回固定标记文本（返回值来自派生实现 ⇒ 可观测）。 */
    out = XString_create_utf8("OVERRIDE-PATH");
    XClassDelete((XClass*)base);
    return out;
}

static void xqSlotCompleter_deinit(XQSlotCompleter* self)
{
    if (!self) return;
    XClass_Parent(XCompleter, EXClass_Deinit,
                  void (*)(XCompleter*))(&self->m_base);
}

/* 命名必须与 XClassSetVtable(XQSlotCompleter) 展开的符号逐字一致：
 * 宏展开 `XQSlotCompleter_class_init()`。 */
static XVtable* XQSlotCompleter_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQSlotCompleter)
    XVTABLE_INHERIT_XCLASS(XCompleter);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqSlotCompleter_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXCompleter_PathFromIndex,
                             xqSlotCompleter_pathFromIndex);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化派生补全器（栈对象；析构用 XClassDeinit）。 */
static void xqSlotCompleter_init(XQSlotCompleter* self)
{
    if (!self) return;
    XCompleter_init(&self->m_base, NULL);
    XClassSetVtable(self, XQSlotCompleter);
    /* 结构体新增字段一律显式初始化（结构体初值铁律：不用位置初始化器）。 */
    self->m_pathCalls = 0;
}

/**
 * @brief      pathFromIndex / splitPath 是**虚槽**（派生可覆写），缺省口径不变。
 * @details    对标 Qt 6.8 `virtual QString pathFromIndex(const QModelIndex&)`
 *             （qcompleter.h:107）与 `virtual QStringList splitPath(const
 *             QString&)`（qcompleter.h:108）——此前 X 侧两者是普通函数、
 *             不在虚表 ⇒ 派生补全器无法覆写（矩阵 §2 的能力面缺口）。
 *             本用例锁住四件事：① 两个槽已注册（能力面）；② 基类缺省行为
 *             与提槽前一致（取单元格文本 / 按最后一个 '/' 拆分）；③ 派生
 *             覆写经公开入口分派**生效**（调用次数 + 返回值可观测）；
 *             ④ 未覆写的槽（splitPath）仍走基类缺省，且父类回落可用。
 */
XQ_TEST(XCompleter, pathFromIndexAndSplitPathAreVirtual)
{
    XAbstractItemModel* model = xc_makeModel();
    XCompleter* base;
    XQSlotCompleter derived;
    XString* text;
    XString* dir;
    XString* file;

    XQ_REQUIRE(model != NULL);
    base = XCompleter_create_2(model, NULL);
    XQ_REQUIRE(base != NULL);

    /* ① 槽已注册（能力面：派生可覆写）。 */
    XQ_CHECK(XClassGetVirtualFunc(base, EXCompleter_PathFromIndex,
                                  void*) != NULL);
    XQ_CHECK(XClassGetVirtualFunc(base, EXCompleter_SplitPath, void*) != NULL);

    /* ② 基类缺省口径不变：pathFromIndex 取该行补全列文本；splitPath 按
     *    最后一个 '/' 拆成 (目录, 文件名)。 */
    text = XCompleter_pathFromIndex(base, 1);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(xc_u8(text), "beta");
    XClassDelete((XClass*)text);
    XCompleter_splitPath_2(base, "dir/file.txt", &dir, &file);
    XQ_REQUIRE(dir != NULL && file != NULL);
    XQ_EQ_STR(xc_u8(dir), "dir");
    XQ_EQ_STR(xc_u8(file), "file.txt");
    XClassDelete((XClass*)dir);
    XClassDelete((XClass*)file);

    /* ③ 派生覆写 pathFromIndex：分派入口转发到派生实现（副作用 + 返回值
     *    可观测）。 */
    xqSlotCompleter_init(&derived);
    XCompleter_setModel(&derived.m_base, model);
    derived.m_pathCalls = 0;
    text = XCompleter_pathFromIndex(&derived.m_base, 1);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(xc_u8(text), "OVERRIDE-PATH");
    XQ_EQ_I64(derived.m_pathCalls, 1);
    XClassDelete((XClass*)text);

    /* ④ 未覆写的槽（splitPath）仍走基类缺省（回归）。 */
    XCompleter_splitPath_2(&derived.m_base, "dir/file.txt", &dir, &file);
    XQ_REQUIRE(dir != NULL && file != NULL);
    XQ_EQ_STR(xc_u8(dir), "dir");
    XQ_EQ_STR(xc_u8(file), "file.txt");
    XClassDelete((XClass*)dir);
    XClassDelete((XClass*)file);

    /* ⑤ 父类回落可用：XClass_Parent 查基类虚表槽，不经派生重载。 */
    text = XClass_Parent(XCompleter, EXCompleter_PathFromIndex,
                         XString* (*)(const XCompleter*, int))(
                             &derived.m_base, 1);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(xc_u8(text), "beta");
    XQ_EQ_I64(derived.m_pathCalls, 1); /* 未增加（未走派生重载） */
    XClassDelete((XClass*)text);

    XClassDeinit((XClass*)&derived);
    XClassDelete((XClass*)base);
    XClassDelete((XClass*)model);
}

/* ==================== 模型信号联动（2026-11-22 Qt 对齐） ==================== */

/**
 * @brief      setModel 接模型信号：结构/数据变化、重置、排序都重建候选。
 * @details    对标 Qt 6.8 `QCompletionModel::setSourceModel`
 *             （qcompleter.cpp:146-168）连的 7 个信号 + destroyed：
 *             modelReset / layoutChanged / rowsInserted / rowsRemoved /
 *             columnsInserted / columnsRemoved / dataChanged ⇒ `invalidate()`
 *             （qcompleter.cpp:378-382）。此前 XCompleter_setModel 只赋值 +
 *             rebuild，模型改了候选不刷新（矩阵 :3779 记缺口）。
 *             本用例用**可观测状态**区分各信号路径：
 *             ① rowsInserted——插行后 currentRow 由手工值复位 0（重建证据；
 *                新行为空单元格，候选数暂不变，与 Qt 重过滤同口径）；
 *             ② modelReset——重置后 currentRow 复位（数据未变，排除
 *                dataChanged 干扰）；
 *             ③ dataChanged——候选数随新行文本 3→4、既有候选文本随改值更新；
 *             ④ layoutChanged——sort 重排后首项跟随（sort 只发布局族信号）；
 *             ⑤ destroyed——模型先删后补全器不悬垂。
 */
XQ_TEST(XCompleter, modelSignalsDriveRebuild)
{
    XAbstractItemModel* model = xc_makeModel();   /* alpha/beta/gamma */
    XCompleter* c;
    char* text;
    XQ_REQUIRE(model != NULL);
    c = XCompleter_create_2(model, NULL);
    XQ_REQUIRE(c != NULL);
    XQ_EQ_I64(XCompleter_completionCount(c), 3);

    /* ① rowsInserted：插行即重建（currentRow 2 → 0 为可观测证据）。 */
    XQ_CHECK(XCompleter_setCurrentRow(c, 2));
    XQ_EQ_I64(XCompleter_currentRow(c), 2);
    XQ_CHECK(XAbstractItemModel_insertRow(model, 3));
    XQ_EQ_I64(XCompleter_currentRow(c), 0);
    XQ_EQ_I64(XCompleter_completionCount(c), 3); /* 新行为空单元格 */

    /* ③ dataChanged：给新行写文本 ⇒ 候选数 3→4。 */
    XQ_CHECK(XAbstractItemModel_setData_2(model, 3, 0, "delta"));
    XQ_EQ_I64(XCompleter_completionCount(c), 4);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "alpha");
    XFree_System(text);

    /* ② modelReset：重置即重建（数据未变，currentRow 复位为证据）。 */
    XQ_CHECK(XCompleter_setCurrentRow(c, 3));
    XQ_EQ_I64(XCompleter_currentRow(c), 3);
    XAbstractItemModel_beginResetModel(model);
    XAbstractItemModel_endResetModel(model);
    XQ_EQ_I64(XCompleter_currentRow(c), 0);
    XQ_EQ_I64(XCompleter_completionCount(c), 4);

    /* ③b dataChanged：候选文本随改值更新（beta → beluga）。 */
    XCompleter_setCompletionPrefix_2(c, "be");
    XQ_EQ_I64(XCompleter_completionCount(c), 1);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "beta");
    XFree_System(text);
    XQ_CHECK(XAbstractItemModel_setData_2(model, 1, 0, "beluga"));
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "beluga");
    XFree_System(text);

    /* ④ layoutChanged：sort（只发布局族信号）后首项跟随新首行。 */
    XCompleter_setCompletionPrefix_2(c, NULL);
    XQ_EQ_I64(XCompleter_completionCount(c), 4);
    XQ_CHECK(XCompleter_setCurrentRow(c, 3));
    XAbstractItemModel_sort(model, 0, 1); /* 降序：gamma 居首 */
    XQ_EQ_I64(XCompleter_currentRow(c), 0);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "gamma");
    XFree_System(text);

    /* ⑤ destroyed：模型先销毁 ⇒ 借用指针摘空、候选清零、不悬垂。 */
    XClassDelete((XClass*)model);
    XQ_CHECK(XCompleter_model(c) == NULL);
    XQ_EQ_I64(XCompleter_completionCount(c), 0);
    XQ_EQ_I64(XCompleter_currentRow(c), -1);
    XQ_CHECK(XCompleter_currentCompletion(c) == NULL);

    /* 销毁后仍可重挂新模型（连接链可用）。 */
    model = xc_makeModel();
    XQ_REQUIRE(model != NULL);
    XCompleter_setModel(c, model);
    XQ_EQ_I64(XCompleter_completionCount(c), 3);

    XClassDelete((XClass*)c);
    XClassDelete((XClass*)model);
}

/**
 * @brief      换模型先断开旧模型连接（旧模型信号不得驱动新候选）。
 * @details    对标 Qt QCompletionModel::setSourceModel 开头
 *             `QObject::disconnect(sourceModel(), nullptr, this, nullptr)`
 *             （qcompleter.cpp:146-147）。验证方式：换模型后手工把 currentRow
 *             置 1，再改**旧模型**数据——若旧 dataChanged 连接仍在，重建会把
 *             currentRow 复位 0；正确断开则应保持 1。随后改**新模型**数据仍
 *             正常联动；置 NULL 后连新模型的信号也全部摘除。
 */
XQ_TEST(XCompleter, modelSwapDisconnectsOldModelSignals)
{
    static const char* const kWa[3] = {"alpha", "beta", "gamma"};
    static const char* const kWb[2] = {"apple", "apricot"};
    XAbstractItemModel* a = xc_makeWords(kWa, 3);
    XAbstractItemModel* b = xc_makeWords(kWb, 2);
    XCompleter* c;
    char* text;
    XQ_REQUIRE(a != NULL && b != NULL);
    c = XCompleter_create_2(a, NULL);
    XQ_REQUIRE(c != NULL);
    /* 直接对账连接表：create_2 已在旧模型挂上 dataChanged/destroyed。 */
    XQ_EQ_I64(XObject_receivers((XObject*)a,
               XSignal(XAbstractItemModel_dataChanged_signal)), 1);
    XQ_EQ_I64(XObject_receivers((XObject*)a,
               XSignal(XObject_destroyed_signal)), 1);
    XCompleter_setCompletionPrefix_2(c, "a");
    XQ_EQ_I64(XCompleter_completionCount(c), 1); /* 仅 alpha */

    /* 换模型：前缀保留，候选按新模型重算（apple/apricot 均命中 "a"）。 */
    XCompleter_setModel(c, b);
    XQ_CHECK(XCompleter_model(c) == b);
    XQ_EQ_I64(XCompleter_completionCount(c), 2);
    /* 〔SP-11 锁补〕setModel 后 completionModel 代理行集/文本随新模型重建
     * （Qt QCompletionModel 以源模型为底、换模型即换底；X 专用代理按
     * rebuild 同步）——L4425「无代理层」残差经 2026-11-23 C11 已不成立。 */
    {
        XAbstractItemModel* proxy = XCompleter_completionModel(c);
        XQ_REQUIRE(proxy != NULL);
        XQ_EQ_I64(XAbstractItemModel_rowCount(proxy),
                  XCompleter_completionCount(c));
        XQ_EQ_STR(XAbstractItemModel_data_2(proxy, 0, 0), "apple");
        XQ_EQ_STR(XAbstractItemModel_data_2(proxy, 1, 0), "apricot");
    }
    /* 直接对账：旧模型连接已摘除，新模型连接已建立。 */
    XQ_EQ_I64(XObject_receivers((XObject*)a,
               XSignal(XAbstractItemModel_dataChanged_signal)), 0);
    XQ_EQ_I64(XObject_receivers((XObject*)a,
               XSignal(XObject_destroyed_signal)), 0);
    XQ_EQ_I64(XObject_receivers((XObject*)b,
               XSignal(XAbstractItemModel_dataChanged_signal)), 1);
    XQ_EQ_I64(XObject_receivers((XObject*)b,
               XSignal(XObject_destroyed_signal)), 1);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "apple");
    XFree_System(text);

    /* 旧模型信号不再驱动重建：currentRow 手工置 1 后应保持。 */
    XQ_CHECK(XCompleter_setCurrentRow(c, 1));
    XQ_EQ_I64(XCompleter_currentRow(c), 1);
    XQ_CHECK(XAbstractItemModel_setData_2(a, 0, 0, "zzz"));
    XQ_EQ_I64(XCompleter_currentRow(c), 1);
    XQ_EQ_I64(XCompleter_completionCount(c), 2);

    /* 新模型照常联动（dataChanged ⇒ 重建、候选文本更新）。 */
    XQ_CHECK(XAbstractItemModel_setData_2(b, 0, 0, "avocado"));
    XQ_EQ_I64(XCompleter_currentRow(c), 0);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "avocado");
    XFree_System(text);

    /* 置 NULL：摘除新模型连接，后续其信号不再影响本补全器。 */
    XCompleter_setModel(c, NULL);
    XQ_CHECK(XCompleter_model(c) == NULL);
    XQ_EQ_I64(XCompleter_completionCount(c), 0);
    {
        XAbstractItemModel* proxy = XCompleter_completionModel(c);
        XQ_REQUIRE(proxy != NULL);
        XQ_EQ_I64(XAbstractItemModel_rowCount(proxy), 0);
    }
    XQ_EQ_I64(XObject_receivers((XObject*)b,
               XSignal(XAbstractItemModel_dataChanged_signal)), 0);
    XQ_EQ_I64(XObject_receivers((XObject*)b,
               XSignal(XObject_destroyed_signal)), 0);
    XQ_CHECK(XAbstractItemModel_setData_2(b, 1, 0, "apricot2"));
    XQ_EQ_I64(XCompleter_completionCount(c), 0);

    XClassDelete((XClass*)c);
    XClassDelete((XClass*)a);
    XClassDelete((XClass*)b);
}

/**
 * @brief      同模型重复 setModel = 完全空操作（不动状态、不发信号）。
 * @details    对标 Qt 6.8 `QCompleter::setModel` 首句同模型早退
 *             `if (oldModel == model) return;`（qcompleter.cpp:1063-1068）：
 *             同模型重复设置既不重连也不重建。此前 X 侧
 *             XCompleter_setModel（XCompleter.c:599-613）的同模型守卫只
 *             覆盖摘/挂信号与赋值，`xcompleter_rebuild` 无条件执行 ⇒
 *             rebuild 副作用（清 matches / m_currentRow=-1 / 清完成串 /
 *             首命中重填 :342-344 / 高亮变化重发 highlighted :346-356）
 *             把调用方手工设置的高亮行打回首行并重发完成类信号。
 *             本用例：设前缀 + 手工高亮行 → 同模型重设 → 行/完成串原样、
 *             highlighted 系列零发射、连接表不叠加；对照组换模型照常
 *             重建（!= 分支既有语义不受同模型早退影响）。
 */
XQ_TEST(XCompleter, setModelSameModelIsNoOp)
{
    static const char* const kWa[3] = {"apricot", "apple", "avocado"};
    static const char* const kWb[2] = {"banana", "blueberry"};
    XAbstractItemModel* a;
    XAbstractItemModel* b;
    XCompleter* c;
    char* text;
    a = xc_makeWords(kWa, 3);
    XQ_REQUIRE(a != NULL);
    c = XCompleter_create_2(a, NULL);
    XQ_REQUIRE(c != NULL);
    XQ_EQ_I64(XCompleter_completionCount(c), 3);

    /* highlighted 系列计数探针（构造期发射不计入——先建后连）。 */
    s_highlighted = 0;
    s_lastRow = -1;
    XObject_connect((XObject*)c,
                      (size_t)XCompleter_highlighted_signal(NULL, NULL),
                      (XObject*)c, xc_slotHighlighted,
                      XConnectionType_Direct);
    XObject_connect((XObject*)c,
                      (size_t)XCompleter_highlightedRow_signal(NULL, 0),
                      (XObject*)c, xc_slotHighlightedRow,
                      XConnectionType_Direct);

    /* 设前缀（"a" 命中 3 行）+ 手工高亮行 1（apple）：rebuild 一旦执行
     * 就会把 currentRow 打回 0（apricot）并重发 highlighted。 */
    XCompleter_setCompletionPrefix_2(c, "a");
    XQ_EQ_I64(XCompleter_completionCount(c), 3);
    XQ_EQ_I64(s_highlighted, 0); /* 首项未变（apricot→apricot），无发射 */
    XQ_CHECK(XCompleter_setCurrentRow(c, 1));
    XQ_EQ_I64(XCompleter_currentRow(c), 1);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "apple");
    XFree_System(text);
    /* Qt 弹层当前导航/选择变化也发 highlighted（qcompleter.cpp:838-876
       _q_completionSelected → _q_complete(index,true)）；X 的弹层导航走
       setCurrentRow，故行真变时成对发 highlighted/highlightedRow。
       旧断言「setCurrentRow 不发 highlighted」锁的是错行为，已订正。 */
    XQ_EQ_I64(s_highlighted, 2); /* 两个探针槽各记一次（文本 + 行）。 */
    XQ_EQ_I64(s_lastRow, 1);

    /* 同模型重设：Qt 同模型早退 ⇒ 状态原样、完成类信号零重发。 */
    XCompleter_setModel(c, a);
    XQ_CHECK(XCompleter_model(c) == a);
    XQ_EQ_I64(XCompleter_currentRow(c), 1);      /* 不被打回 0 */
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "apple");                    /* 不被打回 apricot */
    XFree_System(text);
    XQ_EQ_I64(XCompleter_completionCount(c), 3); /* 候选不变 */
    XQ_EQ_I64(s_highlighted, 2);  /* 同模型早退：不重发（保留导航值）。 */
    XQ_EQ_I64(s_lastRow, 1);      /* highlightedRow 同样保留导航值。 */
    /* 连接表对账：同模型重设不摘/不挂 ⇒ 连接数不叠加（既有守卫语义保持）。 */
    XQ_EQ_I64(XObject_receivers((XObject*)a,
               XSignal(XAbstractItemModel_dataChanged_signal)), 1);
    XQ_EQ_I64(XObject_receivers((XObject*)a,
               XSignal(XObject_destroyed_signal)), 1);

    /* 对照组：换模型走 != 分支照常重建——前缀 "a" 不命中 b ⇒ 候选清零、
     * 行 -1（重建证据）；再清前缀重建出全量首项 banana 且发射 highlighted。 */
    b = xc_makeWords(kWb, 2);
    XQ_REQUIRE(b != NULL);
    XCompleter_setModel(c, b);
    XQ_CHECK(XCompleter_model(c) == b);
    XQ_EQ_I64(XCompleter_completionCount(c), 0); /* "a" 不命中 banana/blueberry */
    XQ_EQ_I64(XCompleter_currentRow(c), -1);
    XCompleter_setCompletionPrefix_2(c, "b");
    XQ_EQ_I64(XCompleter_completionCount(c), 2);
    XQ_EQ_I64(XCompleter_currentRow(c), 0);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "banana");
    XFree_System(text);
    XQ_CHECK(s_highlighted > 0);                 /* 重建路径仍会发射 */
    XQ_EQ_I64(XObject_receivers((XObject*)a,
               XSignal(XAbstractItemModel_dataChanged_signal)), 0);
    XQ_EQ_I64(XObject_receivers((XObject*)b,
               XSignal(XAbstractItemModel_dataChanged_signal)), 1);

    XClassDelete((XClass*)c);
    XClassDelete((XClass*)a);
    XClassDelete((XClass*)b);
}

/* ==================== 键盘采纳发 activated 对 ========================== */
XQ_TEST(XCompleter, acceptCurrentEmitsActivatedPair)
{
    XAbstractItemModel* model = xc_makeModel();
    XCompleter* c;
    XQ_REQUIRE(model != NULL);
    c = XCompleter_create_2(model, NULL);
    XQ_REQUIRE(c != NULL);
    XObject_connect((XObject*)c,
                    (size_t)XCompleter_activated_signal(NULL, NULL),
                    (XObject*)c, xc_slotActivated, XConnectionType_Direct);
    XObject_connect((XObject*)c,
                    (size_t)XCompleter_activatedIndex_signal(NULL, 0, 0),
                    (XObject*)c, xc_slotActivatedIndex,
                    XConnectionType_Direct);

    /* Qt 6.8 qcompleter.cpp:1394-1400 的 Return/Enter/Tab 采纳与鼠标
       点击同一发射点 _q_complete(index,false)：activated(index)+text。
       旧 X 键盘路径只写回文本，零发射。 */
    s_activated = 0;
    s_activatedRow = -1;
    XQ_CHECK(XCompleter_setCurrentRow(c, 1)); /* beta。 */
    XCompleter_acceptCurrent(c);
    XQ_EQ_I64(s_activated, 2);
    XQ_EQ_I64(s_activatedRow, 1);

    XClassDelete((XClass*)c);
    XClassDelete((XClass*)model);
}

/* ==================== complete() 不重建/不重置当前行 ==================== */
XQ_TEST(XCompleter, completeKeepsCurrentRow)
{
    XAbstractItemModel* model = xc_makeModel();
    XCompleter* c;
    char* text;
    XQ_REQUIRE(model != NULL);
    c = XCompleter_create_2(model, NULL);
    XQ_REQUIRE(c != NULL);
    XQ_EQ_I64(XCompleter_completionCount(c), 3);

    /* Qt 6.8 qcompleter.cpp:1500-1526：complete() 不改当前行。旧 X 每次
       complete 都 rebuild ⇒ 下面两断言必红（行被打回 0）。 */
    XQ_CHECK(XCompleter_setCurrentRow(c, 2));
    XCompleter_complete(c);
    XQ_EQ_I64(XCompleter_currentRow(c), 2);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "gamma");
    XFree_System(text);

    /* 前缀真变了才重建：当前行回 0、首项 beta。 */
    XCompleter_setCompletionPrefix_2(c, "b");
    XCompleter_complete(c);
    XQ_EQ_I64(XCompleter_currentRow(c), 0);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "beta");
    XFree_System(text);

    XClassDelete((XClass*)c);
    XClassDelete((XClass*)model);
}

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

/**
 * @brief 补全宿主先销毁 ⇒ 借用指针自摘（= Qt 的 QPointer<QWidget> 语义）。
 * @details Qt 以 `QPointer<QWidget> widget;`（qcompleter_p.h:47）持有补全
 *          宿主 ⇒ 宿主先销毁时指针**自动置空**。X 侧原为裸借用指针且无自摘
 *          ⇒ 宿主销毁后 `widget()` 返**悬垂指针**，而弹层定位/尺寸/高亮
 *          路径（XCompleter.c:575/:595/:688/:887/:1070）都会解引用它
 *          ⇒ 用-after-free。
 * @note 〔2026-11-21 主线程 Qt 对齐〕新增 `xc_widgetDestroyedSlot` +
 *       `XCompleter_setWidget` 的 destroyed 连接后，本用例锁住该语义。
 */
XQ_TEST(XCompleter, widgetDestroyedSelfClears)
{
    XCompleter* c = XCompleter_create(NULL);
    XWidget* host = XWidget_create(NULL, 0);

    XQ_REQUIRE(c != NULL);
    XQ_REQUIRE(host != NULL);
    XCompleter_setWidget(c, host);
    XQ_CHECK(XCompleter_widget(c) == host);
    /* 宿主先销毁 ⇒ 借用指针必须自摘（Qt QPointer 语义）。 */
    XClassDelete((XClass*)host);
    XQ_CHECK(XCompleter_widget(c) == NULL);
    XClassDelete((XClass*)c);
}

/**
 * @brief maxVisibleItems 真消费：弹层可见行数按该上限封顶（Qt 口径）。
 * @details 对标 Qt 6.8 `QCompleterPrivate::showPopup`：
 *          `int h = (popup->sizeHintForRow(0) * qMin(maxVisibleItems,
 *          popup->model()->rowCount()) + 3) + 3;`（util/qcompleter.cpp:892）
 *          ⇒ **弹层高度按 maxVisibleItems 封顶**；Qt 缺省 7
 *          （util/qcompleter.cpp:796）。X 侧此前**写死 6 行**
 *          （XCompleter.c 的弹层几何），⇒ maxVisibleItems 是**死开关**
 *          （2026-11-21「仅状态承载」形态审计查出：字段只被 getter 读）。
 *          行高沿用本库固定 24px（Qt 取 sizeHintForRow(0)，本库列表无逐行
 *          sizeHint 通道），边框 4px ⇒ 弹层高 = 行数 × 24 + 4。
 * @note 负值口径：Qt `setMaxVisibleItems` 负值 **qWarning + 保留原值**
 *       （util/qcompleter.cpp:1702-1711）⇒ X 侧静默保留原值。
 */
XQ_TEST(XCompleter, maxVisibleItemsCapsPopupRows)
{
    XAbstractItemModel* model = xc_makeModel();   /* 3 行候选 */
    XCompleter* c;
    XLineEdit* editor;
    XWidget* popup;

    XQ_REQUIRE(model != NULL);
    c = XCompleter_create_2(model, NULL);
    editor = XLineEdit_create(NULL, 0);
    XQ_REQUIRE(c != NULL && editor != NULL);
    XCompleter_setWidget(c, (XWidget*)editor);
    XWidget_show((XWidget*)editor);

    /* 缺省 7（Qt 6.8 探针）⇒ 3 行候选全显示 ⇒ 弹层高 3×24+4。 */
    XQ_EQ_I64(XCompleter_maxVisibleItems(c), 7);
    XCompleter_complete(c);
    popup = XCompleter_popup(c);
    XQ_REQUIRE(popup != NULL);
    XQ_EQ_I64(XWidget_height(popup), 3 * 24 + 4);

    /* 上限 2 ⇒ 弹层只显示 2 行（此前恒 6 行封顶、该开关无效）。 */
    XCompleter_setMaxVisibleItems(c, 2);
    XQ_EQ_I64(XCompleter_maxVisibleItems(c), 2);
    XCompleter_complete(c);
    popup = XCompleter_popup(c);
    XQ_REQUIRE(popup != NULL);
    XQ_EQ_I64(XWidget_height(popup), 2 * 24 + 4);

    /* 负值被拒（Qt：qWarning + 保留原值，util/qcompleter.cpp:1702-1711）。 */
    XCompleter_setMaxVisibleItems(c, -1);
    XQ_EQ_I64(XCompleter_maxVisibleItems(c), 2);

    XCompleter_hidePopup(c);
    XClassDelete((XClass*)editor);
    XClassDelete((XClass*)c);
    XClassDelete((XClass*)model);
}

/**
 * @brief      UnfilteredPopupCompletion 不过滤（Qt 口径：代理 unfiltered）。
 * @details    对标 Qt QCompleter::setCompletionMode（util/qcompleter.cpp:
 *             1121-1138）：`d->proxy->setFiltered(mode !=
 *             UnfilteredPopupCompletion);` ⇒ 该模式下**代理不过滤**，
 *             弹层列出模型全部行（无视前缀）。此前本库三种模式同一条
 *             路径（恒按前缀过滤）⇒ 该枚举值是**死值**。
 */
XQ_TEST(XCompleter, unfilteredPopupCompletionListsAllRows)
{
    XAbstractItemModel* model = xc_makeModel();   /* alpha/beta/gamma 三行 */
    XCompleter* c;
    XString* prefix;
    XQ_REQUIRE(model != NULL);
    c = XCompleter_create_2(model, NULL);
    XQ_REQUIRE(c != NULL);

    prefix = XString_create_utf8("al");
    XQ_REQUIRE(prefix != NULL);

    /* 过滤模式（PopupCompletion）：前缀只命中 alpha。 */
    XCompleter_setCompletionMode(c, XCompleterCompletionMode_PopupCompletion);
    XCompleter_setCompletionPrefix(c, prefix);
    XQ_EQ_I64(XCompleter_completionCount(c), 1);

    /* 不过滤模式：列出全部三行（无视前缀）。 */
    XCompleter_setCompletionMode(c,
        XCompleterCompletionMode_UnfilteredPopupCompletion);
    XQ_EQ_I64(XCompleter_completionCount(c), 3);

    XClassDelete((XClass*)prefix);
    XClassDelete((XClass*)c);
    XClassDelete((XClass*)model);
}

/**
 * @brief completionModel() 返回过滤代理模型（Qt QCompletionModel 口径）。
 * @details Qt `QCompleter::completionModel()`（qcompleter.cpp:1792-1795）返回
 *          `d->proxy`（行集 = 命中候选、单列 = completionColumn）；不是源
 *          模型。2026-11-23 C11：X 由补全器持有专用代理模型并按 rebuild
 *          同步，指针稳定、行数/文本随前缀变化刷新。
 */
XQ_TEST(XCompleter, completionModelIsFilteredProxy)
{
    XAbstractItemModel* model = xc_makeModel();
    XCompleter* c;
    XAbstractItemModel* proxy;

    XQ_REQUIRE(model != NULL);
    c = XCompleter_create_2(model, NULL);
    XQ_REQUIRE(c != NULL);

    /* 空前缀 ⇒ 全部命中；代理 = 过滤行集 + 单列 + 补全列文本。 */
    proxy = XCompleter_completionModel(c);
    XQ_REQUIRE(proxy != NULL);
    XQ_CHECK_MSG(proxy != model, "completionModel 不应返回源模型");
    XQ_EQ_I64(XAbstractItemModel_rowCount(proxy),
              XCompleter_completionCount(c));
    XQ_EQ_I64(XAbstractItemModel_columnCount(proxy), 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(proxy, 0, 0), "alpha");

    /* 前缀过滤：代理行集随 rebuild 刷新，指针不变。 */
    XCompleter_setCompletionPrefix_2(c, "al");
    XQ_EQ_I64(XCompleter_completionCount(c), 1);
    XQ_EQ_I64(XAbstractItemModel_rowCount(proxy), 1);
    XQ_EQ_STR(XAbstractItemModel_data_2(proxy, 0, 0), "alpha");
    XQ_CHECK(XCompleter_completionModel(c) == proxy);

    /* 无命中 ⇒ 0 行。 */
    XCompleter_setCompletionPrefix_2(c, "zzz");
    XQ_EQ_I64(XCompleter_completionCount(c), 0);
    XQ_EQ_I64(XAbstractItemModel_rowCount(proxy), 0);

    XClassDelete((XClass*)c);
    XClassDelete((XClass*)model);
}

/** @brief 给 (row, completionColumn=0) 写一条角色数据的夹具（GAP-05）。 */
static bool xc_writeRole(XAbstractItemModel* m, int row, int role,
                         const char* utf8)
{
    XMap* map = XMap_create(sizeof(int), sizeof(const XString*), Xint_compare);
    XString* v = utf8 ? XString_create_utf8(utf8) : NULL;
    bool ok;
    XMap_insert_base((XMapBase*)map, &role, &v);
    ok = XAbstractItemModel_setItemData(m, row, 0, map);
    if (v) XClassDelete((XClass*)v);
    XClassDelete((XClass*)map);
    return ok;
}

/**
 * @brief      GAP-05：setCompletionRole 任意角色可过滤/补全（验收矩阵 B）。
 * @details    逐角色稀疏表落地后（模型 setItemData 写任意角色、dataRole
 *             读回），补全器按 completionRole 取数即对齐 Qt
 *             QCompleter::completionRole（qcompleter.cpp:1648-1655——Qt
 *             对任意角色经 model->data(index, role) 取补全文本）：
 *             ① 全部行写 role5 ⇒ setCompletionRole(5) 命中数=行数、
 *                currentCompletion=role5 文本；切回 role0 回 Display；
 *             ② 部分行无 role5 条目 ⇒ 稀疏表下被排除（Qt 无效 QVariant
 *                同口径）；
 *             ③ 平移对齐（评审回归计划③核心锁，直钉 7 信号 rebuild 链
 *                XCompleter.c attach 的 rowsInserted/rowsRemoved/
 *                columnsInserted/columnsRemoved/layoutChanged）：写
 *                row1 role5 → insertRows(0,1) ⇒ dataRole(2,…,5) 命中且
 *                与 Display row2 同行、补全候选跟随；removeRows 回来；
 *                removeRows 删带数据行 ⇒ NULL；列增删同款；sort 后逐角色
 *                文本与 Display 同行（整行交换跟随重排）。
 */
XQ_TEST(XCompleter, completionRolePerRoleData)
{
    static const char* const kWords[3] = {"alpha", "beta", "gamma"};
    XAbstractItemModel* model = xc_makeWords(kWords, 3);
    XCompleter* c;
    char* text;
    XQ_REQUIRE(model != NULL);
    c = XCompleter_create_2(model, NULL);
    XQ_REQUIRE(c != NULL);

    /* ① 全部行写 role5 ⇒ role5 补全全量命中、文本为 role5 值。 */
    XQ_CHECK(xc_writeRole(model, 0, 5, "五-alpha"));
    XQ_CHECK(xc_writeRole(model, 1, 5, "五-beta"));
    XQ_CHECK(xc_writeRole(model, 2, 5, "五-gamma"));
    XCompleter_setCompletionRole(c, 5);
    XQ_EQ_I64(XCompleter_completionCount(c), 3);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "五-alpha");
    XFree_System(text);
    /* role5 前缀过滤同样生效。 */
    XCompleter_setCompletionPrefix_2(c, "五-b");
    XQ_EQ_I64(XCompleter_completionCount(c), 1);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "五-beta");
    XFree_System(text);
    XCompleter_setCompletionPrefix_2(c, NULL);
    /* 切回 role0：Display 主通道（XCompleter.c:1203 已按 m_completionRole
       透传 dataRole；Display 走 m_cells 不受稀疏表影响）。 */
    XCompleter_setCompletionRole(c, 0);
    XQ_EQ_I64(XCompleter_completionCount(c), 3);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "alpha");
    XFree_System(text);

    /* ② 部分行无 role5 条目 ⇒ 被排除（稀疏表口径）。 */
    XQ_CHECK(xc_writeRole(model, 1, 5, NULL));  /* 擦除 beta 行的 role5。 */
    XCompleter_setCompletionRole(c, 5);
    XQ_EQ_I64(XCompleter_completionCount(c), 2);

    /* ③ 平移对齐：先清掉全部 role5，只留 row1 一条，观察结构操作。 */
    XQ_CHECK(xc_writeRole(model, 0, 5, NULL));
    XQ_CHECK(xc_writeRole(model, 2, 5, NULL));
    XQ_CHECK(xc_writeRole(model, 1, 5, "T-b"));
    XCompleter_setCompletionRole(c, 5);
    XQ_EQ_I64(XCompleter_completionCount(c), 1);

    /* rowsInserted：条目整体下移（(1,0)→(2,0)），补全候选跟随。 */
    XQ_CHECK(XAbstractItemModel_insertRows(model, 0, 1));
    XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(model, 2, 0, 5)),
              "T-b");
    XQ_EQ_STR(XAbstractItemModel_data_2(model, 2, 0), "beta");
    XQ_EQ_I64(XCompleter_completionCount(c), 1);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "T-b");   /* rebuild 读的是平移后的行。 */
    XFree_System(text);

    /* rowsRemoved：删头上的空行 0（不在移除区间内 ⇒ 平移 -1 回 row1）。 */
    XQ_CHECK(XAbstractItemModel_removeRows(model, 0, 1));
    XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(model, 1, 0, 5)),
              "T-b");
    XQ_EQ_I64(XCompleter_completionCount(c), 1);
    /* 删带数据行 ⇒ 条目随行释放、候选清零。 */
    XQ_CHECK(XAbstractItemModel_removeRows(model, 1, 1));
    XQ_CHECK(XAbstractItemModel_dataRole(model, 1, 0, 5) == NULL);
    XQ_EQ_I64(XCompleter_completionCount(c), 0);

    /* columnsInserted/columnsRemoved：列平移同款。 */
    XQ_CHECK(XAbstractItemModel_insertColumns(model, 0, 1));
    XAbstractItemModel_setDimension(model, 3, 2);
    XQ_CHECK(xc_writeRole(model, 2, 5, "T-c"));
    XQ_CHECK(XAbstractItemModel_insertColumns(model, 0, 1));
    XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(model, 2, 1, 5)),
              "T-c");
    XCompleter_setCompletionColumn(c, 1);
    XQ_EQ_I64(XCompleter_completionCount(c), 1);
    XQ_CHECK(XAbstractItemModel_removeColumns(model, 0, 1));
    XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(model, 2, 0, 5)),
              "T-c");
    XCompleter_setCompletionColumn(c, 0);

    /* layoutChanged（sort 整行交换跟随重排）：role 文本与 Display 同行。 */
    XAbstractItemModel_setDimension(model, 3, 1);
    XQ_CHECK(XAbstractItemModel_setData_2(model, 0, 0, "bbb"));
    XQ_CHECK(XAbstractItemModel_setData_2(model, 1, 0, "aaa"));
    XQ_CHECK(XAbstractItemModel_setData_2(model, 2, 0, "ccc"));
    XQ_CHECK(xc_writeRole(model, 0, 5, "RB"));
    XQ_CHECK(xc_writeRole(model, 1, 5, "RA"));
    XQ_CHECK(xc_writeRole(model, 2, 5, "RC"));
    XAbstractItemModel_sort(model, 0, 0);   /* 升序 aaa/bbb/ccc。 */
    XQ_EQ_STR(XAbstractItemModel_data_2(model, 0, 0), "aaa");
    XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(model, 0, 0, 5)),
              "RA");
    XQ_EQ_STR(XString_toUtf8(XAbstractItemModel_dataRole(model, 1, 0, 5)),
              "RB");
    XCompleter_setCompletionRole(c, 5);
    XQ_EQ_I64(XCompleter_completionCount(c), 3);
    text = xc_current(c);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "RA");   /* rebuild 后首项 = 新首行的 role 文本。 */
    XFree_System(text);

    XClassDelete((XClass*)c);
    XClassDelete((XClass*)model);
}
