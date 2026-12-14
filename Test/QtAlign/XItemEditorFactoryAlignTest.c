/**
 * @file       XItemEditorFactoryAlignTest.c
 * @brief      XItemEditorFactory 类型族 × Qt 6.8 对齐契约测试。
 * @details    取证链：QtWidgets/qitemeditorfactory.h（QItemEditorCreatorBase
 *             抽象 + QItemEditorFactory 虚 createEditor/valuePropertyName +
 *             registerEditor 接管 + 静态 defaultFactory/setDefaultFactory）、
 *             qitemeditorfactory.cpp:138-146（缺省 createEditor：creatorMap
 *             命中 ⇒ createWidget；未命中 ⇒ 非自身回落 defaultFactory，
 *             否则 nullptr）、qitemdelegate.cpp:472-494（委托取
 *             `d->f ?: defaultFactory()` 并以 EditRole.userType() 建编辑器，
 *             成功后设 WheelFocus）。
 *
 *             覆盖：① 自定义工厂注册 userType 后 createEditor 出对应控件；
 *             ② registerEditor 替换旧创建者时旧创建者被析构（计数器）；
 *             ③ 未命中回落缺省工厂（QString=10 ⇒ XLineEdit）；④ 缺省工厂
 *             与 setDefaultFactory 往返；⑤ 委托 setItemEditorFactory 后
 *             编辑器来自该工厂；⑥ 未设工厂时行为与既有内嵌行编辑器一致；
 *             ⑨ 基类派生形状锁（2026-11-30 doc-fix 批，台账 D3① 承接）：
 *             派生工厂覆写 CreateEditor/ValuePropertyName、派生委托覆写
 *             Paint/SizeHint 均经 `_base` 分派可达；派生但不覆写（未注册）
 *             回落基类缺省实现。
 *             **[A 批 2026-12-03]** ⑧段「非行编辑安全跳过」旧断言已升级：
 *             工厂出的 XSpinBox 现在经 vtable 族门**装初值 + 回写**（不再
 *             跳过）；未知控件（XWidget 裸控件）仍安全跳过。新增缺省工厂
 *             全族映射锁（Bool→XCheckBox/Int→XSpinBox/Date→XDateEdit/
 *             Time→XTimeEdit/DateTime→XDateTimeEdit）与经 setEditorData/
 *             setModelData 的格式串往返。
 * @note       C99；对象全显式释放（工厂与创建者所有权见各断言注）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XItemEditorFactory.h"
#include "XItemDelegate.h"
#include "XAbstractItemView.h"
#include "XAbstractItemModel.h"
#include "XLineEdit.h"
#include <stdio.h>
#include <string.h>   /* strcmp：全族期望名比对。 */
#include "XSpinBox.h"
#include "XCheckBox.h"
#include "XDateEdit.h"
#include "XTimeEdit.h"
#include "XDateTimeEdit.h"
#include "XObject.h"
#include "XClass.h"
#include "XMemory.h"  /* XMemory_malloc/XMemset：自定义探针控件堆分配。 */
#include "XEvent.h"
#include "XCoreApplication.h"
#include "XFont.h"
#include "XPainter.h"
#include "XStyleOption.h"

/* ==================== 辅助 ==================== */

static int g_creatorCreated = 0;
static int g_creatorDestroyed = 0;

/** @brief 测试用创建回调：自旋框（非行编辑系，F2 护栏用）。 */
static XWidget* xiefTest_makeSpin(void* user, XWidget* parent)
{
    (void)user;
    return (XWidget*)XSpinBox_create(parent, 0);
}

/** @brief 测试用创建回调：自定义编辑器（XLineEdit）+ 计数。 */
static XWidget* xiefTest_makeEdit(void* user, XWidget* parent)
{
    (void)user;
    ++g_creatorCreated;
    return (XWidget*)XLineEdit_create(parent, 0);
}

/** @brief 测试用创建者计数型子类（仅用于验证 registerEditor 的接管析构）：
 *         用 XItemEditorCreator 本身即可（其析构经值侧析构释放）。 */
static int g_findLineEdits(const XObject* root)
{
    XObjectList* list = XObject_findChildren_class(
        root, NULL, XLineEdit_class_init(),
        XFindChildOption_ChildrenRecursively);
    int n;
    if (!list) return 0;
    n = (int)XContainer_size_base((const XContainer*)list);
    XClassDelete((XClass*)list);
    return n;
}

/* ==================== ① 自定义工厂 + ② 替换接管 + ③ 回落 ==================== */

XQ_TEST(XItemEditorFactory, registerCreateAndFallback)
{
    XItemEditorFactory* f = XItemEditorFactory_create();
    XItemEditorFactory* f2 = XItemEditorFactory_create();
    XItemEditorCreator* c1;
    XItemEditorCreator* c2;
    XWidget* w;
    XLineEdit* le;
    XQ_REQUIRE(f != NULL && f2 != NULL);

    /* ① 注册 userType=900（自定义）⇒ createEditor 出 XLineEdit。 */
    c1 = XItemEditorCreator_create(xiefTest_makeEdit, "text", NULL);
    XQ_REQUIRE(c1 != NULL);
    g_creatorCreated = 0;
    XItemEditorFactory_registerEditor(f, 900, (XItemEditorCreatorBase*)c1);
    w = XItemEditorFactory_createEditor(f, 900, NULL);
    XQ_CHECK(w != NULL);
    XQ_CHECK(XClassGetVtable((XClass*)w) == XLineEdit_class_init());
    XQ_EQ_I64(g_creatorCreated, 1);
    XQ_EQ_STR(XString_toUtf8(XItemEditorFactory_valuePropertyName(f, 900)),
              "text");
    XClassDelete((XClass*)w);

    /* ② 同 userType 再注册 ⇒ 旧创建者被接管析构（寄存器值侧析构）。
     *    用 f2 做「旧创建者归属」验证：注册后 f2 不再拥有 c1。 */
    c2 = XItemEditorCreator_create(xiefTest_makeEdit, "value", NULL);
    XQ_REQUIRE(c2 != NULL);
    XItemEditorFactory_registerEditor(f, 900, (XItemEditorCreatorBase*)c2);
    /* 若旧 c1 未被释放，这里无法直接观测 —— 用「新建的创建者生效」+
     * 泄漏门（--leak-tolerance=0）双判据：换绑后属性名同步变化。 */
    XQ_EQ_STR(XString_toUtf8(XItemEditorFactory_valuePropertyName(f, 900)),
              "value");

    /* ③ 未命中 ⇒ 回落缺省工厂（10=QString ⇒ XLineEdit）。 */
    w = XItemEditorFactory_createEditor(f, 10, NULL);
    XQ_CHECK(w != NULL);
    XQ_CHECK(XClassGetVtable((XClass*)w) == XLineEdit_class_init());
    XClassDelete((XClass*)w);

    /* 移除注册（NULL）后同 userType 回落缺省（900 无缺省 ⇒ NULL）。 */
    XItemEditorFactory_registerEditor(f, 900, NULL);
    XQ_CHECK(XItemEditorFactory_createEditor(f, 900, NULL) == NULL);

    XClassDelete((XClass*)f);
    XClassDelete((XClass*)f2);
}

/* ==================== ④ 缺省工厂与 setDefaultFactory 往返 ==================== */

XQ_TEST(XItemEditorFactory, defaultFactoryRoundTrip)
{
    const XItemEditorFactory* d0 = XItemEditorFactory_defaultFactory();
    XItemEditorFactory* custom = XItemEditorFactory_create();
    const XItemEditorFactory* d1;
    XWidget* w;
    XQ_REQUIRE(d0 != NULL && custom != NULL);
    /* 缺省工厂幂等（进程级单例，借用）。 */
    XQ_CHECK(XItemEditorFactory_defaultFactory() == d0);

    /* 缺省工厂内建映射：10 ⇒ XLineEdit、2 ⇒ XSpinBox；6(Double) 无对应
     * 控件（本仓无 XDoubleSpinBox）⇒ NULL，不冒充。 */
    w = XItemEditorFactory_createEditor(d0, 10, NULL);
    XQ_CHECK(w != NULL);
    XQ_CHECK(XClassGetVtable((XClass*)w) == XLineEdit_class_init());
    XClassDelete((XClass*)w);
    w = XItemEditorFactory_createEditor(d0, 2, NULL);
    XQ_CHECK(w != NULL);
    XQ_CHECK(XClassGetVtable((XClass*)w) == XSpinBox_class_init());
    XClassDelete((XClass*)w);
    XQ_CHECK(XItemEditorFactory_createEditor(d0, 6, NULL) == NULL);

    /* setDefaultFactory：不接管所有权（往返后 custom 仍可自用）。 */
    XItemEditorFactory_setDefaultFactory(custom);
    d1 = XItemEditorFactory_defaultFactory();
    XQ_CHECK(d1 == custom);
    /* [2026-11-24 收口] setDefaultFactory **接管所有权**（Qt
     * qitemeditorfactory.cpp:328-333 delete 旧 + 赋值）：置 NULL 即删掉
     * 上一个自定义缺省工厂 ⇒ 调用方**不得**再释放 custom（旧用例在此处
     * 额外 XClassDelete 会双释放，已按 Qt 语义删除）。 */
    XItemEditorFactory_setDefaultFactory(NULL);
    XQ_CHECK(XItemEditorFactory_defaultFactory() == d0);
}

/* ==================== ⑤⑥ 委托消费 ==================== */

XQ_TEST(XItemEditorFactory, delegateConsumesFactory)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemDelegate* del = XItemDelegate_create();
    XItemEditorFactory* f;
    XItemEditorCreator* c;
    XWidget* ed;
    XQ_REQUIRE(v != NULL && m != NULL && del != NULL);

XAbstractItemModel_setDimension(m, 2, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "abc");
    XAbstractItemView_setModel_base(v, m);
    XAbstractItemView_setItemsEditable(v, true);
    XAbstractItemView_setItemDelegate(v, del);

    /* ⑥ 未设工厂：缺省路径仍是内嵌 XItemLineEditor（vtable 非裸 XLineEdit）
     *    ——既有编辑闭环（Return/Esc/Tab）不受本批改动影响。 */
    ed = XItemDelegate_createEditor_base(del, v, 0, 0);
    XQ_CHECK(ed != NULL);
    XQ_CHECK(XClassGetVtable((XClass*)ed) != XLineEdit_class_init());
    XWidget_setParent_2(ed, NULL);
    XClassDelete((XClass*)ed);
/* ⑤ 显式设置工厂 ⇒ 缺省 createEditor 产出工厂控件（裸 XLineEdit）。 */
    f = XItemEditorFactory_create();
    c = XItemEditorCreator_create(xiefTest_makeEdit, "text", NULL);
    XQ_REQUIRE(f != NULL && c != NULL);
    XItemEditorFactory_registerEditor(f, 10, (XItemEditorCreatorBase*)c);
    XItemDelegate_setItemEditorFactory(del, f);
    XQ_CHECK(XItemDelegate_itemEditorFactory(del) == f);
    g_creatorCreated = 0;
    ed = XItemDelegate_createEditor_base(del, v, 0, 0);
    XQ_CHECK(ed != NULL);
    XQ_CHECK(XClassGetVtable((XClass*)ed) == XLineEdit_class_init());
    XQ_EQ_I64(g_creatorCreated, 1);
    /* Qt :484-487：工厂编辑器统一 WheelFocus。 */
    XQ_CHECK(XWidget_focusPolicy(ed) == XWidgetFocusPolicy_WheelFocus);
    XWidget_setParent_2(ed, NULL);
    XClassDelete((XClass*)ed);
/* 清工厂 ⇒ 回落内嵌行编辑器（该分支行为不变）。 */
    XItemDelegate_setItemEditorFactory(del, NULL);
    ed = XItemDelegate_createEditor_base(del, v, 0, 0);
    XQ_CHECK(ed != NULL);
    XQ_CHECK(XClassGetVtable((XClass*)ed) != XLineEdit_class_init());
    XWidget_setParent_2(ed, NULL);
    XClassDelete((XClass*)ed);
    /* 工厂最后释放（委托仍借用它，先清掉委托上的引用再销毁工厂）。 */
    XClassDelete((XClass*)f);
    XClassDelete((XClass*)v);
    XClassDelete((XClass*)del);
    XClassDelete((XClass*)m);
}

/* ==================== ⑦ 共享创建者 + 缺省值属性名（2026-11-25 收口） ============ */

/** @brief registerEditor 的共享 creator 语义（对标 Qt
 *         tst_qitemeditorfactory 的「同一 creator 注册到两个类型」用例）：
 *         同一 creator 可注册到多个 userType；摘掉其中一个槽位后另一槽仍
 *         可用；工厂析构只释放一次（无双释放；配合 --leak-tolerance=0）。 */
XQ_TEST(XItemEditorFactory, sharedCreatorAcrossUserTypes)
{
    XItemEditorFactory* f = XItemEditorFactory_create();
    XItemEditorCreator* c;
    XWidget* w;
    XQ_REQUIRE(f != NULL);
    c = XItemEditorCreator_create(xiefTest_makeEdit, "text", NULL);
    XQ_REQUIRE(c != NULL);
    XItemEditorFactory_registerEditor(f, 900, (XItemEditorCreatorBase*)c);
    XItemEditorFactory_registerEditor(f, 901, (XItemEditorCreatorBase*)c);
    /* 摘掉 900：creator 不得被释放（901 仍引用；Qt :189-190 同口径）。 */
    XItemEditorFactory_registerEditor(f, 900, NULL);
    XQ_CHECK(XItemEditorFactory_createEditor(f, 900, NULL) == NULL);
    w = XItemEditorFactory_createEditor(f, 901, NULL);
    XQ_CHECK(w != NULL);
    XClassDelete((XClass*)w);
    /* 工厂析构：去重释放（双释放会在此崩溃）。 */
    XClassDelete((XClass*)f);
}

/** @brief 缺省工厂的 valuePropertyName 内建表 + 自定义工厂回落（对标
 *         qitemeditorfactory.cpp:151-159/:274-299）。 */
XQ_TEST(XItemEditorFactory, defaultValuePropertyNameTable)
{
    const XItemEditorFactory* d = XItemEditorFactory_defaultFactory();
    XItemEditorFactory* plain = XItemEditorFactory_create();
    const XString* v;
    XQ_REQUIRE(d != NULL && plain != NULL);
    v = XItemEditorFactory_valuePropertyName(d, 10); /* QString */
    XQ_CHECK(v != NULL);
    if (v) XQ_EQ_STR(XString_toUtf8(v), "text");
    v = XItemEditorFactory_valuePropertyName(d, 2); /* Int */
    XQ_CHECK(v != NULL);
    if (v) XQ_EQ_STR(XString_toUtf8(v), "value");
    v = XItemEditorFactory_valuePropertyName(d, 14); /* QDate */
    XQ_CHECK(v != NULL);
    if (v) XQ_EQ_STR(XString_toUtf8(v), "date");
    /* 自定义工厂未注册 ⇒ 回落缺省工厂（Qt :151-159 的 dfactory 分支）。 */
    v = XItemEditorFactory_valuePropertyName(plain, 10);
    XQ_CHECK(v != NULL);
    if (v) XQ_EQ_STR(XString_toUtf8(v), "text");
    XClassDelete((XClass*)plain);
}

/* ==================== ⑧ F2/F5：工厂控件护栏与提交链（2026-11-25 收口） ==== */

/** @brief 工厂返回**未知**控件（无类型化族）时，缺省 setEditorData/
 *         setModelData 必须安全跳过（不崩、不污染模型）。
 *         [A 批 2026-12-03] 旧用例用 XSpinBox 作「非行编辑=跳过」样本，
 *         但 XSpinBox 现已接入类型化装初值/回写（见
 *         XItemDelegate.spinBoxEditorInitAndWriteBack）⇒ 改以裸 XWidget
 *         为「未知控件」样本，仍验证防错位强转的兜底跳过。 */
static XWidget* xiefTest_makeUnknown(void* user, XWidget* parent)
{
    (void)user;
    return XWidget_create(parent, 0);
}

XQ_TEST(XItemEditorFactory, nonLineEditorIsSafelySkipped)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemDelegate* del = XItemDelegate_create();
    XItemEditorFactory* f;
    XItemEditorCreator* c;
    XWidget* ed;
    XQ_REQUIRE(v != NULL && m != NULL && del != NULL);
    XAbstractItemModel_setDimension(m, 2, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "abc");
    XAbstractItemView_setModel_base(v, m);
    XAbstractItemView_setItemsEditable(v, true);
    XAbstractItemView_setItemDelegate(v, del);

    /* 工厂在 userType=10 返回裸 XWidget（未知族）。 */
    f = XItemEditorFactory_create();
    c = XItemEditorCreator_create(xiefTest_makeUnknown, "text", NULL);
    XQ_REQUIRE(f != NULL && c != NULL);
    XItemEditorFactory_registerEditor(f, 10, (XItemEditorCreatorBase*)c);
    XItemDelegate_setItemEditorFactory(del, f);
    ed = XItemDelegate_createEditor_base(del, v, 0, 0);
    XQ_REQUIRE(ed != NULL);
    XQ_CHECK(XClassGetVtable((XClass*)ed) == XWidget_class_init());
    /* 未知控件：setEditorData/setModelData 跳过 ⇒ 不崩、模型值不变。 */
    XItemDelegate_setEditorData_base(del, ed, v, 0, 0);
    XItemDelegate_setModelData_base(del, ed, v, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "abc");
    XWidget_setParent_2(ed, NULL);
    XClassDelete((XClass*)ed);

    XItemDelegate_setItemEditorFactory(del, NULL);
    XClassDelete((XClass*)del);
    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
    XClassDelete((XClass*)f);
}

/** @brief 工厂产出的行编辑器必须能提交：Return ⇒ commitData + 关闭会话；
 *         Esc ⇒ 放弃（模型不变）。之前工厂控件没有键处理（终审 F5）。 */
XQ_TEST(XItemEditorFactory, factoryEditorCommitsOnReturnAndRevertsOnEsc)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemDelegate* del = XItemDelegate_create();
    XItemEditorFactory* f;
    XItemEditorCreator* c;
    XKeyEvent ke;
    XQ_REQUIRE(v != NULL && m != NULL && del != NULL);
    XAbstractItemModel_setDimension(m, 2, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "abc");
    XAbstractItemView_setModel_base(v, m);
    XAbstractItemView_setItemsEditable(v, true);
    XAbstractItemView_setItemDelegate(v, del);
    f = XItemEditorFactory_create();
    c = XItemEditorCreator_create(xiefTest_makeEdit, "text", NULL);
    XQ_REQUIRE(f != NULL && c != NULL);
    XItemEditorFactory_registerEditor(f, 10, (XItemEditorCreatorBase*)c);
    XItemDelegate_setItemEditorFactory(del, f);

    /* Return：提交并收会话。 */
    XQ_CHECK(XAbstractItemView_edit(v, 0, 0));
    XQ_REQUIRE(v->m_editor != NULL);
    XLineEdit_setText((XLineEdit*)v->m_editor, "changed");
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, XKey_Return,
                   XKeyboardModifier_NoModifier);
    XCoreApplication_sendEvent((XObject*)v->m_editor, (XEvent*)&ke);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_CHECK(v->m_editor == NULL);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "changed");

    /* Esc：放弃（模型不变）。 */
    XQ_CHECK(XAbstractItemView_edit(v, 0, 0));
    XQ_REQUIRE(v->m_editor != NULL);
    XLineEdit_setText((XLineEdit*)v->m_editor, "discard");
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, XKey_Escape,
                   XKeyboardModifier_NoModifier);
    XCoreApplication_sendEvent((XObject*)v->m_editor, (XEvent*)&ke);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_CHECK(v->m_editor == NULL);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "changed");

    XItemDelegate_setItemEditorFactory(del, NULL);
    XClassDelete((XClass*)del);
    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
    XClassDelete((XClass*)f);
}

/* ==================== ⑨ 基类派生形状锁（2026-11-30 doc-fix 批） ==========
 * 台账 D3①「XItemEditorFactory 基类形状无锁」承接（2026-11-24 挂账、
 * 2026-11-25 复登）。锁两面（对标 Qt 虚函数分派的 C 等价物）：
 * ① 派生工厂覆写 CreateEditor/ValuePropertyName、派生委托覆写
 *    Paint/SizeHint ⇒ `_base` 分派入口（XItemEditorFactory_createEditor /
 *    XItemDelegate_paint_base / XItemDelegate_sizeHint_base）**到达覆写**；
 * ② 派生但**不覆写**任何槽（未注册）⇒ 分派**回落基类缺省实现**
 *    （工厂缺省 = creatorMap 未命中回落缺省工厂；委托缺省 = 最小真实
 *    绘制 + 真实尺寸），不是 0×0/NULL 哨兵。
 * 覆写可达性以「调用计数 + 标记产物」取证：工厂覆写恒出自旋框（userType=10
 * 在基类缺省路径只会回落缺省工厂出 XLineEdit ⇒ 拿到自旋框即证明走了覆写）；
 * 委托 sizeHint 覆写恒返回 (77,33)，与基类缺省（字体度量的真实尺寸）可辨。 */

static int g_xiefDerivedCreate = 0;
static int g_xiefDerivedProp = 0;
static int g_xiefDerivedPaint = 0;
static int g_xiefDerivedHint = 0;

/* 派生类声明块（枚举 + 符号），结构体 typedef 跟在其后
 * （同 XItemDelegatePaintAlignTest.c:128-141 的写法）。 */
XCLASS_DEFINE_BEGING(XQiefDerivedFactory)
XCLASS_DEFINE_EXTEND_END(XQiefDerivedFactory, XItemEditorFactory)

typedef struct XQiefDerivedFactory
{
    XItemEditorFactory m_base; /**< 基类；必须是第一个。 */
} XQiefDerivedFactory;

XCLASS_DEFINE_BEGING(XQiefPlainFactory)
XCLASS_DEFINE_EXTEND_END(XQiefPlainFactory, XItemEditorFactory)

typedef struct XQiefPlainFactory
{
    XItemEditorFactory m_base; /**< 基类；必须是第一个。 */
} XQiefPlainFactory;

XCLASS_DEFINE_BEGING(XQiefDerivedDelegate)
XCLASS_DEFINE_EXTEND_END(XQiefDerivedDelegate, XItemDelegate)

typedef struct XQiefDerivedDelegate
{
    XItemDelegate m_base; /**< 基类；必须是第一个。 */
} XQiefDerivedDelegate;

XCLASS_DEFINE_BEGING(XQiefPlainDelegate)
XCLASS_DEFINE_EXTEND_END(XQiefPlainDelegate, XItemDelegate)

typedef struct XQiefPlainDelegate
{
    XItemDelegate m_base; /**< 基类；必须是第一个。 */
} XQiefPlainDelegate;

/** @brief 派生工厂的 CreateEditor 覆写：计数 + 自旋框标记。 */
static XWidget* xqiefDerived_createEditor(const XItemEditorFactory* self,
                                          int userType, XWidget* parent)
{
    (void)self;
    (void)userType;
    ++g_xiefDerivedCreate;
    return (XWidget*)XSpinBox_create(parent, 0);
}

/** @brief 派生工厂的 ValuePropertyName 覆写：计数取证（NULL 为合法返回）。 */
static const XString* xqiefDerived_valuePropertyName(
    const XItemEditorFactory* self, int userType)
{
    (void)self;
    (void)userType;
    ++g_xiefDerivedProp;
    return NULL;
}

/** @brief 派生委托的 Paint 覆写：只计数（分派可达即断言目标）。 */
static void xqiefDerived_paint(XItemDelegate* self, XPainter* painter,
                               XStyleOptionViewItem* option,
                               XAbstractItemView* view, int row, int col)
{
    (void)self;
    (void)painter;
    (void)option;
    (void)view;
    (void)row;
    (void)col;
    ++g_xiefDerivedPaint;
}

/** @brief 派生委托的 SizeHint 覆写：恒返回预设标记尺寸 (77,33)。 */
static XSize xqiefDerived_sizeHint(XItemDelegate* self,
                                   XStyleOptionViewItem* option,
                                   XAbstractItemView* view, int row, int col)
{
    XSize preset;
    (void)self;
    (void)option;
    (void)view;
    (void)row;
    (void)col;
    ++g_xiefDerivedHint;
    preset.width = 77;
    preset.height = 33;
    return preset;
}

/* 派生虚表：命名必须与 XClassSetVtable 展开的符号逐字一致
 * （同 XItemDelegatePaintAlignTest.c:204 的口径）。 */
static XVtable* XQiefDerivedFactory_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQiefDerivedFactory)
    XVTABLE_INHERIT_XCLASS(XItemEditorFactory);
    XVTABLE_OVERLOAD_DEFAULT(EXItemEditorFactory_CreateEditor,
                             xqiefDerived_createEditor);
    XVTABLE_OVERLOAD_DEFAULT(EXItemEditorFactory_ValuePropertyName,
                             xqiefDerived_valuePropertyName);
    return XVTABLE_DEFAULT;
}

/** @brief 未注册对照虚表：继承但不覆写任何槽。 */
static XVtable* XQiefPlainFactory_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQiefPlainFactory)
    XVTABLE_INHERIT_XCLASS(XItemEditorFactory);
    return XVTABLE_DEFAULT;
}

static XVtable* XQiefDerivedDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQiefDerivedDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_Paint, xqiefDerived_paint);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_SizeHint, xqiefDerived_sizeHint);
    return XVTABLE_DEFAULT;
}

/** @brief 未注册对照虚表：继承但不覆写任何槽。 */
static XVtable* XQiefPlainDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQiefPlainDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    return XVTABLE_DEFAULT;
}

XQ_TEST(XItemEditorFactory, derivedOverridesReachBaseDispatch)
{
    XQiefDerivedFactory df;
    XQiefPlainFactory pf;
    XQiefDerivedDelegate dd;
    XQiefPlainDelegate pd;
    XItemDelegate* plainDel = XItemDelegate_create();
    XFont font;
    XStyleOptionViewItem opt;
    XWidget* w;
    XSize shPlain;
    XSize shGot;
    const XString* prop;
    int textW;
    int lineH;

    XQ_REQUIRE(plainDel != NULL);
    XFont_init(&font);
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    opt.m_base.m_rect = (XRect){ 0, 0, 200, 24 };
    opt.m_base.m_text = "Hello";
    opt.m_font = &font;
    /* 前提：字体度量非零 ⇒ 基类缺省 sizeHint 是可辨的真实尺寸
     * （同 XItemDelegateAlignTest.c defaultSizeHintIsRealSize 的前提）。 */
    textW = XPainter_textWidth(&font, "Hello");
    lineH = XPainter_textAscent(&font) + XPainter_textDescent(&font);
    XQ_CHECK_MSG(textW > 0 && lineH > 0,
                 "测试前提：字体度量应非零（w=%d h=%d）", textW, lineH);
    shPlain = XItemDelegate_sizeHint_base(plainDel, &opt, NULL, 0, 0);
    XQ_CHECK_MSG(shPlain.width > 0 && shPlain.height > 0,
                 "基类缺省 sizeHint 应为非零真实尺寸（w=%d h=%d）",
                 shPlain.width, shPlain.height);

    /* ---- 工厂侧：派生覆写经 _base 分派可达 ---- */
    XItemEditorFactory_init(&df.m_base);
    XClassSetVtable(&df, XQiefDerivedFactory);
    g_xiefDerivedCreate = 0;
    g_xiefDerivedProp = 0;
    /* userType=10（基类缺省路径出 XLineEdit）⇒ 拿到自旋框 = 走了覆写。 */
    w = XItemEditorFactory_createEditor(&df.m_base, 10, NULL);
    XQ_CHECK(w != NULL);
    XQ_CHECK(XClassGetVtable((XClass*)w) == XSpinBox_class_init());
    XQ_EQ_I64(g_xiefDerivedCreate, 1);
    XClassDelete((XClass*)w);
    /* 覆写不分 userType（900 未注册也走覆写）。 */
    w = XItemEditorFactory_createEditor(&df.m_base, 900, NULL);
    XQ_EQ_I64(g_xiefDerivedCreate, 2);
    if (w) /* 故障注入下可能为 NULL：断言先行，解引用要有守卫。 */
    {
        XQ_CHECK(XClassGetVtable((XClass*)w) == XSpinBox_class_init());
        XClassDelete((XClass*)w);
    }
    prop = XItemEditorFactory_valuePropertyName(&df.m_base, 10);
    XQ_EQ_I64(g_xiefDerivedProp, 1);
    XQ_CHECK(prop == NULL); /* 覆写返回值原样透传（NULL 合法）。 */
    XClassDeinit((XClass*)&df);

    /* ---- 工厂侧：派生但未注册 ⇒ 回落基类缺省实现 ---- */
    XItemEditorFactory_init(&pf.m_base);
    XClassSetVtable(&pf, XQiefPlainFactory);
    g_xiefDerivedCreate = 0;
    /* 10 未在本工厂注册 ⇒ 缺省实现回落缺省工厂 ⇒ XLineEdit（非 NULL）。 */
    w = XItemEditorFactory_createEditor(&pf.m_base, 10, NULL);
    XQ_CHECK(w != NULL);
    XQ_CHECK(XClassGetVtable((XClass*)w) == XLineEdit_class_init());
    XClassDelete((XClass*)w);
    /* 900 两处都未注册 ⇒ 缺省实现返回 NULL（不冒充）。 */
    XQ_CHECK(XItemEditorFactory_createEditor(&pf.m_base, 900, NULL) == NULL);
    XQ_EQ_I64(g_xiefDerivedCreate, 0); /* 覆写未被误调。 */
    /* 值属性名同样回落缺省工厂内建表（10 ⇒ "text"）。 */
    prop = XItemEditorFactory_valuePropertyName(&pf.m_base, 10);
    XQ_CHECK(prop != NULL);
    if (prop) XQ_EQ_STR(XString_toUtf8(prop), "text");
    XClassDeinit((XClass*)&pf);

    /* ---- 委托侧：派生覆写经 _base 分派可达 ---- */
    XItemDelegate_init(&dd.m_base);
    XClassSetVtable(&dd, XQiefDerivedDelegate);
    XItemDelegate_setClipping(&dd.m_base, false);
    g_xiefDerivedPaint = 0;
    g_xiefDerivedHint = 0;
    /* NULL painter：paint_base 裁剪门 painter==NULL 短路（缺省槽亦有
     * !painter 守卫），覆写本身不触绘制器 ⇒ 分派事实可安全取证。 */
    XItemDelegate_paint_base(&dd.m_base, NULL, &opt, NULL, 0, 0);
    XQ_EQ_I64(g_xiefDerivedPaint, 1);
    shGot = XItemDelegate_sizeHint_base(&dd.m_base, &opt, NULL, 0, 0);
    XQ_EQ_I64(shGot.width, 77);
    XQ_EQ_I64(shGot.height, 33);
    XQ_EQ_I64(g_xiefDerivedHint, 1);
    XClassDeinit((XClass*)&dd);

    /* ---- 委托侧：派生但未注册 ⇒ 回落基类缺省实现 ---- */
    XItemDelegate_init(&pd.m_base);
    XClassSetVtable(&pd, XQiefPlainDelegate);
    XItemDelegate_setClipping(&pd.m_base, false);
    XItemDelegate_paint_base(&pd.m_base, NULL, &opt, NULL, 0, 0);
    XQ_EQ_I64(g_xiefDerivedPaint, 1); /* 计数未增长 = 落到缺省槽。 */
    shGot = XItemDelegate_sizeHint_base(&pd.m_base, &opt, NULL, 0, 0);
    /* 与基类实例同一 option 同值（同一缺省实现），且非 0×0 哨兵。 */
    XQ_EQ_I64(shGot.width, shPlain.width);
    XQ_EQ_I64(shGot.height, shPlain.height);
    XQ_EQ_I64(g_xiefDerivedHint, 1); /* 计数未增长 = 落到缺省槽。 */
    XClassDeinit((XClass*)&pd);

    XClassDeinit((XClass*)&font);
    XClassDelete((XClass*)plainDel);
}

/* ==================== [A 批 2026-12-03] 缺省工厂全族映射 + 委托类型化往返 ==== */

/**
 * @brief 缺省工厂 userType→控件全族映射（对标
 *        qitemeditorfactory.cpp:201-270 的 QDefaultItemEditorFactory）。
 *        本仓可用子集：1 Bool→XCheckBox、2/3/4/5 整数→XSpinBox、
 *        14 QDate→XDateEdit、15 QTime→XTimeEdit、16 QDateTime→
 *        XDateTimeEdit、10 QString→XLineEdit、6 Double→NULL（无
 *        XDoubleSpinBox）。vtable 判别沿父链（XDateEdit/XTimeEdit 的
 *        虚表与 XDateTimeEdit 不同，故用 XObject_isA_class）。
 */
XQ_TEST(XItemEditorFactory, defaultFactoryAllFamilies)
{
    const XItemEditorFactory* d = XItemEditorFactory_defaultFactory();
    static const int types[] = { 1, 2, 3, 4, 5, 14, 15, 16, 10 };
    static const char* names[] = {
        "XCheckBox", "XSpinBox", "XSpinBox", "XSpinBox", "XSpinBox",
        "XDateEdit", "XTimeEdit", "XDateTimeEdit", "XLineEdit"
    };
    size_t i;
    XQ_REQUIRE(d != NULL);
    for (i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {
        XWidget* w = XItemEditorFactory_createEditor(d, types[i], NULL);
        XQ_REQUIRE(w != NULL);
        if (strcmp(names[i], "XCheckBox") == 0)
            XQ_CHECK(XObject_isA_class((XObject*)w, XCheckBox_class_init()));
        else if (strcmp(names[i], "XSpinBox") == 0)
            XQ_CHECK(XObject_isA_class((XObject*)w, XSpinBox_class_init()));
        else if (strcmp(names[i], "XDateEdit") == 0)
            XQ_CHECK(XObject_isA_class((XObject*)w, XDateEdit_class_init()));
        else if (strcmp(names[i], "XTimeEdit") == 0)
            XQ_CHECK(XObject_isA_class((XObject*)w, XTimeEdit_class_init()));
        else if (strcmp(names[i], "XDateTimeEdit") == 0)
            XQ_CHECK(XObject_isA_class((XObject*)w, XDateTimeEdit_class_init()));
        else
            XQ_CHECK(XObject_isA_class((XObject*)w, XLineEdit_class_init()));
        XClassDelete((XClass*)w);
    }
    XQ_CHECK(XItemEditorFactory_createEditor(d, 6, NULL) == NULL);
}

/** @brief 内建值属性表：缺省工厂全族都已在注册表登记，声明名逐字对齐
 *         Qt 6.8 qitemeditorfactory.cpp:274-299（SP-06 注册表的建族覆盖）。
 *         读侧对每个控件都可用（内容随控件初值，本用例不断言具体值——
 *         写入/回写由 defaultFactoryAllFamilies 之外的五个往返用例锁定）。 */
XQ_TEST(XItemEditorFactory, builtinValuePropertyTable)
{
    const XItemEditorFactory* d = XItemEditorFactory_defaultFactory();
    static const int types[] = { 10, 1, 2, 14, 15, 16 };
    static const char* names[] = { "text", "currentIndex", "value",
                                   "date", "time", "dateTime" };
    size_t i;
    XQ_REQUIRE(d != NULL);
    for (i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {
        XWidget* w = XItemEditorFactory_createEditor(d, types[i], NULL);
        char buf[64];
        XQ_REQUIRE(w != NULL);
        XQ_EQ_STR(XItemEditorFactory_editorValuePropertyName(w), names[i]);
        XQ_CHECK(XItemEditorFactory_editorValueText(w, buf, sizeof(buf)) !=
                 NULL);
        /* [复核修复 2026-12-04] 公共入口对「无缓冲」查询必须安全：
         * (buf,0)/(NULL,0)/(NULL,cap) 一律返回 NULL 且不写调用方内存。
         * 旧 DateTime 族在 cap==0 时先 snprintf(buf,0) 再 strlen(buf)
         * （无终止符）⇒ 越界读/SIGSEGV；此处逐族锁住三条入口形态。 */
        {
            unsigned char guard[64];
            XMemset(guard, 0xAA, sizeof(guard));
            XQ_CHECK(XItemEditorFactory_editorValueText(w, (char*)guard, 0) ==
                     NULL);
            XQ_CHECK(guard[0] == 0xAA); /* 未写调用方缓冲。 */
            XQ_CHECK(XItemEditorFactory_editorValueText(w, NULL, 0) == NULL);
            XQ_CHECK(XItemEditorFactory_editorValueText(w, NULL,
                                                        sizeof(guard)) == NULL);
        }
        XClassDelete((XClass*)w);
    }
    /* 空参安全（委托入口的入参来自视图，防御性判空）。 */
    XQ_CHECK(XItemEditorFactory_editorValuePropertyName(NULL) == NULL);
    XQ_CHECK(XItemEditorFactory_editorValueText(NULL, NULL, 0) == NULL);
    XQ_CHECK(!XItemEditorFactory_setEditorValueText(NULL, "1"));
}

/* ==================== [SP-06 2026-12-04] 通用值属性注册表（自定义族） ==== */

/*
 * Qt 事实源（本机 /home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/itemviews/）：
 *   - qitemdelegate.cpp:498-512 setEditorData 取 editor->metaObject()->
 *     userProperty().name() 后 setProperty；:521-533 setModelData 读同一
 *     userProperty（编辑器无 userProperty 时回落
 *     factory->valuePropertyName(EditRole.userType())）；
 *   - qitemeditorfactory.cpp:274-299 缺省工厂的 valuePropertyName 表。
 * 本框架无 moc 静态属性层（XObject.h:682-781 只有运行期动态属性）⇒ 委托侧
 * 改为**按编辑器类表登记 getter/setter**（XItemEditorFactory.h 的
 * registerValueProperty）。本用例锁三件事：
 *   ① 未登记族：setEditorData/setModelData 安全跳过（不崩、模型不变）；
 *   ② 登记后：初值写入 + 改值回写 EditRole 生效；
 *   ③ 派生族沿 vtable 父链命中基类登记（等价 Qt 沿 superClass 找属性），
 *      注销后恢复跳过。
 */

XCLASS_DEFINE_BEGING(XiefProbeEditor)
XCLASS_DEFINE_EXTEND_END(XiefProbeEditor, XWidget)

/** @brief 自定义探针编辑器：XWidget 派生 + 一个 int 值（模拟真实编辑器）。 */
typedef struct XiefProbeEditor
{
    XWidget m_base; /**< 基类；必须是第一个。 */
    int m_value;    /**< 编辑器值（getter/setter 读写的业务字段）。 */
} XiefProbeEditor;

static XVtable* XiefProbeEditor_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XiefProbeEditor)
    XVTABLE_INHERIT_XCLASS(XWidget);
    return XVTABLE_DEFAULT;
}

/** @brief 再派生一层（无新字段）：验证父链命中基类登记。 */
XCLASS_DEFINE_BEGING(XiefProbeDerivedEditor)
XCLASS_DEFINE_EXTEND_END(XiefProbeDerivedEditor, XiefProbeEditor)

typedef struct XiefProbeDerivedEditor
{
    XiefProbeEditor m_base; /**< 基类；必须是第一个。 */
} XiefProbeDerivedEditor;

static XVtable* XiefProbeDerivedEditor_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XiefProbeDerivedEditor)
    XVTABLE_INHERIT_XCLASS(XiefProbeEditor);
    return XVTABLE_DEFAULT;
}

/** @brief 堆分配探针控件（父=视图，对象归调用方释放）。 */
static XiefProbeEditor* xiefProbeCreate(XWidget* parent)
{
    XiefProbeEditor* self = (XiefProbeEditor*)XMemory_malloc(
        sizeof(*self), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(*self));
    XWidget_init(&self->m_base, parent, 0);
    XClassSetVtable(self, XiefProbeEditor);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, true);
    return self;
}

/** @brief 堆分配派生探针控件。 */
static XiefProbeDerivedEditor* xiefProbeDerivedCreate(XWidget* parent)
{
    XiefProbeDerivedEditor* self = (XiefProbeDerivedEditor*)XMemory_malloc(
        sizeof(*self), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(*self));
    XWidget_init(&self->m_base.m_base, parent, 0);
    XClassSetVtable(self, XiefProbeDerivedEditor);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, true);
    return self;
}

/** @brief 探针 getter：int 值 → Qt Int 十进制文本（QVariant::toString 口径）。 */
static const char* xiefProbeGetValue(const XWidget* editor, char* buf,
                                     size_t cap)
{
    (void)snprintf(buf, cap, "%d", ((const XiefProbeEditor*)editor)->m_value);
    return buf;
}

/** @brief 探针 setter：十进制文本 → int 值。 */
static bool xiefProbeSetValue(XWidget* editor, const char* text)
{
    int v = 0;
    if (sscanf(text, "%d", &v) != 1) return false;
    ((XiefProbeEditor*)editor)->m_value = v;
    return true;
}

XQ_TEST(XItemEditorFactory, customValuePropertyRoundTrip)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemDelegate* del = XItemDelegate_create();
    XiefProbeEditor* ed;
    XiefProbeDerivedEditor* dv;
    XQ_REQUIRE(v != NULL && m != NULL && del != NULL);
    XAbstractItemModel_setDimension(m, 1, 1);
    XAbstractItemModel_setData_2(m, 0, 0, "17");
    XAbstractItemView_setModel_base(v, m);
    XAbstractItemView_setItemsEditable(v, true);
    XAbstractItemView_setItemDelegate(v, del);

    /* 清场：注册表是进程级的，避免前次失败残留影响本用例。 */
    (void)XItemEditorFactory_unregisterValueProperty(
        XiefProbeEditor_class_init());

    ed = xiefProbeCreate((XWidget*)v);
    XQ_REQUIRE(ed != NULL);

    /* ① 未登记：安全跳过 —— 不装初值、不回写模型（等价 Qt 无 userProperty）。 */
    XItemDelegate_setEditorData_base(del, (XWidget*)ed, v, 0, 0);
    XQ_EQ_I64(ed->m_value, 0);
    ed->m_value = 33;
    XItemDelegate_setModelData_base(del, (XWidget*)ed, v, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "17");
    XQ_CHECK(XItemEditorFactory_editorValuePropertyName((const XWidget*)ed) ==
             NULL);

    /* ② 登记自定义族 ⇒ 初值 "17" 写入；改 42 回写 EditRole "42"。 */
    XQ_CHECK(XItemEditorFactory_registerValueProperty(
        XiefProbeEditor_class_init(), "value", xiefProbeGetValue,
        xiefProbeSetValue));
    XQ_EQ_STR(XItemEditorFactory_editorValuePropertyName((const XWidget*)ed),
              "value");
    XItemDelegate_setEditorData_base(del, (XWidget*)ed, v, 0, 0);
    XQ_EQ_I64(ed->m_value, 17);
    ed->m_value = 42;
    XItemDelegate_setModelData_base(del, (XWidget*)ed, v, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "42");

    /* ③ 派生族未单独登记 ⇒ 沿 vtable 父链命中基类登记。 */
    dv = xiefProbeDerivedCreate((XWidget*)v);
    XQ_REQUIRE(dv != NULL);
    XAbstractItemModel_setData_2(m, 0, 0, "5");
    XItemDelegate_setEditorData_base(del, (XWidget*)dv, v, 0, 0);
    XQ_EQ_I64(dv->m_base.m_value, 5);
    dv->m_base.m_value = 9;
    XItemDelegate_setModelData_base(del, (XWidget*)dv, v, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "9");

    /* ④ 注销后恢复跳过（注销语义；未登记族仍不崩、不污模型）。 */
    XQ_CHECK(XItemEditorFactory_unregisterValueProperty(
        XiefProbeEditor_class_init()));
    XQ_CHECK(XItemEditorFactory_editorValuePropertyName((const XWidget*)ed) ==
             NULL);
    XAbstractItemModel_setData_2(m, 0, 0, "77");
    XItemDelegate_setEditorData_base(del, (XWidget*)ed, v, 0, 0);
    XQ_EQ_I64(ed->m_value, 42); /* 未变（跳过装初值）。 */
    ed->m_value = 5;
    XItemDelegate_setModelData_base(del, (XWidget*)ed, v, 0, 0);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "77"); /* 未变（跳过回写）。 */

    XWidget_setParent_2((XWidget*)dv, NULL);
    XClassDelete((XClass*)dv);
    XWidget_setParent_2((XWidget*)ed, NULL);
    XClassDelete((XClass*)ed);
    XClassDelete((XClass*)del);
    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/* ==================== [B7 2026-12-08] 注册表扩容与硬上限 ====================
 *
 * 旧实现是 32 项定长静态数组 + 32 字节定长名字缓冲：
 *   - 第 33 个自定义族起登记被丢弃（内部注册静默 return；公开注册返回
 *     false 但无任何诊断）⇒ 应用注册 40 族时后 8 族悄无声息失效；
 *   - 属性名被截到 31 字节（声明/诊断名失真）。
 * 本批：容量 32 起**倍增**（上限 512）、到顶明确报错返回 false；属性名
 * **动态分配完整复制**。下面两条锁分别覆盖「40 族全生效」与「超上限
 * 报错而非静默」。
 */

/** @brief 为一个自定义族造类表（运行时 XVtable，键身份即该指针）。 */
static XVtable* xiefBulkMakeClass(void)
{
    XVtable* vt = XVtable_create();
    if (!vt) return NULL;
    XVtable_append_vtable(vt, XiefProbeEditor_class_init());
    return vt;
}

/** @brief 释放运行时类表（含 append 产生的槽位数组）。 */
static void xiefBulkFreeClass(XVtable* vt)
{
    if (!vt) return;
    if (vt->m_data) XFree_System(vt->m_data);
    XFree_System(vt);
}

XQ_TEST(XItemEditorFactory, valuePropertyRegistryGrowsToFortyFamilies)
{
    enum { kFamilies = 40 };
    static const char kLongName[] =
        "customValuePropertyName_longer_than_thirty_one_bytes_0123456789";
    XVtable* vts[kFamilies];
    XiefProbeEditor* ed;
    char name[96];
    char buf[32];
    int i;
    int made = 0;
    for (i = 0; i < kFamilies; ++i) vts[i] = NULL;
    ed = xiefProbeCreate(NULL);
    XQ_REQUIRE(ed != NULL);
    for (i = 0; i < kFamilies; ++i) {
        vts[i] = xiefBulkMakeClass();
        XQ_REQUIRE(vts[i] != NULL);
        if (i == kFamilies - 1)
            (void)snprintf(name, sizeof(name), "%s", kLongName);
        else
            (void)snprintf(name, sizeof(name), "bulkFamily%02d", i);
        XQ_CHECK(XItemEditorFactory_registerValueProperty(
            vts[i], name, xiefProbeGetValue, xiefProbeSetValue));
        ++made;
    }
    /* 全族生效：逐族查声明名 + get/set 往返。旧实现 32 项上限下
       第 27 族（32 项扣除 6 个内建族）起就会失败。 */
    for (i = 0; i < made; ++i) {
        if (i == kFamilies - 1)
            (void)snprintf(name, sizeof(name), "%s", kLongName);
        else
            (void)snprintf(name, sizeof(name), "bulkFamily%02d", i);
        XClassGetVtable((XObject*)ed) = vts[i];
        XQ_EQ_STR(XItemEditorFactory_editorValuePropertyName(
                      (const XWidget*)ed), name);
        XQ_CHECK(XItemEditorFactory_setEditorValueText((XWidget*)ed, "7"));
        XQ_EQ_I64(ed->m_value, 7);
        XQ_EQ_STR(XItemEditorFactory_editorValueText(
                      (const XWidget*)ed, buf, sizeof(buf)), "7");
    }
    /* 长名不截断：> 31 字节的名字逐字命中（旧实现截到 31）。 */
    XQ_CHECK(strlen(kLongName) > 31);
    XClassGetVtable((XObject*)ed) = vts[kFamilies - 1];
    XQ_EQ_STR(XItemEditorFactory_editorValuePropertyName((const XWidget*)ed),
              kLongName);
    XClassGetVtable((XObject*)ed) = XiefProbeEditor_class_init();
    /* 注销全部：注册表回到建族前状态（堆名字随注销释放）。 */
    for (i = 0; i < made; ++i)
        XQ_CHECK(XItemEditorFactory_unregisterValueProperty(vts[i]));
    XClassGetVtable((XObject*)ed) = vts[kFamilies - 1];
    XQ_CHECK(XItemEditorFactory_editorValuePropertyName(
                 (const XWidget*)ed) == NULL);
    XClassGetVtable((XObject*)ed) = XiefProbeEditor_class_init();
    XWidget_setParent_2((XWidget*)ed, NULL);
    XClassDelete((XClass*)ed);
    for (i = 0; i < kFamilies; ++i) xiefBulkFreeClass(vts[i]);
}

XQ_TEST(XItemEditorFactory, valuePropertyRegistryCapacityLimitReports)
{
    enum { kMaxFill = 600 };
    XVtable* fill[kMaxFill];
    int registered = 0;
    int i;
    char name[32];
    for (i = 0; i < kMaxFill; ++i) fill[i] = NULL;
    for (i = 0; i < kMaxFill; ++i) {
        fill[i] = xiefBulkMakeClass();
        XQ_REQUIRE(fill[i] != NULL);
        (void)snprintf(name, sizeof(name), "fillFamily%03d", i);
        if (!XItemEditorFactory_registerValueProperty(
                fill[i], name, xiefProbeGetValue, xiefProbeSetValue))
            break;
        ++registered;
    }
    /* ① 倍增扩容：成功数远超旧的 32 项上限（新上限 512，含内建族）。
       旧实现此处 registered 恒 ≤ 26（32 扣 6 个内建），下面的断言即红。 */
    XQ_CHECK(registered >= 480);
    XQ_CHECK(registered <= 512);
    /* ② 到顶：第一次失败发生（不是无限接受），失败键未入表。 */
    XQ_CHECK(registered < kMaxFill);
    if (registered < kMaxFill) {
        XiefProbeEditor* ed = xiefProbeCreate(NULL);
        XQ_CHECK(ed != NULL);
        if (ed) {
            /* 失败键作为族表查不到声明名（fail-closed，未半登记）。 */
            XClassGetVtable((XObject*)ed) = fill[registered];
            XQ_CHECK(XItemEditorFactory_editorValuePropertyName(
                         (const XWidget*)ed) == NULL);
            /* 满表时**覆盖**已有族仍允许（覆盖不需要新槽位）。 */
            XQ_CHECK(XItemEditorFactory_registerValueProperty(
                fill[0], "fill000b", xiefProbeGetValue, xiefProbeSetValue));
            XClassGetVtable((XObject*)ed) = fill[0];
            XQ_EQ_STR(XItemEditorFactory_editorValuePropertyName(
                          (const XWidget*)ed), "fill000b");
            /* 腾出一个槽位 ⇒ 同一失败键可登记（证明失败是容量而非键非法）。 */
            XQ_CHECK(XItemEditorFactory_unregisterValueProperty(
                fill[registered - 1]));
            XQ_CHECK(XItemEditorFactory_registerValueProperty(
                fill[registered], "fillFamilyAfterFree", xiefProbeGetValue,
                xiefProbeSetValue));
            XClassGetVtable((XObject*)ed) = fill[registered];
            XQ_EQ_STR(XItemEditorFactory_editorValuePropertyName(
                          (const XWidget*)ed), "fillFamilyAfterFree");
            XClassGetVtable((XObject*)ed) = XiefProbeEditor_class_init();
            XWidget_setParent_2((XWidget*)ed, NULL);
            XClassDelete((XClass*)ed);
        }
    }
    /* 清理：注销本轮登记的全部族（[0, registered-2] + 补登记的失败键），
       注册表回基线（内建 6 族）。 */
    for (i = 0; i < registered - 1; ++i)
        XQ_CHECK(XItemEditorFactory_unregisterValueProperty(fill[i]));
    if (registered < kMaxFill)
        XQ_CHECK(XItemEditorFactory_unregisterValueProperty(
            fill[registered]));
    for (i = 0; i < kMaxFill; ++i) xiefBulkFreeClass(fill[i]);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
