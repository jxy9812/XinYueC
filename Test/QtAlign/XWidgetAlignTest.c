/**
 * @file       XWidgetAlignTest.c
 * @brief      XWidget × Qt 6.8 QWidget 对齐契约测试。
 * @details    覆盖本批重点（几何/内容矩形、sizeHint 链条、布局接管与解除、
 *             父子所有权、visible/enabled、焦点策略与焦点链、事件分发与
 *             事件过滤器、mapTo/mapFrom、屏幕归属、信号集成、move 赋值的
 *             对象身份契约）。每条断言的 Qt 依据写在断言旁的注释里：
 *             - 头文件：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/qwidget.h
 *             - 行为实测：本机 Qt 6.8.0 + offscreen 平台探针（结论随断言注明）
 *
 *             泄漏由运行器统一判定：用例只创建、父对象析构后不手动删除
 *             子对象，子对象若未随父释放即判 `[LEAK]`。
 * @author     XinYueC 团队
 */
#include "xq_align.h"
#include "XMemory.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON

#include "XWidget.h"
#include "XWidget_Protected.h" /* XWidget_setSizeHint（保护接口，模拟子类覆写）。 */
#include "XObject.h"
#include "XString.h"
#include "XGeometry.h"
#include "XBoxLayout.h"
#include "XVector.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XCoreApplication.h"
#include "XScreen.h"
#include "XImage.h"    /* grab 快照像素/dpr 标签断言。 */
#include "XColor.h"    /* XColor_init_rgb / 分量读取。 */
#include "XPalette.h"  /* 背景色装配（autoFillBackground 回填验证）。 */
#include "XLabel.h"    /* grab_2 子区域回归锁的内容差异源（文本标签）。 */
#include "XPaintDevice.h" /* paintEngine 对齐：引擎描述类型/查询 API。 */
#include "XPrintf.h"      /* paintEngine 告警捕获作用域（对标 qWarning）。 */
/* 场景图代理 / 窗口容器对齐（2026-11-23）：两条未实现 API 的真实补齐。 */
#include "XGraphicsWidget.h"
#include "XGraphicsProxyWidget.h"
#include "XWindowContainer.h"
#include "XWindow.h"

/* ==================== 事件探针控件 ==================== */

/**
 * @brief 事件计数探针：覆写 EXObject_Event 统计 WINDOW_TITLE_CHANGE 到达次数。
 * @details 事件过滤器测试需要「被过滤者是否真的收到事件」的可观测点；
 *          Qt 的对应观察点是子类覆写 `QWidget::event()`。
 */
XCLASS_DEFINE_BEGING(XqProbeWidget)
XCLASS_DEFINE_EXTEND_END(XqProbeWidget, XWidget)

typedef struct XqProbeWidget
{
    XWidget m_base;      /**< 基类成员；必须是第一个。 */
    int m_titleChanges;  /**< WINDOW_TITLE_CHANGE 到达次数。 */
    int m_iconTextChanges; /**< ICON_TEXT_CHANGE 到达次数。 */
    int m_totalEvents;   /**< 全部事件到达次数。 */
} XqProbeWidget;

static XVtable* XqProbeWidget_class_init(void);

static bool XqProbeWidget_event(XObject* receiver, XEvent* event)
{
    XqProbeWidget* self = (XqProbeWidget*)receiver;
    if (!self || !event) return false;
    ++self->m_totalEvents;
    if (XEvent_type(event) == XEVENT_TYPE_WINDOW_TITLE_CHANGE)
        ++self->m_titleChanges;
    if (XEvent_type(event) == XEVENT_TYPE_ICON_TEXT_CHANGE)
        ++self->m_iconTextChanges;
    /* 继续走 XWidget 基类分派（其余事件语义不变）。 */
    return XClass_Parent(XWidget, EXObject_Event,
                         bool (*)(XObject*, XEvent*))((XObject*)receiver,
                                                      event);
}

static XVtable* XqProbeWidget_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XqProbeWidget);
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, XqProbeWidget_event);
    return XVTABLE_DEFAULT;
}

static XqProbeWidget* XqProbe_create(XWidget* parent)
{
    XqProbeWidget* self =
        (XqProbeWidget*)XMemory_malloc(sizeof(XqProbeWidget),
                                       XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(*self));
    XWidget_init(&self->m_base, parent, 0);
    XClassSetVtable(self, XqProbeWidget);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 事件过滤器对象 ==================== */

/**
 * @brief 事件过滤器对象：记录调用次数并按需吞事件。
 * @details 对标 Qt 里「新建 QObject 子类覆写 eventFilter」的用法
 *          （qobject.h `virtual bool eventFilter(QObject*, QEvent*)`）——
 *          Qt 的 QObject 本身就能当过滤器，故本探针直接派生 XObject。
 */
XCLASS_DEFINE_BEGING(XqFilterObject)
XCLASS_DEFINE_EXTEND_END(XqFilterObject, XObject)

typedef struct XqFilterObject
{
    XObject m_base;   /**< 基类成员；必须是第一个。 */
    int m_calls;      /**< eventFilter 调用次数。 */
    int m_swallow;    /**< 要吞掉的事件类型（-1=不吞）。 */
} XqFilterObject;

static XVtable* XqFilterObject_class_init(void);

static bool XqFilterObject_eventFilter(XObject* self, XObject* watched,
                                       XEvent* event)
{
    XqFilterObject* f = (XqFilterObject*)self;
    (void)watched;
    if (!f || !event) return false;
    ++f->m_calls;
    return f->m_swallow >= 0 && (int)XEvent_type(event) == f->m_swallow;
}

static XVtable* XqFilterObject_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XqFilterObject);
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_EventFilter, XqFilterObject_eventFilter);
    return XVTABLE_DEFAULT;
}

static XqFilterObject* XqFilter_create(int swallowType)
{
    XqFilterObject* f = (XqFilterObject*)XMemory_malloc(
        sizeof(XqFilterObject), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!f) return NULL;
    XMemset(f, 0, sizeof(*f));
    XObject_init(&f->m_base);
    XClassSetVtable(f, XqFilterObject);
    Set_Class_IsHeap(f, true);
    f->m_swallow = swallowType;
    return f;
}

/* ==================== 信号槽探针 ==================== */

static int s_titleSignalCount = 0;

/** @brief windowTitleChanged 槽：只计发射次数（参数不参与断言）。 */
static void xq_titleChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++s_titleSignalCount;
}

static int s_iconTextSignalCount = 0;

/** @brief windowIconTextChanged 槽：只计发射次数（参数不参与断言）。 */
static void xq_iconTextChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++s_iconTextSignalCount;
}

/** @brief 判断 XString 的 UTF-8 值是否等于给定 C 串（临时对象内部释放）。 */
static bool xq_stringIsUtf8(const XString* s, const char* utf8)
{
    XString* expected;
    bool eq;
    if (!s || !utf8) return false;
    expected = XString_create_utf8(utf8);
    if (!expected) return false;
    eq = XString_equals(s, expected, XChar_CaseSensitive);
    XClassDelete((XClass*)expected);
    return eq;
}

/* ==================== 用例 ==================== */

/** @brief 几何与内容矩形（qwidget.h:876-896 rect/geometry/contentsRect）。 */
XQ_TEST(XWidget, geometryAndContentsMargins)
{
    XWidget* w = XWidget_create(NULL, 0);
    XRect r;
    XRect cr;
    XPoint p;
    XQ_REQUIRE(w != NULL);

    /* Qt 6.8 实测：无父控件构造后 geometry() 由平台/缺省尺寸决定，
     * 本项目缺省 640x480（XWidget_init 的 QWidgetPrivate::init 等价）。 */
    XQ_EQ_I64(XWidget_width(w), 640);
    XQ_EQ_I64(XWidget_height(w), 480);

    XWidget_setGeometry(w, 10, 20, 200, 100);
    XQ_EQ_I64(XWidget_x(w), 10);
    XQ_EQ_I64(XWidget_y(w), 20);
    p = XWidget_pos(w);
    XQ_CHECK(p.x == 10 && p.y == 20);

    /* Qt 语义（qwidget.h:890-891）：rect() 恒为 (0,0,w,h)，与内容边距无关。 */
    r = XWidget_rect(w);
    XQ_CHECK(r.x == 0 && r.y == 0 && r.width == 200 && r.height == 100);

    /* Qt 语义（qwidget.cpp:7705-7708）：contentsRect() = rect() 扣四边边距。 */
    XWidget_setContentsMargins(w, 1, 2, 3, 4);
    cr = XWidget_contentsRect(w);
    XQ_CHECK(cr.x == 1 && cr.y == 2);
    XQ_EQ_I64(cr.width, 196);
    XQ_EQ_I64(cr.height, 94);
    r = XWidget_rect(w); /* 边距不改 rect()。 */
    XQ_CHECK(r.x == 0 && r.y == 0 && r.width == 200 && r.height == 100);

    /* Qt 语义（qwidget.cpp:setMinimumSize）：当前尺寸小于新下限时自动增大。 */
    XWidget_setMinimumSize(w, 300, 260);
    XQ_EQ_I64(XWidget_width(w), 300);
    XQ_EQ_I64(XWidget_height(w), 260);

    /* setFixedSize ⇒ min=max（qwidget.h:901-904）。 */
    XWidget_setFixedSize(w, 120, 80);
    XQ_EQ_I64(XWidget_minimumWidth(w), 120);
    XQ_EQ_I64(XWidget_maximumWidth(w), 120);
    XQ_EQ_I64(XWidget_width(w), 120);

    XClassDelete((XClass*)w);
}

/** @brief 父子所有权、重挂父级与祖先判定（qwidget.h:childAt/isAncestorOf）。 */
XQ_TEST(XWidget, parentOwnership)
{
    XWidget* host = XWidget_create(NULL, 0);
    XWidget* a = NULL;
    XWidget* b = NULL;
    const XVector* children;
    XQ_REQUIRE(host != NULL);

    a = XWidget_create(host, 0);
    b = XWidget_create(host, 0);
    XQ_REQUIRE(a != NULL && b != NULL);

    XQ_CHECK(XWidget_parentWidget(a) == host);
    children = XObject_children((XObject*)host);
    XQ_CHECK_PTR(children);
    if (children)
        XQ_EQ_SIZE(XContainer_size_base((const XContainer*)children), 2);

    /* Qt：isAncestorOf 对自身返回 true（qwidget.cpp 循环首轮即比较 this）。 */
    XQ_CHECK(XWidget_isAncestorOf(host, a));
    XQ_CHECK(XWidget_isAncestorOf(host, host));
    XQ_CHECK(!XWidget_isAncestorOf(a, host));

    /* 重挂父级：a 改挂到 b 之下。 */
    XWidget_setParent_2(a, b);
    XQ_CHECK(XWidget_parentWidget(a) == b);
    XQ_CHECK(XWidget_isAncestorOf(b, a));
    children = XObject_children((XObject*)host);
    if (children)
        XQ_EQ_SIZE(XContainer_size_base((const XContainer*)children), 1);

    /* 父析构带走整棵子树（a 在 b 之下，b 在 host 之下）：全部由 host
     * 析构级联释放，用例不手动删 a/b——漏删即运行器判 [LEAK]。 */
    XClassDelete((XClass*)host);
}

/* ==================== move 赋值：目标对象身份不随 move 拆除 ==================== */

/** @brief 目标 destroyed 信号命中计数（move 前后连接是否存活的可观测证据）。 */
static int g_xqMoveDestroyedHits = 0;

/** @brief destroyed 槽：只计数（连接存活即命中）。 */
static void xqMove_destroyedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_xqMoveDestroyedHits;
}

/**
 * @brief move 赋值后目标仍是活对象：XObject 身份/信号槽/线程亲和全部保留。
 * @details 本用例锁的是 2026-11-11 实测根因：VXWidget_move 原先对目标调
 *          `VXWidget_deinit`（走完整 XObject 基类析构），留下三个目标侧
 *          缺陷：
 *          ① `m_was_deleted` 置位 ⇒ move 之后重建的对象级资源（如
 *             XLabel_move 里 label_connectTextControl 重新接出的
 *             XSignalSlot）在最终析构时被 VXObject_deinit 的早退闸整段
 *             跳过 ⇒ 每次 move 泄漏 448 字节
 *             （XPerformanceOverlay.defaultsAndValueSemantics 实测）；
 *          ② `m_deiniting` 永久置位 ⇒ XWidget_postPaintEvent 对目标永久
 *             早退，移入的控件再也画不出来；
 *          ③ `m_threadData` 清空 ⇒ 目标收不到任何 posted 事件
 *             （deleteLater/定时器/元调用静默丢弃）。
 *          本源既有 move 契约见 XBarSet.c:221「XObject 的信号槽与
 *          m_was_deleted 状态须保持存活」：move 只替换控件级状态。
 *          Qt 无 QWidget 移动构造（Q_DISABLE_COPY(QObject)），故本用例
 *          锁的是本仓库自己的值语义契约，不是 Qt API 对表。
 * @note  连接用 destroyed 信号（信号函数只取 XObject* 形参）：
 *        XSignal 宏以 fn(NULL) 取标识，形参多于 object 的信号在 NULL
 *        调用下会读未初始化实参。
 */
XQ_TEST(XWidget, moveKeepsObjectIdentity)
{
    XqProbeWidget* dst = NULL;
    XWidget* src = NULL;
    XObject* observer = NULL;
    XThread* threadBefore = NULL;

    dst = XqProbe_create(NULL);
    src = XWidget_create(NULL, 0);
    observer = XObject_create();
    XQ_REQUIRE(dst != NULL && src != NULL && observer != NULL);

    /* 目标先建立一条 XObject 级信号连接，并记录线程亲和。 */
    XQ_CHECK(XObject_connect((XObject*)dst,
                               XSignal(XObject_destroyed_signal),
                               observer, xqMove_destroyedSlot,
                               XConnectionType_Direct) != NULL);
    threadBefore = XObject_thread((XObject*)dst);
    XQ_CHECK_PTR(threadBefore);

    XWidget_resize(src, 123, 45);
    XClassMove(dst, src);

    /* ① 目标未被标记「已析构」：否则最终 XClassDelete 跳过 XObject 级
     *    释放（泄漏），且 setParent/moveToThread/postEvent 一律拒收。 */
    XQ_CHECK(!((XObject*)dst)->m_was_deleted);
    /* ② 析构入口闸复位：否则 XWidget_postPaintEvent 对目标永久早退。 */
    XQ_EQ_I64(dst->m_base.m_deiniting, 0);
    /* ③ 线程亲和保留（Qt：线程亲和属于对象身份，不随值转移）。 */
    XQ_CHECK(XObject_thread((XObject*)dst) == threadBefore);
    /* ④ move 本身兑现：源控件几何转移到目标。 */
    XQ_EQ_I64(XWidget_width((XWidget*)dst), 123);
    XQ_EQ_I64(XWidget_height((XWidget*)dst), 45);
    /* ⑤ 目标既有信号连接存活：目标真析构时 destroyed 必须命中一次
     *    （move 拆掉 XObject 基类时该连接会随基类析构一起消失）。 */
    g_xqMoveDestroyedHits = 0;
    XClassDelete((XClass*)dst); /* 目标真析构：对象级资源必须全部归还。 */
    XQ_EQ_I64(g_xqMoveDestroyedHits, 1);

    XClassDelete((XClass*)src);
    XClassDelete((XClass*)observer);
}

/** @brief 布局接管与解除（qwidget.h:537-538 layout/setLayout）。 */
XQ_TEST(XWidget, layoutAttachDetach)
{
    XWidget* host = XWidget_create(NULL, 0);
    XBoxLayout* layout = NULL;
    XQ_REQUIRE(host != NULL);

    layout = XBoxLayout_create(XBoxLayoutDirection_TopToBottom, NULL);
    XQ_REQUIRE(layout != NULL);

    /* 借用版挂接（Qt 的 setLayout 接管所有权；本项目按 C 值语义拆成
     * 借用版 + `_ref` 接管版，见 XWidget.h 的已登记偏差）。 */
    XWidget_setLayout(host, (XLayout*)layout);
    XQ_CHECK(XWidget_layout(host) == (XLayout*)layout);
    XQ_CHECK(XWidget_layout_const(host) == (const XLayout*)layout);

    /* 布局进入控件后，sizeHint 链条改由布局合计给出
     * （qwidget.cpp QWidget::sizeHint → layout()->totalSizeHint()）。 */
    {
        XSize hint;
        XWidget* kid = XWidget_create(host, 0);
        XQ_REQUIRE(kid != NULL);
        XWidget_setMinimumSize(kid, 40, 24);
        {
            XSize kidHint;
            kidHint.width = 40;
            kidHint.height = 24;
            XWidget_setSizeHint(kid, &kidHint);
        }
        XBoxLayout_addWidget(layout, kid);
        hint = XWidget_sizeHint_base(host);
        XQ_CHECK_MSG(hint.width >= 40 && hint.height >= 24,
                     "布局合计 sizeHint 应涵盖子项（实际 %dx%d）",
                     hint.width, hint.height);
    }

    /* setLayout(NULL)：Qt 6.8 实测打印 `QWidget::setLayout: Cannot set
     * layout to 0` 并**保持原布局**（qwidget.cpp:10262-10287；takeLayout
     * 在 qwidget.h:738 是 private，Qt 没有公开摘挂入口）。 */
    XWidget_setLayout(host, NULL);
    XQ_CHECK(XWidget_layout_const(host) == (const XLayout*)layout);
    /* 同一布局重复设置 ⇒ 幂等（qwidget.cpp:10270-10275 `if (l != layout())
     * 告警; return;`），不 detach/重挂。 */
    XWidget_setLayout(host, (XLayout*)layout);
    XQ_CHECK(XWidget_layout_const(host) == (const XLayout*)layout);

    /* 借用布局归调用方：宿主析构会先摘挂（VXWidget_deinit 的
     * XLayout_detachWidget），之后才可安全释放布局。 */
    XClassDelete((XClass*)host); /* 子控件随 host 析构。 */
    XClassDelete((XClass*)layout);
}

/** @brief 父布局拒装：setLayout 对「已被 addLayout 挂进另一布局」的
 *         布局告警并拒绝（qwidget.cpp:10305-10316 原文：
 *         `oldParent->isWidgetType()` 为假 ⇒ qWarning("... when the
 *         QLayout already has a parent") + return——布局仍在父布局、
 *         widget layout() 仍 NULL；Qt 只对父是控件的布局 takeLayout()
 *         抢挂）。旧实现经 XLayout_attachWidget 的摘挂路径把子布局从
 *         父布局里抢走装到新控件——以下断言可杀死旧行为。 */
XQ_TEST(XWidget, layoutRejectsParentedLayout)
{
    XWidget* host = NULL;
    XWidget* host2 = NULL;
    XWidget* other = NULL;
    XBoxLayout* parentBox = NULL;
    XBoxLayout* sub = NULL;

    host = XWidget_create(NULL, 0);
    XQ_REQUIRE(host != NULL);
    other = XWidget_create(NULL, 0);
    XQ_REQUIRE(other != NULL);
    parentBox = XBoxLayout_create(XBoxLayoutDirection_TopToBottom, NULL);
    XQ_REQUIRE(parentBox != NULL);
    sub = XBoxLayout_create(XBoxLayoutDirection_TopToBottom, NULL);
    XQ_REQUIRE(sub != NULL);

    /* addLayout：子布局登记 m_parentLayout、计入父布局条目。 */
    XBoxLayout_addLayout(parentBox, (XLayout*)sub);
    XQ_CHECK(sub->m_base.m_parentLayout == (XLayout*)parentBox);
    XQ_CHECK(XLayout_count_base((const XLayout*)parentBox) == 1);

    /* 借用版：拒装 ⇒ host 无布局、子布局没被摘走、父布局登记未清。 */
    XWidget_setLayout(host, (XLayout*)sub);
    XQ_CHECK(XWidget_layout(host) == NULL);
    XQ_CHECK(XLayout_count_base((const XLayout*)parentBox) == 1);
    XQ_CHECK(sub->m_base.m_parentLayout == (XLayout*)parentBox);

    /* _ref 接管版同口径：拒装且**不得**接管所有权（否则宿主析构会
     * 误删仍在父布局里的子布局——旧实现经 attachWidget 抢挂会登记）。 */
    XWidget_setLayout_ref(other, (XLayout*)sub);
    XQ_CHECK(XWidget_layout(other) == NULL);
    XQ_CHECK(XLayout_count_base((const XLayout*)parentBox) == 1);
    XQ_CHECK(sub->m_base.m_parentLayout == (XLayout*)parentBox);

    /* 对照组（锁定不被误伤的既有路径）：父是控件的布局仍按 Qt
     * takeLayout 语义抢挂（qwidget.cpp:10307-10310）。 */
    host2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(host2 != NULL);
    XWidget_setLayout(host2, (XLayout*)parentBox);
    XQ_CHECK(XWidget_layout(host2) == (XLayout*)parentBox);
    XWidget_setLayout(host, (XLayout*)parentBox);
    XQ_CHECK(XWidget_layout(host) == (XLayout*)parentBox);
    XQ_CHECK(XWidget_layout(host2) == NULL);

    /* 布局均为借用（insertLayout 不转移所有权），调用方自释放：
     * 先删控件（析构只摘挂不释放借用布局），再删布局。 */
    XClassDelete((XClass*)host2);
    XClassDelete((XClass*)host);
    XClassDelete((XClass*)other);
    XClassDelete((XClass*)parentBox);
    XClassDelete((XClass*)sub);
}

/** @brief 换父可见性：Qt setParent 后须显式 show 才重新可见
 *         （qwidget.cpp:10694-10740；本机 Qt 6.8.0 + offscreen 实测：
 *         可见子件换挂到可见新父 → isVisible=0、isHidden=1）。 */
XQ_TEST(XWidget, setParentHidesVisibleChild)
{
    XWidget* top = XWidget_create(NULL, 0);
    XWidget* other = XWidget_create(NULL, 0);
    XWidget* child = NULL;
    XQ_REQUIRE(top != NULL && other != NULL);
    child = XWidget_create(top, 0);
    XQ_REQUIRE(child != NULL);

    XWidget_resize(top, 100, 100);
    XWidget_resize(other, 100, 100);
    XWidget_show(top);
    XWidget_show(other);
    XWidget_show(child);
    XQ_CHECK(XWidget_isVisible(child));

    /* 换挂到另一个**可见**父：Qt 先 hide 并清 ExplicitShowHide，新父可见
     * 也不会自动恢复。 */
    XWidget_setParent_2(child, other);
    XQ_CHECK(XWidget_parentWidget(child) == other);
    XQ_CHECK(!XWidget_isVisible(child));
    XQ_CHECK(XWidget_isHidden(child));

    /* 显式 show 后重新可见（Qt 实测同一序列）。 */
    XWidget_show(child);
    XQ_CHECK(XWidget_isVisible(child));
    XQ_CHECK(!XWidget_isHidden(child));

    XClassDelete((XClass*)top);
    XClassDelete((XClass*)other); /* child 在 other 之下，随之释放。 */
}

/** @brief scroll(dx,dy) 平移全部非窗口子件（含显式隐藏件）；
 *         scrollRect(dx,dy,rect) 不平移子件；更新禁用但有子件时仍平移
 *         （qwidget.cpp:11089-11132、198-218；本机 Qt 6.8.0 实测
 *         子件 (10,10) 在 scroll(5,7) 后 (15,17)）。 */
XQ_TEST(XWidget, scrollMovesChildren)
{
    XWidget* top = XWidget_create(NULL, 0);
    XWidget* a = NULL;
    XWidget* b = NULL;
    XQ_REQUIRE(top != NULL);
    XWidget_resize(top, 200, 100);
    a = XWidget_create(top, 0);
    b = XWidget_create(top, 0);
    XQ_REQUIRE(a != NULL && b != NULL);
    XWidget_setGeometry(a, 10, 10, 30, 20);
    XWidget_setGeometry(b, 40, 10, 30, 20);
    XWidget_show(top); /* 顶层可见；未显式隐藏的子件随 showChildren 可见。 */
    XQ_REQUIRE(XWidget_isVisible(top));
    XQ_CHECK(XWidget_isVisible(a));
    XWidget_hide(b); /* 显式隐藏的子件在 Qt scrollChildren 中同样平移。 */

    XWidget_scroll(top, 5, 7);
    XQ_EQ_I64(XWidget_x(a), 15);
    XQ_EQ_I64(XWidget_y(a), 17);
    XQ_EQ_I64(XWidget_x(b), 45);
    XQ_EQ_I64(XWidget_y(b), 17);

    /* 三参区域版：只滚区域，不移动子控件（qwidget.cpp:11116-11120
     * "does not move the children"）。 */
    XWidget_scrollRect(top, 5, 7, NULL);
    XQ_EQ_I64(XWidget_x(a), 15);
    XQ_EQ_I64(XWidget_y(a), 17);
    XQ_EQ_I64(XWidget_x(b), 45);

    /* 更新禁用但**有子件**：守卫 `(!updatesEnabled && children==0)` 不成立，
     * scrollChildren 仍执行（qwidget.cpp:11089-11093）。 */
    XWidget_setUpdatesEnabled(top, false);
    XWidget_scroll(top, 1, 2);
    XQ_EQ_I64(XWidget_x(a), 16);
    XQ_EQ_I64(XWidget_y(a), 19);
    XWidget_setUpdatesEnabled(top, true);

    XClassDelete((XClass*)top); /* a/b 随父释放。 */
}

/** @brief 焦点策略、Tab 链与焦点归属（qwidget.h:426-447）。 */
XQ_TEST(XWidget, focusChain)
{
    XWidget* host = XWidget_create(NULL, 0);
    XWidget* a = NULL;
    XWidget* b = NULL;
    XWidget* c = NULL;
    XQ_REQUIRE(host != NULL);

    a = XWidget_create(host, 0);
    b = XWidget_create(host, 0);
    c = XWidget_create(host, 0);
    XQ_REQUIRE(a != NULL && b != NULL && c != NULL);

    /* Qt 缺省 focusPolicy = NoFocus（qwidget.h:setFocusPolicy 默认值）。 */
    XQ_EQ_I64(XWidget_focusPolicy(a), XWidgetFocusPolicy_NoFocus);

    XWidget_setFocusPolicy(a, XWidgetFocusPolicy_TabFocus);
    XWidget_setFocusPolicy(b, XWidgetFocusPolicy_TabFocus);
    XWidget_setFocusPolicy(c, XWidgetFocusPolicy_TabFocus);
    /* 显式 show 让三者在「窗口内可达」判据里成为 Tab 候选。 */
    XWidget_show(a);
    XWidget_show(b);
    XWidget_show(c);

    /* Qt 的 setTabOrder 把 second 从原位置摘出并插到 first 之后
     * （qwidget.cpp:6996-6998），故 a→b→c 后反向链同样成立。 */
    XWidget_setTabOrder(a, b);
    XWidget_setTabOrder(b, c);
    XQ_CHECK(XWidget_nextInFocusChain(a) == b);
    XQ_CHECK(XWidget_nextInFocusChain(b) == c);
    XQ_CHECK(XWidget_previousInFocusChain(c) == b);
    XQ_CHECK(XWidget_previousInFocusChain(b) == a);

    /* 焦点落到最深层焦点代理；无代理时就是自身（qwidget.cpp:6576）。 */
    XWidget_setFocus(a);
    XQ_CHECK(XWidget_hasFocus(a));
    XQ_CHECK(XWidget_focusWidget(host) == a);
    XQ_CHECK(!XWidget_hasFocus(b));

    XWidget_setFocus_2(b, XFocusReason_Tab);
    XQ_CHECK(XWidget_hasFocus(b));
    XQ_CHECK(!XWidget_hasFocus(a));

    /* clearFocus 后该顶层无焦点控件。 */
    XWidget_clearFocus(b);
    XQ_CHECK(!XWidget_hasFocus(b));
    XQ_CHECK(XWidget_focusWidget(host) == NULL);

    XClassDelete((XClass*)host);
}

/** @brief 事件分发、事件过滤器与信号集成（qobject.h:eventFilter）。 */
XQ_TEST(XWidget, eventFilterAndSignal)
{
    XWidget* host = XWidget_create(NULL, 0);
    XqProbeWidget* probe = NULL;
    XqFilterObject* filter = NULL;
    XEvent event;
    XString* title = NULL;
    XQ_REQUIRE(host != NULL);

    probe = XqProbe_create(host);
    filter = XqFilter_create(XEVENT_TYPE_WINDOW_TITLE_CHANGE);
    title = XString_create_utf8("align-title");
    XQ_REQUIRE(probe != NULL && filter != NULL && title != NULL);

    /* 无过滤器：事件直达控件的 event()。 */
    XEvent_init(&event, XEVENT_TYPE_WINDOW_TITLE_CHANGE);
    XCoreApplication_sendEvent((XObject*)probe, &event);
    XQ_EQ_I64(probe->m_titleChanges, 1);

    /* 装上吞该类型的过滤器（Qt：installEventFilter 后通知先经过滤器，
     * 返回 true 即止步，接收者收不到事件）。 */
    XObject_installEventFilter((XObject*)probe, (XObject*)filter);
    XCoreApplication_sendEvent((XObject*)probe, &event);
    XQ_EQ_I64(probe->m_titleChanges, 1); /* 未再增长。 */
    XQ_CHECK(filter->m_calls >= 1);

    /* 摘下过滤器后恢复直达。 */
    XObject_removeEventFilter((XObject*)probe, (XObject*)filter);
    XCoreApplication_sendEvent((XObject*)probe, &event);
    XQ_EQ_I64(probe->m_titleChanges, 2);

    /* 信号集成：setWindowTitle 发 windowTitleChanged（XWidget.c:9209）。 */
    {
        XConnection* conn = XObject_connect(
            (XObject*)probe,
            (size_t)XWidget_windowTitleChanged_signal(NULL, NULL),
            (XObject*)probe, xq_titleChangedSlot, XConnectionType_Direct);
        XQ_CHECK_PTR(conn);
        s_titleSignalCount = 0;
        XWidget_setWindowTitle((XWidget*)probe, title);
        XQ_EQ_I64(s_titleSignalCount, 1);
    }

    XClassDelete((XClass*)title);
    XClassDelete((XClass*)filter);
    XClassDelete((XClass*)host); /* probe 随 host 析构。 */
}

/**
 * @brief setWindowIconText 对齐契约（Qt 6.8 qwidget.cpp:6106-6118 +
 *        6072-6090 + 1233-1234 + 11695-11696）。
 * @details 断言三件事：
 *          ① **同值早退**（qwidget.cpp:6108-6109 `if (QWidget::
 *             windowIconText() == iconText) return;`）——同值不派发
 *             IconTextChange、不发 windowIconTextChanged；比较是 QString
 *             值语义 ⇒ null 与空串相等（QString()==QString("")），
 *             「"" → NULL」也不得产生事件。
 *          ② **[*] 占位符展开**：顶层控件有桥接窗口时，图标文本按
 *             windowModified 把 "[*]" 换成 "*"/空后写入窗口
 *             （qwidget.cpp:6072-6077 与标题共用
 *             qt_setWindowTitle_helperHelper）；setWindowModified 翻转
 *             后重推（qwidget.cpp:11695-11696）。
 *          ③ **创建期补推**（qwidget.cpp:1233-1234）：先 setWindowIconText
 *             再建窗，建窗后 XWindow 上必须是展开后的值。
 * @note      旧实现无早退（同值也派发事件）、不展开 [*]、不落窗口
 *            （头注自述「仅存储不推送」）。
 */
XQ_TEST(XWidget, windowIconTextSemantics)
{
    XWidget* top = XWidget_create(NULL, 0);
    XqProbeWidget* probe = NULL;
    XString* text = NULL;
    XString* textEmpty = NULL;
    XString* got = NULL;
    XWindow* win;
    XQ_REQUIRE(top != NULL);
    XWidget_resize(top, 200, 120);
    probe = XqProbe_create(NULL); /* 独立顶层：当作「窗口」测展开/落窗。 */
    XQ_REQUIRE(probe != NULL);
    XWidget_resize((XWidget*)probe, 200, 120);

    {
        XConnection* conn = XObject_connect(
            (XObject*)probe,
            (size_t)XWidget_windowIconTextChanged_signal(NULL, NULL),
            (XObject*)probe, xq_iconTextChangedSlot, XConnectionType_Direct);
        XQ_CHECK_PTR(conn);
    }

    text = XString_create_utf8("hsf-icon");
    textEmpty = XString_create_utf8("");
    XQ_REQUIRE(text != NULL && textEmpty != NULL);

    /* ---- ① 同值早退（含 NULL/空串等值） ---- */
    s_iconTextSignalCount = 0;
    XWidget_setWindowIconText((XWidget*)probe, text);
    XQ_EQ_I64(probe->m_iconTextChanges, 1);
    XQ_EQ_I64(s_iconTextSignalCount, 1);
    XWidget_setWindowIconText((XWidget*)probe, text);
    XQ_CHECK_MSG(probe->m_iconTextChanges == 1,
                 "同值 setWindowIconText 不得再派发 IconTextChange（Qt "
                 "qwidget.cpp:6108-6109 早退）");
    XQ_CHECK_MSG(s_iconTextSignalCount == 1,
                 "同值 setWindowIconText 不得再发 windowIconTextChanged");
    /* 变值（"hsf-icon" → ""）⇒ 事件 +1；此后 "" ↔ NULL 互为同值。 */
    XWidget_setWindowIconText((XWidget*)probe, textEmpty);
    XQ_EQ_I64(probe->m_iconTextChanges, 2);
    XWidget_setWindowIconText((XWidget*)probe, NULL);
    XQ_CHECK_MSG(probe->m_iconTextChanges == 2,
                 "空串 → NULL 按 QString 值语义等值 ⇒ 不得派发事件"
                 "（qwidget.cpp:6108 的比较不是指针比较）");
    XWidget_setWindowIconText((XWidget*)probe, textEmpty);
    XQ_CHECK_MSG(probe->m_iconTextChanges == 2,
                 "NULL → 空串同样等值 ⇒ 不得派发事件");

    /* ---- ② 运行期推送 + [*] 展开 + 修改标志联动 ---- */
    XWidget_show((XWidget*)probe); /* 惰性建桥接窗（内存对象）。 */
    win = XWidget_nativeWindow((const XWidget*)probe);
    XQ_CHECK_MSG(win != NULL, "顶层 show 后必须存在桥接窗口");
    if (win) {
        XString* marked = XString_create_utf8("hsf [*]");
        XQ_REQUIRE(marked != NULL);
        XWidget_setWindowModified((XWidget*)probe, true);
        XWidget_setWindowIconText((XWidget*)probe, marked);
        got = XWindow_iconText(win);
        XQ_REQUIRE(got != NULL);
        XQ_CHECK_MSG(xq_stringIsUtf8(got, "hsf *"),
                     "运行期推送须把 [*] 按 windowModified=true 展开为 *"
                     "（实得 \"%s\"）",
                     XString_toUtf8(got));
        XClassDelete((XClass*)got);
        got = NULL;
        /* 修改标志翻转 ⇒ 图标文本重推（qwidget.cpp:11695-11696）。 */
        XWidget_setWindowModified((XWidget*)probe, false);
        got = XWindow_iconText(win);
        XQ_REQUIRE(got != NULL);
        XQ_CHECK_MSG(xq_stringIsUtf8(got, "hsf "),
                     "windowModified 翻转后须重推并展开为空（实得 \"%s\"）",
                     XString_toUtf8(got));
        XClassDelete((XClass*)got);
        got = NULL;
        XClassDelete((XClass*)marked);
    }

    /* ---- ③ 创建期补推：先设文本再建窗 ⇒ 建窗后窗口侧拿到展开值 ---- */
    {
        XString* marked = XString_create_utf8("early [*]");
        XQ_REQUIRE(marked != NULL);
        XWidget_setWindowModified(top, true);
        XWidget_setWindowIconText(top, marked);
        XQ_CHECK_MSG(XWidget_nativeWindow((const XWidget*)top) == NULL,
                     "建窗前不应存在桥接窗口（本段要验证补推路径）");
        XWidget_show(top);
        win = XWidget_nativeWindow((const XWidget*)top);
        XQ_CHECK_MSG(win != NULL, "顶层 show 后必须存在桥接窗口");
        if (win) {
            got = XWindow_iconText(win);
            XQ_REQUIRE(got != NULL);
            XQ_CHECK_MSG(xq_stringIsUtf8(got, "early *"),
                         "建窗期须补推并按 windowModified 展开 [*]（实得 "
                         "\"%s\"）",
                         XString_toUtf8(got));
            XClassDelete((XClass*)got);
            got = NULL;
        }
        /* 控件侧存的仍是原始文本（占位符不被改写，Qt 同口径：窗口侧是
         * setWindowTitle_helper 的展开结果，QWidget 属性保持原文）。 */
        {
            const XString* cur = XWidget_windowIconText((const XWidget*)top);
            XQ_REQUIRE(cur != NULL);
            XQ_CHECK_MSG(xq_stringIsUtf8(cur, "early [*]"),
                         "控件侧 windowIconText() 须保留原始 [*] 占位符"
                         "（实得 \"%s\"；展开只发生在落窗口时）",
                         XString_toUtf8(cur));
        }
        XClassDelete((XClass*)marked);
    }

    if (got) XClassDelete((XClass*)got);
    XClassDelete((XClass*)textEmpty);
    XClassDelete((XClass*)text);
    XClassDelete((XClass*)probe);
    XClassDelete((XClass*)top);
}

/** @brief 可见性/启用传播、坐标映射与屏幕归属（qwidget.h:472-520）。 */
XQ_TEST(XWidget, visibleEnabledMappingAndScreen)
{
    XWidget* host = XWidget_create(NULL, 0);
    XWidget* a = NULL;
    XWidget* b = NULL;
    XPoint local;
    XPoint got;
    XQ_REQUIRE(host != NULL);

    a = XWidget_create(host, 0);
    b = XWidget_create(host, 0);
    XQ_REQUIRE(a != NULL && b != NULL);

    /* Qt：新建子控件不置 WA_WState_Hidden（随父显示自动可见）；
     * 顶层控件初始 Hidden（qwidget.cpp:QWidgetPrivate::init）。 */
    XQ_CHECK(!XWidget_isHidden(a));
    XQ_CHECK(XWidget_isHidden(host));
    XQ_CHECK(!XWidget_isVisible(a)); /* 父未显示 ⇒ 生效可见为假。 */
    XQ_CHECK(XWidget_isVisibleTo(a, host));

    XWidget_hide(a);
    XQ_CHECK(XWidget_isHidden(a));
    XQ_CHECK(!XWidget_isVisibleTo(a, host));
    XWidget_show(a);
    XQ_CHECK(!XWidget_isHidden(a));

    /* 禁用沿父链传播（qwidget.cpp:3400-3411 setEnabled_helper 族）。 */
    XQ_CHECK(XWidget_isEnabled(a));
    XWidget_setEnabled(host, false);
    XQ_CHECK(!XWidget_isEnabled(host));
    XQ_CHECK(!XWidget_isEnabled(a));
    XQ_CHECK(!XWidget_isEnabled(b));
    XWidget_setEnabled(host, true);
    XQ_CHECK(XWidget_isEnabled(a));

    /* 坐标映射：子控件本地 → 父 → 兄弟控件。 */
    XWidget_setGeometry(a, 10, 20, 50, 40);
    XWidget_setGeometry(b, 100, 200, 50, 40);
    local.x = 0;
    local.y = 0;
    got = XWidget_mapToParent(a, &local);
    XQ_CHECK(got.x == 10 && got.y == 20);
    got = XWidget_mapFromParent(a, &local);
    XQ_CHECK(got.x == -10 && got.y == -20);
    got = XWidget_mapTo(a, b, &local);
    XQ_CHECK(got.x == -90 && got.y == -180);
    /* 方向语义（对齐 Qt `QWidget::mapFrom(const QWidget *parent, pos)`：
     * 第一个参数是**源**、self 是**目标**，即 `b.mapFrom(a, p)` 与
     * `a.mapTo(b, p)` 同向，都是 a→b；逆向必须 `a.mapFrom(b, p)`）。
     * 本机实测同框架口径：a→b 的位移是 (a.pos-b.pos)=(-90,-180)，
     *   XWidget_mapTo(a,b,{0,0})        = (-90,-180)
     *   XWidget_mapFrom(b,a,(-90,-180)) = (-180,-360)  ← 同向再平移一次
     *   XWidget_mapFrom(a,b,(-90,-180)) = (0,0)        ← 逆向才回原点
     * 旧断言把 b.mapFrom(a,·) 当逆向，方向写反 ⇒ 恒失败。 */
    {
        XPoint there = XWidget_mapTo(a, b, &local);
        XPoint same = XWidget_mapFrom(b, a, &there);
        XPoint back = XWidget_mapFrom(a, b, &there);
        XQ_CHECK_MSG(same.x == -180 && same.y == -360,
                     "mapFrom(目标=b, 源=a) 应与 mapTo(a→b) 同向：(%d,%d)",
                     same.x, same.y);
        XQ_CHECK_MSG(back.x == local.x && back.y == local.y,
                     "mapFrom(目标=a, 源=b) 才是逆向：(%d,%d) 期望 (%d,%d)",
                     back.x, back.y, local.x, local.y);
    }

    /* 屏幕归属（qwidget.h `screen/setScreen`）：无显式设置时回落到主屏幕
     * （Qt 同：QWidget::screen() 末段回 QGuiApplication::primaryScreen()）。 */
#if XSCREEN_ON
    {
        XScreen* primary = XScreen_primaryScreen();
        XScreen* got2 = XWidget_screen(a);
        XQ_CHECK(got2 == primary);
        XWidget_setScreen(host, primary);
        XQ_CHECK(XWidget_screen(host) == primary);
        XQ_CHECK(XWidget_screen(a) == primary); /* 子控件继承顶层归属。 */
        XWidget_setScreen(host, NULL);
        XQ_CHECK(XWidget_screen(host) == primary); /* 清空后回主屏幕。 */
    }
#endif /* XSCREEN_ON */

    XClassDelete((XClass*)host);
}

/* ==================== grab 快照 DPR 契约（Qt QWidget::grab 对齐） ==================== */

/**
 * XWidget_grab 路径 2 / XWidget_grab_2 的输出规格契约（2026-11-12 DPR
 * 统一后，a4d9af05 合规扫描 P1#12 整改）：
 * - 输出恒带 dpr 标签：路径 1（顶层后备深拷贝）= 后备图像标签；
 *   路径 2/grab_2 = round(逻辑×dpr) 物理画布 + 同标签
 *   （Qt qwidget.cpp:5260-5262 `res(r.size()*dpr)` +
 *   `setDevicePixelRatio(dpr)`）。
 * - dpr=1（本宿主无平台窗口，paintImage 为 NULL→1.0）下：像素尺寸 ==
 *   控件逻辑尺寸、标签 1.0 —— 与统一前逐位一致（本用例锁该旧链）。
 * dpr>1 规格需带后备存储的顶层窗口，测试宿主无平台集成窗口不可达；
 * 由桌面/安卓 DPR 管线在真机覆盖。此处锁三个可离屏观测的落点：
 * 标签恒存在、dpr=1 逐位不变、grab_2 钳位/空交叠语义不变。
 */
XQ_TEST(XWidget, grabSnapshotDprContract)
{
    XWidget* host = XWidget_create(NULL, 0);
    XWidget* child;
    XPalette pal;
    XColor red;
    XImage* shot;
    XRect sub;
    XColor c;

    XQ_REQUIRE(host != NULL);
    XWidget_setGeometry(host, 0, 0, 40, 30);
    XColor_init_rgb(&red, 255, 0, 0, 255);
    pal = XWidget_palette(host);
    XPalette_setColor(&pal, XPaletteColorGroup_Active,
                      XPaletteColorRole_Window, red);
    XWidget_setPalette(host, &pal);
    XWidget_setAutoFillBackground(host, true);

    /* 路径 2（非窗口控件必走同步重绘）：像素尺寸=逻辑尺寸、dpr 标签
       1.0、autoFillBackground 背景回填到快照（Qt grab 的
       DrawWindowBackground 等效语义，同 XGraphicsBlurEffectAlignTest ⑤
       的 alpha 断言口径）。 */
    shot = XWidget_grab((const XWidget*)host);
    XQ_REQUIRE(shot != NULL);
    XQ_EQ_I64(XImage_width(shot), 40);
    XQ_EQ_I64(XImage_height(shot), 30);
    XQ_CHECK_MSG(XImage_devicePixelRatio(shot) == 1.0f,
                 "dpr=1 宿主下 grab 输出 dpr 标签恒 1.0（实得 %f）",
                 (double)XImage_devicePixelRatio(shot));
    c = XImage_pixelColor(shot, 10, 10);
    XQ_CHECK_MSG(XColor_alpha(&c) == 255 && XColor_red(&c) == 255 &&
                     XColor_green(&c) == 0 && XColor_blue(&c) == 0,
                 "autoFillBackground 背景色应回填进快照（实得 a=%d r=%d "
                 "g=%d b=%d）",
                 XColor_alpha(&c), XColor_red(&c), XColor_green(&c),
                 XColor_blue(&c));
    XClassDelete((XClass*)shot);

    /* grab_2 子矩形：与 rect() 求交钳位（子控件局部坐标），输出尺寸=
       交叠矩形（Qt res 尺寸=r 交叠尺寸×dpr；dpr=1 即交叠尺寸）、标签
       同源 1.0。child 20x10 @ (5,4)：请求 (10,6,100,100) → 钳位
       (10,6,10,4)。 */
    child = XWidget_create(host, 0);
    XQ_REQUIRE(child != NULL);
    XWidget_setGeometry(child, 5, 4, 20, 10);
    XRect_init(&sub, 10, 6, 100, 100);
    shot = XWidget_grab_2((const XWidget*)child, &sub);
    XQ_REQUIRE(shot != NULL);
    XQ_EQ_I64(XImage_width(shot), 10);
    XQ_EQ_I64(XImage_height(shot), 4);
    XQ_CHECK_MSG(XImage_devicePixelRatio(shot) == 1.0f,
                 "grab_2 输出 dpr 标签恒 1.0（dpr=1 宿主）");
    XClassDelete((XClass*)shot);

    /* 交叠为空 → NULL（Qt `!r.intersects(rect())` 拒绝口径）。 */
    XRect_init(&sub, 100, 100, 5, 5);
    shot = XWidget_grab_2((const XWidget*)child, &sub);
    XQ_CHECK(shot == NULL);

    /* ── 子区域抓图的 PAINT 矩形必须平移回**控件坐标**（2026-11-22 根修）──
     * 回归背景：renderSubtree 的 region 曾是 {0,0,w,h}（控件左上角），
     * 消费 PAINT 矩形的控件在非零原点子矩形抓图时只画左上角块 ⇒
     * 空白/错位。修法 = region 反向平移 (-originX,-originY) = 源矩形左上角。
     * 反证构造：宿主红色 autoFill 纯色 + 位于 (20,5) 的文本标签（内容与
     * 左上角不同）；逐像素比较「全图 grab 的 (20,5)+区域」与
     * 「grab_2{20,5,40,20}」——修复前 grab_2 画的是左上角块，必红。 */
    {
        XLabel* mark = XLabel_create(host, 0);
        XImage* full;
        int dx;
        int dy;
        int distinct = 0;
        int mismatch = 0;
        XQ_REQUIRE(mark != NULL);
        XWidget_setGeometry((XWidget*)mark, 20, 5, 15, 10);
        XLabel_setText_2(mark, "OO");
        /* 子控件绘制以 m_visible（含父链）为闸 ⇒ 父与子都须 show，
         * 否则 render 跳过 hidden 子树（Qt 同口径）。 */
        XWidget_show(host);
        XWidget_show((XWidget*)mark);

        full = XWidget_grab((const XWidget*)host);
        XQ_REQUIRE(full != NULL);
        /* 区分力：该区域内容须与左上角同尺寸区域不同（文本存在）。 */
        for (dy = 0; dy < 10; ++dy) {
            for (dx = 0; dx < 15; ++dx) {
                XColor a = XImage_pixelColor(full, 20 + dx, 5 + dy);
                XColor b = XImage_pixelColor(full, dx, dy);
                if (XColor_rgba(&a) != XColor_rgba(&b)) ++distinct;
            }
        }
        XQ_CHECK_MSG(distinct > 0,
                     "区分力前提：标签区域内容须与左上角不同（实得全同）");

        XRect_init(&sub, 20, 5, 15, 10);
        shot = XWidget_grab_2((const XWidget*)host, &sub);
        XQ_REQUIRE(shot != NULL);
        XQ_EQ_I64(XImage_width(shot), 15);
        XQ_EQ_I64(XImage_height(shot), 10);
        for (dy = 0; dy < 10; ++dy) {
            for (dx = 0; dx < 15; ++dx) {
                XColor a = XImage_pixelColor(full, 20 + dx, 5 + dy);
                XColor b = XImage_pixelColor(shot, dx, dy);
                if (XColor_rgba(&a) != XColor_rgba(&b)) ++mismatch;
            }
        }
        XQ_CHECK_MSG(mismatch == 0,
                     "grab_2 非零原点子矩形的 15x10 像素须与全图对应区域"
                     "逐像素一致（实得 %d 像素不同；修复前会整块错位）",
                     mismatch);
        XClassDelete((XClass*)shot);
        XClassDelete((XClass*)full);
        XClassDelete((XClass*)mark);
    }

    XClassDelete((XClass*)child); /* host 析构亦可带走；显式释放成对。 */
    XClassDelete((XClass*)host);
}

/* ==================== render 源子区域 + 目标偏移（Qt QWidget::render 重载） ==================== */

/**
 * @brief 统计两张图像指定区域内的像素差异数（按非预乘 RGBA 比较）。
 * @details 两张图可各自有独立原点（同尺寸矩形逐点比较）；越界坐标由
 *          XImage_pixelColor 返回无效颜色，正常用例不构造越界。
 * @return 不一致像素个数。
 */
static int xq_pixelDiffRect(const XImage* a, int ax, int ay,
                            const XImage* b, int bx, int by,
                            int width, int height)
{
    int dx;
    int dy;
    int diff = 0;
    for (dy = 0; dy < height; ++dy) {
        for (dx = 0; dx < width; ++dx) {
            XColor ca = XImage_pixelColor(a, ax + dx, ay + dy);
            XColor cb = XImage_pixelColor(b, bx + dx, by + dy);
            if (XColor_rgba(&ca) != XColor_rgba(&cb)) ++diff;
        }
    }
    return diff;
}

/**
 * XWidget_render_2 对齐契约（Qt 6.8 QWidget::render(QPainter*, QPoint,
 * QRegion, RenderFlags)，qwidget.cpp:5137-5205 / QWidgetPrivate::render
 * qwidget.cpp:5670-5710）：
 * - 源区域（控件自身坐标）左上角映射到 painter 坐标的 targetOffset
 *   （Qt `offset = targetOffset; offset -= paintRegion.boundingRect()
 *   .topLeft();`，qwidget.cpp:5700-5702）。
 * - 源区域与控件矩形求交钳位，仅拒绝**交叠为空**（Qt QWidget::grab
 *   qwidget.cpp:5257；render 对空 paintRegion 直接返回，qwidget.cpp:5158/
 *   5682）。
 * - NULL sourceRect = 整控件；NULL targetOffset = (0,0)。
 * 断言口径：render_2 输出画到一张测试画布，与 XWidget_grab 全图对应
 * 区域逐像素一致（内容差异源 = 非零原点的 XLabel，同
 * grabSnapshotDprContract 的 2026-11-22 反证方案）。
 */
XQ_TEST(XWidget, renderSourceRegionTargetOffset)
{
    XWidget* host = XWidget_create(NULL, 0);
    XLabel* mark;
    XImage canvas;
    XImage* full;
    XPainter painter;
    XPalette pal;
    XColor red;
    XColor corner;
    XPoint offset;
    XRect src;
    bool ok;
    int diff;
    int distinct;

    XQ_REQUIRE(host != NULL);
    XWidget_setGeometry(host, 0, 0, 60, 40);
    XColor_init_rgb(&red, 255, 0, 0, 255);
    pal = XWidget_palette(host);
    XPalette_setColor(&pal, XPaletteColorGroup_Active,
                      XPaletteColorRole_Window, red);
    XWidget_setPalette(host, &pal);
    XWidget_setAutoFillBackground(host, true);

    mark = XLabel_create(host, 0);
    XQ_REQUIRE(mark != NULL);
    XWidget_setGeometry((XWidget*)mark, 20, 5, 15, 10);
    XLabel_setText_2(mark, "OO");
    /* 子控件绘制以 m_visible（含父链）为闸（Qt 同口径）。 */
    XWidget_show(host);
    XWidget_show((XWidget*)mark);

    full = XWidget_grab((const XWidget*)host);
    XQ_REQUIRE(full != NULL);
    distinct = xq_pixelDiffRect(full, 20, 5, full, 0, 0, 15, 10);
    XQ_CHECK_MSG(distinct > 0,
                 "区分力前提：源区域 (20,5,15,10) 内容须与左上角不同");

    XImage_init_ex(&canvas, 80, 50, XImageFormat_ARGB32_Premultiplied);
    XQ_REQUIRE(!XImage_isNull(&canvas));
    XPainter_init(&painter, NULL);

    /* ---- ① 非零原点源区域 + 非零目标偏移：源左上角 -> targetOffset ---- */
    XQ_REQUIRE(XPainter_begin_image(&painter, &canvas));
    XRect_init(&src, 20, 5, 15, 10);
    XPoint_init(&offset, 30, 12);
    ok = XWidget_render_2(host, &painter, &offset, &src);
    XQ_CHECK_MSG(ok, "render_2 子区域 + 目标偏移应成功");
    XPainter_end(&painter);
    diff = xq_pixelDiffRect(&canvas, 30, 12, full, 20, 5, 15, 10);
    XQ_CHECK_MSG(diff == 0,
                 "render_2 在 targetOffset(30,12) 的 15x10 输出须与全图"
                 "(20,5) 区域逐像素一致（实得 %d 像素不同）",
                 diff);
    corner = XImage_pixelColor(&canvas, 0, 0);
    XQ_CHECK_MSG(XColor_alpha(&corner) == 0,
                 "targetOffset 非零时画布 (0,0) 不得被绘制（实得 a=%d；"
                 "若偏移被忽略会画到左上角）",
                 XColor_alpha(&corner));

    /* ---- ② 负原点源区域：与控件矩形求交钳位（Qt 只拒绝空交叠） ---- */
    XImage_fill(&canvas, 0u);
    XQ_REQUIRE(XPainter_begin_image(&painter, &canvas));
    XRect_init(&src, -5, -3, 15, 12); /* ∩ (0,0,60,40) = (0,0,10,9) */
    XPoint_init(&offset, 4, 3);
    ok = XWidget_render_2(host, &painter, &offset, &src);
    XQ_CHECK_MSG(ok, "负原点源区域须钳位后成功（不得整条拒绝）");
    XPainter_end(&painter);
    diff = xq_pixelDiffRect(&canvas, 4, 3, full, 0, 0, 10, 9);
    XQ_CHECK_MSG(diff == 0,
                 "钳位后的 (0,0,10,9) 须落在 targetOffset(4,3)（实得 %d "
                 "像素不同；未钳位会整体偏移 (5,3)）",
                 diff);
    corner = XImage_pixelColor(&canvas, 3, 3);
    XQ_CHECK_MSG(XColor_alpha(&corner) == 0,
                 "targetOffset 左侧 1px 不得被绘制");
    corner = XImage_pixelColor(&canvas, 4 + 10, 3);
    XQ_CHECK_MSG(XColor_alpha(&corner) == 0,
                 "钳位后宽度须为 10（右边界外 1px 不得被绘制）");

    /* ---- ③ 右/下越界源区域：仍按求交钳位（不是拒绝） ---- */
    XImage_fill(&canvas, 0u);
    XQ_REQUIRE(XPainter_begin_image(&painter, &canvas));
    XRect_init(&src, 55, 35, 100, 100); /* ∩ 60x40 = (55,35,5,5) */
    XPoint_init(&offset, 70, 40);
    ok = XWidget_render_2(host, &painter, &offset, &src);
    XQ_CHECK_MSG(ok, "越界源区域须钳位而非拒绝（Qt 只拒绝空交叠）");
    XPainter_end(&painter);
    diff = xq_pixelDiffRect(&canvas, 70, 40, full, 55, 35, 5, 5);
    XQ_CHECK_MSG(diff == 0,
                 "钳位后的 5x5 须落在 targetOffset(70,40)（实得 %d 像素"
                 "不同）",
                 diff);
    corner = XImage_pixelColor(&canvas, 70 + 5, 40);
    XQ_CHECK_MSG(XColor_alpha(&corner) == 0,
                 "右边界外 1px 不得被绘制（钳位宽度=5）");

    /* ---- ④ 空交叠 -> false，且不得向画布输出 ---- */
    XImage_fill(&canvas, 0u);
    XQ_REQUIRE(XPainter_begin_image(&painter, &canvas));
    XRect_init(&src, 100, 100, 5, 5);
    ok = XWidget_render_2(host, &painter, &offset, &src);
    XQ_CHECK_MSG(!ok, "空交叠源区域必须返回 false");
    XPainter_end(&painter);
    corner = XImage_pixelColor(&canvas, 0, 0);
    XQ_CHECK_MSG(XColor_alpha(&corner) == 0, "失败时不得向画布输出像素");
    /* 显式零尺寸源矩形按空处理（Qt 侧「空 QRegion = 整控件」由本 API 的
       NULL sourceRect 表达，见 ⑤）。 */
    XRect_init(&src, 10, 10, 0, 0);
    XQ_CHECK_MSG(!XWidget_render_2(host, &painter, &offset, &src),
                 "零尺寸源区域必须返回 false");

    /* ---- ⑤ NULL sourceRect / NULL targetOffset = 整控件 @ (0,0) ---- */
    XImage_fill(&canvas, 0u);
    XQ_REQUIRE(XPainter_begin_image(&painter, &canvas));
    ok = XWidget_render_2(host, &painter, NULL, NULL);
    XQ_CHECK_MSG(ok, "NULL sourceRect/targetOffset 按整控件 @ (0,0) 成功");
    XPainter_end(&painter);
    diff = xq_pixelDiffRect(&canvas, 0, 0, full, 0, 0, 60, 40);
    XQ_CHECK_MSG(diff == 0,
                 "NULL/NULL 输出须与 XWidget_grab 全图逐像素一致（实得 %d "
                 "像素不同）",
                 diff);

    /* ---- ⑥ NULL 参数兜底 ---- */
    XQ_CHECK(!XWidget_render_2(NULL, &painter, NULL, NULL));
    XQ_CHECK(!XWidget_render_2(host, NULL, NULL, NULL));

    XPainter_deinit(&painter);
    XClassDeinit((XClass*)&canvas);
    XClassDelete((XClass*)full);
    XClassDelete((XClass*)mark);
    XClassDelete((XClass*)host);
}

/**
 * RenderFlags 对齐契约（Qt 6.8 QWidget::RenderFlags）：
 * - **重定向根自身**的遮罩只有 IgnoreMask 才跳过（QWidgetPrivate::
 *   prepareToRender qwidget.cpp:5404-5405 `if (!(renderFlags &
 *   QWidget::IgnoreMask) && extra && extra->hasMask) toBePainted &=
 *   extra->mask;`）；**后代**遮罩恒生效（paintSiblingsRecursive
 *   qwidget.cpp:5774/5791）。旧实现「离屏重定向生效（任意后代）即整段
 *   跳过遮罩」⇒ render 缺省不按遮罩裁剪（与 Qt 相反）。
 * - 缺 DrawChildren 时只画控件自身、不派发子控件（qwidget.cpp:
 *   5724-5727 `else flags |= DontSubtractOpaqueChildren`）。
 * 断言口径：环带遮罩（矩形减内缩 = QCommonStyle SH_FocusFrame_Mask 同式，
 * qcommonstyle.cpp:5236-5243）产生多矩形 ⇒ 走 paintTree 的多矩形拆分
 * （表面裁剪生效），遮罩外像素必须保持全透明；IgnoreMask 时整幅输出。
 */
XQ_TEST(XWidget, renderFlagsMaskAndChildren)
{
    XWidget* host = XWidget_create(NULL, 0);
    XLabel* mark;
    XImage canvas;
    XPainter painter;
    XPalette pal;
    XColor red;
    XColor px;
    XRegion mask;
    XRegion inner;
    XRect full;
    XRect innerRect;
    int diff;

    XQ_REQUIRE(host != NULL);
    XWidget_setGeometry(host, 0, 0, 60, 40);
    XColor_init_rgb(&red, 255, 0, 0, 255);
    pal = XWidget_palette(host);
    XPalette_setColor(&pal, XPaletteColorGroup_Active,
                      XPaletteColorRole_Window, red);
    XWidget_setPalette(host, &pal);
    XWidget_setAutoFillBackground(host, true);

    mark = XLabel_create(host, 0);
    XQ_REQUIRE(mark != NULL);
    XWidget_setGeometry((XWidget*)mark, 20, 5, 15, 10);
    XLabel_setText_2(mark, "OO");
    XWidget_show(host);
    XWidget_show((XWidget*)mark);

    XImage_init_ex(&canvas, 80, 50, XImageFormat_ARGB32_Premultiplied);
    XQ_REQUIRE(!XImage_isNull(&canvas));
    XPainter_init(&painter, NULL);

    /* 环带遮罩：整幅 − 内缩 (4,4,52,32)（QCommonStyle SH_FocusFrame_Mask
     * 公式同式；4 条矩形 ⇒ 多矩形拆分路径）。 */
    XRegion_init(&mask);
    XRegion_init(&inner);
    XRect_init(&full, 0, 0, 60, 40);
    XRect_init(&innerRect, 4, 4, 52, 32);
    XRegion_addRect(&mask, &full);
    XRegion_addRect(&inner, &innerRect);
    XRegion_subtracted(&mask, &inner, &mask);
    XQ_CHECK_MSG(mask.count >= 2, "环带遮罩须产生多矩形（实得 %d）",
                 (int)mask.count);
    XWidget_setMask(host, &mask);

    /* ---- ① 缺省 flags（render_2）：根自身遮罩参与裁剪 ---- */
    XImage_fill(&canvas, 0u);
    XQ_REQUIRE(XPainter_begin_image(&painter, &canvas));
    XQ_CHECK_MSG(XWidget_render_2(host, &painter, NULL, NULL),
                 "render_2 缺省 flags 渲染须成功");
    XPainter_end(&painter);
    px = XImage_pixelColor(&canvas, 0, 0);
    XQ_CHECK_MSG(XColor_alpha(&px) != 0,
                 "遮罩环带内 (0,0) 必须被绘制（实得 a=%d）",
                 XColor_alpha(&px));
    px = XImage_pixelColor(&canvas, 30, 20);
    XQ_CHECK_MSG(XColor_alpha(&px) == 0,
                 "遮罩环带外 (30,20) 不得被绘制（缺省 flags 按遮罩裁剪；"
                 "实得 a=%d，若为 255 说明离屏重定向又跳过了遮罩）",
                 XColor_alpha(&px));

    /* ---- ② IgnoreMask：整幅输出（grab 的口径，qwidget.cpp:5246） ---- */
    XImage_fill(&canvas, 0u);
    XQ_REQUIRE(XPainter_begin_image(&painter, &canvas));
    XQ_CHECK(XWidget_render_3(host, &painter, NULL, NULL,
                              XWidgetRenderFlag_DrawWindowBackground |
                                  XWidgetRenderFlag_DrawChildren |
                                  XWidgetRenderFlag_IgnoreMask));
    XPainter_end(&painter);
    px = XImage_pixelColor(&canvas, 30, 20);
    XQ_CHECK_MSG(XColor_alpha(&px) != 0,
                 "IgnoreMask 时遮罩外 (30,20) 必须被绘制（实得 a=%d）",
                 XColor_alpha(&px));
    px = XImage_pixelColor(&canvas, 0, 0);
    XQ_CHECK_MSG(XColor_alpha(&px) != 0, "IgnoreMask 时环带内仍须绘制");

    /* ---- ③ 缺 DrawChildren：只画自身，子控件像素不得进入 ---- */
    XWidget_clearMask(host); /* 先摘遮罩：子控件落在内缩区，截图会被裁掉。 */
    XImage_fill(&canvas, 0u);
    XQ_REQUIRE(XPainter_begin_image(&painter, &canvas));
    XQ_CHECK_MSG(XWidget_render_3(host, &painter, NULL, NULL,
                                  XWidgetRenderFlag_DrawWindowBackground),
                 "缺 DrawChildren 的渲染须成功");
    XPainter_end(&painter);
    /* 子控件矩形 = (20,5,15,10)；无子控件时该区应为纯背景。取同画布内
     * 另一块纯背景区 (2,20,15,10) 作为参照逐像素比较。 */
    diff = xq_pixelDiffRect(&canvas, 20, 5, &canvas, 2, 20, 15, 10);
    XQ_CHECK_MSG(diff == 0,
                 "缺 DrawChildren 时子控件矩形须与纯背景逐像素一致（实得 "
                 "%d 像素不同；说明子控件被画进来了）",
                 diff);
    /* 对照：带 DrawChildren（render_2）时同一矩形必须有子控件内容。 */
    XImage_fill(&canvas, 0u);
    XQ_REQUIRE(XPainter_begin_image(&painter, &canvas));
    XQ_CHECK(XWidget_render_2(host, &painter, NULL, NULL));
    XPainter_end(&painter);
    diff = xq_pixelDiffRect(&canvas, 20, 5, &canvas, 2, 20, 15, 10);
    XQ_CHECK_MSG(diff > 0,
                 "带 DrawChildren 时子控件矩形须出现内容（实得 %d 像素"
                 "不同；对照断言，为 0 说明本用例没有区分力）",
                 diff);

    XPainter_deinit(&painter);
    XRegion_deinit(&inner);
    XRegion_deinit(&mask);
    XClassDeinit((XClass*)&canvas);
    XClassDelete((XClass*)host);
}

/**
 * DrawWindowBackground 消费契约（Qt 6.8 QWidget::RenderFlags；
 * 2026-11-26 render 工作流）。
 * @details Qt 侧三条原文：
 *          - 该位**缺省开启**，且含义是「控件背景被渲染进目标，即使没有
 *            设 autoFillBackground」（qwidget.cpp:5084-5086 枚举文档）；
 *          - QWidgetPrivate::render 把它映射为 DrawWidgetFlags::DrawAsRoot
 *            （qwidget.cpp:5724-5725）；
 *          - drawWidget 在派发 paintEvent 之前对根控件执行
 *            paintBackground：DrawAsRoot 且非（autoFillBackground 且其刷
 *            不透明）⇒ 用 palette Window 刷 fillRegion（qwidget.cpp:
 *            2288-2303）；递归子控件时传 `flags & ~DrawAsRoot`
 *            （qwidget.cpp:5655），回填只属于重定向根。
 *          X 侧口径（2026-11-26）：
 *            ① 公开 render 入口（XWidget_render/render_2/render_3/
 *               render_device）消费该位 —— autoFillBackground=false +
 *               缺省 flags ⇒ 目标背景不透明且为控件 palette Window 色
 *               （用非缺省色证明确实取 palette，不是硬编码）；
 *            ② 显式去掉该位（render_3 只传 DrawChildren）⇒ 仍全透明；
 *            ③ 正锁：XWidget_grab/grab_2 的该位**已消费（2026-11-26 补齐）**
 *               ——Qt 的 grab 显式带 DrawWindowBackground
 *               （qwidget.cpp:5246），与 render 同一条 DrawAsRoot 回填链
 *               （qwidget.cpp:5724-5725 → 2288-2303）⇒ 快照背景不透明且为
 *               palette Window 色（autoFillBackground=false 亦然），整幅
 *               覆盖、控件矩形外仍透明（grab 画布=控件矩形，无外域）；
 *               grab 显式带 IgnoreMask（qwidget.cpp:5246）⇒ 根自身遮罩
 *               不裁剪绘制区域，回填覆盖遮罩挖空区（语义不变）。
 *               带启用中图形效果的根例外：效果分支在 paintBackground 前
 *               返回（qwidget.cpp:5488-5521）⇒ 不回填外层目标（该对照
 *               断言在 XGraphicsEffectDevice::widgetSourcePaintHints）。
 *          回填范围须与重定向根同域：控件矩形外像素保持透明（不得整幅
 *          铺满目标画布）。
 */
XQ_TEST(XWidget, renderDrawWindowBackground)
{
    XWidget* host = XWidget_create(NULL, 0);
    XImage canvas;
    XPainter painter;
    XPalette pal;
    XColor window;
    XColor px;
    XImage* shot;
    int x;
    int y;
    int bad;

    XQ_REQUIRE(host != NULL);
    XWidget_setGeometry(host, 0, 0, 40, 30);
    /* 非缺省色：证明回填取的是控件 palette 的 Window 角色而非硬编码。 */
    XColor_init_rgb(&window, 17, 34, 51, 255);
    pal = XWidget_palette(host);
    XPalette_setColor(&pal, XPaletteColorGroup_Active,
                      XPaletteColorRole_Window, window);
    XWidget_setPalette(host, &pal);
    XQ_CHECK_MSG(!XWidget_autoFillBackground(host),
                 "前提：本用例的 autoFillBackground 必须为 false"
                 "（DrawWindowBackground 与该属性无关，Qt 同）");

    XImage_init_ex(&canvas, 60, 50, XImageFormat_ARGB32_Premultiplied);
    XQ_REQUIRE(!XImage_isNull(&canvas));
    XPainter_init(&painter, NULL);

    /* ---- ① 缺省 flags（render_2）：背景不透明 = palette Window 色 ---- */
    XImage_fill(&canvas, 0u);
    XQ_REQUIRE(XPainter_begin_image(&painter, &canvas));
    XQ_CHECK_MSG(XWidget_render_2(host, &painter, NULL, NULL),
                 "render_2 缺省 flags 渲染须成功");
    XPainter_end(&painter);
    px = XImage_pixelColor(&canvas, 10, 10);
    XQ_CHECK_MSG(XColor_alpha(&px) == 255 && XColor_red(&px) == 17 &&
                     XColor_green(&px) == 34 && XColor_blue(&px) == 51,
                 "autoFillBackground=false + 缺省 flags：背景须为不透明 "
                 "Window 色（实得 a=%d r=%d g=%d b=%d）",
                 XColor_alpha(&px), XColor_red(&px), XColor_green(&px),
                 XColor_blue(&px));
    px = XImage_pixelColor(&canvas, 39, 29); /* 控件右下角内 1px。 */
    XQ_CHECK_MSG(XColor_alpha(&px) == 255,
                 "回填须覆盖整个绘制区域（右下角实得 a=%d）",
                 XColor_alpha(&px));
    px = XImage_pixelColor(&canvas, 40, 10); /* 控件矩形外。 */
    XQ_CHECK_MSG(XColor_alpha(&px) == 0,
                 "回填不得越出控件矩形（(40,10) 实得 a=%d）",
                 XColor_alpha(&px));

    /* ---- ② 显式去掉 DrawWindowBackground：仍全透明 ---- */
    XImage_fill(&canvas, 0u);
    XQ_REQUIRE(XPainter_begin_image(&painter, &canvas));
    XQ_CHECK_MSG(XWidget_render_3(host, &painter, NULL, NULL,
                                  XWidgetRenderFlag_DrawChildren),
                 "缺 DrawWindowBackground 的 render_3 须成功");
    XPainter_end(&painter);
    px = XImage_pixelColor(&canvas, 10, 10);
    XQ_CHECK_MSG(XColor_alpha(&px) == 0,
                 "显式去掉 DrawWindowBackground 不得回填（(10,10) 实得 "
                 "a=%d）",
                 XColor_alpha(&px));

    /* ---- ③ 正锁：grab/grab_2 的该位已消费 = 不透明 palette Window 底 ---- */
    shot = XWidget_grab((const XWidget*)host);
    XQ_REQUIRE(shot != NULL);
    /* autoFillBackground=false 且无 paintEvent ⇒ 整幅只应有 Window 回填。 */
    bad = 0;
    for (y = 0; y < XImage_height(shot); ++y) {
        for (x = 0; x < XImage_width(shot); ++x) {
            XColor c = XImage_pixelColor(shot, x, y);
            if (XColor_alpha(&c) != 255 || XColor_red(&c) != 17 ||
                XColor_green(&c) != 34 || XColor_blue(&c) != 51)
                ++bad;
        }
    }
    XQ_CHECK_MSG(bad == 0,
                 "XWidget_grab 须消费 DrawWindowBackground（Qt qwidget.cpp:"
                 "5246 → 5724-5725 → 2288-2303）：快照整幅应为不透明 "
                 "palette Window 色（实得 %d 像素不符；修复前整幅 alpha=0）",
                 bad);
    px = XImage_pixelColor(shot, 0, 0);
    XQ_CHECK_MSG(XColor_alpha(&px) == 255,
                 "grab 回填须覆盖左上角（实得 a=%d）", XColor_alpha(&px));
    px = XImage_pixelColor(shot, 39, 29);
    XQ_CHECK_MSG(XColor_alpha(&px) == 255,
                 "grab 回填须覆盖右下角（实得 a=%d）", XColor_alpha(&px));
    XClassDelete((XClass*)shot);

    /* grab_2 子矩形同口径：非零原点源区域同样先回填 Window 底（绘制偏移
       反向平移后与全图对应区域一致）。 */
    {
        XRect sub;
        XRect_init(&sub, 10, 5, 20, 15);
        shot = XWidget_grab_2((const XWidget*)host, &sub);
        XQ_REQUIRE(shot != NULL);
        XQ_EQ_I64(XImage_width(shot), 20);
        XQ_EQ_I64(XImage_height(shot), 15);
        bad = 0;
        for (y = 0; y < XImage_height(shot); ++y) {
            for (x = 0; x < XImage_width(shot); ++x) {
                XColor c = XImage_pixelColor(shot, x, y);
                if (XColor_alpha(&c) != 255 || XColor_red(&c) != 17 ||
                    XColor_green(&c) != 34 || XColor_blue(&c) != 51)
                    ++bad;
            }
        }
        XQ_CHECK_MSG(bad == 0,
                     "XWidget_grab_2 子矩形须同样消费 DrawWindowBackground"
                     "（实得 %d 像素不符）", bad);
        XClassDelete((XClass*)shot);
    }

    /* IgnoreMask 语义不变：grab 显式带 IgnoreMask（qwidget.cpp:5246）⇒
       重定向根自身遮罩不参与绘制区域求交（qwidget.cpp:5404-5405 只对
       非 IgnoreMask 求交）⇒ Window 回填覆盖整幅，**含遮罩挖空区**。
       若回填误按遮罩裁剪（或 IgnoreMask 被丢弃），挖空区会保持透明。 */
    {
        XRegion mask;
        XRegion inner;
        XRect fullRect;
        XRect innerRect;
        XRegion_init(&mask);
        XRegion_init(&inner);
        XRect_init(&fullRect, 0, 0, 40, 30);
        XRect_init(&innerRect, 8, 6, 24, 18);
        XRegion_addRect(&mask, &fullRect);
        XRegion_addRect(&inner, &innerRect);
        XRegion_subtracted(&mask, &inner, &mask);
        XWidget_setMask(host, &mask);
        shot = XWidget_grab((const XWidget*)host);
        XQ_REQUIRE(shot != NULL);
        px = XImage_pixelColor(shot, 20, 15); /* 遮罩挖空区中心。 */
        XQ_CHECK_MSG(XColor_alpha(&px) == 255,
                     "grab 带 IgnoreMask：根遮罩不参与裁剪，Window 回填须"
                     "覆盖遮罩挖空区（实得 a=%d，若为 0 说明回填被遮罩"
                     "裁掉或 IgnoreMask 失效）",
                     XColor_alpha(&px));
        px = XImage_pixelColor(shot, 2, 2); /* 环带内。 */
        XQ_CHECK_MSG(XColor_alpha(&px) == 255,
                     "grab 带 IgnoreMask：环带内同样回填（实得 a=%d）",
                     XColor_alpha(&px));
        XClassDelete((XClass*)shot);
        XWidget_clearMask(host);
        XRegion_deinit(&inner);
        XRegion_deinit(&mask);
    }

    XPainter_deinit(&painter);
    XClassDeinit((XClass*)&canvas);
    XClassDelete((XClass*)host);
}

/**
 * render(QPaintDevice*) 重载（Qt 6.8 qwidget.cpp:5117-5122：
 * `QPainter p(target); render(&p, targetOffset, sourceRegion, renderFlags);`）：
 * - 目标设备经 XPainter_begin 的设备入口（XImage_paintDevice 已注册
 *   beginPainter）打开内部绘制器 ⇒ 输出与 XWidget_render_2 逐像素一致；
 * - 控件自身的 XPaintDevice 未开放 begin（X 无 Qt 的 active shared
 *   painter 模型）⇒ 如实返回 false（头注登记为不支持）。
 */
XQ_TEST(XWidget, renderPaintDevice)
{
    XWidget* host = XWidget_create(NULL, 0);
    XLabel* mark;
    XImage viaDevice;
    XImage viaPainter;
    XPainter painter;
    XPalette pal;
    XColor red;
    XPoint offset;
    XRect src;
    XPaintDevice* widgetDev;
    XImage* full;
    int diff;

    XQ_REQUIRE(host != NULL);
    XWidget_setGeometry(host, 0, 0, 60, 40);
    XColor_init_rgb(&red, 255, 0, 0, 255);
    pal = XWidget_palette(host);
    XPalette_setColor(&pal, XPaletteColorGroup_Active,
                      XPaletteColorRole_Window, red);
    XWidget_setPalette(host, &pal);
    XWidget_setAutoFillBackground(host, true);
    mark = XLabel_create(host, 0);
    XQ_REQUIRE(mark != NULL);
    XWidget_setGeometry((XWidget*)mark, 20, 5, 15, 10);
    XLabel_setText_2(mark, "OO");
    XWidget_show(host);
    XWidget_show((XWidget*)mark);

    XImage_init_ex(&viaDevice, 80, 50, XImageFormat_ARGB32_Premultiplied);
    XImage_init_ex(&viaPainter, 80, 50, XImageFormat_ARGB32_Premultiplied);
    XQ_REQUIRE(!XImage_isNull(&viaDevice) && !XImage_isNull(&viaPainter));
    XRect_init(&src, 20, 5, 15, 10);
    XPoint_init(&offset, 30, 12);

    /* ---- ① 设备入口：与 render_2 同一源区域 + 偏移逐像素一致 ---- */
    XQ_CHECK_MSG(XWidget_render_device(
                     host, XImage_paintDevice(&viaDevice), &offset, &src,
                     XWidgetRenderFlag_DrawWindowBackground |
                         XWidgetRenderFlag_DrawChildren),
                 "XPaintDevice 目标渲染须成功（XImage 设备已开放 begin）");
    full = XWidget_grab((const XWidget*)host);
    XQ_REQUIRE(full != NULL);
    XPainter_init(&painter, NULL);
    XQ_REQUIRE(XPainter_begin_image(&painter, &viaPainter));
    XQ_CHECK(XWidget_render_2(host, &painter, &offset, &src));
    XPainter_end(&painter);
    diff = xq_pixelDiffRect(&viaDevice, 30, 12, &viaPainter, 30, 12,
                            15, 10);
    XQ_CHECK_MSG(diff == 0,
                 "设备重载与 render_2 输出须逐像素一致（实得 %d 像素"
                 "不同）",
                 diff);
    diff = xq_pixelDiffRect(&viaDevice, 30, 12, full, 20, 5, 15, 10);
    XQ_CHECK_MSG(diff == 0,
                 "设备重载输出须与 grab 对应区域一致（实得 %d 像素"
                 "不同）",
                 diff);

    /* ---- ② 控件自身设备未开放 begin ⇒ false（不支持，非崩溃） ---- */
    widgetDev = XWidget_paintDevice(host);
    XQ_REQUIRE(widgetDev != NULL);
    XQ_CHECK_MSG(!XWidget_render_device(host, widgetDev, NULL, NULL,
                                        XWidgetRenderFlag_DrawChildren),
                 "控件自身 XPaintDevice 未注册 beginPainter ⇒ 必须返回 "
                 "false（X 无 active shared painter 模型）");

    /* ---- ③ NULL 参数兜底 ---- */
    XQ_CHECK(!XWidget_render_device(NULL, XImage_paintDevice(&viaDevice),
                                    NULL, NULL, 0));
    XQ_CHECK(!XWidget_render_device(host, NULL, NULL, NULL, 0));

    XPainter_deinit(&painter);
    XClassDelete((XClass*)full);
    XClassDeinit((XClass*)&viaPainter);
    XClassDeinit((XClass*)&viaDevice);
    XClassDelete((XClass*)host);
}

#if XPRINTF_OUTPUT_REDIRECT_ON /* 告警断言需 XPrintf 输出捕获；关闭时不编译本组。 */
/**
 * QWidget::paintEngine 告警 + 空指针语义（Qt 6.8 qwidget.cpp:12598-12621）。
 * Qt 基类实现恒 qWarning「Should no longer be called」并返回 nullptr，
 * 该函数仅供子类覆写。旧 X 实现静默返回内嵌 Raster 引擎（非 NULL）——
 * 本用例的 NULL 断言即杀此旧行为；告警用 XPrintf_outputPush 捕获验证。
 */
typedef struct XqPaintEngineWarnCtx
{
    char buf[512];
    size_t len;
} XqPaintEngineWarnCtx;

static int64_t xq_paintEngineWarnSink(void* userData, const char* data,
                                      size_t size)
{
    XqPaintEngineWarnCtx* ctx = (XqPaintEngineWarnCtx*)userData;
    size_t room;
    if (ctx && data && size) {
        room = sizeof(ctx->buf) - 1u - ctx->len;
        if (room > size) room = size;
        XMemcpy(ctx->buf + ctx->len, data, room);
        ctx->len += room;
        ctx->buf[ctx->len] = '\0';
    }
    return (int64_t)size; /* 回调契约：必须消费全部字节。 */
}

XQ_TEST(XWidget, paintEngineQtWarningAndNull)
{
    XWidget* host = XWidget_create(NULL, 0);
    XPrintfOutputScope scope = {0};
    XqPaintEngineWarnCtx ctx = {0};
    bool pushed;
    void* eng;
    XPaintDevice* dev;
    XPaintEngine* realEngine;
    void* desc;

    XQ_REQUIRE(host != NULL);

    /* ① 有效控件：恒告警并返回 NULL（旧行为返回非 NULL -> 本断言杀之）。 */
    pushed = XPrintf_outputPush(&scope, xq_paintEngineWarnSink, &ctx);
    eng = XWidget_paintEngine(host);
    if (pushed) XPrintf_outputPop(&scope);
    XQ_CHECK_MSG(eng == NULL,
                 "QWidget::paintEngine 对齐：基类入口须恒返回 NULL"
                 "（旧实现返回内嵌 Raster 引擎，非 NULL）");
    XQ_CHECK_MSG(pushed,
                 "XPrintf 告警捕获作用域须激活（否则告警断言无效）");
    if (pushed)
        XQ_CHECK_MSG(strstr(ctx.buf, "Should no longer be called") != NULL,
                     "须打印与 Qt 同文告警「Should no longer be called」"
                     "（实得：%s）", ctx.buf);

    /* ② NULL 参数兜底：仍返回 NULL、不崩溃。 */
    XQ_CHECK(XWidget_paintEngine(NULL) == NULL);

    /* ③ 专有描述符入口顶上「取真实引擎」的旧用途：与
     *    XPaintDevice_paintEngine 同一对象，Raster + 全能力位。 */
    dev = XWidget_paintDevice(host);
    XQ_REQUIRE(dev != NULL);
    realEngine = XPaintDevice_paintEngine(dev);
    desc = XWidget_paintEngineDescriptor(host);
    XQ_REQUIRE(realEngine != NULL);
    XQ_CHECK_MSG(desc == (void*)realEngine,
                 "描述符入口须返回与 XPaintDevice_paintEngine 同一引擎对象");
    XQ_CHECK_MSG(XPaintEngine_type((XPaintEngine*)desc) ==
                     XPaintEngineType_Raster,
                 "描述符引擎类型须为 Raster（实得 %d）",
                 XPaintEngine_type((XPaintEngine*)desc));
    XQ_CHECK_MSG(XPaintEngine_hasFeature((XPaintEngine*)desc,
                                          XPaintEngineFeature_AllFeatures),
                 "描述符引擎须保留全能力位");
    XQ_CHECK(XWidget_paintEngineDescriptor(NULL) == NULL);

    XClassDelete((XClass*)host);
}
#endif /* XPRINTF_OUTPUT_REDIRECT_ON */

/**
 * @brief setAutoFillBackground / setSizePolicy 同值早退。
 * @details Qt 6.8 原文：
 *          - qwidget.cpp:332-345 setAutoFillBackground：
 *            `if (d->extra->autoFillBackground == enabled) return;`
 *            同值直接返回（不 updateIsOpaque、不 update）。
 *          - qwidget.cpp:10380-10398 setSizePolicy：
 *            **先** `setAttribute(Qt::WA_WState_OwnSizePolicy)`，**再**
 *            `if (policy == d->size_policy) return;` ⇒ 同值不 updateGeometry
 *            但 OwnSizePolicy 照置位。
 *          断言口径：控件可见后脏区才入队（update 的可见性闸）；同值调用
 *          后 `m_dirty` 必须保持空，变值调用必须重新标脏/使父布局失效。
 *          旧实现两处都无条件标脏/updateGeometry ⇒ 每拍重放即脏区风暴。
 */
XQ_TEST(XWidget, displaySettersSameValueNoDirty)
{
    XWidget* host = XWidget_create(NULL, 0);
    XWidget* child;
    XBoxLayout* layout;
    XWidgetSizePolicy policy;
    XWidgetSizePolicy changed;

    XQ_REQUIRE(host != NULL);
    child = XWidget_create(host, 0);
    XQ_REQUIRE(child != NULL);
    layout = XBoxLayout_create(XBoxLayoutDirection_TopToBottom, NULL);
    XQ_REQUIRE(layout != NULL);

    XWidget_setGeometry(host, 0, 0, 100, 80);
    XWidget_setGeometry(child, 0, 0, 40, 20);
    XWidget_setLayout(host, (XLayout*)layout);
    XWidget_show(host);
    XWidget_show(child);

    /* ---- setAutoFillBackground：缺省 false，同值不得标脏 ---- */
    XQ_CHECK(!XWidget_autoFillBackground(host));
    XRegion_clear(&host->m_dirty);
    XWidget_setAutoFillBackground(host, false);
    XQ_CHECK_MSG(XRegion_isEmpty(&host->m_dirty),
                 "同值 setAutoFillBackground(false) 不得标脏（Qt 早退）");
    XWidget_setAutoFillBackground(host, true);
    XQ_CHECK_MSG(!XRegion_isEmpty(&host->m_dirty),
                 "autoFillBackground 变值必须标脏（背景回填语义）");
    XQ_CHECK(XWidget_autoFillBackground(host));
    XRegion_clear(&host->m_dirty);
    XWidget_setAutoFillBackground(host, true);
    XQ_CHECK_MSG(XRegion_isEmpty(&host->m_dirty),
                 "同值 setAutoFillBackground(true) 不得标脏（Qt 早退）");

    /* ---- setSizePolicy：同值不动布局，但 OwnSizePolicy 必须置位 ---- */
    policy = XWidget_sizePolicy(child);
    layout->m_base.m_isDirty = 0;
    XWidget_setSizePolicy(child, policy.m_horizontalPolicy,
                          policy.m_verticalPolicy);
    XQ_CHECK_MSG(layout->m_base.m_isDirty == 0,
                 "同值 setSizePolicy 不得使父布局失效（Qt 早退）");
    XQ_CHECK_MSG(XWidget_testAttribute(
                     child, XWidgetAttribute_WState_OwnSizePolicy),
                 "同值也必须置 OwnSizePolicy（Qt 先 setAttribute 再早退）");
    layout->m_base.m_isDirty = 0;
    XWidget_setSizePolicy(child, XWidgetSizePolicy_Expanding,
                          policy.m_verticalPolicy);
    XQ_CHECK_MSG(layout->m_base.m_isDirty != 0,
                 "水平策略变化必须 updateGeometry 使父布局失效");
    XQ_EQ_I64((long long)XWidget_sizePolicy(child).m_horizontalPolicy,
              (long long)XWidgetSizePolicy_Expanding);

    /* ---- setSizePolicyFull：逐字段比较，任一字段变化都要通知布局 ---- */
    changed = XWidget_sizePolicy(child);
    layout->m_base.m_isDirty = 0;
    XWidget_setSizePolicyFull(child, &changed);
    XQ_CHECK_MSG(layout->m_base.m_isDirty == 0,
                 "完整策略同值不得使父布局失效（QSizePolicy::operator==）");
    changed.m_horizontalStretch =
        (uint8_t)(changed.m_horizontalStretch + 1);
    layout->m_base.m_isDirty = 0;
    XWidget_setSizePolicyFull(child, &changed);
    XQ_CHECK_MSG(layout->m_base.m_isDirty != 0,
                 "stretch 变化（完整策略不等）必须 updateGeometry");
    XQ_EQ_I64((long long)XWidget_sizePolicy(child).m_horizontalStretch,
              (long long)changed.m_horizontalStretch);

    XClassDelete((XClass*)host); /* child 随 host 析构。 */
    XClassDelete((XClass*)layout); /* 借用布局归调用方。 */
}

/**
 * @brief setSizePolicy 两参重载＝构造全新策略后整体委托（收口登记偏差）。
 * @details Qt 6.8 原文：
 *          - qwidget.h:908-909 两参重载内联实现：
 *            `inline void QWidget::setSizePolicy(QSizePolicy::Policy hor,
 *            QSizePolicy::Policy ver) { setSizePolicy(QSizePolicy(hor,
 *            ver)); }`
 *          - qsizepolicy.h:62-65 构造函数：`bits{0, 0, quint32(horizontal),
 *            quint32(vertical), DefaultType 压缩值, 0, 0, 0}`，即
 *            horStretch=0 / verStretch=0 / hfw=false / wfh=false /
 *            retainSizeWhenHidden=false 全字段复位、ctype=DefaultType；
 *          - qwidget.cpp:10380-10385 单参重载：先 setAttribute(
 *            WA_WState_OwnSizePolicy)，再 `if (policy == d->size_policy)
 *            return;`（operator== 整字比较，qsizepolicy.h:97-98）。
 *          结论：已带非缺省字段（stretch/hfw/retain）的控件调两参重载时，
 *          即使两轴与现值相同，整体策略也不等（非轴字段被清）——不早退、
 *          字段复位并 updateGeometry。旧实现只改两轴保留其余字段、两轴
 *          相等即早退（原登记偏差，Src/XGui/Widget/README.md:91），
 *          本用例按 Qt 口径收口：hfw/stretch/retain 复位 + 布局失效
 *          断言均能杀死旧行为（旧口径下 hfw/stretch 保留、isDirty 保持 0）。
 */
XQ_TEST(XWidget, setSizePolicyTwoArgRebuildsWholePolicy)
{
    XWidget* host = XWidget_create(NULL, 0);
    XWidget* child;
    XBoxLayout* layout;
    XWidgetSizePolicy policy;
    XWidgetSizePolicy got;

    XQ_REQUIRE(host != NULL);
    child = XWidget_create(host, 0);
    XQ_REQUIRE(child != NULL);
    layout = XBoxLayout_create(XBoxLayoutDirection_TopToBottom, NULL);
    XQ_REQUIRE(layout != NULL);
    XWidget_setGeometry(host, 0, 0, 100, 80);
    XWidget_setLayout(host, (XLayout*)layout);
    XWidget_show(host);
    XWidget_show(child);

    /* ---- 预置非缺省字段：hfw=true + 水平 stretch=3 ---- */
    policy = XWidgetSizePolicy_create();
    XWidgetSizePolicy_setHeightForWidth(&policy, true);
    XWidgetSizePolicy_setHorizontalStretch(&policy, 3);
    XWidget_setSizePolicyFull(child, &policy);
    got = XWidget_sizePolicy(child);
    XQ_CHECK(got.m_hasHeightForWidth);
    XQ_EQ_I64((long long)got.m_horizontalStretch, 3);

    /* ---- 两参重载（两轴与现值同）：整体不等 -> 不早退 ---- */
    layout->m_base.m_isDirty = 0;
    XWidget_setSizePolicy(child, policy.m_horizontalPolicy,
                          policy.m_verticalPolicy);
    XQ_CHECK_MSG(layout->m_base.m_isDirty != 0,
                 "两轴同值但整体不等（hfw/stretch 被清）必须 updateGeometry");
    got = XWidget_sizePolicy(child);
    XQ_CHECK_MSG(got.m_horizontalPolicy == policy.m_horizontalPolicy &&
                 got.m_verticalPolicy == policy.m_verticalPolicy,
                 "两参重载两轴照常写入");
    XQ_CHECK_MSG(!got.m_hasHeightForWidth,
                 "两参重载复位 hfw 位（QSizePolicy(h,v) 全字段重建）");
    XQ_EQ_I64((long long)XWidget_sizePolicy(child).m_horizontalStretch, 0);
    XQ_CHECK_MSG(XWidget_testAttribute(
                     child, XWidgetAttribute_WState_OwnSizePolicy),
                 "两参重载仍置 OwnSizePolicy（Qt 先 setAttribute 再比较）");

    /* ---- 收敛后再调同值两参：整体相等 -> 早退（Qt 同值分支） ---- */
    layout->m_base.m_isDirty = 0;
    XWidget_setSizePolicy(child, got.m_horizontalPolicy,
                          got.m_verticalPolicy);
    XQ_CHECK_MSG(layout->m_base.m_isDirty == 0,
                 "全字段相等时两参调用同值早退（Qt operator== 分支）");

    /* ---- retainSizeWhenHidden 同样随两参重载复位 ---- */
    policy = XWidgetSizePolicy_create();
    XWidgetSizePolicy_setVerticalPolicy(&policy, XWidgetSizePolicy_Fixed);
    XWidgetSizePolicy_setRetainSizeWhenHidden(&policy, true);
    XWidget_setSizePolicyFull(child, &policy);
    XQ_CHECK(XWidget_sizePolicy(child).m_retainSizeWhenHidden);
    XWidget_setSizePolicy(child, XWidgetSizePolicy_Fixed,
                          XWidgetSizePolicy_Fixed);
    XQ_CHECK_MSG(!XWidget_sizePolicy(child).m_retainSizeWhenHidden,
                 "两参重载复位 retainSizeWhenHidden 位");

    XClassDelete((XClass*)host); /* child 随 host 析构。 */
    XClassDelete((XClass*)layout); /* 借用布局归调用方。 */
}

/* ==================== 场景图代理 / 窗口容器未实现 API（2026-11-23） ====================
 * 对齐 Qt 6.8 原文：
 *  - qwidget.cpp:12489-12496 QWidget::graphicsProxyWidget() 从
 *    d->extra->proxyWidget 回读；
 *  - qwindowcontainer.cpp:182-197 createWindowContainer()：window 若是
 *    QWidgetWindow 直接返回原 widget，否则 new QWindowContainer 嵌入。
 * 继承关系同样锁定（用户「对齐的同时要对齐继承关系」）：
 *  - Qt：QGraphicsProxyWidget : QGraphicsWidget : QGraphicsObject :
 *        (QObject, QGraphicsItem)；QWindowContainer : QWidget。
 *  - X 有界映射：XGraphicsProxyWidget : XGraphicsWidget : XGraphicsItem(XObject)；
 *    XWindowContainer : XWidget。XObject_inherits / XObject_isA_class 可观测。
 */

XQ_TEST(XWidget, graphicsProxyWidgetRoundTripAndInheritance)
{
    XGraphicsProxyWidget* proxy;
    XGraphicsWidget* gw;
    XWidget* embedded;
    XWidget* other;
    XSizeF pref;

    /* ---- ① 继承链：代理 -> 图形控件 -> 图形项 -> XObject（Qt 对应链） ---- */
    proxy = XGraphicsProxyWidget_create();
    XQ_REQUIRE(proxy != NULL);
    XQ_CHECK(XObject_inherits((XObject*)proxy, "XGraphicsProxyWidget"));
    XQ_CHECK(XObject_inherits((XObject*)proxy, "XGraphicsWidget"));
    XQ_CHECK(XObject_inherits((XObject*)proxy, "XGraphicsItem"));
    XQ_CHECK(XObject_inherits((XObject*)proxy, "XObject"));
    XQ_CHECK(!XObject_inherits((XObject*)proxy, "XWidget"));
    /* 类表指针口径（等价 qobject_cast / QMetaObject::inherits）。 */
    XQ_CHECK(XObject_isA_class((XObject*)proxy,
                               XGraphicsWidget_class_init()));
    XQ_CHECK(XObject_isA_class((XObject*)proxy,
                               XGraphicsItem_class_init()));
    XQ_CHECK(!XObject_isA_class((XObject*)proxy, XWidget_class_init()));

    /* ---- ② XGraphicsWidget 尺寸提示（QGraphicsLayoutItem 有界映射） ---- */
    gw = (XGraphicsWidget*)proxy;
    pref = XGraphicsWidget_preferredSize(gw);
    XQ_CHECK_MSG(pref.width < 0.0f && pref.height < 0.0f,
                 "缺省首选尺寸须为 (-1,-1) 未设置哨兵");
    XSizeF_init(&pref, 120.0f, 80.0f);
    XGraphicsWidget_setPreferredSize(gw, &pref);
    pref = XGraphicsWidget_preferredSize(gw);
    XQ_EQ_I64((long long)pref.width, 120);
    XQ_EQ_I64((long long)pref.height, 80);

    /* ---- ③ 挂接前回读为空；setWidget 后从控件侧回读到非空代理 ---- */
    embedded = XWidget_create(NULL, 0);
    XQ_REQUIRE(embedded != NULL);
    XQ_CHECK(XWidget_graphicsProxyWidget(embedded) == NULL);
    XQ_CHECK(XGraphicsProxyWidget_widget(proxy) == NULL);
    XGraphicsProxyWidget_setWidget(proxy, embedded);
    XQ_CHECK_MSG(XGraphicsProxyWidget_widget(proxy) == embedded,
                 "代理须真持有被嵌入控件");
    XQ_CHECK_MSG(XWidget_graphicsProxyWidget(embedded) == (XGraphicsProxyWidget*)proxy,
                 "被嵌入控件须回读到同一代理（对标 d->extra->proxyWidget）");
    XQ_CHECK(XWidget_graphicsProxyWidget(NULL) == NULL);

    /* ---- ④ 换装：旧控件回指被清、旧控件被释放；新控件回指新代理 ---- */
    other = XWidget_create(NULL, 0);
    XQ_REQUIRE(other != NULL);
    XGraphicsProxyWidget_setWidget(proxy, other);
    XQ_CHECK_MSG(XGraphicsProxyWidget_widget(proxy) == other, "换装须落新控件");
    XQ_CHECK_MSG(XWidget_graphicsProxyWidget(other) == (XGraphicsProxyWidget*)proxy,
                 "新控件须回读到代理");
    /* 旧控件已由代理释放：其内存归框架堆，不在这里解引用；只验代理侧状态。 */
    XQ_CHECK_MSG(XGraphicsProxyWidget_widget(proxy) != embedded,
                 "换装后代理不得再指向旧控件");

    /* ---- ⑤ 摘除：setWidget(NULL) 清持有；拥有权语义下旧控件同时被释放 ----
     * [2026-12-03 ASan 实锅] 不得再解引用 `other`：本库 setWidget(NULL) 对
     * 拥有控件是**立即 XClassDelete**（Qt 是 deleteLater，事件循环前仍可
     * 访问 ⇒ 形状差异）。此前在释放后查 other 的回指 ⇒ UAF；只验代理侧。 */
    XGraphicsProxyWidget_setWidget(proxy, NULL);
    XQ_CHECK(XGraphicsProxyWidget_widget(proxy) == NULL);

    /* ---- ⑥ 释放路径：销毁代理不泄漏（运行器统一零泄漏门） ---- */
    XClassDelete((XClass*)proxy);
}

XQ_TEST(XWidget, windowContainerCreateReadbackAndOwnership)
{
    XWindowContainer* container;
    XWindow* raw;
    XWidget* host;
    XWidget* byParent;
    XWidget* reused;
    XWindow* native;
    XWindow* same;

    /* ---- ① 新建分支：纯 XWindow 无归属 → 新建容器包装 ---- */
    raw = XWindow_create();
    XQ_REQUIRE(raw != NULL);
    host = XWidget_create(NULL, 0);
    XQ_REQUIRE(host != NULL);
    container = (XWindowContainer*)XWidget_createWindowContainer(raw, host, 0);
    XQ_REQUIRE(container != NULL);
    XQ_CHECK_MSG(XWindowContainer_window(container) == raw,
                 "容器须真持有传入的原生窗口");
    XQ_CHECK_MSG(XWidget_parentWidget((XWidget*)container) == host,
                 "容器须真挂到传入的宿主控件（父子关系）");

    /* ---- ② 继承关系：XWindowContainer : XWidget（Qt QWindowContainer:QWidget） ---- */
    XQ_CHECK(XObject_inherits((XObject*)container, "XWindowContainer"));
    XQ_CHECK(XObject_inherits((XObject*)container, "XWidget"));
    XQ_CHECK(XObject_inherits((XObject*)container, "XObject"));
    XQ_CHECK(XObject_isA_class((XObject*)container, XWidget_class_init()));
    XQ_CHECK(!XObject_isA_class((XObject*)container,
                                XGraphicsWidget_class_init()));
    /* 经 findChild 按类表命中（验证容器真在宿主子对象树里）。 */
    byParent = (XWidget*)XObject_findChild_class(
        (XObject*)host, NULL, XWindowContainer_class_init(),
        XFindChildOption_DirectChildrenOnly);
    XQ_CHECK_MSG(byParent == (XWidget*)container,
                 "findChild 按类表须从宿主命中容器（真子对象）");

    /* ---- ③ 换装窗口：旧窗口释放、回读新窗口 ---- */
    same = XWindow_create();
    XQ_REQUIRE(same != NULL);
    XWindowContainer_setWindow(container, same);
    XQ_CHECK_MSG(XWindowContainer_window(container) == same, "换装须回读新窗口");
    XWindowContainer_setWindow(container, same); /* 同值早退，不应重复释放。 */
    XQ_CHECK(XWindowContainer_window(container) == same);

    /* ---- ④ 原控件分支：window 是某控件原生窗口 → 直接返回那个控件 ---- */
    XWidget_createWinId(host); /* 强制建桥接窗口（QWidgetWindow 对应物）。 */
    native = XWidget_nativeWindow(host);
    XQ_REQUIRE(native != NULL);
    reused = XWidget_createWindowContainer(native, NULL, 0);
    XQ_CHECK_MSG(reused == host,
                 "window 属某控件原生窗口时须直接返回该控件（不新建容器）");
    XQ_CHECK_MSG(XWidget_createWindowContainer(NULL, NULL, 0) == NULL,
                 "NULL window 须返回 NULL");

    /* ---- ⑤ 释放路径：host 析构级联删容器（持有窗口一并释放），零泄漏 ---- */
    XClassDelete((XClass*)host);
}

/** @brief 命中分支的 parent 归属：Qt 先把归属控件重挂到 parent 再返回。
 * @details Qt 6.8 qwindowcontainer.cpp:187-195 原文——window 是 QWidget
 *          的原生窗口（QWidgetWindow）时：
 *            `widget->setParent(parent);`  (:193)
 *            `return widget;`              (:194)
 *          即返回值是**重挂后**的原控件（不新建容器、flags 被忽略）。
 *          旧实现忽略 parent 原样返回 => 下面的 parentWidget 断言必红。 */
XQ_TEST(XWidget, windowContainerReparentsExistingWidgetToParent)
{
    XWidget* widget;
    XWidget* newParent;
    XWidget* reused;
    XWindow* native;

    /* ---- ① 前置：真顶层控件 + 桥接窗口（QWidgetWindow 对应物） ---- */
    widget = XWidget_create(NULL, 0);
    XQ_REQUIRE(widget != NULL);
    newParent = XWidget_create(NULL, 0);
    XQ_REQUIRE(newParent != NULL);
    XWidget_createWinId(widget);
    native = XWidget_nativeWindow(widget);
    XQ_REQUIRE(native != NULL);
    XQ_CHECK_MSG(XWidget_parentWidget(widget) == NULL,
                 "前置：widget 为顶层（无父控件）");

    /* ---- ② 命中分支：返回原控件，且已按 Qt 重挂到 parent ---- */
    reused = XWidget_createWindowContainer(native, newParent, 0);
    XQ_CHECK_MSG(reused == widget,
                 "window 属某控件原生窗口时须返回该控件本身（不新建容器）");
    XQ_CHECK_MSG(XWidget_parentWidget(widget) == newParent,
                 "命中分支须把归属控件重挂到 parent"
                 "（qwindowcontainer.cpp:193 widget->setParent(parent)）");
    /* Qt 单参 setParent 同款：parent 非空 ⇒ 清窗口类型位，控件降为子控件
     * （qwidget.cpp:10668-10673 `windowFlags() & ~Qt::WindowType_Mask`）。 */
    XQ_CHECK_MSG(!XWidget_isWindow(widget),
                 "重挂后 widget 须不再是顶层窗口（窗口类型位被清）");

    /* ---- ③ 宿主真接管：控件进入新父的直接子对象树（findChild 命中） ---- */
    XQ_CHECK_MSG((XWidget*)XObject_findChild_class(
                     (XObject*)newParent, NULL, XWidget_class_init(),
                     XFindChildOption_DirectChildrenOnly) == widget,
                 "重挂后 widget 须成为 newParent 的直接子对象");

    /* ---- ④ 释放路径：widget 已归 newParent，随其析构一并释放，零泄漏 ---- */
    XClassDelete((XClass*)newParent);
}

#endif /* XGUI_ON && XWIDGET_ON */
